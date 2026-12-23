/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * Win95OS - HTTP-Zwischenspeicher (RFC 9111), im Arbeitsspeicher, fuer die laufende Sitzung.
 *
 * Vorher wurde jede Datei bei jedem Aufruf neu geholt (Stylesheets, Skripte, Bilder beim Seitenwechsel, Zurueck,
 * Neuladen). Jetzt merkt sich http_get() vollstaendige 200-Antworten auf GET und beantwortet spaetere Abrufe derselben
 * Adresse daraus:
 *  - frisch (Cache-Control max-age/s-maxage abzueglich Age, sonst Expires minus Date, sonst bei Last-Modified 10 % des
 *    Alters wie Chromium, hoechstens 1 Tag): ohne Netz;
 *  - veraltet oder "no-cache": bedingte Anfrage (If-None-Match/If-Modified-Since), bei 304 aus dem Speicher;
 *  - nicht gespeichert: no-store, Vary (ausser Accept-Encoding; gespeichert wird entpackt), Range-/Authorization-
 *    Anfragen, abgeschnittene Antworten, Antworten groesser als ein Viertel des Budgets.
 * Budget: 1/16 des Kernel-Heaps (4 bis 64 MB), aelteste Eintraege fliegen zuerst (LRU).
 * Nicht: Speicherung auf der Platte (Chromium behaelt den Cache ueber Neustarts), heuristische Frische ohne Last-Modified,
 * stale-while-revalidate, Teilantworten (206).
 *
 * Alle Funktionen geben die Kontrolle nicht ab (kein task_yield): sie laufen unter der Kernel-Sperre des Aufrufers.
 */
#include "httpcache.h"
#include "heap.h"
#include "string.h"
#include "timer.h"

#define HC_MAX_EINTRAEGE 1024
#define HC_URL_MAX 1024

struct hc_eintrag {
    int benutzt;
    uint32_t hash;
    char* url;            /* Schluessel (angefragte Adresse) */
    char* end_url;        /* Adresse nach Weiterleitungen */
    char* kopf;           /* Antwortkopf roh (CRLF-getrennt) */
    int kopf_len;
    uint8_t* koerper;
    uint32_t koerper_len;
    uint64_t gespeichert;  /* Ticks beim Speichern/letzten Bestaetigen */
    int64_t frisch_s;      /* Lebensdauer in Sekunden ab gespeichert (<= 0: sofort veraltet) */
    int immer_pruefen;     /* no-cache */
    char etag[128];
    char lm[64];
    uint64_t lru;
};

static struct hc_eintrag g_hc[HC_MAX_EINTRAEGE];
static uint64_t g_hc_bytes, g_hc_lru;
static uint32_t g_hc_treffer, g_hc_bestaetigt, g_hc_neu;

static uint64_t hc_budget(void) {
    uint64_t b = heap_total_bytes() / 16;
    if (b < 4ull << 20) b = 4ull << 20;
    if (b > 64ull << 20) b = 64ull << 20;
    return b;
}

static uint32_t hc_hash(const char* s) { uint32_t h = 2166136261u; while (*s) { h ^= (uint8_t)*s++; h *= 16777619u; } return h; }
static uint64_t hc_jetzt_s(void) { return timer_get_ticks() / 100; }   /* Takt 10 ms */
static int hc_lower(int c) { return (c >= 'A' && c <= 'Z') ? c + 32 : c; }

static char* hc_dup(const char* s, int n) {
    char* d = (char*)kmalloc((size_t)n + 1);
    if (!d) return 0;
    memcpy(d, s, (size_t)n); d[n] = 0;
    return d;
}

static void hc_frei(struct hc_eintrag* e) {
    if (!e->benutzt) return;
    g_hc_bytes -= e->koerper_len + (uint64_t)e->kopf_len;
    kfree(e->url); kfree(e->end_url); kfree(e->kopf); kfree(e->koerper);
    memset(e, 0, sizeof *e);
}

