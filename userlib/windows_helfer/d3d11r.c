/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* w95crt.dll, Direct3D 11: Pixelformate, Ressourcen, Texturabtastung. */
#include "d3d11i.h"

static float f_floor(float x) { if (x > 2e9f || x < -2e9f) return x; int i = (int)x; return (float)(i - (x < (float)i)); }
static float f_abs(float x) { return x < 0 ? -x : x; }
static float f_exp2(float x) { if (x > 127) return 3.4e38f; if (x < -126) return 0; float fl = f_floor(x), f = x - fl; float p = 1.f + f * (0.6931472f + f * (0.2402265f + f * (0.0555041f + f * (0.0096181f + f * 0.0013333f)))); union { float f; uint32_t u; } c; c.u = (uint32_t)((int)fl + 127) << 23; return p * c.f; }
static float f_log2(float x) { if (x <= 0) return -126.f; union { float f; uint32_t u; } c; c.f = x; int e = (int)((c.u >> 23) & 255) - 127; c.u = (c.u & 0x7FFFFF) | 0x3F800000; float m = c.f, t = (m - 1) / (m + 1), t2 = t * t; return e + 2.8853901f * t * (1.f + t2 * (0.33333333f + t2 * (0.2f + t2 * 0.142857f))); }
static float f_pow(float a, float b) { if (a <= 0) return 0; return f_exp2(b * f_log2(a)); }
static union { float f; uint32_t u; } cv_;
static float U2F(uint32_t u) { cv_.u = u; return cv_.f; }
static uint32_t F2U(float f) { cv_.f = f; return cv_.u; }
static float h2f(uint32_t h) { uint32_t s = (h & 0x8000) << 16, e = (h >> 10) & 31, m = h & 0x3FF; if (e == 0) { if (!m) return U2F(s); float v = (float)m / 1024.f * (1.f / 16384.f); return s ? -v : v; } if (e == 31) return U2F(s | 0x7F800000 | (m << 13)); return U2F(s | ((e + 112) << 23) | (m << 13)); }
static uint32_t f2h(float f) { uint32_t u = F2U(f), s = (u >> 16) & 0x8000; int e = (int)((u >> 23) & 255) - 127 + 15; uint32_t m = u & 0x7FFFFF;
    if (((u >> 23) & 255) == 255) return s | 0x7C00 | (m ? 0x200 : 0); if (e >= 31) return s | 0x7C00; if (e <= 0) { if (e < -10) return s; m |= 0x800000; int sh = 14 - e; return s | ((m + (1u << (sh - 1))) >> sh); } return s | ((uint32_t)e << 10) | ((m + 0x1000) >> 13); }
static float sat(float f) { return f > 0 ? (f < 1 ? f : 1) : 0; }
static float srgb2lin(float c) { return c <= 0.04045f ? c / 12.92f : f_pow((c + 0.055f) / 1.055f, 2.4f); }
static float lin2srgb(float c) { if (c <= 0) return 0; if (c >= 1) return 1; return c <= 0.0031308f ? c * 12.92f : 1.055f * f_pow(c, 1.f / 2.4f) - 0.055f; }
static float s8lut[256]; static int s8init;
static void s8make(void) { if (s8init) return; for (int i = 0; i < 256; i++) s8lut[i] = srgb2lin((float)i / 255.f); s8init = 1; }

