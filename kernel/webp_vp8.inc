/* SPDX-License-Identifier: MPL-2.0
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* ───────── VP8 (verlustbehaftet, nur Schluesselbild) ───────── */
typedef struct { const uint8_t* p; const uint8_t* e; uint32_t val; int range, cnt; } vb_t;
static void vb_init(vb_t* b, const uint8_t* p, uint32_t n) {
    b->p = p; b->e = p + n; b->range = 255; b->cnt = 0;
    b->val = (uint32_t)(b->p < b->e ? *b->p++ : 0) << 8; b->val |= (b->p < b->e ? *b->p++ : 0);
}
static inline int vb_bit(vb_t* b, int prob) {
    uint32_t split = 1 + (((uint32_t)(b->range - 1) * (uint32_t)prob) >> 8), S = split << 8; int r;
    if (b->val >= S) { r = 1; b->range -= (int)split; b->val -= S; } else { r = 0; b->range = (int)split; }
    while (b->range < 128) { b->val <<= 1; b->range <<= 1; if (++b->cnt == 8) { b->cnt = 0; b->val |= (b->p < b->e ? *b->p++ : 0); } }
    return r;
}
static int vb_lit(vb_t* b, int n) { int v = 0; while (n-- > 0) v = (v << 1) | vb_bit(b, 128); return v; }
static int vb_sig(vb_t* b, int n) { int v = vb_lit(b, n); return vb_bit(b, 128) ? -v : v; }

#define BPS 32
static const uint8_t v8_zig[16] = { 0, 1, 4, 8, 5, 2, 3, 6, 9, 12, 13, 10, 7, 11, 14, 15 };
static const uint8_t v8_band[17] = { 0, 1, 2, 3, 6, 4, 5, 6, 6, 6, 6, 6, 6, 6, 6, 7, 0 };
static const uint8_t v8_cat3[] = { 173, 148, 140, 0 }, v8_cat4[] = { 176, 155, 140, 135, 0 }, v8_cat5[] = { 180, 157, 141, 134, 130, 0 },
                     v8_cat6[] = { 254, 254, 243, 230, 196, 177, 153, 140, 133, 130, 129, 0 };
static const uint8_t* const v8_cat[4] = { v8_cat3, v8_cat4, v8_cat5, v8_cat6 };
static const int8_t v8_i4tree[18] = { -0, 1, -1, 2, -2, 3, 4, 6, -3, 5, -4, -5, -6, 7, -7, 8, -8, -9 };

typedef struct {
    int mbw, mbh, w, h;
    uint8_t *Y, *U, *V; int ys, uvs;
    uint8_t coef[4][8][3][11];
    int seg_on, seg_map, seg_abs; int8_t seg_q[4], seg_f[4]; uint8_t seg_p[3];
    int ftype, flevel, fsharp, lfdelta; int8_t ref_d[4], mode_d[4];
    int bq, dqy1dc, dqy2dc, dqy2ac, dquvdc, dquvac;
    int q[4][6];            /* y1dc y1ac y2dc y2ac uvdc uvac */
    int skip_on, skip_p;
    struct { uint8_t lim, il, hev, inner; } *fi;
} v8_t;

static inline int v8_clip(int v) { return v < 0 ? 0 : v > 255 ? 255 : v; }
static inline int v8_q(int v, int m) { return v < 0 ? 0 : v > m ? m : v; }

static int v8_koeff(vb_t* b, const uint8_t (*bands)[3][11], int ctx, const int* dq, int n, int16_t* out) {
    const uint8_t* p = bands[v8_band[n]][ctx];
    for (; n < 16; n++) {
        if (!vb_bit(b, p[0])) return n;
        while (!vb_bit(b, p[1])) { p = bands[v8_band[++n]][0]; if (n == 16) return 16; }
        {
            const uint8_t (*pn)[11] = bands[v8_band[n + 1]];
            int v;
            if (!vb_bit(b, p[2])) { v = 1; p = pn[1]; }
            else {
                if (!vb_bit(b, p[3])) { if (!vb_bit(b, p[4])) v = 2; else v = 3 + vb_bit(b, p[5]); }
                else if (!vb_bit(b, p[6])) {
                    if (!vb_bit(b, p[7])) v = 5 + vb_bit(b, 159);
                    else { v = 7 + 2 * vb_bit(b, 165); v += vb_bit(b, 145); }
                } else {
                    int b1 = vb_bit(b, p[8]), b0 = vb_bit(b, p[9 + b1]), cat = 2 * b1 + b0;
                    v = 0; for (const uint8_t* t = v8_cat[cat]; *t; t++) v += v + vb_bit(b, *t);
                    v += 3 + (8 << cat);
                }
                p = pn[2];
            }
            out[v8_zig[n]] = (int16_t)((vb_bit(b, 128) ? -v : v) * dq[n > 0]);
        }
    }
    return 16;
}

