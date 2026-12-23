/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "mpa.h"
#include "mpa_tab.h"
#include <string.h>
#ifdef AUDIODEC_HOST
#include <stdlib.h>
#include <math.h>
#ifdef MPA_DEBUG
#include <stdio.h>
#endif
#define MA(n) malloc(n)
#define MF(p) free(p)
#else
#include "heap.h"
#define MA(n) kmalloc(n)
#define MF(p) kfree(p)
double sin(double); double cos(double); double cbrt(double);
#endif

#define PI 3.14159265358979323846

/* ---- Tabellen, einmal berechnet ---- */
static float g_pow43[8208];
static float g_cos36[36][18], g_cos12[12][6], g_win36[4][36], g_win12[12];
static float g_synN[64][32], g_D[512], g_aa_cs[8], g_aa_ca[8];
static float g_ikl[7], g_ikr[7];
static volatile int g_init;
static void tab_init(void) {
    if (g_init) return;
    for (int i = 1; i < 8208; i++) g_pow43[i] = (float)((double)i * cbrt((double)i));
    for (int n = 0; n < 36; n++) for (int k = 0; k < 18; k++) g_cos36[n][k] = (float)cos(PI / 72.0 * (2 * n + 19) * (2 * k + 1));
    for (int n = 0; n < 12; n++) for (int k = 0; k < 6; k++) g_cos12[n][k] = (float)cos(PI / 24.0 * (2 * n + 7) * (2 * k + 1));
    for (int n = 0; n < 36; n++) {
        g_win36[0][n] = (float)sin(PI / 36.0 * (n + 0.5));
        g_win36[1][n] = n < 18 ? g_win36[0][n] : n < 24 ? 1.0f : n < 30 ? (float)sin(PI / 12.0 * (n - 18 + 0.5)) : 0.0f;
        g_win36[3][n] = n < 6 ? 0.0f : n < 12 ? (float)sin(PI / 12.0 * (n - 6 + 0.5)) : n < 18 ? 1.0f : g_win36[0][n];
        g_win36[2][n] = 0;
    }
    for (int n = 0; n < 12; n++) g_win12[n] = (float)sin(PI / 12.0 * (n + 0.5));
    for (int i = 0; i < 64; i++) for (int k = 0; k < 32; k++) g_synN[i][k] = (float)cos((16 + i) * (2 * k + 1) * PI / 64.0);
    for (int i = 0; i < 512; i++) { int j = i <= 256 ? i : 512 - i; float v = mpa_enfenster[j] / 65536.0f; g_D[i] = (i >> 6) & 1 ? -v : v; }
    static const double ci[8] = { -0.6, -0.535, -0.33, -0.185, -0.095, -0.041, -0.0142, -0.0037 };
    for (int i = 0; i < 8; i++) { double s = __builtin_sqrt(1.0 + ci[i] * ci[i]); g_aa_cs[i] = (float)(1.0 / s); g_aa_ca[i] = (float)(ci[i] / s); }
    for (int p = 0; p < 7; p++) { double a = p * PI / 12.0, s = sin(a), c = cos(a); g_ikl[p] = (float)(s / (s + c)); g_ikr[p] = (float)(c / (s + c)); }
    g_init = 1;
}
static float pow2q(int q) {                /* 2^(q/4) */
    static const float f4[4] = { 1.0f, 1.18920711500272f, 1.41421356237310f, 1.68179283050743f };
    int e = q >> 2, r = q & 3; if (e < -126) return 0; if (e > 120) e = 120;
    union { uint32_t u; float f; } v; v.u = (uint32_t)(e + 127) << 23; return f4[r] * v.f;
}

