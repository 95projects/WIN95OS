/* SPDX-License-Identifier: MPL-2.0
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Entropie-Decoder (Symboldecoder, Spezifikation 8.2) mit 64-Bit-Fenster. Bitgenau wie die Bit-fuer-Bit-Fassung der Spezifikation. */

#define EC_WIN 64

static void ec_refill(struct av1_ctx* c) {
    int cc = EC_WIN - c->ec_cnt - 24;
    uint64_t dif = c->ec_dif;
    const uint8_t* p = c->ec_pos;
    const uint8_t* e = c->ec_end;
    while (cc >= 0 && p < e) {
        dif ^= (uint64_t)(*p++) << cc;
        cc -= 8;
    }
    c->ec_dif = dif;
    c->ec_cnt = EC_WIN - cc - 24;
    c->ec_pos = p;
}

static void ec_init(struct av1_ctx* c, const uint8_t* d, int n) {
    c->ec_start = d;
    c->ec_pos = d;
    c->ec_end = d + n;
    c->ec_dif = ((uint64_t)1 << (EC_WIN - 1)) - 1;
    c->ec_rng = 0x8000;
    c->ec_cnt = -15;
    ec_refill(c);
}

static inline void ec_norm(struct av1_ctx* c, uint64_t dif, unsigned rng) {
    int d = 15 - FloorLog2(rng);
    c->ec_cnt -= d;
    c->ec_dif = ((dif + 1) << d) - 1;
    c->ec_rng = rng << d;
    if (c->ec_cnt < 0) ec_refill(c);
}

/* Ein Wahrscheinlichkeitswert ohne Anpassung: cdf hat n+1 Eintraege (n Symbole, am Ende der Zaehler) */
static inline int ec_sym_noadapt(struct av1_ctx* c, const uint16_t* cdf, int n) {
    unsigned val = (unsigned)(c->ec_dif >> (EC_WIN - 16));
    unsigned rng = c->ec_rng, r8 = rng >> 8;
    unsigned cur = rng, prev;
    int sym = -1;
    do {
        sym++;
        prev = cur;
        unsigned f = 32768u - cdf[sym];
        cur = (((r8 * (f >> 6)) >> 1)) + 4u * (unsigned)(n - sym - 1);
    } while (val < cur);
    ec_norm(c, c->ec_dif - ((uint64_t)cur << (EC_WIN - 16)), prev - cur);
    return sym;
}

static inline void ec_adapt(uint16_t* cdf, int n, int sym) {
    int cnt = cdf[n];
    /* FloorLog2(N) begrenzt auf 2: N=2->1, N=3->1, N>=4->2 */
    int rate = 3 + (cnt > 15) + (cnt > 31) + (n >= 4 ? 2 : 1);
    for (int i = 0; i < n - 1; i++) {
        int tmp = (i >= sym) ? 32768 : 0;
        if (tmp < cdf[i]) cdf[i] -= (uint16_t)((cdf[i] - tmp) >> rate);
        else cdf[i] += (uint16_t)((tmp - cdf[i]) >> rate);
    }
    cdf[n] += (cdf[n] < 32);
}

static inline int ec_sym(struct av1_ctx* c, uint16_t* cdf, int n) {
    int s = ec_sym_noadapt(c, cdf, n);
    if (c->ec_update) ec_adapt(cdf, n, s);
    return s;
}

static inline int ec_bool(struct av1_ctx* c) {
    unsigned val = (unsigned)(c->ec_dif >> (EC_WIN - 16));
    unsigned rng = c->ec_rng;
    unsigned v = ((rng >> 8) << 7) + 4;
    if (val < v) {
        /* Symbol 1: cur = 0, prev = v */
        ec_norm(c, c->ec_dif, v);
        return 1;
    }
    ec_norm(c, c->ec_dif - ((uint64_t)v << (EC_WIN - 16)), rng - v);
    return 0;
}

static inline int ec_lit(struct av1_ctx* c, int n) {
    int x = 0;
    for (int i = 0; i < n; i++) x = 2 * x + ec_bool(c);
    return x;
}