#define MUL1(a) ((((a) * 20091) >> 16) + (a))
#define MUL2(a) (((a) * 35468) >> 16)
static void v8_idct(const int16_t* in, uint8_t* dst) {
    int C[16], *tmp = C;
    for (int i = 0; i < 4; i++) {
        int a = in[0] + in[8], b = in[0] - in[8];
        int c = MUL2(in[4]) - MUL1(in[12]), d = MUL1(in[4]) + MUL2(in[12]);
        tmp[0] = a + d; tmp[1] = b + c; tmp[2] = b - c; tmp[3] = a - d; tmp += 4; in++;
    }
    tmp = C;
    for (int i = 0; i < 4; i++) {
        int dc = tmp[0] + 4, a = dc + tmp[8], b = dc - tmp[8];
        int c = MUL2(tmp[4]) - MUL1(tmp[12]), d = MUL1(tmp[4]) + MUL2(tmp[12]);
        dst[0] = (uint8_t)v8_clip(dst[0] + ((a + d) >> 3)); dst[1] = (uint8_t)v8_clip(dst[1] + ((b + c) >> 3));
        dst[2] = (uint8_t)v8_clip(dst[2] + ((b - c) >> 3)); dst[3] = (uint8_t)v8_clip(dst[3] + ((a - d) >> 3));
        tmp++; dst += BPS;
    }
}
static void v8_idct_dc(const int16_t* in, uint8_t* dst) {
    int dc = in[0] + 4;
    for (int y = 0; y < 4; y++) for (int x = 0; x < 4; x++) dst[y * BPS + x] = (uint8_t)v8_clip(dst[y * BPS + x] + (dc >> 3));
}
static void v8_wht(const int16_t* in, int16_t* out) {
    int tmp[16];
    for (int i = 0; i < 4; i++) {
        int a0 = in[0 + i] + in[12 + i], a1 = in[4 + i] + in[8 + i], a2 = in[4 + i] - in[8 + i], a3 = in[0 + i] - in[12 + i];
        tmp[0 + i] = a0 + a1; tmp[8 + i] = a0 - a1; tmp[4 + i] = a3 + a2; tmp[12 + i] = a3 - a2;
    }
    for (int i = 0; i < 4; i++) {
        int dc = tmp[0 + i * 4] + 3, a0 = dc + tmp[3 + i * 4], a1 = tmp[1 + i * 4] + tmp[2 + i * 4], a2 = tmp[1 + i * 4] - tmp[2 + i * 4], a3 = dc - tmp[3 + i * 4];
        out[0] = (int16_t)((a0 + a1) >> 3); out[16] = (int16_t)((a3 + a2) >> 3); out[32] = (int16_t)((a0 - a1) >> 3); out[48] = (int16_t)((a3 - a2) >> 3);
        out += 64;
    }
}