/* ---- Bitleser ---- */
struct br { const uint8_t* d; uint32_t pos, ende; };       /* Positionen in Bits */
static uint32_t bits(struct br* b, int n) {
    uint32_t v = 0;
    while (n > 0) {
        uint32_t by = b->pos >> 3; int frei = 8 - (int)(b->pos & 7), t = n < frei ? n : frei;
        uint32_t x = by * 8 < b->ende ? b->d[by] : 0;
        v = (v << t) | ((x >> (frei - t)) & ((1u << t) - 1)); b->pos += (uint32_t)t; n -= t;
    }
    return v;
}
static int bit1(struct br* b) {
    uint32_t by = b->pos >> 3; int r = by * 8 < b->ende ? (b->d[by] >> (7 - (b->pos & 7))) & 1 : 0; b->pos++; return r;
}
static int huff(struct br* b, int wurzel) {                /* Baum ablaufen, liefert Blattwert */
    int n = wurzel;
    do { n = mpa_ht[n][bit1(b)]; } while (n >= 0 && b->pos <= b->ende + 64);
    return n < 0 ? -(n + 1) : 0;
}

/* ---- Zustand ---- */
struct gi {
    int p23, big, gg, sfc, ws, bt, mixed, ts[3], rc0, rc1, sbg[3], pre, sscale, c1t;
    const uint8_t* sfb; int nl, ns;
    uint8_t sf[40], smax[40];
};
struct mpa {
    float ov[2][32][18], V[2][1024];
    uint8_t resv[512]; int resv_n;
    uint8_t hauptd[512 + 2048 + 16];
    int is[576]; float xr[2][576];
    struct gi g[2][2];
    int16_t pcm[1152 * 2];
};

static const uint8_t k_pretab[21] = { 0,0,0,0,0,0,0,0,0,0,0,1,1,1,1,2,2,3,3,3,2 };

/* Skalenfaktoren (Teil 2) lesen */
static void sf_lesen(struct br* b, struct gi* g, int lsf, int ist, int gr, const uint8_t* sf_alt, const int* scfsi) {
    memset(g->sf, 0, sizeof g->sf); memset(g->smax, 0, sizeof g->smax);
    if (lsf) g->pre = 0;
    if (!lsf) {
        static const uint8_t sl1[16] = { 0,0,0,0,3,1,1,1,2,2,2,3,3,3,4,4 }, sl2[16] = { 0,1,2,3,0,1,2,3,1,2,3,1,2,3,2,3 };
        int s1 = sl1[g->sfc], s2 = sl2[g->sfc];
        if (g->ns == 0) {
            static const uint8_t gb[5] = { 0, 6, 11, 16, 21 };
            for (int grp = 0; grp < 4; grp++) {
                int sl = grp < 2 ? s1 : s2;
                for (int e = gb[grp]; e < gb[grp + 1]; e++) {
                    if (gr == 1 && scfsi[grp]) g->sf[e] = sf_alt[e]; else g->sf[e] = (uint8_t)bits(b, sl);
                    g->smax[e] = (uint8_t)((1 << sl) - 1);
                }
            }
        } else {
            int n1 = g->nl ? 17 : 18, tot = g->nl ? 35 : 36;
            for (int e = 0; e < tot; e++) { int sl = e < n1 ? s1 : s2; g->sf[e] = (uint8_t)bits(b, sl); g->smax[e] = (uint8_t)((1 << sl) - 1); }
        }
    } else {
        int kind = g->ns == 0 ? 0 : g->nl ? 2 : 1, idx, sc = g->sfc, sl[4];
        if (!ist) {
            if (sc < 400) { sl[0] = (sc >> 4) / 5; sl[1] = (sc >> 4) % 5; sl[2] = (sc & 15) >> 2; sl[3] = sc & 3; idx = 0; }
            else if (sc < 500) { sc -= 400; sl[0] = (sc >> 2) / 5; sl[1] = (sc >> 2) % 5; sl[2] = sc & 3; sl[3] = 0; idx = 1; }
            else { sc -= 500; sl[0] = sc / 3; sl[1] = sc % 3; sl[2] = sl[3] = 0; idx = 2; g->pre = 1; }
        } else {
            sc >>= 1;
            if (sc < 180) { sl[0] = sc / 36; sl[1] = (sc % 36) / 6; sl[2] = sc % 6; sl[3] = 0; idx = 3; }
            else if (sc < 244) { sc -= 180; sl[0] = (sc & 63) >> 4; sl[1] = (sc & 15) >> 2; sl[2] = sc & 3; sl[3] = 0; idx = 4; }
            else { sc -= 244; sl[0] = sc / 3; sl[1] = sc % 3; sl[2] = sl[3] = 0; idx = 5; }
        }
        static const uint8_t nr[6][3][4] = {
            { {6,5,5,5}, {9,9,9,9}, {6,9,9,9} }, { {6,5,7,3}, {9,9,12,6}, {6,9,12,6} }, { {11,10,0,0}, {18,18,0,0}, {15,18,0,0} },
            { {7,7,7,0}, {12,12,12,0}, {6,15,12,0} }, { {6,6,6,3}, {12,9,9,6}, {6,12,9,6} }, { {8,8,5,0}, {15,12,9,0}, {6,18,9,0} } };
        int e = 0;
        for (int p = 0; p < 4; p++) for (int i = 0; i < nr[idx][kind][p] && e < 39; i++, e++) { g->sf[e] = (uint8_t)bits(b, sl[p]); g->smax[e] = (uint8_t)((1 << sl[p]) - 1); }
    }
}

