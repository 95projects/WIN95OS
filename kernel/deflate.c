/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Deflate-Packer (RFC 1950/1951), Nov 2026.
 *
 * Gebraucht fuer Bilder in PDF-Dateien (/FlateDecode: Drucken und "Als PDF speichern" im Browser).
 * LZ77 mit Hash-Ketten (Fenster 32 KB, Kettenlaenge begrenzt) und festen Huffman-Codes (Blocktyp 1):
 * deutlich kleiner als ungepackt, einfach und schnell genug fuer Seitenbilder; dynamische Codes
 * (Typ 2) wuerden noch etwa 10-20 % sparen. Das Gegenstueck zum Entpacken ist inflate.c. */
#include "deflate.h"
#include "heap.h"
#include "string.h"

#define DF_FENSTER   32768
#define DF_HASH_BITS 15
#define DF_HASH      (1 << DF_HASH_BITS)
#define DF_KETTE     24            /* hoechstens so viele Vorgaenger pruefen */
#define DF_MIN       3
#define DF_MAX       258

struct df_bits { uint8_t* aus; uint32_t cap, pos; uint32_t puffer; int n; int voll; };

static void df_put(struct df_bits* b, uint32_t wert, int bits) {   /* LSB zuerst */
    b->puffer |= wert << b->n; b->n += bits;
    while (b->n >= 8) {
        if (b->pos < b->cap) b->aus[b->pos++] = (uint8_t)b->puffer; else b->voll = 1;
        b->puffer >>= 8; b->n -= 8;
    }
}
static uint32_t df_umkehren(uint32_t c, int len) { uint32_t r = 0; for (int i = 0; i < len; i++) { r = (r << 1) | (c & 1); c >>= 1; } return r; }
/* fester Huffman-Code eines Literal/Laengen-Symbols */
static void df_symbol(struct df_bits* b, int s) {
    if (s < 144) df_put(b, df_umkehren(0x30 + s, 8), 8);
    else if (s < 256) df_put(b, df_umkehren(0x190 + (s - 144), 9), 9);
    else if (s < 280) df_put(b, df_umkehren(s - 256, 7), 7);
    else df_put(b, df_umkehren(0xC0 + (s - 280), 8), 8);
}
static const uint16_t df_lbasis[29] = { 3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258 };
static const uint8_t  df_lext[29]   = { 0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0 };
static const uint16_t df_dbasis[30] = { 1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577 };
static const uint8_t  df_dext[30]   = { 0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13 };

static void df_paar(struct df_bits* b, int len, int dist) {
    int i = 28; while (df_lbasis[i] > len) i--;
    df_symbol(b, 257 + i);
    if (df_lext[i]) df_put(b, (uint32_t)(len - df_lbasis[i]), df_lext[i]);
    int d = 29; while (df_dbasis[d] > dist) d--;
    df_put(b, df_umkehren((uint32_t)d, 5), 5);
    if (df_dext[d]) df_put(b, (uint32_t)(dist - df_dbasis[d]), df_dext[d]);
}

static uint32_t df_hash(const uint8_t* p) { return ((uint32_t)p[0] << 10 ^ (uint32_t)p[1] << 5 ^ p[2]) & (DF_HASH - 1); }

int zlib_packen(const uint8_t* ein, uint32_t n, uint8_t* aus, uint32_t cap) {
    if (!aus || cap < 8) return -1;
    int32_t* kopf = (int32_t*)kmalloc(DF_HASH * sizeof(int32_t));
    int32_t* vor = (int32_t*)kmalloc(DF_FENSTER * sizeof(int32_t));
    if (!kopf || !vor) { if (kopf) kfree(kopf); if (vor) kfree(vor); return -1; }
    for (int i = 0; i < DF_HASH; i++) kopf[i] = -1;
    struct df_bits b = { aus, cap, 0, 0, 0, 0 };
    aus[b.pos++] = 0x78; aus[b.pos++] = 0x01;     /* zlib: Deflate, 32-KB-Fenster, schnellste Stufe */
    df_put(&b, 1, 1); df_put(&b, 1, 2);           /* letzter Block, feste Codes */
    uint32_t i = 0;
    while (i < n) {
        int best = 0, bdist = 0;
        if (i + DF_MIN <= n) {
            uint32_t h = df_hash(ein + i);
            int32_t k = kopf[h]; int kette = DF_KETTE;
            uint32_t maxl = n - i; if (maxl > DF_MAX) maxl = DF_MAX;
            while (k >= 0 && (int64_t)i - k <= DF_FENSTER && kette-- > 0) {
                if (ein[k + best] == ein[i + best] && ein[k] == ein[i]) {
                    uint32_t l = 0; while (l < maxl && ein[k + l] == ein[i + l]) l++;
                    if ((int)l > best) { best = (int)l; bdist = (int)(i - (uint32_t)k); if (l == maxl) break; }
                }
                int32_t nk = vor[k & (DF_FENSTER - 1)];
                if (nk >= k) break;
                k = nk;
            }
            vor[i & (DF_FENSTER - 1)] = kopf[h]; kopf[h] = (int32_t)i;
        }
        if (best >= DF_MIN) {
            df_paar(&b, best, bdist);
            for (uint32_t j = 1; j < (uint32_t)best; j++) {       /* auch die uebersprungenen Stellen eintragen */
                uint32_t q = i + j; if (q + DF_MIN > n) break;
                uint32_t h = df_hash(ein + q); vor[q & (DF_FENSTER - 1)] = kopf[h]; kopf[h] = (int32_t)q;
            }
            i += (uint32_t)best;
        } else { df_symbol(&b, ein[i]); i++; }
        if (b.voll) break;
    }
    df_symbol(&b, 256);
    if (b.n > 0) df_put(&b, 0, 8 - b.n);
    kfree(kopf); kfree(vor);
    uint32_t s1 = 1, s2 = 0;                        /* Adler-32 */
    for (uint32_t j = 0; j < n; ) { uint32_t m = n - j; if (m > 5552) m = 5552; while (m--) { s1 += ein[j++]; s2 += s1; } s1 %= 65521; s2 %= 65521; }
    uint32_t ad = (s2 << 16) | s1;
    for (int k = 3; k >= 0; k--) { if (b.pos < b.cap) b.aus[b.pos++] = (uint8_t)(ad >> (k * 8)); else b.voll = 1; }
    return b.voll ? -1 : (int)b.pos;
}
