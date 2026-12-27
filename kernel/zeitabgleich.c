/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include <stdint.h>
#include "zeitabgleich.h"
#include "config.h"
#include "konten.h"
#include "rtc.h"
#include "udp.h"
#include "dns.h"
#include "ip.h"
#include "netdev.h"
#include "timer.h"
#include "task.h"
#include "smp_lock.h"
#include "serial.h"
#include "string.h"

/* Siehe zeitabgleich.h. */

#define ZEIT_CFG        "C:\\WIN95OS\\SYSTEM\\ZEIT.CFG"
#define NTP_PORT        123
#define NTP_LOKAL       50123
#define NTP_1900_1970   2208988800ULL
#define TICKS_JE_S      100ULL

static int g_geladen = 0, g_an = 0;
static int g_sekunden;   /* Sekunden in der Taskleisten-Uhr, Vorgabe aus */
static char g_server[64] = "pool.ntp.org";
static volatile int g_laeuft = 0;
static int g_faellig_sofort = 0;
static uint64_t g_naechster = 0;          /* timer-Ticks */
static char g_status[96] = "";

/* Antwort aus dem UDP-Handler */
static volatile int g_antwort_da = 0;
static uint8_t g_antwort[48];
static uint32_t g_kennung_hi, g_kennung_lo;

static void laden(void) {
    if (g_geladen) return;
    g_geladen = 1;
    static struct config_datei c;
    struct config_datei* cfg = &c;
    if (config_laden(ZEIT_CFG, cfg) != 0) return;
    g_an = config_wert_zahl(cfg, "AUTOMATISCH", 0) ? 1 : 0;
    g_sekunden = config_wert_zahl(cfg, "SEKUNDEN", 0) ? 1 : 0;
    const char* s = config_wert(cfg, "SERVER");
    if (s && s[0]) {
        int i = 0;
        while (s[i] && i < (int)sizeof(g_server) - 1) { g_server[i] = s[i]; i++; }
        while (i > 0 && (g_server[i - 1] == ' ' || g_server[i - 1] == '\r' || g_server[i - 1] == '\t')) i--;   /* Zeilenende von Hand bearbeiteter Dateien */
        g_server[i] = 0;
        if (!g_server[0]) { const char* d = "pool.ntp.org"; int k = 0; while (d[k]) { g_server[k] = d[k]; k++; } g_server[k] = 0; }
    }
}

static void speichern(void) {
    static struct config_datei c;
    memset(&c, 0, sizeof c);
    config_setzen_zahl(&c, "AUTOMATISCH", g_an);
    config_setzen_zahl(&c, "SEKUNDEN", g_sekunden);
    config_setzen(&c, "SERVER", g_server);
    config_speichern(ZEIT_CFG, &c);
}

int zeitabgleich_an(void) { laden(); return g_an; }
int uhr_sekunden_an(void) { laden(); return g_sekunden; }
void uhr_sekunden_setzen(int an) { laden(); g_sekunden = an ? 1 : 0; speichern(); }
int zeitabgleich_laeuft(void) { return g_laeuft; }
const char* zeitabgleich_status(void) { return g_status; }
const char* zeitabgleich_server(void) { laden(); return g_server; }

static void status_setzen(const char* a, const char* b) {
    int p = 0;
    while (a && *a && p < (int)sizeof(g_status) - 1) g_status[p++] = *a++;
    while (b && *b && p < (int)sizeof(g_status) - 1) g_status[p++] = *b++;
    g_status[p] = 0;
    if (g_status[0]) { serial_debug_print("[zeit] "); serial_debug_print(g_status); serial_debug_print("\n"); }
}

void zeitabgleich_setzen(int an) {
    laden();
    g_an = an ? 1 : 0;
    speichern();
    if (g_an) { g_faellig_sofort = 1; status_setzen("Abgleich wird gestartet...", 0); }
    else status_setzen("", 0);
}

/* ─── Kalender ─── */