/* Huffman-Teil: Werte nach m->is, zurueck: 0 = ok */
static void huffman_teil(struct mpa* m, struct br* b, const struct gi* g, uint32_t grenze) {
    int* is = m->is; memset(is, 0, sizeof m->is);
    int lim = g->big * 2; if (lim > 576) lim = 576;
    int cum[42]; cum[0] = 0; int ne = 0;
    for (int e = 0; e < 40 && g->sfb[e]; e++) { cum[e + 1] = cum[e] + g->sfb[e]; ne = e + 1; }
    int r0e = g->rc0 + 1, r1e = g->rc0 + g->rc1 + 2;
    int b0 = r0e >= ne ? 576 : cum[r0e], b1 = r1e >= ne ? 576 : cum[r1e];
    int i = 0;
    while (i < lim) {
        int reg = i < b0 ? 0 : i < b1 ? 1 : 2, t = g->ts[reg], ende = reg == 0 ? b0 : reg == 1 ? b1 : 576;
        if (ende > lim) ende = lim;
        int wz = mpa_htwurzel[t], lb = mpa_linbits[t];
        for (; i < ende; i += 2) {
            if (wz < 0) { if (t != 0) { i = lim; break; } continue; }
            int v = huff(b, wz), x = v & 15, y = v >> 4;
            if (lb && x == 15) x += (int)bits(b, lb);
            if (x && bit1(b)) x = -x;
            if (lb && y == 15) y += (int)bits(b, lb);
            if (y && bit1(b)) y = -y;
            is[i] = x; if (i + 1 < 576) is[i + 1] = y;
        }
    }
    int wz = g->c1t ? MPA_WURZEL_B : MPA_WURZEL_A;
    for (i = lim; i + 3 < 576 && b->pos < grenze; i += 4) {
        uint32_t p0 = b->pos; int v = huff(b, wz); int q[4] = { (v >> 3) & 1, (v >> 2) & 1, (v >> 1) & 1, v & 1 };
        for (int k = 0; k < 4; k++) if (q[k] && bit1(b)) q[k] = -1;
        if (b->pos > grenze) { b->pos = p0; break; }
        for (int k = 0; k < 4; k++) is[i + k] = q[k];
    }
}

