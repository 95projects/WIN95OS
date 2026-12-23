/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "bt_sbc.h"
#include <string.h>

/* Prototypfilter (80 Koeffizienten, 8 Teilbaender) nach A2DP-Spezifikation, Q24, mit Vorzeichenwechsel je 16er-Block */
static const int32_t sbc_fenster[80] = {
    0, 2627, 5759, 9305, 13823, 19125, 24770, 29926,
    33753, 35295, 33463, 27121, 15136, -3000, -27678, -58673,
    94951, 134711, 175464, 213863, 245829, 266834, 272141, 257000,
    217050, 148605, 49058, -82473, -245625, -438051, -655572, -892335,
    1140833, 1392253, 1637043, 1865571, 2068036, 2235806, 2361452, 2439237,
    2465497, 2439237, 2361452, 2235806, 2068036, 1865571, 1637043, 1392253,
    -1140833, -892335, -655572, -438051, -245625, -82473, 49058, 148605,
    217050, 257000, 272141, 266834, 245829, 213863, 175464, 134711,
    -94951, -58673, -27678, -3000, 15136, 27121, 33463, 35295,
    33753, 29926, 24770, 19125, 13823, 9305, 5759, 2627
};

/* Kosinus-Matrix M[k][i] = cos((k+1/2)(i-4)pi/8), Q15 */
static const int32_t sbc_cosmat[8][16] = {
    { 23170, 27246, 30274, 32138, 32768, 32138, 30274, 27246, 23170, 18205, 12540, 6393, 0, -6393, -12540, -18205 },
    { -23170, -6393, 12540, 27246, 32768, 27246, 12540, -6393, -23170, -32138, -30274, -18205, 0, 18205, 30274, 32138 },
    { -23170, -32138, -12540, 18205, 32768, 18205, -12540, -32138, -23170, 6393, 30274, 27246, 0, -27246, -30274, -6393 },
    { 23170, -18205, -30274, 6393, 32768, 6393, -30274, -18205, 23170, 27246, -12540, -32138, 0, 32138, 12540, -27246 },
    { 23170, 18205, -30274, -6393, 32768, -6393, -30274, 18205, 23170, -27246, -12540, 32138, 0, -32138, 12540, 27246 },
    { -23170, 32138, -12540, -18205, 32768, -18205, -12540, 32138, -23170, -6393, 30274, -27246, 0, 27246, -30274, 6393 },
    { -23170, 6393, 12540, -27246, 32768, -27246, 12540, 6393, -23170, 32138, -30274, 18205, 0, -18205, 30274, -32138 },
    { 23170, -27246, 30274, -32138, 32768, -32138, 30274, -27246, 23170, -18205, 12540, -6393, 0, 6393, -12540, 18205 }
};

/* Bitzuteilung: Versatz je Teilband (8 Baender) fuer 16/32/44,1/48 kHz */
static const int8_t sbc_versatz8[4][8] = {
    { -3, 0, 0, 0, 0, 0, 1, 2 },
    { -4, 0, 0, 0, 0, 0, 1, 2 },
    { -4, 0, 0, 0, 0, 0, 1, 2 },
    { -4, 0, 0, 0, 0, 0, 1, 2 },
};

void bt_sbc_init(struct bt_sbc* e, int freq, int joint, int bitpool) {
    memset(e, 0, sizeof(*e));
    e->freq = (uint8_t)freq; e->joint = (uint8_t)(joint ? 1 : 0); e->bitpool = (uint8_t)bitpool;
}

int bt_sbc_frame_laenge(const struct bt_sbc* e) {
    int n = 4 + (4 * BT_SBC_BAENDER * 2) / 8;
    int bits = BT_SBC_BLOECKE * e->bitpool + (e->joint ? BT_SBC_BAENDER : 0);
    return n + (bits + 7) / 8;
}

