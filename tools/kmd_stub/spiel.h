/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef SPIEL_H
#define SPIEL_H
#include "w95lib.h"
static inline void sp_seed(void) {}
static inline int sp_zahl(char* buf, int n) {
    char tmp[12]; int l = 0, p = 0;
    if (n < 0) { buf[p++] = '-'; n = -n; }
    if (n == 0) tmp[l++] = '0';
    while (n > 0) { tmp[l++] = (char)('0' + n % 10); n /= 10; }
    while (l > 0) buf[p++] = tmp[--l];
    buf[p] = 0; return p;
}
static inline void sp_mitte(int win, int cx, int y, const char* text, uint32_t f) { gfx_draw_text(win, cx - w95_strlen(text) * 4, y, text, f); }
static inline int sp_hi_laden(const char* n) { (void)n; return 0; }
static inline void sp_hi_speichern(const char* n, int v) { (void)n; (void)v; }
#endif