/* Requantisierung (+ Umordnung kurzer Bloecke) */
static void requant(struct mpa* m, const struct gi* g, float* xr) {
    const int* is = m->is; int pos = 0, pw = g->nl ? (g->ns ? 12 : 0) : 0, bs = 0;
    memset(xr, 0, 576 * sizeof(float));
    for (int e = 0; e < 40 && g->sfb[e] && pos < 576; e++) {
        int w = g->sfb[e], q;
        if (e < g->nl) {
            q = g->gg - 210 - 2 * (1 + g->sscale) * (g->sf[e] + (g->pre && !g->ns && e < 21 ? k_pretab[e] : 0));
            float gn = pow2q(q);
            for (int j = 0; j < w && pos + j < 576; j++) { int v = is[pos + j]; if (v) xr[pos + j] = (v < 0 ? -g_pow43[-v] : g_pow43[v]) * gn; }
        } else {
            int se = e - g->nl, win = se % 3; if (win == 0) bs = pw;
            q = g->gg - 210 - 8 * g->sbg[win] - 2 * (1 + g->sscale) * g->sf[e];
            float gn = pow2q(q);
            for (int j = 0; j < w && pos + j < 576; j++) {
                int v = is[pos + j], d = 3 * (bs + j) + win; if (d >= 576) break;
                if (v) xr[d] = (v < 0 ? -g_pow43[-v] : g_pow43[v]) * gn;
            }
            if (win == 2) pw += w;
        }
        pos += w;
    }
}

/* Stereo: Mitte/Seite und Intensity (g1 = Granule des rechten Kanals) */
static void ms_zeile(float* L, float* R, int i) { const float rs = 0.70710678118654752f; float a = L[i], b = R[i]; L[i] = (a + b) * rs; R[i] = (a - b) * rs; }
static void stereo(struct mpa* m, const struct gi* g1, int lsf, int modeext) {
    float* L = m->xr[0]; float* R = m->xr[1];
    int ms = modeext & 2, ison = modeext & 1;
    if (!ison) { if (ms) for (int i = 0; i < 576; i++) ms_zeile(L, R, i); return; }
    int nll = 0; for (int e = 0; e < g1->nl; e++) nll += g1->sfb[e];
    int lastl = -1, lastf[3] = { -1, -1, -1 };
    if (!g1->ns) { for (int i = 575; i >= 0; i--) if (R[i] != 0) { lastl = i; break; } }
    else for (int i = 575; i >= nll; i--) if (R[i] != 0 && lastf[i % 3] < 0) lastf[i % 3] = i / 3;
    int isc = g1->sfc & 1, pos = 0, pw = g1->nl ? 12 : 0, bs = 0;
    float i0 = isc ? 0.70710678118654752f : 0.84089641525371454f;
    for (int e = 0; e < 40 && g1->sfb[e] && pos < 576; e++) {
        int w = g1->sfb[e], win = 0, inten, es = e;
        if (e < g1->nl) { inten = (!g1->ns) && pos > lastl; if (e + 1 < 40 && !g1->sfb[e + 1] && e > 0) es = e - 1; }
        else {
            win = (e - g1->nl) % 3; if (win == 0) bs = pw;
            inten = bs > lastf[win];
            if (e + 3 >= 40 || !g1->sfb[e + 3]) es = e - 3;      /* letztes Band: ohne eigenen Faktor, nimmt das vorige */
        }
        int ip = g1->sf[es < 0 ? 0 : es], ok = 0;
        if (inten) ok = lsf ? (ip != g1->smax[es < 0 ? 0 : es]) : (ip != 7);
        for (int j = 0; j < w && pos + j < 576; j++) {
            int idx = e < g1->nl ? pos + j : 3 * (bs + j) + win; if (idx >= 576) break;
            if (ok) {
                float v = L[idx];
                if (!lsf) { L[idx] = v * g_ikl[ip]; R[idx] = v * g_ikr[ip]; }
                else {
                    int k = (ip + 1) >> 1; float f = 1; for (int t = 0; t < (ip & 1 ? k : ip >> 1); t++) f *= i0;
                    if (ip & 1) { L[idx] = v * f; R[idx] = v; } else { L[idx] = v; R[idx] = v * f; }
                }
            } else if (ms) ms_zeile(L, R, idx);
        }
        if (e >= g1->nl && win == 2) pw += w;
        pos += w;
    }
}

