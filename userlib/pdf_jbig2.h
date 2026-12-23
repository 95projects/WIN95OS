/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef PDF_JBIG2_H
#define PDF_JBIG2_H
/*
 * pdf_jbig2.h — JBIG2-Decoder (ITU-T T.88) fuer den PDF-Filter JBIG2Decode (eingebettetes Format: Segmente ohne
 * Dateikopf, optional ein Globals-Strom davor).
 *
 * Unterstuetzt (arithmetisch codiert, ohne Huffman):
 *   - Generische Regionen: Schablonen 0..3, Tragen von AT-Pixeln, typische Vorhersage (TPGDON), MMR (G4)
 *   - Generische Verfeinerungsregionen (Schablonen 0/1, TPGRON), auch gegen die Seite oder eine Zwischenregion
 *   - Symbolwoerterbuecher (mit Verfeinerung/Aggregation, Export-Flags, Kontext-Weitergabe)
 *   - Textregionen (alle Ecken, transponiert, Streifen, Verfeinerung)
 *   - Musterwoerterbuecher und Halbtonregionen (arithmetisch)
 *   - Seiteninfo, Zusammenfuegen mit OR/AND/XOR/XNOR/REPLACE, Zwischenregionen (Typen 4, 20, 36, 40)
 * NICHT unterstuetzt: Huffman-Codierung (Symbolwoerterbuch, Textregion), benutzerdefinierte Huffman-Tabellen,
 *   MMR in Halbtonregionen/Woerterbuechern, erweiterte Schablone 0 mit 12 AT-Pixeln, Farb-Erweiterungen.
 *   Solche Segmente werden uebersprungen (Rueckgabe 1: Bild teilweise leer).
 *
 * Schnittstelle (aufgerufen von pdf_image.h):
 *   int pdf_jbig2_dekodieren(data, len, globals, gln, W, H, buf, cap, R)
 *   buf: (W+7)/8 * H Bytes, Ausgabe 1 Bit/Pixel, 0 = schwarz (wie die PDF-Konvention fuer JBIG2Decode).
 *   Rueckgabe 0 = ok, 1 = Teile nicht darstellbar, -1 = Fehler (nichts brauchbar).
 * Speicher kommt aus der Arena von R (pdf_ar_alloc); der Aufrufer setzt sie danach zurueck.
 */
#include "pdf_rend.h"
#include "pdf_ccitt.h"

typedef struct { int w, h; size_t st; uint8_t* d; } jb_bm;

typedef struct { uint16_t qe; uint8_t nmps, nlps, sw; } jb_qe_t;
static const jb_qe_t jb_qe[47] = {
    {0x5601, 1, 1, 1}, {0x3401, 2, 6, 0}, {0x1801, 3, 9, 0}, {0x0AC1, 4, 12, 0}, {0x0521, 5, 29, 0}, {0x0221, 38, 33, 0},
    {0x5601, 7, 6, 1}, {0x5401, 8, 14, 0}, {0x4801, 9, 14, 0}, {0x3801, 10, 14, 0}, {0x3001, 11, 17, 0}, {0x2401, 12, 18, 0},
    {0x1C01, 13, 20, 0}, {0x1601, 29, 21, 0}, {0x5601, 15, 14, 1}, {0x5401, 16, 14, 0}, {0x5101, 17, 15, 0}, {0x4801, 18, 16, 0},
    {0x3801, 19, 17, 0}, {0x3401, 20, 18, 0}, {0x3001, 21, 19, 0}, {0x2801, 22, 19, 0}, {0x2401, 23, 20, 0}, {0x2201, 24, 21, 0},
    {0x1C01, 25, 22, 0}, {0x1801, 26, 23, 0}, {0x1601, 27, 24, 0}, {0x1401, 28, 25, 0}, {0x1201, 29, 26, 0}, {0x1101, 30, 27, 0},
    {0x0AC1, 31, 28, 0}, {0x09C1, 32, 29, 0}, {0x08A1, 33, 30, 0}, {0x0521, 34, 31, 0}, {0x0441, 35, 32, 0}, {0x02A1, 36, 33, 0},
    {0x0221, 37, 34, 0}, {0x0141, 38, 35, 0}, {0x0111, 39, 36, 0}, {0x0085, 40, 37, 0}, {0x0049, 41, 38, 0}, {0x0025, 42, 39, 0},
    {0x0015, 43, 40, 0}, {0x0009, 44, 41, 0}, {0x0005, 45, 42, 0}, {0x0001, 45, 43, 0}, {0x5601, 46, 46, 0}
};

typedef struct { const uint8_t* d; size_t n, bp; uint32_t chigh, clow, a; int ct; } jb_mq;

static inline uint8_t jb_by(const jb_mq* A, size_t i) { return i < A->n ? A->d[i] : 0xFF; }
static void jb_mq_bytein(jb_mq* A) {
    if (jb_by(A, A->bp) == 0xFF) {
        if (jb_by(A, A->bp + 1) > 0x8F) { A->clow += 0xFF00; A->ct = 8; }
        else { A->bp++; A->clow += (uint32_t)jb_by(A, A->bp) << 9; A->ct = 7; }
    } else {
        A->bp++; A->clow += (A->bp < A->n) ? ((uint32_t)A->d[A->bp] << 8) : 0xFF00u; A->ct = 8;
    }
    if (A->clow > 0xFFFF) { A->chigh += A->clow >> 16; A->clow &= 0xFFFF; }
}
static void jb_mq_init(jb_mq* A, const uint8_t* d, size_t n) {
    A->d = d; A->n = n; A->bp = 0; A->chigh = n > 0 ? d[0] : 0xFF; A->clow = 0;
    jb_mq_bytein(A);
    A->chigh = ((A->chigh << 7) & 0xFFFF) | ((A->clow >> 9) & 0x7F);
    A->clow = (A->clow << 7) & 0xFFFF; A->ct -= 7; A->a = 0x8000;
}
/* cx: Kontextbyte = (Index << 1) | MPS */
static inline int jb_bit(jb_mq* A, uint8_t* cx) {
    int idx = *cx >> 1, mps = *cx & 1;
    const jb_qe_t* q = &jb_qe[idx];
    uint32_t qe = q->qe, a = A->a - qe; int d;
    if (A->chigh < qe) {
        if (a < qe) { a = qe; d = mps; idx = q->nmps; }
        else { a = qe; d = 1 ^ mps; if (q->sw) mps = d; idx = q->nlps; }
    } else {
        A->chigh -= qe;
        if (a & 0x8000) { A->a = a; return mps; }
        if (a < qe) { d = 1 ^ mps; if (q->sw) mps = d; idx = q->nlps; }
        else { d = mps; idx = q->nmps; }
    }
    do {
        if (A->ct == 0) jb_mq_bytein(A);
        a <<= 1; A->chigh = ((A->chigh << 1) & 0xFFFF) | ((A->clow >> 15) & 1); A->clow = (A->clow << 1) & 0xFFFF; A->ct--;
    } while (!(a & 0x8000));
    A->a = a; *cx = (uint8_t)((idx << 1) | mps);
    return d;
}

