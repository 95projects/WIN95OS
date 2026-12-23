/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef LEISTE_H
#define LEISTE_H
#include "w95lib.h"
typedef struct { const char* text; int taste; int mod; int (*an)(void); int (*aktiv)(void); } lk_t;
#define LK_TRENNER { 0, 0, 0, 0, 0 }
#define LK_N(a) ((int)(sizeof(a) / sizeof((a)[0])))
static inline int leiste_hoehe(const lk_t* k, int n, int b) { (void)k; (void)n; (void)b; return 54; }
static inline void leiste_zeichnen(int w, const lk_t* k, int n, int b) { (void)w; (void)k; (void)n; (void)b; }
static inline int leiste_klick(const lk_t* k, int n, int b, int x, int y, int* c, int* m) { (void)k; (void)n; (void)b; (void)x; (void)y; (void)c; (void)m; return 0; }
#endif