/* Antialias + IMDCT + Fensterung + Ueberlappung + Frequenzumkehr; xr -> sb[32][18] (Zeit-Slots) */
static void hybrid(struct mpa* m, int ch, const struct gi* g, float* xr, float sb[18][32]) {
    int nbf = g->bt == 2 ? (g->mixed ? 1 : 0) : 31;
    for (int s = 1; s <= nbf; s++) for (int i = 0; i < 8; i++) {
        float a = xr[18 * s - 1 - i], b = xr[18 * s + i];
        xr[18 * s - 1 - i] = a * g_aa_cs[i] - b * g_aa_ca[i];
        xr[18 * s + i] = b * g_aa_cs[i] + a * g_aa_ca[i];
    }
    for (int s = 0; s < 32; s++) {
        const float* in = xr + 18 * s; float* ov = m->ov[ch][s]; float x[36], o[18];
        int kurz = g->bt == 2 && (!g->mixed || s >= 2), wt = (g->bt == 2) ? 0 : g->bt;
        if (!kurz) {
            for (int n = 0; n < 36; n++) { float a = 0; for (int k = 0; k < 18; k++) a += in[k] * g_cos36[n][k]; x[n] = a * g_win36[wt][n]; }
        } else {
            for (int n = 0; n < 36; n++) x[n] = 0;
            for (int w = 0; w < 3; w++) for (int n = 0; n < 12; n++) {
                float a = 0; for (int k = 0; k < 6; k++) a += in[3 * k + w] * g_cos12[n][k];
                x[6 + 6 * w + n] += a * g_win12[n];
            }
        }
        for (int i = 0; i < 18; i++) { o[i] = x[i] + ov[i]; ov[i] = x[18 + i]; }
        for (int i = 0; i < 18; i++) sb[i][s] = (s & 1) && (i & 1) ? -o[i] : o[i];
    }
}

static void synth_slot(float* V, const float* S, int16_t* out, int schritt) {
    memmove(V + 64, V, 960 * sizeof(float));
    for (int i = 0; i < 64; i++) { float a = 0; for (int k = 0; k < 32; k++) a += g_synN[i][k] * S[k]; V[i] = a; }
    for (int j = 0; j < 32; j++) {
        float a = 0;
        for (int i = 0; i < 8; i++) a += V[128 * i + j] * g_D[64 * i + j] + V[128 * i + 96 + j] * g_D[64 * i + 32 + j];
        a *= 32768.0f; a += a < 0 ? -0.5f : 0.5f;
        int v = a > 32767.0f ? 32767 : a < -32768.0f ? -32768 : (int)a;
        out[j * schritt] = (int16_t)v;
    }
}

/* ---- Kopf ---- */
struct kopf { int lsf, v25, sr, nch, modeext, crc, laenge, spf, bitrate, hlen; };
static int kopf_lesen(const uint8_t* h, struct kopf* k) {
    if (h[0] != 0xFF || (h[1] & 0xE0) != 0xE0) return 0;
    int ver = (h[1] >> 3) & 3, lay = (h[1] >> 1) & 3, bri = h[2] >> 4, sri = (h[2] >> 2) & 3;
    if (ver == 1 || lay == 0 || bri == 0 || bri == 15 || sri == 3) return 0;
    k->v25 = ver == 0; k->lsf = ver != 3;
    static const int sr1[3] = { 44100, 48000, 32000 };
    k->sr = sr1[sri] >> (ver == 3 ? 0 : ver == 2 ? 1 : 2);
    static const int b1[15] = { 0,32,40,48,56,64,80,96,112,128,160,192,224,256,320 }, b2[15] = { 0,8,16,24,32,40,48,56,64,80,96,112,128,144,160 };
    k->bitrate = (k->lsf ? b2 : b1)[bri];
    k->nch = ((h[3] >> 6) == 3) ? 1 : 2; k->modeext = (h[3] >> 6) == 1 ? (h[3] >> 4) & 3 : 0; k->crc = !(h[1] & 1);
    k->spf = k->lsf ? 576 : 1152;
    if (lay == 1) k->laenge = (k->lsf ? 72 : 144) * k->bitrate * 1000 / k->sr + ((h[2] >> 1) & 1);
    else k->laenge = 0;
    k->hlen = lay;      /* 3 = Layer I ... hier: lay-Feld der Norm (1 = Layer III) */
    return lay;
}
static int kopf_passt(const uint8_t* a, const uint8_t* b) { return ((a[1] ^ b[1]) & 0xFE) == 0 && ((a[2] ^ b[2]) & 0x0C) == 0; }

