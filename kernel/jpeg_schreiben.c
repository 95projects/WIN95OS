/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#pragma GCC optimize("O2")
#include "jpeg_schreiben.h"
#include "heap.h"
#include "string.h"

/* Baseline-JPEG-Kodierer (Nov 2026) fuer Druckauftraege an Drucker, die nur image/jpeg nehmen. Ganzzahlig (der Kernel
 * rechnet ohne Fliesskomma), 4:4:4, Qualitaet etwa 85. Huffman-Tabellen sind eigene, einfache Praefixcodes (DC: 12 Symbole
 * zu 4 Bit, AC: Symbole 0..254 zu 8 Bit) -- gueltig, aber etwa ein Drittel groesser als die Tabellen aus Anhang K. */
static const int T[8][8] = {
    { 2896, 2896, 2896, 2896, 2896, 2896, 2896, 2896 },
    { 4017, 3406, 2276, 799, -799, -2276, -3406, -4017 },
    { 3784, 1567, -1567, -3784, -3784, -1567, 1567, 3784 },
    { 3406, -799, -4017, -2276, 2276, 4017, 799, -3406 },
    { 2896, -2896, -2896, 2896, 2896, -2896, -2896, 2896 },
    { 2276, -4017, 799, 3406, -3406, -799, 4017, -2276 },
    { 1567, -3784, 3784, -1567, -1567, 3784, -3784, 1567 },
    { 799, -2276, 3406, -4017, 4017, -3406, 2276, -799 }
};
static const uint8_t QL[64] = { 16,11,10,16,24,40,51,61, 12,12,14,19,26,58,60,55, 14,13,16,24,40,57,69,56, 14,17,22,29,51,87,80,62,
    18,22,37,56,68,109,103,77, 24,35,55,64,81,104,113,92, 49,64,78,87,103,121,120,101, 72,92,95,98,112,100,103,99 };
static const uint8_t QC[64] = { 17,18,24,47,99,99,99,99, 18,21,26,66,99,99,99,99, 24,26,56,99,99,99,99,99, 47,66,99,99,99,99,99,99,
    99,99,99,99,99,99,99,99, 99,99,99,99,99,99,99,99, 99,99,99,99,99,99,99,99, 99,99,99,99,99,99,99,99 };
static const uint8_t ZZ[64] = { 0,1,8,16,9,2,3,10,17,24,32,25,18,11,4,5,12,19,26,33,40,48,41,34,27,20,13,6,7,14,21,28,
    35,42,49,56,57,50,43,36,29,22,15,23,30,37,44,51,58,59,52,45,38,31,39,46,53,60,61,54,47,55,62,63 };

struct jw { uint8_t* p; uint32_t n, cap; int fehler; uint32_t acc; int nb; };
static void jb(struct jw* j, uint8_t b) {
    if (j->fehler) return;
    if (j->n >= j->cap) {
        uint32_t neu = j->cap ? j->cap * 2 : 65536;
        uint8_t* q = (uint8_t*)kmalloc(neu); if (!q) { j->fehler = 1; return; }
        if (j->p) { memcpy(q, j->p, j->n); kfree(j->p); }
        j->p = q; j->cap = neu;
    }
    j->p[j->n++] = b;
}
static void j16(struct jw* j, int v) { jb(j, (uint8_t)(v >> 8)); jb(j, (uint8_t)v); }
static void jbits(struct jw* j, uint32_t v, int n) {
    j->acc = (j->acc << n) | (v & ((1u << n) - 1)); j->nb += n;
    while (j->nb >= 8) { uint8_t b = (uint8_t)(j->acc >> (j->nb - 8)); jb(j, b); if (b == 0xFF) jb(j, 0); j->nb -= 8; }
}
static int kat(int v) { if (v < 0) v = -v; int k = 0; while (v) { k++; v >>= 1; } return k; }

static void dct_block(const int* f, int* out) {   /* f: 64 Werte (-128..127), out: 64 Koeffizienten */
    int tmp[64];
    for (int y = 0; y < 8; y++) for (int u = 0; u < 8; u++) { int s = 0; for (int x = 0; x < 8; x++) s += f[y * 8 + x] * T[u][x]; tmp[y * 8 + u] = s >> 13; }
    for (int u = 0; u < 8; u++) for (int v = 0; v < 8; v++) { int s = 0; for (int y = 0; y < 8; y++) s += tmp[y * 8 + u] * T[v][y]; out[v * 8 + u] = s >> 13; }
}
static void block_kodieren(struct jw* j, const int* f, const uint8_t* q, int* dc_vor) {
    int c[64]; dct_block(f, c);
    int z[64];
    for (int i = 0; i < 64; i++) { int v = c[ZZ[i]], d = q[ZZ[i]]; z[i] = v >= 0 ? (v + d / 2) / d : -((-v + d / 2) / d); }
    int diff = z[0] - *dc_vor; *dc_vor = z[0];
    int k = kat(diff);
    jbits(j, (uint32_t)k, 4);
    if (k) jbits(j, (uint32_t)(diff < 0 ? diff - 1 : diff), k);
    int run = 0;
    for (int i = 1; i < 64; i++) {
        if (z[i] == 0) { run++; continue; }
        while (run > 15) { jbits(j, 0xF0, 8); run -= 16; }
        int s = kat(z[i]);
        jbits(j, (uint32_t)((run << 4) | s), 8);
        jbits(j, (uint32_t)(z[i] < 0 ? z[i] - 1 : z[i]), s);
        run = 0;
    }
    if (run) jbits(j, 0x00, 8);
}

