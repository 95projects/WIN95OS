/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* wgpu.c - Teil 1: Formate, Texel-Kodierung, Abtastung, Kopien (WebGPU Stufe B) */
#include "wgpu.h"
#include "glsl.h"
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#define R_ WPF_RENDER
#define B_ WPF_BLEND
#define S_ WPF_STORAGE
#define M_ WPF_MSAA
#define L_ WPF_FILTER
#define FM(nm, bpt, nch, bits, ty, srgb, bgra, cls, fl) { nm, bpt, nch, bits, ty, srgb, bgra, 0, 0, cls, 0, fl }
#define FD(nm, bpt, dep, st) { nm, bpt, 1, 0, WP_FLOAT, 0, 0, dep, st, st && !dep ? 2 : 0, 0, R_ | M_ }
static const struct wp_fmt FT[] = {
    FM("", 0, 0, 0, 0, 0, 0, 0, 0),
    FM("r8unorm", 1, 1, 8, WP_UNORM, 0, 0, 0, R_ | B_ | M_ | L_), FM("r8snorm", 1, 1, 8, WP_SNORM, 0, 0, 0, L_), FM("r8uint", 1, 1, 8, WP_UINT, 0, 0, 2, R_ | M_), FM("r8sint", 1, 1, 8, WP_SINT, 0, 0, 1, R_ | M_),
    FM("rg8unorm", 2, 2, 8, WP_UNORM, 0, 0, 0, R_ | B_ | M_ | L_), FM("rg8snorm", 2, 2, 8, WP_SNORM, 0, 0, 0, L_), FM("rg8uint", 2, 2, 8, WP_UINT, 0, 0, 2, R_ | M_), FM("rg8sint", 2, 2, 8, WP_SINT, 0, 0, 1, R_ | M_),
    FM("rgba8unorm", 4, 4, 8, WP_UNORM, 0, 0, 0, R_ | B_ | M_ | L_ | S_), FM("rgba8unorm-srgb", 4, 4, 8, WP_UNORM, 1, 0, 0, R_ | B_ | M_ | L_), FM("rgba8snorm", 4, 4, 8, WP_SNORM, 0, 0, 0, L_ | S_),
    FM("rgba8uint", 4, 4, 8, WP_UINT, 0, 0, 2, R_ | M_ | S_), FM("rgba8sint", 4, 4, 8, WP_SINT, 0, 0, 1, R_ | M_ | S_),
    FM("bgra8unorm", 4, 4, 8, WP_UNORM, 0, 1, 0, R_ | B_ | M_ | L_ | WPF_FEAT_BGRA_STOR), FM("bgra8unorm-srgb", 4, 4, 8, WP_UNORM, 1, 1, 0, R_ | B_ | M_ | L_),
    FM("r16uint", 2, 1, 16, WP_UINT, 0, 0, 2, R_ | M_), FM("r16sint", 2, 1, 16, WP_SINT, 0, 0, 1, R_ | M_), FM("r16float", 2, 1, 16, WP_FLOAT, 0, 0, 0, R_ | B_ | M_ | L_),
    FM("rg16uint", 4, 2, 16, WP_UINT, 0, 0, 2, R_ | M_), FM("rg16sint", 4, 2, 16, WP_SINT, 0, 0, 1, R_ | M_), FM("rg16float", 4, 2, 16, WP_FLOAT, 0, 0, 0, R_ | B_ | M_ | L_),
    FM("rgba16uint", 8, 4, 16, WP_UINT, 0, 0, 2, R_ | M_ | S_), FM("rgba16sint", 8, 4, 16, WP_SINT, 0, 0, 1, R_ | M_ | S_), FM("rgba16float", 8, 4, 16, WP_FLOAT, 0, 0, 0, R_ | B_ | M_ | L_ | S_),
    FM("r32uint", 4, 1, 32, WP_UINT, 0, 0, 2, R_ | S_), FM("r32sint", 4, 1, 32, WP_SINT, 0, 0, 1, R_ | S_), FM("r32float", 4, 1, 32, WP_FLOAT, 0, 0, 0, R_ | M_ | S_ | WPF_FEAT_F32BLEND),
    FM("rg32uint", 8, 2, 32, WP_UINT, 0, 0, 2, R_ | S_), FM("rg32sint", 8, 2, 32, WP_SINT, 0, 0, 1, R_ | S_), FM("rg32float", 8, 2, 32, WP_FLOAT, 0, 0, 0, R_ | S_ | WPF_FEAT_F32BLEND),
    FM("rgba32uint", 16, 4, 32, WP_UINT, 0, 0, 2, R_ | S_), FM("rgba32sint", 16, 4, 32, WP_SINT, 0, 0, 1, R_ | S_), FM("rgba32float", 16, 4, 32, WP_FLOAT, 0, 0, 0, R_ | S_ | WPF_FEAT_F32BLEND),
    FM("rgb10a2uint", 4, 4, 0, WP_PACKED, 0, 0, 2, R_ | M_), FM("rgb10a2unorm", 4, 4, 0, WP_PACKED, 0, 0, 0, R_ | B_ | M_ | L_),
    FM("rg11b10ufloat", 4, 3, 0, WP_PACKED, 0, 0, 0, L_ | WPF_FEAT_RG11), FM("rgb9e5ufloat", 4, 3, 0, WP_PACKED, 0, 0, 0, L_),
    FD("stencil8", 1, 0, 1), FD("depth16unorm", 2, 1, 0), FD("depth24plus", 4, 1, 0), FD("depth24plus-stencil8", 4, 1, 1), FD("depth32float", 4, 1, 0), FD("depth32float-stencil8", 4, 1, 1),
};
#define NF ((int)(sizeof FT / sizeof FT[0]))
int wpf_depth16, wpf_depth24, wpf_depth24s8, wpf_depth32, wpf_depth32s8, wpf_stencil8;
int wp_nfmt(void) { return NF; }
const struct wp_fmt* wp_fmt(int id) { return id > 0 && id < NF ? &FT[id] : 0; }
int wp_fmt_find(const char* n) { for (int i = 1; i < NF; i++) if (!strcmp(FT[i].name, n)) return i; return 0; }

static float LUT_SRGB[256]; static volatile int lut_ready;
static float f_pow(float x, float y) { return gm_pow(x, y); }
static void tables_init(void) {
    if (__atomic_load_n(&lut_ready, __ATOMIC_ACQUIRE)) return;
    for (int i = 0; i < 256; i++) { float c = (float)i / 255.0f; LUT_SRGB[i] = c <= 0.04045f ? c / 12.92f : f_pow((c + 0.055f) / 1.055f, 2.4f); }
    wpf_depth16 = wp_fmt_find("depth16unorm"); wpf_depth24 = wp_fmt_find("depth24plus"); wpf_depth24s8 = wp_fmt_find("depth24plus-stencil8");
    wpf_depth32 = wp_fmt_find("depth32float"); wpf_depth32s8 = wp_fmt_find("depth32float-stencil8"); wpf_stencil8 = wp_fmt_find("stencil8");
    __atomic_store_n(&lut_ready, 1, __ATOMIC_RELEASE);
}
static uint8_t lin_to_srgb8(float c) {
    if (!(c > 0.0f)) return 0; if (c >= 1.0f) return 255;
    int lo = 0, hi = 255;   /* groesstes i mit LUT[i] <= c, dann naechster Nachbar */
    while (hi - lo > 1) { int mid = (lo + hi) >> 1; if (LUT_SRGB[mid] <= c) lo = mid; else hi = mid; }
    return (c - LUT_SRGB[lo] <= LUT_SRGB[hi] - c) ? (uint8_t)lo : (uint8_t)hi;
}
static inline uint32_t f2w(float f) { uint32_t w; memcpy(&w, &f, 4); return w; }
static inline float w2f(uint32_t w) { float f; memcpy(&f, &w, 4); return f; }
static inline float fclampf(float x, float lo, float hi) { return x < lo ? lo : x > hi ? hi : x; }
static inline int iround(float x) { return (int)(x >= 0 ? x + 0.5f : x - 0.5f); }

/* ───── gepackte Formate ───── */
static float u11f(uint32_t v) { uint32_t e = v >> 6, m = v & 63; if (e == 0) return (float)m * (1.0f / 64.0f) * 6.103515625e-05f; if (e == 31) return m ? w2f(0x7FC00000u) : w2f(0x7F800000u); return (1.0f + (float)m / 64.0f) * gm_exp2((float)((int)e - 15)); }
static float u10f(uint32_t v) { uint32_t e = v >> 5, m = v & 31; if (e == 0) return (float)m * (1.0f / 32.0f) * 6.103515625e-05f; if (e == 31) return m ? w2f(0x7FC00000u) : w2f(0x7F800000u); return (1.0f + (float)m / 32.0f) * gm_exp2((float)((int)e - 15)); }
static uint32_t f2u11(float f) {
    if (!(f > 0)) return 0; if (f >= 65024.0f) return 0x7BF; int e = 0; float m = f;
    while (m >= 2.0f) { m *= 0.5f; e++; } while (m < 1.0f && e > -15) { m *= 2.0f; e--; }
    if (e <= -15) { int q = iround(f / 6.103515625e-05f * 64.0f); return q < 0 ? 0 : q > 63 ? 0x40 : (uint32_t)q; }
    int q = iround((m - 1.0f) * 64.0f); if (q >= 64) { q = 0; e++; } if (e > 15) return 0x7BF; return ((uint32_t)(e + 15) << 6) | (uint32_t)q;
}
static uint32_t f2u10(float f) {
    if (!(f > 0)) return 0; if (f >= 64512.0f) return 0x3DF; int e = 0; float m = f;
    while (m >= 2.0f) { m *= 0.5f; e++; } while (m < 1.0f && e > -15) { m *= 2.0f; e--; }
    if (e <= -15) { int q = iround(f / 6.103515625e-05f * 32.0f); return q < 0 ? 0 : q > 31 ? 0x20 : (uint32_t)q; }
    int q = iround((m - 1.0f) * 32.0f); if (q >= 32) { q = 0; e++; } if (e > 15) return 0x3DF; return ((uint32_t)(e + 15) << 5) | (uint32_t)q;
}

