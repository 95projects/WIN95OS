/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Win95OS - SVG-Filterbausteine (siehe svgfx.h). */
#include "svgfx.h"

#ifdef VG_HOST
#include <stdlib.h>
#include <string.h>
#define F_ALLOC(n) malloc(n)
#define F_FREE(p) free(p)
#else
#include "heap.h"
#include "string.h"
#define F_ALLOC(n) kmalloc(n)
#define F_FREE(p) kfree(p)
#endif

typedef int64_t i64;
typedef uint64_t u64;

static const uint8_t LUT_S2L[256] = {0,0,0,0,0,0,0,1,1,1,1,1,1,1,1,1,1,1,2,2,2,2,2,2,2,2,3,3,3,3,3,3,4,4,4,4,4,5,5,5,5,6,6,6,6,7,7,7,8,8,8,8,9,9,9,10,10,10,11,11,12,12,12,13,13,13,14,14,15,15,16,16,17,17,17,18,18,19,19,20,20,21,22,22,23,23,24,24,25,25,26,27,27,28,29,29,30,30,31,32,32,33,34,35,35,36,37,37,38,39,40,41,41,42,43,44,45,45,46,47,48,49,50,51,51,52,53,54,55,56,57,58,59,60,61,62,63,64,65,66,67,68,69,70,71,72,73,74,76,77,78,79,80,81,82,84,85,86,87,88,90,91,92,93,95,96,97,99,100,101,103,104,105,107,108,109,111,112,114,115,116,118,119,121,122,124,125,127,128,130,131,133,134,136,138,139,141,142,144,146,147,149,151,152,154,156,157,159,161,163,164,166,168,170,171,173,175,177,179,181,183,184,186,188,190,192,194,196,198,200,202,204,206,208,210,212,214,216,218,220,222,224,226,229,231,233,235,237,239,242,244,246,248,250,253,255};
static const uint8_t LUT_L2S[256] = {0,13,22,28,34,38,42,46,50,53,56,59,61,64,66,69,71,73,75,77,79,81,83,85,86,88,90,92,93,95,96,98,99,101,102,104,105,106,108,109,110,112,113,114,115,117,118,119,120,121,122,124,125,126,127,128,129,130,131,132,133,134,135,136,137,138,139,140,141,142,143,144,145,146,147,148,148,149,150,151,152,153,154,155,155,156,157,158,159,159,160,161,162,163,163,164,165,166,167,167,168,169,170,170,171,172,173,173,174,175,175,176,177,178,178,179,180,180,181,182,182,183,184,185,185,186,187,187,188,189,189,190,190,191,192,192,193,194,194,195,196,196,197,197,198,199,199,200,200,201,202,202,203,203,204,205,205,206,206,207,208,208,209,209,210,210,211,212,212,213,213,214,214,215,215,216,216,217,218,218,219,219,220,220,221,221,222,222,223,223,224,224,225,226,226,227,227,228,228,229,229,230,230,231,231,232,232,233,233,234,234,235,235,236,236,237,237,238,238,238,239,239,240,240,241,241,242,242,243,243,244,244,245,245,246,246,246,247,247,248,248,249,249,250,250,251,251,251,252,252,253,253,254,254,255,255};

static inline int imin(int a, int b) { return a < b ? a : b; }
static inline int imax(int a, int b) { return a > b ? a : b; }
static inline int clamp8(i64 v) { return v < 0 ? 0 : v > 255 ? 255 : (int)v; }
#define A_(p) ((p) >> 24)
#define R_(p) (((p) >> 16) & 255)
#define G_(p) (((p) >> 8) & 255)
#define B_(p) ((p) & 255)
#define PK(a, r, g, b) (((uint32_t)(a) << 24) | ((uint32_t)(r) << 16) | ((uint32_t)(g) << 8) | (uint32_t)(b))

