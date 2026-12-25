/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#pragma GCC optimize("O2")
#include "drucker_liste.h"
#include "config.h"
#include "udp.h"
#include "ip.h"
#include "eth.h"
#include "netdev.h"
#include "http.h"
#include "tls.h"
#include "task.h"
#include "smp_lock.h"
#include "timer.h"
#include "string.h"
#include "heap.h"
#include "vfs.h"
#include "netorder.h"

#define LST_PFAD "C:\\WIN95OS\\SYSTEM\\DRUCKER.LST"
#define DAT_PFAD "C:\\WIN95OS\\SYSTEM\\DRUCKER.DAT"

static struct dv_drucker g_l[DV_MAX];
static int g_n, g_std = -1, g_geladen;

static void kp(char* d, int m, const char* s) { int i = 0; if (!s) s = ""; while (s[i] && i < m - 1) { d[i] = s[i]; i++; } d[i] = 0; }
static void ap(char* d, int m, const char* s) { int p = (int)strlen(d); while (*s && p < m - 1) d[p++] = *s++; d[p] = 0; }
static void zahl(char* d, int m, int v) { char t[12]; int k = 0; if (v <= 0) t[k++] = '0'; while (v > 0) { t[k++] = (char)('0' + v % 10); v /= 10; } char r[12]; int i = 0; while (k) r[i++] = t[--k]; r[i] = 0; ap(d, m, r); }
static int zahl_lesen(const char* s, int vorgabe) { if (!s || !s[0]) return vorgabe; int v = 0; for (int i = 0; s[i] >= '0' && s[i] <= '9'; i++) v = v * 10 + (s[i] - '0'); return v; }
static void schluessel(char* k, int m, int i, const char* f) { k[0] = 0; ap(k, m, "P"); zahl(k, m, i + 1); ap(k, m, "_"); ap(k, m, f); }

