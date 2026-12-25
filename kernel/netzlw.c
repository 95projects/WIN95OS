/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "netzlw.h"
#include "smb.h"
#include "vfs.h"
#include "ip.h"
#include "dns.h"
#include "netdev.h"
#include "netzwerkordner.h"
#include "string.h"
#include "tls.h"
#include "http.h"
#include "config.h"
#include "heap.h"

static void kopie(char* d, const char* s, int max) { int i = 0; while (s[i] && i < max - 1) { d[i] = s[i]; i++; } d[i] = 0; }
static void an(char* d, const char* s, int max) { int n = (int)strlen(d); kopie(d + n, s, max - n); }

static int port_lesen(const char* t, uint16_t* port) {
    uint32_t v = 0; int z = 0;
    while (*t >= '0' && *t <= '9') { v = v * 10 + (uint32_t)(*t - '0'); t++; z++; if (v > 65535) return 0; }
    if (*t || z == 0 || v == 0) return 0;
    *port = (uint16_t)v; return 1;
}

static int namen_aufloesen(struct netdev* dev, const char* host, uint8_t ip[4]) {
    if (ip_aus_string(host, ip)) return 1;
    return dns_aufloesen(dev, host, ip) != 0;
}

/* ─── Verschluesselte Win95OS-Freigabe: "https://IP[:Port]" ───
 * Die Gegenseite hat ein eigenes Zertifikat (keine Zertifizierungsstelle). Vertraut wird ihm, wenn der Nutzer den
 * Fingerabdruck einmal bestaetigt hat (Vergleich mit Systemsteuerung > Dateifreigabe > Details >> auf dem anderen Rechner).
 * Bestaetigte Fingerabdruecke: C:\WIN95OS\TLS\BEKANNT.CFG ("IP:PORT=hex"). */
#define NETZLW_BEKANNT "C:\\WIN95OS\\SYSTEM\\TLS\\BEKANNT.CFG"

static int https_ziel(const char* ziel, uint8_t ip[4], uint16_t* port, char* schluessel, int smax) {
    while (*ziel == ' ') ziel++;
    if (memcmp(ziel, "https://", 8) != 0) return 0;
    ziel += 8;
    char h[64]; int i = 0; *port = NETZWERKORDNER_PORT;
    while (ziel[i] && ziel[i] != ':' && ziel[i] != '/' && i < 63) { h[i] = ziel[i]; i++; }
    h[i] = 0;
    if (ziel[i] == ':') {
        char pt[8]; int k = 0; i++;
        while (ziel[i] && ziel[i] != '/' && k < 7) pt[k++] = ziel[i++];
        pt[k] = 0;
        if (!port_lesen(pt, port)) return -1;
    }
    if (!ip_aus_string(h, ip)) return -1;
    kopie(schluessel, h, smax); an(schluessel, ":", smax);
    char z[8]; int n = 0, v = *port; char r[8]; int rn = 0; if (!v) r[rn++] = '0'; while (v) { r[rn++] = (char)('0' + v % 10); v /= 10; } while (rn) z[n++] = r[--rn]; z[n] = 0;
    an(schluessel, z, smax);
    return 1;
}

static int hexwert(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10 : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1; }

/* 1 = bestaetigter Fingerabdruck fuer schluessel vorhanden (in fp) */
static int bekannt_lesen(const char* schluessel, uint8_t fp[32]) {
    struct config_datei* c = (struct config_datei*)kmalloc(sizeof *c);
    if (!c) return 0;
    int ok = 0;
    if (config_laden(NETZLW_BEKANNT, c) == 0) {
        const char* v = config_wert(c, schluessel);
        if (v && strlen(v) >= 64) {
            ok = 1;
            for (int i = 0; i < 32; i++) { int a = hexwert(v[2 * i]), b = hexwert(v[2 * i + 1]); if (a < 0 || b < 0) { ok = 0; break; } fp[i] = (uint8_t)(a * 16 + b); }
        }
    }
    kfree(c);
    return ok;
}

