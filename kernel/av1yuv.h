/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef AV1YUV_H
#define AV1YUV_H
#include <stdint.h>
#include <stddef.h>
#include "av1.h"

/*
 * AV1-Bild (16-Bit-Ebenen, 8/10/12 Bit, 4:2:0/4:2:2/4:4:4/Mono) -> 8-Bit 4:2:0 (Y, U, V hintereinander) fuer die
 * vorhandene YUV->RGB-Stufe der Player. 10/12 Bit werden gerundet auf 8 Bit gebracht, 4:4:4/4:2:2 auf halbe Farbaufloesung
 * gemittelt, Mono bekommt neutrale Farbebenen. Farbmatrix und Wertebereich des Stroms werden nicht ausgewertet
 * (die Player nehmen BT.601 bzw. BT.709 ab 720 Zeilen, begrenzter Bereich).
 */
static inline uint32_t av1yuv_groesse(int w, int h) {
    uint32_t cw = (uint32_t)(w + 1) >> 1, ch = (uint32_t)(h + 1) >> 1;
    return (uint32_t)w * (uint32_t)h + 2u * cw * ch;
}

static inline uint8_t av1yuv_px(int v, int sh) {
    if (sh) v = (v + (1 << (sh - 1))) >> sh;
    return (uint8_t)(v > 255 ? 255 : v);
}

/* dst muss av1yuv_groesse() Bytes haben. Ergebnis: y = dst, u = dst + w*h, v = u + cw*ch; Zeilenabstaende w bzw. cw. */
static inline void av1yuv_wandeln(const struct av1_bild* b, uint8_t* dst) {
    int w = b->breite, h = b->hoehe, cw = (w + 1) >> 1, ch = (h + 1) >> 1, sh = b->bits - 8;
    uint8_t* dy = dst; uint8_t* du = dst + (size_t)w * h; uint8_t* dv = du + (size_t)cw * ch;
    for (int y = 0; y < h; y++) {
        const uint16_t* s = b->plane[0] + (size_t)y * b->stride[0];
        uint8_t* o = dy + (size_t)y * w;
        for (int x = 0; x < w; x++) o[x] = av1yuv_px(s[x], sh);
    }
    if (b->plane[1] == b->plane[2] && b->stride[1] == 0) {          /* Mono: neutrale Farbebenen */
        for (size_t i = 0; i < (size_t)cw * ch; i++) { du[i] = 128; dv[i] = 128; }
        return;
    }
    int sx = b->sub_x, sy = b->sub_y;
    int pw = (w + sx) >> sx, ph = (h + sy) >> sy;
    for (int p = 1; p <= 2; p++) {
        uint8_t* d = p == 1 ? du : dv;
        for (int y = 0; y < ch; y++) {
            for (int x = 0; x < cw; x++) {
                int sum = 0, n = 0;
                for (int j = 0; j < (sy ? 1 : 2); j++) {
                    int yy = sy ? y : 2 * y + j; if (yy >= ph) yy = ph - 1;
                    const uint16_t* s = b->plane[p] + (size_t)yy * b->stride[p];
                    for (int i = 0; i < (sx ? 1 : 2); i++) {
                        int xx = sx ? x : 2 * x + i; if (xx >= pw) xx = pw - 1;
                        sum += s[xx]; n++;
                    }
                }
                d[(size_t)y * cw + x] = av1yuv_px(n == 1 ? sum : n == 2 ? (sum + 1) >> 1 : (sum + 2) >> 2, sh);
            }
        }
    }
}
#endif