/* ---- Eine Frame decodieren; schreibt k->spf*nch Werte nach m->pcm ---- */
static int frame_dek(struct mpa* m, const uint8_t* f, const struct kopf* k, int* ok) {
    int lsf = k->lsf, nch = k->nch, ngr = lsf ? 1 : 2;
    struct br b = { f, 32 + (k->crc ? 16 : 0), (uint32_t)k->laenge * 8 };
    int si = lsf ? (nch == 1 ? 9 : 17) : (nch == 1 ? 17 : 32), start = 4 + (k->crc ? 2 : 0) + si;
    *ok = 0; if (k->laenge < start) return -1;
    int mdb = (int)bits(&b, lsf ? 8 : 9);
    bits(&b, lsf ? (nch == 1 ? 1 : 2) : (nch == 1 ? 5 : 3));
    int scfsi[2][4] = { {0,0,0,0}, {0,0,0,0} };
    if (!lsf) for (int c = 0; c < nch; c++) for (int i = 0; i < 4; i++) scfsi[c][i] = (int)bits(&b, 1);
    int row;
    if (!lsf) row = 5 + (k->sr == 44100 ? 0 : k->sr == 48000 ? 1 : 2);
    else if (!k->v25) row = k->sr == 22050 ? 2 : k->sr == 24000 ? 3 : 4;
    else row = k->sr == 8000 ? 1 : 0;
    for (int gr = 0; gr < ngr; gr++) for (int c = 0; c < nch; c++) {
        struct gi* g = &m->g[gr][c]; memset(g, 0, sizeof *g);
        g->p23 = (int)bits(&b, 12); g->big = (int)bits(&b, 9); g->gg = (int)bits(&b, 8); g->sfc = (int)bits(&b, lsf ? 9 : 4);
        g->ws = (int)bits(&b, 1);
        if (g->ws) {
            g->bt = (int)bits(&b, 2); g->mixed = (int)bits(&b, 1); g->ts[0] = (int)bits(&b, 5); g->ts[1] = (int)bits(&b, 5);
            for (int i = 0; i < 3; i++) g->sbg[i] = (int)bits(&b, 3);
            g->rc0 = (g->bt == 2 && !g->mixed) ? 8 : 7; g->rc1 = 255;
            if (g->bt == 0) return -1;
            if (g->bt != 2) g->mixed = 0;
        } else {
            for (int i = 0; i < 3; i++) g->ts[i] = (int)bits(&b, 5);
            g->rc0 = (int)bits(&b, 4); g->rc1 = (int)bits(&b, 3);
        }
        if (!lsf) g->pre = (int)bits(&b, 1);
        g->sscale = (int)bits(&b, 1); g->c1t = (int)bits(&b, 1);
        if (g->big > 288) return -1;
        if (g->bt == 2) {
            if (g->mixed) { g->sfb = mpa_sfb_misch[row]; g->nl = lsf ? 6 : 8; g->ns = 30; }
            else { g->sfb = mpa_sfb_kurz[row]; g->nl = 0; g->ns = 39; }
        } else { g->sfb = mpa_sfb_lang[row]; g->nl = 22; g->ns = 0; }
    }
    /* Hauptdaten: Rest der vorigen Frames + dieser Frame */
    int dl = k->laenge - start; if (dl < 0) dl = 0;
    int have = m->resv_n < mdb ? m->resv_n : mdb;
    int fehlt = mdb > m->resv_n;
    memcpy(m->hauptd, m->resv + m->resv_n - have, (size_t)have);
    memcpy(m->hauptd + have, f + start, (size_t)dl);
    int tot = have + dl;
    memset(m->hauptd + tot, 0, 16);
    /* Reservoir fuer die naechste Frame */
    {
        int alt = m->resv_n, neu = alt + dl; if (neu > 511) neu = 511;
        uint8_t tmp[512 + 2048]; int ta = alt + dl; if (ta > 2560) ta = 2560;
        memcpy(tmp, m->resv, (size_t)alt); memcpy(tmp + alt, f + start, (size_t)dl);
        memcpy(m->resv, tmp + ta - neu, (size_t)neu); m->resv_n = neu;
    }
    if (fehlt) return 1;                  /* Daten der Vorframes fehlen: Stille */
    struct br mb = { m->hauptd, 0, (uint32_t)tot * 8 };
    float sb[2][18][32];
    int16_t* out = m->pcm;
    for (int gr = 0; gr < ngr; gr++) {
        for (int c = 0; c < nch; c++) {
            struct gi* g = &m->g[gr][c];
            uint32_t s0 = mb.pos, lim = s0 + (uint32_t)g->p23;
            int ist = lsf && (k->modeext & 1) && c == 1;
            sf_lesen(&mb, g, lsf, ist, gr, gr == 1 ? m->g[0][c].sf : 0, scfsi[c]);
            huffman_teil(m, &mb, g, lim);
            mb.pos = lim;
            requant(m, g, m->xr[c]);
#ifdef MPA_DEBUG
            { static int gc; if (c == 0) gc++; fprintf(stderr, "G %d ch%d gg=%d sfc=%d bt=%d mixed=%d pre=%d sscale=%d scf:", gc - 1, c, g->gg, g->sfc, g->bt, g->mixed, g->pre, g->sscale);
              for (int i = 0; i < 40 && g->sfb[i]; i++) fprintf(stderr, "%d,", g->sf[i]); fprintf(stderr, "\nX:"); for (int i = 0; i < 576; i++) fprintf(stderr, "%.6g,", m->xr[c][i]); fprintf(stderr, "\n"); }
#endif
        }
        if (nch == 2) stereo(m, &m->g[gr][1], lsf, k->modeext);
        for (int c = 0; c < nch; c++) hybrid(m, c, &m->g[gr][c], m->xr[c], sb[c]);
        for (int t = 0; t < 18; t++) for (int c = 0; c < nch; c++)
            synth_slot(m->V[c], sb[c][t], out + (gr * 18 + t) * 32 * nch + c, nch);
    }
    *ok = 1; return 0;
}