#define AVG3(a, b, c) ((uint8_t)(((a) + 2 * (b) + (c) + 2) >> 2))
#define AVG2(a, b) ((uint8_t)(((a) + (b) + 1) >> 1))
#define DST(x, y) dst[(x) + (y) * BPS]
static void v8_tm(uint8_t* dst, int sz) {
    const uint8_t* top = dst - BPS; int tl = top[-1];
    for (int y = 0; y < sz; y++) { int l = dst[y * BPS - 1] - tl; for (int x = 0; x < sz; x++) dst[y * BPS + x] = (uint8_t)v8_clip(top[x] + l); }
}
static void v8_pred4(uint8_t* dst, int m) {
    const uint8_t* top = dst - BPS;
    int I = dst[-1], J = dst[-1 + BPS], K = dst[-1 + 2 * BPS], L = dst[-1 + 3 * BPS], X = top[-1];
    int A = top[0], B = top[1], C = top[2], D = top[3], E = top[4], F = top[5], G = top[6], H = top[7];
    switch (m) {
    case 0: { int dc = 4; for (int i = 0; i < 4; i++) dc += top[i] + dst[-1 + i * BPS]; dc >>= 3; for (int y = 0; y < 4; y++) for (int x = 0; x < 4; x++) DST(x, y) = (uint8_t)dc; break; }
    case 1: v8_tm(dst, 4); break;
    case 2: { uint8_t v[4] = { AVG3(X, A, B), AVG3(A, B, C), AVG3(B, C, D), AVG3(C, D, E) }; for (int y = 0; y < 4; y++) for (int x = 0; x < 4; x++) DST(x, y) = v[x]; break; }
    case 3: { uint8_t v[4] = { AVG3(X, I, J), AVG3(I, J, K), AVG3(J, K, L), AVG3(K, L, L) }; for (int y = 0; y < 4; y++) for (int x = 0; x < 4; x++) DST(x, y) = v[y]; break; }
    case 4:
        DST(0, 3) = AVG3(J, K, L); DST(1, 3) = DST(0, 2) = AVG3(I, J, K); DST(2, 3) = DST(1, 2) = DST(0, 1) = AVG3(X, I, J);
        DST(3, 3) = DST(2, 2) = DST(1, 1) = DST(0, 0) = AVG3(A, X, I); DST(3, 2) = DST(2, 1) = DST(1, 0) = AVG3(B, A, X);
        DST(3, 1) = DST(2, 0) = AVG3(C, B, A); DST(3, 0) = AVG3(D, C, B); break;
    case 5:
        DST(0, 0) = DST(1, 2) = AVG2(X, A); DST(1, 0) = DST(2, 2) = AVG2(A, B); DST(2, 0) = DST(3, 2) = AVG2(B, C); DST(3, 0) = AVG2(C, D);
        DST(0, 3) = AVG3(K, J, I); DST(0, 2) = AVG3(J, I, X); DST(0, 1) = DST(1, 3) = AVG3(I, X, A); DST(1, 1) = DST(2, 3) = AVG3(X, A, B);
        DST(2, 1) = DST(3, 3) = AVG3(A, B, C); DST(3, 1) = AVG3(B, C, D); break;
    case 6:
        DST(0, 0) = AVG3(A, B, C); DST(1, 0) = DST(0, 1) = AVG3(B, C, D); DST(2, 0) = DST(1, 1) = DST(0, 2) = AVG3(C, D, E);
        DST(3, 0) = DST(2, 1) = DST(1, 2) = DST(0, 3) = AVG3(D, E, F); DST(3, 1) = DST(2, 2) = DST(1, 3) = AVG3(E, F, G);
        DST(3, 2) = DST(2, 3) = AVG3(F, G, H); DST(3, 3) = AVG3(G, H, H); break;
    case 7:
        DST(0, 0) = AVG2(A, B); DST(1, 0) = DST(0, 2) = AVG2(B, C); DST(2, 0) = DST(1, 2) = AVG2(C, D); DST(3, 0) = DST(2, 2) = AVG2(D, E);
        DST(0, 1) = AVG3(A, B, C); DST(1, 1) = DST(0, 3) = AVG3(B, C, D); DST(2, 1) = DST(1, 3) = AVG3(C, D, E); DST(3, 1) = DST(2, 3) = AVG3(D, E, F);
        DST(3, 2) = AVG3(E, F, G); DST(3, 3) = AVG3(F, G, H); break;
    case 8:
        DST(0, 0) = DST(2, 1) = AVG2(I, X); DST(0, 1) = DST(2, 2) = AVG2(J, I); DST(0, 2) = DST(2, 3) = AVG2(K, J); DST(0, 3) = AVG2(L, K);
        DST(3, 0) = AVG3(A, B, C); DST(2, 0) = AVG3(X, A, B); DST(1, 0) = DST(3, 1) = AVG3(I, X, A); DST(1, 1) = DST(3, 2) = AVG3(J, I, X);
        DST(1, 2) = DST(3, 3) = AVG3(K, J, I); DST(1, 3) = AVG3(L, K, J); break;
    default:
        DST(0, 0) = AVG2(I, J); DST(2, 0) = DST(0, 1) = AVG2(J, K); DST(2, 1) = DST(0, 2) = AVG2(K, L);
        DST(1, 0) = AVG3(I, J, K); DST(3, 0) = DST(1, 1) = AVG3(J, K, L); DST(3, 1) = DST(1, 2) = AVG3(K, L, L);
        DST(3, 2) = DST(2, 2) = DST(0, 3) = DST(1, 3) = DST(2, 3) = DST(3, 3) = (uint8_t)L; break;
    }
}
#undef DST
/* 16x16 bzw. 8x8: modus 0 DC, 1 TM, 2 V, 3 H; dc_art: 0 beide Raender, 1 ohne oben, 2 ohne links, 3 keine */
static void v8_pred_gross(uint8_t* dst, int sz, int m, int dc_art) {
    const uint8_t* top = dst - BPS;
    if (m == 1) { v8_tm(dst, sz); return; }
    if (m == 2) { for (int y = 0; y < sz; y++) for (int x = 0; x < sz; x++) dst[y * BPS + x] = top[x]; return; }
    if (m == 3) { for (int y = 0; y < sz; y++) for (int x = 0; x < sz; x++) dst[y * BPS + x] = dst[y * BPS - 1]; return; }
    int dc = 0, sh = sz == 16 ? 3 : 2, n = 0;
    if (dc_art == 0) { for (int i = 0; i < sz; i++) dc += top[i] + dst[i * BPS - 1]; dc += sz; dc >>= (sz == 16 ? 5 : 4); }
    else if (dc_art == 1) { for (int i = 0; i < sz; i++) dc += dst[i * BPS - 1]; dc += sz >> 1; dc >>= sh + 1; }
    else if (dc_art == 2) { for (int i = 0; i < sz; i++) dc += top[i]; dc += sz >> 1; dc >>= sh + 1; }
    else dc = 0x80;
    (void)n;
    for (int y = 0; y < sz; y++) for (int x = 0; x < sz; x++) dst[y * BPS + x] = (uint8_t)dc;
}

