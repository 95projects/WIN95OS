/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "netz_vfs.h"
#include <stddef.h>
#include "http.h"
#include "smb.h"   /* zweites Backend: Ports ab SMB_PORT_BASIS sind SMB-Sitzungen, siehe smb.h */
#include "ip.h"
#include "string.h"
#include "serial.h"

#define NETZ_VFS_MAX_DATEIEN 4
#define NETZ_VFS_PUFFER_GROESSE 65536   /* siehe netz_vfs.h — dieselbe Groessenordnung wie netzwerkordner.c serverseitig */

#define NETZ_VFS_MAX_VERZEICHNISSE 4
#define NETZ_VFS_LISTE_PUFFER 16384

#define NETZ_SCHREIB_STUECK 60000   /* je POST; die Anfrage samt Kopf muss in den 64-KB-Puffer der Gegenstelle passen */

struct netz_datei_kontext {
    int      in_use;
    int      fd;
    uint64_t groesse;
    int      geaendert;
    /* Nov 2026: neue Gegenstelle (versteht Bereiche). Dann ist puffer ein Fenster: entweder gelesene Daten ab fenster_ab
     * (fenster_n Byte) oder noch nicht gesendete geschriebene Daten ab schreib_ab (schreib_n Byte). */
    int      neu;
    int      fehler;
    uint64_t fenster_ab; uint32_t fenster_n;
    uint64_t schreib_ab; uint32_t schreib_n;
    struct netdev* dev; uint8_t ip[4]; uint16_t port; char pfad[VFS_MAX_PATH];
    uint8_t  puffer[NETZ_VFS_PUFFER_GROESSE];
};

struct netz_dir_kontext {
    int      in_use;
    int      dh;
    uint32_t laenge;
    uint32_t cursor;
    /* Nov 2026: Seiten ("liste?ab=N"), solange die Gegenstelle "*WEITER*" meldet */
    struct netdev* dev; uint8_t ip[4]; uint16_t port; char pfad[VFS_MAX_PATH];
    uint8_t  puffer[NETZ_VFS_LISTE_PUFFER];
};

static struct netz_datei_kontext g_datei[NETZ_VFS_MAX_DATEIEN];
static struct netz_dir_kontext   g_verzeichnis[NETZ_VFS_MAX_VERZEICHNISSE];

/* Eigener kleiner Scratch-Puffer fuer netz_vfs_exists()/netz_vfs_stat()
 * (fragen /liste des Elternordners ab, siehe netz_vfs.h) — bewusst
 * NICHT einer der g_verzeichnis[]-Kontexte, die sind fuer offene
 * vfs_opendir()-Handles reserviert und duerften durch einen
 * zwischenzeitlichen exists()/stat()-Aufruf nicht verdraengt werden. */
static uint8_t g_stat_puffer[NETZ_VFS_LISTE_PUFFER];

void netz_vfs_init(void) {
    memset(g_datei, 0, sizeof(g_datei));
    memset(g_verzeichnis, 0, sizeof(g_verzeichnis));
}

/* ─── Kleine Textbau-Helfer — bewusst hier dupliziert statt geteilt,
 * siehe der Kommentar bei tcp_segment_pruefsumme() (tcp.c) zum
 * selben Prinzip. ─── */

static int anhaengen(char* dest, int pos, const char* src, uint32_t max) {
    while (*src && (uint32_t)pos < max - 1) dest[pos++] = *src++;
    dest[pos] = 0;
    return pos;
}

static int zahl_anhaengen(char* dest, int pos, uint64_t wert, uint32_t max) {
    char rev[24]; int ri = 0;
    if (wert == 0) rev[ri++] = '0';
    while (wert > 0) { rev[ri++] = (char)('0' + wert % 10); wert /= 10; }
    while (ri > 0 && (uint32_t)pos < max - 1) dest[pos++] = rev[--ri];
    dest[pos] = 0;
    return pos;
}