/* Ganzzahldecodierer (Anhang A.2). Rueckgabe: Wert; *oob = 1 bei OOB */
static inline uint32_t jb_ibits(jb_mq* A, uint8_t* cx, uint32_t* prev, int n) {
    uint32_t v = 0;
    for (int i = 0; i < n; i++) {
        uint32_t b = (uint32_t)jb_bit(A, &cx[*prev]);
        *prev = *prev < 256 ? ((*prev << 1) | b) : ((((*prev << 1) | b) & 511) | 256);
        v = (v << 1) | b;
    }
    return v;
}
static int32_t jb_int(jb_mq* A, uint8_t* cx, int* oob) {
    uint32_t prev = 1; *oob = 0;
    uint32_t s = jb_ibits(A, cx, &prev, 1);
    uint32_t v;
    if (!jb_ibits(A, cx, &prev, 1)) v = jb_ibits(A, cx, &prev, 2);
    else if (!jb_ibits(A, cx, &prev, 1)) v = jb_ibits(A, cx, &prev, 4) + 4;
    else if (!jb_ibits(A, cx, &prev, 1)) v = jb_ibits(A, cx, &prev, 6) + 20;
    else if (!jb_ibits(A, cx, &prev, 1)) v = jb_ibits(A, cx, &prev, 8) + 84;
    else if (!jb_ibits(A, cx, &prev, 1)) v = jb_ibits(A, cx, &prev, 12) + 340;
    else v = jb_ibits(A, cx, &prev, 32) + 4436;
    if (v > 0x7FFFFFFFu) v = 0x7FFFFFFFu;
    if (!s) return (int32_t)v;
    if (v > 0) return -(int32_t)v;
    *oob = 1; return 0;
}
static uint32_t jb_iaid(jb_mq* A, uint8_t* cx, int len) {
    uint32_t prev = 1;
    for (int i = 0; i < len; i++) prev = (prev << 1) | (uint32_t)jb_bit(A, &cx[prev]);
    return prev - (1u << len);
}

/* ───────── Bitmaps ───────── */
typedef struct jb_res { uint32_t num; int kind; int n; jb_bm** bms; jb_bm* bm; uint8_t* cgb; uint8_t* cgr; struct jb_res* next; } jb_res;
typedef struct {
    pdf_rend* R;
    jb_bm page; int page_da; int page_def, page_op;
    jb_res* res;
    int unsup, err;
    uint32_t pdfW, pdfH;
} jb_dec;

static int jb_abbruch(jb_dec* J) {
    pdf_rend* R = J->R;
    if (R->abbruch) return 1;
    if (R->zeit && R->t_ende && (int32_t)(R->zeit() - R->t_ende) > 0) { R->abbruch = 1; R->warn |= PW_ZEIT; return 1; }
    return 0;
}
static jb_bm* jb_neu(jb_dec* J, int w, int h) {
    if (w < 0 || h < 0 || (w > 0 && h > 0 && (uint64_t)w * (uint64_t)h > (1ull << 28))) return 0;
    size_t st = ((size_t)w + 7) >> 3, n = st * (size_t)h;
    jb_bm* b = (jb_bm*)pdf_ar_alloc(J->R, sizeof(jb_bm) + n + 16);
    if (!b) return 0;
    b->w = w; b->h = h; b->st = st; b->d = (uint8_t*)(b + 1);
    for (size_t i = 0; i < n + 16; i++) b->d[i] = 0;
    return b;
}
static inline int jb_px(const jb_bm* b, int x, int y) {
    if ((unsigned)x >= (unsigned)b->w || (unsigned)y >= (unsigned)b->h) return 0;
    return (b->d[(size_t)y * b->st + (size_t)(x >> 3)] >> (7 - (x & 7))) & 1;
}
static inline void jb_setpx(jb_bm* b, int x, int y, int v) {
    uint8_t* p = &b->d[(size_t)y * b->st + (size_t)(x >> 3)]; uint8_t m = (uint8_t)(0x80 >> (x & 7));
    if (v) *p |= m; else *p &= (uint8_t)~m;
}
/* src an (x,y) in dst einblenden; op: 0 OR, 1 AND, 2 XOR, 3 XNOR, 4 REPLACE */
static void jb_blit(jb_bm* dst, const jb_bm* src, int x, int y, int op) {
    for (int sy = 0; sy < src->h; sy++) {
        int dy = y + sy; if (dy < 0 || dy >= dst->h) continue;
        for (int sx = 0; sx < src->w; sx++) {
            int dx = x + sx; if (dx < 0 || dx >= dst->w) continue;
            int s = (src->d[(size_t)sy * src->st + (size_t)(sx >> 3)] >> (7 - (sx & 7))) & 1;
            uint8_t* p = &dst->d[(size_t)dy * dst->st + (size_t)(dx >> 3)]; uint8_t m = (uint8_t)(0x80 >> (dx & 7));
            int d = (*p & m) != 0, r;
            switch (op) { case 0: r = d | s; break; case 1: r = d & s; break; case 2: r = d ^ s; break; case 3: r = !(d ^ s); break; default: r = s; }
            if (r) *p |= m; else *p &= (uint8_t)~m;
        }
    }
}