/* ───── Texel dekodieren / kodieren ───── */
static void dec(int fid, const uint8_t* p, uint32_t out[4]) {
    const struct wp_fmt* f = &FT[fid]; uint32_t one = f->cls == 0 ? 0x3F800000u : 1u;
    out[0] = out[1] = out[2] = 0; out[3] = one;
    if (f->depth || f->stencil) {
        if (fid == wpf_stencil8) { out[0] = p[0]; return; }
        if (fid == wpf_depth16) { uint16_t v; memcpy(&v, p, 2); out[0] = f2w((float)v / 65535.0f); return; }
        memcpy(&out[0], p, 4); return;
    }
    int n = f->nch;
    if (f->type == WP_PACKED) {
        uint32_t v; memcpy(&v, p, 4);
        if (!strcmp(f->name, "rgb10a2uint")) { out[0] = v & 1023; out[1] = (v >> 10) & 1023; out[2] = (v >> 20) & 1023; out[3] = v >> 30; }
        else if (!strcmp(f->name, "rgb10a2unorm")) { out[0] = f2w((float)(v & 1023) / 1023.0f); out[1] = f2w((float)((v >> 10) & 1023) / 1023.0f); out[2] = f2w((float)((v >> 20) & 1023) / 1023.0f); out[3] = f2w((float)(v >> 30) / 3.0f); }
        else if (!strcmp(f->name, "rg11b10ufloat")) { out[0] = f2w(u11f(v & 0x7FF)); out[1] = f2w(u11f((v >> 11) & 0x7FF)); out[2] = f2w(u10f(v >> 22)); }
        else { int e = (int)(v >> 27); float sc = gm_exp2((float)(e - 15 - 9)); out[0] = f2w((float)(v & 511) * sc); out[1] = f2w((float)((v >> 9) & 511) * sc); out[2] = f2w((float)((v >> 18) & 511) * sc); }
        return;
    }
    for (int c = 0; c < n; c++) {
        int pc = c; if (f->bgra && c < 3) pc = 2 - c;
        uint32_t w;
        if (f->bits == 8) {
            uint8_t b = p[pc];
            switch (f->type) {
            case WP_UNORM: if (f->srgb && c < 3) w = f2w(LUT_SRGB[b]); else w = f2w((float)b / 255.0f); break;
            case WP_SNORM: { float x = (float)(int8_t)b / 127.0f; if (x < -1.0f) x = -1.0f; w = f2w(x); break; }
            case WP_UINT: w = b; break; default: w = (uint32_t)(int32_t)(int8_t)b;
            }
        } else if (f->bits == 16) {
            uint16_t b; memcpy(&b, p + pc * 2, 2);
            switch (f->type) { case WP_FLOAT: w = f2w(gm_h2f(b)); break; case WP_UINT: w = b; break; default: w = (uint32_t)(int32_t)(int16_t)b; }
        } else memcpy(&w, p + pc * 4, 4);
        out[c] = w;
    }
}
static uint32_t cvt_int(const struct wp_fmt* f, uint32_t w, int bits) {
    if (f->type == WP_UINT) { uint32_t mx = bits >= 32 ? 0xFFFFFFFFu : (1u << bits) - 1; return w > mx ? mx : w; }
    int32_t v = (int32_t)w; int32_t mx = bits >= 32 ? 0x7FFFFFFF : (1 << (bits - 1)) - 1, mn = -mx - 1; return (uint32_t)(v > mx ? mx : v < mn ? mn : v);
}
static void enc(int fid, const uint32_t in[4], uint8_t* p) {
    const struct wp_fmt* f = &FT[fid];
    if (f->depth || f->stencil) {
        if (fid == wpf_stencil8) { p[0] = (uint8_t)in[0]; return; }
        if (fid == wpf_depth16) { uint16_t v = (uint16_t)iround(fclampf(w2f(in[0]), 0.0f, 1.0f) * 65535.0f); memcpy(p, &v, 2); return; }
        memcpy(p, &in[0], 4); return;
    }
    int n = f->nch;
    if (f->type == WP_PACKED) {
        uint32_t v;
        if (!strcmp(f->name, "rgb10a2uint")) { uint32_t a = in[0] > 1023 ? 1023 : in[0], b = in[1] > 1023 ? 1023 : in[1], c = in[2] > 1023 ? 1023 : in[2], d = in[3] > 3 ? 3 : in[3]; v = a | (b << 10) | (c << 20) | (d << 30); }
        else if (!strcmp(f->name, "rgb10a2unorm")) v = (uint32_t)iround(fclampf(w2f(in[0]), 0, 1) * 1023.0f) | ((uint32_t)iround(fclampf(w2f(in[1]), 0, 1) * 1023.0f) << 10) | ((uint32_t)iround(fclampf(w2f(in[2]), 0, 1) * 1023.0f) << 20) | ((uint32_t)iround(fclampf(w2f(in[3]), 0, 1) * 3.0f) << 30);
        else if (!strcmp(f->name, "rg11b10ufloat")) v = f2u11(w2f(in[0])) | (f2u11(w2f(in[1])) << 11) | (f2u10(w2f(in[2])) << 22);
        else {
            float r = fclampf(w2f(in[0]), 0, 65408.0f), g = fclampf(w2f(in[1]), 0, 65408.0f), b = fclampf(w2f(in[2]), 0, 65408.0f); float mx = r > g ? r : g; if (b > mx) mx = b;
            if (!(mx > 0)) v = 0; else {
                int e = 0; float m = mx; while (m >= 2.0f) { m *= 0.5f; e++; } while (m < 1.0f && e > -16) { m *= 2.0f; e--; }
                int ex = e + 1; if (ex < -15) ex = -15; float sc = gm_exp2((float)(ex - 9)); int ri = iround(r / sc), gi = iround(g / sc), bi = iround(b / sc);
                if (ri > 511 || gi > 511 || bi > 511) { ex++; sc = gm_exp2((float)(ex - 9)); ri = iround(r / sc); gi = iround(g / sc); bi = iround(b / sc); }
                v = (uint32_t)ri | ((uint32_t)gi << 9) | ((uint32_t)bi << 18) | ((uint32_t)(ex + 15) << 27);
            }
        }
        memcpy(p, &v, 4); return;
    }
    for (int c = 0; c < n; c++) {
        int pc = c; if (f->bgra && c < 3) pc = 2 - c; uint32_t w = in[c];
        if (f->bits == 8) {
            uint8_t b;
            switch (f->type) {
            case WP_UNORM: if (f->srgb && c < 3) b = lin_to_srgb8(w2f(w)); else b = (uint8_t)iround(fclampf(w2f(w), 0.0f, 1.0f) * 255.0f); break;
            case WP_SNORM: b = (uint8_t)(int8_t)iround(fclampf(w2f(w), -1.0f, 1.0f) * 127.0f); break;
            default: b = (uint8_t)cvt_int(f, w, 8);
            }
            p[pc] = b;
        } else if (f->bits == 16) {
            uint16_t b = f->type == WP_FLOAT ? gm_f2h(w2f(w)) : (uint16_t)cvt_int(f, w, 16); memcpy(p + pc * 2, &b, 2);
        } else memcpy(p + pc * 4, &w, 4);
    }
}

/* ───── Layout ───── */
int wp_lvw(const struct wg_tex* t, int l) { int v = t->w >> l; return v < 1 ? 1 : v; }
int wp_lvh(const struct wg_tex* t, int l) { int v = t->h >> l; return v < 1 ? 1 : v; }
int wp_lvd(const struct wg_tex* t, int l) { if (t->dim != 3) return t->d < 1 ? 1 : t->d; int v = t->d >> l; return v < 1 ? 1 : v; }
size_t wp_tex_prep(struct wg_tex* t) {
    tables_init();
    const struct wp_fmt* f = wp_fmt(t->fmt); if (!f || t->levels < 1 || t->levels > WP_MAXLV || t->w < 1 || t->h < 1 || t->d < 1 || t->samples < 1) return 0;
    t->bpt0 = f->bpt; t->bpt1 = (f->depth && f->stencil) ? 1 : 0;
    size_t c0 = 0, c1 = 0; const size_t LIM = (size_t)1 << 31;
    for (int l = 0; l < t->levels; l++) {
        size_t texels = (size_t)wp_lvw(t, l) * (size_t)wp_lvh(t, l) * (size_t)wp_lvd(t, l);
        t->lv0[l] = c0; t->lv1[l] = c1;
        c0 += texels * (size_t)t->bpt0 * (size_t)t->samples; c1 += texels * (size_t)t->bpt1 * (size_t)t->samples;
        if (c0 + c1 > LIM) return 0;
    }
    for (int l = 0; l < t->levels; l++) t->lv1[l] += c0;
    t->total = c0 + c1; return t->total;
}
static inline uint8_t* tex_ptr(const struct wg_tex* t, int plane, int level, int z, int x, int y, int sample) {
    int w = wp_lvw(t, level), h = wp_lvh(t, level); int bpt = plane ? t->bpt1 : t->bpt0;
    size_t base = plane ? t->lv1[level] : t->lv0[level];
    return t->data + base + ((((size_t)z * (size_t)h + (size_t)y) * (size_t)w + (size_t)x) * (size_t)t->samples + (size_t)sample) * (size_t)bpt;
}
static inline int plane_of(const struct wp_fmt* f, int aspect) { return (f->depth && f->stencil && aspect == 2) ? 1 : 0; }
void wp_fetch(const struct wg_tex* t, int level, int z, int x, int y, int sample, uint32_t out[4]) {
    const struct wp_fmt* f = &FT[t->fmt];
    if (f->stencil && (t->aspect == 2 || !f->depth)) {   /* Schablone: als u32 */
        uint8_t* p = tex_ptr(t, f->depth ? 1 : 0, level, z, x, y, sample); out[0] = p[0]; out[1] = out[2] = 0; out[3] = 1; return;
    }
    uint8_t* p = tex_ptr(t, 0, level, z, x, y, sample);
    if (f->depth) { dec(t->fmt, p, out); out[1] = out[2] = 0; out[3] = 0x3F800000u; return; }
    dec(t->fmt, p, out);
}
void wp_put(const struct wg_tex* t, int level, int z, int x, int y, int sample, const uint32_t in[4]) {
    const struct wp_fmt* f = &FT[t->fmt];
    if (f->stencil && (t->aspect == 2 || !f->depth)) { uint8_t* p = tex_ptr(t, f->depth ? 1 : 0, level, z, x, y, sample); p[0] = (uint8_t)in[0]; return; }
    enc(t->fmt, in, tex_ptr(t, 0, level, z, x, y, sample));
}

/* ───── Abtastung ───── */
static inline int addr_mode(int c, int n, int mode) {
    if (mode == 0) return c < 0 ? 0 : c >= n ? n - 1 : c;
    if (mode == 1) { int m = c % n; return m < 0 ? m + n : m; }
    int p = 2 * n, m = c % p; if (m < 0) m += p; return m < n ? m : p - 1 - m;
}
static inline int cmp_pass(int cmp, float ref, float v) {
    switch (cmp) { case 1: return 0; case 2: return ref < v; case 3: return ref == v; case 4: return ref <= v; case 5: return ref > v; case 6: return ref != v; case 7: return ref >= v; default: return 1; }
}
static inline void texf(const struct wg_tex* t, int lv, int z, int x, int y, float o[4]) {
    uint32_t r[4]; wp_fetch(t, lv, z, x, y, 0, r); const struct wp_fmt* f = &FT[t->fmt];
    if (f->cls != 0 && !f->depth) { for (int i = 0; i < 4; i++) o[i] = f->cls == 1 ? (float)(int32_t)r[i] : (float)r[i]; }
    else for (int i = 0; i < 4; i++) o[i] = w2f(r[i]);
}
/* Auswahl der Schicht/Ebene und Cube-Abbildung */
struct sctx { const struct wg_tex* t; const struct wg_samp* s; int is3d, iscube, face; int nl; int layerz; };
static inline int view_dims3(const struct wg_tex* t) { return t->vdim == 6; }

/* sampelt ein Level mit dem Filter fi (0 nearest, 1 linear); (u,v,w) normiert; z0 = Schicht/Ebene (bei 3D ignoriert), res: 4 Float bzw. depthcmp */
static void samp_lv(const struct wg_tex* t, const struct wg_samp* s, int lvl, int fi, float u, float v, float w, int z, const int* off, int cmp, float dref, float o[4]) {
    int W = wp_lvw(t, lvl), H = wp_lvh(t, lvl), D = wp_lvd(t, lvl); int is3 = t->vdim == 6; int oxo = off ? off[0] : 0, oyo = off ? off[1] : 0, ozo = off ? off[2] : 0;
    int is1 = t->vdim == 1;
    float X = u * (float)W, Y = is1 ? 0.0f : v * (float)H, Z = w * (float)D;
    int lz = z; if (!is3) { int mxz = (t->vdim == 4 || t->vdim == 5) ? t->nlayers - 1 : t->nlayers - 1; if (lz < 0) lz = 0; if (lz > mxz) lz = mxz; lz += t->base_layer; }
    if (!fi) {
        int x = addr_mode((int)gm_floor(X) + oxo, W, s->addr[0]), y = is1 ? 0 : addr_mode((int)gm_floor(Y) + oyo, H, s->addr[1]);
        int zz = is3 ? addr_mode((int)gm_floor(Z) + ozo, D, s->addr[2]) : lz;
        if (cmp) { float tv[4]; texf(t, lvl, zz, x, y, tv); o[0] = cmp_pass(s->cmp, dref, tv[0]) ? 1.0f : 0.0f; o[1] = o[2] = 0; o[3] = 1; return; }
        texf(t, lvl, zz, x, y, o); return;
    }
    X -= 0.5f; Y = is1 ? 0.0f : Y - 0.5f; Z -= 0.5f;
    float fx0 = gm_floor(X), fy0 = gm_floor(Y), fz0 = gm_floor(Z); float ax = X - fx0, ay = Y - fy0, az = Z - fz0;
    int x0 = (int)fx0 + oxo, y0 = (int)fy0 + oyo, z0 = (int)fz0 + ozo; int ny = is1 ? 1 : 2, nz = is3 ? 2 : 1;
    float acc[4] = { 0, 0, 0, 0 };
    for (int k = 0; k < nz; k++) for (int j = 0; j < ny; j++) for (int i = 0; i < 2; i++) {
        float wgt = (i ? ax : 1.0f - ax) * (j ? ay : 1.0f - ay) * (is3 ? (k ? az : 1.0f - az) : 1.0f); if (wgt == 0.0f) continue;
        int x = addr_mode(x0 + i, W, s->addr[0]), y = is1 ? 0 : addr_mode(y0 + j, H, s->addr[1]); int zz = is3 ? addr_mode(z0 + k, D, s->addr[2]) : lz;
        float tv[4]; texf(t, lvl, zz, x, y, tv);
        if (cmp) { acc[0] += wgt * (cmp_pass(s->cmp, dref, tv[0]) ? 1.0f : 0.0f); }
        else for (int c = 0; c < 4; c++) acc[c] += wgt * tv[c];
    }
    if (cmp) { o[0] = acc[0]; o[1] = o[2] = 0; o[3] = 1; } else memcpy(o, acc, 16);
}