void dv_laden(void) {
    if (g_geladen) return;
    g_geladen = 1;
    g_n = 0; g_std = -1;
    struct config_datei* c = (struct config_datei*)kmalloc(sizeof *c);
    if (!c) return;
    if (config_laden(LST_PFAD, c) == 0) {
        int n = zahl_lesen(config_wert(c, "ANZAHL"), 0);
        for (int i = 0; i < n && g_n < DV_MAX; i++) {
            char k[40]; struct dv_drucker* d = &g_l[g_n];
            memset(d, 0, sizeof *d);
            schluessel(k, sizeof k, i, "IP"); kp(d->ip, sizeof d->ip, config_wert(c, k));
            if (!d->ip[0]) continue;
            schluessel(k, sizeof k, i, "NAME"); kp(d->name, sizeof d->name, config_wert(c, k));
            schluessel(k, sizeof k, i, "PORT"); d->port = (uint16_t)zahl_lesen(config_wert(c, k), 631);
            schluessel(k, sizeof k, i, "PFAD"); kp(d->pfad, sizeof d->pfad, config_wert(c, k)); if (!d->pfad[0]) kp(d->pfad, sizeof d->pfad, "/ipp/print");
            schluessel(k, sizeof k, i, "TLS"); d->tls = zahl_lesen(config_wert(c, k), 0) ? 1 : 0;
            schluessel(k, sizeof k, i, "FORMAT"); d->format = zahl_lesen(config_wert(c, k), 0);
            schluessel(k, sizeof k, i, "PIN"); kp(d->pin, sizeof d->pin, config_wert(c, k));
            if (!d->name[0]) kp(d->name, sizeof d->name, d->ip);
            if (zahl_lesen(config_wert(c, "STANDARD"), 1) == i + 1) g_std = g_n;
            g_n++;
        }
        if (g_std < 0 && g_n > 0) g_std = 0;
    } else if (config_laden(DAT_PFAD, c) == 0 && config_wert(c, "IP") && config_wert(c, "IP")[0]) {   /* alte Einzelkonfiguration */
        struct dv_drucker* d = &g_l[0];
        memset(d, 0, sizeof *d);
        kp(d->name, sizeof d->name, "Netzwerkdrucker");
        kp(d->ip, sizeof d->ip, config_wert(c, "IP"));
        d->port = (uint16_t)zahl_lesen(config_wert(c, "PORT"), 631);
        kp(d->pfad, sizeof d->pfad, config_wert(c, "PFAD")); if (!d->pfad[0]) kp(d->pfad, sizeof d->pfad, "/ipp/print");
        const char* f = config_wert(c, "FORMAT");
        if (f && (f[0] | 32) == 'p' && (f[1] | 32) == 'd') d->format = DV_FORMAT_PDF;
        else if (f && (f[0] | 32) == 'p' && (f[1] | 32) == 'w') d->format = DV_FORMAT_PWG;
        g_n = 1; g_std = 0;
    }
    kfree(c);
}
int dv_anzahl(void) { dv_laden(); return g_n; }
struct dv_drucker* dv_get(int i) { dv_laden(); return (i >= 0 && i < g_n) ? &g_l[i] : 0; }
int dv_standard(void) { dv_laden(); return g_std >= 0 && g_std < g_n ? g_std : (g_n > 0 ? 0 : -1); }
int dv_hinzufuegen(const struct dv_drucker* d) {
    dv_laden();
    for (int i = 0; i < g_n; i++)
        if (strcmp(g_l[i].ip, d->ip) == 0 && g_l[i].port == d->port && strcmp(g_l[i].pfad, d->pfad) == 0 && g_l[i].tls == d->tls) { g_l[i] = *d; return i; }
    if (g_n >= DV_MAX) return -1;
    g_l[g_n] = *d;
    if (g_n == 0) g_std = 0;
    return g_n++;
}
void dv_entfernen(int i) {
    dv_laden();
    if (i < 0 || i >= g_n) return;
    for (int k = i; k + 1 < g_n; k++) g_l[k] = g_l[k + 1];
    g_n--;
    if (g_std == i) g_std = g_n > 0 ? 0 : -1; else if (g_std > i) g_std--;
}
void dv_standard_setzen(int i) { dv_laden(); if (i >= 0 && i < g_n) g_std = i; }
int dv_speichern(void) {
    dv_laden();
    struct config_datei* c = (struct config_datei*)kmalloc(sizeof *c);
    if (!c) return -1;
    c->anzahl = 0;
    char t[12]; t[0] = 0; zahl(t, sizeof t, g_n); config_setzen(c, "ANZAHL", t);
    t[0] = 0; zahl(t, sizeof t, (g_std >= 0 ? g_std : 0) + 1); config_setzen(c, "STANDARD", t);
    for (int i = 0; i < g_n; i++) {
        char k[40]; const struct dv_drucker* d = &g_l[i];
        schluessel(k, sizeof k, i, "NAME"); config_setzen(c, k, d->name);
        schluessel(k, sizeof k, i, "IP"); config_setzen(c, k, d->ip);
        t[0] = 0; zahl(t, sizeof t, d->port); schluessel(k, sizeof k, i, "PORT"); config_setzen(c, k, t);
        schluessel(k, sizeof k, i, "PFAD"); config_setzen(c, k, d->pfad);
        t[0] = 0; zahl(t, sizeof t, d->tls); schluessel(k, sizeof k, i, "TLS"); config_setzen(c, k, t);
        t[0] = 0; zahl(t, sizeof t, d->format); schluessel(k, sizeof k, i, "FORMAT"); config_setzen(c, k, t);
        if (d->pin[0]) { schluessel(k, sizeof k, i, "PIN"); config_setzen(c, k, d->pin); }
    }
    vfs_mkdir("C:\\WIN95OS"); vfs_mkdir("C:\\WIN95OS\\SYSTEM");
    int r = config_speichern(LST_PFAD, c);
    kfree(c);
    return r == 0 ? 0 : -1;
}