static uint8_t crc8(const uint8_t* d, int n) {
    uint8_t crc = 0x0F;
    for (int i = 0; i < n; i++) {
        for (int b = 7; b >= 0; b--) {
            int bit = (d[i] >> b) & 1;
            if (((crc >> 7) & 1) ^ bit) crc = (uint8_t)((crc << 1) ^ 0x1D); else crc = (uint8_t)(crc << 1);
        }
    }
    return crc;
}

/* Analyse: 8 neue Abtastwerte je Kanal -> 8 Teilbandwerte (in PCM-Einheiten) */
static void analyse(int32_t* x, const int16_t* neu, int schritt, int32_t* s) {
    for (int i = 79; i >= 8; i--) x[i] = x[i - 8];
    for (int i = 0; i < 8; i++) x[7 - i] = neu[i * schritt];
    int64_t y[16];
    for (int i = 0; i < 16; i++) {
        int64_t sum = 0;
        for (int j = 0; j < 5; j++) sum += (int64_t)sbc_fenster[i + 16 * j] * x[i + 16 * j];
        y[i] = sum;                                   /* Q24 */
    }
    for (int k = 0; k < 8; k++) {
        int64_t sum = 0;
        for (int i = 0; i < 16; i++) sum += (int64_t)sbc_cosmat[k][i] * (y[i] >> 8);   /* Q16 * Q15 */
        sum += (int64_t)1 << 30;
        s[k] = (int32_t)(sum >> 31);                  /* Q31 -> ganze Einheiten */
    }
}

static int sf_von(int32_t m) {
    int sf = 0;
    while (sf < 15 && (2 << sf) < m) sf++;
    return sf;
}

struct bitw { uint8_t* p; int pos; };
static void bitput(struct bitw* w, uint32_t wert, int n) {
    for (int i = n - 1; i >= 0; i--) {
        if ((wert >> i) & 1) w->p[w->pos >> 3] |= (uint8_t)(0x80 >> (w->pos & 7));
        w->pos++;
    }
}