/* ───────── Generische Region (6.2) ───────── */
static const uint16_t jb_sltp[4] = { 0x9B25, 0x0795, 0x00E5, 0x0195 };
static int jb_at_standard(int tmpl, const int8_t* at) {
    static const int8_t s0[8] = { 3, -1, -3, -1, 2, -2, -2, -2 };
    if (at[0] != (tmpl <= 1 ? 3 : 2) || at[1] != -1) return 0;
    if (tmpl == 0) { for (int i = 2; i < 8; i++) if (at[i] != s0[i]) return 0; }
    return 1;
}
/* Kontext fuer den langsamen Weg (beliebige AT-Pixel) */
static inline uint32_t jb_gctx_slow(const jb_bm* b, int tmpl, const int8_t* at, int x, int y) {
    uint32_t c;
    switch (tmpl) {
    case 0:
        c = (uint32_t)jb_px(b, x - 1, y) | (uint32_t)jb_px(b, x - 2, y) << 1 | (uint32_t)jb_px(b, x - 3, y) << 2 | (uint32_t)jb_px(b, x - 4, y) << 3
          | (uint32_t)jb_px(b, x + at[0], y + at[1]) << 4
          | (uint32_t)jb_px(b, x + 2, y - 1) << 5 | (uint32_t)jb_px(b, x + 1, y - 1) << 6 | (uint32_t)jb_px(b, x, y - 1) << 7 | (uint32_t)jb_px(b, x - 1, y - 1) << 8 | (uint32_t)jb_px(b, x - 2, y - 1) << 9
          | (uint32_t)jb_px(b, x + at[2], y + at[3]) << 10 | (uint32_t)jb_px(b, x + at[4], y + at[5]) << 11
          | (uint32_t)jb_px(b, x + 1, y - 2) << 12 | (uint32_t)jb_px(b, x, y - 2) << 13 | (uint32_t)jb_px(b, x - 1, y - 2) << 14
          | (uint32_t)jb_px(b, x + at[6], y + at[7]) << 15;
        break;
    case 1:
        c = (uint32_t)jb_px(b, x - 1, y) | (uint32_t)jb_px(b, x - 2, y) << 1 | (uint32_t)jb_px(b, x - 3, y) << 2
          | (uint32_t)jb_px(b, x + at[0], y + at[1]) << 3
          | (uint32_t)jb_px(b, x + 2, y - 1) << 4 | (uint32_t)jb_px(b, x + 1, y - 1) << 5 | (uint32_t)jb_px(b, x, y - 1) << 6 | (uint32_t)jb_px(b, x - 1, y - 1) << 7 | (uint32_t)jb_px(b, x - 2, y - 1) << 8
          | (uint32_t)jb_px(b, x + 2, y - 2) << 9 | (uint32_t)jb_px(b, x + 1, y - 2) << 10 | (uint32_t)jb_px(b, x, y - 2) << 11 | (uint32_t)jb_px(b, x - 1, y - 2) << 12;
        break;
    case 2:
        c = (uint32_t)jb_px(b, x - 1, y) | (uint32_t)jb_px(b, x - 2, y) << 1
          | (uint32_t)jb_px(b, x + at[0], y + at[1]) << 2
          | (uint32_t)jb_px(b, x + 1, y - 1) << 3 | (uint32_t)jb_px(b, x, y - 1) << 4 | (uint32_t)jb_px(b, x - 1, y - 1) << 5 | (uint32_t)jb_px(b, x - 2, y - 1) << 6
          | (uint32_t)jb_px(b, x + 1, y - 2) << 7 | (uint32_t)jb_px(b, x, y - 2) << 8 | (uint32_t)jb_px(b, x - 1, y - 2) << 9;
        break;
    default:
        c = (uint32_t)jb_px(b, x - 1, y) | (uint32_t)jb_px(b, x - 2, y) << 1 | (uint32_t)jb_px(b, x - 3, y) << 2 | (uint32_t)jb_px(b, x - 4, y) << 3
          | (uint32_t)jb_px(b, x + at[0], y + at[1]) << 4
          | (uint32_t)jb_px(b, x + 1, y - 1) << 5 | (uint32_t)jb_px(b, x, y - 1) << 6 | (uint32_t)jb_px(b, x - 1, y - 1) << 7 | (uint32_t)jb_px(b, x - 2, y - 1) << 8 | (uint32_t)jb_px(b, x - 3, y - 1) << 9;
    }
    return c;
}
/* bm vorbelegt mit 0. cx: Kontexte (65536 / 8192 / 1024 / 1024 Bytes). skip: optional. Rueckgabe 0 ok, 1 abgebrochen */
static int jb_generic(jb_dec* J, jb_mq* A, uint8_t* cx, jb_bm* bm, int tmpl, int tpgd, const int8_t* at, const jb_bm* skip) {
    int w = bm->w, h = bm->h, ltp = 0;
    int fast = !skip && jb_at_standard(tmpl, at);
    /* Fensterbreiten: aktuelle Zeile / Zeile y-1 / Zeile y-2 (Pixel links, rechtes Ende) */
    static const uint8_t curb[4] = { 4, 3, 2, 4 }, w1n[4] = { 7, 6, 5, 6 }, w2n[4] = { 5, 4, 3, 0 };
    static const int8_t w1hi[4] = { 3, 3, 2, 2 }, w2hi[4] = { 2, 2, 1, 0 };
    static const uint8_t w1sh[4] = { 4, 3, 2, 4 }, w2sh[4] = { 11, 9, 7, 0 };
    for (int y = 0; y < h; y++) {
        if ((y & 31) == 0 && jb_abbruch(J)) return 1;
        if (tpgd) {
            ltp ^= jb_bit(A, &cx[jb_sltp[tmpl]]);
            if (ltp) { if (y > 0) { for (size_t i = 0; i < bm->st; i++) bm->d[(size_t)y * bm->st + i] = bm->d[(size_t)(y - 1) * bm->st + i]; } continue; }
        }
        if (fast) {
            const uint8_t* r1 = y >= 1 ? bm->d + (size_t)(y - 1) * bm->st : 0;
            const uint8_t* r2 = y >= 2 ? bm->d + (size_t)(y - 2) * bm->st : 0;
            uint8_t* rc = bm->d + (size_t)y * bm->st;
            uint32_t cur = 0, v1 = 0, v2 = 0, m1 = (1u << w1n[tmpl]) - 1, m2 = w2n[tmpl] ? (1u << w2n[tmpl]) - 1 : 0, mc = (1u << curb[tmpl]) - 1;
            int h1 = w1hi[tmpl], h2 = w2hi[tmpl];
            for (int p = 0; p <= h1; p++) if (r1 && p < w) v1 |= (uint32_t)((r1[p >> 3] >> (7 - (p & 7))) & 1) << (h1 - p);
            if (r2 && w2n[tmpl]) for (int p = 0; p <= h2; p++) if (p < w) v2 |= (uint32_t)((r2[p >> 3] >> (7 - (p & 7))) & 1) << (h2 - p);
            int sh1 = w1sh[tmpl], sh2 = w2sh[tmpl];
            for (int x = 0; x < w; x++) {
                uint32_t c = (cur & mc) | (v1 << sh1) | (v2 << sh2);
                int b = jb_bit(A, &cx[c]);
                if (b) rc[x >> 3] |= (uint8_t)(0x80 >> (x & 7));
                cur = (cur << 1) | (uint32_t)b;
                int nx1 = x + 1 + h1, nx2 = x + 1 + h2;
                v1 = ((v1 << 1) | ((r1 && nx1 < w) ? (uint32_t)((r1[nx1 >> 3] >> (7 - (nx1 & 7))) & 1) : 0)) & m1;
                if (m2) v2 = ((v2 << 1) | ((r2 && nx2 < w) ? (uint32_t)((r2[nx2 >> 3] >> (7 - (nx2 & 7))) & 1) : 0)) & m2;
            }
        } else {
            for (int x = 0; x < w; x++) {
                if (skip && jb_px(skip, x, y)) continue;
                uint32_t c = jb_gctx_slow(bm, tmpl, at, x, y);
                if (jb_bit(A, &cx[c])) jb_setpx(bm, x, y, 1);
            }
        }
    }
    return 0;
}