/* "http://<ip>:<port>/<aktion>/<vfs_pfad mit '/' statt '\'>" — genau
 * das Gegenstueck zur URL-Zerlegung in netzwerkordner.c. */
static void url_bauen(char* url_out, uint32_t max, const uint8_t ip[4], uint16_t port,
                      const char* aktion, const char* vfs_pfad) {
    int p = 0;
    char ipstr[16];
    ip_zu_string(ip, ipstr);
    /* Verschluesselte Freigabe: ist fuer ip:port ein Fingerabdruck bestaetigt (netzlw.c), geht es ueber https */
    p = anhaengen(url_out, p, http_pin_vorhanden(ipstr, port) ? "https://" : "http://", max);
    p = anhaengen(url_out, p, ipstr, max);
    p = anhaengen(url_out, p, ":", max);
    p = zahl_anhaengen(url_out, p, port, max);
    p = anhaengen(url_out, p, "/", max);
    p = anhaengen(url_out, p, aktion, max);
    p = anhaengen(url_out, p, "/", max);
    for (const char* s = vfs_pfad; *s && (uint32_t)p < max - 4; s++) {
        /* Leerzeichen und % kodieren (der Server dekodiert %XX), sonst endet die Anfragezeile mitten im Namen */
        if (*s == ' ') { url_out[p++] = '%'; url_out[p++] = '2'; url_out[p++] = '0'; }
        else if (*s == '%') { url_out[p++] = '%'; url_out[p++] = '2'; url_out[p++] = '5'; }
        else url_out[p++] = (*s == '\\') ? '/' : *s;
    }
    url_out[p] = 0;
}

/* Abfrage-Teil anhaengen: "?ab=<ab>" [ "&n=<n>" ] [ "&neu=1" ] */
static void url_abfrage(char* url, uint32_t max, uint64_t ab, int mit_n, uint64_t n, int neu) {
    int p = (int)strlen(url);
    p = anhaengen(url, p, "?ab=", max);
    p = zahl_anhaengen(url, p, ab, max);
    if (mit_n) { p = anhaengen(url, p, "&n=", max); p = zahl_anhaengen(url, p, n, max); }
    if (neu) p = anhaengen(url, p, "&neu=1", max);
}

/* ─── Datei-Kontexte ─── */

static int datei_frei_finden(void) {
    for (int i = 0; i < NETZ_VFS_MAX_DATEIEN; i++) if (!g_datei[i].in_use) return i;
    return -1;
}
static int datei_fuer_fd(int fd) {
    for (int i = 0; i < NETZ_VFS_MAX_DATEIEN; i++) if (g_datei[i].in_use && g_datei[i].fd == fd) return i;
    return -1;
}

int netz_vfs_open(int fd, struct netdev* dev, const uint8_t ip[4], uint16_t port,
                  const char* pfad, uint64_t* groesse_out) {
    if (smb_ist_port(port)) return smb_open(fd, port, pfad, groesse_out);
    int k = datei_frei_finden();
    if (k < 0) {
        serial_debug_print("[netz_vfs] Keine freien Datei-Kontexte (NETZ_VFS_MAX_DATEIEN erreicht).\n");
        return -1;
    }
    struct netz_datei_kontext* d = &g_datei[k];
    char url[400];
    struct http_antwort antwort;

    /* Neue Gegenstelle? "groesse" liefert die Groesse als Zahl; aeltere antworten 404 "Unbekannte Aktion". */
    url_bauen(url, sizeof(url), ip, port, "groesse", pfad);
    uint8_t zahl[32];
    if (http_get(dev, url, zahl, sizeof(zahl) - 1, &antwort) && antwort.status_code == 200 && antwort.body_len > 0) {
        uint64_t g = 0; int ok = 1;
        for (uint32_t i = 0; i < antwort.body_len; i++) {
            if (zahl[i] < '0' || zahl[i] > '9') { ok = 0; break; }
            g = g * 10 + (uint64_t)(zahl[i] - '0');
        }
        if (ok) {
            memset(d, 0, offsetof(struct netz_datei_kontext, puffer));
            d->in_use = 1; d->fd = fd; d->neu = 1; d->groesse = g;
            d->dev = dev; memcpy(d->ip, ip, 4); d->port = port;
            int l = (int)strlen(pfad); if (l >= VFS_MAX_PATH) l = VFS_MAX_PATH - 1;
            memcpy(d->pfad, pfad, (size_t)l); d->pfad[l] = 0;
            if (groesse_out) *groesse_out = g;
            return 0;
        }
    }

    /* Aeltere Gegenstelle: ganze Datei laden (hoechstens NETZ_VFS_PUFFER_GROESSE) */
    url_bauen(url, sizeof(url), ip, port, "lesen", pfad);
    if (!http_get(dev, url, d->puffer, sizeof(d->puffer), &antwort)) return -1;
    if (antwort.status_code != 200) return -1;

    d->in_use = 1;
    d->fd = fd;
    d->neu = 0;
    d->groesse = antwort.body_len;
    d->geaendert = 0;
    if (groesse_out) *groesse_out = antwort.body_len;
    return 0;
}

