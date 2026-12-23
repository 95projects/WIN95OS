/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * zeichen.c — Zeichentabelle (ZEICHEN.ELF, Startmenue > Programme > Zubehoer).
 *
 * Zeigt alle Zeichen der Systemschrift (32-255: ASCII, Windows-1252 bei 128-159, Latin-1 ab 160) in einem Raster.
 * Ein Zeichen waehlen, "Auswaehlen" haengt es an die Zeile unten an, "Kopieren" legt die Zeile in die Zwischenablage -
 * so kommen Zeichen in andere Programme, die auf der Tastatur fehlen (z. B. (c), Euro, Akzente, 1/2).
 * Tasten (jede auch als Knopf oben): Pfeile / Pos1 / Ende waehlen, Enter auswaehlen (auch Doppelklick), Strg+C kopieren,
 * Rueck letztes Zeichen der Zeile loeschen, Entf Zeile leeren, G grosse Vorschau an/aus.
 * Zeichen ohne Bild in der Systemschrift (127, einige zwischen 129 und 157) sind grau und lassen sich nicht auswaehlen.
 */
#include "w95lib.h"
#include "leiste.h"
#include "font.h"

#define SPALTEN 32
#define ZEILEN  7                       /* 32..255 = 224 Zeichen */
#define ZB 20
#define ZH 22
#define KLIENT_B (SPALTEN * ZB + 24)
static int LH = LK_H(1);   /* Leistenhoehe: wird beim Start aus der echten Umbruchzahl gesetzt */
#define RASTER_X 12
#define RASTER_Y (LH + 10)
#define INFO_Y (RASTER_Y + ZEILEN * ZH + 12)
#define KLIENT_H (INFO_Y + 150)
#define MAX_ZEILE 120

static int win;
static int wahl = 'A' - 32;              /* Index 0..223 */
static char zeile[MAX_ZEILE + 1]; static int zn;
static int gross = 1;
static char meld[100];
static int dirty = 1;

/* Unicode der Zeichen 128..159 (Windows-1252); 0 = nicht belegt */
static const uint16_t cp1252[32] = {
    0x20AC, 0, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0, 0x017D, 0,
    0, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0, 0x017E, 0x0178 };

static void kopie(char* d, const char* s, int max) { int i = 0; while (s[i] && i < max - 1) { d[i] = s[i]; i++; } d[i] = 0; }
static int zeichen(int i) { return i + 32; }
static int hat_bild(int c) {
    if (c == 32 || c == 160 || c == 173) return 1;           /* Leerzeichen, geschuetztes Leerzeichen, weicher Trennstrich */
    const uint8_t* g = font_get_glyph((char)c);
    for (int k = 0; k < 16; k++) if (g[k]) return 1;
    return 0;
}
static const char* gruppe(int c) {
    if (c >= '0' && c <= '9') return "Ziffer";
    if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')) return "Buchstabe";
    if (c == 32) return "Leerzeichen";
    if (c < 127) return "Satz- oder Sonderzeichen";
    if (c == 127) return "Steuerzeichen (ohne Bild)";
    if (c < 160) return "Windows-1252";
    if (c == 160) return "Geschuetztes Leerzeichen";
    if (c == 215 || c == 247) return "Rechenzeichen";
    if (c >= 192) return "Buchstabe (Latin-1)";
    return "Sonderzeichen (Latin-1)";
}
static void hex(char* o, unsigned v, int n) { static const char* h = "0123456789ABCDEF"; for (int i = n - 1; i >= 0; i--) { o[i] = h[v & 15]; v >>= 4; } o[n] = 0; }
static void zahl(char* o, unsigned v) { char t[12]; int n = 0; do { t[n++] = (char)('0' + v % 10); v /= 10; } while (v); int p = 0; while (n) o[p++] = t[--n]; o[p] = 0; }
static void an(char* d, const char* s, int max) { int n = 0; while (d[n]) n++; int i = 0; while (s[i] && n < max - 1) d[n++] = s[i++]; d[n] = 0; }