/* ───────── Verfeinerungsregion (6.3) ───────── */
static inline uint32_t jb_rctx(const jb_bm* b, const jb_bm* ref, int tmpl, const int8_t* at, int x, int y, int dx, int dy) {
    int rx = x - dx, ry = y - dy;
    if (tmpl == 0) {
        return (uint32_t)jb_px(b, x - 1, y) | (uint32_t)jb_px(b, x + 1, y - 1) << 1 | (uint32_t)jb_px(b, x, y - 1) << 2
             | (uint32_t)jb_px(b, x + at[0], y + at[1]) << 3
             | (uint32_t)jb_px(ref, rx + 1, ry + 1) << 4 | (uint32_t)jb_px(ref, rx, ry + 1) << 5 | (uint32_t)jb_px(ref, rx - 1, ry + 1) << 6
             | (uint32_t)jb_px(ref, rx + 1, ry) << 7 | (uint32_t)jb_px(ref, rx, ry) << 8 | (uint32_t)jb_px(ref, rx - 1, ry) << 9
             | (uint32_t)jb_px(ref, rx + 1, ry - 1) << 10 | (uint32_t)jb_px(ref, rx, ry - 1) << 11
             | (uint32_t)jb_px(ref, rx + at[2], ry + at[3]) << 12;
    }
    return (uint32_t)jb_px(b, x - 1, y) | (uint32_t)jb_px(b, x + 1, y - 1) << 1 | (uint32_t)jb_px(b, x, y - 1) << 2 | (uint32_t)jb_px(b, x - 1, y - 1) << 3
         | (uint32_t)jb_px(ref, rx + 1, ry + 1) << 4 | (uint32_t)jb_px(ref, rx, ry + 1) << 5
         | (uint32_t)jb_px(ref, rx + 1, ry) << 6 | (uint32_t)jb_px(ref, rx, ry) << 7 | (uint32_t)jb_px(ref, rx - 1, ry) << 8
         | (uint32_t)jb_px(ref, rx, ry - 1) << 9;
}
/* cx: 8192 Bytes (Schablone 0) bzw. 1024 (Schablone 1). at: 4 Werte (nur Schablone 0) */
static int jb_refine(jb_dec* J, jb_mq* A, uint8_t* cx, jb_bm* bm, const jb_bm* ref, int dx, int dy, int tmpl, int tpgr, const int8_t* at) {
    int ltp = 0;
    for (int y = 0; y < bm->h; y++) {
        if ((y & 31) == 0 && jb_abbruch(J)) return 1;
        if (tpgr) ltp ^= jb_bit(A, &cx[tmpl == 0 ? 0x100 : 0x080]);
        for (int x = 0; x < bm->w; x++) {
            if (ltp) {
                int rx = x - dx, ry = y - dy, v = jb_px(ref, rx, ry), same = 1;
                for (int j = -1; j <= 1 && same; j++) for (int i = -1; i <= 1; i++) if (jb_px(ref, rx + i, ry + j) != v) { same = 0; break; }
                if (same) { if (v) jb_setpx(bm, x, y, 1); continue; }
            }
            uint32_t c = jb_rctx(bm, ref, tmpl, at, x, y, dx, dy);
            if (jb_bit(A, &cx[c])) jb_setpx(bm, x, y, 1);
        }
    }
    return 0;
}

/* ───────── Kontexte ───────── */
typedef struct {
    uint8_t iadh[512], iadw[512], iaex[512], iaai[512], iadt[512], iafs[512], iads[512], iait[512], iari[512], iardw[512], iardh[512], iardx[512], iardy[512];
    uint8_t* iaid; int idlen;
} jb_ic;
static int jb_ic_neu(jb_dec* J, jb_ic* ic, int codelen) {
    uint8_t* p = (uint8_t*)ic;
    for (size_t i = 0; i < sizeof(jb_ic); i++) p[i] = 0;
    ic->idlen = codelen;
    size_t n = (size_t)2 << (codelen > 24 ? 24 : codelen);
    ic->iaid = (uint8_t*)pdf_ar_alloc(J->R, n);
    if (!ic->iaid) return 0;
    for (size_t i = 0; i < n; i++) ic->iaid[i] = 0;
    return 1;
}
static int jb_log2c(uint32_t n) { int l = 0; while (((uint64_t)1 << l) < n) l++; return l; }
static size_t jb_gbn(int tmpl) { return tmpl == 0 ? 65536 : tmpl == 1 ? 8192 : 1024; }
static uint8_t* jb_zalloc(jb_dec* J, size_t n) {
    uint8_t* p = (uint8_t*)pdf_ar_alloc(J->R, n);
    if (p) for (size_t i = 0; i < n; i++) p[i] = 0;
    return p;
}

/* ───────── Textregion (6.4) ───────── */
typedef struct {
    int w, h, refine, strips, refcorner, transposed, combop, defpixel, dsoffset, rtemplate;
    int8_t rat[4];
    uint32_t ninst, nsyms; jb_bm** syms; int codelen;
} jb_tp;
/* dst: schon allokiert (w,h) und mit defpixel gefuellt. Rueckgabe 0 ok / 1 Fehler */
static int jb_text(jb_dec* J, jb_mq* A, jb_ic* ic, uint8_t* cgr, const jb_tp* P, jb_bm* dst) {
    int oob; int32_t v;
    v = jb_int(A, ic->iadt, &oob); int64_t stript = -(int64_t)v * P->strips;
    int64_t firsts = 0; uint32_t ninst = 0;
    while (ninst < P->ninst) {
        if (jb_abbruch(J)) return 1;
        v = jb_int(A, ic->iadt, &oob); stript += (int64_t)v * P->strips;
        int first = 1; int64_t curs = 0;
        for (;;) {
            if (first) { v = jb_int(A, ic->iafs, &oob); firsts += v; curs = firsts; first = 0; }
            else {
                v = jb_int(A, ic->iads, &oob);
                if (oob) break;
                curs += (int64_t)v + P->dsoffset;
            }
            if (ninst >= P->ninst) break;
            int64_t curt = P->strips == 1 ? 0 : jb_int(A, ic->iait, &oob);
            int64_t ti = stript + curt;
            uint32_t id = jb_iaid(A, ic->iaid, P->codelen);
            int ri = P->refine ? jb_int(A, ic->iari, &oob) : 0;
            jb_bm* ib = id < P->nsyms ? P->syms[id] : 0;
            size_t mark = J->R->arena_pos; int temp = 0;
            if (ri && ib) {
                int32_t rdw = jb_int(A, ic->iardw, &oob), rdh = jb_int(A, ic->iardh, &oob), rdx = jb_int(A, ic->iardx, &oob), rdy = jb_int(A, ic->iardy, &oob);
                int64_t nw = (int64_t)ib->w + rdw, nh = (int64_t)ib->h + rdh;
                if (nw < 0 || nh < 0 || nw > 65536 || nh > 65536) return 1;
                jb_bm* nb = jb_neu(J, (int)nw, (int)nh); if (!nb) return 1;
                if (jb_refine(J, A, cgr, nb, ib, (int)((rdw >> 1) + (int64_t)rdx), (int)((rdh >> 1) + (int64_t)rdy), P->rtemplate, 0, P->rat)) return 1;
                ib = nb; temp = 1;
            } else if (ri) {   /* Symbol fehlt: Verfeinerungswerte trotzdem lesen */
                jb_int(A, ic->iardw, &oob); jb_int(A, ic->iardh, &oob); jb_int(A, ic->iardx, &oob); jb_int(A, ic->iardy, &oob);
            }
            if (!ib) { J->err = 1; ninst++; continue; }
            int wi = ib->w, hi = ib->h;
            /* Ecken: 0 unten links, 1 oben links, 2 unten rechts, 3 oben rechts */
            if (!P->transposed && (P->refcorner == 2 || P->refcorner == 3)) curs += wi - 1;
            if (P->transposed && (P->refcorner == 0 || P->refcorner == 2)) curs += hi - 1;
            int64_t si = curs, x, y;
            if (!P->transposed) {
                x = (P->refcorner == 2 || P->refcorner == 3) ? si - wi + 1 : si;
                y = (P->refcorner == 0 || P->refcorner == 2) ? ti - hi + 1 : ti;
            } else {
                x = (P->refcorner == 2 || P->refcorner == 3) ? ti - wi + 1 : ti;
                y = (P->refcorner == 0 || P->refcorner == 2) ? si - hi + 1 : si;
            }
            if (x > -(1 << 24) && x < (1 << 24) && y > -(1 << 24) && y < (1 << 24)) jb_blit(dst, ib, (int)x, (int)y, P->combop);
            if (!P->transposed && (P->refcorner == 0 || P->refcorner == 1)) curs += wi - 1;
            if (P->transposed && (P->refcorner == 1 || P->refcorner == 3)) curs += hi - 1;
            if (temp) J->R->arena_pos = mark;
            ninst++;
        }
    }
    return 0;
}

