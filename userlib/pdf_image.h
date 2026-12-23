/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef PDF_IMAGE_H
#define PDF_IMAGE_H
/*
 * pdf_image.h — Bilder im PDF: Raw/Flate/LZW (beliebige Farbraeume, 1..16 Bit), JPEG (DCT), CCITT G3/G4, JBIG2 (wenn
 * PDF_MIT_JBIG2), Bildmasken (ImageMask), SMask, Mask (Stencil), Farbschluessel-Maske, Decode-Feld.
 * Ablauf: Bild wird (bei starker Verkleinerung gleich beim Lesen per Boxfilter) in einen ARGB-Puffer aus der Arena
 * entpackt und anschliessend ueber das Einheitsquadrat mit rueckwaerts abgebildetem Abtaster gefuellt.
 */
#include "pdf_rend.h"
#include "pdf_jpeg.h"
#include "pdf_ccitt.h"
#ifdef PDF_MIT_JBIG2
#include "pdf_jbig2.h"
#endif

typedef struct {
    int W, H, nc, bpc; size_t stride;
    const uint8_t* data; size_t ndata;
    const pdf_cs* cs; int ismask; int kind;         /* 0: Lookup (1 Komp.), 1: RGB8, 3: CMYK8, 4: allgemein */
    double dmin[32], dmax[32];
    int haskey; uint32_t key[64];
    uint32_t fill; uint32_t lut[256];
    uint8_t dt[4][256];
} pdf_imgdec;

static inline uint32_t pdf_img_samp(const uint8_t* row, size_t idx, int bpc) {
    switch (bpc) {
    case 8: return row[idx];
    case 16: return ((uint32_t)row[2 * idx] << 8) | row[2 * idx + 1];
    default: { size_t bit = idx * (size_t)bpc; return (uint32_t)(row[bit >> 3] >> (8 - bpc - (int)(bit & 7))) & ((1u << bpc) - 1); }
    }
}
static inline uint32_t pdf_img_dec8(const pdf_imgdec* c, int ci, uint32_t v) { return c->dt[ci][v]; }

static void pdf_img_zeile(const pdf_imgdec* c, const uint8_t* row, uint32_t* out) {
    int W = c->W;
    switch (c->kind) {
    case 0: {
        if (c->bpc == 8) for (int x = 0; x < W; x++) out[x] = c->lut[row[x]];
        else if (c->bpc == 16) for (int x = 0; x < W; x++) out[x] = c->lut[row[2 * x]];
        else if (c->bpc == 1) for (int x = 0; x < W; x++) out[x] = c->lut[(row[x >> 3] >> (7 - (x & 7))) & 1];
        else for (int x = 0; x < W; x++) out[x] = c->lut[pdf_img_samp(row, (size_t)x, c->bpc)];
        break; }
    case 1: {
        for (int x = 0; x < W; x++) {
            uint32_t r = row[3 * x], g = row[3 * x + 1], b = row[3 * x + 2], a = 0xFF000000u;
            if (c->haskey && r >= c->key[0] && r <= c->key[1] && g >= c->key[2] && g <= c->key[3] && b >= c->key[4] && b <= c->key[5]) a = 0;
            out[x] = a | ((uint32_t)c->dt[0][r] << 16) | ((uint32_t)c->dt[1][g] << 8) | c->dt[2][b];
        }
        break; }
    case 3: {
        uint32_t lastkey = 0, lastrgb = 0;
        for (int x = 0; x < W; x++) {
            uint32_t C = row[4 * x], M = row[4 * x + 1], Y = row[4 * x + 2], K = row[4 * x + 3], a = 0xFF000000u;
            if (c->haskey && C >= c->key[0] && C <= c->key[1] && M >= c->key[2] && M <= c->key[3] && Y >= c->key[4] && Y <= c->key[5] && K >= c->key[6] && K <= c->key[7]) a = 0;
            uint32_t key4 = (uint32_t)c->dt[0][C] | ((uint32_t)c->dt[1][M] << 8) | ((uint32_t)c->dt[2][Y] << 16) | ((uint32_t)c->dt[3][K] << 24);
            uint32_t rgb;
            if (x > 0 && key4 == lastkey) rgb = lastrgb; else { rgb = pdf_cmyk_rgb(c->dt[0][C] / 255.0, c->dt[1][M] / 255.0, c->dt[2][Y] / 255.0, c->dt[3][K] / 255.0); lastkey = key4; lastrgb = rgb; }
            out[x] = a | rgb;
        }
        break; }
    default: {
        int nc = c->nc; uint32_t cur[32], last[32]; int have = 0; uint32_t lastv = 0;
        uint32_t maxs = c->bpc >= 16 ? 65535u : ((1u << c->bpc) - 1);
        for (int x = 0; x < W; x++) {
            int same = have;
            for (int i = 0; i < nc; i++) { cur[i] = pdf_img_samp(row, (size_t)x * nc + i, c->bpc); if (cur[i] != last[i] && same) same = 0; }
            if (!same) {
                double comp[32];
                for (int i = 0; i < nc; i++) comp[i] = c->dmin[i] + (double)cur[i] * (c->dmax[i] - c->dmin[i]) / (double)maxs;
                uint32_t v = 0xFF000000u | pdf_cs_rgbwert(c->cs, comp);
                if (c->haskey) { int in = 1; for (int i = 0; i < nc; i++) if (cur[i] < c->key[2 * i] || cur[i] > c->key[2 * i + 1]) in = 0; if (in) v = 0; }
                lastv = v; for (int i = 0; i < nc; i++) last[i] = cur[i]; have = 1;
            }
            out[x] = lastv;
        }
        break; }
    }
}