/* Neue Gegenstelle: noch nicht gesendete Daten schicken. 0 = ok. */
static int schreib_senden(struct netz_datei_kontext* d) {
    if (!d->schreib_n) return 0;
    char url[400];
    url_bauen(url, sizeof(url), d->ip, d->port, "schreibenab", d->pfad);
    url_abfrage(url, sizeof(url), d->schreib_ab, 0, 0, 0);
    uint8_t restantwort[128];
    struct http_antwort antwort;
    int ok = http_post(d->dev, url, "application/octet-stream", d->puffer, d->schreib_n, restantwort, sizeof(restantwort), &antwort)
             && antwort.status_code == 200;
    d->schreib_n = 0;
    if (!ok) {
        d->fehler = 1;
        serial_debug_print("[netz_vfs] Schreiben auf der Gegenstelle fehlgeschlagen.\n");
        return -1;
    }
    return 0;
}

int netz_vfs_read(int fd, uint64_t position, void* buf, uint32_t count) {
    if (smb_besitzt_fd(fd)) return smb_read(fd, position, buf, count);
    int k = datei_fuer_fd(fd);
    if (k < 0) return -1;
    struct netz_datei_kontext* d = &g_datei[k];
    if (!d->neu) {
        if (position >= d->groesse) return 0;
        uint64_t verfuegbar = d->groesse - position;
        if (count > verfuegbar) count = (uint32_t)verfuegbar;
        memcpy(buf, d->puffer + position, count);
        return (int)count;
    }
    if (d->schreib_n && schreib_senden(d) != 0) return -1;
    if (position >= d->groesse) return 0;
    if ((uint64_t)count > d->groesse - position) count = (uint32_t)(d->groesse - position);
    uint32_t fertig = 0;
    while (fertig < count) {
        uint64_t pos = position + fertig;
        if (!(d->fenster_n && pos >= d->fenster_ab && pos < d->fenster_ab + d->fenster_n)) {
            /* Fenster nachladen: ab pos, so viel wie in den Puffer passt */
            uint64_t n = d->groesse - pos; if (n > NETZ_VFS_PUFFER_GROESSE) n = NETZ_VFS_PUFFER_GROESSE;
            char url[400];
            url_bauen(url, sizeof(url), d->ip, d->port, "lesen", d->pfad);
            url_abfrage(url, sizeof(url), pos, 1, n, 0);
            struct http_antwort antwort;
            d->fenster_n = 0;
            if (!http_get(d->dev, url, d->puffer, sizeof(d->puffer), &antwort) || antwort.status_code != 200 || antwort.body_len == 0)
                return fertig ? (int)fertig : -1;
            d->fenster_ab = pos; d->fenster_n = antwort.body_len;
        }
        uint32_t im = (uint32_t)(pos - d->fenster_ab);
        uint32_t t = d->fenster_n - im; if (t > count - fertig) t = count - fertig;
        memcpy((uint8_t*)buf + fertig, d->puffer + im, t);
        fertig += t;
    }
    return (int)fertig;
}

