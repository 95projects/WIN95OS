/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Deflate-Entpacker nach dem Verfahren von Mark Adlers "puff" (RFC 1951): kanonische Huffman-Tabellen als Zaehler/Symbol-Felder, bitweise dekodiert.
 * Klein statt schnell; fuer Web-Antworten reicht das (Huffman-Dekodierung ~20-40 MB/s auf einem modernen Kern). */
#include "inflate.h"

#define MAXBITS 15
#define MAXLCODES 286
#define MAXDCODES 30
#define MAXCODES (MAXLCODES + MAXDCODES)
#define FIXLCODES 288

struct huff { int16_t count[MAXBITS + 1]; int16_t symbol[MAXCODES + 2]; };

struct st {
    const uint8_t* ein; uint32_t ein_len, ein_pos;
    uint32_t bitbuf; int bitcnt;
    uint8_t* aus; uint32_t aus_cap, aus_len;
    int fehler;   /* -1 Datenfehler, 1 Ausgabe voll */
};

static int bits(struct st* s, int need) {
    uint32_t val = s->bitbuf;
    while (s->bitcnt < need) {
        if (s->ein_pos >= s->ein_len) { s->fehler = -1; return 0; }
        val |= (uint32_t)s->ein[s->ein_pos++] << s->bitcnt;
        s->bitcnt += 8;
    }
    s->bitbuf = val >> need;
    s->bitcnt -= need;
    return (int)(val & ((1u << need) - 1));
}

static int decode(struct st* s, const struct huff* h) {
    int code = 0, first = 0, index = 0;
    for (int len = 1; len <= MAXBITS; len++) {
        code |= bits(s, 1);
        if (s->fehler) return -1;
        int count = h->count[len];
        if (code - count < first) return h->symbol[index + (code - first)];
        index += count; first += count; first <<= 1; code <<= 1;
    }
    s->fehler = -1;
    return -1;
}

static int construct(struct huff* h, const int16_t* length, int n) {
    int offs[MAXBITS + 1];
    for (int len = 0; len <= MAXBITS; len++) h->count[len] = 0;
    for (int sym = 0; sym < n; sym++) h->count[length[sym]]++;
    if (h->count[0] == n) return 0;
    int left = 1;
    for (int len = 1; len <= MAXBITS; len++) { left <<= 1; left -= h->count[len]; if (left < 0) return left; }
    offs[1] = 0;
    for (int len = 1; len < MAXBITS; len++) offs[len + 1] = offs[len] + h->count[len];
    for (int sym = 0; sym < n; sym++) if (length[sym] != 0) h->symbol[offs[length[sym]]++] = (int16_t)sym;
    return left;
}

static const int16_t lens[29] = { 3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258 };
static const int16_t lext[29] = { 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0 };
static const int16_t dists[30] = { 1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577 };
static const int16_t dext[30] = { 0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13 };

static int codes(struct st* s, const struct huff* lencode, const struct huff* distcode) {
    for (;;) {
        int symbol = decode(s, lencode);
        if (symbol < 0) return -1;
        if (symbol < 256) {
            if (s->aus_len >= s->aus_cap) { s->fehler = 1; return 1; }
            s->aus[s->aus_len++] = (uint8_t)symbol;
        } else if (symbol == 256) {
            return 0;
        } else {
            symbol -= 257;
            if (symbol >= 29) { s->fehler = -1; return -1; }
            int len = lens[symbol] + bits(s, lext[symbol]);
            if (s->fehler) return -1;
            symbol = decode(s, distcode);
            if (symbol < 0) return -1;
            uint32_t dist = (uint32_t)(dists[symbol] + bits(s, dext[symbol]));
            if (s->fehler) return -1;
            if (dist > s->aus_len) { s->fehler = -1; return -1; }
            if (s->aus_len + (uint32_t)len > s->aus_cap) {   /* so viel wie passt, dann "voll" */
                while (s->aus_len < s->aus_cap) { s->aus[s->aus_len] = s->aus[s->aus_len - dist]; s->aus_len++; }
                s->fehler = 1; return 1;
            }
            while (len--) { s->aus[s->aus_len] = s->aus[s->aus_len - dist]; s->aus_len++; }
        }
    }
}

static int stored(struct st* s) {
    s->bitbuf = 0; s->bitcnt = 0;
    if (s->ein_pos + 4 > s->ein_len) { s->fehler = -1; return -1; }
    uint32_t len = s->ein[s->ein_pos] | ((uint32_t)s->ein[s->ein_pos + 1] << 8);
    uint32_t nlen = s->ein[s->ein_pos + 2] | ((uint32_t)s->ein[s->ein_pos + 3] << 8);
    s->ein_pos += 4;
    if (len != (~nlen & 0xFFFF)) { s->fehler = -1; return -1; }
    if (s->ein_pos + len > s->ein_len) { s->fehler = -1; len = s->ein_len - s->ein_pos; }   /* abgebrochene Uebertragung: Rest nehmen */
    for (uint32_t i = 0; i < len; i++) {
        if (s->aus_len >= s->aus_cap) { s->fehler = 1; return 1; }
        s->aus[s->aus_len++] = s->ein[s->ein_pos++];
    }
    return s->fehler < 0 ? -1 : 0;
}