static int64_t tage_seit_1970(int64_t j, int m, int t) {   /* H. Hinnant, days_from_civil */
    j -= m <= 2;
    int64_t era = (j >= 0 ? j : j - 399) / 400;
    int64_t yoe = j - era * 400;
    int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + t - 1;
    int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

static void datum_aus_tagen(int64_t z, int* j, int* m, int* t) {   /* civil_from_days */
    z += 719468;
    int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    int64_t doe = z - era * 146097;
    int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int64_t y = yoe + era * 400;
    int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    int64_t mp = (5 * doy + 2) / 153;
    *t = (int)(doy - (153 * mp + 2) / 5 + 1);
    *m = (int)(mp < 10 ? mp + 3 : mp - 9);
    *j = (int)(y + (*m <= 2));
}

/* Letzter Sonntag eines Monats, 01:00 UTC, als Unix-Sekunden. */
static int64_t letzter_sonntag(int jahr, int monat) {
    int64_t erster_naechster = tage_seit_1970(jahr, monat + 1, 1);
    int64_t letzter = erster_naechster - 1;
    int wt = (int)((letzter + 4) % 7);   /* 1970-01-01 war Donnerstag (4); 0 = Sonntag */
    if (wt < 0) wt += 7;
    return (letzter - wt) * 86400 + 3600;
}

/* Versatz Ortszeit - UTC in Sekunden fuer den Zeitpunkt utc. */
static int64_t versatz(int64_t utc, char* name, int max) {
    static struct systemdaten sys;
    const char* tz = "";
    if (konten_laden(SYSTEM_DAT_PFAD, &sys) == 0) tz = sys.zeitzone;
    if (tz[0] == 'U' && tz[1] == 'T' && tz[2] == 'C' && (tz[3] == '+' || tz[3] == '-')) {
        int vz = tz[3] == '-' ? -1 : 1, h = 0, mi = 0, i = 4;
        while (tz[i] >= '0' && tz[i] <= '9') h = h * 10 + (tz[i++] - '0');
        if (tz[i] == ':') { i++; while (tz[i] >= '0' && tz[i] <= '9') mi = mi * 10 + (tz[i++] - '0'); }
        if (h <= 14 && mi < 60) {
            int p = 0; while (tz[p] && p < max - 1) { name[p] = tz[p]; p++; } name[p] = 0;
            return vz * (h * 3600 + mi * 60);
        }
    }
    int j, m, t;
    datum_aus_tagen(utc / 86400, &j, &m, &t);
    int sommer = utc >= letzter_sonntag(j, 3) && utc < letzter_sonntag(j, 10);
    const char* n = sommer ? "MESZ" : "MEZ";
    int p = 0; while (n[p] && p < max - 1) { name[p] = n[p]; p++; } name[p] = 0;
    return sommer ? 7200 : 3600;
}

/* ─── SNTP ─── */

/* SERVER darf auch eine Adresse wie 192.168.1.1 sein (eigener Router/Zeitserver). */
static int ip_aus_text(const char* s, uint8_t ip[4]) {
    for (int i = 0; i < 4; i++) {
        int v = 0, n = 0;
        while (*s >= '0' && *s <= '9' && n < 4) { v = v * 10 + (*s++ - '0'); n++; }
        if (!n || v > 255) return 0;
        ip[i] = (uint8_t)v;
        if (i < 3) { if (*s != '.') return 0; s++; }
    }
    return *s == 0;
}

static void ntp_antwort(const uint8_t quell_ip[4], uint16_t quell_port, const uint8_t* d, uint16_t len) {
    (void)quell_ip;
    if (quell_port != NTP_PORT || len < 48 || g_antwort_da) return;
    memcpy(g_antwort, d, 48);
    g_antwort_da = 1;
}

static uint32_t be32(const uint8_t* p) { return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]; }
static void zahl2(char* o, int v) { o[0] = (char)('0' + (v / 10) % 10); o[1] = (char)('0' + v % 10); }

