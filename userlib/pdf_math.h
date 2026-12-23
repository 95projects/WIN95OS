/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef PDF_MATH_H
#define PDF_MATH_H
/* pdf_math.h — Mathematik fuer den PDF-Betrachter. Auf dem Rechner (PDF_HOST) die libm,
 * im Betriebssystem w95math.h. */
#include <stdint.h>
#ifdef PDF_HOST
#include <math.h>
#define pm_sin sin
#define pm_cos cos
#define pm_atan2 atan2
#define pm_pow pow
#define pm_exp exp
#define pm_log log
#else
#include "w95math.h"
#define pm_sin w_sin
#define pm_cos w_cos
#define pm_atan2 w_atan2
#define pm_pow w_pow
#define pm_exp w_exp
#define pm_log w_log
#endif
static inline double pm_sqrt(double x) { return x <= 0 ? 0.0 : __builtin_sqrt(x); }
static inline double pm_abs(double x) { return x < 0 ? -x : x; }
static inline double pm_floor(double x) {
    if (!(x > -4.5e15 && x < 4.5e15)) return x;
    double t = (double)(int64_t)x; return t > x ? t - 1.0 : t;
}
static inline double pm_ceil(double x) { return -pm_floor(-x); }
static inline double pm_round(double x) { return pm_floor(x + 0.5); }
#endif
