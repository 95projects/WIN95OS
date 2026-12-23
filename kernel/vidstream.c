/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Win95OS - Video-Streaming per HTTP-Range. Siehe vidstream.h. */
#include "vidstream.h"
#include "videoquelle.h"
#include "http.h"
#include "netdev.h"
#include "browserbild.h"
#include "timer.h"
#include "task.h"
#include "string.h"

#ifndef VS_HLT
#define VS_HLT() __asm__ volatile("hlt")
#endif
#define VS_CHUNK   (1u << 20)
#define VS_SLOTS   8
#define VS_VORAUS  4                 /* so viele Abschnitte hinter der Lesestelle werden vorausgeholt */
#define VS_URL_MAX 4096

struct vs_slot { volatile int belegt; uint32_t chunk, len, lru; uint8_t* buf; uint64_t seiten; };   /* belegt: 0 frei, 1 wird geladen, 2 gueltig */

static struct vs_slot SL[VS_SLOTS];
static char g_url[VS_URL_MAX];
static uint64_t g_total = 0;
static volatile int g_zustand = VS_AUS, g_schliessen = 0, g_laeuft = 0, g_wartet = 0;
static volatile int g_wunsch = -1;          /* Abschnitt, auf den der Player wartet */
static volatile uint32_t g_lese_chunk = 0, g_uhr = 0;
static int g_fehlversuche = 0, g_url_neu_versucht = 0;
static uint32_t g_naechster = 0;            /* Zeit (Ticks), vor der kein neuer Versuch gemacht wird */
static char g_text[96];
volatile int* vs_stopmarke = 0;

static void txt(const char* t) { int i = 0; while (t && t[i] && i < (int)sizeof g_text - 1) { g_text[i] = t[i]; i++; } g_text[i] = 0; }
const char* vs_text(void) { return g_text; }
int vs_zustand(void) { return g_zustand; }
uint64_t vs_groesse(void) { return g_total; }
int vs_wartet(void) { return g_wartet; }

static void alles_freigeben(void) {
    for (int i = 0; i < VS_SLOTS; i++) {
        if (SL[i].buf) browserbild_puffer_frei(SL[i].buf, SL[i].seiten);
        memset(&SL[i], 0, sizeof SL[i]);
    }
}

int vs_neu(const char* url) {
    if (g_laeuft) return 0;
    if (g_zustand != VS_AUS) { alles_freigeben(); }
    int n = 0; while (url[n] && n < VS_URL_MAX - 1) { g_url[n] = url[n]; n++; } g_url[n] = 0;
    g_total = 0; g_schliessen = 0; g_wunsch = -1; g_lese_chunk = 0; g_fehlversuche = 0; g_url_neu_versucht = 0; g_naechster = 0;
    g_zustand = VS_SONDIERT; txt("Verbinde ...");
    return 1;
}

void vs_schliessen(void) {
    g_schliessen = 1;
    g_zustand = VS_AUS;                 /* wartende Leser kehren mit Fehler zurueck */
    if (!g_laeuft) { alles_freigeben(); g_schliessen = 0; }     /* sonst gibt vs_abruf_noetig() frei, sobald der Abruf zurueck ist */
}

static struct vs_slot* suche(uint32_t c) {
    for (int i = 0; i < VS_SLOTS; i++) if (SL[i].belegt == 2 && SL[i].chunk == c) return &SL[i];
    return 0;
}

int vs_lese(void* ctx, uint64_t pos, void* buf, uint32_t n) {
    (void)ctx;
    if (g_zustand != VS_BEREIT && g_zustand != VS_SONDIERT) return 1;
    if (pos + n > g_total) return 1;
    uint8_t* o = (uint8_t*)buf;
    g_lese_chunk = (uint32_t)(pos / VS_CHUNK);
    while (n) {
        uint32_t c = (uint32_t)(pos / VS_CHUNK), off = (uint32_t)(pos % VS_CHUNK);
        struct vs_slot* s;
        while (!(s = suche(c))) {
            if (g_zustand != VS_BEREIT || (vs_stopmarke && *vs_stopmarke)) { g_wartet = 0; return 1; }
            g_wunsch = (int)c; g_wartet = 1;
            task_yield(); VS_HLT();
        }
        g_wartet = 0;
        uint32_t k = s->len - off; if (k > n) k = n;
        if (off >= s->len) return 1;
        memcpy(o, s->buf + off, k);
        s->lru = ++g_uhr;
        o += k; pos += k; n -= k;
    }
    return 0;
}