static const int CUBE_SIGN[6][2] = { { 0, 0 } };
void wp_sample(const struct wg_tex* t, const struct wg_samp* s, const float* c, int layer, int mode, float lodv, const float* ddx, const float* ddy, const int* off, float dref, uint32_t out[4]) {
    (void)CUBE_SIGN;
    float u = c[0], v = 0, w = 0; int z = layer; int cube = t->vdim == 4 || t->vdim == 5; int is3 = t->vdim == 6; int is1 = t->vdim == 1;
    float dsx[3] = { 0, 0, 0 }, dsy[3] = { 0, 0, 0 };
    float sca = 0, tca = 0, ma = 1; int face = 0;
    if (cube) {
        float rx = c[0], ry = c[1], rz = c[2], ax = rx < 0 ? -rx : rx, ay = ry < 0 ? -ry : ry, az = rz < 0 ? -rz : rz;
        if (ax >= ay && ax >= az) { face = rx >= 0 ? 0 : 1; sca = rx >= 0 ? -rz : rz; tca = -ry; ma = ax; }
        else if (ay >= az) { face = ry >= 0 ? 2 : 3; sca = rx; tca = ry >= 0 ? rz : -rz; ma = ay; }
        else { face = rz >= 0 ? 4 : 5; sca = rz >= 0 ? rx : -rx; tca = -ry; ma = az; }
        if (ma == 0) ma = 1e-30f; u = 0.5f * (sca / ma + 1.0f); v = 0.5f * (tca / ma + 1.0f);
        z = face + (t->vdim == 5 ? 6 * (layer < 0 ? 0 : layer) : 0);
        if (ddx && ddy && (mode == 0 || mode == 2 || mode == 3)) {
            /* Ableitungen der Face-Koordinaten: Richtung + Differenz auf derselben Seite projizieren */
            for (int k = 0; k < 2; k++) {
                const float* dd = k ? ddy : ddx; float qx = c[0] + dd[0], qy = c[1] + dd[1], qz = c[2] + dd[2]; float qs, qt, qm;
                switch (face) { case 0: qs = -qz; qt = -qy; qm = qx; break; case 1: qs = qz; qt = -qy; qm = -qx; break; case 2: qs = qx; qt = qz; qm = qy; break; case 3: qs = qx; qt = -qz; qm = -qy; break; case 4: qs = qx; qt = -qy; qm = qz; break; default: qs = -qx; qt = -qy; qm = -qz; }
                if (qm == 0) qm = 1e-30f; float uu = 0.5f * (qs / qm + 1.0f) - u, vv = 0.5f * (qt / qm + 1.0f) - v; if (k) { dsy[0] = uu; dsy[1] = vv; } else { dsx[0] = uu; dsx[1] = vv; }
            }
        }
    } else {
        if (t->vdim != 1) v = c[1]; if (is3) w = c[2];
        if (ddx && ddy) for (int i = 0; i < 3; i++) { dsx[i] = ddx[i]; dsy[i] = ddy[i]; }
    }
    int nl = t->nlevels < 1 ? 1 : t->nlevels; float lod;
    if (mode == 1) lod = lodv;
    else {
        int w0 = wp_lvw(t, t->base_level), h0 = wp_lvh(t, t->base_level), d0 = wp_lvd(t, t->base_level);
        float sx0 = dsx[0] * (float)w0, sx1 = is1 ? 0 : dsx[1] * (float)h0, sx2 = is3 ? dsx[2] * (float)d0 : 0;
        float sy0 = dsy[0] * (float)w0, sy1 = is1 ? 0 : dsy[1] * (float)h0, sy2 = is3 ? dsy[2] * (float)d0 : 0;
        float px = gm_sqrt(sx0 * sx0 + sx1 * sx1 + sx2 * sx2), py = gm_sqrt(sy0 * sy0 + sy1 * sy1 + sy2 * sy2); float rho = px > py ? px : py;
        lod = rho > 0 ? gm_log2(rho) : -1000.0f; if (mode == 3) lod += lodv;
    }
    int useMin = lod > 0.0f;
    if (lod < s->lmin) lod = s->lmin; if (lod > s->lmax) lod = s->lmax;
    if (lod < 0) lod = 0; if (lod > (float)(nl - 1)) lod = (float)(nl - 1);
    int fi = useMin ? s->min : s->mag; int cmp = s->cmp != 0; float res[4];
    if (nl == 1 || !s->mip) {
        int l = nl == 1 ? 0 : (int)(lod + 0.5f); if (l > nl - 1) l = nl - 1;
        samp_lv(t, s, t->base_level + l, fi, u, v, w, z, off, cmp, dref, res);
    } else {
        int l0 = (int)gm_floor(lod); float fr = lod - (float)l0; int l1 = l0 + 1 < nl ? l0 + 1 : l0; float r0[4], r1[4];
        samp_lv(t, s, t->base_level + l0, fi, u, v, w, z, off, cmp, dref, r0);
        if (fr > 0 && l1 != l0) { samp_lv(t, s, t->base_level + l1, fi, u, v, w, z, off, cmp, dref, r1); for (int i = 0; i < 4; i++) res[i] = r0[i] * (1 - fr) + r1[i] * fr; } else memcpy(res, r0, 16);
    }
    const struct wp_fmt* f = &FT[t->fmt];
    for (int i = 0; i < 4; i++) out[i] = f2w(res[i]);
    (void)f;
}

void wp_gather(const struct wg_tex* t, const struct wg_samp* s, const float* c, int layer, int comp, const int* off, float dref, uint32_t out[4]) {
    int lvl = t->base_level; int W = wp_lvw(t, lvl), H = wp_lvh(t, lvl); const struct wp_fmt* f = &FT[t->fmt];
    int cube = t->vdim == 4 || t->vdim == 5; float u = c[0], v = c[1]; int z = layer;
    if (cube) {
        float rx = c[0], ry = c[1], rz = c[2], ax = rx < 0 ? -rx : rx, ay = ry < 0 ? -ry : ry, az = rz < 0 ? -rz : rz; float sca, tca, ma; int face;
        if (ax >= ay && ax >= az) { face = rx >= 0 ? 0 : 1; sca = rx >= 0 ? -rz : rz; tca = -ry; ma = ax; } else if (ay >= az) { face = ry >= 0 ? 2 : 3; sca = rx; tca = ry >= 0 ? rz : -rz; ma = ay; } else { face = rz >= 0 ? 4 : 5; sca = rz >= 0 ? rx : -rx; tca = -ry; ma = az; }
        if (ma == 0) ma = 1e-30f; u = 0.5f * (sca / ma + 1.0f); v = 0.5f * (tca / ma + 1.0f); z = face + (t->vdim == 5 ? 6 * (layer < 0 ? 0 : layer) : 0);
    } else if (t->vdim == 2) z = 0;
    int lz = z; if (lz < 0) lz = 0; if (lz > t->nlayers - 1) lz = t->nlayers - 1; lz += t->base_layer;
    float X = u * (float)W - 0.5f, Y = v * (float)H - 0.5f; int x0 = (int)gm_floor(X) + (off ? off[0] : 0), y0 = (int)gm_floor(Y) + (off ? off[1] : 0);
    static const int dx[4] = { 0, 1, 1, 0 }, dy[4] = { 1, 1, 0, 0 };
    for (int k = 0; k < 4; k++) {
        int x = addr_mode(x0 + dx[k], W, s->addr[0]), y = addr_mode(y0 + dy[k], H, s->addr[1]); uint32_t r[4]; wp_fetch(t, lvl, lz, x, y, 0, r);
        if (s->cmp) out[k] = f2w(cmp_pass(s->cmp, dref, w2f(r[0])) ? 1.0f : 0.0f);
        else out[k] = r[comp < 0 ? 0 : comp];
    }
    (void)f;
}

/* ───── Kopien ───── */
static size_t copy_texel_bytes(const struct wp_fmt* f, int aspect) {
    if (f->depth && f->stencil) return aspect == 2 ? 1 : (f->bpt);
    return f->bpt;
}
int wp_buf_to_tex(const struct wg_tex* t, int level, int ox, int oy, int oz, int w, int h, int d, int aspect, const uint8_t* src, size_t srclen, size_t off, size_t bpr, size_t rpi) {
    const struct wp_fmt* f = &FT[t->fmt]; int plane = plane_of(f, aspect); size_t rb = (size_t)w * copy_texel_bytes(f, aspect); int bpt = plane ? t->bpt1 : t->bpt0;
    if (t->samples != 1 || (size_t)bpt * (size_t)w != rb) return 0;
    if (level < 0 || level >= t->levels || ox < 0 || oy < 0 || oz < 0 || ox + w > wp_lvw(t, level) || oy + h > wp_lvh(t, level) || oz + d > wp_lvd(t, level)) return 0;
    for (int k = 0; k < d; k++) for (int j = 0; j < h; j++) {
        size_t so = off + (size_t)k * bpr * rpi + (size_t)j * bpr; if (so + rb > srclen) return 0;
        memcpy(tex_ptr(t, plane, level, oz + k, ox, oy + j, 0), src + so, rb);
    }
    return 1;
}
int wp_tex_to_buf(const struct wg_tex* t, int level, int ox, int oy, int oz, int w, int h, int d, int aspect, uint8_t* dst, size_t dstlen, size_t off, size_t bpr, size_t rpi) {
    const struct wp_fmt* f = &FT[t->fmt]; int plane = plane_of(f, aspect); size_t rb = (size_t)w * copy_texel_bytes(f, aspect); int bpt = plane ? t->bpt1 : t->bpt0;
    if (t->samples != 1 || (size_t)bpt * (size_t)w != rb) return 0;
    if (level < 0 || level >= t->levels || ox < 0 || oy < 0 || oz < 0 || ox + w > wp_lvw(t, level) || oy + h > wp_lvh(t, level) || oz + d > wp_lvd(t, level)) return 0;
    for (int k = 0; k < d; k++) for (int j = 0; j < h; j++) {
        size_t so = off + (size_t)k * bpr * rpi + (size_t)j * bpr; if (so + rb > dstlen) return 0;
        memcpy(dst + so, tex_ptr(t, plane, level, oz + k, ox, oy + j, 0), rb);
    }
    return 1;
}
int wp_tex_to_tex(const struct wg_tex* s, int slv, int sx, int sy, int sz, const struct wg_tex* dst, int dlv, int dx, int dy, int dz, int w, int h, int d, int aspect) {
    const struct wp_fmt* f = &FT[s->fmt]; if (s->fmt != dst->fmt || s->samples != dst->samples) return 0;
    if (slv < 0 || slv >= s->levels || dlv < 0 || dlv >= dst->levels) return 0;
    if (sx + w > wp_lvw(s, slv) || sy + h > wp_lvh(s, slv) || sz + d > wp_lvd(s, slv) || dx + w > wp_lvw(dst, dlv) || dy + h > wp_lvh(dst, dlv) || dz + d > wp_lvd(dst, dlv)) return 0;
    for (int plane = 0; plane < 2; plane++) {
        if (plane == 1 && !(f->depth && f->stencil)) break;
        if (aspect == 1 && plane == 1) continue; if (aspect == 2 && f->depth && f->stencil && plane == 0) continue;
        int bpt = plane ? s->bpt1 : s->bpt0; size_t rb = (size_t)w * (size_t)bpt * (size_t)s->samples;
        for (int k = 0; k < d; k++) for (int j = 0; j < h; j++) memmove(tex_ptr(dst, plane, dlv, dz + k, dx, dy + j, 0), tex_ptr(s, plane, slv, sz + k, sx, sy + j, 0), rb);
    }
    return 1;
}
int wp_rgba8_to_tex(const struct wg_tex* t, int level, int ox, int oy, int oz, int w, int h, const uint8_t* rgba, int flipy, int premul) {
    const struct wp_fmt* f = &FT[t->fmt]; if (f->depth || f->stencil || f->type == WP_PACKED && f->cls != 0) return 0;
    if (level < 0 || level >= t->levels || ox < 0 || oy < 0 || oz < 0 || ox + w > wp_lvw(t, level) || oy + h > wp_lvh(t, level) || oz >= wp_lvd(t, level) || t->samples != 1) return 0;
    for (int y = 0; y < h; y++) {
        const uint8_t* sp = rgba + (size_t)(flipy ? h - 1 - y : y) * (size_t)w * 4;
        for (int x = 0; x < w; x++, sp += 4) {
            uint8_t px[4] = { sp[0], sp[1], sp[2], sp[3] };
            if (premul) for (int i = 0; i < 3; i++) px[i] = (uint8_t)(((unsigned)px[i] * px[3] + 127) / 255);
            uint8_t* dp = tex_ptr(t, 0, level, oz, ox + x, oy + y, 0);
            if (f->bits == 8 && f->type == WP_UNORM && f->nch == 4) { if (f->bgra) { dp[0] = px[2]; dp[1] = px[1]; dp[2] = px[0]; dp[3] = px[3]; } else memcpy(dp, px, 4); continue; }
            uint32_t in[4]; for (int i = 0; i < 4; i++) in[i] = f->cls == 0 ? f2w((float)px[i] / 255.0f) : px[i];
            if (f->srgb) { /* Bytes sind schon kodiert: roh uebernehmen ist oben erledigt */ }
            enc(t->fmt, in, dp);
        }
    }
    return 1;
}
void wp_clear_view(const struct wg_tex* t, const uint32_t color[4], float depth, uint32_t stencil, int do_color, int do_depth, int do_stencil) {
    const struct wp_fmt* f = &FT[t->fmt]; int nlv = t->nlevels < 1 ? 1 : t->nlevels;
    for (int li = 0; li < nlv; li++) {
        int lv = t->base_level + li; if (lv >= t->levels) break;
        int W = wp_lvw(t, lv), H = wp_lvh(t, lv); int z0 = t->vdim == 6 ? 0 : t->base_layer, zn = t->vdim == 6 ? wp_lvd(t, lv) : t->nlayers; if (zn < 1) zn = 1;
        for (int plane = 0; plane < 2; plane++) {
            uint8_t pat[16]; int bpt = plane ? t->bpt1 : t->bpt0; if (!bpt) continue;
            if (f->depth || f->stencil) {
                int isst = plane == 1 || (!f->depth && f->stencil);
                if (isst) { if (!do_stencil) continue; pat[0] = (uint8_t)stencil; }
                else { if (!do_depth) continue; uint32_t in[4] = { f2w(depth), 0, 0, 0 }; enc(t->fmt, in, pat); }
            } else { if (plane || !do_color) continue; enc(t->fmt, color, pat); }
            for (int z = z0; z < z0 + zn; z++) {
                uint8_t* base = tex_ptr(t, plane, lv, z, 0, 0, 0); size_t n = (size_t)W * H * (size_t)t->samples;
                if (bpt == 1) memset(base, pat[0], n);
                else { for (size_t i = 0; i < n; i++) memcpy(base + i * (size_t)bpt, pat, (size_t)bpt); }
            }
        }
    }
}
void wp_resolve(const struct wg_tex* src, int sl, const struct wg_tex* dst, int dl, int dz) {
    const struct wp_fmt* f = &FT[src->fmt]; int W = wp_lvw(src, 0), H = wp_lvh(src, 0); int ns = src->samples; int szl = src->vdim == 6 ? 0 : sl; if (dl < 0 || dl >= dst->levels) return;
    if (f->cls != 0 || f->depth || f->stencil) return;
    for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {
        float acc[4] = { 0, 0, 0, 0 };
        for (int s = 0; s < ns; s++) { uint32_t r[4]; wp_fetch(src, 0, szl, x, y, s, r); for (int i = 0; i < 4; i++) acc[i] += w2f(r[i]); }
        uint32_t o[4]; for (int i = 0; i < 4; i++) o[i] = f2w(acc[i] / (float)ns);
        wp_put(dst, dl, dz, x, y, 0, o);
    }
}

