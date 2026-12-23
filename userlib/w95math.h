/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef W95MATH_H
#define W95MATH_H

/*
 * w95math.h — Mathematik fuer Win95OS-Programme (Header-only, double).
 *
 * Es gibt keine libm. Alles hier ist selbst geschrieben: Reihenentwicklungen
 * mit Bereichsreduktion, Genauigkeit ca. 1e-12 (reicht fuer Plotter und
 * Tabellenkalkulation). Voraussetzung: Programme werden mit SSE2 gebaut und
 * der Kernel sichert den FPU-Zustand je Task (task.c, fpu_*).
 */

#include <stdint.h>

#define W_PI   3.14159265358979323846
#define W_E    2.71828182845904523536
#define W_LN2  0.69314718055994530942

static inline double w_fabs(double x) { return x < 0 ? -x : x; }
static inline double w_sqrt(double x) { return x <= 0 ? 0.0 : __builtin_sqrt(x); }

static inline int w_isnan(double x) { return x != x; }
static inline int w_isinf(double x) { return !w_isnan(x) && (x > 1e308 || x < -1e308); }

static inline double w_nan(void) { volatile double z = 0.0; return z / z; }
static inline double w_inf(void) { volatile double z = 0.0; return 1.0 / z; }

static inline double w_floor(double x) {
    if (w_isnan(x) || w_fabs(x) >= 4503599627370496.0) return x;   /* 2^52: schon ganzzahlig */
    double t = (double)(int64_t)x;
    return t > x ? t - 1.0 : t;
}
static inline double w_ceil(double x) { return -w_floor(-x); }
static inline double w_round(double x) { return w_floor(x + 0.5); }
static inline double w_fmod(double a, double b) {
    if (b == 0.0) return w_nan();
    return a - b * w_floor(a / b);
}

/* sin/cos: auf [-pi, pi] reduzieren, dann auf [-pi/2, pi/2] falten, Taylor bis x^21 */
static inline double w_sin(double x) {
    if (w_isnan(x) || w_isinf(x)) return w_nan();
    x = w_fmod(x + W_PI, 2.0 * W_PI) - W_PI;
    if (x > W_PI / 2) x = W_PI - x;
    else if (x < -W_PI / 2) x = -W_PI - x;
    double x2 = x * x, t = x, s = x;
    for (int i = 1; i <= 10; i++) { t *= -x2 / ((2.0 * i) * (2.0 * i + 1.0)); s += t; }
    return s;
}
static inline double w_cos(double x) { return w_sin(x + W_PI / 2); }
static inline double w_tan(double x) { double c = w_cos(x); return c == 0.0 ? w_inf() : w_sin(x) / c; }

static inline double w_atan(double x) {
    if (w_isnan(x)) return x;
    int neg = x < 0; if (neg) x = -x;
    int inv = x > 1.0; if (inv) x = 1.0 / x;
    int viertel = x > 0.4142135623730951;
    if (viertel) x = (x - 1.0) / (x + 1.0);
    double x2 = x * x, t = x, s = x;
    for (int i = 1; i <= 24; i++) { t *= -x2; s += t / (2.0 * i + 1.0); }
    if (viertel) s += W_PI / 4;
    if (inv) s = W_PI / 2 - s;
    return neg ? -s : s;
}
static inline double w_atan2(double y, double x) {
    if (x > 0) return w_atan(y / x);
    if (x < 0) return y >= 0 ? w_atan(y / x) + W_PI : w_atan(y / x) - W_PI;
    return y > 0 ? W_PI / 2 : (y < 0 ? -W_PI / 2 : 0.0);
}
static inline double w_asin(double x) { if (x > 1 || x < -1) return w_nan(); return w_atan2(x, w_sqrt(1.0 - x * x)); }
static inline double w_acos(double x) { if (x > 1 || x < -1) return w_nan(); return w_atan2(w_sqrt(1.0 - x * x), x); }

/* 2^k als double per Bitmuster */
static inline double w_pow2i(int k) {
    if (k > 1023) return w_inf();
    if (k < -1022) return 0.0;
    union { double d; uint64_t u; } v; v.u = (uint64_t)(k + 1023) << 52; return v.d;
}

static inline double w_exp(double x) {
    if (w_isnan(x)) return x;
    if (x > 709.0) return w_inf();
    if (x < -745.0) return 0.0;
    double kf = w_floor(x / W_LN2 + 0.5);
    int k = (int)kf;
    double r = x - kf * W_LN2, t = 1.0, s = 1.0;
    for (int i = 1; i <= 16; i++) { t *= r / i; s += t; }
    return s * w_pow2i(k);
}