int fmt_compressed(int f) { return f >= 70 && f <= 84 || f >= 94 && f <= 99; }
int fmt_blockbytes(int f) { switch (f) { case 70: case 71: case 72: case 79: case 80: case 81: return 8; default: return 16; } }
int fmt_is_depth(int f) { return f == 40 || f == 45 || f == 55 || f == 20; }
int fmt_bits(int f) {
    switch (f) {
        case 1: case 2: case 3: case 4: return 128; case 5: case 6: case 7: case 8: return 96;
        case 9: case 10: case 11: case 12: case 13: case 14: case 15: case 16: case 17: case 18: case 19: case 20: case 21: case 22: return 64;
        case 23: case 24: case 25: case 26: case 27: case 28: case 29: case 30: case 31: case 32: case 33: case 34: case 35: case 36: case 37: case 38: case 39: case 40: case 41: case 42: case 43: case 44: case 45: case 46: case 47: return 32;
        case 48: case 49: case 50: case 51: case 52: case 53: case 54: case 55: case 56: case 57: case 58: case 59: return 16;
        case 60: case 61: case 62: case 63: case 64: case 65: return 8;
        case 85: case 86: return 16;
        case 87: case 88: case 89: case 90: case 91: case 92: case 93: return 32;
        default: return fmt_compressed(f) ? fmt_blockbytes(f) * 8 : 0;
    }
}
int fmt_bpp_pitch(int f, int w) { if (fmt_compressed(f)) return ((w + 3) / 4) * fmt_blockbytes(f); return w * (fmt_bits(f) / 8); }
static int is_srgb(int f) { return f == 29 || f == 91 || f == 93 || f == 72 || f == 75 || f == 78 || f == 100; }
void fmt_read(int f, const uint8_t* p, uint32_t o[4]) {
    o[0] = o[1] = o[2] = 0; o[3] = F2U(1.f); s8make();
    switch (f) {
        case 1: case 2: { const uint32_t* q = (const uint32_t*)p; o[0] = q[0]; o[1] = q[1]; o[2] = q[2]; o[3] = q[3]; return; }
        case 3: case 4: { const uint32_t* q = (const uint32_t*)p; o[0] = q[0]; o[1] = q[1]; o[2] = q[2]; o[3] = q[3]; return; }
        case 5: case 6: case 7: case 8: { const uint32_t* q = (const uint32_t*)p; o[0] = q[0]; o[1] = q[1]; o[2] = q[2]; o[3] = (f == 7 || f == 8) ? 1 : F2U(1.f); return; }
        case 9: case 10: { const uint16_t* q = (const uint16_t*)p; for (int i = 0; i < 4; i++) o[i] = F2U(h2f(q[i])); return; }
        case 11: { const uint16_t* q = (const uint16_t*)p; for (int i = 0; i < 4; i++) o[i] = F2U(q[i] / 65535.f); return; }
        case 13: { const int16_t* q = (const int16_t*)p; for (int i = 0; i < 4; i++) { float v = q[i] / 32767.f; o[i] = F2U(v < -1 ? -1 : v); } return; }
        case 12: { const uint16_t* q = (const uint16_t*)p; for (int i = 0; i < 4; i++) o[i] = q[i]; return; }
        case 14: { const int16_t* q = (const int16_t*)p; for (int i = 0; i < 4; i++) o[i] = (uint32_t)(int32_t)q[i]; return; }
        case 15: case 16: { const uint32_t* q = (const uint32_t*)p; o[0] = q[0]; o[1] = q[1]; return; }
        case 17: case 18: { const uint32_t* q = (const uint32_t*)p; o[0] = q[0]; o[1] = q[1]; o[3] = 1; return; }
        case 19: case 20: case 21: { o[0] = ((const uint32_t*)p)[0]; return; }
        case 22: { o[0] = ((const uint32_t*)p)[1] & 255; return; }
        case 23: case 24: { uint32_t v = *(const uint32_t*)p; o[0] = F2U((v & 1023) / 1023.f); o[1] = F2U(((v >> 10) & 1023) / 1023.f); o[2] = F2U(((v >> 20) & 1023) / 1023.f); o[3] = F2U((v >> 30) / 3.f); return; }
        case 25: { uint32_t v = *(const uint32_t*)p; o[0] = v & 1023; o[1] = (v >> 10) & 1023; o[2] = (v >> 20) & 1023; o[3] = v >> 30; return; }
        case 26: { uint32_t v = *(const uint32_t*)p; for (int i = 0; i < 3; i++) { int bits = i == 2 ? 10 : 11; uint32_t sh = i == 0 ? 0 : i == 1 ? 11 : 22; uint32_t m = (v >> sh) & ((1u << bits) - 1); uint32_t mb = (uint32_t)(bits - 5); uint32_t e = m >> mb, fr = m & ((1u << mb) - 1); float val;
                if (e == 0) val = fr ? (float)fr / (float)(1u << mb) / 16384.f : 0; else if (e == 31) val = 65504.f; else val = (1.f + (float)fr / (float)(1u << mb)) * (e >= 15 ? (float)(1u << (e - 15)) : 1.f / (float)(1u << (15 - e))); o[i] = F2U(val); } return; }
        case 27: case 28: case 29: { const uint8_t* q = p; if (f == 29) { for (int i = 0; i < 3; i++) o[i] = F2U(s8lut[q[i]]); o[3] = F2U(q[3] / 255.f); } else for (int i = 0; i < 4; i++) o[i] = F2U(q[i] / 255.f); return; }
        case 30: for (int i = 0; i < 4; i++) o[i] = p[i]; return;
        case 31: for (int i = 0; i < 4; i++) { float v = (int8_t)p[i] / 127.f; o[i] = F2U(v < -1 ? -1 : v); } return;
        case 32: for (int i = 0; i < 4; i++) o[i] = (uint32_t)(int32_t)(int8_t)p[i]; return;
        case 33: case 34: { const uint16_t* q = (const uint16_t*)p; o[0] = F2U(h2f(q[0])); o[1] = F2U(h2f(q[1])); return; }
        case 35: { const uint16_t* q = (const uint16_t*)p; o[0] = F2U(q[0] / 65535.f); o[1] = F2U(q[1] / 65535.f); return; }
        case 36: { const uint16_t* q = (const uint16_t*)p; o[0] = q[0]; o[1] = q[1]; o[3] = 1; return; }
        case 37: { const int16_t* q = (const int16_t*)p; for (int i = 0; i < 2; i++) { float v = q[i] / 32767.f; o[i] = F2U(v < -1 ? -1 : v); } return; }
        case 38: { const int16_t* q = (const int16_t*)p; o[0] = (uint32_t)(int32_t)q[0]; o[1] = (uint32_t)(int32_t)q[1]; o[3] = 1; return; }
        case 39: case 40: case 41: o[0] = *(const uint32_t*)p; return;
        case 42: case 43: o[0] = *(const uint32_t*)p; o[3] = 1; return;
        case 44: case 45: case 46: o[0] = F2U((*(const uint32_t*)p & 0xFFFFFF) / 16777215.f); return;
        case 47: o[0] = *(const uint32_t*)p >> 24; return;
        case 48: case 49: o[0] = F2U(p[0] / 255.f); o[1] = F2U(p[1] / 255.f); return;
        case 50: o[0] = p[0]; o[1] = p[1]; o[3] = 1; return;
        case 51: for (int i = 0; i < 2; i++) { float v = (int8_t)p[i] / 127.f; o[i] = F2U(v < -1 ? -1 : v); } return;
        case 52: o[0] = (uint32_t)(int32_t)(int8_t)p[0]; o[1] = (uint32_t)(int32_t)(int8_t)p[1]; o[3] = 1; return;
        case 53: case 54: o[0] = F2U(h2f(*(const uint16_t*)p)); return;
        case 55: case 56: case 35 + 100: o[0] = F2U(*(const uint16_t*)p / 65535.f); return;
        case 57: o[0] = *(const uint16_t*)p; o[3] = 1; return;
        case 58: { float v = *(const int16_t*)p / 32767.f; o[0] = F2U(v < -1 ? -1 : v); return; }
        case 59: o[0] = (uint32_t)(int32_t)*(const int16_t*)p; o[3] = 1; return;
        case 60: case 61: o[0] = F2U(p[0] / 255.f); return;
        case 62: o[0] = p[0]; o[3] = 1; return;
        case 63: { float v = (int8_t)p[0] / 127.f; o[0] = F2U(v < -1 ? -1 : v); return; }
        case 64: o[0] = (uint32_t)(int32_t)(int8_t)p[0]; o[3] = 1; return;
        case 65: o[3] = F2U(p[0] / 255.f); return;
        case 85: { uint32_t v = *(const uint16_t*)p; o[0] = F2U(((v >> 11) & 31) / 31.f); o[1] = F2U(((v >> 5) & 63) / 63.f); o[2] = F2U((v & 31) / 31.f); return; }
        case 86: { uint32_t v = *(const uint16_t*)p; o[0] = F2U(((v >> 10) & 31) / 31.f); o[1] = F2U(((v >> 5) & 31) / 31.f); o[2] = F2U((v & 31) / 31.f); o[3] = F2U((v >> 15) ? 1.f : 0.f); return; }
        case 87: case 88: case 90: case 91: case 92: case 93: { if (is_srgb(f)) { o[0] = F2U(s8lut[p[2]]); o[1] = F2U(s8lut[p[1]]); o[2] = F2U(s8lut[p[0]]); } else { o[0] = F2U(p[2] / 255.f); o[1] = F2U(p[1] / 255.f); o[2] = F2U(p[0] / 255.f); } o[3] = (f == 88 || f == 92 || f == 93) ? F2U(1.f) : F2U(p[3] / 255.f); return; }
        default: return;
    }
}
void fmt_write(int f, const uint32_t in[4], uint8_t* p) {
    uint32_t t[4]; memcpy(t, in, 16); s8make();
#define UN8(i) ((uint8_t)(sat(U2F(t[i])) * 255.f + .5f))
#define SN8(i) ((uint8_t)(int8_t)(int)(((float)(U2F(t[i]) < -1 ? -1 : U2F(t[i]) > 1 ? 1 : U2F(t[i]))) * 127.f + (U2F(t[i]) < 0 ? -.5f : .5f)))
#define UN16(i) ((uint16_t)(sat(U2F(t[i])) * 65535.f + .5f))
    switch (f) {
        case 1: case 2: case 3: case 4: memcpy(p, t, 16); return;
        case 5: case 6: case 7: case 8: memcpy(p, t, 12); return;
        case 9: case 10: { uint16_t* q = (uint16_t*)p; for (int i = 0; i < 4; i++) q[i] = (uint16_t)f2h(U2F(t[i])); return; }
        case 11: { uint16_t* q = (uint16_t*)p; for (int i = 0; i < 4; i++) q[i] = UN16(i); return; }
        case 12: case 14: { uint16_t* q = (uint16_t*)p; for (int i = 0; i < 4; i++) q[i] = (uint16_t)t[i]; return; }
        case 13: { int16_t* q = (int16_t*)p; for (int i = 0; i < 4; i++) { float v = U2F(t[i]); v = v < -1 ? -1 : v > 1 ? 1 : v; q[i] = (int16_t)(int)(v * 32767.f + (v < 0 ? -.5f : .5f)); } return; }
        case 15: case 16: case 17: case 18: memcpy(p, t, 8); return;
        case 20: case 40: case 41: case 39: case 42: case 43: *(uint32_t*)p = t[0]; return;
        case 23: case 24: { *(uint32_t*)p = (uint32_t)(sat(U2F(t[0])) * 1023.f + .5f) | ((uint32_t)(sat(U2F(t[1])) * 1023.f + .5f) << 10) | ((uint32_t)(sat(U2F(t[2])) * 1023.f + .5f) << 20) | ((uint32_t)(sat(U2F(t[3])) * 3.f + .5f) << 30); return; }
        case 25: *(uint32_t*)p = (t[0] & 1023) | ((t[1] & 1023) << 10) | ((t[2] & 1023) << 20) | ((t[3] & 3) << 30); return;
        case 26: { uint32_t out = 0; for (int i = 0; i < 3; i++) { float v = U2F(t[i]); if (!(v > 0)) v = 0; if (v > 65024.f) v = 65024.f; uint32_t h = f2h(v); int bits = i == 2 ? 10 : 11; uint32_t sh = i == 0 ? 0 : i == 1 ? 11 : 22; uint32_t m = (h >> (15 - bits)) & ((1u << bits) - 1); out |= m << sh; } *(uint32_t*)p = out; return; }
        case 27: case 28: p[0] = UN8(0); p[1] = UN8(1); p[2] = UN8(2); p[3] = UN8(3); return;
        case 29: p[0] = (uint8_t)(lin2srgb(U2F(t[0])) * 255.f + .5f); p[1] = (uint8_t)(lin2srgb(U2F(t[1])) * 255.f + .5f); p[2] = (uint8_t)(lin2srgb(U2F(t[2])) * 255.f + .5f); p[3] = UN8(3); return;
        case 30: case 32: for (int i = 0; i < 4; i++) p[i] = (uint8_t)t[i]; return;
        case 31: for (int i = 0; i < 4; i++) p[i] = SN8(i); return;
        case 33: case 34: { uint16_t* q = (uint16_t*)p; q[0] = (uint16_t)f2h(U2F(t[0])); q[1] = (uint16_t)f2h(U2F(t[1])); return; }
        case 35: { uint16_t* q = (uint16_t*)p; q[0] = UN16(0); q[1] = UN16(1); return; }
        case 36: case 38: { uint16_t* q = (uint16_t*)p; q[0] = (uint16_t)t[0]; q[1] = (uint16_t)t[1]; return; }
        case 49: case 48: p[0] = UN8(0); p[1] = UN8(1); return;
        case 50: case 52: p[0] = (uint8_t)t[0]; p[1] = (uint8_t)t[1]; return;
        case 51: p[0] = SN8(0); p[1] = SN8(1); return;
        case 53: case 54: *(uint16_t*)p = (uint16_t)f2h(U2F(t[0])); return;
        case 55: case 56: *(uint16_t*)p = UN16(0); return;
        case 57: case 59: *(uint16_t*)p = (uint16_t)t[0]; return;
        case 58: { float v = U2F(t[0]); v = v < -1 ? -1 : v > 1 ? 1 : v; *(int16_t*)p = (int16_t)(int)(v * 32767.f + (v < 0 ? -.5f : .5f)); return; }
        case 60: case 61: p[0] = UN8(0); return;
        case 62: case 64: p[0] = (uint8_t)t[0]; return;
        case 63: p[0] = SN8(0); return;
        case 65: p[0] = UN8(3); return;
        case 85: *(uint16_t*)p = (uint16_t)(((uint32_t)(sat(U2F(t[0])) * 31.f + .5f) << 11) | ((uint32_t)(sat(U2F(t[1])) * 63.f + .5f) << 5) | (uint32_t)(sat(U2F(t[2])) * 31.f + .5f)); return;
        case 86: *(uint16_t*)p = (uint16_t)(((uint32_t)(sat(U2F(t[0])) * 31.f + .5f) << 10) | ((uint32_t)(sat(U2F(t[1])) * 31.f + .5f) << 5) | (uint32_t)(sat(U2F(t[2])) * 31.f + .5f) | (U2F(t[3]) > .5f ? 0x8000u : 0)); return;
        case 87: case 88: case 90: p[0] = UN8(2); p[1] = UN8(1); p[2] = UN8(0); p[3] = UN8(3); return;
        case 91: case 93: p[0] = (uint8_t)(lin2srgb(U2F(t[2])) * 255.f + .5f); p[1] = (uint8_t)(lin2srgb(U2F(t[1])) * 255.f + .5f); p[2] = (uint8_t)(lin2srgb(U2F(t[0])) * 255.f + .5f); p[3] = UN8(3); return;
        default: return;
    }
}
/* Tiefe/Schablone */
void ds_read(int f, const uint8_t* p, float* z, uint32_t* s) {
    switch (f) { case 40: *z = *(const float*)p; *s = 0; return; case 55: *z = *(const uint16_t*)p / 65535.f; *s = 0; return;
        case 45: { uint32_t v = *(const uint32_t*)p; *z = (v & 0xFFFFFF) / 16777215.f; *s = v >> 24; return; } case 20: *z = *(const float*)p; *s = ((const uint32_t*)p)[1] & 255; return; default: *z = 1; *s = 0; }
}
void ds_write(int f, uint8_t* p, float z, uint32_t s, int wz, int ws) {
    switch (f) { case 40: if (wz) *(float*)p = z; return; case 55: if (wz) *(uint16_t*)p = (uint16_t)(sat(z) * 65535.f + .5f); return;
        case 45: { uint32_t v = *(uint32_t*)p; if (wz) { uint32_t q = (uint32_t)(sat(z) * 16777215.f + .5f); if (q > 0xFFFFFFu) q = 0xFFFFFFu; v = (v & 0xFF000000u) | q; } if (ws) v = (v & 0xFFFFFFu) | (s << 24); *(uint32_t*)p = v; return; }
        case 20: if (wz) *(float*)p = z; if (ws) ((uint32_t*)p)[1] = s & 255; return; default: return; }
}