/* Bild laden. mode 0: ARGB (uint32), mode 1: Alpha/Grau (uint8). Ergebnis liegt am Anfang des freien Arena-Bereichs. */
static int pdf_img_lade(pdf_rend* R, pdf_o* st, pdf_o* res, int mode, double sx, double sy, uint32_t fill, void** outp, int* pow_, int* poh_, int* pha) {
    pdf_doc* D = R->D;
    size_t entry = R->arena_pos;
    size_t base = (entry + 15) & ~(size_t)15;
    int W = (int)pdf_int(pdf_get(D, pdf_dget(D, st, "Width")), 0), H = (int)pdf_int(pdf_get(D, pdf_dget(D, st, "Height")), 0);
    if (W < 1 || H < 1 || W > 100000 || H > 100000) return -1;
    pdf_o* imo = pdf_get(D, pdf_dget(D, st, "ImageMask"));
    int ismask = imo && imo->t == PO_BOOL && imo->u.i;
    int bpc = ismask ? 1 : (int)pdf_int(pdf_get(D, pdf_dget(D, st, "BitsPerComponent")), 8);
    if (bpc != 1 && bpc != 2 && bpc != 4 && bpc != 8 && bpc != 16) bpc = 8;
    const char* imgf = 0; pdf_o* parms = 0; size_t len = 0;
    const uint8_t* data = pdf_stream_decode(D, st, &len, &imgf, &parms);
    if (!data && !imgf) return -1;
    if (imgf && (pdf_seq(imgf, "JPXDecode"))) { R->warn |= PW_JPX; return -2; }
    int isdct = imgf && (pdf_seq(imgf, "DCTDecode") || pdf_seq(imgf, "DCT"));
    int isccitt = imgf && (pdf_seq(imgf, "CCITTFaxDecode") || pdf_seq(imgf, "CCF"));
    int isjb2 = imgf && pdf_seq(imgf, "JBIG2Decode");
    /* Farbraum */
    const pdf_cs* cs = 0;
    pdf_o* cso = ismask ? 0 : pdf_get(D, pdf_dget(D, st, "ColorSpace"));
    if (cso && cso->t != PO_NULL) cs = pdf_cs_laden(D, &R->csc, cso, res, 0);
    if (cs && cs->t == CS_PATTERN) return -1;
    /* Verkleinerungsfaktor */
    double rx = sx > 0.05 ? (double)W / sx : 1.0, ry = sy > 0.05 ? (double)H / sy : 1.0;
    double rr = rx < ry ? rx : ry; int k = rr >= 1 ? (int)rr : 1; if (k > 128) k = 128;
    size_t freeb = R->arena_cap > base ? R->arena_cap - base : 0;
    pdf_imgdec C; pdf_zero(&C, sizeof C);
    C.ismask = ismask; C.fill = fill;
    const uint8_t* srcdata = data; size_t srclen = len; int SW = W, SH = H; size_t stride = 0;
    int jred = 1;
    int nc = 1;
    if (isdct) {
        /* JPEG: mit Reduktionsfaktor red dekodieren, bei Speichermangel weiter verkleinern */
        int red = k >= 8 ? 8 : k >= 4 ? 4 : k >= 2 ? 2 : 1;
        for (;;) {
            R->arena_pos = entry;
            int k2 = k / red; if (k2 < 1) k2 = 1;
            size_t jw = (size_t)(W + red - 1) / (size_t)red, jh = (size_t)(H + red - 1) / (size_t)red;
            size_t ow = (jw + k2 - 1) / k2, oh = (jh + k2 - 1) / k2;
            size_t reserve = (ow + 2) * (oh + 2) * 4 + (ow + 2) * 16 + (jw + 2) * 4 + 16384;
            if (reserve + 65536 > freeb) { if (red < 8) { red *= 2; continue; } R->warn |= PW_SPEICHER; return -1; }
            bd_t b; bd_zero(&b, sizeof b);
            b.d = data; b.n = len; b.arb = R->arena + base; b.arb_n = freeb - reserve; b.ziel_px = 0x7fffffffu;
            pdf_jpg_t J; J.red = red; J.out = 0;
            int r = pdf_jpeg(&b, &J);
            if (r != 0) {
                if (red < 8 && b.fehler && (b.fehler[0] == 'Z' || b.fehler[0] == 'B')) { red *= 2; continue; }
                return -1;
            }
            R->arena_pos = base + b.arb_pos;
            srcdata = J.out; srclen = (size_t)J.w * J.h * J.nc; SW = J.w; SH = J.h; nc = J.nc; stride = (size_t)J.w * J.nc; bpc = 8;
            jred = red;
            if (!cs || (cs->t != CS_INDEXED && cs->n != nc)) cs = nc == 1 ? &pdf_cs_gray : nc == 4 ? &pdf_cs_cmyk : &pdf_cs_rgb;
            k = k / red; if (k < 1) k = 1;
            break;
        }
    } else if (isccitt) {
        int K = (int)pdf_int(pdf_get(D, pdf_dget(D, parms, "K")), 0);
        int cols = (int)pdf_int(pdf_get(D, pdf_dget(D, parms, "Columns")), 1728);
        int rows = (int)pdf_int(pdf_get(D, pdf_dget(D, parms, "Rows")), 0);
        pdf_o* b1 = pdf_get(D, pdf_dget(D, parms, "BlackIs1")); int bl1 = b1 && b1->t == PO_BOOL && b1->u.i;
        pdf_o* ba = pdf_get(D, pdf_dget(D, parms, "EncodedByteAlign")); int bal = ba && ba->t == PO_BOOL && ba->u.i;
        pdf_o* eo = pdf_get(D, pdf_dget(D, parms, "EndOfLine")); int eol = eo && eo->t == PO_BOOL && eo->u.i;
        if (cols < 1 || cols > 65536) return -1;
        (void)rows;
        size_t cst = ((size_t)cols + 7) >> 3;
        uint8_t* buf = (uint8_t*)pdf_ar_alloc(R, cst * (size_t)H);
        if (!buf) return -1;
        int fe = 0;
        /* Zeilen vorbelegen mit Weiss */
        for (size_t i = 0; i < cst * (size_t)H; i++) buf[i] = bl1 ? 0x00 : 0xFF;
        pdf_ccitt(data, len, K, cols, H, bl1, bal, eol, buf, cst * (size_t)H, &fe);
        srcdata = buf; srclen = cst * (size_t)H; stride = cst; SW = cols < W ? cols : W; bpc = 1; nc = 1;
        if (!cs && !ismask) cs = &pdf_cs_gray;
    } else if (isjb2) {
#ifdef PDF_MIT_JBIG2
        const uint8_t* gl = 0; size_t gln = 0;
        pdf_o* go = pdf_get(D, pdf_dget(D, parms, "JBIG2Globals"));
        if (go && go->t == PO_STREAM) gl = pdf_stream_decode(D, go, &gln, 0, 0);
        size_t cst = ((size_t)W + 7) >> 3;
        uint8_t* buf = (uint8_t*)pdf_ar_alloc(R, cst * (size_t)H);
        if (!buf) return -1;
        int rr2 = pdf_jbig2_dekodieren(data, len, gl, gln, W, H, buf, cst * (size_t)H, R);
        if (rr2 != 0) { R->warn |= PW_JBIG2; if (rr2 < 0) return -1; }
        srcdata = buf; srclen = cst * (size_t)H; stride = cst; bpc = 1; nc = 1;
        if (!cs && !ismask) cs = &pdf_cs_gray;
#else
        R->warn |= PW_JBIG2; return -2;
#endif
    } else {
        if (!ismask) { if (!cs) cs = &pdf_cs_gray; nc = cs->t == CS_INDEXED ? 1 : cs->n; if (nc < 1) nc = 1; }
        stride = ((size_t)W * (size_t)nc * (size_t)bpc + 7) / 8;
    }
    if (ismask) nc = 1;
    if (nc > 32) return -1;
    C.W = SW; C.H = SH; C.nc = nc; C.bpc = bpc; C.stride = stride; C.data = srcdata; C.ndata = srclen; C.cs = cs;
    /* Decode-Feld */
    pdf_o* dec = pdf_get(D, pdf_dget(D, st, "Decode"));
    double maxs = (bpc >= 16) ? 65535.0 : (double)((1 << bpc) - 1);
    for (int i = 0; i < nc; i++) {
        C.dmin[i] = 0; C.dmax[i] = 1;
        if (cs && cs->t == CS_INDEXED) C.dmax[i] = (bpc >= 16 ? 255.0 : maxs);
        if (cs && cs->t == CS_LAB) { if (i == 0) { C.dmin[i] = 0; C.dmax[i] = 100; } else { C.dmin[i] = cs->rng[2 * (i - 1)]; C.dmax[i] = cs->rng[2 * (i - 1) + 1]; } }
        if (dec && dec->t == PO_ARR && dec->n >= (uint32_t)(2 * nc)) { C.dmin[i] = pdf_arr_num(D, dec, 2 * i, C.dmin[i]); C.dmax[i] = pdf_arr_num(D, dec, 2 * i + 1, C.dmax[i]); }
    }
    /* Farbschluessel */
    int ha = ismask;
    if (!ismask && mode == 0) {
        pdf_o* mk = pdf_get(D, pdf_dget(D, st, "Mask"));
        if (mk && mk->t == PO_ARR && mk->n >= (uint32_t)(2 * nc)) {
            C.haskey = 1; ha = 1;
            for (int i = 0; i < 2 * nc; i++) { double v = pdf_zahl(pdf_get(D, pdf_aget(D, mk, (uint32_t)i)), 0); if (v < 0) v = 0; C.key[i] = (uint32_t)v; }
            if (bpc == 16 && nc == 1) for (int i = 0; i < 2; i++) C.key[i] >>= 8;
        }
    }
    /* Art der Umsetzung */
    if (ismask || (nc == 1 && bpc <= 16)) {
        C.kind = 0;
        int nv = (bpc >= 8) ? 256 : (1 << bpc);
        double ms = (bpc >= 8) ? 255.0 : (double)((1 << bpc) - 1);
        for (int v = 0; v < nv; v++) {
            double val = C.dmin[0] + (double)v * (C.dmax[0] - C.dmin[0]) / ms;
            if (cs && cs->t == CS_INDEXED && bpc >= 16) val = C.dmin[0] + (double)v * (C.dmax[0] - C.dmin[0]) / 255.0;
            if (ismask) C.lut[v] = val < 0.5 ? (0xFF000000u | (fill & 0xFFFFFF)) : 0;
            else { double comp[32]; comp[0] = val; C.lut[v] = 0xFF000000u | pdf_cs_rgbwert(cs, comp); }
            if (C.haskey && (uint32_t)v >= C.key[0] && (uint32_t)v <= C.key[1]) C.lut[v] = 0;
        }
    } else if (bpc == 8 && cs && (cs->t == CS_RGB || cs->t == CS_CMYK) && nc == (cs->t == CS_RGB ? 3 : 4)) {
        C.kind = cs->t == CS_RGB ? 1 : 3;
        for (int i = 0; i < nc; i++) for (int v = 0; v < 256; v++) {
            double val = C.dmin[i] + (double)v * (C.dmax[i] - C.dmin[i]) / 255.0;
            C.dt[i][v] = (uint8_t)pdf_cl255(val);
        }
    } else C.kind = 4;
    /* Ausgabegroesse + Speicher */
    for (;;) {
        size_t ow = ((size_t)SW + (size_t)k - 1) / (size_t)k, oh = ((size_t)SH + (size_t)k - 1) / (size_t)k;
        size_t need = ow * oh * (mode ? 1 : 4) + ow * 16 + (size_t)SW * 4 + stride + 64;
        size_t have = R->arena_cap - ((R->arena_pos + 15) & ~(size_t)15);
        if (R->arena_cap < ((R->arena_pos + 15) & ~(size_t)15)) have = 0;
        if (need <= have) break;
        if (k >= 128) { R->warn |= PW_SPEICHER; R->arena_pos = entry; return -1; }
        k = k * 3 / 2 + 1; if (k > 128) k = 128;
    }
    int ow = (SW + k - 1) / k, oh = (SH + k - 1) / k;
    uint32_t* acc = (uint32_t*)pdf_ar_alloc(R, (size_t)ow * 16);
    uint32_t* rowb = (uint32_t*)pdf_ar_alloc(R, (size_t)SW * 4);
    uint8_t* zr = (uint8_t*)pdf_ar_alloc(R, stride + 16);
    void* outb = pdf_ar_alloc(R, (size_t)ow * (size_t)oh * (mode ? 1 : 4));
    if (!acc || !rowb || !zr || !outb) { R->arena_pos = entry; return -1; }
    for (size_t i = 0; i < stride + 16; i++) zr[i] = 0;
    uint32_t* o32 = (uint32_t*)outb; uint8_t* o8 = (uint8_t*)outb;
    for (int i = 0; i < ow * 4; i++) acc[i] = 0;
    int rows_in = 0;
    for (int y = 0; y < SH; y++) {
        if ((y & 63) == 0 && R->zeit && R->t_ende && (int32_t)(R->zeit() - R->t_ende) > 0) { R->abbruch = 1; R->warn |= PW_ZEIT; }
        const uint8_t* row = ((size_t)(y + 1) * stride <= C.ndata) ? C.data + (size_t)y * stride : zr;
        pdf_img_zeile(&C, row, rowb);
        if (k == 1) {
            if (mode == 0) for (int x = 0; x < SW; x++) o32[(size_t)y * ow + x] = rowb[x];
            else for (int x = 0; x < SW; x++) { uint32_t p = rowb[x]; o8[(size_t)y * ow + x] = (uint8_t)(ismask ? (p >> 24) : (p & 0xFF)); }
            continue;
        }
        for (int x = 0, ox = 0, cx = 0; x < SW; x++) {
            uint32_t p = rowb[x];
            if (mode) acc[ox] += ismask ? (p >> 24) : (p & 0xFF);
            else if (ha) { uint32_t a = p >> 24; acc[ox * 4] += a; acc[ox * 4 + 1] += ((p >> 16) & 255) * a; acc[ox * 4 + 2] += ((p >> 8) & 255) * a; acc[ox * 4 + 3] += (p & 255) * a; }
            else { acc[ox * 4 + 1] += (p >> 16) & 255; acc[ox * 4 + 2] += (p >> 8) & 255; acc[ox * 4 + 3] += p & 255; }
            if (++cx == k) { cx = 0; ox++; }
        }
        rows_in++;
        if (rows_in == k || y == SH - 1) {
            int oy = y / k;
            for (int ox = 0; ox < ow; ox++) {
                int cols = (ox == ow - 1) ? SW - ox * k : k; uint32_t n = (uint32_t)(cols * rows_in);
                if (mode) { o8[(size_t)oy * ow + ox] = (uint8_t)((acc[ox] + n / 2) / n); acc[ox] = 0; }
                else if (ha) {
                    uint32_t A = acc[ox * 4];
                    if (A == 0) o32[(size_t)oy * ow + ox] = 0;
                    else {
                        uint32_t r = (acc[ox * 4 + 1] + A / 2) / A, g = (acc[ox * 4 + 2] + A / 2) / A, b = (acc[ox * 4 + 3] + A / 2) / A, a = (A + n / 2) / n;
                        if (r > 255) r = 255; if (g > 255) g = 255; if (b > 255) b = 255; if (a > 255) a = 255;
                        o32[(size_t)oy * ow + ox] = (a << 24) | (r << 16) | (g << 8) | b;
                    }
                    acc[ox * 4] = acc[ox * 4 + 1] = acc[ox * 4 + 2] = acc[ox * 4 + 3] = 0;
                } else {
                    uint32_t r = (acc[ox * 4 + 1] + n / 2) / n, g = (acc[ox * 4 + 2] + n / 2) / n, b = (acc[ox * 4 + 3] + n / 2) / n;
                    o32[(size_t)oy * ow + ox] = 0xFF000000u | (r << 16) | (g << 8) | b;
                    acc[ox * 4 + 1] = acc[ox * 4 + 2] = acc[ox * 4 + 3] = 0;
                }
            }
            rows_in = 0;
        }
    }
    /* Ergebnis an den Anfang des Bereichs schieben */
    size_t osz = (size_t)ow * (size_t)oh * (mode ? 1 : 4);
    uint8_t* dst = R->arena + base; const uint8_t* src = (const uint8_t*)outb;
    if (dst != src) for (size_t i = 0; i < osz; i++) dst[i] = src[i];
    R->arena_pos = base + osz;
    *outp = dst; *pow_ = ow; *poh_ = oh; *pha = ha;
    (void)jred;
    return 0;
}