struct fx* fx_neu(int w, int h) {
    if (w < 1 || h < 1 || (unsigned long)w * (unsigned long)h > VG_MAX_PIXEL) return 0;
    struct fx* f = (struct fx*)F_ALLOC(sizeof *f); if (!f) return 0;
    f->w = w; f->h = h; f->seiten = 0;
    f->p = (uint32_t*)vg_gross_neu((u64)w * h * 4, &f->seiten);
    if (!f->p) { F_FREE(f); return 0; }
    memset(f->p, 0, (size_t)w * h * 4);
    return f;
}
struct fx* fx_kopie(const struct fx* a) {
    struct fx* f = fx_neu(a->w, a->h); if (!f) return 0;
    memcpy(f->p, a->p, (size_t)a->w * a->h * 4); return f;
}
void fx_frei(struct fx* f) { if (!f) return; if (f->p) vg_gross_frei(f->p, f->seiten); F_FREE(f); }
void fx_fuellen(struct fx* f, uint32_t c) { for (long i = 0; i < (long)f->w * f->h; i++) f->p[i] = c; }
void fx_beschneiden(struct fx* f, int x0, int y0, int x1, int y1) {
    for (int y = 0; y < f->h; y++) for (int x = 0; x < f->w; x++) if (x < x0 || x >= x1 || y < y0 || y >= y1) f->p[(long)y * f->w + x] = 0;
}

/* ───── Farbraum ───── */
static uint32_t lut_px(uint32_t p, const uint8_t* lut) {
    uint32_t a = A_(p); if (!a) return 0;
    uint32_t r = R_(p), g = G_(p), b = B_(p);
    if (a != 255) { r = r * 255 / a; g = g * 255 / a; b = b * 255 / a; if (r > 255) r = 255; if (g > 255) g = 255; if (b > 255) b = 255; }
    r = lut[r]; g = lut[g]; b = lut[b];
    if (a != 255) { r = (r * a + 127) / 255; g = (g * a + 127) / 255; b = (b * a + 127) / 255; }
    return PK(a, r, g, b);
}
void fx_nach_linear(struct fx* f) { for (long i = 0; i < (long)f->w * f->h; i++) f->p[i] = lut_px(f->p[i], LUT_S2L); }
void fx_nach_srgb(struct fx* f) { for (long i = 0; i < (long)f->w * f->h; i++) f->p[i] = lut_px(f->p[i], LUT_L2S); }
uint32_t fx_farbe_linear(uint32_t p) { return lut_px(p, LUT_S2L); }
void fx_decke(struct fx* f, int alphamaske) { if (alphamaske) for (long i = 0; i < (long)f->w * f->h; i++) f->p[i] &= 0xFF000000u; }