static int hexw(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10 : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1; }
void dv_pin_hex(const uint8_t fp[32], char hex[65]) { static const char z[] = "0123456789ABCDEF"; for (int i = 0; i < 32; i++) { hex[2 * i] = z[fp[i] >> 4]; hex[2 * i + 1] = z[fp[i] & 15]; } hex[64] = 0; }
void dv_pin_anwenden(const struct dv_drucker* d) {
    if (!d->tls || strlen(d->pin) < 64) return;
    uint8_t fp[32];
    for (int i = 0; i < 32; i++) { int a = hexw(d->pin[2 * i]), b = hexw(d->pin[2 * i + 1]); if (a < 0 || b < 0) return; fp[i] = (uint8_t)(a * 16 + b); }
    http_pin_setzen(d->ip, d->port, fp);
}
int dv_pin_holen(const char* ip, uint16_t port, uint8_t fp[32], char* fehler, int fehler_max) {
    uint8_t a[4];
    if (!ip_aus_string(ip, a)) { kp(fehler, fehler_max, "Ungueltige Adresse."); return -1; }
    struct netdev* dev = netdev_default();
    if (!dev) { kp(fehler, fehler_max, "Kein Netzwerkgeraet gefunden."); return -1; }
    int h = tls_verbinden_pin(dev, a, port, 500, 0, fp);
    if (h < 0) { kp(fehler, fehler_max, "Keine verschluesselte Verbindung moeglich (Adresse, Port; oder der Drucker bietet kein IPPS an)."); return -1; }
    tls_schliessen(h, 100);
    return 0;
}

/* ═══ mDNS-Suche ═══
 * Anfrage (PTR _ipp._tcp.local und _ipps._tcp.local) an 224.0.0.251:5353, von einem anderen Quellport als 5353 aus ("Legacy-Anfrage",
 * RFC 6762 Abschnitt 6.7): die Geraete antworten dann direkt (Unicast) an uns -- ohne dass wir der Multicast-Gruppe beitreten muessen. */
#define MD_PORT 5354
#define MD_FUNDE 16
static struct dv_fund g_f[MD_FUNDE];
static int g_fn;
static volatile int g_such_an;
static uint64_t g_such_start, g_such_letzt;
static int g_such_sendungen;
static volatile int g_neu;

struct md_rr { char name[96]; uint16_t typ; uint8_t quelle[4]; };
/* Namen lesen (mit Kompression); Rueckgabe: Position nach dem Namen im Originalstrom, -1 = Fehler */
static int md_name(const uint8_t* m, int len, int pos, char* out, int om) {
    int o = 0, weiter = -1, sprung = 0;
    while (pos < len) {
        int l = m[pos];
        if (l == 0) { pos++; break; }
        if ((l & 0xC0) == 0xC0) {
            if (pos + 1 >= len) return -1;
            if (weiter < 0) weiter = pos + 2;
            pos = ((l & 0x3F) << 8) | m[pos + 1];
            if (++sprung > 16) return -1;
            continue;
        }
        if (l > 63 || pos + 1 + l > len) return -1;
        if (o && o < om - 1) out[o++] = '.';
        for (int i = 0; i < l && o < om - 1; i++) out[o++] = (char)m[pos + 1 + i];
        pos += 1 + l;
    }
    out[o] = 0;
    return weiter >= 0 ? weiter : pos;
}

struct md_srv { char name[96]; char ziel[64]; uint16_t port; };
struct md_txt { char name[96]; char rp[56]; char ty[48]; char pdl[64]; };
struct md_a { char name[64]; uint8_t ip[4]; };
struct md_ptr { char instanz[96]; int tls; uint8_t quelle[4]; };
static struct md_srv s_srv[24]; static int s_nsrv;
static struct md_txt s_txt[24]; static int s_ntxt;
static struct md_a s_a[24]; static int s_na;
static struct md_ptr s_ptr[24]; static int s_nptr;

static int gleich_ci(const char* a, const char* b) { for (;; a++, b++) { char x = *a, y = *b; if (x >= 'A' && x <= 'Z') x = (char)(x + 32); if (y >= 'A' && y <= 'Z') y = (char)(y + 32); if (x != y) return 0; if (!x) return 1; } }
static int endet_mit(const char* s, const char* e) { int a = (int)strlen(s), b = (int)strlen(e); return a >= b && gleich_ci(s + a - b, e); }