int netzlw_https_pruefen(const char* ziel, uint8_t fp[32], char* fehler, int fehler_max) {
    uint8_t ip[4]; uint16_t port; char sch[32];
    int z = https_ziel(ziel, ip, &port, sch, sizeof sch);
    if (z <= 0) { kopie(fehler, "Erwartet: https://IP[:Port]", fehler_max); return -1; }
    struct netdev* dev = netdev_get(0);
    if (!dev) { kopie(fehler, "Keine Netzwerkkarte gefunden.", fehler_max); return -1; }
    int h = tls_verbinden_pin(dev, ip, port, 500, 0, fp);
    if (h < 0) { kopie(fehler, "Keine verschluesselte Verbindung moeglich (Adresse, Port, oder die Freigabe ist unverschluesselt).", fehler_max); return -1; }
    tls_schliessen(h, 100);
    uint8_t alt[32];
    if (!bekannt_lesen(sch, alt)) return NETZLW_FP_NEU;
    return memcmp(alt, fp, 32) == 0 ? NETZLW_FP_BEKANNT : NETZLW_FP_ANDERS;
}

int netzlw_https_bestaetigen(const char* ziel, const uint8_t fp[32]) {
    uint8_t ip[4]; uint16_t port; char sch[32];
    if (https_ziel(ziel, ip, &port, sch, sizeof sch) <= 0) return -1;
    struct config_datei* c = (struct config_datei*)kmalloc(sizeof *c);
    if (!c) return -1;
    if (config_laden(NETZLW_BEKANNT, c) != 0) c->anzahl = 0;
    char hx[65]; static const char z[] = "0123456789ABCDEF";
    for (int i = 0; i < 32; i++) { hx[2 * i] = z[fp[i] >> 4]; hx[2 * i + 1] = z[fp[i] & 15]; }
    hx[64] = 0;
    config_setzen(c, sch, hx);
    vfs_mkdir("C:\\WIN95OS"); vfs_mkdir("C:\\WIN95OS\\SYSTEM"); vfs_mkdir("C:\\WIN95OS\\SYSTEM\\TLS");
    int r = config_speichern(NETZLW_BEKANNT, c);
    kfree(c);
    return r == 0 ? 0 : -1;
}

int netzlw_verbinden(char buchstabe, const char* ziel, const char* benutzer, const char* kennwort, char* fehler, int fehler_max) {
    if (buchstabe >= 'a' && buchstabe <= 'z') buchstabe = (char)(buchstabe - 32);
    if (buchstabe < 'A' || buchstabe > 'Z') { kopie(fehler, "Ungueltiger Laufwerksbuchstabe.", fehler_max); return -1; }
    if (buchstabe == 'C') { kopie(fehler, "C: ist die Systemplatte.", fehler_max); return -1; }
    if (vfs_netzlaufwerk_info(buchstabe, 0, 0)) { kopie(fehler, "Dieser Buchstabe ist schon ein Netzlaufwerk.", fehler_max); return -1; }
    struct netdev* dev = netdev_get(0);
    if (!dev) { kopie(fehler, "Keine Netzwerkkarte gefunden.", fehler_max); return -1; }
    while (*ziel == ' ') ziel++;

    int smb = (ziel[0] == '\\' && ziel[1] == '\\') || (ziel[0] == '/' && ziel[1] == '/');
    uint8_t ip[4]; uint16_t port;

    {   /* verschluesselte Win95OS-Freigabe: nur mit bestaetigtem Fingerabdruck (netzlw_https_pruefen/_bestaetigen) */
        char sch[32];
        int z = https_ziel(ziel, ip, &port, sch, sizeof sch);
        if (z < 0) { kopie(fehler, "Ungueltige Adresse (https://IP[:Port] erwartet).", fehler_max); return -1; }
        if (z > 0) {
            uint8_t fp[32];
            if (!bekannt_lesen(sch, fp)) { kopie(fehler, "Der Fingerabdruck dieser Freigabe ist noch nicht bestaetigt.", fehler_max); return -1; }
            char ipstr[16]; ip_zu_string(ip, ipstr);
            http_pin_setzen(ipstr, port, fp);
            if (vfs_netzlaufwerk_mounten(buchstabe, dev, ip, port) != 0) { kopie(fehler, "Der Buchstabe ist schon vergeben oder es sind keine Laufwerke mehr frei.", fehler_max); return -1; }
            return 0;
        }
    }

    if (!smb) {   /* Win95OS-Ordnerfreigabe: "IP" oder "IP:Port" */
        char h[64]; h[0] = 0; int i = 0; port = NETZWERKORDNER_PORT;
        while (ziel[i] && ziel[i] != ':' && i < 63) { h[i] = ziel[i]; i++; }
        h[i] = 0;
        if (ziel[i] == ':' && !port_lesen(ziel + i + 1, &port)) { kopie(fehler, "Ungueltiger Port.", fehler_max); return -1; }
        if (!ip_aus_string(h, ip)) { kopie(fehler, "Ungueltige Adresse (\\\\Server\\Freigabe oder IP[:Port] erwartet).", fehler_max); return -1; }
        if (vfs_netzlaufwerk_mounten(buchstabe, dev, ip, port) != 0) { kopie(fehler, "Der Buchstabe ist schon vergeben oder es sind keine Laufwerke mehr frei.", fehler_max); return -1; }
        return 0;
    }

    /* \\host[:port]\freigabe */
    const char* p = ziel + 2;
    char host[64], share[64]; int hn = 0, sn = 0;
    while (*p && *p != '\\' && *p != '/' && hn < 63) host[hn++] = *p++;
    host[hn] = 0;
    uint16_t tport = SMB_PORT_STANDARD;
    for (int i = 0; host[i]; i++) if (host[i] == ':') { host[i] = 0; if (!port_lesen(host + i + 1, &tport)) { kopie(fehler, "Ungueltiger Port.", fehler_max); return -1; } break; }
    if (*p == '\\' || *p == '/') p++;
    while (*p && *p != '\\' && *p != '/' && sn < 63) share[sn++] = *p++;
    share[sn] = 0;
    if (!host[0] || !share[0]) { kopie(fehler, "Der Pfad muss \\\\Server\\Freigabe lauten.", fehler_max); return -1; }
    if (*p) { kopie(fehler, "Es wird nur die Freigabe selbst eingebunden, kein Unterordner darin.", fehler_max); return -1; }
    if (!namen_aufloesen(dev, host, ip)) { kopie(fehler, "Der Servername ist nicht aufloesbar (nur DNS-Namen oder IP-Adressen, keine NetBIOS-Namen).", fehler_max); return -1; }

    uint16_t pseudo;
    if (smb_verbinden(dev, ip, tport, host, share, benutzer ? benutzer : "", kennwort ? kennwort : "", &pseudo, fehler, fehler_max) != 0) return -1;
    if (vfs_netzlaufwerk_mounten(buchstabe, dev, ip, pseudo) != 0) {
        smb_trennen(pseudo);
        kopie(fehler, "Der Buchstabe ist schon vergeben oder es sind keine Laufwerke mehr frei.", fehler_max);
        return -1;
    }
    return 0;
}