/* ───── Weichzeichner ───── */
/* Fenster [x-links, x-links+d-1] ueber eine Zeile/Spalte (n Elemente, Abstand step); ausserhalb = transparent */
static void box_linie(uint32_t* base, int n, int step, int d, int links, uint32_t* pre /* 4*(n+1) */, uint32_t* tmp) {
    uint32_t* pa = pre; uint32_t* pr = pre + (n + 1); uint32_t* pg = pre + 2 * (n + 1); uint32_t* pb = pre + 3 * (n + 1);
    pa[0] = pr[0] = pg[0] = pb[0] = 0;
    for (int i = 0; i < n; i++) { uint32_t p = base[(long)i * step]; pa[i + 1] = pa[i] + A_(p); pr[i + 1] = pr[i] + R_(p); pg[i + 1] = pg[i] + G_(p); pb[i + 1] = pb[i] + B_(p); }
    for (int x = 0; x < n; x++) {
        int lo = x - links, hi = x - links + d; if (lo < 0) lo = 0; if (hi > n) hi = n;
        if (hi <= lo) { tmp[x] = 0; continue; }
        tmp[x] = PK((pa[hi] - pa[lo]) / d, (pr[hi] - pr[lo]) / d, (pg[hi] - pg[lo]) / d, (pb[hi] - pb[lo]) / d);
    }
    for (int x = 0; x < n; x++) base[(long)x * step] = tmp[x];
}
static void box_flaeche(struct fx* f, int horizontal, int d, int links) {
    int n = horizontal ? f->w : f->h, lines = horizontal ? f->h : f->w;
    uint32_t* pre = (uint32_t*)F_ALLOC(sizeof(uint32_t) * 4 * (n + 1)); uint32_t* tmp = (uint32_t*)F_ALLOC(sizeof(uint32_t) * n);
    if (!pre || !tmp) { if (pre) F_FREE(pre); if (tmp) F_FREE(tmp); return; }
    for (int k = 0; k < lines; k++) {
        if (horizontal) box_linie(f->p + (long)k * f->w, n, 1, d, links, pre, tmp);
        else box_linie(f->p + k, n, f->w, d, links, pre, tmp);
    }
    F_FREE(pre); F_FREE(tmp);
}
/* e^-t fuer t >= 0 (16.16) */
static i64 expneg(i64 t) {
    int k = 0; while (t > 65536 && k < 24) { t >>= 1; k++; }
    i64 t2 = (t * t) >> 16, t3 = (t2 * t) >> 16, t4 = (t3 * t) >> 16;
    i64 v = 65536 - t + t2 / 2 - t3 / 6 + t4 / 24;
    if (v < 0) v = 0;
    while (k-- > 0) v = (v * v) >> 16;
    return v;
}
static void gauss_linie(uint32_t* base, int n, int step, const i64* w, int r, uint32_t* tmp) {
    for (int x = 0; x < n; x++) {
        i64 sa = 0, sr = 0, sg = 0, sb = 0;
        for (int k = -r; k <= r; k++) { int i = x + k; if (i < 0 || i >= n) continue; uint32_t p = base[(long)i * step]; i64 q = w[k + r]; sa += q * A_(p); sr += q * R_(p); sg += q * G_(p); sb += q * B_(p); }
        tmp[x] = PK(clamp8((sa + 32768) >> 16), clamp8((sr + 32768) >> 16), clamp8((sg + 32768) >> 16), clamp8((sb + 32768) >> 16));
    }
    for (int x = 0; x < n; x++) base[(long)x * step] = tmp[x];
}
static void gauss_flaeche(struct fx* f, int horizontal, vgf sigma) {
    int r = (int)((((i64)sigma * 3 + 65535) >> 16)); if (r < 1) r = 1; if (r > 8) r = 8;
    i64 w[17], sum = 0;
    for (int k = -r; k <= r; k++) { i64 t = ((i64)k * k * 65536) / 2; t = (t * 65536) / (((i64)sigma * sigma) >> 16 ? ((i64)sigma * sigma) >> 16 : 1); w[k + r] = expneg(t); sum += w[k + r]; }
    for (int k = 0; k <= 2 * r; k++) w[k] = (w[k] << 16) / sum;
    int n = horizontal ? f->w : f->h, lines = horizontal ? f->h : f->w;
    uint32_t* tmp = (uint32_t*)F_ALLOC(sizeof(uint32_t) * n); if (!tmp) return;
    for (int k = 0; k < lines; k++) {
        if (horizontal) gauss_linie(f->p + (long)k * f->w, n, 1, w, r, tmp); else gauss_linie(f->p + k, n, f->w, w, r, tmp);
    }
    F_FREE(tmp);
}
static void weich_achse(struct fx* f, int horizontal, vgf s) {
    if (s <= 0) return;
    if (s < 2 * VG_EINS) { gauss_flaeche(f, horizontal, s); return; }
    /* d = floor(s * 3*sqrt(2*pi)/4 + 0.5), sqrt(2 pi) * 3 / 4 = 1.8799712 */
    int d = (int)((((i64)s * 123203) >> 16) + 32768 >> 16);
    if (d < 1) d = 1; if (d > 200) d = 200;
    if (d & 1) { int l = d / 2; box_flaeche(f, horizontal, d, l); box_flaeche(f, horizontal, d, l); box_flaeche(f, horizontal, d, l); }
    else { box_flaeche(f, horizontal, d, d / 2); box_flaeche(f, horizontal, d, d / 2 - 1); box_flaeche(f, horizontal, d + 1, d / 2); }
}
void fx_weich(struct fx* f, vgf sx, vgf sy) { weich_achse(f, 1, sx); weich_achse(f, 0, sy); }

struct fx* fx_versatz(const struct fx* a, int dx, int dy) {
    struct fx* f = fx_neu(a->w, a->h); if (!f) return 0;
    for (int y = 0; y < a->h; y++) { int sy = y - dy; if (sy < 0 || sy >= a->h) continue;
        for (int x = 0; x < a->w; x++) { int sx = x - dx; if (sx < 0 || sx >= a->w) continue; f->p[(long)y * f->w + x] = a->p[(long)sy * a->w + sx]; } }
    return f;
}