/* ───── Ressourcen ───── */
struct res* res_new(struct dev11* d, int dim, int w, int h, int dep, int mips, int arr, int fmt, UINT bind, int cube) {
    struct res* r = calloc(1, sizeof *r); if (!r) return 0; r->o.d = d; r->o.ref = 1; r->o.kind = dim == 1 ? K_BUF : K_TEX; r->dim = dim; r->w = w; r->h = h; r->dep = dep; r->mips = mips; r->arr = arr; r->fmt = fmt; r->bind = bind; r->cube = cube;
    if (dim == 1) { r->bytes = (size_t)w; r->mem = calloc(1, (size_t)w + 64); if (!r->mem) { free(r); return 0; } return r; }
    r->nsub = mips * arr; r->subs = calloc((size_t)r->nsub, sizeof(struct sub)); size_t total = 0;
    for (int a = 0; a < arr; a++) { int mw = w, mh = h, md = dep; for (int m = 0; m < mips; m++) { struct sub* s = &r->subs[a * mips + m]; s->w = mw; s->h = mh; s->dep = md; s->pitch = fmt_bpp_pitch(fmt, mw); int rows = fmt_compressed(fmt) ? (mh + 3) / 4 : mh; s->slice = s->pitch * rows; total += (size_t)s->slice * (size_t)md + 16; mw = mw > 1 ? mw / 2 : 1; mh = mh > 1 ? mh / 2 : 1; md = md > 1 ? md / 2 : 1; } }
    r->bytes = total; r->mem = calloc(1, total + 64); if (!r->mem) { free(r->subs); free(r); return 0; } size_t off = 0;
    for (int i = 0; i < r->nsub; i++) { r->subs[i].data = r->mem + off; off += (size_t)r->subs[i].slice * (size_t)r->subs[i].dep + 16; }
    return r;
}
void res_free(struct res* r) { if (!r) return; if (r->subs) for (int i = 0; i < r->nsub; i++) free(r->subs[i].dec); free(r->subs); free(r->mem); free(r); }