uint32_t vs_geladen_prozent(void) {
    if (!g_total) return 0;
    uint64_t b = 0; for (int i = 0; i < VS_SLOTS; i++) if (SL[i].belegt == 2) b += SL[i].len;
    uint64_t p = b * 100 / g_total; return p > 100 ? 100 : (uint32_t)p;
}

/* Slot fuer Abschnitt c: frei, sonst ein Abschnitt weit hinter der Lesestelle, sonst einer weit davor. -1 = keiner. */
static int slot_fuer(uint32_t c) {
    for (int i = 0; i < VS_SLOTS; i++) if (!SL[i].belegt) return i;
    int best = -1; uint32_t bl = g_lese_chunk;
    for (int i = 0; i < VS_SLOTS; i++) {       /* hinter der Lesestelle (mit Abstand 2: Ton und Bild lesen leicht versetzt) */
        if (SL[i].belegt != 2) continue;
        if (SL[i].chunk + 2 <= g_lese_chunk && (best < 0 || SL[i].chunk < SL[best].chunk)) best = i;
    }
    if (best >= 0) return best;
    for (int i = 0; i < VS_SLOTS; i++) {       /* weit voraus, weiter als der gewuenschte */
        if (SL[i].belegt != 2) continue;
        if (SL[i].chunk > c && SL[i].chunk > bl + VS_VORAUS && (best < 0 || SL[i].chunk > SL[best].chunk)) best = i;
    }
    if (best >= 0) return best;
    /* sonst den am laengsten nicht gelesenen, aber nie die Lesestelle selbst */
    uint32_t alt = 0xFFFFFFFFu;
    for (int i = 0; i < VS_SLOTS; i++) {
        if (SL[i].belegt != 2 || SL[i].chunk == g_lese_chunk || SL[i].chunk == c) continue;
        if (SL[i].lru < alt) { alt = SL[i].lru; best = i; }
    }
    return best;
}

/* Naechster Abschnitt: -1 = keiner */
static int naechster_abschnitt(void) {
    if (g_zustand == VS_SONDIERT) return 0;
    if (g_zustand != VS_BEREIT) return -1;
    uint32_t nchunks = (uint32_t)((g_total + VS_CHUNK - 1) / VS_CHUNK);
    if (g_wunsch >= 0 && (uint32_t)g_wunsch < nchunks && !suche((uint32_t)g_wunsch)) return g_wunsch;
    for (uint32_t k = 0; k <= VS_VORAUS; k++) {
        uint32_t c = g_lese_chunk + k;
        if (c >= nchunks) break;
        if (!suche(c) && slot_fuer(c) >= 0) return (int)c;
    }
    return -1;
}

int vs_abruf_noetig(void) {
    if (g_schliessen && !g_laeuft) { alles_freigeben(); g_schliessen = 0; return 0; }
    if (g_laeuft || g_schliessen) return 0;
    if (g_zustand != VS_SONDIERT && g_zustand != VS_BEREIT) return 0;
    if ((int32_t)((uint32_t)timer_get_ticks() - g_naechster) < 0) return 0;
    return naechster_abschnitt() >= 0;
}

static int zahl_nach(const char* s, uint64_t* v) { int n = 0; uint64_t r = 0; while (s[n] >= '0' && s[n] <= '9') { r = r * 10 + (uint64_t)(s[n] - '0'); n++; } *v = r; return n; }
/* "Content-Range: bytes a-b/total" -> total (0 = unbekannt) */
static uint64_t gesamt_aus_kopf(void) {
    static char k[2048]; int l = http_antwort_kopf(k, (int)sizeof k);
    for (int i = 0; i + 14 < l; i++) {
        const char* p = k + i; const char* h = "content-range:"; int j = 0;
        while (h[j] && ((p[j] | 0x20) == h[j])) j++;
        if (h[j]) continue;
        p += 14; while (*p == ' ') p++;
        if (!((p[0] | 0x20) == 'b' && (p[1] | 0x20) == 'y')) return 0;
        while (*p && *p != '/' && *p != '\r' && *p != '\n') p++;
        if (*p != '/') return 0;
        uint64_t t; if (!zahl_nach(p + 1, &t)) return 0;
        return t;
    }
    return 0;
}

static void fehlschlag(int abbruch, const char* text) {
    g_naechster = (uint32_t)timer_get_ticks() + 150;
    if (abbruch) return;                    /* Seite hat das Netz gebraucht: spaeter nochmal, kein Fehlversuch */
    if (++g_fehlversuche >= 3) { g_zustand = VS_FEHLER; txt(text); }
}