/* ───── Farbmatrix, Uebertragung ───── */
static void entmult(uint32_t p, int* a, int* r, int* g, int* b) {
    *a = A_(p); if (!*a) { *r = *g = *b = 0; return; }
    *r = R_(p); *g = G_(p); *b = B_(p);
    if (*a != 255) { *r = clamp8((i64)*r * 255 / *a); *g = clamp8((i64)*g * 255 / *a); *b = clamp8((i64)*b * 255 / *a); }
}
static uint32_t vormult(int a, int r, int g, int b) {
    if (a != 255) { r = (r * a + 127) / 255; g = (g * a + 127) / 255; b = (b * a + 127) / 255; }
    return PK(a, r, g, b);
}
void fx_farbmatrix(struct fx* f, const vgf m[20]) {
    for (long i = 0; i < (long)f->w * f->h; i++) {
        int a, r, g, b; entmult(f->p[i], &a, &r, &g, &b);
        int o[4];
        for (int k = 0; k < 4; k++) {
            i64 v = (i64)m[k * 5] * r + (i64)m[k * 5 + 1] * g + (i64)m[k * 5 + 2] * b + (i64)m[k * 5 + 3] * a + (i64)m[k * 5 + 4] * 255;
            o[k] = clamp8((v + 32768) >> 16);
        }
        f->p[i] = vormult(o[3], o[0], o[1], o[2]);
    }
}
void fx_uebertragung(struct fx* f, const uint8_t lut[4][256]) {
    for (long i = 0; i < (long)f->w * f->h; i++) {
        int a, r, g, b; entmult(f->p[i], &a, &r, &g, &b);
        f->p[i] = vormult(lut[3][a], lut[0][r], lut[1][g], lut[2][b]);
    }
}

/* ───── Komposit, Mischen ───── */
static inline int mul255(int a, int b) { return (a * b + 127) / 255; }
struct fx* fx_komposit(const struct fx* a, const struct fx* b, int op, vgf k1, vgf k2, vgf k3, vgf k4) {
    struct fx* f = fx_neu(a->w, a->h); if (!f) return 0;
    for (long i = 0; i < (long)a->w * a->h; i++) {
        uint32_t pa = a->p[i], pb = b->p[i]; int aa = A_(pa), ab = A_(pb); int ch[4];
        int ca[4] = { A_(pa), R_(pa), G_(pa), B_(pa) }, cb[4] = { A_(pb), R_(pb), G_(pb), B_(pb) };
        for (int k = 0; k < 4; k++) {
            int v;
            switch (op) {
            case FXC_OVER: v = ca[k] + mul255(cb[k], 255 - aa); break;
            case FXC_IN: v = mul255(ca[k], ab); break;
            case FXC_OUT: v = mul255(ca[k], 255 - ab); break;
            case FXC_ATOP: v = mul255(ca[k], ab) + mul255(cb[k], 255 - aa); break;
            case FXC_XOR: v = mul255(ca[k], 255 - ab) + mul255(cb[k], 255 - aa); break;
            default: {
                i64 x = ca[k], y = cb[k];     /* 0..255 -> Q16 Anteile */
                i64 r = ((i64)k1 * x * y) / 255 + (i64)k2 * x + (i64)k3 * y + (i64)k4 * 255;
                v = clamp8((r + 32768) >> 16);
            }
            }
            ch[k] = clamp8(v);
        }
        if (ch[1] > ch[0]) ch[1] = ch[0]; if (ch[2] > ch[0]) ch[2] = ch[0]; if (ch[3] > ch[0]) ch[3] = ch[0];
        f->p[i] = PK(ch[0], ch[1], ch[2], ch[3]);
    }
    return f;
}
static int mischkanal(int modus, int ca, int aa, int cb, int ab) {   /* vormultiplizierte Kanaele; a oben */
    int ra = ca + mul255(cb, 255 - aa), res;
    switch (modus) {
    case FXB_MULTIPLY: res = mul255(ca, cb) + mul255(ca, 255 - ab) + mul255(cb, 255 - aa); break;
    case FXB_SCREEN: res = ca + cb - mul255(ca, cb); break;
    case FXB_DARKEN: { int u = mul255(255 - aa, cb) + ca, v = mul255(255 - ab, ca) + cb; res = u < v ? u : v; } break;
    case FXB_LIGHTEN: { int u = mul255(255 - aa, cb) + ca, v = mul255(255 - ab, ca) + cb; res = u > v ? u : v; } break;
    case FXB_DIFFERENCE: { int m1 = mul255(ca, ab), m2 = mul255(cb, aa); res = ca + cb - 2 * (m1 < m2 ? m1 : m2); } break;
    case FXB_EXCLUSION: res = ca + cb - 2 * mul255(ca, cb); break;
    case FXB_OVERLAY: case FXB_HARDLIGHT: {
        /* auf vormultiplizierten Werten: hard-light(cs, cb) mit cs = ca, Bezug aa; overlay vertauscht die Rollen */
        int cs = modus == FXB_HARDLIGHT ? ca : cb, as = modus == FXB_HARDLIGHT ? aa : ab, cd = modus == FXB_HARDLIGHT ? cb : ca, ad = modus == FXB_HARDLIGHT ? ab : aa, b;
        if (2 * cs <= as) b = 2 * mul255(cs, cd); else b = mul255(as, ad) - 2 * mul255(ad - cd, as - cs);
        res = b + mul255(ca, 255 - ab) + mul255(cb, 255 - aa);
    } break;
    default: res = ra;
    }
    return clamp8(res);
}
struct fx* fx_mischen(const struct fx* a, const struct fx* b, int modus) {
    struct fx* f = fx_neu(a->w, a->h); if (!f) return 0;
    for (long i = 0; i < (long)a->w * a->h; i++) {
        uint32_t pa = a->p[i], pb = b->p[i]; int aa = A_(pa), ab = A_(pb);
        int oa = aa + ab - mul255(aa, ab);
        int r = mischkanal(modus, R_(pa), aa, R_(pb), ab), g = mischkanal(modus, G_(pa), aa, G_(pb), ab), bl = mischkanal(modus, B_(pa), aa, B_(pb), ab);
        if (r > oa) r = oa; if (g > oa) g = oa; if (bl > oa) bl = oa;
        f->p[i] = PK(oa, r, g, bl);
    }
    return f;
}