/* ───── BC1–BC5 ───── */
static void c565(uint32_t c, uint8_t* o) { uint32_t r = (c >> 11) & 31, g = (c >> 5) & 63, b = c & 31; o[0] = (uint8_t)((r << 3) | (r >> 2)); o[1] = (uint8_t)((g << 2) | (g >> 4)); o[2] = (uint8_t)((b << 3) | (b >> 2)); }
static void bc1blk(const uint8_t* b, uint32_t* px, int has_alpha_mode) {
    uint32_t c0 = b[0] | (b[1] << 8), c1 = b[2] | (b[3] << 8); uint8_t col[4][4]; c565(c0, col[0]); c565(c1, col[1]); col[0][3] = col[1][3] = col[2][3] = col[3][3] = 255;
    if (c0 > c1 || !has_alpha_mode) { for (int i = 0; i < 3; i++) { col[2][i] = (uint8_t)((2 * col[0][i] + col[1][i]) / 3); col[3][i] = (uint8_t)((col[0][i] + 2 * col[1][i]) / 3); } }
    else { for (int i = 0; i < 3; i++) { col[2][i] = (uint8_t)((col[0][i] + col[1][i]) / 2); col[3][i] = 0; } col[3][3] = 0; }
    uint32_t bits = b[4] | (b[5] << 8) | (b[6] << 16) | ((uint32_t)b[7] << 24);
    for (int i = 0; i < 16; i++) { int k = (bits >> (2 * i)) & 3; px[i] = (uint32_t)col[k][0] | ((uint32_t)col[k][1] << 8) | ((uint32_t)col[k][2] << 16) | ((uint32_t)col[k][3] << 24); }
}
static void bc4blk(const uint8_t* b, uint8_t* o) {
    int a0 = b[0], a1 = b[1]; uint8_t v[8]; v[0] = (uint8_t)a0; v[1] = (uint8_t)a1;
    if (a0 > a1) for (int i = 1; i < 7; i++) v[i + 1] = (uint8_t)(((7 - i) * a0 + i * a1) / 7); else { for (int i = 1; i < 5; i++) v[i + 1] = (uint8_t)(((5 - i) * a0 + i * a1) / 5); v[6] = 0; v[7] = 255; }
    uint64_t bits = 0; for (int i = 0; i < 6; i++) bits |= (uint64_t)b[2 + i] << (8 * i); for (int i = 0; i < 16; i++) o[i] = v[(bits >> (3 * i)) & 7];
}
static void sub_decode(struct res* r, struct sub* s, int fmt) {
    if (s->dec) return; s->dec = malloc((size_t)s->w * (size_t)s->h * 4 + 16); if (!s->dec) return; int bb = fmt_blockbytes(fmt);
    for (int by = 0; by < (s->h + 3) / 4; by++) for (int bx = 0; bx < (s->w + 3) / 4; bx++) {
        const uint8_t* b = s->data + by * s->pitch + bx * bb; uint32_t px[16]; int k = fmt >= 70 && fmt <= 72 ? 1 : fmt >= 73 && fmt <= 75 ? 2 : fmt >= 76 && fmt <= 78 ? 3 : fmt >= 79 && fmt <= 81 ? 4 : 5; (void)r;
        if (k == 1) bc1blk(b, px, 1);
        else if (k == 2) { bc1blk(b + 8, px, 0); for (int i = 0; i < 16; i++) { int a = (b[i / 2] >> (4 * (i & 1))) & 15; px[i] = (px[i] & 0xFFFFFF) | ((uint32_t)(a * 17) << 24); } }
        else if (k == 3) { bc1blk(b + 8, px, 0); uint8_t al[16]; bc4blk(b, al); for (int i = 0; i < 16; i++) px[i] = (px[i] & 0xFFFFFF) | ((uint32_t)al[i] << 24); }
        else if (k == 4) { uint8_t rr[16]; bc4blk(b, rr); for (int i = 0; i < 16; i++) px[i] = rr[i] | 0xFF000000u; }
        else { uint8_t rr[16], gg[16]; bc4blk(b, rr); bc4blk(b + 8, gg); for (int i = 0; i < 16; i++) px[i] = rr[i] | ((uint32_t)gg[i] << 8) | 0xFF000000u; }
        for (int i = 0; i < 16; i++) { int x = bx * 4 + (i & 3), y = by * 4 + (i >> 2); if (x < s->w && y < s->h) s->dec[y * s->w + x] = px[i]; } }
}

