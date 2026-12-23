/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef CSSCLIP_H
#define CSSCLIP_H
#include <stdint.h>

/*
 * clip-path (Basisformen) und mix-blend-mode. Siehe cssclip.c.
 * Koordinaten in 16.16 Pixel, bezogen auf die linke obere Ecke der Border-Box des Elements.
 */
struct clipform;
int  clipform_groesse(void);
/* Text von clip-path lesen: inset(), circle(), ellipse(), polygon() mit optionaler Bezugsbox (border-box|padding-box).
 * border = Randbreiten oben, rechts, unten, links. 1 = ok, 0 = nicht unterstuetzt (dann kein Beschnitt). */
int  clip_lesen(struct clipform* f, const char* s, int w, int h, const int* border, int fontpx, int vw, int vh);
/* Alpha der vormultiplizierten ARGB-Pixel (sw x sh) mit der Form maskieren; (ox, oy) = Ursprung der Box im Puffer */
void clip_maske(const struct clipform* f, uint32_t* px, int sw, int sh, int ox, int oy);

enum { BL_NORMAL = 0, BL_MULTIPLY, BL_SCREEN, BL_OVERLAY, BL_DARKEN, BL_LIGHTEN, BL_DODGE, BL_BURN, BL_HARD, BL_SOFT,
       BL_DIFF, BL_EXCL, BL_HUE, BL_SAT, BL_COLOR, BL_LUM, BL_PLUS };
int  blend_modus(const char* v, int n);        /* Name -> BL_*, 0 bei unbekannt/normal */
/* Quelle (vormultipliziert pr,pg,pb, Alpha pa) mit Modus ueber den deckenden Hintergrund (0x00RRGGBB) legen */
uint32_t blend_misch(int modus, uint32_t hinten, uint32_t pa, uint32_t pr, uint32_t pg, uint32_t pb);
#endif