/* Kopfzeile "name" suchen (ohne Gross/Klein); Wert nach ':' und Leerraum, Laenge bis Zeilenende. 0 = fehlt. */
static const char* hc_kopf(const char* k, int kl, const char* name, int* wl) {
    int nl = (int)strlen(name);
    int i = 0;
    while (i < kl) {
        int z = i;
        while (i < kl && k[i] != '\r' && k[i] != '\n') i++;
        int ze = i;
        while (i < kl && (k[i] == '\r' || k[i] == '\n')) i++;
        if (ze - z > nl && k[z + nl] == ':') {
            int ok = 1;
            for (int j = 0; j < nl; j++) if (hc_lower(k[z + j]) != name[j]) { ok = 0; break; }
            if (!ok) continue;
            int w = z + nl + 1;
            while (w < ze && (k[w] == ' ' || k[w] == '\t')) w++;
            *wl = ze - w;
            return k + w;
        }
    }
    return 0;
}

/* Direktive in Cache-Control (z. B. "max-age") -- Rueckgabe 1 wenn vorhanden, Zahlwert in *wert (-1 ohne Zahl) */
static int hc_direktive(const char* w, int wl, const char* name, long* wert) {
    int nl = (int)strlen(name);
    for (int i = 0; i + nl <= wl; i++) {
        if (i > 0 && w[i - 1] != ' ' && w[i - 1] != ',') continue;
        int ok = 1;
        for (int j = 0; j < nl; j++) if (hc_lower(w[i + j]) != name[j]) { ok = 0; break; }
        if (!ok) continue;
        int p = i + nl;
        if (p < wl && w[p] != '=' && w[p] != ',' && w[p] != ' ') continue;
        if (wert) {
            *wert = -1;
            if (p < wl && w[p] == '=') {
                p++; if (p < wl && w[p] == '"') p++;
                long v = 0; int z = 0;
                while (p < wl && w[p] >= '0' && w[p] <= '9') { v = v * 10 + (w[p] - '0'); if (v > 100000000L) v = 100000000L; p++; z = 1; }
                if (z) *wert = v;
            }
        }
        return 1;
    }
    return 0;
}

/* HTTP-Datum (IMF-fixdate "Sun, 06 Nov 1994 08:49:37 GMT", auch RFC 850 / asctime grob) in Sekunden seit 1970. -1 = unlesbar. */
static int64_t hc_datum(const char* w, int wl) {
    static const char* mon = "janfebmaraprmayjunjulaugsepoctnovdec";
    int tag = -1, monat = -1, jahr = -1, h = -1, mi = -1, s = -1;
    int i = 0;
    while (i < wl) {
        while (i < wl && (w[i] == ' ' || w[i] == ',' || w[i] == '-')) i++;
        int a = i;
        while (i < wl && w[i] != ' ' && w[i] != ',' && w[i] != '-') i++;
        int n = i - a;
        if (n <= 0) break;
        if (n == 8 && w[a + 2] == ':' && w[a + 5] == ':') {
            h = (w[a] - '0') * 10 + (w[a + 1] - '0'); mi = (w[a + 3] - '0') * 10 + (w[a + 4] - '0'); s = (w[a + 6] - '0') * 10 + (w[a + 7] - '0');
        } else if (w[a] >= '0' && w[a] <= '9') {
            int v = 0; for (int j = a; j < i; j++) { if (w[j] < '0' || w[j] > '9') { v = -1; break; } v = v * 10 + (w[j] - '0'); }
            if (v < 0) continue;
            if (n <= 2 && tag < 0) tag = v; else if (n == 4) jahr = v; else if (n == 2 && tag >= 0 && jahr < 0) jahr = v < 70 ? 2000 + v : 1900 + v;
        } else if (n >= 3) {
            for (int m = 0; m < 12; m++)
                if (hc_lower(w[a]) == mon[m * 3] && hc_lower(w[a + 1]) == mon[m * 3 + 1] && hc_lower(w[a + 2]) == mon[m * 3 + 2]) { monat = m; break; }
        }
    }
    if (tag < 1 || monat < 0 || jahr < 1970 || h < 0) return -1;
    static const int kum[12] = { 0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334 };
    int64_t tage = (int64_t)(jahr - 1970) * 365 + (jahr - 1969) / 4 - (jahr - 1901) / 100 + (jahr - 1601) / 400;
    tage += kum[monat] + tag - 1;
    if (monat >= 2 && ((jahr % 4 == 0 && jahr % 100 != 0) || jahr % 400 == 0)) tage++;
    return tage * 86400 + h * 3600 + mi * 60 + s;
}