int netz_vfs_write(int fd, uint64_t position, const void* buf, uint32_t count) {
    if (smb_besitzt_fd(fd)) return smb_write(fd, position, buf, count);
    int k = datei_fuer_fd(fd);
    if (k < 0) return -1;
    struct netz_datei_kontext* d = &g_datei[k];
    if (!d->neu) {
        if (position >= (uint64_t)sizeof(d->puffer)) return -1;   /* aeltere Gegenstelle: dokumentierte Groessengrenze */
        uint32_t platz = (uint32_t)(sizeof(d->puffer) - position);
        if (count > platz) count = platz;
        memcpy(d->puffer + position, buf, count);
        uint64_t ende = position + count;
        if (ende > d->groesse) d->groesse = ende;
        d->geaendert = 1;
        return (int)count;
    }
    if (d->fehler) return -1;
    d->fenster_n = 0;   /* gelesenes Fenster ist nach dem Schreiben ungueltig */
    uint32_t fertig = 0;
    while (fertig < count) {
        uint64_t pos = position + fertig;
        if (d->schreib_n && (pos != d->schreib_ab + d->schreib_n || d->schreib_n >= NETZ_SCHREIB_STUECK))
            if (schreib_senden(d) != 0) return fertig ? (int)fertig : -1;
        if (!d->schreib_n) d->schreib_ab = pos;
        uint32_t t = NETZ_SCHREIB_STUECK - d->schreib_n; if (t > count - fertig) t = count - fertig;
        memcpy(d->puffer + d->schreib_n, (const uint8_t*)buf + fertig, t);
        d->schreib_n += t; fertig += t;
        if (pos + t > d->groesse) d->groesse = pos + t;
    }
    return (int)fertig;
}

void netz_vfs_close(int fd, struct netdev* dev, const uint8_t ip[4], uint16_t port, const char* pfad) {
    if (smb_ist_port(port)) { smb_close(fd); return; }
    int k = datei_fuer_fd(fd);
    if (k < 0) return;

    if (g_datei[k].neu) {
        schreib_senden(&g_datei[k]);
    } else if (g_datei[k].geaendert) {
        char url[400];
        url_bauen(url, sizeof(url), ip, port, "schreiben", pfad);
        uint8_t restantwort[64];
        struct http_antwort antwort;
        if (!http_post(dev, url, "application/octet-stream", g_datei[k].puffer, (uint32_t)g_datei[k].groesse,
                       restantwort, sizeof(restantwort), &antwort) || antwort.status_code != 200) {
            serial_debug_print("[netz_vfs] Schreiben beim Schliessen fehlgeschlagen - Aenderungen sind NICHT auf dem Server angekommen.\n");
        }
    }
    g_datei[k].in_use = 0;
}

/* ─── Verzeichnis-Kontexte ─── */

static int verz_frei_finden(void) {
    for (int i = 0; i < NETZ_VFS_MAX_VERZEICHNISSE; i++) if (!g_verzeichnis[i].in_use) return i;
    return -1;
}
static int verz_fuer_dh(int dh) {
    for (int i = 0; i < NETZ_VFS_MAX_VERZEICHNISSE; i++) if (g_verzeichnis[i].in_use && g_verzeichnis[i].dh == dh) return i;
    return -1;
}

/* Eine "name\tgroesse\tattribute"-Zeile (ohne das abschliessende
 * '\n', [start,ende) ) in einen vfs_dirent umwandeln — genau das
 * Gegenstueck zum Zeilenformat aus netzwerkordner.c:aktion_liste(). */