/* ───────── Segmentverwaltung ───────── */
static inline uint32_t jb_be32(const uint8_t* p) { return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]; }
static inline uint32_t jb_be16(const uint8_t* p) { return ((uint32_t)p[0] << 8) | p[1]; }
static jb_res* jb_find(jb_dec* J, uint32_t num) { for (jb_res* r = J->res; r; r = r->next) if (r->num == num) return r; return 0; }
static jb_res* jb_res_neu(jb_dec* J, uint32_t num, int kind) {
    jb_res* r = (jb_res*)pdf_ar_alloc(J->R, sizeof(jb_res)); if (!r) return 0;
    r->num = num; r->kind = kind; r->n = 0; r->bms = 0; r->bm = 0; r->cgb = r->cgr = 0; r->next = J->res; J->res = r; return r;
}

typedef struct { int w, h, x, y, op; } jb_ri;
static int jb_regioninfo(const uint8_t* p, size_t n, jb_ri* ri) {
    if (n < 17) return 0;
    ri->w = (int)jb_be32(p); ri->h = (int)jb_be32(p + 4); ri->x = (int)jb_be32(p + 8); ri->y = (int)jb_be32(p + 12); ri->op = p[16] & 7;
    if (ri->w < 0 || ri->h < 0) return 0;
    return 1;
}
/* fertige Region: sofort in die Seite (immediate) oder als Zwischenregion ablegen */
static void jb_region_fertig(jb_dec* J, uint32_t num, int type_immediate, const jb_ri* ri, jb_bm* bm) {
    if (type_immediate) jb_blit(&J->page, bm, ri->x, ri->y, ri->op);
    else { jb_res* r = jb_res_neu(J, num, 3); if (r) r->bm = bm; }
}

/* Generische Region: p zeigt hinter die Regionsinfo */
static void jb_seg_generic(jb_dec* J, uint32_t num, int imm, const uint8_t* p, size_t n) {
    jb_ri ri; if (!jb_regioninfo(p, n, &ri) || n < 18) { J->err = 1; return; }
    int fl = p[17]; int mmr = fl & 1, tmpl = (fl >> 1) & 3, tpgd = (fl >> 3) & 1, ext = (fl >> 4) & 1;
    const uint8_t* d = p + 18; size_t dn = n - 18;
    int8_t at[8] = { 3, -1, -3, -1, 2, -2, -2, -2 };
    if (!mmr) {
        size_t nat = tmpl == 0 ? 8 : 2;
        if (ext && tmpl == 0) { J->unsup = 1; return; }
        if (dn < nat) { J->err = 1; return; }
        for (size_t i = 0; i < nat; i++) at[i] = (int8_t)d[i];
        d += nat; dn -= nat;
    }
    size_t mark = J->R->arena_pos;
    jb_bm* bm = jb_neu(J, ri.w, ri.h); if (!bm) { J->err = 1; return; }
    if (mmr) {
        int fe = 0; if (ri.w > 0 && ri.h > 0) pdf_ccitt(d, dn, -1, ri.w, ri.h, 1, 0, 0, bm->d, bm->st * (size_t)bm->h, &fe);
    } else {
        uint8_t* cx = jb_zalloc(J, jb_gbn(tmpl)); if (!cx) { J->err = 1; return; }
        jb_mq A; jb_mq_init(&A, d, dn);
        jb_generic(J, &A, cx, bm, tmpl, tpgd, at, 0);
    }
    jb_region_fertig(J, num, imm, &ri, bm);
    if (imm) J->R->arena_pos = mark;
}

/* Verfeinerungsregion */
static void jb_seg_refine(jb_dec* J, uint32_t num, int imm, const uint8_t* p, size_t n, const uint32_t* refs, int nref) {
    jb_ri ri; if (!jb_regioninfo(p, n, &ri) || n < 18) { J->err = 1; return; }
    int fl = p[17]; int tmpl = fl & 1, tpgr = (fl >> 1) & 1;
    const uint8_t* d = p + 18; size_t dn = n - 18; int8_t at[4] = { -1, -1, -1, -1 };
    if (tmpl == 0) { if (dn < 4) { J->err = 1; return; } for (int i = 0; i < 4; i++) at[i] = (int8_t)d[i]; d += 4; dn -= 4; }
    size_t mark = J->R->arena_pos;
    const jb_bm* ref = 0; int rdx = 0, rdy = 0; jb_bm* tmpref = 0;
    for (int i = 0; i < nref; i++) { jb_res* r = jb_find(J, refs[i]); if (r && r->kind == 3) { ref = r->bm; break; } }
    if (!ref) {   /* Bezug ist der entsprechende Ausschnitt der Seite */
        tmpref = jb_neu(J, ri.w, ri.h); if (!tmpref) { J->err = 1; return; }
        for (int y = 0; y < ri.h; y++) for (int x = 0; x < ri.w; x++) if (jb_px(&J->page, ri.x + x, ri.y + y)) jb_setpx(tmpref, x, y, 1);
        ref = tmpref;
    }
    jb_bm* bm = jb_neu(J, ri.w, ri.h); if (!bm) { J->err = 1; return; }
    uint8_t* cx = jb_zalloc(J, tmpl == 0 ? 8192 : 1024); if (!cx) { J->err = 1; return; }
    jb_mq A; jb_mq_init(&A, d, dn);
    jb_refine(J, &A, cx, bm, ref, rdx, rdy, tmpl, tpgr, at);
    if (imm) { jb_blit(&J->page, bm, ri.x, ri.y, ri.op); J->R->arena_pos = mark; }
    else { jb_res* r = jb_res_neu(J, num, 3); if (r) r->bm = bm; }
}

