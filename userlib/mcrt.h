/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * mcrt.h — gemeinsame Laufzeit-Umgebung fuer MiniC-Programme (IDE minic.c und eigenstaendige Programme mcrun.c):
 * Ausgabefeld (Ringpuffer), Grafikfenster mit eigener Bildflaeche, Tasten-/Klick-Warteschlange und host_gfx()/host_out().
 *
 * Voraussetzungen vor dem Einbinden: w95lib.h, font.h, minickern.h; Hilfsfunktionen scopy()/slen(); Variablen
 * `static int d_ausgabe;` (wird auf 1 gesetzt, wenn das Ausgabefeld neu gezeichnet werden muss) und
 * `static uint32_t* canvas_px;` (CANVAS_MAXB*CANVAS_MAXH Pixel); Konstanten OC, OL, CANVAS_MAXB, CANVAS_MAXH.
 */
#ifndef MCRT_H
#define MCRT_H
/* ───────────── Ausgabe ───────────── */
static char ol[OL][OC + 1]; static uint32_t ocol[OL];
static int o_last, o_cols, o_scroll;       /* o_last: Index der aktuellen (letzten) Zeile */
#define FARBE_TEXT 0x00000000
#define FARBE_INFO 0x00606060
#define FARBE_FEHLER 0x00B00000
static void out_leeren(void) { o_last = 0; o_cols = 0; ol[0][0] = 0; ocol[0] = FARBE_TEXT; o_scroll = 0; d_ausgabe = 1; }
static void out_neue_zeile(uint32_t farbe) { o_last = (o_last + 1) % OL; o_cols = 0; ol[o_last][0] = 0; ocol[o_last] = farbe; }
static void out_putc(char c, uint32_t farbe) {
    d_ausgabe = 1; o_scroll = 0;
    if (c == '\n') { out_neue_zeile(farbe); return; }
    if (c == '\r') return;
    if (c == '\t') { do out_putc(' ', farbe); while (o_cols % 4); return; }
    if ((uint8_t)c < 32) return;
    if ((uint8_t)c > 126) c = '?';
    if (o_cols >= OC) out_neue_zeile(farbe);
    ol[o_last][o_cols++] = c; ol[o_last][o_cols] = 0; ocol[o_last] = farbe;
}
static void host_out(const char* s, int n) { for (int i = 0; i < n; i++) out_putc(s[i], FARBE_TEXT); }
static void out_zeile_farbe(const char* s, uint32_t farbe) {
    if (o_cols > 0) out_neue_zeile(farbe);
    for (int i = 0; s[i]; i++) out_putc(s[i], farbe);
    out_neue_zeile(FARBE_TEXT);
}

/* ───────────── Grafikfenster fuer Programme ───────────── */
static int cwin = -1, cw, ch; static uint32_t ccolor = 0;
static int keyq[32], kq_a, kq_n, click_offen, mx_, my_;
static int input_modus; static char inbuf[200]; static int inn;
static int laeuft; static uint64_t t_start;

static uint64_t ms_ticks(void) { return sys_get_ticks() * 10; }