/* wgpu.c - Teil 2: Render-Pipeline (Vertexabruf, Zusammenbau, Clipping, Rasterisierung, Tiefe/Schablone, Blending, MSAA) */
#include "wgsl.h"
#include "par.h"
#include <stdlib.h>
#include <string.h>
static const char* mloc(char* t, int n, const char* a, int v, const char* b) { int k = 0; const char* p; for (p = a; *p && k < n - 1; p++) t[k++] = *p; char d[12]; int dl = 0; unsigned u = v < 0 ? (unsigned)-v : (unsigned)v; do { d[dl++] = (char)('0' + u % 10); u /= 10; } while (u); if (v < 0 && k < n - 1) t[k++] = '-'; while (dl && k < n - 1) t[k++] = d[--dl]; for (p = b; *p && k < n - 1; p++) t[k++] = *p; t[k] = 0; return t; }

static inline float fabs_w(float x) { return x < 0 ? -x : x; }
/* ───── Vertexformate ───── */
enum { VK_U8 = 1, VK_S8, VK_UN8, VK_SN8, VK_U16, VK_S16, VK_UN16, VK_SN16, VK_F16, VK_F32, VK_U32, VK_S32, VK_UN1010102, VK_UN8BGRA };
struct wp_vfmt { const char* name; uint8_t n, cls, sz, k; };   /* cls 0 float, 1 sint, 2 uint */
static const struct wp_vfmt VF[] = {
    { "", 0, 0, 0, 0 },
    { "uint8x2", 2, 2, 2, VK_U8 }, { "uint8x4", 4, 2, 4, VK_U8 }, { "sint8x2", 2, 1, 2, VK_S8 }, { "sint8x4", 4, 1, 4, VK_S8 },
    { "unorm8x2", 2, 0, 2, VK_UN8 }, { "unorm8x4", 4, 0, 4, VK_UN8 }, { "snorm8x2", 2, 0, 2, VK_SN8 }, { "snorm8x4", 4, 0, 4, VK_SN8 },
    { "uint16x2", 2, 2, 4, VK_U16 }, { "uint16x4", 4, 2, 8, VK_U16 }, { "sint16x2", 2, 1, 4, VK_S16 }, { "sint16x4", 4, 1, 8, VK_S16 },
    { "unorm16x2", 2, 0, 4, VK_UN16 }, { "unorm16x4", 4, 0, 8, VK_UN16 }, { "snorm16x2", 2, 0, 4, VK_SN16 }, { "snorm16x4", 4, 0, 8, VK_SN16 },
    { "float16x2", 2, 0, 4, VK_F16 }, { "float16x4", 4, 0, 8, VK_F16 },
    { "float32", 1, 0, 4, VK_F32 }, { "float32x2", 2, 0, 8, VK_F32 }, { "float32x3", 3, 0, 12, VK_F32 }, { "float32x4", 4, 0, 16, VK_F32 },
    { "uint32", 1, 2, 4, VK_U32 }, { "uint32x2", 2, 2, 8, VK_U32 }, { "uint32x3", 3, 2, 12, VK_U32 }, { "uint32x4", 4, 2, 16, VK_U32 },
    { "sint32", 1, 1, 4, VK_S32 }, { "sint32x2", 2, 1, 8, VK_S32 }, { "sint32x3", 3, 1, 12, VK_S32 }, { "sint32x4", 4, 1, 16, VK_S32 },
    { "unorm10-10-10-2", 4, 0, 4, VK_UN1010102 }, { "unorm8x4-bgra", 4, 0, 4, VK_UN8BGRA },
    /* WebGPU "uint8", "sint8", ... Einzelkomponenten (neuere Fassung) */
    { "uint8", 1, 2, 1, VK_U8 }, { "sint8", 1, 1, 1, VK_S8 }, { "unorm8", 1, 0, 1, VK_UN8 }, { "snorm8", 1, 0, 1, VK_SN8 },
    { "uint16", 1, 2, 2, VK_U16 }, { "sint16", 1, 1, 2, VK_S16 }, { "unorm16", 1, 0, 2, VK_UN16 }, { "snorm16", 1, 0, 2, VK_SN16 }, { "float16", 1, 0, 2, VK_F16 },
};
#define NVF ((int)(sizeof VF / sizeof VF[0]))
int wp_nvfmt(void) { return NVF; }
const char* wp_vfmt_name(int id, int* n, int* cls, int* sz) { if (id < 0 || id >= NVF) return 0; *n = VF[id].n; *cls = VF[id].cls; *sz = VF[id].sz; return VF[id].name; }

static void vfetch(int fid, const uint8_t* p, uint32_t out[4]) {
    const struct wp_vfmt* f = &VF[fid]; uint32_t one = f->cls == 0 ? 0x3F800000u : 1u;
    out[0] = out[1] = out[2] = 0; out[3] = one;
    switch (f->k) {
    case VK_UN1010102: { uint32_t v; memcpy(&v, p, 4); out[0] = f2w((float)(v & 1023) / 1023.0f); out[1] = f2w((float)((v >> 10) & 1023) / 1023.0f); out[2] = f2w((float)((v >> 20) & 1023) / 1023.0f); out[3] = f2w((float)(v >> 30) / 3.0f); return; }
    case VK_UN8BGRA: out[0] = f2w((float)p[2] / 255.0f); out[1] = f2w((float)p[1] / 255.0f); out[2] = f2w((float)p[0] / 255.0f); out[3] = f2w((float)p[3] / 255.0f); return;
    }
    for (int c = 0; c < f->n; c++) {
        uint32_t w = 0;
        switch (f->k) {
        case VK_U8: w = p[c]; break; case VK_S8: w = (uint32_t)(int32_t)(int8_t)p[c]; break; case VK_UN8: w = f2w((float)p[c] / 255.0f); break;
        case VK_SN8: { float x = (float)(int8_t)p[c] / 127.0f; w = f2w(x < -1.0f ? -1.0f : x); break; }
        case VK_U16: { uint16_t v; memcpy(&v, p + c * 2, 2); w = v; break; } case VK_S16: { int16_t v; memcpy(&v, p + c * 2, 2); w = (uint32_t)(int32_t)v; break; }
        case VK_UN16: { uint16_t v; memcpy(&v, p + c * 2, 2); w = f2w((float)v / 65535.0f); break; }
        case VK_SN16: { int16_t v; memcpy(&v, p + c * 2, 2); float x = (float)v / 32767.0f; w = f2w(x < -1.0f ? -1.0f : x); break; }
        case VK_F16: { uint16_t v; memcpy(&v, p + c * 2, 2); w = f2w(gm_h2f(v)); break; }
        default: memcpy(&w, p + c * 4, 4);
        }
        out[c] = w;
    }
}

/* ───── Pipeline ───── */
struct wp_vattr { int fmt, off, loc; };
struct wp_vbuf { int stride, step, nattr; struct wp_vattr a[16]; };
struct wp_bc { uint8_t op, src, dst; };
struct wp_target { int fmt, mask, blend; struct wp_bc c, a; };
struct wp_sf { uint8_t cmp, fail, dfail, pass; };
struct wp_vary { int loc, n, sk, interp, off; };     /* off = Wort-Versatz im Varying-Feld eines Vertex */
struct wp_pipe {
    struct wg_mod *vm, *fm; int ve, fe;
    int topo, strip, frontcw, cull;        /* topo: 0 point, 1 line-list, 2 line-strip, 3 tri-list, 4 tri-strip; strip: 0 keiner, 1 u16, 2 u32 */
    int nvb; struct wp_vbuf vb[MAXVB];
    int nrt; struct wp_target rt[MAXRT];
    int dfmt, dwrite, dcmp; struct wp_sf sfr, sbk; unsigned srmask, swmask; int sten_on;
    int bias_c; float bias_s, bias_clamp;
    int samples; unsigned smask; int a2c, unclipped;
    struct wg_sig vsin, vsout, fsin, fsout; int nvary, nvw; struct wp_vary vary[16];
    int has_fs, fs_depth, fs_mask, persample;
};
#define WP_MAXPIPE 1024
static struct wp_pipe* PT[WP_MAXPIPE + 1];