static void md_verarbeiten(const uint8_t quell_ip[4], const uint8_t* m, uint16_t len) {
    if (len < 12) return;
    int an = (m[6] << 8) | m[7], ns = (m[8] << 8) | m[9], ar = (m[10] << 8) | m[11], qd = (m[4] << 8) | m[5];
    int pos = 12; char nm[96];
    for (int i = 0; i < qd; i++) { pos = md_name(m, len, pos, nm, sizeof nm); if (pos < 0) return; pos += 4; }
    int rr = an + ns + ar; if (rr > 60) rr = 60;
    for (int i = 0; i < rr; i++) {
        pos = md_name(m, len, pos, nm, sizeof nm);
        if (pos < 0 || pos + 10 > len) return;
        int typ = (m[pos] << 8) | m[pos + 1], dl = (m[pos + 8] << 8) | m[pos + 9];
        int d = pos + 10; pos = d + dl;
        if (pos > len) return;
        if (typ == 12 && (endet_mit(nm, "_ipp._tcp.local") || endet_mit(nm, "_ipps._tcp.local")) && s_nptr < 24) {
            char ins[96];
            if (md_name(m, len, d, ins, sizeof ins) < 0) continue;
            int dup = 0; for (int k = 0; k < s_nptr; k++) if (gleich_ci(s_ptr[k].instanz, ins)) dup = 1;
            if (dup) continue;
            kp(s_ptr[s_nptr].instanz, sizeof s_ptr[0].instanz, ins);
            s_ptr[s_nptr].tls = endet_mit(nm, "_ipps._tcp.local");
            memcpy(s_ptr[s_nptr].quelle, quell_ip, 4);
            s_nptr++;
        } else if (typ == 33 && dl >= 8 && s_nsrv < 24) {
            struct md_srv* s = &s_srv[s_nsrv];
            kp(s->name, sizeof s->name, nm);
            s->port = (uint16_t)((m[d + 4] << 8) | m[d + 5]);
            if (md_name(m, len, d + 6, s->ziel, sizeof s->ziel) < 0) continue;
            s_nsrv++;
        } else if (typ == 16 && s_ntxt < 24) {
            struct md_txt* t = &s_txt[s_ntxt];
            memset(t, 0, sizeof *t); kp(t->name, sizeof t->name, nm);
            int p = d;
            while (p < d + dl) {
                int l = m[p++]; if (p + l > d + dl) break;
                char kv[80]; int k = l < 79 ? l : 79; for (int j = 0; j < k; j++) kv[j] = (char)m[p + j]; kv[k] = 0;
                if (kv[0] == 'r' && kv[1] == 'p' && kv[2] == '=') kp(t->rp, sizeof t->rp, kv + 3);
                else if (kv[0] == 't' && kv[1] == 'y' && kv[2] == '=') kp(t->ty, sizeof t->ty, kv + 3);
                else if (kv[0] == 'p' && kv[1] == 'd' && kv[2] == 'l' && kv[3] == '=') kp(t->pdl, sizeof t->pdl, kv + 4);
                p += l;
            }
            s_ntxt++;
        } else if (typ == 1 && dl == 4 && s_na < 24) {
            kp(s_a[s_na].name, sizeof s_a[0].name, nm); memcpy(s_a[s_na].ip, m + d, 4); s_na++;
        }
    }
}
static void md_zusammenfuegen(void) {
    for (int i = 0; i < s_nptr; i++) {
        const struct md_ptr* p = &s_ptr[i];
        struct dv_fund f; memset(&f, 0, sizeof f);
        const struct md_srv* sv = 0; const struct md_txt* tx = 0;
        for (int k = 0; k < s_nsrv; k++) if (gleich_ci(s_srv[k].name, p->instanz)) sv = &s_srv[k];
        for (int k = 0; k < s_ntxt; k++) if (gleich_ci(s_txt[k].name, p->instanz)) tx = &s_txt[k];
        uint8_t ip[4]; memcpy(ip, p->quelle, 4);
        if (sv) for (int k = 0; k < s_na; k++) if (gleich_ci(s_a[k].name, sv->ziel)) memcpy(ip, s_a[k].ip, 4);
        /* Dienstname: erstes Etikett der Instanz */
        char nm[48]; int o = 0; for (int k = 0; p->instanz[k] && k < 47; k++) { if (p->instanz[k] == '.' && p->instanz[k + 1] == '_') break; nm[o++] = p->instanz[k]; } nm[o] = 0;
        kp(f.name, sizeof f.name, nm);
        ip_zu_string(ip, f.ip);
        f.port = sv ? sv->port : (p->tls ? 443 : 631);
        f.tls = p->tls;
        f.pfad[0] = '/'; f.pfad[1] = 0;
        if (tx && tx->rp[0]) { kp(f.pfad, sizeof f.pfad, tx->rp[0] == '/' ? "" : "/"); ap(f.pfad, sizeof f.pfad, tx->rp); } else kp(f.pfad, sizeof f.pfad, "/ipp/print");
        if (tx) { kp(f.modell, sizeof f.modell, tx->ty); kp(f.formate, sizeof f.formate, tx->pdl); }
        int dup = 0;
        for (int k = 0; k < g_fn; k++) if (strcmp(g_f[k].ip, f.ip) == 0 && g_f[k].port == f.port && g_f[k].tls == f.tls) { dup = 1; if (!g_f[k].modell[0]) kp(g_f[k].modell, sizeof f.modell, f.modell); }
        if (!dup && g_fn < MD_FUNDE) { g_f[g_fn++] = f; g_neu = 1; }
    }
    for (int k = 0; k < g_fn; k++) {
        g_f[k].in_liste = 0;
        for (int i = 0; i < g_n; i++) if (strcmp(g_l[i].ip, g_f[k].ip) == 0) g_f[k].in_liste = 1;
    }
}
static void md_empfang(const uint8_t quell_ip[4], uint16_t quell_port, const uint8_t* d, uint16_t len) {
    (void)quell_port;
    if (!g_such_an) return;
    md_verarbeiten(quell_ip, d, len);
}
static int md_frage(uint8_t* o, const char* dienst) {   /* "_ipp._tcp.local" -> Name + Typ PTR + Klasse IN(QU) */
    int p = 0; const char* s = dienst;
    while (*s) { const char* e = s; while (*e && *e != '.') e++; o[p++] = (uint8_t)(e - s); for (; s < e; s++) o[p++] = (uint8_t)*s; if (*s == '.') s++; }
    o[p++] = 0; o[p++] = 0; o[p++] = 12; o[p++] = 0x80; o[p++] = 1;
    return p;
}
static void md_senden(void) {
    struct netdev* dev = netdev_default();
    const struct ip_konfig* k = ip_konfig_get();
    if (!dev || !k || !k->konfiguriert) return;
    uint8_t f[14 + 20 + 8 + 128];
    uint8_t* msg = f + 14 + 20 + 8;
    memset(msg, 0, 12);
    msg[1] = 0x42; msg[5] = 2;
    int n = 12;
    n += md_frage(msg + n, "_ipp._tcp.local");
    n += md_frage(msg + n, "_ipps._tcp.local");
    int ul = 8 + n, il = 20 + ul;
    static const uint8_t mac[6] = { 0x01, 0x00, 0x5E, 0x00, 0x00, 0xFB };
    memcpy(f, mac, 6); memcpy(f + 6, dev->mac, 6); f[12] = 8; f[13] = 0;
    uint8_t* ip = f + 14;
    ip[0] = 0x45; ip[1] = 0; ip[2] = (uint8_t)(il >> 8); ip[3] = (uint8_t)il; ip[4] = ip[5] = 0; ip[6] = ip[7] = 0; ip[8] = 255; ip[9] = 17; ip[10] = ip[11] = 0;
    memcpy(ip + 12, k->ip, 4); ip[16] = 224; ip[17] = 0; ip[18] = 0; ip[19] = 251;
    uint16_t sum = ip_pruefsumme(ip, 20); ip[10] = (uint8_t)(sum >> 8); ip[11] = (uint8_t)sum;
    uint8_t* u = ip + 20;
    u[0] = MD_PORT >> 8; u[1] = MD_PORT & 255; u[2] = 0x14; u[3] = 0xE9; u[4] = (uint8_t)(ul >> 8); u[5] = (uint8_t)ul; u[6] = u[7] = 0;
    if (dev->send(dev, f, (uint16_t)(14 + il))) { dev->tx_ok++; dev->tx_bytes += (uint64_t)(14 + il); } else dev->tx_fehl++;
}
void dv_suche_starten(void) {
    dv_laden();
    g_fn = 0; s_nsrv = s_ntxt = s_na = s_nptr = 0;
    g_such_an = 1; g_such_start = timer_get_ticks(); g_such_letzt = 0; g_such_sendungen = 0;
    udp_port_registrieren(MD_PORT, md_empfang);
    g_neu = 1;
}
int dv_suche_laeuft(void) { return g_such_an; }
int dv_fund_anzahl(void) { return g_fn; }
const struct dv_fund* dv_fund(int i) { return (i >= 0 && i < g_fn) ? &g_f[i] : 0; }
int dv_fund_uebernehmen(int i) {
    if (i < 0 || i >= g_fn) return -1;
    struct dv_drucker d; memset(&d, 0, sizeof d);
    kp(d.name, sizeof d.name, g_f[i].name); kp(d.ip, sizeof d.ip, g_f[i].ip); d.port = g_f[i].port; kp(d.pfad, sizeof d.pfad, g_f[i].pfad); d.tls = g_f[i].tls;
    int r = dv_hinzufuegen(&d);
    if (r >= 0) g_f[i].in_liste = 1;
    return r;
}