/* Symbolwoerterbuch (6.5) */
static void jb_seg_symdict(jb_dec* J, uint32_t num, const uint8_t* p, size_t n, const uint32_t* refs, int nref) {
    if (n < 10) { J->err = 1; return; }
    int fl = (int)jb_be16(p); p += 2; n -= 2;
    int huff = fl & 1, refagg = (fl >> 1) & 1, ctxused = (fl >> 8) & 1, ctxret = (fl >> 9) & 1, tmpl = (fl >> 10) & 3, rtmpl = (fl >> 12) & 1;
    if (huff) { J->unsup = 1; jb_res_neu(J, num, 1); return; }
    int8_t at[8] = { 3, -1, -3, -1, 2, -2, -2, -2 }, rat[4] = { -1, -1, -1, -1 };
    size_t nat = tmpl == 0 ? 8 : 2;
    if (n < nat) { J->err = 1; return; }
    for (size_t i = 0; i < nat; i++) at[i] = (int8_t)p[i];
    p += nat; n -= nat;
    if (refagg && !rtmpl) { if (n < 4) { J->err = 1; return; } for (int i = 0; i < 4; i++) rat[i] = (int8_t)p[i]; p += 4; n -= 4; }
    if (n < 8) { J->err = 1; return; }
    uint32_t nex = jb_be32(p), nnew = jb_be32(p + 4); p += 8; n -= 8;
    if (nnew > 1000000 || nex > 2000000) { J->err = 1; return; }
    /* Eingangssymbole */
    uint32_t nin = 0; jb_res* last = 0;
    for (int i = 0; i < nref; i++) { jb_res* r = jb_find(J, refs[i]); if (r && r->kind == 1) { nin += (uint32_t)r->n; last = r; } }
    jb_bm** all = (jb_bm**)pdf_ar_alloc(J->R, sizeof(jb_bm*) * ((size_t)nin + nnew + 1));
    if (!all) { J->err = 1; return; }
    uint32_t k = 0;
    for (int i = 0; i < nref; i++) { jb_res* r = jb_find(J, refs[i]); if (r && r->kind == 1) for (int j = 0; j < r->n; j++) all[k++] = r->bms[j]; }
    int codelen = jb_log2c(nin + nnew);
    jb_ic* ic = (jb_ic*)pdf_ar_alloc(J->R, sizeof(jb_ic)); if (!ic || !jb_ic_neu(J, ic, codelen)) { J->err = 1; return; }
    uint8_t* cgb = jb_zalloc(J, jb_gbn(tmpl)); uint8_t* cgr = jb_zalloc(J, rtmpl == 0 ? 8192 : 1024);
    if (!cgb || !cgr) { J->err = 1; return; }
    if (ctxused && last && last->cgb) { for (size_t i = 0; i < jb_gbn(tmpl); i++) cgb[i] = last->cgb[i]; if (last->cgr) for (size_t i = 0; i < (rtmpl == 0 ? 8192u : 1024u); i++) cgr[i] = last->cgr[i]; }
    jb_mq A; jb_mq_init(&A, p, n);
    int32_t hch = 0; uint32_t nd = 0; int oob, bad = 0;
    while (nd < nnew && !bad) {
        if (jb_abbruch(J)) { bad = 1; break; }
        int32_t dh = jb_int(&A, ic->iadh, &oob); int64_t h2 = (int64_t)hch + dh;
        if (h2 < 0 || h2 > 65535) { bad = 1; break; }
        hch = (int32_t)h2;
        int32_t sw = 0;
        for (;;) {
            int32_t dw = jb_int(&A, ic->iadw, &oob);
            if (oob) break;
            if (nd >= nnew) { bad = 1; break; }
            int64_t w2 = (int64_t)sw + dw;
            if (w2 < 0 || w2 > 65535) { bad = 1; break; }
            sw = (int32_t)w2;
            jb_bm* bm = jb_neu(J, sw, hch);
            if (!bm) { bad = 1; break; }
            if (!refagg) {
                if (sw > 0 && hch > 0 && jb_generic(J, &A, cgb, bm, tmpl, 0, at, 0)) { bad = 1; break; }
            } else {
                int32_t ninst = jb_int(&A, ic->iaai, &oob);
                if (ninst > 1) {
                    jb_tp tp; tp.w = sw; tp.h = hch; tp.refine = 1; tp.strips = 1; tp.refcorner = 1; tp.transposed = 0; tp.combop = 0; tp.defpixel = 0; tp.dsoffset = 0;
                    tp.rtemplate = rtmpl; for (int i = 0; i < 4; i++) tp.rat[i] = rat[i];
                    tp.ninst = (uint32_t)ninst; tp.syms = all; tp.nsyms = nin + nd; tp.codelen = codelen;
                    if (jb_text(J, &A, ic, cgr, &tp, bm)) { bad = 1; break; }
                } else if (ninst == 1) {
                    uint32_t id = jb_iaid(&A, ic->iaid, codelen);
                    int32_t rdx = jb_int(&A, ic->iardx, &oob), rdy = jb_int(&A, ic->iardy, &oob);
                    if (id >= nin + nd) { bad = 1; break; }
                    if (jb_refine(J, &A, cgr, bm, all[id], rdx, rdy, rtmpl, 0, rat)) { bad = 1; break; }
                }
            }
            all[nin + nd] = bm; nd++;
        }
    }
    /* Export-Flags */
    jb_res* r = jb_res_neu(J, num, 1); if (!r) { J->err = 1; return; }
    uint32_t total = nin + nd;
    if (bad) { J->err = 1; }
    jb_bm** ex = (jb_bm**)pdf_ar_alloc(J->R, sizeof(jb_bm*) * ((size_t)total + 1));
    if (!ex) { J->err = 1; return; }
    uint32_t ne = 0;
    if (!bad) {
        uint32_t idx = 0; int cur = 0;
        while (idx < total) {
            int32_t run = jb_int(&A, ic->iaex, &oob);
            if (oob || run < 0 || (uint32_t)run > total - idx) { J->err = 1; break; }
            if (cur) for (int32_t j = 0; j < run; j++) ex[ne++] = all[idx + (uint32_t)j];
            idx += (uint32_t)run; cur = !cur;
            if (run == 0 && idx >= total) break;
        }
    } else {   /* bei Fehler: alles Dekodierte exportieren, damit Text wenigstens teilweise erscheint */
        for (uint32_t j = nin; j < total; j++) ex[ne++] = all[j];
    }
    r->n = (int)ne; r->bms = ex;
    if (ctxret) { r->cgb = cgb; r->cgr = cgr; }
}