/* ───── Abtastung ───── */
static struct sub* subof(struct view* v, int mip, int slice) { struct res* r = v->r; if (!r || r->dim == 1) return 0; int m = v->mip0 + mip; if (m >= r->mips) m = r->mips - 1; int a = v->slice0 + slice; if (a >= r->arr) a = r->arr - 1; if (a < 0) a = 0; return &r->subs[a * r->mips + m]; }
static void texel(struct view* v, struct sub* s, int x, int y, int z, uint32_t o[4]) {
    int fmt = v->fmt ? v->fmt : v->r->fmt; if (x < 0 || y < 0 || x >= s->w || y >= s->h || z < 0 || z >= s->dep) { o[0] = o[1] = o[2] = o[3] = 0; return; }
    if (fmt_compressed(fmt)) { sub_decode(v->r, s, v->r->fmt); if (!s->dec) { o[0] = o[1] = o[2] = o[3] = 0; return; } uint8_t px[4]; memcpy(px, &s->dec[y * s->w + x], 4); uint8_t tmp[4] = { px[0], px[1], px[2], px[3] }; fmt_read(is_srgb(fmt) ? 29 : 28, tmp, o); return; }
    fmt_read(fmt, s->data + (size_t)z * s->slice + (size_t)y * s->pitch + (size_t)x * (fmt_bits(fmt) / 8), o);
}
static int addr(int mode, int i, int n, int* border) {
    *border = 0; switch (mode) { case 1: i %= n; if (i < 0) i += n; return i; case 2: { int p = n * 2; i %= p; if (i < 0) i += p; return i >= n ? p - 1 - i : i; }
        case 3: return i < 0 ? 0 : i >= n ? n - 1 : i; case 4: if (i < 0 || i >= n) { *border = 1; return 0; } return i;
        case 5: { int ii = i < 0 ? -1 - i : i; return ii >= n ? n - 1 : ii; } default: i %= n; if (i < 0) i += n; return i; }
}
static void fetch_bt(struct view* v, struct sub* s, const D3D11_SAMPLER_DESC* sd, int x, int y, int z, float o[4]) {
    int b1, b2, b3; int xx = addr((int)sd->AddressU, x, s->w, &b1), yy = addr((int)sd->AddressV, y, s->h, &b2), zz = addr((int)sd->AddressW, z, s->dep, &b3);
    if (b1 | b2 | b3) { for (int i = 0; i < 4; i++) o[i] = sd->BorderColor[i]; return; } uint32_t t[4]; texel(v, s, xx, yy, zz, t); for (int i = 0; i < 4; i++) o[i] = U2F(t[i]);
}
static int cmpfn(int f, float a, float b) { switch (f) { case 1: return 0; case 2: return a < b; case 3: return a == b; case 4: return a <= b; case 5: return a > b; case 6: return a != b; case 7: return a >= b; default: return 1; } }
static D3D11_SAMPLER_DESC def_samp = { D3D11_FILTER_MIN_MAG_MIP_POINT, D3D11_TEXTURE_ADDRESS_WRAP, D3D11_TEXTURE_ADDRESS_WRAP, D3D11_TEXTURE_ADDRESS_WRAP, 0, 1, D3D11_COMPARISON_NEVER, { 0, 0, 0, 0 }, 0, 3.4e38f };
int dx_sample(struct ctx* c, int stage, int tex, int smp, const float coord[4], int mode, float lodv, const float* ddx, const float* ddy, int cmp, float cmpref, const int8_t* off, uint32_t out[4], int gather) {
    out[0] = out[1] = out[2] = out[3] = 0; if (tex < 0 || tex >= 128 || smp < 0 || smp >= 16) return 0; struct view* v = c->srv[stage][tex]; if (!v || !v->r || v->r->dim == 1) return 0;
    const D3D11_SAMPLER_DESC* sd = c->smp[stage][smp] ? &c->smp[stage][smp]->d : &def_samp; int flt = (int)sd->Filter; int minl = (flt & 0x10) != 0, magl = (flt & 4) != 0, mipl = (flt & 1) != 0; if (flt & 0x40) minl = magl = mipl = 1; int iscmp = cmp;
    int nm = v->nmip ? v->nmip : v->r->mips; if (nm > v->r->mips - v->mip0) nm = v->r->mips - v->mip0; if (nm < 1) nm = 1;
    float u = coord[0], vv = coord[1], w = coord[2]; int slice = 0;
    if (v->cube) { float x = coord[0], y = coord[1], z = coord[2], ax = f_abs(x), ay = f_abs(y), az = f_abs(z), sc, tc, ma; int face;
        if (ax >= ay && ax >= az) { face = x >= 0 ? 0 : 1; ma = ax; sc = x >= 0 ? -z : z; tc = -y; } else if (ay >= az) { face = y >= 0 ? 2 : 3; ma = ay; sc = x; tc = y >= 0 ? z : -z; } else { face = z >= 0 ? 4 : 5; ma = az; sc = z >= 0 ? x : -x; tc = -y; }
        if (ma == 0) ma = 1e-20f; u = (sc / ma + 1) * .5f; vv = (tc / ma + 1) * .5f; slice = face; if (v->vdim == D3D11_SRV_DIMENSION_TEXTURECUBEARRAY) slice += 6 * (int)(coord[3] + .5f); w = 0; }
    else if (v->vdim == D3D11_SRV_DIMENSION_TEXTURE2DARRAY || v->vdim == D3D11_SRV_DIMENSION_TEXTURE1DARRAY) { slice = (int)(f_floor(v->vdim == D3D11_SRV_DIMENSION_TEXTURE1DARRAY ? coord[1] + .5f : coord[2] + .5f)); if (v->vdim == D3D11_SRV_DIMENSION_TEXTURE1DARRAY) vv = 0.5f; w = 0; }
    else if (v->r->is1d || v->vdim == D3D11_SRV_DIMENSION_TEXTURE1D) vv = 0.5f;
    if (slice < 0) slice = 0; if (slice >= (v->nslice ? v->nslice : v->r->arr)) slice = (v->nslice ? v->nslice : v->r->arr) - 1;
    struct sub* s0 = subof(v, 0, slice); if (!s0) return 0;
    float lod = 0; if (mode == 1) lod = lodv; else if (mode == 2) lod = lodv; else if (mode == 3 && ddx && ddy) { float dx2 = (ddx[0] * (float)s0->w) * (ddx[0] * (float)s0->w) + (ddx[1] * (float)s0->h) * (ddx[1] * (float)s0->h), dy2 = (ddy[0] * (float)s0->w) * (ddy[0] * (float)s0->w) + (ddy[1] * (float)s0->h) * (ddy[1] * (float)s0->h); float m = dx2 > dy2 ? dx2 : dy2; lod = m > 0 ? .5f * f_log2(m) : 0; }
    lod += sd->MipLODBias; if (lod < sd->MinLOD) lod = sd->MinLOD; if (lod > sd->MaxLOD) lod = sd->MaxLOD; if (lod < 0) lod = 0; if (lod > (float)(nm - 1)) lod = (float)(nm - 1);
    int magn = lod <= 0.0001f; int lin = magn ? magl : minl; int l0 = (int)lod; float lf = lod - (float)l0; if (!mipl) { l0 = (int)(lod + .5f); lf = 0; } if (l0 >= nm) l0 = nm - 1;
    float acc[4] = { 0, 0, 0, 0 };
    for (int pass = 0; pass < 2; pass++) { if (pass == 1 && lf <= 0.0001f) break; int l = l0 + pass; if (l >= nm) { break; } struct sub* s = subof(v, l, slice); float wt = pass ? lf : (1 - lf); float res4[4] = { 0, 0, 0, 0 };
        float fx = u * (float)s->w, fy = vv * (float)s->h, fz = w * (float)s->dep; int ox = off ? off[0] : 0, oy = off ? off[1] : 0, oz = off ? off[2] : 0;
        if (gather) { int i0 = (int)f_floor(fx - .5f) + ox, j0 = (int)f_floor(fy - .5f) + oy; int xs[4] = { i0, i0 + 1, i0 + 1, i0 }, ys[4] = { j0 + 1, j0 + 1, j0, j0 }; for (int k = 0; k < 4; k++) { float t[4]; fetch_bt(v, s, sd, xs[k], ys[k], 0, t); if (iscmp) res4[k] = cmpfn((int)sd->ComparisonFunc, cmpref, t[0]) ? 1.f : 0.f; else res4[k] = t[gather - 1]; } for (int i = 0; i < 4; i++) acc[i] += res4[i] * wt; continue; }
        if (!lin) { int xi = (int)f_floor(fx) + ox, yi = (int)f_floor(fy) + oy, zi = (int)f_floor(fz) + oz; float t[4]; fetch_bt(v, s, sd, xi, yi, zi, t); if (iscmp) { float r = cmpfn((int)sd->ComparisonFunc, cmpref, t[0]) ? 1.f : 0.f; res4[0] = res4[1] = res4[2] = res4[3] = r; } else memcpy(res4, t, 16); }
        else { float gx = fx - .5f, gy = fy - .5f; int x0 = (int)f_floor(gx), y0 = (int)f_floor(gy); float tx = gx - (float)x0, ty = gy - (float)y0; x0 += ox; y0 += oy; int nz = (s->dep > 1) ? 2 : 1; int z0 = (int)f_floor(fz - .5f) + oz; float tz = fz - .5f - f_floor(fz - .5f);
            for (int zz = 0; zz < nz; zz++) { float wz = nz == 1 ? 1.f : (zz ? tz : 1 - tz); float p[4][4]; for (int k = 0; k < 4; k++) { float t[4]; fetch_bt(v, s, sd, x0 + (k & 1), y0 + (k >> 1), z0 + zz, t); if (iscmp) { float r = cmpfn((int)sd->ComparisonFunc, cmpref, t[0]) ? 1.f : 0.f; p[k][0] = p[k][1] = p[k][2] = p[k][3] = r; } else memcpy(p[k], t, 16); }
                for (int i = 0; i < 4; i++) res4[i] += wz * ((p[0][i] * (1 - tx) + p[1][i] * tx) * (1 - ty) + (p[2][i] * (1 - tx) + p[3][i] * tx) * ty); } }
        for (int i = 0; i < 4; i++) acc[i] += res4[i] * wt; }
    for (int i = 0; i < 4; i++) out[i] = F2U(acc[i]); return 1;
}
int dx_load(struct ctx* c, int stage, int tex, const int* co, const int8_t* off, uint32_t out[4]) {
    out[0] = out[1] = out[2] = out[3] = 0; if (tex < 0 || tex >= 128) return 0; struct view* v = c->srv[stage][tex]; if (!v || !v->r) return 0; (void)off;
    if (v->r->dim == 1) { int fmt = v->fmt ? v->fmt : v->r->fmt; int es = fmt_bits(fmt) / 8; if (es <= 0) es = 4; int i = co[0] + v->first; if (i < 0 || (size_t)(i + 1) * (size_t)es > v->r->bytes) return 0; fmt_read(fmt, v->r->mem + (size_t)i * (size_t)es, out); return 1; }
    int slice = 0, lod = co[3]; int x = co[0], y = co[1], z = 0; int d = v->vdim;
    if (d == D3D11_SRV_DIMENSION_TEXTURE2DARRAY) slice = co[2]; else if (d == D3D11_SRV_DIMENSION_TEXTURE1DARRAY) { slice = co[1]; y = 0; } else if (d == D3D11_SRV_DIMENSION_TEXTURE3D) z = co[2]; else if (d == D3D11_SRV_DIMENSION_TEXTURE1D) { y = 0; lod = co[1]; }
    else if (d == D3D11_SRV_DIMENSION_TEXTURE2D) lod = co[2] ? co[3] : co[3];
    if (lod < 0) lod = 0; struct sub* s = subof(v, lod, slice); if (!s) return 0; texel(v, s, x, y, z, out); return 1;
}
int dx_texinfo(struct ctx* c, int stage, int tex, int mip, uint32_t out[4]) {
    out[0] = out[1] = out[2] = out[3] = 0; if (tex < 0 || tex >= 128) return 0; struct view* v = c->srv[stage][tex]; if (!v || !v->r) return 0;
    if (v->r->dim == 1) { int fmt = v->fmt ? v->fmt : v->r->fmt; int es = fmt_bits(fmt) / 8; if (v->r->stride) es = (int)v->r->stride; if (es <= 0) es = 4; out[0] = v->num ? (uint32_t)v->num : (uint32_t)(v->r->bytes / (size_t)es); return 1; }
    struct sub* s = subof(v, mip < 0 ? 0 : mip, 0); if (!s) return 0; out[0] = (uint32_t)s->w; out[1] = (uint32_t)s->h; out[2] = (uint32_t)(v->r->dim == 3 ? s->dep : (v->nslice ? v->nslice : v->r->arr)); out[3] = (uint32_t)(v->nmip ? v->nmip : v->r->mips - v->mip0); return 1;
}
uint32_t* dx_bufptr(struct ctx* c, int stage, int tex, size_t* bytes, UINT* stride) {
    *bytes = 0; *stride = 0; if (tex < 0 || tex >= 128) return 0; struct view* v = c->srv[stage][tex]; if (!v || !v->r || v->r->dim != 1) return 0; *stride = v->r->stride; *bytes = v->r->bytes; return (uint32_t*)v->r->mem;
}