/* ───── Morphologie ───── */
struct fx* fx_morph(const struct fx* a, int rx, int ry, int dilate) {
    if (rx > 40) rx = 40; if (ry > 40) ry = 40;
    struct fx* t = fx_neu(a->w, a->h); struct fx* f = fx_neu(a->w, a->h);
    if (!t || !f) { fx_frei(t); fx_frei(f); return 0; }
    for (int y = 0; y < a->h; y++) for (int x = 0; x < a->w; x++) {
        int m[4]; for (int k = 0; k < 4; k++) m[k] = dilate ? 0 : 255;
        for (int i = x - rx; i <= x + rx; i++) {
            uint32_t p = (i < 0 || i >= a->w) ? 0 : a->p[(long)y * a->w + i];
            int c[4] = { A_(p), R_(p), G_(p), B_(p) };
            for (int k = 0; k < 4; k++) { if (dilate) { if (c[k] > m[k]) m[k] = c[k]; } else if (c[k] < m[k]) m[k] = c[k]; }
        }
        t->p[(long)y * a->w + x] = PK(m[0], m[1], m[2], m[3]);
    }
    for (int y = 0; y < a->h; y++) for (int x = 0; x < a->w; x++) {
        int m[4]; for (int k = 0; k < 4; k++) m[k] = dilate ? 0 : 255;
        for (int j = y - ry; j <= y + ry; j++) {
            uint32_t p = (j < 0 || j >= a->h) ? 0 : t->p[(long)j * a->w + x];
            int c[4] = { A_(p), R_(p), G_(p), B_(p) };
            for (int k = 0; k < 4; k++) { if (dilate) { if (c[k] > m[k]) m[k] = c[k]; } else if (c[k] < m[k]) m[k] = c[k]; }
        }
        f->p[(long)y * a->w + x] = PK(m[0], m[1], m[2], m[3]);
    }
    fx_frei(t);
    return f;
}