/* ───── Tasten ───── */
static int k_belegt(void) { return hat_bild(zeichen(wahl)) && zn < MAX_ZEILE; }
static int k_zeile(void) { return zn > 0; }
static int k_gross(void) { return gross; }
static void taste(int c, int mod) {
    meld[0] = 0; dirty = 1;
    if ((mod & MOD_STRG) && (c == 'c' || c == 'C')) {
        if (!zn) { kopie(meld, "Die Zeile ist leer - erst Zeichen auswaehlen.", sizeof meld); return; }
        zwischenablage_text_setzen(zeile);
        kopie(meld, "In die Zwischenablage kopiert.", sizeof meld);
        return;
    }
    switch (c) {
        case KEY_LINKS:  if (wahl > 0) wahl--; break;
        case KEY_RECHTS: if (wahl < SPALTEN * ZEILEN - 1) wahl++; break;
        case KEY_HOCH:   if (wahl >= SPALTEN) wahl -= SPALTEN; break;
        case KEY_RUNTER: if (wahl + SPALTEN < SPALTEN * ZEILEN) wahl += SPALTEN; break;
        case KEY_POS1:   wahl -= wahl % SPALTEN; break;
        case KEY_ENDE:   wahl += SPALTEN - 1 - wahl % SPALTEN; break;
        case '\n': case '\r':
            if (!hat_bild(zeichen(wahl))) { kopie(meld, "Dieses Zeichen hat in der Systemschrift kein Bild.", sizeof meld); break; }
            if (zn >= MAX_ZEILE) { kopie(meld, "Die Zeile ist voll.", sizeof meld); break; }
            zeile[zn++] = (char)zeichen(wahl); zeile[zn] = 0; break;
        case '\b': if (zn) zeile[--zn] = 0; break;
        case KEY_ENTF: zn = 0; zeile[0] = 0; break;
        case 'g': case 'G': gross = !gross; break;
        default: dirty = 0; break;
    }
}
static const lk_t KNOEPFE[] = {
    { "Auswaehlen (Enter)", '\n', 0, 0, k_belegt },
    { "Kopieren (Strg+C)", 'c', MOD_STRG, 0, k_zeile },
    LK_TRENNER,
    { "Letztes loeschen (Rueck)", '\b', 0, 0, k_zeile },
    { "Leeren (Entf)", KEY_ENTF, 0, 0, k_zeile },
    LK_TRENNER,
    { "Gross (G)", 'g', 0, k_gross, 0 },
};
#define NK LK_N(KNOEPFE)