static void eintragszeile_parsen(const uint8_t* puf, uint32_t start, uint32_t ende, struct vfs_dirent* out) {
    uint32_t p1 = start;
    while (p1 < ende && puf[p1] != '\t') p1++;
    uint32_t name_len = p1 - start;
    if (name_len >= VFS_MAX_NAME) name_len = VFS_MAX_NAME - 1;
    memcpy(out->name, puf + start, name_len);
    out->name[name_len] = 0;

    uint32_t p2 = (p1 < ende) ? p1 + 1 : ende;
    uint32_t p3 = p2;
    while (p3 < ende && puf[p3] != '\t') p3++;
    uint64_t groesse = 0;
    for (uint32_t x = p2; x < p3; x++) {
        if (puf[x] < '0' || puf[x] > '9') break;
        groesse = groesse * 10 + (uint64_t)(puf[x] - '0');
    }
    out->size = groesse > 0xFFFFFFFFull ? 0xFFFFFFFFu : (uint32_t)groesse;
    out->groesse = groesse;

    uint32_t p4 = (p3 < ende) ? p3 + 1 : ende;
    uint8_t attribute = 0;
    uint32_t x = p4;
    for (; x < ende; x++) {
        uint8_t c = puf[x];
        uint8_t wert;
        if (c >= '0' && c <= '9') wert = (uint8_t)(c - '0');
        else if (c >= 'A' && c <= 'F') wert = (uint8_t)(c - 'A' + 10);
        else if (c >= 'a' && c <= 'f') wert = (uint8_t)(c - 'a' + 10);
        else break;
        attribute = (uint8_t)((attribute << 4) | wert);
    }
    out->attributes = attribute;
    /* Nov 2026: neue Gegenstellen schicken danach Datum und Zeit (FAT-Format); aeltere nicht -> 0 */
    uint32_t dz[2] = { 0, 0 };
    for (int f = 0; f < 2; f++) {
        while (x < ende && puf[x] != '\t') x++;
        if (x >= ende) break;
        x++;
        while (x < ende && puf[x] >= '0' && puf[x] <= '9') { dz[f] = dz[f] * 10 + (uint32_t)(puf[x] - '0'); x++; }
    }
    out->date = (uint16_t)dz[0];
    out->time = (uint16_t)dz[1];
}

int netz_vfs_opendir(int dh, struct netdev* dev, const uint8_t ip[4], uint16_t port, const char* pfad) {
    if (smb_ist_port(port)) return smb_opendir(dh, port, pfad);
    int v = verz_frei_finden();
    if (v < 0) {
        serial_debug_print("[netz_vfs] Keine freien Verzeichnis-Kontexte (NETZ_VFS_MAX_VERZEICHNISSE erreicht).\n");
        return -1;
    }

    char url[400];
    url_bauen(url, sizeof(url), ip, port, "liste", pfad);
    url_abfrage(url, sizeof(url), 0, 0, 0, 0);   /* aeltere Gegenstellen uebergehen den Abfrage-Teil */

    struct http_antwort antwort;
    if (!http_get(dev, url, g_verzeichnis[v].puffer, sizeof(g_verzeichnis[v].puffer), &antwort)) return -1;
    if (antwort.status_code != 200) return -1;

    struct netz_dir_kontext* k = &g_verzeichnis[v];
    k->in_use = 1;
    k->dh = dh;
    k->laenge = antwort.body_len;
    k->cursor = 0;
    k->dev = dev; memcpy(k->ip, ip, 4); k->port = port;
    int l = (int)strlen(pfad); if (l >= VFS_MAX_PATH) l = VFS_MAX_PATH - 1;
    memcpy(k->pfad, pfad, (size_t)l); k->pfad[l] = 0;
    return 0;
}

/* Schlusszeile einer Seite? 1 = "*ENDE*", 2 = "*WEITER*\t<N>" (N in *weiter), 0 = gewoehnlicher Eintrag */
static int schlusszeile(const uint8_t* puf, uint32_t a, uint32_t e, uint32_t* weiter) {
    if (e - a == 6 && memcmp(puf + a, "*ENDE*", 6) == 0) return 1;
    if (e - a > 9 && memcmp(puf + a, "*WEITER*\t", 9) == 0) {
        uint32_t n = 0; for (uint32_t x = a + 9; x < e && puf[x] >= '0' && puf[x] <= '9'; x++) n = n * 10 + (uint32_t)(puf[x] - '0');
        *weiter = n; return 2;
    }
    return 0;
}