/* ───── Verschiebung, Faltung, Kachel ───── */
struct fx* fx_verschieben(const struct fx* a, const struct fx* map, vgf sx, vgf sy, int xk, int yk) {
    struct fx* f = fx_neu(a->w, a->h); if (!f) return 0;
    for (int y = 0; y < a->h; y++) for (int x = 0; x < a->w; x++) {
        int al, r, g, b; entmult(map->p[(long)y * a->w + x], &al, &r, &g, &b);
        int c[4] = { r, g, b, al };
        i64 dx = ((i64)sx * (c[xk] - 128)) / 255, dy = ((i64)sy * (c[yk] - 128)) / 255;      /* Q16-Pixel */
        int px = x + (int)((dx + 32768) >> 16), py = y + (int)((dy + 32768) >> 16);
        if (px < 0 || py < 0 || px >= a->w || py >= a->h) continue;
        f->p[(long)y * a->w + x] = a->p[(long)py * a->w + px];
    }
    return f;
}
struct fx* fx_faltung(const struct fx* a, int ox, int oy, const vgf* kern, vgf teiler, vgf bias, int tx, int ty, int rand, int alpha_behalten) {
    struct fx* f = fx_neu(a->w, a->h); if (!f) return 0;
    if (teiler == 0) teiler = VG_EINS;
    for (int y = 0; y < a->h; y++) for (int x = 0; x < a->w; x++) {
        i64 s[4] = { 0, 0, 0, 0 };
        for (int j = 0; j < oy; j++) for (int i = 0; i < ox; i++) {
            int xx = x - tx + i, yy = y - ty + j;
            uint32_t p;
            if (xx < 0 || yy < 0 || xx >= a->w || yy >= a->h) {
                if (rand == 2) continue;
                if (rand == 1) { xx = ((xx % a->w) + a->w) % a->w; yy = ((yy % a->h) + a->h) % a->h; }
                else { xx = xx < 0 ? 0 : xx >= a->w ? a->w - 1 : xx; yy = yy < 0 ? 0 : yy >= a->h ? a->h - 1 : yy; }
            }
            p = a->p[(long)yy * a->w + xx];
            i64 kv = kern[(oy - 1 - j) * ox + (ox - 1 - i)];
            int ar, rr, gg, bb; if (alpha_behalten) entmult(p, &ar, &rr, &gg, &bb); else { ar = A_(p); rr = R_(p); gg = G_(p); bb = B_(p); }
            s[0] += kv * ar; s[1] += kv * rr; s[2] += kv * gg; s[3] += kv * bb;
        }
        int o[4];
        for (int k = 0; k < 4; k++) o[k] = clamp8(((s[k] << 16) / teiler + (i64)bias * 255 + 32768) >> 16);
        if (alpha_behalten) { int a0 = A_(a->p[(long)y * a->w + x]); f->p[(long)y * a->w + x] = vormult(a0, o[1], o[2], o[3]); }
        else { if (o[1] > o[0]) o[1] = o[0]; if (o[2] > o[0]) o[2] = o[0]; if (o[3] > o[0]) o[3] = o[0]; f->p[(long)y * a->w + x] = PK(o[0], o[1], o[2], o[3]); }
    }
    return f;
}
void fx_kachel(struct fx* f, const struct fx* a, int x0, int y0, int w, int h) {
    if (w < 1 || h < 1) return;
    for (int y = 0; y < f->h; y++) for (int x = 0; x < f->w; x++) {
        int sx = x0 + (((x - x0) % w) + w) % w, sy = y0 + (((y - y0) % h) + h) % h;
        f->p[(long)y * f->w + x] = (sx >= 0 && sy >= 0 && sx < a->w && sy < a->h) ? a->p[(long)sy * a->w + sx] : 0;
    }
}