/* Musterwoerterbuch (6.7) */
static void jb_seg_patdict(jb_dec* J, uint32_t num, const uint8_t* p, size_t n) {
    if (n < 7) { J->err = 1; return; }
    int fl = p[0], mmr = fl & 1, tmpl = (fl >> 1) & 3; int pw = p[1], ph = p[2]; uint32_t gmax = jb_be32(p + 3);
    p += 7; n -= 7;
    if (pw == 0 || ph == 0 || gmax > 65535) { J->err = 1; return; }
    if (mmr) { J->unsup = 1; return; }
    int cw = (int)(gmax + 1) * pw;
    jb_bm* coll = jb_neu(J, cw, ph); if (!coll) { J->err = 1; return; }
    uint8_t* cx = jb_zalloc(J, jb_gbn(tmpl)); if (!cx) { J->err = 1; return; }
    int8_t at[8] = { (int8_t)-pw, 0, -3, -1, 2, -2, -2, -2 };
    jb_mq A; jb_mq_init(&A, p, n);
    jb_generic(J, &A, cx, coll, tmpl, 0, at, 0);
    jb_res* r = jb_res_neu(J, num, 2); if (!r) { J->err = 1; return; }
    r->bms = (jb_bm**)pdf_ar_alloc(J->R, sizeof(jb_bm*) * (gmax + 1)); if (!r->bms) { J->err = 1; return; }
    for (uint32_t i = 0; i <= gmax; i++) {
        jb_bm* b = jb_neu(J, pw, ph); if (!b) { J->err = 1; return; }
        for (int y = 0; y < ph; y++) for (int x = 0; x < pw; x++) if (jb_px(coll, (int)i * pw + x, y)) jb_setpx(b, x, y, 1);
        r->bms[i] = b;
    }
    r->n = (int)gmax + 1;
}

/* Halbtonregion (6.6) */
static void jb_seg_halftone(jb_dec* J, uint32_t num, int imm, const uint8_t* p, size_t n, const uint32_t* refs, int nref) {
    jb_ri ri; if (!jb_regioninfo(p, n, &ri) || n < 17 + 1 + 16 + 4) { J->err = 1; return; }
    int fl = p[17]; int mmr = fl & 1, tmpl = (fl >> 1) & 3, enskip = (fl >> 3) & 1, op = (fl >> 4) & 7, defpix = (fl >> 7) & 1;
    uint32_t gw = jb_be32(p + 18), gh = jb_be32(p + 22); int32_t gx = (int32_t)jb_be32(p + 26), gy = (int32_t)jb_be32(p + 30);
    int rx = (int)jb_be16(p + 34), ry = (int)jb_be16(p + 36);
    const uint8_t* d = p + 38; size_t dn = n - 38;
    if (mmr) { J->unsup = 1; return; }
    jb_res* pd = 0; for (int i = 0; i < nref; i++) { jb_res* r = jb_find(J, refs[i]); if (r && r->kind == 2) { pd = r; break; } }
    if (!pd || pd->n < 1) { J->err = 1; return; }
    if (gw == 0 || gh == 0 || (uint64_t)gw * gh > (1u << 26)) { J->err = 1; return; }
    size_t mark = J->R->arena_pos;
    jb_bm* bm = jb_neu(J, ri.w, ri.h); if (!bm) { J->err = 1; return; }
    if (defpix) for (size_t i = 0; i < bm->st * (size_t)bm->h; i++) bm->d[i] = 0xFF;
    int pw = pd->bms[0]->w, ph = pd->bms[0]->h;
    int bpp = jb_log2c((uint32_t)pd->n);
    /* Skip-Bitmap */
    jb_bm* skip = 0;
    if (enskip) {
        skip = jb_neu(J, (int)gw, (int)gh); if (!skip) { J->err = 1; return; }
        for (uint32_t m = 0; m < gh; m++) for (uint32_t nn = 0; nn < gw; nn++) {
            int64_t x = ((int64_t)gx + (int64_t)m * ry + (int64_t)nn * rx) >> 8, y = ((int64_t)gy + (int64_t)m * rx - (int64_t)nn * ry) >> 8;
            if (x + pw <= 0 || x >= ri.w || y + ph <= 0 || y >= ri.h) jb_setpx(skip, (int)nn, (int)m, 1);
        }
    }
    /* Graustufenbild: Bitebenen, MSB zuerst, Gray-Code */
    uint16_t* gray = (uint16_t*)pdf_ar_alloc(J->R, sizeof(uint16_t) * (size_t)gw * gh); if (!gray) { J->err = 1; return; }
    for (size_t i = 0; i < (size_t)gw * gh; i++) gray[i] = 0;
    uint8_t* cx = jb_zalloc(J, jb_gbn(tmpl)); if (!cx) { J->err = 1; return; }
    int8_t at[8] = { (int8_t)(tmpl <= 1 ? 3 : 2), -1, -3, -1, 2, -2, -2, -2 };
    jb_mq A; jb_mq_init(&A, d, dn);
    jb_bm* prev = 0;
    for (int j = bpp - 1; j >= 0; j--) {
        jb_bm* pl = jb_neu(J, (int)gw, (int)gh); if (!pl) { J->err = 1; return; }
        if (jb_generic(J, &A, cx, pl, tmpl, 0, at, skip)) { J->err = 1; break; }
        if (prev) for (size_t i = 0; i < pl->st * (size_t)pl->h; i++) pl->d[i] ^= prev->d[i];
        for (uint32_t m = 0; m < gh; m++) for (uint32_t nn = 0; nn < gw; nn++) if (jb_px(pl, (int)nn, (int)m)) gray[(size_t)m * gw + nn] |= (uint16_t)(1u << j);
        prev = pl;
    }
    for (uint32_t m = 0; m < gh; m++) for (uint32_t nn = 0; nn < gw; nn++) {
        int64_t x = ((int64_t)gx + (int64_t)m * ry + (int64_t)nn * rx) >> 8, y = ((int64_t)gy + (int64_t)m * rx - (int64_t)nn * ry) >> 8;
        uint32_t g = gray[(size_t)m * gw + nn]; if (g >= (uint32_t)pd->n) g = (uint32_t)pd->n - 1;
        if (x < -65536 || x > 1 << 24 || y < -65536 || y > 1 << 24) continue;
        jb_blit(bm, pd->bms[g], (int)x, (int)y, op);
    }
    jb_region_fertig(J, num, imm, &ri, bm);
    if (imm) J->R->arena_pos = mark;
}