/* ───── Zeichnen ───── */
static void glyphe_gross(int x, int y, int c, int f, uint32_t farbe) {
    const uint8_t* g = font_get_glyph((char)c);
    for (int r = 0; r < 16; r++) for (int b = 0; b < 8; b++)
        if (g[r] & (0x80 >> b)) gfx_fill_rect(win, x + b * f, y + r * f, f, f, farbe);
}
static void zeichnen(void) {
    gfx_fill_rect(win, 0, 0, KLIENT_B, KLIENT_H, COLOR_GREY);
    leiste_zeichnen(win, KNOEPFE, NK, KLIENT_B);
    /* Raster */
    gfx_fill_rect(win, RASTER_X - 2, RASTER_Y - 2, SPALTEN * ZB + 4, ZEILEN * ZH + 4, COLOR_WHITE);
    gfx_draw_bevel(win, RASTER_X - 3, RASTER_Y - 3, SPALTEN * ZB + 6, ZEILEN * ZH + 6, 0);
    zeiger_bereich(RASTER_X, RASTER_Y, SPALTEN * ZB, ZEILEN * ZH, ZG_HAND);
    for (int i = 0; i < SPALTEN * ZEILEN; i++) {
        int c = zeichen(i), x = RASTER_X + (i % SPALTEN) * ZB, y = RASTER_Y + (i / SPALTEN) * ZH;
        int bild = hat_bild(c);
        if (i == wahl) gfx_fill_rect(win, x, y, ZB, ZH, COLOR_NAVY);
        else if (!bild) gfx_fill_rect(win, x, y, ZB, ZH, 0x00E0E0E0);
        gfx_draw_rect(win, x, y, ZB + 1, ZH + 1, 0x00C0C0C0);
        if (bild) glyphe_gross(x + (ZB - 8) / 2, y + (ZH - 16) / 2, c, 1, i == wahl ? COLOR_WHITE : COLOR_BLACK);
    }
    /* Vorschau und Angaben */
    int c = zeichen(wahl);
    int f = gross ? 5 : 3, pw = 8 * f + 16, ph = 16 * f + 16;
    gfx_fill_rect(win, RASTER_X, INFO_Y, pw, ph, COLOR_WHITE);
    gfx_draw_bevel(win, RASTER_X - 1, INFO_Y - 1, pw + 2, ph + 2, 0);
    if (hat_bild(c)) glyphe_gross(RASTER_X + 8, INFO_Y + 8, c, f, COLOR_BLACK);
    int tx = RASTER_X + pw + 16;
    char t[100], h[8];
    t[0] = 0; an(t, "Zeichen ", sizeof t); zahl(t + 8, (unsigned)c); an(t, "  (hex ", sizeof t); hex(h, (unsigned)c, 2); an(t, h, sizeof t); an(t, ")", sizeof t);
    gfx_draw_text(win, tx, INFO_Y + 2, t, COLOR_BLACK);
    unsigned u = (c >= 128 && c < 160) ? cp1252[c - 128] : (unsigned)c;
    t[0] = 0; an(t, "Unicode: ", sizeof t);
    if (u) { an(t, "U+", sizeof t); hex(h, u, 4); an(t, h, sizeof t); } else an(t, "-", sizeof t);
    gfx_draw_text(win, tx, INFO_Y + 20, t, COLOR_BLACK);
    t[0] = 0; an(t, "Art: ", sizeof t); an(t, hat_bild(c) ? gruppe(c) : "nicht belegt (kein Bild)", sizeof t);
    gfx_draw_text(win, tx, INFO_Y + 38, t, COLOR_DARK_GREY);
    /* Zeile zum Kopieren */
    gfx_draw_text(win, tx, INFO_Y + 64, "Zeichen zum Kopieren:", COLOR_BLACK);
    int zx = tx, zy = INFO_Y + 82, zw = KLIENT_B - tx - 12;
    gfx_fill_rect(win, zx, zy, zw, 20, COLOR_WHITE);
    gfx_draw_bevel(win, zx - 1, zy - 1, zw + 2, 22, 0);
    {   /* die letzten Zeichen, die hineinpassen */
        int sicht = (zw - 8) / 8, ab = zn > sicht ? zn - sicht : 0;
        gfx_draw_text(win, zx + 4, zy + 2, zeile + ab, COLOR_BLACK);
        gfx_fill_rect(win, zx + 4 + (zn - ab) * 8, zy + 3, 1, 15, COLOR_BLACK);
    }
    if (meld[0]) gfx_draw_text(win, tx, INFO_Y + 110, meld, COLOR_DARK_GREY);
    gfx_flush();
}

/* ───── Maus ───── */
static int letzt = -1; static uint64_t letzt_t;
static void klick(int x, int y) {
    if (y < LH) { int c, m; if (leiste_klick(KNOEPFE, NK, KLIENT_B, x, y, &c, &m)) taste(c, m); dirty = 1; return; }
    if (x >= RASTER_X && x < RASTER_X + SPALTEN * ZB && y >= RASTER_Y && y < RASTER_Y + ZEILEN * ZH) {
        int i = ((y - RASTER_Y) / ZH) * SPALTEN + (x - RASTER_X) / ZB;
        uint64_t t = sys_get_ticks();
        int doppel = (i == letzt && t - letzt_t < 40);
        wahl = i; letzt = i; letzt_t = t; meld[0] = 0; dirty = 1;
        if (doppel) { letzt = -1; taste('\n', 0); }
    }
}

void _start(void) {
    LH = leiste_hoehe(KNOEPFE, NK, KLIENT_B);
    win = win_create("Zeichentabelle", 60, 40, KLIENT_B + 6, KLIENT_H + 24);
    if (win < 0) sys_exit();
    struct event e;
    int laeuft = 1;
    while (laeuft) {
        if (dirty) { zeichnen(); dirty = 0; }
        evt_wait(&e);
        do {
            if (e.type == EVT_CLOSE) laeuft = 0;
            else if (e.type == EVT_REDRAW) dirty = 1;
            else if (e.type == EVT_KEY) taste(e.param1, e.param2);
            else if (e.type == EVT_CLICK) klick(e.param1, e.param2);
            else if (e.type == EVT_SCROLL) { int d = e.param1 > 0 ? SPALTEN : -SPALTEN; if (wahl + d >= 0 && wahl + d < SPALTEN * ZEILEN) wahl += d; dirty = 1; }
        } while (laeuft && evt_poll(&e));
    }
    win_destroy(win);
    sys_exit();
}