int netzlw_trennen(char buchstabe, char* fehler, int fehler_max) {
    if (buchstabe >= 'a' && buchstabe <= 'z') buchstabe = (char)(buchstabe - 32);
    uint8_t ip[4]; uint16_t port;
    if (!vfs_netzlaufwerk_info(buchstabe, ip, &port)) { kopie(fehler, "Das ist kein Netzlaufwerk.", fehler_max); return -1; }
    if (smb_ist_port(port)) smb_trennen(port);
    else { char s[16]; ip_zu_string(ip, s); http_pin_entfernen(s, port); }
    vfs_laufwerk_aushaengen(buchstabe);
    return 0;
}

int netzlw_beschreibung(char buchstabe, char* aus, int max) {
    uint8_t ip[4]; uint16_t port;
    if (!vfs_netzlaufwerk_info(buchstabe, ip, &port)) return 0;
    if (smb_ist_port(port)) { if (smb_beschreibung(port, aus, max)) return 1; kopie(aus, "SMB", max); return 1; }
    char s[16]; ip_zu_string(ip, s);
    kopie(aus, http_pin_vorhanden(s, port) ? "https://" : "", max); an(aus, s, max); an(aus, ":", max);
    char z[8]; int n = 0, v = port; char r[8]; int rn = 0; if (!v) r[rn++] = '0'; while (v) { r[rn++] = (char)('0' + v % 10); v /= 10; } while (rn) z[n++] = r[--rn]; z[n] = 0;
    an(aus, z, max);
    return 1;
}

int netzlw_liste(char* buchstaben, int max) {
    char alle[26]; int n = vfs_laufwerke_auflisten(alle, (int)sizeof alle), m = 0;
    for (int i = 0; i < n && m < max; i++) if (vfs_netzlaufwerk_info(alle[i], 0, 0)) buchstaben[m++] = alle[i];
    return m;
}