/* ───── Turbulenz (Perlin, wie in der SVG-Spezifikation, in 16.16) ───── */
#define T_BS 0x100
#define T_BM 0xff
#define T_N 0x1000
static int t_lat[T_BS + T_BS + 2]; static int32_t t_grad[4][T_BS + T_BS + 2][2];
static int t_seed_geladen = -1;
static int t_zufall(int seed) { int r = 16807 * (seed % 127773) - 2836 * (seed / 127773); if (r <= 0) r += 2147483647; return r; }
static void t_init(int seed) {
    if (seed == t_seed_geladen) return;
    t_seed_geladen = seed;
    if (seed <= 0) seed = -(seed % (2147483647 - 1)) + 1;
    if (seed > 2147483647 - 1) seed = 2147483647 - 1;
    for (int k = 0; k < 4; k++) for (int i = 0; i < T_BS; i++) {
        t_lat[i] = i;
        i64 g[2];
        for (int j = 0; j < 2; j++) { seed = t_zufall(seed); g[j] = (((i64)(seed % (T_BS + T_BS)) - T_BS) << 16) / T_BS; }
        i64 s = vg_wurzel((vgf)(((g[0] * g[0]) >> 16) + ((g[1] * g[1]) >> 16)));
        if (s == 0) s = 65536;
        for (int j = 0; j < 2; j++) t_grad[k][i][j] = (int32_t)((g[j] << 16) / s);
    }
    for (int i = T_BS - 1; i > 0; i--) { int k = t_lat[i]; seed = t_zufall(seed); int j = seed % T_BS; t_lat[i] = t_lat[j]; t_lat[j] = k; }
    for (int i = 0; i < T_BS + 2; i++) {
        t_lat[T_BS + i] = t_lat[i];
        for (int k = 0; k < 4; k++) for (int j = 0; j < 2; j++) t_grad[k][T_BS + i][j] = t_grad[k][i][j];
    }
}
static inline i64 s_kurve(i64 t) { return (((t * t) >> 16) * ((3 << 16) - 2 * t)) >> 16; }
static inline i64 lerp_(i64 t, i64 a, i64 b) { return a + (((b - a) * t) >> 16); }
static i64 rauschen(int ch, i64 vx, i64 vy) {
    i64 tx = vx + ((i64)T_N << 16), ty = vy + ((i64)T_N << 16);
    int bx0 = (int)(tx >> 16) & T_BM, bx1 = (bx0 + 1) & T_BM, by0 = (int)(ty >> 16) & T_BM, by1 = (by0 + 1) & T_BM;
    i64 rx0 = tx & 0xFFFF, rx1 = rx0 - 65536, ry0 = ty & 0xFFFF, ry1 = ry0 - 65536;
    int i = t_lat[bx0], j = t_lat[bx1];
    int b00 = t_lat[i + by0], b10 = t_lat[j + by0], b01 = t_lat[i + by1], b11 = t_lat[j + by1];
    i64 sx = s_kurve(rx0), sy = s_kurve(ry0);
    const int32_t* q;
    q = t_grad[ch][b00]; i64 u = (rx0 * q[0] + ry0 * q[1]) >> 16;
    q = t_grad[ch][b10]; i64 v = (rx1 * q[0] + ry0 * q[1]) >> 16;
    i64 a = lerp_(sx, u, v);
    q = t_grad[ch][b01]; u = (rx0 * q[0] + ry1 * q[1]) >> 16;
    q = t_grad[ch][b11]; v = (rx1 * q[0] + ry1 * q[1]) >> 16;
    i64 b = lerp_(sx, u, v);
    return lerp_(sy, a, b);
}
void fx_turbulenz(struct fx* f, const struct vg_matrix* m, int ox, int oy, vgf bfx, vgf bfy, int oktaven, int seed, int fraktal) {
    if (oktaven < 1) oktaven = 1; if (oktaven > 8) oktaven = 8;
    t_init(seed);
    for (int y = 0; y < f->h; y++) for (int x = 0; x < f->w; x++) {
        vgf ux, uy; vg_punkt(m, (x + ox) * VG_EINS, (y + oy) * VG_EINS, &ux, &uy);
        int c[4];
        for (int ch = 0; ch < 4; ch++) {
            i64 sum = 0, fx_ = ((i64)ux * bfx) >> 16, fy_ = ((i64)uy * bfy) >> 16; int ratio = 1;
            for (int o = 0; o < oktaven; o++) {
                i64 n = rauschen(ch, fx_, fy_);
                if (!fraktal && n < 0) n = -n;
                sum += n / ratio; fx_ <<= 1; fy_ <<= 1; ratio <<= 1;
            }
            if (fraktal) sum = (sum + 65536) / 2;
            c[ch] = clamp8((sum * 255 + 32768) >> 16);
        }
        f->p[(long)y * f->w + x] = vormult(c[3], c[0], c[1], c[2]);
    }
}