/* ── Schleifenfilter ── */
static inline int v8_s1(int v) { return v < -128 ? -128 : v > 127 ? 127 : v; }
static inline int v8_s2(int v) { return v < -16 ? -16 : v > 15 ? 15 : v; }
static inline int v8_ab(int v) { return v < 0 ? -v : v; }
static inline void f2(uint8_t* p, int s) {
    int p1 = p[-2 * s], p0 = p[-s], q0 = p[0], q1 = p[s];
    int a = 3 * (q0 - p0) + v8_s1(p1 - q1), a1 = v8_s2((a + 4) >> 3), a2 = v8_s2((a + 3) >> 3);
    p[-s] = (uint8_t)v8_clip(p0 + a2); p[0] = (uint8_t)v8_clip(q0 - a1);
}
static inline void f4(uint8_t* p, int s) {
    int p1 = p[-2 * s], p0 = p[-s], q0 = p[0], q1 = p[s];
    int a = 3 * (q0 - p0), a1 = v8_s2((a + 4) >> 3), a2 = v8_s2((a + 3) >> 3), a3 = (a1 + 1) >> 1;
    p[-2 * s] = (uint8_t)v8_clip(p1 + a3); p[-s] = (uint8_t)v8_clip(p0 + a2); p[0] = (uint8_t)v8_clip(q0 - a1); p[s] = (uint8_t)v8_clip(q1 - a3);
}
static inline void f6(uint8_t* p, int s) {
    int p2 = p[-3 * s], p1 = p[-2 * s], p0 = p[-s], q0 = p[0], q1 = p[s], q2 = p[2 * s];
    int a = v8_s1(3 * (q0 - p0) + v8_s1(p1 - q1)), a1 = (27 * a + 63) >> 7, a2 = (18 * a + 63) >> 7, a3 = (9 * a + 63) >> 7;
    p[-3 * s] = (uint8_t)v8_clip(p2 + a3); p[-2 * s] = (uint8_t)v8_clip(p1 + a2); p[-s] = (uint8_t)v8_clip(p0 + a1);
    p[0] = (uint8_t)v8_clip(q0 - a1); p[s] = (uint8_t)v8_clip(q1 - a2); p[2 * s] = (uint8_t)v8_clip(q2 - a3);
}
static inline int hev(const uint8_t* p, int s, int t) { return v8_ab(p[-2 * s] - p[-s]) > t || v8_ab(p[s] - p[0]) > t; }
static inline int nf(const uint8_t* p, int s, int t) { return 4 * v8_ab(p[-s] - p[0]) + v8_ab(p[-2 * s] - p[s]) <= t; }
static inline int nf2(const uint8_t* p, int s, int t, int it) {
    int p3 = p[-4 * s], p2 = p[-3 * s], p1 = p[-2 * s], p0 = p[-s], q0 = p[0], q1 = p[s], q2 = p[2 * s], q3 = p[3 * s];
    if (4 * v8_ab(p0 - q0) + v8_ab(p1 - q1) > t) return 0;
    return v8_ab(p3 - p2) <= it && v8_ab(p2 - p1) <= it && v8_ab(p1 - p0) <= it && v8_ab(q3 - q2) <= it && v8_ab(q2 - q1) <= it && v8_ab(q1 - q0) <= it;
}
static void simple_f(uint8_t* p, int hs, int vs, int thresh) {
    int t2 = 2 * thresh + 1;
    for (int i = 0; i < 16; i++) if (nf(p + i * vs, hs, t2)) f2(p + i * vs, hs);
}
static void loop26(uint8_t* p, int hs, int vs, int size, int thresh, int ith, int ht) {
    int t2 = 2 * thresh + 1;
    while (size-- > 0) { if (nf2(p, hs, t2, ith)) { if (hev(p, hs, ht)) f2(p, hs); else f6(p, hs); } p += vs; }
}
static void loop24(uint8_t* p, int hs, int vs, int size, int thresh, int ith, int ht) {
    int t2 = 2 * thresh + 1;
    while (size-- > 0) { if (nf2(p, hs, t2, ith)) { if (hev(p, hs, ht)) f2(p, hs); else f4(p, hs); } p += vs; }
}
static void v8_filtern(v8_t* V) {
    for (int my = 0; my < V->mbh; my++) for (int mx = 0; mx < V->mbw; mx++) {
        int lim = V->fi[my * V->mbw + mx].lim; if (!lim) continue;
        int il = V->fi[my * V->mbw + mx].il, ht = V->fi[my * V->mbw + mx].hev, in = V->fi[my * V->mbw + mx].inner;
        uint8_t* y = V->Y + (size_t)my * 16 * V->ys + mx * 16; int ys = V->ys;
        uint8_t* u = V->U + (size_t)my * 8 * V->uvs + mx * 8; uint8_t* v = V->V + (size_t)my * 8 * V->uvs + mx * 8; int us = V->uvs;
        if (V->ftype == 1) {
            if (mx > 0) simple_f(y, 1, ys, lim + 4);
            if (in) for (int k = 1; k < 4; k++) simple_f(y + 4 * k, 1, ys, lim);
            if (my > 0) simple_f(y, ys, 1, lim + 4);
            if (in) for (int k = 1; k < 4; k++) simple_f(y + 4 * k * ys, ys, 1, lim);
        } else {
            if (mx > 0) { loop26(y, 1, ys, 16, lim + 4, il, ht); loop26(u, 1, us, 8, lim + 4, il, ht); loop26(v, 1, us, 8, lim + 4, il, ht); }
            if (in) { for (int k = 1; k < 4; k++) loop24(y + 4 * k, 1, ys, 16, lim, il, ht); loop24(u + 4, 1, us, 8, lim, il, ht); loop24(v + 4, 1, us, 8, lim, il, ht); }
            if (my > 0) { loop26(y, ys, 1, 16, lim + 4, il, ht); loop26(u, us, 1, 8, lim + 4, il, ht); loop26(v, us, 1, 8, lim + 4, il, ht); }
            if (in) { for (int k = 1; k < 4; k++) loop24(y + 4 * k * ys, ys, 1, 16, lim, il, ht); loop24(u + 4 * us, us, 1, 8, lim, il, ht); loop24(v + 4 * us, us, 1, 8, lim, il, ht); }
        }
    }
}