static int fcls(const struct wp_fmt* f) { return f->depth || f->stencil ? 0 : f->cls; }
/* a[]: Pipeline-Beschreibung (siehe qjs_prelude.js, Abschnitt Render-Pipeline) */
int wp_pipe_create(struct wg_mod* vm, int ve, struct wg_mod* fm, int fe, const double* a, int na, char* err, int errlen) {
    const char* msg = 0; char tmp[200]; struct wp_pipe* P = 0; int i = 0;
#define NEXT() (i < na ? a[i++] : 0)
    P = (struct wp_pipe*)calloc(1, sizeof *P); if (!P) { msg = "out of memory"; goto fail; }
    P->vm = vm; P->fm = fm; P->ve = ve; P->fe = fe; P->has_fs = fm != 0;
    P->topo = (int)NEXT(); P->strip = (int)NEXT(); P->frontcw = (int)NEXT(); P->cull = (int)NEXT();
    P->nvb = (int)NEXT(); if (P->nvb < 0 || P->nvb > MAXVB) { msg = "too many vertex buffers"; goto fail; }
    for (int b = 0; b < P->nvb; b++) {
        struct wp_vbuf* vb = &P->vb[b]; vb->stride = (int)NEXT(); vb->step = (int)NEXT(); vb->nattr = (int)NEXT(); if (vb->nattr < 0 || vb->nattr > 16) { msg = "too many vertex attributes"; goto fail; }
        for (int k = 0; k < vb->nattr; k++) { vb->a[k].fmt = (int)NEXT(); vb->a[k].off = (int)NEXT(); vb->a[k].loc = (int)NEXT(); if (vb->a[k].fmt <= 0 || vb->a[k].fmt >= NVF) { msg = "invalid vertex format"; goto fail; } }
    }
    P->nrt = (int)NEXT(); if (P->nrt < 0 || P->nrt > MAXRT) { msg = "too many color targets"; goto fail; }
    for (int k = 0; k < P->nrt; k++) {
        struct wp_target* t = &P->rt[k]; t->fmt = (int)NEXT(); t->mask = (int)NEXT(); t->blend = (int)NEXT();
        t->c.op = (uint8_t)NEXT(); t->c.src = (uint8_t)NEXT(); t->c.dst = (uint8_t)NEXT(); t->a.op = (uint8_t)NEXT(); t->a.src = (uint8_t)NEXT(); t->a.dst = (uint8_t)NEXT();
    }
    P->dfmt = (int)NEXT(); P->dwrite = (int)NEXT(); P->dcmp = (int)NEXT();
    P->sfr.cmp = (uint8_t)NEXT(); P->sfr.fail = (uint8_t)NEXT(); P->sfr.dfail = (uint8_t)NEXT(); P->sfr.pass = (uint8_t)NEXT();
    P->sbk.cmp = (uint8_t)NEXT(); P->sbk.fail = (uint8_t)NEXT(); P->sbk.dfail = (uint8_t)NEXT(); P->sbk.pass = (uint8_t)NEXT();
    P->srmask = (unsigned)NEXT(); P->swmask = (unsigned)NEXT(); P->bias_c = (int)NEXT(); P->bias_s = (float)NEXT(); P->bias_clamp = (float)NEXT();
    P->samples = (int)NEXT(); P->smask = (unsigned)NEXT(); P->a2c = (int)NEXT(); P->unclipped = (int)NEXT();
#undef NEXT
    if (P->samples != 1 && P->samples != 4) { msg = "sample count must be 1 or 4"; goto fail; }
    P->sten_on = P->dfmt > 0 && wp_fmt(P->dfmt)->stencil && (P->sfr.cmp != 8 || P->sbk.cmp != 8 || P->sfr.fail || P->sfr.dfail || P->sfr.pass || P->sbk.fail || P->sbk.dfail || P->sbk.pass);
    if (!wg_entry_sig(vm, ve, &P->vsin, &P->vsout)) { msg = "invalid vertex entry point"; goto fail; }
    if (fm) { if (!wg_entry_sig(fm, fe, &P->fsin, &P->fsout)) { msg = "invalid fragment entry point"; goto fail; } for (int k = 0; k < P->fsout.n; k++) { for (int q = 0; q < P->fsin.n; q++) if (P->fsin.e[q].builtin == 11) P->persample = 1; if (P->fsout.e[k].builtin == 10) P->fs_depth = 1; if (P->fsout.e[k].builtin == 12) P->fs_mask = 1; } }
    /* Vertex-Eingaben gegen Vertexpuffer */
    for (int k = 0; k < P->vsin.n; k++) {
        const struct wg_io* e = &P->vsin.e[k]; if (e->builtin >= 0) continue; int found = 0;
        for (int b = 0; b < P->nvb && !found; b++) for (int q = 0; q < P->vb[b].nattr; q++) if (P->vb[b].a[q].loc == e->loc) {
            found = 1; const struct wp_vfmt* vf = &VF[P->vb[b].a[q].fmt]; int want = e->sk;
            if (want != vf->cls) { msg = mloc(tmp, sizeof tmp, "vertex attribute @location(", e->loc, ") has a format whose component type does not match the shader input"); goto fail; }
            if (e->ncomp > vf->n) { msg = mloc(tmp, sizeof tmp, "shader input @location(", e->loc, ") has more components than the vertex format provides"); goto fail; }
        }
        if (!found) { msg = mloc(tmp, sizeof tmp, "vertex shader input @location(", e->loc, ") has no matching vertex attribute"); goto fail; }
    }
    /* Fragmenteingaben gegen Vertexausgaben -> Varying-Feld */
    if (fm) {
        int off = 0;
        for (int k = 0; k < P->fsin.n; k++) {
            const struct wg_io* e = &P->fsin.e[k]; if (e->builtin >= 0) continue; int found = 0;
            for (int q = 0; q < P->vsout.n; q++) if (P->vsout.e[q].builtin < 0 && P->vsout.e[q].loc == e->loc) {
                found = 1; if (P->vsout.e[q].sk != e->sk || P->vsout.e[q].ncomp != e->ncomp) { msg = mloc(tmp, sizeof tmp, "type of fragment input @location(", e->loc, ") does not match the vertex output"); goto fail; }
                if (P->vsout.e[q].interp != e->interp) { msg = mloc(tmp, sizeof tmp, "interpolation of fragment input @location(", e->loc, ") does not match the vertex output"); goto fail; }
            }
            if (!found) { msg = mloc(tmp, sizeof tmp, "fragment input @location(", e->loc, ") has no matching vertex output"); goto fail; }
            struct wp_vary* v = &P->vary[P->nvary++]; v->loc = e->loc; v->n = e->ncomp; v->sk = e->sk; v->interp = e->interp; v->off = off; off += e->ncomp;
        }
        P->nvw = off;
        for (int k = 0; k < P->fsout.n; k++) {
            const struct wg_io* e = &P->fsout.e[k]; if (e->builtin >= 0) continue;
            if (e->loc >= P->nrt || P->rt[e->loc].fmt <= 0) { msg = mloc(tmp, sizeof tmp, "fragment output @location(", e->loc, ") has no color target"); goto fail; }
            const struct wp_fmt* tf = wp_fmt(P->rt[e->loc].fmt);
            if (e->sk != fcls(tf)) { msg = mloc(tmp, sizeof tmp, "type of fragment output @location(", e->loc, ") does not match the target format"); goto fail; }
            if (e->ncomp < tf->nch) { msg = mloc(tmp, sizeof tmp, "fragment output @location(", e->loc, ") has fewer components than the target format"); goto fail; }
        }
    }
    int id = 0; for (int k = 1; k <= WP_MAXPIPE; k++) if (!PT[k]) { id = k; break; }
    if (!id) { msg = "too many render pipelines"; goto fail; }
    PT[id] = P; return id;
fail:
    if (err && errlen > 0) { int k = 0; for (; msg && msg[k] && k < errlen - 1; k++) err[k] = msg[k]; err[k] = 0; }
    free(P); return 0;
}
void wp_pipe_destroy(int id) {
    if (id < 1 || id > WP_MAXPIPE || !PT[id]) return; struct wp_pipe* P = PT[id]; PT[id] = 0;
    if (P->vm) wg_free(P->vm); if (P->fm && P->fm != P->vm) wg_free(P->fm); free(P);
}
void wp_pipe_all_free(void) { for (int i = 1; i <= WP_MAXPIPE; i++) wp_pipe_destroy(i); }

/* ───── Zeichenbefehl ───── */

struct tri {
    int kind;                      /* 0 Dreieck, 1 Linie, 2 Punkt */
    float x[3], y[3], z[3], iw[3]; /* Bildschirmkoordinaten (Pixel), Tiefe, 1/w */
    int32_t fx[3], fy[3];          /* 1/256-Pixel */
    int64_t area; float invarea, zx, zy, bias; int front;
    int bx0, by0, bx1, by1; uint8_t tl[3];
};
#define NPCH 512
#define CAPT (NPCH + 24)
#define HASHN 4096
struct rd {
    const struct wp_pipe* P; const struct wp_drawcmd* D;
    struct wg_stage *vs, *fs; int nslots;
    int ns, ncol, hasd, hass, nvw, dfls;
    struct wg_tex dep, ste, col[MAXRT];
    float vx, vy, vw, vh, vmin, vmax; int rx0, ry0, rx1, ry1, W, H;
    volatile int err;
    struct tri* T; uint32_t* TA; int nt;
    struct wg_vsin* vin; struct wg_vsout* vout; uint32_t* vkey; int nu; int16_t htab[HASHN];
    int inst;
};
static const int SPOS[4][2] = { { 96, 32 }, { 224, 96 }, { 32, 160 }, { 160, 224 } };

static void seterr(struct rd* R, int code) { __sync_val_compare_and_swap(&R->err, 0, code ? code : -1); }

/* ───── Vertex-Stufe ───── */
struct vsjob { struct rd* R; };
static void vs_fn(void* ctx, int von, int bis) {
    struct rd* R = (struct rd*)ctx; int slot = wg_stage_claim(R->vs);
    for (int b = von; b < bis && !R->err; b++) {
        int n = R->nu - b * 256; if (n > 256) n = 256;
        int e = wg_stage_vs(R->vs, slot, n, R->vin + b * 256, R->vout + b * 256); if (e) seterr(R, e);
    }
    wg_stage_release(R->vs, slot);
}
static int shade_vertex_range(struct rd* R) {
    int nb = (R->nu + 255) / 256; par_fuer(nb, 1, (long)R->nu * 4000, vs_fn, R); return R->err;
}
static void fetch_vertex(struct rd* R, int64_t vtx, struct wg_vsin* o) {
    const struct wp_pipe* P = R->P; const struct wp_drawcmd* D = R->D;
    memset(o, 0, sizeof *o); o->vindex = (uint32_t)vtx; o->iindex = D->firstinst + (unsigned)R->inst;
    for (int k = 0; k < 16; k++) o->attr[k][3] = 0;
    for (int b = 0; b < P->nvb; b++) {
        const struct wp_vbuf* vb = &P->vb[b]; int64_t idx = vb->step ? (int64_t)(D->firstinst + (unsigned)R->inst) : vtx;
        for (int q = 0; q < vb->nattr; q++) {
            const struct wp_vattr* at = &vb->a[q]; if (at->loc < 0 || at->loc > 15) continue;
            int64_t off = idx * vb->stride + at->off; int sz = VF[at->fmt].sz;
            if (idx < 0 || !D->vb[b] || off + sz > (int64_t)D->vbsize[b]) { memset(o->attr[at->loc], 0, 16); if (VF[at->fmt].cls == 0) o->attr[at->loc][3] = 0x3F800000u; else o->attr[at->loc][3] = 1; continue; }
            vfetch(at->fmt, D->vb[b] + off, o->attr[at->loc]);
        }
    }
}

/* ───── Primitiv-Erzeugung ───── */
struct gen { unsigned j; int run, cnt; unsigned p0, p1; };
static int restart_at(struct rd* R, unsigned j) {
    const struct wp_drawcmd* D = R->D; if (!D->indexed || !R->P->strip) return 0;
    size_t isz = D->ifmt32 ? 4 : 2; size_t o = ((size_t)D->first + j) * isz; if (o + isz > D->ibsize) return 0;
    if (D->ifmt32) { uint32_t v; memcpy(&v, D->ib + o, 4); return v == 0xFFFFFFFFu; } uint16_t v; memcpy(&v, D->ib + o, 2); return v == 0xFFFFu;
}
static int64_t vtx_at(struct rd* R, unsigned j) {
    const struct wp_drawcmd* D = R->D; if (!D->indexed) return (int64_t)D->first + j;
    size_t isz = D->ifmt32 ? 4 : 2; size_t o = ((size_t)D->first + j) * isz; if (o + isz > D->ibsize) return (int64_t)D->basevtx;
    uint32_t v; if (D->ifmt32) memcpy(&v, D->ib + o, 4); else { uint16_t w; memcpy(&w, D->ib + o, 2); v = w; }
    return (int64_t)v + D->basevtx;
}
/* liefert 1 und p[0..2] (Positionen), p[3] = Provoking */
static int gen_next(struct rd* R, struct gen* g, unsigned p[4]) {
    unsigned cnt = R->D->count; int topo = R->P->topo;
    switch (topo) {
    case 0: if (g->j >= cnt) return 0; p[0] = p[3] = g->j++; return 1;
    case 1: if (g->j + 2 > cnt) return 0; p[0] = p[3] = g->j; p[1] = g->j + 1; g->j += 2; return 1;
    case 3: if (g->j + 3 > cnt) return 0; p[0] = p[3] = g->j; p[1] = g->j + 1; p[2] = g->j + 2; g->j += 3; return 1;
    }
    while (g->j < cnt) {
        unsigned j = g->j++;
        if (restart_at(R, j)) { g->run = 0; g->cnt = 0; continue; }
        if (topo == 2) {
            if (g->run == 0) { g->p0 = j; g->run = 1; continue; }
            p[0] = p[3] = g->p0; p[1] = j; g->p0 = j; return 1;
        }
        if (g->run == 0) { g->p0 = j; g->run = 1; continue; }
        if (g->run == 1) { g->p1 = j; g->run = 2; continue; }
        if (g->cnt & 1) { p[0] = g->p1; p[1] = g->p0; } else { p[0] = g->p0; p[1] = g->p1; }
        p[2] = j; p[3] = g->p0; g->p0 = g->p1; g->p1 = j; g->cnt++; return 1;
    }
    return 0;
}