int bt_sbc_kodieren(struct bt_sbc* e, const int16_t* pcm, uint8_t* aus) {
    int32_t sb[BT_SBC_BLOECKE][2][8];
    for (int blk = 0; blk < BT_SBC_BLOECKE; blk++)
        for (int ch = 0; ch < 2; ch++)
            analyse(e->x[ch], pcm + blk * 8 * 2 + ch, 2, sb[blk][ch]);

    /* Skalenfaktoren */
    int sf[2][8], join[8] = {0};
    for (int ch = 0; ch < 2; ch++)
        for (int b = 0; b < 8; b++) {
            int32_t m = 0;
            for (int blk = 0; blk < BT_SBC_BLOECKE; blk++) { int32_t v = sb[blk][ch][b]; if (v < 0) v = -v; if (v > m) m = v; }
            sf[ch][b] = sf_von(m);
        }
    if (e->joint) {
        for (int b = 0; b < 7; b++) {
            int32_t mm = 0, ms = 0;
            for (int blk = 0; blk < BT_SBC_BLOECKE; blk++) {
                int32_t l = sb[blk][0][b], r = sb[blk][1][b];
                int32_t mid = (l + r) >> 1, sid = (l - r) >> 1;
                if (mid < 0) mid = -mid;
                if (sid < 0) sid = -sid;
                if (mid > mm) mm = mid;
                if (sid > ms) ms = sid;
            }
            int sm = sf_von(mm), ss = sf_von(ms);
            if (sm + ss < sf[0][b] + sf[1][b]) {
                join[b] = 1;
                sf[0][b] = sm; sf[1][b] = ss;
                for (int blk = 0; blk < BT_SBC_BLOECKE; blk++) {
                    int32_t l = sb[blk][0][b], r = sb[blk][1][b];
                    sb[blk][0][b] = (l + r) >> 1;
                    sb[blk][1][b] = (l - r) >> 1;
                }
            }
        }
    }

    /* Bitzuteilung (Loudness), Kanalpaar teilt sich den Bitpool */
    int bitneed[2][8], bits[2][8], max_bn = 0;
    const int8_t* vers = sbc_versatz8[e->freq & 3];
    for (int ch = 0; ch < 2; ch++)
        for (int b = 0; b < 8; b++) {
            if (sf[ch][b] == 0) bitneed[ch][b] = -5;
            else { int l = sf[ch][b] - vers[b]; bitneed[ch][b] = l > 0 ? l / 2 : l; }
            if (bitneed[ch][b] > max_bn) max_bn = bitneed[ch][b];
        }
    int bitcount = 0, slicecount = 0, bitslice = max_bn + 1, pool = e->bitpool;
    do {
        bitslice--;
        bitcount += slicecount;
        slicecount = 0;
        for (int ch = 0; ch < 2; ch++)
            for (int b = 0; b < 8; b++) {
                if (bitneed[ch][b] > bitslice + 1 && bitneed[ch][b] < bitslice + 16) slicecount++;
                else if (bitneed[ch][b] == bitslice + 1) slicecount += 2;
            }
    } while (bitcount + slicecount < pool);
    if (bitcount + slicecount == pool) { bitcount += slicecount; bitslice--; }
    for (int ch = 0; ch < 2; ch++)
        for (int b = 0; b < 8; b++) {
            if (bitneed[ch][b] < bitslice + 2) bits[ch][b] = 0;
            else { int v = bitneed[ch][b] - bitslice; bits[ch][b] = v > 16 ? 16 : v; }
        }
    { int ch = 0, b = 0;
      while (bitcount < pool && b < 8) {
          if (bits[ch][b] >= 2 && bits[ch][b] < 16) { bits[ch][b]++; bitcount++; }
          else if (bitneed[ch][b] == bitslice + 1 && pool > bitcount + 1) { bits[ch][b] = 2; bitcount += 2; }
          if (ch == 1) { ch = 0; b++; } else ch = 1;
      } }
    { int ch = 0, b = 0;
      while (bitcount < pool && b < 8) {
          if (bits[ch][b] < 16) { bits[ch][b]++; bitcount++; }
          if (ch == 1) { ch = 0; b++; } else ch = 1;
      } }

    /* Frame schreiben */
    int laenge = bt_sbc_frame_laenge(e);
    memset(aus, 0, (size_t)laenge);
    aus[0] = 0x9C;
    aus[1] = (uint8_t)(((e->freq & 3) << 6) | (3 << 4) | ((e->joint ? 3 : 2) << 2) | 0 /* Loudness */ | 1 /* 8 Baender */);
    aus[2] = (uint8_t)e->bitpool;
    struct bitw w = { aus, 32 };
    uint8_t crcbuf[16]; int crcn = 0;
    crcbuf[crcn++] = aus[1]; crcbuf[crcn++] = aus[2];
    if (e->joint) {
        uint8_t jb = 0;
        for (int b = 0; b < 8; b++) jb = (uint8_t)((jb << 1) | (b < 7 ? join[b] : 0));
        bitput(&w, jb, 8);
        crcbuf[crcn++] = jb;
    }
    for (int ch = 0; ch < 2; ch++)
        for (int b = 0; b < 8; b += 2) {
            bitput(&w, (uint32_t)sf[ch][b], 4); bitput(&w, (uint32_t)sf[ch][b + 1], 4);
            crcbuf[crcn++] = (uint8_t)((sf[ch][b] << 4) | sf[ch][b + 1]);
        }
    aus[3] = crc8(crcbuf, crcn);

    for (int blk = 0; blk < BT_SBC_BLOECKE; blk++)
        for (int ch = 0; ch < 2; ch++)
            for (int b = 0; b < 8; b++) {
                int nb = bits[ch][b];
                if (nb == 0) continue;
                int64_t levels = ((int64_t)1 << nb) - 1;
                int64_t q = (((int64_t)sb[blk][ch][b] + ((int64_t)2 << sf[ch][b])) * levels) >> (sf[ch][b] + 2);
                if (q < 0) q = 0;
                if (q > levels) q = levels;
                bitput(&w, (uint32_t)q, nb);
            }
    return laenge;
}