int mpa_alles(const uint8_t* d, size_t n, mpa_aus_fn aus, void* ctx, int* kan, int* rate, uint32_t* ende_abzug, const char** fe) {
    struct kopf k, k0; size_t p = 0; int erste = 1, rc = 0, ersterFrame = 1;
    uint64_t skip = 0, gesamt = 0, tagframes = 0, pad = 0; int tag = 0;
    struct mpa* m; *ende_abzug = 0;
    tab_init();
    m = (struct mpa*)MA(sizeof *m); if (!m) { *fe = "zu wenig Arbeitsspeicher"; return -1; }
    memset(m, 0, sizeof *m); memset(&k0, 0, sizeof k0);
    while (p + 4 <= n) {
        int lay = kopf_lesen(d + p, &k);
        if (!lay) { p++; continue; }
        if (lay != 1) { if (erste) { *fe = "MPEG Layer I/II wird nicht unterstuetzt"; rc = -1; goto ende; } p++; continue; }
        if (k.laenge < 24) { p++; continue; }
        if (p + (size_t)k.laenge > n) break;
        {
            /* Folgeframe pruefen (gegen Fehltreffer in Tags/Daten) */
            if (p + (size_t)k.laenge + 4 <= n) {
                struct kopf k2; if (!kopf_lesen(d + p + k.laenge, &k2) || !kopf_passt(d + p, d + p + k.laenge)) { p++; continue; }
            }
        }
        if (erste) { k0 = k; *kan = k.nch; *rate = k.sr; erste = 0; }
        else if (k.sr != k0.sr || k.nch != k0.nch) { p += (size_t)k.laenge; continue; }
        /* Xing/Info/VBRI-Rahmen: kein Ton */
        if (ersterFrame) {
            ersterFrame = 0;
            int si = k.lsf ? (k.nch == 1 ? 9 : 17) : (k.nch == 1 ? 17 : 32), o = 4 + (k.crc ? 2 : 0) + si;
            if ((size_t)o + 12 <= (size_t)k.laenge && (!memcmp(d + p + o, "Xing", 4) || !memcmp(d + p + o, "Info", 4))) {
                uint32_t fl = ((uint32_t)d[p + o + 4] << 24) | ((uint32_t)d[p + o + 5] << 16) | ((uint32_t)d[p + o + 6] << 8) | d[p + o + 7];
                size_t q = (size_t)o + 8; if (fl & 1) { tagframes = ((uint64_t)d[p + q] << 24) | ((uint64_t)d[p + q + 1] << 16) | ((uint64_t)d[p + q + 2] << 8) | d[p + q + 3]; q += 4; }
                if (fl & 2) q += 4;
                if (fl & 4) q += 100;
                if (fl & 8) q += 4;
                if (q + 24 <= (size_t)k.laenge && (!memcmp(d + p + q, "LAME", 4) || !memcmp(d + p + q, "Lavc", 4) || !memcmp(d + p + q, "Lavf", 4))) {
                    uint32_t v = ((uint32_t)d[p + q + 21] << 16) | ((uint32_t)d[p + q + 22] << 8) | d[p + q + 23];
                    skip = (v >> 12) + 529; pad = v & 4095; tag = 1;
                }
                p += (size_t)k.laenge; continue;
            }
            if ((size_t)(4 + 32 + 26) <= (size_t)k.laenge && !memcmp(d + p + 36, "VBRI", 4)) { p += (size_t)k.laenge; continue; }
        }
        int ok;
        int r = frame_dek(m, d + p, &k, &ok);
        if (r < 0) memset(m->pcm, 0, sizeof m->pcm);          /* kaputte Frame: Stille */
        else if (r > 0) memset(m->pcm, 0, sizeof m->pcm);
        {
            uint32_t fr = (uint32_t)k.spf, ab = 0;
            if (skip) { uint64_t t = skip < fr ? skip : fr; ab = (uint32_t)t; skip -= t; }
            gesamt += fr;
            if (fr > ab && aus(ctx, m->pcm + ab * (uint32_t)k.nch, (fr - ab) * (uint32_t)k.nch) < 0) { rc = -2; goto ende; }
        }
        p += (size_t)k.laenge;
    }
    if (erste) { *fe = "keine MP3-Daten"; rc = -1; goto ende; }
    if (tag && tagframes) {
        uint64_t erstes_weg = tagframes * (uint64_t)k0.spf; erstes_weg = erstes_weg + 529 > pad ? erstes_weg + 529 - pad : 0;
        if (gesamt > erstes_weg) *ende_abzug = (uint32_t)(gesamt - erstes_weg);
    }
ende:
    MF(m); return rc;
}