static struct huff g_fix_l, g_fix_d; static int g_fix_da = 0;
static int fixed(struct st* s) {
    if (!g_fix_da) {
        int16_t lengths[FIXLCODES]; int sym;
        for (sym = 0; sym < 144; sym++) lengths[sym] = 8;
        for (; sym < 256; sym++) lengths[sym] = 9;
        for (; sym < 280; sym++) lengths[sym] = 7;
        for (; sym < FIXLCODES; sym++) lengths[sym] = 8;
        construct(&g_fix_l, lengths, FIXLCODES);
        for (sym = 0; sym < MAXDCODES; sym++) lengths[sym] = 5;
        construct(&g_fix_d, lengths, MAXDCODES);
        g_fix_da = 1;
    }
    return codes(s, &g_fix_l, &g_fix_d);
}

static int dynamic(struct st* s) {
    static const int16_t order[19] = { 16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15 };
    int16_t lengths[MAXCODES];
    struct huff lencode, distcode;
    int nlen = bits(s, 5) + 257, ndist = bits(s, 5) + 1, ncode = bits(s, 4) + 4;
    if (s->fehler) return -1;
    if (nlen > MAXLCODES || ndist > MAXDCODES) { s->fehler = -1; return -1; }
    int index;
    for (index = 0; index < ncode; index++) lengths[order[index]] = (int16_t)bits(s, 3);
    for (; index < 19; index++) lengths[order[index]] = 0;
    if (s->fehler) return -1;
    if (construct(&lencode, lengths, 19) != 0) { s->fehler = -1; return -1; }
    index = 0;
    while (index < nlen + ndist) {
        int symbol = decode(s, &lencode);
        if (symbol < 0) return -1;
        if (symbol < 16) lengths[index++] = (int16_t)symbol;
        else {
            int len = 0, rep;
            if (symbol == 16) { if (index == 0) { s->fehler = -1; return -1; } len = lengths[index - 1]; rep = 3 + bits(s, 2); }
            else if (symbol == 17) rep = 3 + bits(s, 3);
            else rep = 11 + bits(s, 7);
            if (s->fehler) return -1;
            if (index + rep > nlen + ndist) { s->fehler = -1; return -1; }
            while (rep--) lengths[index++] = (int16_t)len;
        }
    }
    if (lengths[256] == 0) { s->fehler = -1; return -1; }
    int err = construct(&lencode, lengths, nlen);
    if (err && (err < 0 || nlen != lencode.count[0] + lencode.count[1])) { s->fehler = -1; return -1; }
    err = construct(&distcode, lengths + nlen, ndist);
    if (err && (err < 0 || ndist != distcode.count[0] + distcode.count[1])) { s->fehler = -1; return -1; }
    return codes(s, &lencode, &distcode);
}

static int deflate_roh(struct st* s) {
    int last;
    do {
        last = bits(s, 1);
        int type = bits(s, 2);
        if (s->fehler) return s->fehler;
        int err = type == 0 ? stored(s) : type == 1 ? fixed(s) : type == 2 ? dynamic(s) : (s->fehler = -1);
        if (err != 0) return s->fehler ? s->fehler : err;
    } while (!last);
    return 0;
}

int inflate_entpacken(const uint8_t* ein, uint32_t ein_len, uint8_t* aus, uint32_t aus_cap, uint32_t* aus_len, int modus) {
    struct st s; s.ein = ein; s.ein_len = ein_len; s.ein_pos = 0; s.bitbuf = 0; s.bitcnt = 0; s.aus = aus; s.aus_cap = aus_cap; s.aus_len = 0; s.fehler = 0;
    uint32_t start = 0;
    int ist_gzip = (ein_len >= 2 && ein[0] == 0x1F && ein[1] == 0x8B);
    int ist_zlib = (ein_len >= 2 && (ein[0] & 0x0F) == 8 && (((uint32_t)ein[0] << 8) | ein[1]) % 31 == 0);
    if (modus == 0 || (modus == 2 && ist_gzip)) {
        if (!ist_gzip || ein_len < 10) { *aus_len = 0; return -1; }
        uint8_t flg = ein[3]; start = 10;
        if (flg & 4) { if (start + 2 > ein_len) { *aus_len = 0; return -1; } start += 2 + (ein[start] | ((uint32_t)ein[start + 1] << 8)); }
        if (flg & 8) { while (start < ein_len && ein[start]) start++; start++; }
        if (flg & 16) { while (start < ein_len && ein[start]) start++; start++; }
        if (flg & 2) start += 2;
    } else if (ist_zlib && (modus == 1 || modus == 2)) {
        start = 2; if (ein[1] & 0x20) start += 4;
    }   /* sonst: rohes Deflate (manche Server schicken "deflate" ohne zlib-Kopf) */
    if (start > ein_len) { *aus_len = 0; return -1; }
    s.ein_pos = start;
    int r = deflate_roh(&s);
    *aus_len = s.aus_len;
    return r == 0 ? 0 : (r == 1 ? 1 : -1);
}