/* ───────── Abtaster ───────── */
typedef struct {
    const uint32_t* px; int ow, oh, ha;
    const uint8_t* a8; int aw, ah;
    pm_t inv; int nearest, mnearest, ntap;
} pdf_imgs;

static uint32_t pdf_is_farbe(const pdf_imgs* s, double ix, double iy, int nearest) {
    int W = s->ow, H = s->oh;
    if (nearest) {
        int x = ix < 0 ? 0 : ix >= W ? W - 1 : (int)ix, y = iy < 0 ? 0 : iy >= H ? H - 1 : (int)iy;
        return s->px[(size_t)y * W + x];
    }
    double fx = ix - 0.5, fy = iy - 0.5;
    if (fx < -1) fx = -1; if (fx > W) fx = W; if (fy < -1) fy = -1; if (fy > H) fy = H;
    int x0 = (int)pm_floor(fx), y0 = (int)pm_floor(fy);
    int tx = (int)((fx - x0) * 256), ty = (int)((fy - y0) * 256);
    int x1 = x0 + 1, y1 = y0 + 1;
    if (x0 < 0) x0 = 0; if (x0 >= W) x0 = W - 1; if (x1 < 0) x1 = 0; if (x1 >= W) x1 = W - 1;
    if (y0 < 0) y0 = 0; if (y0 >= H) y0 = H - 1; if (y1 < 0) y1 = 0; if (y1 >= H) y1 = H - 1;
    uint32_t p00 = s->px[(size_t)y0 * W + x0], p10 = s->px[(size_t)y0 * W + x1], p01 = s->px[(size_t)y1 * W + x0], p11 = s->px[(size_t)y1 * W + x1];
    uint32_t w00 = (uint32_t)((256 - tx) * (256 - ty)), w10 = (uint32_t)(tx * (256 - ty)), w01 = (uint32_t)((256 - tx) * ty), w11 = (uint32_t)(tx * ty);
    if (!s->ha) {
        uint32_t r = (((p00 >> 16) & 255) * w00 + ((p10 >> 16) & 255) * w10 + ((p01 >> 16) & 255) * w01 + ((p11 >> 16) & 255) * w11) >> 16;
        uint32_t g = (((p00 >> 8) & 255) * w00 + ((p10 >> 8) & 255) * w10 + ((p01 >> 8) & 255) * w01 + ((p11 >> 8) & 255) * w11) >> 16;
        uint32_t b = ((p00 & 255) * w00 + (p10 & 255) * w10 + (p01 & 255) * w01 + (p11 & 255) * w11) >> 16;
        return 0xFF000000u | (r << 16) | (g << 8) | b;
    }
    uint64_t a0 = p00 >> 24, a1 = p10 >> 24, a2 = p01 >> 24, a3 = p11 >> 24;
    uint64_t wa0 = a0 * w00, wa1 = a1 * w10, wa2 = a2 * w01, wa3 = a3 * w11, A = wa0 + wa1 + wa2 + wa3;
    if (A == 0) return 0;
    uint64_t r = (((p00 >> 16) & 255) * wa0 + ((p10 >> 16) & 255) * wa1 + ((p01 >> 16) & 255) * wa2 + ((p11 >> 16) & 255) * wa3) / A;
    uint64_t g = (((p00 >> 8) & 255) * wa0 + ((p10 >> 8) & 255) * wa1 + ((p01 >> 8) & 255) * wa2 + ((p11 >> 8) & 255) * wa3) / A;
    uint64_t b = ((p00 & 255) * wa0 + (p10 & 255) * wa1 + (p01 & 255) * wa2 + (p11 & 255) * wa3) / A;
    uint64_t a = A >> 16;
    return ((uint32_t)a << 24) | ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
}
static int pdf_is_alpha(const pdf_imgs* s, double ix, double iy, int nearest) {
    int W = s->aw, H = s->ah;
    if (nearest) {
        int x = ix < 0 ? 0 : ix >= W ? W - 1 : (int)ix, y = iy < 0 ? 0 : iy >= H ? H - 1 : (int)iy;
        return s->a8[(size_t)y * W + x];
    }
    double fx = ix - 0.5, fy = iy - 0.5;
    if (fx < -1) fx = -1; if (fx > W) fx = W; if (fy < -1) fy = -1; if (fy > H) fy = H;
    int x0 = (int)pm_floor(fx), y0 = (int)pm_floor(fy);
    int tx = (int)((fx - x0) * 256), ty = (int)((fy - y0) * 256);
    int x1 = x0 + 1, y1 = y0 + 1;
    if (x0 < 0) x0 = 0; if (x0 >= W) x0 = W - 1; if (x1 < 0) x1 = 0; if (x1 >= W) x1 = W - 1;
    if (y0 < 0) y0 = 0; if (y0 >= H) y0 = H - 1; if (y1 < 0) y1 = 0; if (y1 >= H) y1 = H - 1;
    uint32_t v = s->a8[(size_t)y0 * W + x0] * (uint32_t)((256 - tx) * (256 - ty)) + s->a8[(size_t)y0 * W + x1] * (uint32_t)(tx * (256 - ty)) +
                 s->a8[(size_t)y1 * W + x0] * (uint32_t)((256 - tx) * ty) + s->a8[(size_t)y1 * W + x1] * (uint32_t)(tx * ty);
    return (int)(v >> 16);
}
static uint32_t pdf_is_ein(const pdf_imgs* s, double ix, double iy) {
    uint32_t c = pdf_is_farbe(s, ix, iy, s->nearest);
    if (s->a8) {
        int a = pdf_is_alpha(s, ix * s->aw / s->ow, iy * s->ah / s->oh, s->mnearest);
        uint32_t al = (((c >> 24) * (uint32_t)a) + 127) / 255;
        c = (c & 0xFFFFFFu) | (al << 24);
    }
    return c;
}
static uint32_t pdf_is_fn(void* ud, int x, int y) {
    const pdf_imgs* s = (const pdf_imgs*)ud;
    double dx = x + 0.5, dy = y + 0.5;
    int n = s->ntap;
    if (n <= 1) {
        double ix = s->inv.a * dx + s->inv.c * dy + s->inv.e, iy = s->inv.b * dx + s->inv.d * dy + s->inv.f;
        return pdf_is_ein(s, ix, iy);
    }
    /* Verkleinerung: n x n Taps ueber den Fussabdruck des Zielpixels */
    uint32_t A = 0, R = 0, G = 0, B = 0;
    for (int j = 0; j < n; j++) for (int i = 0; i < n; i++) {
        double ox = (i + 0.5) / n - 0.5, oy = (j + 0.5) / n - 0.5;
        double px = dx + ox, py = dy + oy;
        double ix = s->inv.a * px + s->inv.c * py + s->inv.e, iy = s->inv.b * px + s->inv.d * py + s->inv.f;
        uint32_t c = pdf_is_ein(s, ix, iy);
        uint32_t a = c >> 24;
        A += a; R += ((c >> 16) & 255) * a; G += ((c >> 8) & 255) * a; B += (c & 255) * a;
    }
    if (A == 0) return 0;
    uint32_t nn = (uint32_t)(n * n);
    return (((A + nn / 2) / nn) << 24) | (((R + A / 2) / A) << 16) | (((G + A / 2) / A) << 8) | ((B + A / 2) / A);
}