static inline double w_log(double x) {
    if (w_isnan(x) || x < 0) return w_nan();
    if (x == 0.0) return -w_inf();
    union { double d; uint64_t u; } v; v.d = x;
    int e = (int)((v.u >> 52) & 0x7FF) - 1023;
    v.u = (v.u & 0x000FFFFFFFFFFFFFULL) | 0x3FF0000000000000ULL;   /* Mantisse in [1,2) */
    double m = v.d;
    if (m > 1.4142135623730951) { m *= 0.5; e++; }
    double z = (m - 1.0) / (m + 1.0), z2 = z * z, t = z, s = 0.0;
    for (int i = 0; i < 20; i++) { s += t / (2.0 * i + 1.0); t *= z2; }
    return 2.0 * s + e * W_LN2;
}
static inline double w_log10(double x) { return w_log(x) / 2.302585092994046; }
static inline double w_log2(double x) { return w_log(x) / W_LN2; }

static inline double w_pow(double x, double y) {
    if (y == 0.0) return 1.0;
    if (x == 0.0) return y > 0 ? 0.0 : w_inf();
    if (y == w_floor(y) && w_fabs(y) <= 64.0) {            /* ganzzahliger Exponent: auch fuer x<0 */
        int n = (int)w_fabs(y); double r = 1.0, b = x;
        while (n) { if (n & 1) r *= b; b *= b; n >>= 1; }
        return y < 0 ? 1.0 / r : r;
    }
    if (x < 0) return w_nan();
    return w_exp(y * w_log(x));
}

static inline double w_sinh(double x) { return (w_exp(x) - w_exp(-x)) / 2.0; }
static inline double w_cosh(double x) { return (w_exp(x) + w_exp(-x)) / 2.0; }
static inline double w_tanh(double x) {
    if (x > 20) return 1.0;
    if (x < -20) return -1.0;
    double a = w_exp(2.0 * x); return (a - 1.0) / (a + 1.0);
}

/* ── Text <-> Zahl ─────────────────────────────────────────────────── */

/* Zahl -> Text mit 'nk' Nachkommastellen (ueberfluessige Nullen werden
 * abgeschnitten, wenn trim != 0). Gibt die Laenge zurueck. */
static inline int w_dtoa(char* buf, double v, int nk, int trim) {
    int p = 0;
    if (w_isnan(v)) { buf[0]='N'; buf[1]='a'; buf[2]='N'; buf[3]=0; return 3; }
    if (w_isinf(v)) { const char* s = v < 0 ? "-inf" : "inf"; while (*s) buf[p++] = *s++; buf[p] = 0; return p; }
    if (v < 0) { buf[p++] = '-'; v = -v; }
    if (v >= 1e15) {                                       /* sehr gross: Exponentialschreibweise */
        int e = 0; while (v >= 10.0) { v /= 10.0; e++; }
        p += w_dtoa(buf + p, v, nk > 6 ? 6 : nk, 1);
        buf[p++] = 'e';
        char t[8]; int l = 0; while (e) { t[l++] = (char)('0' + e % 10); e /= 10; }
        while (l) buf[p++] = t[--l];
        buf[p] = 0; return p;
    }
    double skal = 1.0; for (int i = 0; i < nk; i++) skal *= 10.0;
    double r = w_floor(v * skal + 0.5);
    uint64_t gz = (uint64_t)(r / skal);
    uint64_t fr = (uint64_t)(r - (double)gz * skal);
    char t[24]; int l = 0;
    if (gz == 0) t[l++] = '0';
    while (gz) { t[l++] = (char)('0' + gz % 10); gz /= 10; }
    while (l) buf[p++] = t[--l];
    if (nk > 0) {
        char f[20];
        for (int i = nk - 1; i >= 0; i--) { f[i] = (char)('0' + fr % 10); fr /= 10; }
        int n = nk;
        if (trim) while (n > 0 && f[n - 1] == '0') n--;
        if (n > 0) { buf[p++] = '.'; for (int i = 0; i < n; i++) buf[p++] = f[i]; }
    }
    buf[p] = 0; return p;
}

/* Text -> Zahl (Dezimalpunkt oder -komma, optional Exponent). *ende zeigt hinter die Zahl. */
static inline double w_strtod_ex(const char* s, const char** ende, int komma) {
    const char* p = s; int neg = 0; double v = 0.0; int ziffern = 0;
    if (*p == '-') { neg = 1; p++; } else if (*p == '+') p++;
    while (*p >= '0' && *p <= '9') { v = v * 10.0 + (*p - '0'); p++; ziffern++; }
    if (*p == '.' || (komma && *p == ',')) {
        p++; double f = 0.1;
        while (*p >= '0' && *p <= '9') { v += (*p - '0') * f; f *= 0.1; p++; ziffern++; }
    }
    if (ziffern && (*p == 'e' || *p == 'E')) {
        const char* q = p + 1; int en = 0, ex = 0;
        if (*q == '-') { en = 1; q++; } else if (*q == '+') q++;
        if (*q >= '0' && *q <= '9') {
            while (*q >= '0' && *q <= '9') { ex = ex * 10 + (*q - '0'); q++; }
            v *= w_pow(10.0, en ? -ex : ex); p = q;
        }
    }
    if (!ziffern) { if (ende) *ende = s; return 0.0; }
    if (ende) *ende = p;
    return neg ? -v : v;
}

static inline double w_strtod(const char* s, const char** ende) { return w_strtod_ex(s, ende, 1); }

#endif
