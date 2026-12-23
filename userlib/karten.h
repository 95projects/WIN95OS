/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef KARTEN_H
#define KARTEN_H
/*
 * karten.h — Spielkarten zeichnen (Header-only) fuer FreeCell und Herz; dasselbe Aussehen wie Solitaire (solitaire.c):
 * weisse Karte mit schwarzem Rand, Rang + kleines Symbol in den Ecken, grosses Symbol in der Mitte, blaue Rueckseite.
 * Die Farbsymbole werden zur Laufzeit aus Kreisen und Dreiecken gesetzt (keine Bilder).
 * Karte als Zahl 0..51: farbe = k / 13 (0 Pik, 1 Herz, 2 Karo, 3 Kreuz), rang = k % 13 + 1 (1 Ass ... 13 Koenig).
 * Vor dem Zeichnen kt_fenster setzen.
 */
#include "w95lib.h"

#define KT_B 71
#define KT_H 96
#define KT_PIK 0
#define KT_HERZ 1
#define KT_KARO 2
#define KT_KREUZ 3

static int kt_fenster = -1;
static inline int kt_farbe(int k) { return k / 13; }
static inline int kt_rang(int k) { return k % 13 + 1; }
static inline int kt_rot(int k) { return kt_farbe(k) == KT_HERZ || kt_farbe(k) == KT_KARO; }

static inline int kt_isqrt(int n) { if (n <= 0) return 0; int x = n, y = (x + 1) / 2; while (y < x) { x = y; y = (x + n / x) / 2; } return x; }
static inline void kt_kreis(int cx, int cy, int r, uint32_t f) {
    for (int dy = -r; dy <= r; dy++) { int dx = kt_isqrt(r * r - dy * dy); gfx_fill_rect(kt_fenster, cx - dx, cy + dy, dx * 2 + 1, 1, f); }
}
static inline void kt_dreieck(int sx, int sy, int basis, int hoehe, int richtung, uint32_t f) {
    for (int i = 0; i <= hoehe; i++) { int w = basis * i / hoehe; gfx_fill_rect(kt_fenster, sx - w / 2, richtung == 1 ? sy + i : sy - i, w, 1, f); }
}
static inline void kt_symbol(int farbe, int cx, int cy, int gr, uint32_t f) {
    int r = gr * 2 / 5;
    switch (farbe) {
        case KT_PIK:
            kt_kreis(cx - r, cy + r / 2, r, f); kt_kreis(cx + r, cy + r / 2, r, f);
            kt_dreieck(cx, cy - gr, gr * 2, gr + r, 1, f); gfx_fill_rect(kt_fenster, cx - 1, cy + gr - r, 3, r + 2, f); break;
        case KT_HERZ:
            kt_kreis(cx - r, cy - r / 2, r, f); kt_kreis(cx + r, cy - r / 2, r, f);
            kt_dreieck(cx, cy + gr, gr * 2, gr + r, -1, f); break;
        case KT_KARO:
            for (int y = -gr; y <= gr; y++) { int hw = gr - (y < 0 ? -y : y); gfx_fill_rect(kt_fenster, cx - hw, cy + y, hw * 2 + 1, 1, f); } break;
        default:
            kt_kreis(cx, cy - r, r, f); kt_kreis(cx - r, cy + r / 2, r, f); kt_kreis(cx + r, cy + r / 2, r, f);
            gfx_fill_rect(kt_fenster, cx - 1, cy + r / 2, 3, gr - r, f); break;
    }
}
static inline void kt_rang_text(char* b, int rang) {
    static const char* t[14] = { "", "A", "2", "3", "4", "5", "6", "7", "8", "9", "10", "B", "D", "K" };   /* B Bube, D Dame, K Koenig */
    int i = 0; while (t[rang][i]) { b[i] = t[rang][i]; i++; } b[i] = 0;
}
/* markiert: 1 = invertiert (ausgewaehlt), 2 = grau hinterlegt (nicht spielbar) */
static inline void kt_karte(int x, int y, int k, int markiert) {
    uint32_t grund = markiert == 1 ? rgb(0, 0, 128) : markiert == 2 ? rgb(200, 200, 200) : COLOR_WHITE;
    gfx_fill_rect(kt_fenster, x, y, KT_B, KT_H, grund);
    gfx_draw_rect(kt_fenster, x, y, KT_B, KT_H, COLOR_BLACK);
    uint32_t f = markiert == 1 ? COLOR_WHITE : kt_rot(k) ? rgb(200, 0, 0) : COLOR_BLACK;
    char t[3]; kt_rang_text(t, kt_rang(k));
    gfx_draw_text(kt_fenster, x + 4, y + 3, t, f);
    kt_symbol(kt_farbe(k), x + 10, y + 26, 6, f);
    kt_symbol(kt_farbe(k), x + KT_B / 2, y + KT_H / 2, 14, f);
    int tb = (int)w95_strlen(t) * 8;
    gfx_draw_text(kt_fenster, x + KT_B - 4 - tb, y + KT_H - 19, t, f);
    kt_symbol(kt_farbe(k), x + KT_B - 10, y + KT_H - 26, 6, f);
}
static inline void kt_rueckseite(int x, int y, int b, int h) {
    gfx_fill_rect(kt_fenster, x, y, b, h, COLOR_WHITE);
    gfx_draw_rect(kt_fenster, x, y, b, h, COLOR_BLACK);
    gfx_fill_rect(kt_fenster, x + 3, y + 3, b - 6, h - 6, rgb(0, 0, 150));
    for (int i = 15; i < h - 3; i += 15) gfx_draw_line(kt_fenster, x + 3, y + i, x + b - 4, y + i, rgb(30, 30, 190));
}
static inline void kt_leer(int x, int y, const char* hinweis, uint32_t f) {
    gfx_draw_rect(kt_fenster, x, y, KT_B, KT_H, f);
    if (hinweis) gfx_draw_text(kt_fenster, x + (KT_B - (int)w95_strlen(hinweis) * 8) / 2, y + KT_H / 2 - 8, hinweis, f);
}
/* Zufall: einfache LCG, Startwert aus der Uhr */
static uint32_t kt_rnd_z;
static inline void kt_rnd_start(uint32_t s) { kt_rnd_z = s | 1; }
static inline uint32_t kt_rnd(void) { kt_rnd_z = kt_rnd_z * 1103515245u + 12345u; return (kt_rnd_z >> 16) & 0x7FFF; }
#endif