static void v8_frei(v8_t* V) { if (!V) return; if (V->Y) W_FREE(V->Y); if (V->U) W_FREE(V->U); if (V->V) W_FREE(V->V); if (V->fi) W_FREE(V->fi); W_FREE(V); }

/* VP8-Datenstrom -> YUV 4:2:0 (V->Y/U/V, Breite/Hoehe V->w/h). 0 = Fehler */
static v8_t* v8_dekodieren(const uint8_t* d, uint32_t n) {
    if (n < 10) return 0;
    uint32_t tag = d[0] | (d[1] << 8) | (d[2] << 16);
    if (tag & 1) return 0;                                   /* nur Schluesselbilder */
    if (((tag >> 1) & 7) > 3) return 0;
    uint32_t p1 = tag >> 5;
    if (d[3] != 0x9d || d[4] != 0x01 || d[5] != 0x2a) return 0;
    int w = (d[6] | (d[7] << 8)) & 0x3fff, h = (d[8] | (d[9] << 8)) & 0x3fff;
    if (!w || !h || (int64_t)w * h > 64 * 1024 * 1024) return 0;
    if (10 + p1 > n) return 0;
    v8_t* V = (v8_t*)W_ALLOC(sizeof *V); if (!V) return 0;
    V->w = w; V->h = h; V->mbw = (w + 15) >> 4; V->mbh = (h + 15) >> 4; V->ys = V->mbw * 16; V->uvs = V->mbw * 8;
    V->Y = (uint8_t*)W_ALLOC((size_t)V->ys * V->mbh * 16); V->U = (uint8_t*)W_ALLOC((size_t)V->uvs * V->mbh * 8); V->V = (uint8_t*)W_ALLOC((size_t)V->uvs * V->mbh * 8);
    V->fi = (typeof(V->fi))W_ALLOC((size_t)V->mbw * V->mbh * 4);
    if (!V->Y || !V->U || !V->V || !V->fi) { v8_frei(V); return 0; }
    vb_t br; vb_init(&br, d + 10, p1);
    vb_lit(&br, 1); vb_lit(&br, 1);                          /* Farbraum, Clamping */
    V->seg_on = vb_lit(&br, 1);
    if (V->seg_on) {
        V->seg_map = vb_lit(&br, 1);
        if (vb_lit(&br, 1)) {
            V->seg_abs = vb_lit(&br, 1);
            for (int s = 0; s < 4; s++) V->seg_q[s] = (int8_t)(vb_lit(&br, 1) ? vb_sig(&br, 7) : 0);
            for (int s = 0; s < 4; s++) V->seg_f[s] = (int8_t)(vb_lit(&br, 1) ? vb_sig(&br, 6) : 0);
        }
        if (V->seg_map) for (int s = 0; s < 3; s++) V->seg_p[s] = (uint8_t)(vb_lit(&br, 1) ? vb_lit(&br, 8) : 255);
    }
    V->ftype = vb_lit(&br, 1) ? 1 : 2; V->flevel = vb_lit(&br, 6); V->fsharp = vb_lit(&br, 3);
    V->lfdelta = vb_lit(&br, 1);
    if (V->lfdelta && vb_lit(&br, 1)) {
        for (int i = 0; i < 4; i++) if (vb_lit(&br, 1)) V->ref_d[i] = (int8_t)vb_sig(&br, 6);
        for (int i = 0; i < 4; i++) if (vb_lit(&br, 1)) V->mode_d[i] = (int8_t)vb_sig(&br, 6);
    }
    if (V->flevel == 0) V->ftype = 0;
    /* Partitionen */
    int np = 1 << vb_lit(&br, 2);
    const uint8_t* pp = d + 10 + p1; uint32_t left = n - 10 - p1;
    if (left < (uint32_t)(3 * (np - 1))) { v8_frei(V); return 0; }
    const uint8_t* sz = pp; pp += 3 * (np - 1); left -= 3 * (np - 1);
    vb_t tb[8];
    for (int i = 0; i < np; i++) {
        uint32_t s = left;
        if (i < np - 1) { s = sz[3 * i] | (sz[3 * i + 1] << 8) | (sz[3 * i + 2] << 16); if (s > left) s = left; }
        vb_init(&tb[i], pp, s); pp += s; left -= s;
    }
    /* Quantisierer */
    V->bq = vb_lit(&br, 7);
    V->dqy1dc = vb_lit(&br, 1) ? vb_sig(&br, 4) : 0; V->dqy2dc = vb_lit(&br, 1) ? vb_sig(&br, 4) : 0; V->dqy2ac = vb_lit(&br, 1) ? vb_sig(&br, 4) : 0;
    V->dquvdc = vb_lit(&br, 1) ? vb_sig(&br, 4) : 0; V->dquvac = vb_lit(&br, 1) ? vb_sig(&br, 4) : 0;
    for (int s = 0; s < 4; s++) {
        int q = V->bq;
        if (V->seg_on) { q = V->seg_q[s]; if (!V->seg_abs) q += V->bq; }
        V->q[s][0] = wp_dc[v8_q(q + V->dqy1dc, 127)]; V->q[s][1] = wp_ac[v8_q(q, 127)];
        V->q[s][2] = wp_dc[v8_q(q + V->dqy2dc, 127)] * 2; V->q[s][3] = (wp_ac[v8_q(q + V->dqy2ac, 127)] * 101581) >> 16; if (V->q[s][3] < 8) V->q[s][3] = 8;
        V->q[s][4] = wp_dc[v8_q(q + V->dquvdc, 117)]; V->q[s][5] = wp_ac[v8_q(q + V->dquvac, 127)];
    }
    vb_lit(&br, 1);                                          /* refresh_entropy_probs */
    for (int t = 0, k = 0; t < 4; t++) for (int b = 0; b < 8; b++) for (int c = 0; c < 3; c++) for (int p = 0; p < 11; p++, k++)
        V->coef[t][b][c][p] = vb_bit(&br, wp_upd[k]) ? (uint8_t)vb_lit(&br, 8) : wp_coef0[k];
    V->skip_on = vb_lit(&br, 1); V->skip_p = V->skip_on ? vb_lit(&br, 8) : 0;
    /* Filterstaerken je Segment/Modus */
    uint8_t fl[4][2], fi_[4][2], fh[4][2];
    for (int s = 0; s < 4; s++) for (int i4 = 0; i4 < 2; i4++) {
        int base = V->flevel;
        if (V->seg_on) { base = V->seg_f[s]; if (!V->seg_abs) base += V->flevel; }
        int lv = base;
        if (V->lfdelta) { lv += V->ref_d[0]; if (i4) lv += V->mode_d[0]; }
        lv = lv < 0 ? 0 : lv > 63 ? 63 : lv;
        if (lv > 0) {
            int il = lv;
            if (V->fsharp > 0) { il >>= V->fsharp > 4 ? 2 : 1; if (il > 9 - V->fsharp) il = 9 - V->fsharp; }
            if (il < 1) il = 1;
            fi_[s][i4] = (uint8_t)il; fl[s][i4] = (uint8_t)(2 * lv + il); fh[s][i4] = (uint8_t)(lv >= 40 ? 2 : lv >= 15 ? 1 : 0);
        } else { fl[s][i4] = 0; fi_[s][i4] = 0; fh[s][i4] = 0; }
    }

    /* Makrobloecke */
    int mbw = V->mbw;
    uint8_t* topm = (uint8_t*)W_ALLOC((size_t)mbw * 4);                  /* i4-Modi der Zeile oben */
    uint8_t* tnz = (uint8_t*)W_ALLOC((size_t)mbw * 9);                   /* 4 Y, 2 U, 2 V, 1 DC je Spalte */
    if (!topm || !tnz) { if (topm) W_FREE(topm); if (tnz) W_FREE(tnz); v8_frei(V); return 0; }
    uint8_t Yb[BPS * 17 + 16], Ub[BPS * 9 + 16], Vb[BPS * 9 + 16];
    for (int my = 0; my < V->mbh; my++) {
        W_TICK();
        uint8_t lnz[9]; memset(lnz, 0, sizeof lnz);
        uint8_t leftm[4]; memset(leftm, 0, sizeof leftm);
        vb_t* tr = &tb[my & (np - 1)];
        for (int mx = 0; mx < mbw; mx++) {
            int seg = 0;
            if (V->seg_on && V->seg_map) seg = !vb_bit(&br, V->seg_p[0]) ? vb_bit(&br, V->seg_p[1]) : vb_bit(&br, V->seg_p[2]) + 2;
            int skip = V->skip_on ? vb_bit(&br, V->skip_p) : 0;
            int i4 = !vb_bit(&br, 145), ymode = 0; uint8_t m4[16]; uint8_t* tm = topm + mx * 4;
            if (!i4) {
                ymode = vb_bit(&br, 156) ? (vb_bit(&br, 128) ? 1 : 3) : (vb_bit(&br, 163) ? 2 : 0);
                memset(tm, ymode, 4); memset(leftm, ymode, 4);
            } else {
                for (int y = 0; y < 4; y++) {
                    int ym = leftm[y];
                    for (int x = 0; x < 4; x++) {
                        const uint8_t* pr = &wp_bmode[(tm[x] * 10 + ym) * 9];
                        int i = v8_i4tree[vb_bit(&br, pr[0])];
                        while (i > 0) i = v8_i4tree[2 * i + vb_bit(&br, pr[i])];
                        ym = -i; tm[x] = (uint8_t)ym; m4[y * 4 + x] = (uint8_t)ym;
                    }
                    leftm[y] = (uint8_t)ym;
                }
            }
            int uvmode = !vb_bit(&br, 142) ? 0 : !vb_bit(&br, 114) ? 2 : vb_bit(&br, 183) ? 1 : 3;
            /* Restkoeffizienten */
            int16_t co[24 * 16]; memset(co, 0, sizeof co);
            int nzy[16] = { 0 }, nzuv[8] = { 0 }; int has = 0;
            uint8_t* tn = tnz + mx * 9;
            if (!skip) {
                const int* dq = V->q[seg]; int first;
                const uint8_t (*ac)[3][11];
                if (!i4) {
                    int16_t dc[16]; memset(dc, 0, sizeof dc);
                    int ctx = tn[8] + lnz[8];
                    int dqy2[2] = { dq[2], dq[3] };
                    int nz = v8_koeff(tr, V->coef[1], ctx, dqy2, 0, dc);
                    tn[8] = lnz[8] = nz > 0;
                    if (nz > 1) v8_wht(dc, co); else { int dc0 = (dc[0] + 3) >> 3; for (int i = 0; i < 16; i++) co[i * 16] = (int16_t)dc0; }
                    first = 1; ac = V->coef[0];
                } else { first = 0; ac = V->coef[3]; }
                int dqy1[2] = { dq[0], dq[1] };
                for (int y = 0; y < 4; y++) for (int x = 0; x < 4; x++) {
                    int ctx = lnz[y] + tn[x];
                    int nz = v8_koeff(tr, ac, ctx, dqy1, first, co + (y * 4 + x) * 16);
                    lnz[y] = tn[x] = nz > first; nzy[y * 4 + x] = nz;
                    if (nz > 1 || co[(y * 4 + x) * 16] != 0) has = 1;
                }
                int dquv[2] = { dq[4], dq[5] };
                for (int ch = 0; ch < 2; ch++) for (int y = 0; y < 2; y++) for (int x = 0; x < 2; x++) {
                    int ti = 4 + ch * 2 + x, li = 4 + ch * 2 + y;
                    int ctx = lnz[li] + tn[ti];
                    int16_t* o = co + (16 + ch * 4 + y * 2 + x) * 16;
                    int nz = v8_koeff(tr, V->coef[2], ctx, dquv, 0, o);
                    lnz[li] = tn[ti] = nz > 0; nzuv[ch * 4 + y * 2 + x] = nz;
                    if (nz > 1 || o[0] != 0) has = 1;
                }
            } else {
                memset(tn, 0, 8); memset(lnz, 0, 8);
                if (!i4) { tn[8] = 0; lnz[8] = 0; }
            }
            V->fi[my * mbw + mx].lim = fl[seg][i4]; V->fi[my * mbw + mx].il = fi_[seg][i4]; V->fi[my * mbw + mx].hev = fh[seg][i4];
            V->fi[my * mbw + mx].inner = (uint8_t)(i4 || (!skip && has));
            if (V->skip_on && skip) V->fi[my * mbw + mx].inner = (uint8_t)i4;
            else V->fi[my * mbw + mx].inner = (uint8_t)(i4 || has);
            /* Vorhersage + Rekonstruktion im Arbeitspuffer */
            uint8_t* yd = Yb + BPS + 8; uint8_t* ud = Ub + BPS + 8; uint8_t* vd = Vb + BPS + 8;
            int ys = V->ys, us = V->uvs;
            for (int j = 0; j < 16; j++) yd[j * BPS - 1] = mx ? V->Y[(size_t)(my * 16 + j) * ys + mx * 16 - 1] : 129;
            for (int j = 0; j < 8; j++) { ud[j * BPS - 1] = mx ? V->U[(size_t)(my * 8 + j) * us + mx * 8 - 1] : 129; vd[j * BPS - 1] = mx ? V->V[(size_t)(my * 8 + j) * us + mx * 8 - 1] : 129; }
            if (my) {
                memcpy(yd - BPS, V->Y + (size_t)(my * 16 - 1) * ys + mx * 16, 16);
                memcpy(ud - BPS, V->U + (size_t)(my * 8 - 1) * us + mx * 8, 8); memcpy(vd - BPS, V->V + (size_t)(my * 8 - 1) * us + mx * 8, 8);
                yd[-BPS - 1] = ud[-BPS - 1] = vd[-BPS - 1] = mx ? 0 : 129;
                if (mx) { yd[-BPS - 1] = V->Y[(size_t)(my * 16 - 1) * ys + mx * 16 - 1]; ud[-BPS - 1] = V->U[(size_t)(my * 8 - 1) * us + mx * 8 - 1]; vd[-BPS - 1] = V->V[(size_t)(my * 8 - 1) * us + mx * 8 - 1]; }
            } else {
                memset(yd - BPS - 1, 127, 16 + 4 + 1); memset(ud - BPS - 1, 127, 8 + 1); memset(vd - BPS - 1, 127, 8 + 1);
            }
            int dcart = mx ? (my ? 0 : 1) : (my ? 2 : 3);
            if (!i4) {
                v8_pred_gross(yd, 16, ymode, dcart);
                for (int b = 0; b < 16; b++) {
                    uint8_t* bd = yd + (b >> 2) * 4 * BPS + (b & 3) * 4; const int16_t* c = co + b * 16;
                    if (nzy[b] > 1) v8_idct(c, bd); else if (c[0]) v8_idct_dc(c, bd);
                }
            } else {
                uint8_t* tr_ = yd - BPS + 16;
                if (my) { if (mx >= mbw - 1) memset(tr_, V->Y[(size_t)(my * 16 - 1) * ys + mx * 16 + 15], 4); else memcpy(tr_, V->Y + (size_t)(my * 16 - 1) * ys + (mx + 1) * 16, 4); }
                memcpy(tr_ + 4 * BPS, tr_, 4); memcpy(tr_ + 8 * BPS, tr_, 4); memcpy(tr_ + 12 * BPS, tr_, 4);
                for (int b = 0; b < 16; b++) {
                    uint8_t* bd = yd + (b >> 2) * 4 * BPS + (b & 3) * 4; const int16_t* c = co + b * 16;
                    v8_pred4(bd, m4[b]);
                    if (nzy[b] > 1) v8_idct(c, bd); else if (c[0]) v8_idct_dc(c, bd);
                }
            }
            v8_pred_gross(ud, 8, uvmode, dcart); v8_pred_gross(vd, 8, uvmode, dcart);
            for (int ch = 0; ch < 2; ch++) for (int b = 0; b < 4; b++) {
                uint8_t* bd = (ch ? vd : ud) + (b >> 1) * 4 * BPS + (b & 1) * 4; const int16_t* c = co + (16 + ch * 4 + b) * 16;
                if (nzuv[ch * 4 + b] > 1) v8_idct(c, bd); else if (c[0]) v8_idct_dc(c, bd);
            }
            for (int j = 0; j < 16; j++) memcpy(V->Y + (size_t)(my * 16 + j) * ys + mx * 16, yd + j * BPS, 16);
            for (int j = 0; j < 8; j++) { memcpy(V->U + (size_t)(my * 8 + j) * us + mx * 8, ud + j * BPS, 8); memcpy(V->V + (size_t)(my * 8 + j) * us + mx * 8, vd + j * BPS, 8); }
        }
    }
    W_FREE(topm); W_FREE(tnz);
    if (V->ftype) v8_filtern(V);
    return V;
}