/* Ein Abgleich. 1 = gestellt, 0 = gescheitert (Status gesetzt). */
static int abgleichen(void) {
    struct netdev* dev = netdev_default();
    const struct ip_konfig* k = ip_konfig_get();
    if (!dev || !k || !k->konfiguriert) { status_setzen("Kein Netzwerk - Abgleich spaeter.", 0); return 0; }
    uint8_t ip[4];
    if (!ip_aus_text(g_server, ip) && !dns_aufloesen(dev, g_server, ip)) { status_setzen("Zeitserver nicht gefunden: ", g_server); return 0; }

    uint8_t p[48];
    memset(p, 0, sizeof p);
    p[0] = (0 << 6) | (4 << 3) | 3;          /* LI 0, Version 4, Modus 3 (Client) */
    /* Sendezeitstempel = unsere Kennung (RFC 4330: der Server gibt ihn als "Originate" zurueck) */
    g_kennung_hi = (uint32_t)timer_get_ticks() ^ 0x5A17C0DEu;
    g_kennung_lo = (uint32_t)(timer_get_ticks() * 2654435761u);
    p[40] = (uint8_t)(g_kennung_hi >> 24); p[41] = (uint8_t)(g_kennung_hi >> 16); p[42] = (uint8_t)(g_kennung_hi >> 8); p[43] = (uint8_t)g_kennung_hi;
    p[44] = (uint8_t)(g_kennung_lo >> 24); p[45] = (uint8_t)(g_kennung_lo >> 16); p[46] = (uint8_t)(g_kennung_lo >> 8); p[47] = (uint8_t)g_kennung_lo;

    if (!udp_port_registrieren(NTP_LOKAL, ntp_antwort)) { status_setzen("Abgleich gerade nicht moeglich (Port belegt).", 0); return 0; }
    int ok = 0;
    uint64_t t_senden = 0, t_empfang = 0;
    for (int versuch = 0; versuch < 3 && !ok; versuch++) {
        g_antwort_da = 0;
        t_senden = timer_get_ticks();
        if (!udp_senden(dev, ip, NTP_PORT, NTP_LOKAL, p, sizeof p)) continue;
        while (timer_get_ticks() - t_senden < 150) {
            netdev_poll_alle();
            timer_lebenszeichen();
            if (g_antwort_da) { t_empfang = timer_get_ticks(); ok = 1; break; }
        }
    }
    udp_port_freigeben(NTP_LOKAL);
    if (!ok) { status_setzen("Keine Antwort vom Zeitserver ", g_server); return 0; }

    const uint8_t* a = g_antwort;
    int li = a[0] >> 6, modus = a[0] & 7, stratum = a[1];
    if (modus != 4 || stratum < 1 || stratum > 15 || li == 3 ||
        be32(a + 24) != g_kennung_hi || be32(a + 28) != g_kennung_lo) {
        status_setzen("Antwort ungueltig - Uhr nicht veraendert.", 0);
        return 0;
    }
    uint64_t ntp_s = be32(a + 40);
    uint32_t frac = be32(a + 44);
    if (ntp_s < NTP_1900_1970) { status_setzen("Antwort ungueltig - Uhr nicht veraendert.", 0); return 0; }
    /* halbe Laufzeit draufrechnen (grob, Ticks zu 10 ms) und auf die naechste volle Sekunde runden */
    uint64_t halbe_ms = (t_empfang - t_senden) * 10ULL / 2ULL;
    uint64_t ms = (uint64_t)(((uint64_t)frac * 1000ULL) >> 32) + halbe_ms;
    int64_t utc = (int64_t)(ntp_s - NTP_1900_1970) + (int64_t)(ms / 1000ULL) + ((ms % 1000ULL) >= 500 ? 1 : 0);

    char zn[16];
    int64_t lokal = utc + versatz(utc, zn, sizeof zn);
    int j, m, t;
    datum_aus_tagen(lokal / 86400, &j, &m, &t);
    int64_t sek = lokal % 86400;
    if (j < 2024 || j > 2099) { status_setzen("Zeitangabe unplausibel - Uhr nicht veraendert.", 0); return 0; }

    struct rtc_time alt, neu;
    rtc_read(&alt);
    neu.year = (uint16_t)j; neu.month = (uint8_t)m; neu.day = (uint8_t)t;
    neu.hours = (uint8_t)(sek / 3600); neu.minutes = (uint8_t)((sek / 60) % 60); neu.seconds = (uint8_t)(sek % 60);
    int64_t alt_s = tage_seit_1970(alt.year, alt.month, alt.day) * 86400 + alt.hours * 3600 + alt.minutes * 60 + alt.seconds;
    int64_t diff = lokal - alt_s;
    if (diff != 0 && rtc_write(&neu) != 0) { status_setzen("Uhr liess sich nicht stellen.", 0); return 0; }

    /* "Zuletzt gestellt: 2026-11-15 13:20:05 MEZ (um +3 s)" */
    char s[96]; int q = 0;
    const char* v = "Abgeglichen: "; while (*v) s[q++] = *v++;
    s[q++] = (char)('0' + j / 1000); s[q++] = (char)('0' + (j / 100) % 10); zahl2(s + q, j % 100); q += 2; s[q++] = '-';
    zahl2(s + q, m); q += 2; s[q++] = '-'; zahl2(s + q, t); q += 2; s[q++] = ' ';
    zahl2(s + q, neu.hours); q += 2; s[q++] = ':'; zahl2(s + q, neu.minutes); q += 2; s[q++] = ':'; zahl2(s + q, neu.seconds); q += 2;
    s[q++] = ' '; for (int i = 0; zn[i]; i++) s[q++] = zn[i];
    if (diff == 0) { v = " (stimmte)"; while (*v) s[q++] = *v++; }
    else {
        v = " ("; while (*v) s[q++] = *v++;
        s[q++] = diff > 0 ? '+' : '-';
        uint64_t d = (uint64_t)(diff > 0 ? diff : -diff);
        const char* einh = " s)";
        if (d >= 86400 * 2) { d /= 86400; einh = " Tage)"; }
        else if (d >= 7200) { d /= 3600; einh = " Std.)"; }
        else if (d >= 120) { d /= 60; einh = " min)"; }
        char z[20]; int n = 0; do { z[n++] = (char)('0' + d % 10); d /= 10; } while (d && n < 19);
        while (n) s[q++] = z[--n];
        while (*einh) s[q++] = *einh++;
    }
    s[q] = 0;
    status_setzen(s, 0);
    return 1;
}

