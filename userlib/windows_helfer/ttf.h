/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* TrueType-Leser und Rasterung der Hilfs-DLL (ttf.c) */
#ifndef W95_TTF_H
#define W95_TTF_H
#include <stdint.h>
#include <wchar.h>

struct ttf {
    const uint8_t* d; uint32_t n, basis;
    int upem, locfmt, nglyph, nhm, symbol;
    int xmin, ymin, xmax, ymax, mac_stil;
    int asc, desc, gap, typo_asc, typo_desc, typo_gap, win_asc, win_desc;
    int gewicht, breite, fs_sel, x_hoehe, cap_hoehe, ul_pos, ul_dicke, strike_pos, strike_size;
    uint32_t cmap, cmap_len, hmtx, hmtx_len, loca, loca_len, glyf, glyf_len;
};
struct ttf_pfad {   /* Umriss-Rueckrufe, Schrifteinheiten, y nach oben */
    void (*anfang)(void* u, float x, float y);
    void (*linie)(void* u, float x, float y);
    void (*kurve)(void* u, float cx, float cy, float x, float y);   /* Quadratkurve */
    void (*schluss)(void* u);
};
struct ttf_bild { uint8_t* px; int w, h, links, oben; };

int ttf_anzahl(const uint8_t* d, uint32_t n);
int ttf_laden(struct ttf* f, const uint8_t* d, uint32_t n, int index);
int ttf_tabelle(const struct ttf* f, uint32_t tag, uint32_t* off, uint32_t* len);
int ttf_glyphe(const struct ttf* f, uint32_t c);
int ttf_vorschub(const struct ttf* f, int g, int* lsb);
int ttf_box(const struct ttf* f, int g, int* x0, int* y0, int* x1, int* y1);
int ttf_umriss(const struct ttf* f, int g, const struct ttf_pfad* cb, void* u);
int ttf_rastern(const struct ttf* f, int g, float px, const float m[4], float subx, float suby, struct ttf_bild* b);
void ttf_bild_frei(struct ttf_bild* b);
int ttf_name(const struct ttf* f, int id, wchar_t* out, int max);
#endif
