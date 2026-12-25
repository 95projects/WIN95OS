/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef SPIEL_H
#define SPIEL_H

/*
 * spiel.h — gemeinsame Hilfen fuer die Win95OS-Spiele (Header-only).
 *
 * Programme werden mit -msse2 gebaut, der Kernel sichert den Gleitkomma-
 * Zustand pro Task (siehe task.c) — float/double sind erlaubt (CAD, Plotter).
 * Die Spiele selbst rechnen weiterhin ganzzahlig.
 *
 * Fenstergroesse: win_create(titel, x, y, KLIENT_B + 6, KLIENT_H + 24)
 * ergibt eine Zeichenflaeche von KLIENT_B x KLIENT_H Pixeln.
 */

#include "w95lib.h"

static uint32_t sp_rng = 2463534242u;

static inline void sp_seed(void) {
    sp_rng = (uint32_t)sys_get_ticks() * 2654435761u ^ 0x9E3779B9u;
    if (sp_rng == 0) sp_rng = 1;
}

/* xorshift32 */
static inline uint32_t sp_zufall(void) {
    sp_rng ^= sp_rng << 13;
    sp_rng ^= sp_rng >> 17;
    sp_rng ^= sp_rng << 5;
    return sp_rng;
}

/* Zahl -> Text, gibt die Laenge zurueck */
static inline int sp_zahl(char* buf, int n) {
    char tmp[12]; int l = 0, p = 0;
    if (n < 0) { buf[p++] = '-'; n = -n; }
    if (n == 0) tmp[l++] = '0';
    while (n > 0) { tmp[l++] = (char)('0' + n % 10); n /= 10; }
    while (l > 0) buf[p++] = tmp[--l];
    buf[p] = 0;
    return p;
}

/* "Beschriftung 1234" an (x,y) */
static inline void sp_beschriftet(int win, int x, int y, const char* label, int n, uint32_t farbe) {
    char buf[48]; int p = 0;
    while (label[p] && p < 30) { buf[p] = label[p]; p++; }
    sp_zahl(buf + p, n);
    gfx_draw_text(win, x, y, buf, farbe);
}

/* Text waagerecht um cx zentriert (8 Pixel je Zeichen) */
static inline void sp_mitte(int win, int cx, int y, const char* text, uint32_t farbe) {
    gfx_draw_text(win, cx - (int)w95_strlen(text) * 4, y, text, farbe);
}

/* Grosse Ziffern (5x7-Bitmap, skaliert) — zentriert um cx, Oberkante y */
static const char SP_ZIFFER[10][36] = {
    "01110" "10001" "10011" "10101" "11001" "10001" "01110",
    "00100" "01100" "00100" "00100" "00100" "00100" "01110",
    "01110" "10001" "00001" "00010" "00100" "01000" "11111",
    "11110" "00001" "00001" "01110" "00001" "00001" "11110",
    "00010" "00110" "01010" "10010" "11111" "00010" "00010",
    "11111" "10000" "11110" "00001" "00001" "10001" "01110",
    "00110" "01000" "10000" "11110" "10001" "10001" "01110",
    "11111" "00001" "00010" "00100" "01000" "01000" "01000",
    "01110" "10001" "10001" "01110" "10001" "10001" "01110",
    "01110" "10001" "10001" "01111" "00001" "00010" "01100",
};

static inline void sp_gross_zahl(int win, int cx, int y, int n, int skal, uint32_t farbe) {
    char t[12]; int l = sp_zahl(t, n);
    int breite = l * 6 * skal - skal;
    int x0 = cx - breite / 2;
    for (int i = 0; i < l; i++) {
        const char* g = SP_ZIFFER[t[i] - '0'];
        for (int r = 0; r < 7; r++) {
            int c = 0;
            while (c < 5) {
                if (g[r * 5 + c] == '1') {
                    int c2 = c;
                    while (c2 < 5 && g[r * 5 + c2] == '1') c2++;
                    gfx_fill_rect(win, x0 + i * 6 * skal + c * skal, y + r * skal, (c2 - c) * skal, skal, farbe);
                    c = c2;
                } else c++;
            }
        }
    }
}

/* Erhabenes Feld (Steine, Kacheln) */
static inline void sp_stein(int win, int x, int y, int w, int h, uint32_t farbe) {
    gfx_fill_rect(win, x, y, w, h, farbe);
    gfx_draw_bevel(win, x, y, w, h, 1);
}

/* Farbe abdunkeln/aufhellen (Faktor in 1/16) */
static inline uint32_t sp_farbe_skal(uint32_t c, int f16) {
    int r = (int)((c >> 16) & 255) * f16 / 16, g = (int)((c >> 8) & 255) * f16 / 16, b = (int)(c & 255) * f16 / 16;
    if (r > 255) r = 255;
    if (g > 255) g = 255;
    if (b > 255) b = 255;
    return rgb(r, g, b);
}

/* ── Highscore: eine Zahl in C:\WIN95OS\SYSTEM\<name>.HI ─────────────────── */
static inline void sp_hi_pfad(char* pfad, const char* name) {
    /* Installiertes Programm (Paket): eigener Datenordner C:\DATEN\<Name>; portabel: C:\WIN95OS\SYSTEM */
    int p = programm_datenordner(pfad, 80);
    if (p > 0) pfad[p++] = '\\';
    else { const char* pre = "C:\\WIN95OS\\SYSTEM\\"; while (pre[p]) { pfad[p] = pre[p]; p++; } }
    for (int i = 0; name[i]; i++) pfad[p++] = name[i];
    pfad[p++] = '.'; pfad[p++] = 'H'; pfad[p++] = 'I'; pfad[p] = 0;
}

static inline int sp_hi_laden(const char* name) {
    char pfad[96]; sp_hi_pfad(pfad, name);
    int fd = file_open(pfad);
    if (fd < 0) return 0;
    int32_t v = 0;
    if (file_read(fd, &v, 4) != 4) v = 0;
    file_close(fd);
    return v < 0 ? 0 : (int)v;
}

static inline void sp_hi_speichern(const char* name, int wert) {
    char pfad[96]; sp_hi_pfad(pfad, name);
    int fd = file_open(pfad);
    if (fd < 0) {
        dir_create("C:\\WIN95OS"); dir_create("C:\\WIN95OS\\SYSTEM");
        if (file_create(pfad) != 0) return;
        fd = file_open(pfad);
        if (fd < 0) return;
    }
    int32_t v = wert;
    file_write(fd, &v, 4);
    file_close(fd);
}

#endif