/* Holt EINEN Abschnitt (laeuft im Hintergrund-Task des Browsers) */
void vs_abrufen(void) {
    g_laeuft = 1;
    int c = naechster_abschnitt();
    if (c < 0) { g_laeuft = 0; return; }
    int sondieren = g_zustand == VS_SONDIERT;
    struct vs_slot* s = 0;
    int si = slot_fuer((uint32_t)c);
    if (si < 0) { g_laeuft = 0; return; }
    s = &SL[si];
    if (!s->buf) {
        s->buf = (uint8_t*)browserbild_puffer(VS_CHUNK, &s->seiten);
        if (!s->buf) { g_zustand = VS_FEHLER; txt("Video: zu wenig Arbeitsspeicher"); g_laeuft = 0; return; }
    }
    s->belegt = 1; s->chunk = (uint32_t)c;
    uint64_t a = (uint64_t)c * VS_CHUNK, b = a + VS_CHUNK - 1;
    if (!sondieren && b >= g_total) b = g_total - 1;
    char z[64]; int p = 0; const char* r = "Range: bytes=";
    for (int i = 0; r[i]; i++) z[p++] = r[i];
    { char t[24]; int l = 0; uint64_t v = a; if (!v) t[l++] = '0'; while (v) { t[l++] = (char)('0' + v % 10); v /= 10; } while (l) z[p++] = t[--l]; }
    z[p++] = '-';
    { char t[24]; int l = 0; uint64_t v = b; if (!v) t[l++] = '0'; while (v) { t[l++] = (char)('0' + v % 10); v /= 10; } while (l) z[p++] = t[--l]; }
    z[p++] = '\r'; z[p++] = '\n'; z[p] = 0;

    struct netdev* dev = netdev_default();
    struct http_antwort ant;
    int ok = 0;
    if (!dev) { s->belegt = 0; g_zustand = VS_FEHLER; txt("Video: keine Netzwerkverbindung"); g_laeuft = 0; return; }
    http_zusatz_setzen(z);
    { const char* ua = vq_strom_ua(g_url); if (ua[0]) http_ua_setzen(ua); }   /* App-Clients von YouTube verlangen ihre Kennung auch beim Abruf der Datei */
    int r1 = http_get(dev, g_url, s->buf, VS_CHUNK, &ant);
    int abbruch = netdev_bg_abbruch();
    if (g_schliessen || g_zustand == VS_AUS) { s->belegt = 0; g_laeuft = 0; return; }
    if (r1 && !abbruch) {
        if (sondieren) {
            if (ant.status_code == 206) {
                uint64_t t = gesamt_aus_kopf();
                if (t && t == (uint64_t)(uint32_t)t) { g_total = t; ok = 1; }
                else { g_zustand = VS_KEIN_RANGE; txt("Server liefert keine Laengenangabe"); }
            } else if (ant.status_code == 200) {
                const char* fin = http_letzte_url();
                if (!g_url_neu_versucht && fin && fin[0] && strcmp(fin, g_url) != 0) {
                    /* Weiterleitung auf einen anderen Host hat den Range-Kopf verworfen: gleich die Endadresse fragen */
                    int n = 0; while (fin[n] && n < VS_URL_MAX - 1) { g_url[n] = fin[n]; n++; } g_url[n] = 0;
                    g_url_neu_versucht = 1; s->belegt = 0; g_laeuft = 0; return;
                }
                if (!ant.body_abgeschnitten && ant.body_len > 0) { g_total = ant.body_len; ant.status_code = 206; ok = 1; }   /* die ganze Datei passte in einen Abschnitt */
                else { g_zustand = VS_KEIN_RANGE; txt("Server unterstuetzt keine Teilabrufe"); }
            } else { fehlschlag(0, "Video: Server antwortet mit Fehler"); }
            if (ok) { s->len = (uint32_t)(g_total < VS_CHUNK ? g_total : VS_CHUNK); if (ant.body_len < s->len) { ok = 0; fehlschlag(0, "Video: Antwort unvollstaendig"); } }
        } else {
            uint32_t soll = (uint32_t)(b - a + 1);
            if (ant.status_code == 206 && ant.body_len == soll) { s->len = soll; ok = 1; }
            else fehlschlag(0, ant.status_code == 206 ? "Video: Abschnitt unvollstaendig" : "Video: Server antwortet mit Fehler");
        }
    } else fehlschlag(abbruch, "Video: Verbindung fehlgeschlagen");
    if (ok) {
        s->lru = ++g_uhr; __sync_synchronize(); s->belegt = 2;
        g_fehlversuche = 0;
        if (sondieren) { g_zustand = VS_BEREIT; txt(""); }
        if (g_wunsch == c) g_wunsch = -1;
    } else s->belegt = 0;
    g_laeuft = 0;
}