/* Frische und Speicherbarkeit aus einem Antwortkopf. Rueckgabe 0 = nicht speichern. */
static int hc_bewerten(const char* k, int kl, int64_t* frisch, int* immer) {
    int wl; const char* w;
    *frisch = 0; *immer = 0;
    long v;
    w = hc_kopf(k, kl, "cache-control", &wl);
    if (w) {
        if (hc_direktive(w, wl, "no-store", 0)) return 0;
        if (hc_direktive(w, wl, "no-cache", 0)) *immer = 1;
    }
    {   /* Vary: nur Accept-Encoding (wir speichern entpackt) */
        const char* vy = hc_kopf(k, kl, "vary", &wl);
        if (vy) {
            int i = 0;
            while (i < wl) {
                while (i < wl && (vy[i] == ' ' || vy[i] == ',')) i++;
                int a = i; while (i < wl && vy[i] != ',' && vy[i] != ' ') i++;
                int n = i - a;
                if (n <= 0) continue;
                static const char ae[] = "accept-encoding";
                int ok = n == 15;
                for (int j = 0; ok && j < 15; j++) if (hc_lower(vy[a + j]) != ae[j]) ok = 0;
                if (!ok) return 0;
            }
        }
    }
    int64_t alter = 0;
    { const char* a = hc_kopf(k, kl, "age", &wl); if (a) { long x = 0; for (int i = 0; i < wl && a[i] >= '0' && a[i] <= '9'; i++) x = x * 10 + (a[i] - '0'); alter = x; } }
    w = hc_kopf(k, kl, "cache-control", &wl);
    if (w && hc_direktive(w, wl, "s-maxage", &v) && v >= 0) { *frisch = v - alter; return 1; }
    if (w && hc_direktive(w, wl, "max-age", &v) && v >= 0) { *frisch = v - alter; return 1; }
    int dl, el, ll;
    const char* d = hc_kopf(k, kl, "date", &dl);
    const char* e = hc_kopf(k, kl, "expires", &el);
    int64_t dt = d ? hc_datum(d, dl) : -1;
    if (e) {
        int64_t et = hc_datum(e, el);
        if (et < 0 || dt < 0) { *frisch = 0; return 1; }   /* ungueltiges Expires = bereits abgelaufen */
        *frisch = et - dt - alter;
        return 1;
    }
    const char* lm = hc_kopf(k, kl, "last-modified", &ll);
    if (lm && dt >= 0) {
        int64_t lt = hc_datum(lm, ll);
        if (lt >= 0 && dt > lt) { int64_t f = (dt - lt) / 10; if (f > 86400) f = 86400; *frisch = f - alter; }
    }
    return 1;
}

static struct hc_eintrag* hc_finden(const char* url) {
    uint32_t h = hc_hash(url);
    for (int i = 0; i < HC_MAX_EINTRAEGE; i++)
        if (g_hc[i].benutzt && g_hc[i].hash == h && !strcmp(g_hc[i].url, url)) return &g_hc[i];
    return 0;
}

int hc_suchen(const char* url, struct hc_treffer* t) {
    memset(t, 0, sizeof *t);
    struct hc_eintrag* e = hc_finden(url);
    if (!e) return HC_FEHLT;
    e->lru = ++g_hc_lru;
    t->end_url = e->end_url; t->kopf = e->kopf; t->kopf_len = e->kopf_len;
    t->koerper = e->koerper; t->koerper_len = e->koerper_len;
    t->etag = e->etag[0] ? e->etag : 0;
    t->last_modified = e->lm[0] ? e->lm : 0;
    int64_t alter = (int64_t)(hc_jetzt_s() - e->gespeichert);
    if (!e->immer_pruefen && alter < e->frisch_s) { g_hc_treffer++; return HC_FRISCH; }
    if (!t->etag && !t->last_modified) return HC_FEHLT;   /* nicht bestaetigbar */
    return HC_PRUEFEN;
}

void hc_bestaetigt(const char* url, const char* kopf304, int kl) {
    struct hc_eintrag* e = hc_finden(url);
    if (!e) return;
    g_hc_bestaetigt++;
    e->gespeichert = hc_jetzt_s();
    int64_t f; int immer;
    if (kopf304 && kl > 0) {
        /* RFC 9111 4.3.4: Frische-Angaben der 304-Antwort ersetzen die gespeicherten; fehlen sie, gelten die alten */
        int wl;
        if (hc_kopf(kopf304, kl, "cache-control", &wl) || hc_kopf(kopf304, kl, "expires", &wl)) {
            if (hc_bewerten(kopf304, kl, &f, &immer)) { e->frisch_s = f; e->immer_pruefen = immer; }
            return;
        }
    }
    if (hc_bewerten(e->kopf, e->kopf_len, &f, &immer)) { e->frisch_s = f; e->immer_pruefen = immer; }
}