static void canvas_schliessen(void) { if (cwin >= 0) { win_destroy(cwin); cwin = -1; } }
static int zg_form;
static void canvas_zeigen(void) { if (cwin >= 0) { if (zg_form) zeiger_bereich(0, 0, cw, ch, zg_form); gfx_blit(cwin, 0, 0, cw, ch, canvas_px); gfx_flush(); } }
static void cpx(int x, int y) { if (x >= 0 && y >= 0 && x < cw && y < ch) canvas_px[y * cw + x] = ccolor; }
static void chline(int x1, int x2, int y) {
    if (y < 0 || y >= ch) return;
    if (x1 > x2) { int t = x1; x1 = x2; x2 = t; }
    if (x1 < 0) x1 = 0;
    if (x2 >= cw) x2 = cw - 1;
    for (int x = x1; x <= x2; x++) canvas_px[y * cw + x] = ccolor;
}
static void cfill(int x, int y, int w, int h) { for (int j = 0; j < h; j++) chline(x, x + w - 1, y + j); }
static void cline(int x0, int y0, int x1, int y1) {
    int dx = x1 > x0 ? x1 - x0 : x0 - x1, dy = y1 > y0 ? y0 - y1 : y1 - y0, sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1, err = dx + dy;
    for (int n = 0; n < 4000; n++) {
        cpx(x0, y0);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}
static void ccircle(int cx, int cy, int r, int voll) {
    if (r < 0) return;
    int x = r, y = 0, d = 1 - r;
    while (x >= y) {
        if (voll) { chline(cx - x, cx + x, cy + y); chline(cx - x, cx + x, cy - y); chline(cx - y, cx + y, cy + x); chline(cx - y, cx + y, cy - x); }
        else { cpx(cx + x, cy + y); cpx(cx - x, cy + y); cpx(cx + x, cy - y); cpx(cx - x, cy - y);
               cpx(cx + y, cy + x); cpx(cx - y, cy + x); cpx(cx + y, cy - x); cpx(cx - y, cy - x); }
        y++;
        if (d < 0) d += 2 * y + 1; else { x--; d += 2 * (y - x) + 1; }
    }
}
static void ctext(int x, int y, const char* s) {
    for (int i = 0; s[i]; i++, x += 8) {
        const uint8_t* g = font_get_glyph(s[i]);
        if (!g) continue;
        for (int j = 0; j < 16; j++) for (int b = 0; b < 8; b++) if (g[j] & (0x80 >> b)) cpx(x + b, y + j);
    }
}

static int host_gfx(int op, int a, int b, int c, int d, const char* s) {
    switch (op) {
        case MG_CLS: out_leeren(); return 0;
        case MG_KEY: { if (!kq_n) return 0; int k = keyq[kq_a]; kq_a = (kq_a + 1) % 32; kq_n--; return k; }
        case MG_CLICK: { int r = click_offen; click_offen = 0; return r; }
        case MG_ZEIGER: zg_form = (a >= 0 && a <= 13) ? a : 0; return 0;   /* cursor(form): Zeigerform ueber der Zeichenflaeche, 0 = Pfeil */
        case MG_MOUSEX: return mx_;
        case MG_MOUSEY: return my_;
        case MG_COLOR: {
            if (a < 0) { a = 0; } if (a > 255) { a = 255; } if (b < 0) { b = 0; } if (b > 255) { b = 255; } if (c < 0) { c = 0; } if (c > 255) { c = 255; }
            ccolor = rgb(a, b, c); return 0;
        }
        case MG_WINDOW: {
            if (a < 50) { a = 50; } if (a > CANVAS_MAXB) { a = CANVAS_MAXB; } if (b < 50) { b = 50; } if (b > CANVAS_MAXH) { b = CANVAS_MAXH; }
            canvas_schliessen();
            cw = a; ch = b;
            cwin = win_create(s && s[0] ? s : "MiniC-Grafik", 80, 40, cw + 6, ch + 24);
            if (cwin < 0) { out_zeile_farbe("Grafikfenster konnte nicht geoeffnet werden.", FARBE_FEHLER); return MG_KEIN_FENSTER; }
            for (int i = 0; i < cw * ch; i++) canvas_px[i] = 0x00FFFFFF;
            ccolor = 0; mx_ = my_ = 0; click_offen = 0;
            canvas_zeigen();
            return 0;
        }
        default: break;
    }
    if (cwin < 0) return MG_KEIN_FENSTER;
    switch (op) {
        case MG_CLEAR: for (int i = 0; i < cw * ch; i++) canvas_px[i] = ccolor; break;
        case MG_PIXEL: cpx(a, b); break;
        case MG_LINE: cline(a, b, c, d); break;
        case MG_RECT: if (c > 0 && d > 0) { chline(a, a + c - 1, b); chline(a, a + c - 1, b + d - 1); cline(a, b, a, b + d - 1); cline(a + c - 1, b, a + c - 1, b + d - 1); } break;
        case MG_FRECT: if (c > 0 && d > 0) cfill(a, b, c, d); break;
        case MG_CIRCLE: ccircle(a, b, c, 0); break;
        case MG_FCIRCLE: ccircle(a, b, c, 1); break;
        case MG_TEXT: ctext(a, b, s ? s : ""); break;
        case MG_FLIP: canvas_zeigen(); break;
    }
    return 0;
}

#endif