/* ───── Clipping + Aufbau ───── */
#define MAXA 64
struct cv { float p[4]; uint32_t a[MAXA]; };
static void get_cv(const struct rd* R, struct cv* c, const struct wg_vsout* o) {
    memcpy(c->p, o->pos, 16);
    for (int k = 0; k < R->P->nvary; k++) { const struct wp_vary* v = &R->P->vary[k]; for (int i = 0; i < v->n; i++) c->a[v->off + i] = o->var[v->loc][i]; }
}
static float plane_d(int k, const float* p) {
    const float G = 16.0f;
    switch (k) { case 0: return p[3] - 1e-6f; case 1: return p[2]; case 2: return p[3] - p[2]; case 3: return p[0] + G * p[3]; case 4: return G * p[3] - p[0]; case 5: return p[1] + G * p[3]; default: return G * p[3] - p[1]; }
}
static void lerp_cv(const struct rd* R, struct cv* o, const struct cv* a, const struct cv* b, float t) {
    for (int i = 0; i < 4; i++) o->p[i] = a->p[i] + (b->p[i] - a->p[i]) * t;
    memcpy(o->a, a->a, (size_t)R->nvw * 4);
    for (int k = 0; k < R->P->nvary; k++) { const struct wp_vary* v = &R->P->vary[k]; if (v->interp == 2 || v->sk != 0) continue; for (int i = 0; i < v->n; i++) { float x = w2f(a->a[v->off + i]), y = w2f(b->a[v->off + i]); o->a[v->off + i] = f2w(x + (y - x) * t); } }
}
static int clip_poly(const struct rd* R, struct cv* io, int n, struct cv* tmp) {
    struct cv* in = io; struct cv* out = tmp;
    for (int k = 0; k < 7 && n >= 3; k++) {
        if (R->P->unclipped && (k == 1 || k == 2)) continue;   /* unclippedDepth: keine Beschneidung an den z-Ebenen */
        int any = 0; for (int i = 0; i < n; i++) if (plane_d(k, in[i].p) < 0) { any = 1; break; } if (!any) continue;
        int m = 0;
        for (int i = 0; i < n; i++) {
            const struct cv* a = &in[i]; const struct cv* b = &in[(i + 1) % n]; float da = plane_d(k, a->p), db = plane_d(k, b->p);
            if (da >= 0) out[m++] = *a;
            if ((da >= 0) != (db >= 0)) lerp_cv(R, &out[m++], a, b, da / (da - db));
        }
        struct cv* t = in; in = out; out = t; n = m;
    }
    if (in != io) for (int i = 0; i < n; i++) io[i] = in[i];
    return n;
}
static int clip_line(const struct rd* R, struct cv* c) {
    for (int k = 0; k < 7; k++) {
        if (R->P->unclipped && (k == 1 || k == 2)) continue;
        float d0 = plane_d(k, c[0].p), d1 = plane_d(k, c[1].p);
        if (d0 < 0 && d1 < 0) return 0; if (d0 >= 0 && d1 >= 0) continue;
        struct cv n; if (d0 < 0) { lerp_cv(R, &n, &c[0], &c[1], d0 / (d0 - d1)); c[0] = n; } else { lerp_cv(R, &n, &c[0], &c[1], d0 / (d0 - d1)); c[1] = n; }
    }
    return 1;
}
struct sv { float x, y, z, iw; };
static void to_screen(const struct rd* R, const struct cv* c, struct sv* s) {
    float iw = 1.0f / c->p[3]; float nx = c->p[0] * iw, ny = c->p[1] * iw, nz = c->p[2] * iw;
    s->x = R->vx + (nx + 1.0f) * 0.5f * R->vw; s->y = R->vy + (1.0f - ny) * 0.5f * R->vh; s->z = R->vmin + (R->P->unclipped ? nz : fclampf(nz, 0.0f, 1.0f)) * (R->vmax - R->vmin); s->iw = iw;
}
static inline int32_t snap(float v) { return (int32_t)(v * 256.0f + (v >= 0 ? 0.5f : -0.5f)); }
static uint32_t* TAp(struct rd* R, int t) { return R->TA + (size_t)t * 4 * R->nvw; }
static void set_bbox(const struct rd* R, struct tri* t, int n) {
    int x0 = 1 << 30, y0 = 1 << 30, x1 = -(1 << 30), y1 = -(1 << 30);
    for (int i = 0; i < n; i++) { int fx = t->fx[i] >> 8, fy = t->fy[i] >> 8; if (fx < x0) x0 = fx; if (fx > x1) x1 = fx; if (fy < y0) y0 = fy; if (fy > y1) y1 = fy; }
    t->bx0 = x0 < R->rx0 ? R->rx0 : x0; t->by0 = y0 < R->ry0 ? R->ry0 : y0; t->bx1 = x1 >= R->rx1 ? R->rx1 - 1 : x1 + 1; t->by1 = y1 >= R->ry1 ? R->ry1 - 1 : y1 + 1;
    if (n == 1) { t->bx1 = t->bx0; t->by1 = t->by0; }
}
static float depth_unit(const struct rd* R, float zmax) {
    if (!R->hasd) return 0; int f = R->dep.fmt;
    if (f == wpf_depth16) return 1.0f / 65535.0f;
    union { float f; uint32_t u; } c; c.f = zmax < 1e-30f ? 1e-30f : zmax; int e = (int)((c.u >> 23) & 255) - 127; return gm_exp2((float)(e - 23));
}
static void emit_tri(struct rd* R, const struct sv* v, const uint32_t* const at[3], const uint32_t* prov) {
    const struct wp_pipe* P = R->P; struct tri* t = &R->T[R->nt]; memset(t, 0, sizeof *t);
    int32_t fx[3], fy[3]; for (int i = 0; i < 3; i++) { fx[i] = snap(v[i].x); fy[i] = snap(v[i].y); }
    int64_t A = (int64_t)(fx[1] - fx[0]) * (fy[2] - fy[0]) - (int64_t)(fx[2] - fx[0]) * (fy[1] - fy[0]);
    if (A == 0) return;
    int front = (A < 0) != (P->frontcw != 0) ? 1 : 0;   /* A<0 = gegen den Uhrzeigersinn im NDC */
    if ((P->cull == 1 && front) || (P->cull == 2 && !front)) return;
    int o[3] = { 0, 1, 2 }; if (A < 0) { o[1] = 2; o[2] = 1; A = -A; }
    t->kind = 0; t->front = front; t->area = A; t->invarea = 1.0f / (float)A;
    for (int i = 0; i < 3; i++) { int k = o[i]; t->fx[i] = fx[k]; t->fy[i] = fy[k]; t->x[i] = (float)fx[k] * (1.0f / 256.0f); t->y[i] = (float)fy[k] * (1.0f / 256.0f); t->z[i] = v[k].z; t->iw[i] = v[k].iw; }
    for (int i = 0; i < 3; i++) { int a = i, b = (i + 1) % 3; int64_t dx = t->fx[b] - t->fx[a], dy = t->fy[b] - t->fy[a]; t->tl[i] = (dy < 0 || (dy == 0 && dx > 0)) ? 1 : 0; }
    float Af = (t->x[1] - t->x[0]) * (t->y[2] - t->y[0]) - (t->x[2] - t->x[0]) * (t->y[1] - t->y[0]);
    t->zx = ((t->z[1] - t->z[0]) * (t->y[2] - t->y[0]) - (t->y[1] - t->y[0]) * (t->z[2] - t->z[0])) / Af;
    t->zy = ((t->x[1] - t->x[0]) * (t->z[2] - t->z[0]) - (t->z[1] - t->z[0]) * (t->x[2] - t->x[0])) / Af;
    if (R->hasd && (P->bias_c || P->bias_s != 0.0f)) {
        float zm = t->z[0]; if (t->z[1] > zm) zm = t->z[1]; if (t->z[2] > zm) zm = t->z[2];
        float m = fabs_w(t->zx) > fabs_w(t->zy) ? fabs_w(t->zx) : fabs_w(t->zy);
        float b = (float)P->bias_c * depth_unit(R, zm) + P->bias_s * m;
        if (P->bias_clamp > 0 && b > P->bias_clamp) b = P->bias_clamp; else if (P->bias_clamp < 0 && b < P->bias_clamp) b = P->bias_clamp;
        t->bias = b;
    }
    set_bbox(R, t, 3);
    uint32_t* dst = TAp(R, R->nt); for (int i = 0; i < 3; i++) memcpy(dst + (size_t)i * R->nvw, at[o[i]], (size_t)R->nvw * 4); memcpy(dst + (size_t)3 * R->nvw, prov, (size_t)R->nvw * 4);
    R->nt++;
}

/* ───── Fragment-Stufe ───── */
struct qin { int x[4], y[4]; uint8_t cov[4]; float zc[4], zs[4][4], w[4][3], iw[4]; const uint32_t* va; float viw[3]; int front; };