void hc_speichern(const char* url, const char* end_url, const char* kopf, int kl, const uint8_t* koerper, uint32_t n) {
    struct hc_eintrag* alt = hc_finden(url);
    if (alt) hc_frei(alt);
    int64_t f; int immer;
    if (!hc_bewerten(kopf, kl, &f, &immer)) return;
    int wl; const char* et = hc_kopf(kopf, kl, "etag", &wl);
    int ll; const char* lm = hc_kopf(kopf, kl, "last-modified", &ll);
    if (f <= 0 && !immer && !et && !lm) return;           /* sofort veraltet und nicht bestaetigbar: zwecklos */
    uint64_t budget = hc_budget();
    if ((uint64_t)n + (uint64_t)kl > budget / 4) return;
    int ul = (int)strlen(url), el = (int)strlen(end_url);
    if (ul >= HC_URL_MAX || el >= HC_URL_MAX) return;
    while (g_hc_bytes + n + (uint64_t)kl > budget) {   /* aelteste zuerst raus */
        struct hc_eintrag* o = 0;
        for (int i = 0; i < HC_MAX_EINTRAEGE; i++) if (g_hc[i].benutzt && (!o || g_hc[i].lru < o->lru)) o = &g_hc[i];
        if (!o) break;
        hc_frei(o);
    }
    struct hc_eintrag* e = 0;
    for (int i = 0; i < HC_MAX_EINTRAEGE; i++) if (!g_hc[i].benutzt) { e = &g_hc[i]; break; }
    if (!e) {
        for (int i = 0; i < HC_MAX_EINTRAEGE; i++) if (!e || g_hc[i].lru < e->lru) e = &g_hc[i];
        hc_frei(e);
    }
    e->url = hc_dup(url, ul); e->end_url = hc_dup(end_url, el); e->kopf = hc_dup(kopf, kl);
    e->koerper = (uint8_t*)kmalloc(n ? n : 1);
    if (!e->url || !e->end_url || !e->kopf || !e->koerper) {
        kfree(e->url); kfree(e->end_url); kfree(e->kopf); kfree(e->koerper); memset(e, 0, sizeof *e); return;
    }
    if (n) memcpy(e->koerper, koerper, n);
    e->benutzt = 1; e->hash = hc_hash(url); e->kopf_len = kl; e->koerper_len = n;
    e->gespeichert = hc_jetzt_s(); e->frisch_s = f; e->immer_pruefen = immer; e->lru = ++g_hc_lru;
    e->etag[0] = 0; e->lm[0] = 0;
    if (et && wl < (int)sizeof e->etag) { memcpy(e->etag, et, (size_t)wl); e->etag[wl] = 0; }
    if (lm && ll < (int)sizeof e->lm) { memcpy(e->lm, lm, (size_t)ll); e->lm[ll] = 0; }
    g_hc_bytes += n + (uint64_t)kl;
    g_hc_neu++;
}

void hc_entfernen(const char* url) { struct hc_eintrag* e = hc_finden(url); if (e) hc_frei(e); }
void hc_leeren(void) { for (int i = 0; i < HC_MAX_EINTRAEGE; i++) hc_frei(&g_hc[i]); }

void hc_statistik(uint32_t* eintraege, uint64_t* bytes, uint32_t* treffer, uint32_t* bestaetigt, uint32_t* neu) {
    uint32_t n = 0; for (int i = 0; i < HC_MAX_EINTRAEGE; i++) if (g_hc[i].benutzt) n++;
    if (eintraege) *eintraege = n;
    if (bytes) *bytes = g_hc_bytes;
    if (treffer) *treffer = g_hc_treffer;
    if (bestaetigt) *bestaetigt = g_hc_bestaetigt;
    if (neu) *neu = g_hc_neu;
}

#ifdef HC_HOST_TEST
int64_t hc_test_datum(const char* s) { return hc_datum(s, (int)strlen(s)); }
int hc_test_bewerten(const char* k, int64_t* f, int* i) { return hc_bewerten(k, (int)strlen(k), f, i); }
#endif