int netz_vfs_readdir(int dh, struct vfs_dirent* out) {
    if (smb_besitzt_dh(dh)) return smb_readdir(dh, out);
    int v = verz_fuer_dh(dh);
    if (v < 0) return -1;
    struct netz_dir_kontext* k = &g_verzeichnis[v];

    while (k->cursor < k->laenge) {
        uint32_t zeile_start = k->cursor;
        uint32_t i = zeile_start;
        while (i < k->laenge && k->puffer[i] != '\n') i++;
        uint32_t zeile_ende = i;
        k->cursor = (i < k->laenge) ? i + 1 : i;

        if (zeile_ende == zeile_start) continue;   /* leere Zeile (z.B. abschliessendes '\n') — naechste probieren */

        uint32_t weiter = 0;
        int sz = schlusszeile(k->puffer, zeile_start, zeile_ende, &weiter);
        if (sz == 1) return -1;
        if (sz == 2) {   /* naechste Seite holen */
            char url[400];
            url_bauen(url, sizeof(url), k->ip, k->port, "liste", k->pfad);
            url_abfrage(url, sizeof(url), weiter, 0, 0, 0);
            struct http_antwort antwort;
            if (!http_get(k->dev, url, k->puffer, sizeof(k->puffer), &antwort) || antwort.status_code != 200) return -1;
            k->laenge = antwort.body_len; k->cursor = 0;
            continue;
        }
        eintragszeile_parsen(k->puffer, zeile_start, zeile_ende, out);
        return 0;
    }
    return -1;   /* Ende */
}

void netz_vfs_closedir(int dh) {
    if (smb_besitzt_dh(dh)) { smb_closedir(dh); return; }
    int v = verz_fuer_dh(dh);
    if (v >= 0) g_verzeichnis[v].in_use = 0;
}

/* ─── Einzeloperationen ─── */

int netz_vfs_create(struct netdev* dev, const uint8_t ip[4], uint16_t port, const char* pfad) {
    if (smb_ist_port(port)) return smb_create(port, pfad);
    char url[400];
    url_bauen(url, sizeof(url), ip, port, "schreiben", pfad);
    uint8_t restantwort[64];
    struct http_antwort antwort;
    if (!http_post(dev, url, "application/octet-stream", "", 0, restantwort, sizeof(restantwort), &antwort)) return -1;
    return (antwort.status_code == 200) ? 0 : -1;
}

int netz_vfs_delete(struct netdev* dev, const uint8_t ip[4], uint16_t port, const char* pfad) {
    if (smb_ist_port(port)) return smb_delete(port, pfad);
    char url[400];
    url_bauen(url, sizeof(url), ip, port, "loeschen", pfad);
    uint8_t restantwort[64];
    struct http_antwort antwort;
    if (!http_post(dev, url, 0, 0, 0, restantwort, sizeof(restantwort), &antwort)) return -1;
    if (antwort.status_code == 200) return 0;
    if (antwort.status_code == 409) return -2;   /* Ordner nicht leer, wie vfs_delete() */
    return -1;
}

int netz_vfs_rename(struct netdev* dev, const uint8_t ip[4], uint16_t port, const char* alt_pfad, const char* neuer_name) {
    if (smb_ist_port(port)) return smb_rename(port, alt_pfad, neuer_name);
    char url[400];
    url_bauen(url, sizeof(url), ip, port, "umbenennen", alt_pfad);
    uint8_t restantwort[64];
    struct http_antwort antwort;
    uint32_t body_len = (uint32_t)strlen(neuer_name);
    if (!http_post(dev, url, "text/plain", neuer_name, body_len, restantwort, sizeof(restantwort), &antwort)) return -1;
    return (antwort.status_code == 200) ? 0 : -1;
}