static void interp_var(const struct rd* R, const uint32_t* va, const float w[3], const float iw[3], uint32_t var[16][4]) {
    const struct wp_pipe* P = R->P; int nvw = R->nvw; float b[3] = { w[0], w[1], w[2] };
    float t0 = w[0] * iw[0], t1 = w[1] * iw[1], t2 = w[2] * iw[2], s = t0 + t1 + t2; float pb[3] = { b[0], b[1], b[2] };
    if (s != 0.0f) { pb[0] = t0 / s; pb[1] = t1 / s; pb[2] = t2 / s; }
    for (int k = 0; k < P->nvary; k++) {
        const struct wp_vary* v = &P->vary[k];
        for (int c = 0; c < v->n; c++) {
            int o = v->off + c;
            if (v->interp == 2 || v->sk != 0) { var[v->loc][c] = va[3 * nvw + o]; continue; }
            const float* bb = v->interp == 1 ? b : pb;
            var[v->loc][c] = f2w(bb[0] * w2f(va[o]) + bb[1] * w2f(va[nvw + o]) + bb[2] * w2f(va[2 * nvw + o]));
        }
    }
}
static void apply_sop(int op, uint32_t* cur, unsigned ref, unsigned wm) {
    unsigned c = *cur & 255, r = c;
    switch (op) { case 1: r = 0; break; case 2: r = ref & 255; break; case 3: r = ~c & 255; break; case 4: r = c < 255 ? c + 1 : 255; break; case 5: r = c > 0 ? c - 1 : 0; break; case 6: r = (c + 1) & 255; break; case 7: r = (c - 1) & 255; break; default: break; }
    *cur = (c & ~wm) | (r & wm);
}
static float bfac(int f, int ch, const float* s, const float* d, const float* c) {
    switch (f) {
    case 0: return 0; case 1: return 1; case 2: return s[ch]; case 3: return 1 - s[ch]; case 4: return s[3]; case 5: return 1 - s[3];
    case 6: return d[ch]; case 7: return 1 - d[ch]; case 8: return d[3]; case 9: return 1 - d[3];
    case 10: if (ch == 3) return 1; else { float a = 1 - d[3]; return s[3] < a ? s[3] : a; }
    case 11: return c[ch]; case 12: return 1 - c[ch];
    }
    return 1;
}
static float bop(int op, float sv, float dv, float sf, float df) {
    switch (op) { case 1: return sv * sf - dv * df; case 2: return dv * df - sv * sf; case 3: return sv < dv ? sv : dv; case 4: return sv > dv ? sv : dv; default: return sv * sf + dv * df; }
}
static void put_color(struct rd* R, int k, int x, int y, int s, const uint32_t* src) {
    const struct wp_target* t = &R->P->rt[k]; const struct wg_tex* tx = &R->col[k]; const struct wp_fmt* f = wp_fmt(t->fmt);
    int lv = tx->base_level, z = tx->base_layer; uint32_t v[4] = { src[0], src[1], src[2], src[3] }, d[4];
    if (f->cls == 0 && t->blend) {
        wp_fetch(tx, lv, z, x, y, s, d); float sc[4], dc[4], o[4]; for (int i = 0; i < 4; i++) { sc[i] = w2f(src[i]); dc[i] = w2f(d[i]); }
        for (int i = 0; i < 4; i++) {
            const struct wp_bc* b = i < 3 ? &t->c : &t->a; float sf = bfac(b->src, i, sc, dc, R->D->blendc), df = bfac(b->dst, i, sc, dc, R->D->blendc);
            o[i] = bop(b->op, sc[i], dc[i], sf, df);
        }
        for (int i = 0; i < 4; i++) v[i] = f2w(o[i]);
    }
    if ((t->mask & 15) != 15) { if (!t->blend || f->cls != 0) wp_fetch(tx, lv, z, x, y, s, d); else wp_fetch(tx, lv, z, x, y, s, d); for (int i = 0; i < 4; i++) if (!((t->mask >> i) & 1)) v[i] = d[i]; }
    wp_put(tx, lv, z, x, y, s, v);
}
/* ein Sample eines Fragments: Schablone, Tiefe, Schreiben */
static void sample_write(struct rd* R, int x, int y, int s, float z, const struct wg_fsout* fo, int front) {
    const struct wp_pipe* P = R->P; const struct wp_drawcmd* D = R->D;
    int dl = R->dep.base_level, dz = R->dep.base_layer; uint32_t st = 0, r4[4];
    const struct wp_sf* sf = front ? &P->sfr : &P->sbk; int sten = R->hass && P->sten_on;
    if (sten) {
        wp_fetch(&R->ste, dl, dz, x, y, s, r4); st = r4[0];
        if (!cmp_pass(sf->cmp, (float)(D->sref & P->srmask), (float)(st & P->srmask))) { if (!D->sro) { uint32_t n = st; apply_sop(sf->fail, &n, D->sref, P->swmask); if (n != st) { r4[0] = n; wp_put(&R->ste, dl, dz, x, y, s, r4); } } return; }
    }
    int dpass = 1;
    if (R->hasd) {
        wp_fetch(&R->dep, dl, dz, x, y, s, r4); float cur = w2f(r4[0]);
        dpass = cmp_pass(P->dcmp, z, cur);
        if (!dpass) { if (sten && !D->sro) { uint32_t n = st; apply_sop(sf->dfail, &n, D->sref, P->swmask); if (n != st) { r4[0] = n; wp_put(&R->ste, dl, dz, x, y, s, r4); } } return; }
    }
    if (D->occ) __sync_fetch_and_add(D->occ, 1u);   /* Okklusion: Sample hat Tiefen-/Schablonentest bestanden */
    if (sten && !D->sro) { uint32_t n = st; apply_sop(sf->pass, &n, D->sref, P->swmask); if (n != st) { r4[0] = n; wp_put(&R->ste, dl, dz, x, y, s, r4); } }
    if (R->hasd && P->dwrite && !D->dro) { r4[0] = f2w(z); r4[1] = r4[2] = 0; r4[3] = 0x3F800000u; wp_put(&R->dep, dl, dz, x, y, s, r4); }
    if (fo) for (int k = 0; k < R->ncol; k++) if (R->P->rt[k].fmt > 0 && R->col[k].fmt > 0) put_color(R, k, x, y, s, fo->color[k]);
}
static int cov_z_ok(struct rd* R, int x, int y, int s, float z) {
    uint32_t r4[4]; wp_fetch(&R->dep, R->dep.base_level, R->dep.base_layer, x, y, s, r4); return cmp_pass(R->P->dcmp, z, w2f(r4[0]));
}
static void run_quad(struct rd* R, int fslot, struct qin* q) {
    const struct wp_pipe* P = R->P; int ns = R->ns; struct wg_fsin fi[4]; struct wg_fsout fo[4];
    /* frueher Tiefentest (nur ohne Schablone, ohne frag_depth, ohne Sample-Shading) */
    if (R->hasd && !R->hass && !P->fs_depth && P->dcmp != 8 && !P->persample) {
        for (int p = 0; p < 4; p++) for (int s = 0; s < ns; s++) if (q->cov[p] & (1 << s)) if (!cov_z_ok(R, q->x[p], q->y[p], s, q->zs[p][s])) q->cov[p] &= (uint8_t)~(1 << s);
    }
    if (!(q->cov[0] | q->cov[1] | q->cov[2] | q->cov[3])) return;
    int nsh = P->persample ? ns : 1;
    for (int sh = 0; sh < nsh; sh++) {
        if (P->persample) { int any = 0; for (int p = 0; p < 4; p++) if (q->cov[p] & (1 << sh)) any = 1; if (!any) continue; }
        if (P->has_fs) {
            for (int p = 0; p < 4; p++) {
                struct wg_fsin* f = &fi[p]; memset(f, 0, sizeof *f);
                f->pos[0] = (float)q->x[p] + 0.5f; f->pos[1] = (float)q->y[p] + 0.5f; f->pos[2] = q->zc[p]; f->pos[3] = q->iw[p];
                f->front = (uint32_t)q->front; f->sidx = (uint32_t)(P->persample ? sh : 0); f->smask = P->persample ? (1u << sh) : q->cov[p];
                interp_var(R, q->va, q->w[p], q->viw, f->var);
            }
            int e = wg_stage_fs(R->fs, fslot, fi, fo); if (e) { seterr(R, e); return; }
        } else memset(fo, 0, sizeof fo);
        for (int p = 0; p < 4; p++) {
            unsigned mask = q->cov[p]; if (!mask || fo[p].disc) continue;
            if (P->persample) mask &= 1u << sh;
            mask &= P->smask; if (fo[p].has_mask) mask &= fo[p].smask;
            if (P->a2c && P->has_fs) {   /* alphaToCoverage: Alpha von Ziel 0 bestimmt, wie viele der 4 Samples bleiben (feste, gleichmaessige Auswahl) */
                float al = w2f(fo[p].color[0][3]); if (!(al > 0.0f)) al = 0.0f; if (al > 1.0f) al = 1.0f;
                int keep = (int)(al * 4.0f + 0.5f); static const unsigned CM[5] = { 0u, 1u, 5u, 7u, 15u }; unsigned amask = CM[keep > 4 ? 4 : keep];
                if (ns == 1) amask = al > 0.5f ? 1u : 0u;
                mask &= amask;
            }
            for (int s = 0; s < ns; s++) if (mask & (1u << s)) {
                float z = fo[p].has_depth ? fclampf(fo[p].depth, 0.0f, 1.0f) : q->zs[p][s];
                sample_write(R, q->x[p], q->y[p], s, z, P->has_fs ? &fo[p] : 0, q->front);
            }
        }
    }
}

/* ───── Rasterisierung ───── */
static inline int64_t edge_e(const struct tri* t, int i, int64_t px, int64_t py) {
    int a = i, b = (i + 1) % 3; return (int64_t)(t->fx[b] - t->fx[a]) * (py - t->fy[a]) - (int64_t)(t->fy[b] - t->fy[a]) * (px - t->fx[a]);
}
static inline int inside(const struct tri* t, int i, int64_t e) { return e > 0 || (e == 0 && t->tl[i]); }
static void raster_tri(struct rd* R, int fslot, int ti, int by0, int by1) {
    struct tri* t = &R->T[ti]; const uint32_t* va = TAp(R, ti); int ns = R->ns;
    int ys = t->by0 > by0 ? t->by0 : by0, ye = t->by1 < by1 ? t->by1 : by1; if (ys > ye) return;
    for (int qy = ys & ~1; qy <= ye; qy += 2) for (int qx = t->bx0 & ~1; qx <= t->bx1; qx += 2) {
        struct qin q; memset(&q, 0, sizeof q); q.va = va; q.front = t->front; for (int i = 0; i < 3; i++) q.viw[i] = t->iw[i];
        int any = 0;
        for (int p = 0; p < 4; p++) {
            int x = qx + (p & 1), y = qy + (p >> 1); q.x[p] = x; q.y[p] = y;
            int64_t cx = (int64_t)x * 256 + 128, cy = (int64_t)y * 256 + 128;
            int64_t e0 = edge_e(t, 0, cx, cy), e1 = edge_e(t, 1, cx, cy), e2 = edge_e(t, 2, cx, cy);
            q.w[p][0] = (float)e1 * t->invarea; q.w[p][1] = (float)e2 * t->invarea; q.w[p][2] = (float)e0 * t->invarea;
            q.iw[p] = q.w[p][0] * t->iw[0] + q.w[p][1] * t->iw[1] + q.w[p][2] * t->iw[2];
            float zc = t->z[0] + t->zx * ((float)x + 0.5f - t->x[0]) + t->zy * ((float)y + 0.5f - t->y[0]); q.zc[p] = fclampf(zc, 0.0f, 1.0f);
            if (x < R->rx0 || x >= R->rx1 || y < R->ry0 || y >= R->ry1) continue;
            for (int s = 0; s < ns; s++) {
                int64_t sx = (int64_t)x * 256 + (ns == 1 ? 128 : SPOS[s][0]), sy = (int64_t)y * 256 + (ns == 1 ? 128 : SPOS[s][1]);
                if (inside(t, 0, edge_e(t, 0, sx, sy)) && inside(t, 1, edge_e(t, 1, sx, sy)) && inside(t, 2, edge_e(t, 2, sx, sy))) {
                    q.cov[p] |= (uint8_t)(1 << s); any = 1;
                    float ox = ns == 1 ? 0.0f : (float)SPOS[s][0] * (1.0f / 256.0f) - 0.5f, oy = ns == 1 ? 0.0f : (float)SPOS[s][1] * (1.0f / 256.0f) - 0.5f;
                    q.zs[p][s] = fclampf(zc + t->zx * ox + t->zy * oy + t->bias, 0.0f, 1.0f);
                }
            }
        }
        if (!any) continue;
        for (int p = 0; p < 4; p++) for (int s = 0; s < ns; s++) if (!(q.cov[p] & (1 << s))) q.zs[p][s] = q.zc[p];
        run_quad(R, fslot, &q); if (R->err) return;
    }
}
/* Linie/Punkt: je ein Fragment, das eigene Quad (Hilfs-Lanes = Kopien) */
static void raster_single(struct rd* R, int fslot, int ti, int x, int y, float tt) {
    struct tri* t = &R->T[ti]; if (x < R->rx0 || x >= R->rx1 || y < R->ry0 || y >= R->ry1) return;
    struct qin q; memset(&q, 0, sizeof q); q.va = TAp(R, ti); q.front = 1;
    float w[3] = { 1.0f - tt, tt, 0.0f }; if (t->kind == 2) { w[0] = 1; w[1] = 0; }
    q.viw[0] = t->iw[0]; q.viw[1] = t->kind == 1 ? t->iw[1] : t->iw[0]; q.viw[2] = q.viw[0];
    float z = t->z[0] + (t->kind == 1 ? (t->z[1] - t->z[0]) * tt : 0.0f); float iw = w[0] * q.viw[0] + w[1] * q.viw[1];
    for (int p = 0; p < 4; p++) {
        q.x[p] = x; q.y[p] = y; memcpy(q.w[p], w, sizeof w); q.iw[p] = iw; q.zc[p] = fclampf(z, 0.0f, 1.0f);
        for (int s = 0; s < 4; s++) q.zs[p][s] = q.zc[p];
    }
    q.cov[0] = (uint8_t)((1 << R->ns) - 1);   /* nur Lane 0 schreibt */
    run_quad(R, fslot, &q);
}
static void raster_line(struct rd* R, int fslot, int ti, int by0, int by1) {
    struct tri* t = &R->T[ti]; float x0 = t->x[0], y0 = t->y[0], x1 = t->x[1], y1 = t->y[1]; float dx = x1 - x0, dy = y1 - y0;
    if (dx == 0 && dy == 0) return;
    int xmaj = fabs_w(dx) >= fabs_w(dy);
    float a0 = xmaj ? x0 : y0, a1 = xmaj ? x1 : y1, b0 = xmaj ? y0 : x0, b1 = xmaj ? y1 : x1;
    int i0 = (int)gm_floor(a0), i1 = (int)gm_floor(a1); int step = a1 >= a0 ? 1 : -1;
    for (int i = i0;; i += step) {
        float c = (float)i + 0.5f; float tt = (c - a0) / (a1 - a0); if (tt < 0) tt = 0; if (tt > 1) tt = 1;
        float b = b0 + (b1 - b0) * tt; int j = (int)gm_floor(b);
        int px = xmaj ? i : j, py = xmaj ? j : i;
        if (py >= by0 && py < by1) { raster_single(R, fslot, ti, px, py, tt); if (R->err) return; }
        if (i == i1) break;
    }
}
struct bandjob { struct rd* R; };
static void band_fn(void* ctx, int von, int bis) {
    struct rd* R = (struct rd*)ctx; int fslot = R->fs ? wg_stage_claim(R->fs) : 0;
    for (int b = von; b < bis && !R->err; b++) {
        int by0 = b * 16, by1 = by0 + 16; if (by1 <= R->ry0 || by0 >= R->ry1) continue;
        for (int ti = 0; ti < R->nt && !R->err; ti++) {
            const struct tri* t = &R->T[ti];
            if (t->kind == 0) raster_tri(R, fslot, ti, by0, by1);
            else if (t->kind == 1) raster_line(R, fslot, ti, by0 > R->ry0 ? by0 : R->ry0, by1 < R->ry1 ? by1 : R->ry1);
            else { int px = (int)gm_floor(t->x[0]), py = (int)gm_floor(t->y[0]); if (py >= by0 && py < by1) raster_single(R, fslot, ti, px, py, 0.0f); }
        }
    }
    if (R->fs) wg_stage_release(R->fs, fslot);
}
static void raster_flush(struct rd* R) {
    if (R->nt && !R->err) par_fuer((R->H + 15) / 16, 1, (long)R->nt * 20000, band_fn, R);
    R->nt = 0;
}