/* ── YUV -> ARGB mit "fancy" Hochrechnung der Farbebenen (wie libwebp) ── */
static inline int v8_mh(int v, int c) { return (v * c) >> 8; }
static inline int v8_c8(int v) { return ((v & ~((256 << 6) - 1)) == 0) ? (v >> 6) : (v < 0) ? 0 : 255; }
static inline uint32_t v8_rgb(int y, int u, int v) {
    int r = v8_c8(v8_mh(y, 19077) + v8_mh(v, 26149) - 14234);
    int g = v8_c8(v8_mh(y, 19077) - v8_mh(u, 6419) - v8_mh(v, 13320) + 8708);
    int b = v8_c8(v8_mh(y, 19077) + v8_mh(u, 33050) - 17685);
    return 0xff000000u | ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
}
static void v8_zeile(const uint8_t* y, const uint8_t* tu, const uint8_t* tv, const uint8_t* cu, const uint8_t* cv, uint32_t* dst, int len) {
    int last = (len - 1) >> 1;
    uint32_t tl = tu[0] | ((uint32_t)tv[0] << 16), l = cu[0] | ((uint32_t)cv[0] << 16);
    { uint32_t uv0 = (3 * tl + l + 0x00020002u) >> 2; dst[0] = v8_rgb(y[0], uv0 & 0xff, uv0 >> 16); }
    for (int x = 1; x <= last; x++) {
        uint32_t t = tu[x] | ((uint32_t)tv[x] << 16), uv = cu[x] | ((uint32_t)cv[x] << 16);
        uint32_t avg = tl + t + l + uv + 0x00080008u, d12 = (avg + 2 * (t + l)) >> 3, d03 = (avg + 2 * (tl + uv)) >> 3;
        uint32_t uv0 = (d12 + tl) >> 1, uv1 = (d03 + t) >> 1;
        dst[2 * x - 1] = v8_rgb(y[2 * x - 1], uv0 & 0xff, uv0 >> 16);
        dst[2 * x] = v8_rgb(y[2 * x], uv1 & 0xff, uv1 >> 16);
        tl = t; l = uv;
    }
    if (!(len & 1)) { uint32_t uv0 = (3 * tl + l + 0x00020002u) >> 2; dst[len - 1] = v8_rgb(y[len - 1], uv0 & 0xff, uv0 >> 16); }
}
static void v8_nach_argb(const v8_t* V, uint32_t* out) {
    int w = V->w, h = V->h, cr = (h + 1) >> 1;
    for (int y = 0; y < h; y++) {
        int cn, cf;
        if (y & 1) { cn = y >> 1; cf = cn + 1; if (cf >= cr) cf = cn; } else { cn = y >> 1; cf = cn - 1; if (cf < 0) cf = cn; }
        v8_zeile(V->Y + (size_t)y * V->ys, V->U + (size_t)cn * V->uvs, V->V + (size_t)cn * V->uvs, V->U + (size_t)cf * V->uvs, V->V + (size_t)cf * V->uvs, out + (size_t)y * w, w);
    }
}