int netz_vfs_mkdir(struct netdev* dev, const uint8_t ip[4], uint16_t port, const char* pfad) {
    if (smb_ist_port(port)) return smb_mkdir(port, pfad);
    char url[400];
    url_bauen(url, sizeof(url), ip, port, "mkdir", pfad);
    uint8_t restantwort[64];
    struct http_antwort antwort;
    if (!http_post(dev, url, 0, 0, 0, restantwort, sizeof(restantwort), &antwort)) return -1;
    return (antwort.status_code == 200) ? 0 : -1;
}

/* Gemeinsamer Kern fuer exists()/stat(): kein eigener /stat-
 * Endpunkt im Protokoll (siehe netz_vfs.h) — stattdessen /liste des
 * Elternordners abfragen und den Namen darin suchen. */
static int netz_stat_intern(struct netdev* dev, const uint8_t ip[4], uint16_t port,
                            const char* pfad, struct vfs_dirent* out) {
    int len = (int)strlen(pfad);
    int letzter_bs = -1;
    for (int i = 0; i < len; i++) if (pfad[i] == '\\') letzter_bs = i;
    if (letzter_bs < 0) return -1;   /* sollte wegen "X:\..." immer vorhanden sein */

    char eltern[VFS_MAX_PATH];
    memcpy(eltern, pfad, (size_t)letzter_bs);
    eltern[letzter_bs] = 0;
    if (letzter_bs == 2 && pfad[1] == ':') { eltern[2] = '\\'; eltern[3] = 0; }   /* "C:" -> "C:\" (Wurzel) */

    int nlen = len - letzter_bs - 1;
    if (nlen <= 0 || nlen >= VFS_MAX_NAME) return -1;
    const char* name = pfad + letzter_bs + 1;

    char url[400];
    uint32_t seite = 0;
    for (int runde = 0; runde < 100000; runde++) {
    url_bauen(url, sizeof(url), ip, port, "liste", eltern);
    url_abfrage(url, sizeof(url), seite, 0, 0, 0);   /* Seiten bei neuen Gegenstellen, siehe netz_vfs_readdir() */
    struct http_antwort antwort;
    if (!http_get(dev, url, g_stat_puffer, sizeof(g_stat_puffer), &antwort)) return -1;
    if (antwort.status_code != 200) return -1;

    uint32_t i = 0, weiter = 0; int naechste = 0;
    while (i < antwort.body_len) {
        uint32_t zeile_start = i;
        while (i < antwort.body_len && g_stat_puffer[i] != '\n') i++;
        uint32_t zeile_ende = i;
        if (i < antwort.body_len) i++;
        if (zeile_ende == zeile_start) continue;

        int sz = schlusszeile(g_stat_puffer, zeile_start, zeile_ende, &weiter);
        if (sz == 1) break;
        if (sz == 2) { naechste = 1; break; }
        uint32_t p1 = zeile_start;
        while (p1 < zeile_ende && g_stat_puffer[p1] != '\t') p1++;
        uint32_t name_len = p1 - zeile_start;
        if (name_len == (uint32_t)nlen && memcmp(g_stat_puffer + zeile_start, name, name_len) == 0) {
            if (out) eintragszeile_parsen(g_stat_puffer, zeile_start, zeile_ende, out);
            return 0;
        }
    }
    if (!naechste) break;
    seite = weiter;
    }
    return -1;   /* nicht gefunden */
}

int netz_vfs_exists(struct netdev* dev, const uint8_t ip[4], uint16_t port, const char* pfad) {
    if (smb_ist_port(port)) return smb_exists(port, pfad);
    return netz_stat_intern(dev, ip, port, pfad, 0) == 0;
}

int netz_vfs_stat(struct netdev* dev, const uint8_t ip[4], uint16_t port, const char* pfad, struct vfs_dirent* out) {
    if (smb_ist_port(port)) return smb_stat(port, pfad, out);
    return netz_stat_intern(dev, ip, port, pfad, out);
}