/* ───── Chunk: Vertices, Aufbau ───── */
struct pinfo { unsigned u[4]; int nv; int kind; };
static int hash_find(struct rd* R, uint32_t key, const struct wp_drawcmd* D, int64_t vtx) {
    unsigned h = (key * 2654435761u) >> 8 & (HASHN - 1);
    for (;;) {
        int v = R->htab[h]; if (!v) break; if (R->vkey[v - 1] == key) return v - 1; h = (h + 1) & (HASHN - 1);
    }
    int u = R->nu++; R->vkey[u] = key; R->htab[h] = (int16_t)(u + 1); fetch_vertex(R, vtx, &R->vin[u]); (void)D; return u;
}
static void process_prims(struct rd* R, struct pinfo* pi, int np, const unsigned (*pos)[4]) {
    const struct wp_pipe* P = R->P; int nvw = R->nvw;
    memset(R->htab, 0, sizeof R->htab); R->nu = 0;
    for (int i = 0; i < np; i++) {
        for (int k = 0; k < pi[i].nv; k++) { int64_t v = vtx_at(R, pos[i][k]); pi[i].u[k] = (unsigned)hash_find(R, (uint32_t)v, R->D, v); }
        { int64_t v = vtx_at(R, pos[i][3]); pi[i].u[3] = (unsigned)hash_find(R, (uint32_t)v, R->D, v); }
    }
    if (shade_vertex_range(R)) return;
    for (int i = 0; i < np; i++) {
        struct pinfo* p = &pi[i]; struct cv c[12], tmp[12]; const struct wg_vsout* o[4];
        for (int k = 0; k < 4; k++) o[k] = &R->vout[p->u[k]];
        for (int k = 0; k < p->nv; k++) get_cv(R, &c[k], o[k]);
        struct cv pv; get_cv(R, &pv, o[3]);
        if (R->nt + 8 > CAPT) raster_flush(R);
        if (p->kind == 2) {
            const float* q = c[0].p; int ok = 1; for (int k = 0; k < 7; k++) if (k >= 3 ? plane_d(k, q) < -1e30f : (R->P->unclipped && (k == 1 || k == 2)) ? 0 : plane_d(k, q) < 0) ok = 0;   /* Punkt: nur z und w Ebenen exakt */
            if (!(q[3] > 1e-6f && (R->P->unclipped || (q[2] >= 0 && q[2] <= q[3])) && q[0] >= -q[3] && q[0] <= q[3] && q[1] >= -q[3] && q[1] <= q[3])) ok = 0;
            if (!ok) continue;
            struct sv s; to_screen(R, &c[0], &s); struct tri* t = &R->T[R->nt]; memset(t, 0, sizeof *t);
            t->kind = 2; t->x[0] = s.x; t->y[0] = s.y; t->z[0] = s.z; t->iw[0] = s.iw; t->fx[0] = snap(s.x); t->fy[0] = snap(s.y);
            uint32_t* d = TAp(R, R->nt); memcpy(d, c[0].a, (size_t)nvw * 4); memcpy(d + 3 * nvw, pv.a, (size_t)nvw * 4); R->nt++; continue;
        }
        if (p->kind == 1) {
            if (!clip_line(R, c)) continue;
            struct sv s0, s1; to_screen(R, &c[0], &s0); to_screen(R, &c[1], &s1);
            struct tri* t = &R->T[R->nt]; memset(t, 0, sizeof *t); t->kind = 1;
            t->x[0] = s0.x; t->y[0] = s0.y; t->z[0] = s0.z; t->iw[0] = s0.iw; t->x[1] = s1.x; t->y[1] = s1.y; t->z[1] = s1.z; t->iw[1] = s1.iw;
            uint32_t* d = TAp(R, R->nt); memcpy(d, c[0].a, (size_t)nvw * 4); memcpy(d + nvw, c[1].a, (size_t)nvw * 4); memcpy(d + 3 * nvw, pv.a, (size_t)nvw * 4); R->nt++; continue;
        }
        int n = clip_poly(R, c, 3, tmp); if (n < 3) continue;
        struct sv sv_[12]; for (int k = 0; k < n; k++) to_screen(R, &c[k], &sv_[k]);
        for (int k = 1; k + 1 < n; k++) {
            struct sv v3[3] = { sv_[0], sv_[k], sv_[k + 1] }; const uint32_t* at[3] = { c[0].a, c[k].a, c[k + 1].a };
            emit_tri(R, v3, at, pv.a);
            if (R->nt + 1 > CAPT) raster_flush(R);
        }
    }
    (void)P;
}

/* ───── Zeichnen ───── */
int wp_draw(const struct wp_drawcmd* D, char* err, int errlen) {
    const char* msg = 0; struct rd* R = 0; const struct wp_pipe* P = (D->pipe >= 1 && D->pipe <= WP_MAXPIPE) ? PT[D->pipe] : 0;
    if (!P) { msg = "invalid render pipeline"; goto fail; }
    R = (struct rd*)calloc(1, sizeof *R); if (!R) { msg = "out of memory"; goto fail; }
    R->P = P; R->D = D; R->ns = P->samples; R->nvw = P->nvw; R->nslots = par_kerne() + 1;
    R->ncol = P->nrt < D->ncolor ? P->nrt : D->ncolor;
    if (D->ncolor != P->nrt) { msg = "the render pass color attachments do not match the pipeline color targets"; goto fail; }
    for (int k = 0; k < D->ncolor; k++) {
        R->col[k] = D->color[k];
        if (P->rt[k].fmt != R->col[k].fmt) { msg = "a color attachment format does not match the pipeline"; goto fail; }
        if (R->col[k].fmt > 0 && R->col[k].samples != P->samples) { msg = "attachment sample count does not match the pipeline"; goto fail; }
    }
    if (P->dfmt > 0) { if (!D->has_depth || D->depth.fmt != P->dfmt) { msg = "the depth/stencil attachment does not match the pipeline"; goto fail; } }
    else if (D->has_depth) { msg = "the pipeline has no depth/stencil state but the pass has a depth/stencil attachment"; goto fail; }
    if (D->has_depth) {
        const struct wp_fmt* df = wp_fmt(D->depth.fmt); R->dep = D->depth; R->dep.aspect = 1; R->ste = D->depth; R->ste.aspect = 2;
        R->hasd = df->depth != 0; R->hass = df->stencil != 0 && P->sten_on; if (D->depth.samples != P->samples) { msg = "attachment sample count does not match the pipeline"; goto fail; }
    }
    { int any = D->has_depth; for (int k = 0; k < D->ncolor; k++) if (R->col[k].fmt > 0) any = 1; if (!any) { msg = "the render pass has no attachments"; goto fail; } }
    { const struct wg_tex* ref = &D->depth; for (int k = 0; k < D->ncolor; k++) if (R->col[k].fmt > 0) { ref = &R->col[k]; break; } int lv = ref->base_level; R->W = wp_lvw(ref, lv); R->H = wp_lvh(ref, lv); }
    
    R->vx = D->vp[0]; R->vy = D->vp[1]; R->vw = D->vp[2]; R->vh = D->vp[3]; R->vmin = D->vp[4]; R->vmax = D->vp[5];
    { int x0 = (int)gm_floor(R->vx), y0 = (int)gm_floor(R->vy), x1 = (int)gm_ceil(R->vx + R->vw), y1 = (int)gm_ceil(R->vy + R->vh);
      if (x0 < D->sc[0]) x0 = D->sc[0]; if (y0 < D->sc[1]) y0 = D->sc[1]; if (x1 > D->sc[0] + D->sc[2]) x1 = D->sc[0] + D->sc[2]; if (y1 > D->sc[1] + D->sc[3]) y1 = D->sc[1] + D->sc[3];
      if (x0 < 0) x0 = 0; if (y0 < 0) y0 = 0; if (x1 > R->W) x1 = R->W; if (y1 > R->H) y1 = R->H; R->rx0 = x0; R->ry0 = y0; R->rx1 = x1; R->ry1 = y1; }
    if (D->count == 0 || D->ninst == 0 || R->rx1 <= R->rx0 || R->ry1 <= R->ry0) { free(R); return 1; }
    char e2[160]; e2[0] = 0;
    R->vs = wg_stage_new(P->vm, P->ve, D->vbind, D->nvbind, 256, R->nslots, e2, sizeof e2); if (!R->vs) { msg = "vertex shader: could not start"; if (e2[0]) msg = e2; goto fail; }
    if (P->has_fs) { R->fs = wg_stage_new(P->fm, P->fe, D->fbind, D->nfbind, 4, R->nslots, e2, sizeof e2); if (!R->fs) { msg = "fragment shader: could not start"; if (e2[0]) msg = e2; goto fail; } }
    R->T = (struct tri*)calloc(CAPT + 8, sizeof(struct tri)); R->TA = (uint32_t*)malloc((size_t)(CAPT + 8) * 4 * (size_t)(R->nvw ? R->nvw : 1) * 4);
    R->vin = (struct wg_vsin*)malloc(sizeof(struct wg_vsin) * (size_t)NPCH * 4); R->vout = (struct wg_vsout*)malloc(sizeof(struct wg_vsout) * (size_t)NPCH * 4); R->vkey = (uint32_t*)malloc(4 * (size_t)NPCH * 4);
    if (!R->T || !R->TA || !R->vin || !R->vout || !R->vkey) { msg = "out of memory"; goto fail; }
    {
        struct pinfo* pi = (struct pinfo*)malloc(sizeof *pi * NPCH); unsigned (*pos)[4] = (unsigned (*)[4])malloc(sizeof(unsigned[4]) * NPCH);
        if (!pi || !pos) { free(pi); free(pos); msg = "out of memory"; goto fail; }
        int nv = P->topo == 0 ? 1 : P->topo <= 2 ? 2 : 3, kind = P->topo == 0 ? 2 : P->topo <= 2 ? 1 : 0;
        for (unsigned in = 0; in < D->ninst && !R->err; in++) {
            R->inst = (int)in; struct gen g; memset(&g, 0, sizeof g);
            for (;;) {
                int np = 0; unsigned p[4];
                while (np < NPCH - 4 && gen_next(R, &g, p)) { memcpy(pos[np], p, sizeof p); pi[np].nv = nv; pi[np].kind = kind; np++; }
                if (!np) break;
                process_prims(R, pi, np, (const unsigned (*)[4])pos); if (R->err) break;
            }
            raster_flush(R);
        }
        free(pi); free(pos);
    }
    if (R->err) { msg = wg_stage_err(R->err); goto fail; }
    wg_stage_free(R->vs); wg_stage_free(R->fs); free(R->T); free(R->TA); free(R->vin); free(R->vout); free(R->vkey); free(R); return 1;
fail:
    if (err && errlen > 0) { int k = 0; for (; msg && msg[k] && k < errlen - 1; k++) err[k] = msg[k]; err[k] = 0; }
    if (R) { wg_stage_free(R->vs); wg_stage_free(R->fs); free(R->T); free(R->TA); free(R->vin); free(R->vout); free(R->vkey); free(R); }
    return 0;
}