static void abgleich_task(void) {
    kernel_lock();
    int tid = task_current_id();
    netdev_koop_anmelden(tid);
    int ok = abgleichen();
    g_naechster = timer_get_ticks() + (ok ? 6ULL * 3600ULL : 5ULL * 60ULL) * TICKS_JE_S;
    netdev_koop_abmelden(tid);
    g_laeuft = 0;
    { extern void wm_mark_dirty(void); wm_mark_dirty(); }   /* Uhr-Applet zeigt den neuen Stand */
    kernel_unlock();
    task_exit();
}

void zeitabgleich_tick(void) {
    laden();
    if (!g_an || g_laeuft) return;
    uint64_t jetzt = timer_get_ticks();
    if (!g_faellig_sofort) {
        if (g_naechster == 0) {   /* nach dem Start: sobald eine IP-Adresse da ist (fruehestens nach ~10 s) */
            const struct ip_konfig* k = ip_konfig_get();
            if (jetzt < 1000 || !k || !k->konfiguriert) return;
        } else if (jetzt < g_naechster) return;
    }
    g_faellig_sofort = 0;
    g_laeuft = 1;
    serial_debug_print("[zeit] Abgleich mit ");
    serial_debug_print(g_server);
    serial_debug_print("\n");
    if (task_create_kernel("zeitabgleich", abgleich_task) < 0) {
        g_laeuft = 0;
        g_naechster = jetzt + 60ULL * TICKS_JE_S;
    }
}

/* Dez 2026: aktuelle Zeit als UTC-Sekunden seit 1970 plus Zeitzonenversatz in Minuten (fuer die Retro Watch, uhr.c).
 * Die CMOS-Uhr zeigt Ortszeit; die Umrechnung nutzt dieselbe Regel wie der Zeitabgleich (ZEITZONE aus SYSTEM.DAT). */
void zeit_jetzt_utc(uint32_t* unix_s, int* versatz_min) {
    struct rtc_time t; rtc_read(&t);
    int64_t lokal = tage_seit_1970(t.year, t.month, t.day) * 86400 + t.hours * 3600 + t.minutes * 60 + t.seconds;
    char nm[16];
    int64_t v = versatz(lokal - 3600, nm, sizeof nm);      /* erste Naeherung */
    int64_t utc = lokal - v;
    v = versatz(utc, nm, sizeof nm);
    utc = lokal - v;
    *unix_s = (uint32_t)utc; *versatz_min = (int)(v / 60);
}