/* Textregion-Segment */
static void jb_seg_text(jb_dec* J, uint32_t num, int imm, const uint8_t* p, size_t n, const uint32_t* refs, int nref) {
    jb_ri ri; if (!jb_regioninfo(p, n, &ri) || n < 17 + 2 + 4) { J->err = 1; return; }
    int fl = (int)jb_be16(p + 17); p += 19; n -= 19;
    int huff = fl & 1;
    jb_tp tp;
    tp.refine = (fl >> 1) & 1; tp.strips = 1 << ((fl >> 2) & 3); tp.refcorner = (fl >> 4) & 3; tp.transposed = (fl >> 6) & 1;
    tp.combop = (fl >> 7) & 3; tp.defpixel = (fl >> 9) & 1; tp.dsoffset = (fl >> 10) & 31; if (tp.dsoffset > 15) tp.dsoffset -= 32;
    tp.rtemplate = (fl >> 15) & 1;
    if (huff) { J->unsup = 1; return; }
    tp.rat[0] = tp.rat[1] = tp.rat[2] = tp.rat[3] = -1;
    if (tp.refine && !tp.rtemplate) { if (n < 4) { J->err = 1; return; } for (int i = 0; i < 4; i++) tp.rat[i] = (int8_t)p[i]; p += 4; n -= 4; }
    if (n < 4) { J->err = 1; return; }
    tp.ninst = jb_be32(p); p += 4; n -= 4;
    uint32_t ns = 0; for (int i = 0; i < nref; i++) { jb_res* r = jb_find(J, refs[i]); if (r && r->kind == 1) ns += (uint32_t)r->n; }
    size_t mark = J->R->arena_pos;
    jb_bm** syms = (jb_bm**)pdf_ar_alloc(J->R, sizeof(jb_bm*) * ((size_t)ns + 1)); if (!syms) { J->err = 1; return; }
    uint32_t k = 0; for (int i = 0; i < nref; i++) { jb_res* r = jb_find(J, refs[i]); if (r && r->kind == 1) for (int j = 0; j < r->n; j++) syms[k++] = r->bms[j]; }
    tp.syms = syms; tp.nsyms = ns; tp.codelen = jb_log2c(ns);
    tp.w = ri.w; tp.h = ri.h;
    jb_bm* bm = jb_neu(J, ri.w, ri.h); if (!bm) { J->err = 1; return; }
    if (tp.defpixel) for (size_t i = 0; i < bm->st * (size_t)bm->h; i++) bm->d[i] = 0xFF;
    jb_ic* ic = (jb_ic*)pdf_ar_alloc(J->R, sizeof(jb_ic)); if (!ic || !jb_ic_neu(J, ic, tp.codelen)) { J->err = 1; return; }
    uint8_t* cgr = jb_zalloc(J, tp.rtemplate == 0 ? 8192 : 1024); if (!cgr) { J->err = 1; return; }
    jb_mq A; jb_mq_init(&A, p, n);
    if (jb_text(J, &A, ic, cgr, &tp, bm)) J->err = 1;
    jb_region_fertig(J, num, imm, &ri, bm);
    if (imm) J->R->arena_pos = mark;
}

static void jb_seg_page(jb_dec* J, const uint8_t* p, size_t n) {
    if (n < 19) return;
    int fl = p[16]; J->page_def = (fl >> 2) & 1; J->page_op = (fl >> 3) & 3;
    if (J->page_def) for (size_t i = 0; i < J->page.st * (size_t)J->page.h; i++) J->page.d[i] = 0xFF;   /* Standardpixel schwarz (Puffer ist sonst schon 0) */
    J->page_da = 1;
}

/* Segmente eines eingebetteten Stroms der Reihe nach abarbeiten */
static void jb_strom(jb_dec* J, const uint8_t* p, size_t n) {
    size_t pos = 0;
    while (pos + 11 <= n) {
        uint32_t num = jb_be32(p + pos); int fl = p[pos + 4], type = fl & 63; pos += 5;
        uint32_t cnt = p[pos] >> 5;
        if (cnt == 7) { if (pos + 4 > n) return; cnt = jb_be32(p + pos) & 0x1FFFFFFF; pos += 4 + (cnt + 8) / 8; }
        else pos += 1;
        size_t rs = num <= 256 ? 1 : num <= 65536 ? 2 : 4;
        uint32_t refs[64]; int nref = 0;
        if (pos + (size_t)cnt * rs > n) return;
        for (uint32_t i = 0; i < cnt; i++) {
            uint32_t r = rs == 1 ? p[pos] : rs == 2 ? jb_be16(p + pos) : jb_be32(p + pos);
            if (nref < 64) refs[nref++] = r;
            pos += rs;
        }
        pos += (fl & 0x40) ? 4 : 1;
        if (pos + 4 > n) return;
        uint32_t dl = jb_be32(p + pos); pos += 4;
        size_t len;
        if (dl == 0xFFFFFFFFu) {   /* unbekannte Laenge (nur sofortige generische Region): Endmarke suchen */
            int mmr = pos + 18 <= n ? (p[pos + 17] & 1) : 0; len = 0;
            for (size_t i = pos + 18; i + 1 < n; i++) if (mmr ? (p[i] == 0 && p[i + 1] == 0) : (p[i] == 0xFF && p[i + 1] == 0xAC)) { len = i + 2 + 4 - pos; break; }
            if (!len || pos + len > n) len = n - pos;
        } else len = dl;
        if (pos + len > n) { len = n - pos; J->err = 1; }
        const uint8_t* d = p + pos;
        if (jb_abbruch(J)) return;
        switch (type) {
        case 0: jb_seg_symdict(J, num, d, len, refs, nref); break;
        case 4: case 6: case 7: jb_seg_text(J, num, type != 4, d, len, refs, nref); break;
        case 16: jb_seg_patdict(J, num, d, len); break;
        case 20: case 22: case 23: jb_seg_halftone(J, num, type != 20, d, len, refs, nref); break;
        case 36: case 38: case 39: jb_seg_generic(J, num, type != 36, d, len); break;
        case 40: case 42: case 43: jb_seg_refine(J, num, type != 40, d, len, refs, nref); break;
        case 48: jb_seg_page(J, d, len); break;
        case 49: case 50: case 51: case 52: case 53: case 62: break;
        default: break;
        }
        pos += len;
    }
}

static int pdf_jbig2_dekodieren(const uint8_t* data, size_t len, const uint8_t* globals, size_t gln, int W, int H, uint8_t* buf, size_t cap, pdf_rend* R) {
    if (W < 1 || H < 1) return -1;
    size_t st = ((size_t)W + 7) >> 3;
    if (cap < st * (size_t)H) return -1;
    jb_dec J; J.R = R; J.res = 0; J.unsup = J.err = 0; J.page_da = 0; J.page_def = 0; J.page_op = 0; J.pdfW = (uint32_t)W; J.pdfH = (uint32_t)H;
    J.page.w = W; J.page.h = H; J.page.st = st; J.page.d = buf;
    for (size_t i = 0; i < st * (size_t)H; i++) buf[i] = 0;
    if (globals && gln) jb_strom(&J, globals, gln);
    jb_strom(&J, data, len);
    /* PDF: 0 = schwarz -> invertieren */
    for (size_t i = 0; i < st * (size_t)H; i++) buf[i] = (uint8_t)~buf[i];
    if (J.unsup) { return 1; }
    if (J.err) return 1;
    return 0;
}

#endif