int jpeg_kodieren(int w, int h, int grau, int dpi, jpeg_zeile_fn zeile, void* ctx, uint8_t** out, uint32_t* n) {
    *out = 0; *n = 0;
    if (w < 1 || h < 1 || w > 16000 || h > 16000) return -1;
    int bpp = grau ? 1 : 3;
    int w8 = (w + 7) & ~7, h8 = (h + 7) & ~7;
    uint8_t* rows = (uint8_t*)kmalloc((size_t)w8 * 8 * (size_t)bpp);
    uint8_t* line = (uint8_t*)kmalloc((size_t)w * (size_t)bpp);
    if (!rows || !line) { if (rows) kfree(rows); if (line) kfree(line); return -1; }
    struct jw j; memset(&j, 0, sizeof j);
    uint8_t ql[64], qc[64];
    for (int i = 0; i < 64; i++) { int a = (QL[i] * 30 + 50) / 100, b = (QC[i] * 30 + 50) / 100; ql[i] = (uint8_t)(a < 1 ? 1 : a > 255 ? 255 : a); qc[i] = (uint8_t)(b < 1 ? 1 : b > 255 ? 255 : b); }
    j16(&j, 0xFFD8);
    j16(&j, 0xFFE0); j16(&j, 16); jb(&j, 'J'); jb(&j, 'F'); jb(&j, 'I'); jb(&j, 'F'); jb(&j, 0); jb(&j, 1); jb(&j, 1); jb(&j, 1); j16(&j, dpi); j16(&j, dpi); jb(&j, 0); jb(&j, 0);
    j16(&j, 0xFFDB); j16(&j, 67); jb(&j, 0); for (int i = 0; i < 64; i++) jb(&j, ql[ZZ[i]]);
    if (!grau) { j16(&j, 0xFFDB); j16(&j, 67); jb(&j, 1); for (int i = 0; i < 64; i++) jb(&j, qc[ZZ[i]]); }
    j16(&j, 0xFFC0); j16(&j, grau ? 11 : 17); jb(&j, 8); j16(&j, h); j16(&j, w); jb(&j, grau ? 1 : 3);
    jb(&j, 1); jb(&j, 0x11); jb(&j, 0);
    if (!grau) { jb(&j, 2); jb(&j, 0x11); jb(&j, 1); jb(&j, 3); jb(&j, 0x11); jb(&j, 1); }
    j16(&j, 0xFFC4); j16(&j, 2 + 1 + 16 + 12); jb(&j, 0x00);
    for (int i = 1; i <= 16; i++) jb(&j, i == 4 ? 12 : 0);
    for (int i = 0; i < 12; i++) jb(&j, (uint8_t)i);
    j16(&j, 0xFFC4); j16(&j, 2 + 1 + 16 + 255); jb(&j, 0x10);
    for (int i = 1; i <= 16; i++) jb(&j, i == 8 ? 255 : 0);
    for (int i = 0; i < 255; i++) jb(&j, (uint8_t)i);
    j16(&j, 0xFFDA); j16(&j, grau ? 8 : 12); jb(&j, grau ? 1 : 3);
    jb(&j, 1); jb(&j, 0x00); if (!grau) { jb(&j, 2); jb(&j, 0x00); jb(&j, 3); jb(&j, 0x00); }
    jb(&j, 0); jb(&j, 63); jb(&j, 0);
    int dcy = 0, dcb = 0, dcr = 0;
    for (int by = 0; by < h8 && !j.fehler; by += 8) {
        for (int r = 0; r < 8; r++) {
            int y = by + r; if (y >= h) y = h - 1;
            if (by + r < h) zeile(ctx, by + r, line);
            memcpy(rows + (size_t)r * w8 * bpp, line, (size_t)w * bpp);
            for (int x = w; x < w8; x++) memcpy(rows + ((size_t)r * w8 + x) * bpp, line + (size_t)(w - 1) * bpp, (size_t)bpp);
        }
        for (int bx = 0; bx < w8; bx += 8) {
            int fy[64], fb[64], fr[64];
            for (int r = 0; r < 8; r++) for (int x = 0; x < 8; x++) {
                const uint8_t* p = rows + ((size_t)r * w8 + bx + x) * bpp;
                if (grau) fy[r * 8 + x] = p[0] - 128;
                else {
                    int R = p[0], G = p[1], B = p[2];
                    fy[r * 8 + x] = ((77 * R + 150 * G + 29 * B) >> 8) - 128;
                    fb[r * 8 + x] = ((-43 * R - 85 * G + 128 * B) >> 8);
                    fr[r * 8 + x] = ((128 * R - 107 * G - 21 * B) >> 8);
                }
            }
            block_kodieren(&j, fy, ql, &dcy);
            if (!grau) { block_kodieren(&j, fb, qc, &dcb); block_kodieren(&j, fr, qc, &dcr); }
        }
    }
    if (j.nb > 0) jbits(&j, 0x7F, 8 - j.nb);
    j16(&j, 0xFFD9);
    kfree(rows); kfree(line);
    if (j.fehler) { if (j.p) kfree(j.p); return -1; }
    *out = j.p; *n = j.n;
    return 0;
}