/* ───── Beleuchtung ───── */
struct fx* fx_beleuchtung(const struct fx* a, const struct fx_licht* l, int spiegel, vgf flaeche, vgf konst, vgf expo, vgf dsx, vgf dsy, uint32_t farbe) {
    struct fx* f = fx_neu(a->w, a->h); if (!f) return 0;
    int w = a->w, h = a->h;
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
        #define HOEHE(X, Y) ((i64)flaeche * A_(a->p[(long)(imin(imax(Y, 0), h - 1)) * w + imin(imax(X, 0), w - 1)]) / 255)
        /* Sobel-Normale (vereinfachte Randbehandlung: Rand wird gespiegelt/geklemmt) */
        i64 h00 = HOEHE(x - 1, y - 1), h10 = HOEHE(x, y - 1), h20 = HOEHE(x + 1, y - 1), h01 = HOEHE(x - 1, y), h21 = HOEHE(x + 1, y), h02 = HOEHE(x - 1, y + 1), h12 = HOEHE(x, y + 1), h22 = HOEHE(x + 1, y + 1);
        #undef HOEHE
        i64 nx = -((h20 + 2 * h21 + h22) - (h00 + 2 * h01 + h02)) / 4, ny = -((h02 + 2 * h12 + h22) - (h00 + 2 * h10 + h20)) / 4;     /* Q16 */
        nx = nx * 255 / 255; ny = ny * 255 / 255;
        i64 z = a->p[(long)y * w + x] >> 24; z = (i64)flaeche * z / 255;
        i64 lx, ly, lz;
        if (l->art == 0) { vgf s1, c1, s2, c2; vg_sincos(l->azim, &s1, &c1); vg_sincos(l->elev, &s2, &c2); lx = ((i64)c1 * c2) >> 16; ly = ((i64)s1 * c2) >> 16; lz = s2; }
        else { lx = l->x - (i64)x * VG_EINS; ly = l->y - (i64)y * VG_EINS; lz = l->z - z; }
        i64 len = vg_wurzel((vgf)(((lx * lx) >> 16) + ((ly * ly) >> 16) + ((lz * lz) >> 16))); if (len == 0) len = 1;
        i64 lnx = (lx << 16) / len, lny = (ly << 16) / len, lnz = (lz << 16) / len;
        i64 ncx = dsx ? nx : nx, ncy = ny;       /* surfaceScale steckt in der Hoehe */
        i64 nl = vg_wurzel((vgf)(((ncx * ncx) >> 16) + ((ncy * ncy) >> 16) + (65536))); if (nl == 0) nl = 1;
        i64 nnx = (-ncx << 16) / nl * 0 + (ncx << 16) / nl, nny = (ncy << 16) / nl, nnz = (65536LL << 16) / nl;
        i64 cr = R_(farbe), cg = G_(farbe), cb = B_(farbe);
        i64 fac;
        if (l->art == 2) {      /* Scheinwerfer: Abstrahlkegel */
            i64 sx2 = l->px - l->x, sy2 = l->py - l->y, sz2 = l->pz - l->z;
            i64 sl = vg_wurzel((vgf)(((sx2 * sx2) >> 16) + ((sy2 * sy2) >> 16) + ((sz2 * sz2) >> 16))); if (sl == 0) sl = 1;
            i64 dot = -((lnx * sx2 + lny * sy2 + lnz * sz2) >> 16) * 65536 / sl;     /* -L.S */
            if (dot <= 0) { cr = cg = cb = 0; }
            else if (l->kegel && dot < l->kegel) { cr = cg = cb = 0; }
            else { i64 p = 65536; int e = (int)(l->ex >> 16); if (e < 1) e = 1; if (e > 16) e = 16; for (int q = 0; q < e; q++) p = (p * dot) >> 16; cr = cr * p >> 16; cg = cg * p >> 16; cb = cb * p >> 16; }
        }
        if (!spiegel) {
            i64 d = (nnx * lnx + nny * lny + nnz * lnz) >> 16; if (d < 0) d = 0;
            fac = ((i64)konst * d) >> 16;
            int r = clamp8((cr * fac) >> 16), g = clamp8((cg * fac) >> 16), b = clamp8((cb * fac) >> 16);
            f->p[(long)y * w + x] = PK(255, r, g, b);
        } else {
            i64 hx = lnx, hy = lny, hz = lnz + 65536; i64 hl = vg_wurzel((vgf)(((hx * hx) >> 16) + ((hy * hy) >> 16) + ((hz * hz) >> 16))); if (hl == 0) hl = 1;
            hx = (hx << 16) / hl; hy = (hy << 16) / hl; hz = (hz << 16) / hl;
            i64 d = (nnx * hx + nny * hy + nnz * hz) >> 16; if (d < 0) d = 0;
            i64 p = 65536; int e = (int)(expo >> 16); if (e < 1) e = 1; if (e > 128) e = 128;
            for (int q = 0; q < e; q++) p = (p * d) >> 16;
            fac = ((i64)konst * p) >> 16;
            int r = clamp8((cr * fac) >> 16), g = clamp8((cg * fac) >> 16), b = clamp8((cb * fac) >> 16);
            int al = r > g ? (r > b ? r : b) : (g > b ? g : b);
            f->p[(long)y * w + x] = PK(al, r, g, b);
        }
    }
    return f;
}