static void pdf_bild_zeichnen(pdf_rend* R, pdf_o* st, pdf_o* res, int inline_bild) {
    (void)inline_bild;
    pdf_doc* D = R->D; pdf_gs* g = &R->g;
    if (pdf_leer_clip(R) || !st) return;
    size_t entry = R->arena_pos; uint8_t* tm = pdf_temp_marke(&D->mem);
    double sx = pm_sqrt(g->ctm.a * g->ctm.a + g->ctm.b * g->ctm.b), sy = pm_sqrt(g->ctm.c * g->ctm.c + g->ctm.d * g->ctm.d);
    pm_t inv;
    if (sx < 1e-6 || sy < 1e-6 || !pm_inv(&g->ctm, &inv)) goto ende;
    {
        pdf_o* imo = pdf_get(D, pdf_dget(D, st, "ImageMask"));
        int ismask = imo && imo->t == PO_BOOL && imo->u.i;
        if (ismask && g->fnone) goto ende;
        if (ismask && g->fcs && g->fcs->t == CS_PATTERN) R->warn |= PW_MUSTER;
        void* px = 0; int ow = 0, oh = 0, ha = 0;
        int rc = pdf_img_lade(R, st, res, 0, sx, sy, g->frgb, &px, &ow, &oh, &ha);
        pdf_imgs S; pdf_zero(&S, sizeof S);
        if (rc != 0) {
            if (rc == -2 && !ismask) {         /* nicht unterstuetzt: Platzhalter */
                static uint32_t grau = 0xFFE0E0E0u;
                S.px = &grau; S.ow = 1; S.oh = 1; S.ha = 0; S.nearest = 1; S.inv = pm_mul(inv, pm_make(1, 0, 0, -1, 0, 1));
            } else { if (rc == -1) R->warn |= PW_BILD; goto ende; }
        } else {
            S.px = (const uint32_t*)px; S.ow = ow; S.oh = oh; S.ha = ha;
            if (!ismask) {
                pdf_o* sm = pdf_get(D, pdf_dget(D, st, "SMask"));
                pdf_o* mk = pdf_get(D, pdf_dget(D, st, "Mask"));
                pdf_o* ms = (sm && sm->t == PO_STREAM) ? sm : (mk && mk->t == PO_STREAM) ? mk : 0;
                if (ms) {
                    void* a8 = 0; int aw = 0, ah = 0, hh = 0;
                    if (pdf_img_lade(R, ms, res, 1, sx, sy, 0, &a8, &aw, &ah, &hh) == 0) { S.a8 = (const uint8_t*)a8; S.aw = aw; S.ah = ah; S.ha = 1; }
                    else R->warn |= PW_BILD;
                }
            }
            pm_t sc = pm_make(ow, 0, 0, -oh, 0, oh);
            S.inv = pm_mul(inv, sc);
            double up = sx / (double)ow; if (sy / (double)oh < up) up = sy / (double)oh;
            S.nearest = up >= 4.0;
            { double fx = pm_sqrt(S.inv.a * S.inv.a + S.inv.b * S.inv.b), fy = pm_sqrt(S.inv.c * S.inv.c + S.inv.d * S.inv.d), fm = fx > fy ? fx : fy;
              S.ntap = fm > 1.25 ? (fm > 2.5 ? 3 : 2) : 1; }
            if (S.a8) { double upm = sx / (double)S.aw; if (sy / (double)S.ah < upm) upm = sy / (double)S.ah; S.mnearest = upm >= 4.0; }
        }
        if (rc == 0 && S.ow > 0 && S.oh > 0) {}
        rpaint P; pdf_paint_init(R, &P, 0, g->fa); P.fn = pdf_is_fn; P.fud = &S;
        uint8_t ops[8]; double pts[16]; rpath p; rp_init(&p, ops, 8, pts, 16);
        rp_rect(&p, 0, 0, 1, 1);
        pdf_fill_quelle(R, &p, &g->ctm, 0, &P);
    }
ende:
    R->arena_pos = entry;
    pdf_temp_zurueck(&D->mem, tm);
}
#endif