/* ═══ Abfragen im Hintergrund ═══ */
static volatile int g_aufg, g_fertig;
static int g_a_idx, g_a_job;
static struct ipp_info g_info; static int g_info_idx = -1;
static struct ipp_job g_jobs[16]; static int g_jobs_n = -1, g_jobs_idx = -1;
static char g_msg[96];

static void aufg_task(void) {
    kernel_lock();
    struct dv_drucker* d = dv_get(g_a_idx);
    struct netdev* dev = netdev_default();
    if (d && dev) {
        dv_pin_anwenden(d);
        ipp_tls_setzen(d->tls);
        if (g_aufg == DV_AUFG_STATUS) { ipp_info_lesen(dev, d->ip, d->port, d->pfad, &g_info); g_info_idx = g_a_idx; }
        else if (g_aufg == DV_AUFG_JOBS) { g_jobs_n = ipp_jobs_lesen(dev, d->ip, d->port, d->pfad, g_jobs, 16); g_jobs_idx = g_a_idx; }
        else if (g_aufg == DV_AUFG_ABBRECHEN) {
            g_msg[0] = 0;
            if (ipp_job_abbrechen(dev, d->ip, d->port, d->pfad, g_a_job, g_msg, sizeof g_msg) == 0) kp(g_msg, sizeof g_msg, "Auftrag abgebrochen.");
            g_jobs_n = ipp_jobs_lesen(dev, d->ip, d->port, d->pfad, g_jobs, 16); g_jobs_idx = g_a_idx;
        }
        ipp_tls_setzen(0);
    } else { if (g_aufg == DV_AUFG_STATUS) { memset(&g_info, 0, sizeof g_info); g_info_idx = g_a_idx; } else { g_jobs_n = -1; g_jobs_idx = g_a_idx; } }
    netdev_bg_task_setzen(-1);
    g_aufg = 0; g_fertig = 1;
    kernel_unlock();
    task_exit();
}
int dv_aufgabe_laeuft(void) { return g_aufg != 0; }
int dv_aufgabe(int art, int idx, int job_id) {
    if (g_aufg || netdev_bg_task_belegt()) return 0;
    g_aufg = art; g_a_idx = idx; g_a_job = job_id; g_fertig = 0; g_msg[0] = 0;
    netdev_bg_abbrechen(0);
    int tid = task_create_kernel("drucker_bg", aufg_task);
    if (tid < 0) { g_aufg = 0; return 0; }
    netdev_bg_task_setzen(tid);
    return 1;
}
const struct ipp_info* dv_info(int* idx) { if (idx) *idx = g_info_idx; return &g_info; }
const struct ipp_job* dv_jobs(int* n, int* idx) { if (n) *n = g_jobs_n; if (idx) *idx = g_jobs_idx; return g_jobs; }
const char* dv_meldung(void) { return g_msg; }

int dv_tick(void) {
    int geaendert = 0;
    if (g_such_an) {
        uint64_t jetzt = timer_get_ticks();
        if (g_such_sendungen < 3 && (g_such_sendungen == 0 || jetzt - g_such_letzt >= 100)) { md_senden(); g_such_letzt = jetzt; g_such_sendungen++; }
        if (jetzt - g_such_start >= 450) {
            g_such_an = 0; udp_port_freigeben(MD_PORT);
            md_zusammenfuegen(); geaendert = 1;
        } else md_zusammenfuegen();
    }
    if (g_neu) { g_neu = 0; geaendert = 1; }
    if (g_fertig) { g_fertig = 0; geaendert = 1; }
    return geaendert;
}
