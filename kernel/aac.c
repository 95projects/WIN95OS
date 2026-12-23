/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * Win95OS - AAC-LC-Decoder. Eigene Umsetzung nach ISO/IEC 14496-3 (Festkomma). Siehe aac.h.
 *
 * Zahlenformat: Spektralwerte und Zeitsignal als int32 mit 4 Nachkommabits (Q4), Fenster/Drehfaktoren Q30.
 * Zeitsignal ist am Ende direkt in 16-Bit-PCM-Einheiten (nach >> 4).
 */
#ifdef AAC_HOST
#include <stdlib.h>
#include <string.h>
#define A_ALLOC(n) calloc(1, (n))
#define A_FREE(p)  free(p)
#else
#include "heap.h"
#include "string.h"
static void* a_calloc(unsigned long n) { void* p = kmalloc(n); if (p) memset(p, 0, n); return p; }
#define A_ALLOC(n) a_calloc(n)
#define A_FREE(p)  kfree(p)
#endif
#include "aac.h"

extern const uint8_t aac_sp_len_1[], aac_sp_len_2[], aac_sp_len_3[], aac_sp_len_4[], aac_sp_len_5[], aac_sp_len_6[],
    aac_sp_len_7[], aac_sp_len_8[], aac_sp_len_9[], aac_sp_len_10[], aac_sp_len_11[];
extern const uint16_t aac_sp_code_1[], aac_sp_code_2[], aac_sp_code_3[], aac_sp_code_4[], aac_sp_code_5[], aac_sp_code_6[],
    aac_sp_code_7[], aac_sp_code_8[], aac_sp_code_9[], aac_sp_code_10[], aac_sp_code_11[];
extern const uint8_t aac_sf_len[];
extern const uint32_t aac_sf_code[];
extern const uint16_t* const aac_swb_long[12];
extern const uint8_t aac_swb_long_n[12];
extern const uint16_t* const aac_swb_short[12];
extern const uint8_t aac_swb_short_n[12];
extern const uint32_t aac_rates[12];
extern const int32_t aac_win_sine_long[], aac_win_sine_short[], aac_win_kbd_long[], aac_win_kbd_short[];
extern const uint32_t aac_pow43[];
extern const int32_t aac_tns_map3[], aac_tns_map4[];
extern const int32_t aac_tw_c_1024[], aac_tw_s_1024[], aac_fft_c_512[], aac_fft_s_512[];
extern const int32_t aac_tw_c_128[], aac_tw_s_128[], aac_fft_c_64[], aac_fft_s_64[];

#define NSFB 51
#define ONLY_LONG 0
#define LONG_START 1
#define EIGHT_SHORT 2
#define LONG_STOP 3
#define ZERO_HCB 0
#define NOISE_HCB 13
#define INTENSITY_HCB2 14
#define INTENSITY_HCB 15

static inline int imin(int a, int b) { return a < b ? a : b; }
static inline int imax(int a, int b) { return a > b ? a : b; }

/* ───────── Bitleser ───────── */
struct ab { const uint8_t* b; int n; int pos; int err; };   /* n in Bytes */
static inline int ab_bit(struct ab* r) {
    int p = r->pos++;
    if ((p >> 3) >= r->n) { r->err = 1; return 0; }
    return (r->b[p >> 3] >> (7 - (p & 7))) & 1;
}
static inline uint32_t ab_u(struct ab* r, int n) { uint32_t v = 0; while (n-- > 0) v = (v << 1) | (uint32_t)ab_bit(r); return v; }

/* ───────── Huffman-Baeume ───────── */
/* tree[2*knoten + bit]: > 0 naechster Knoten, < 0 Blatt (~symbol), 0 leer */
static int16_t tree_sp[11][2 * 300];
static int16_t tree_sf[2 * 130];
static int trees_ok;

static void baum_bauen(int16_t* tree, int n, const uint8_t* len, const uint32_t* code32, const uint16_t* code16) {
    int nodes = 1;
    for (int s = 0; s < n; s++) {
        uint32_t c = code32 ? code32[s] : code16[s];
        int l = len[s], node = 0;
        for (int i = l - 1; i >= 0; i--) {
            int bit = (int)((c >> i) & 1);
            int16_t* slot = &tree[node * 2 + bit];
            if (i == 0) { *slot = (int16_t)~s; }
            else {
                if (*slot == 0) *slot = (int16_t)nodes++;
                node = *slot;
            }
        }
    }
}
static void trees_init(void) {
    if (trees_ok) return;
    static const uint8_t* const L[11] = { aac_sp_len_1, aac_sp_len_2, aac_sp_len_3, aac_sp_len_4, aac_sp_len_5, aac_sp_len_6,
        aac_sp_len_7, aac_sp_len_8, aac_sp_len_9, aac_sp_len_10, aac_sp_len_11 };
    static const uint16_t* const C[11] = { aac_sp_code_1, aac_sp_code_2, aac_sp_code_3, aac_sp_code_4, aac_sp_code_5, aac_sp_code_6,
        aac_sp_code_7, aac_sp_code_8, aac_sp_code_9, aac_sp_code_10, aac_sp_code_11 };
    static const int N[11] = { 81, 81, 81, 81, 81, 81, 64, 64, 169, 169, 289 };
    for (int b = 0; b < 11; b++) baum_bauen(tree_sp[b], N[b], L[b], 0, C[b]);
    baum_bauen(tree_sf, 121, aac_sf_len, aac_sf_code, 0);
    trees_ok = 1;
}
static int huff(struct ab* r, const int16_t* tree) {
    int node = 0;
    for (int i = 0; i < 24; i++) {
        int v = tree[node * 2 + ab_bit(r)];
        if (v < 0) return ~v;
        if (v == 0) { r->err = 1; return 0; }
        node = v;
    }
    r->err = 1;
    return 0;
}

/* ───────── Zustand ───────── */
struct ics {
    int ws, shape, max_sfb, ngroups, glen[8], num_swb, nwin;
    const uint16_t* swb;
    int tns_max;
};
struct tns {
    int nfilt[8], len[8][3], order[8][3], dir[8][3];
    int32_t coef[8][3][20];   /* Q30 */
};
struct chan {
    struct ics ics;
    int gain;
    uint8_t cb[8][NSFB];
    int16_t sf[8][NSFB];
    int pulse, pulse_n, pulse_start, pulse_off[4], pulse_amp[4];
    int tns_present;
    struct tns tns;
    int prev_shape;
    int16_t q[1024];
    int32_t spec[1024];
    int32_t overlap[1024];
    int32_t out[1024];
};
struct aac {
    int ok, sr, aot, chcfg, nin, nout;
    uint32_t rate;
    uint32_t rnd;
    char errtext[96];
    struct chan* ch[8];
    int32_t* work;    /* 2048 + 2*512 + 2048 */
    uint8_t ms_used[8][NSFB];
};

static int fehler(struct aac* a, const char* t) {
    if (!a->errtext[0]) { int i = 0; while (t[i] && i < 95) { a->errtext[i] = t[i]; i++; } a->errtext[i] = 0; }
    return -1;
}

struct aac* aac_neu(void) {
    struct aac* a = (struct aac*)A_ALLOC(sizeof(struct aac));
    if (!a) return 0;
    a->work = (int32_t*)A_ALLOC(sizeof(int32_t) * (2048 + 1024 + 2048));
    if (!a->work) { A_FREE(a); return 0; }
    trees_init();
    return a;
}
void aac_frei(struct aac* a) {
    if (!a) return;
    for (int i = 0; i < 8; i++) A_FREE(a->ch[i]);
    A_FREE(a->work);
    A_FREE(a);
}
int aac_kanaele(const struct aac* a) { return a->nout; }
uint32_t aac_abtastrate(const struct aac* a) { return a->rate; }
const char* aac_fehlertext(const struct aac* a) { return a->errtext; }
void aac_zuruecksetzen(struct aac* a) {
    for (int i = 0; i < 8; i++) if (a->ch[i]) { memset(a->ch[i]->overlap, 0, sizeof a->ch[i]->overlap); a->ch[i]->prev_shape = 0; }
}

int aac_konfig(struct aac* a, const uint8_t* d, int n) {
    struct ab r = { d, n, 0, 0 };
    a->errtext[0] = 0; a->ok = 0;
    int aot = (int)ab_u(&r, 5);
    if (aot == 31) aot = 32 + (int)ab_u(&r, 6);
    int sr = (int)ab_u(&r, 4);
    uint32_t rate;
    if (sr == 15) { rate = ab_u(&r, 24); sr = -1; for (int i = 0; i < 12; i++) if (aac_rates[i] == rate) sr = i; if (sr < 0) return fehler(a, "Ungewoehnliche Abtastrate wird nicht unterstuetzt"); }
    else if (sr >= 12) return fehler(a, "Ungueltige Abtastrate");
    else rate = aac_rates[sr];
    int cc = (int)ab_u(&r, 4);
    if (aot == 5 || aot == 29) return fehler(a, "HE-AAC (SBR) wird nicht unterstuetzt");
    if (aot != 1 && aot != 2) return fehler(a, "Nur AAC-LC wird unterstuetzt");
    if (r.err) return fehler(a, "AudioSpecificConfig zu kurz");
    int frame960 = ab_bit(&r);
    if (frame960) return fehler(a, "960er Bloecke werden nicht unterstuetzt");
    ab_bit(&r);   /* dependsOnCoreCoder */
    ab_bit(&r);   /* extensionFlag */
    if (cc < 1 || cc > 7) return fehler(a, "Kanalanordnung wird nicht unterstuetzt");
    static const int nin[8] = { 0, 1, 2, 3, 4, 5, 6, 8 };
    a->aot = aot; a->sr = sr; a->rate = rate; a->chcfg = cc; a->nin = nin[cc]; a->nout = cc == 1 ? 1 : 2;
    for (int i = 0; i < a->nin; i++) {
        if (!a->ch[i]) { a->ch[i] = (struct chan*)A_ALLOC(sizeof(struct chan)); if (!a->ch[i]) return fehler(a, "Zu wenig Arbeitsspeicher"); }
    }
    a->rnd = 0x1234567u;
    a->ok = 1;
    return 0;
}

/* ───────── ics_info, Sektionen, Skalenfaktoren ───────── */
static int ics_info(struct aac* a, struct ab* r, struct ics* ic) {
    ab_bit(r);   /* reserved */
    ic->ws = (int)ab_u(r, 2);
    ic->shape = ab_bit(r);
    if (ic->ws == EIGHT_SHORT) {
        ic->max_sfb = (int)ab_u(r, 4);
        int g = (int)ab_u(r, 7);
        ic->ngroups = 1; ic->glen[0] = 1;
        for (int i = 0; i < 7; i++) {
            if ((g >> (6 - i)) & 1) ic->glen[ic->ngroups - 1]++;
            else { ic->glen[ic->ngroups++] = 1; }
        }
        ic->nwin = 8;
        ic->swb = aac_swb_short[a->sr]; ic->num_swb = aac_swb_short_n[a->sr];
        static const uint8_t tm[12] = { 9, 9, 10, 14, 14, 14, 14, 14, 14, 14, 14, 14 };
        ic->tns_max = tm[a->sr];
    } else {
        ic->max_sfb = (int)ab_u(r, 6);
        if (ab_bit(r)) return fehler(a, "Praediktion (AAC Main) wird nicht unterstuetzt");
        ic->ngroups = 1; ic->glen[0] = 1; ic->nwin = 1;
        ic->swb = aac_swb_long[a->sr]; ic->num_swb = aac_swb_long_n[a->sr];
        static const uint8_t tm[12] = { 31, 31, 34, 40, 42, 51, 46, 46, 42, 42, 42, 39 };
        ic->tns_max = tm[a->sr];
    }
    if (ic->max_sfb > ic->num_swb) return fehler(a, "Ungueltige Bandanzahl");
    return r->err ? fehler(a, "Datenstrom zu kurz") : 0;
}

static int section_data(struct aac* a, struct ab* r, struct chan* c) {
    struct ics* ic = &c->ics;
    int bits = ic->ws == EIGHT_SHORT ? 3 : 5, esc = (1 << bits) - 1;
    for (int g = 0; g < ic->ngroups; g++) {
        int k = 0;
        while (k < ic->max_sfb) {
            int cb = (int)ab_u(r, 4);
            if (cb == 12) return fehler(a, "Ungueltiges Codebuch");
            int len = 0, inc;
            do { inc = (int)ab_u(r, bits); len += inc; if (r->err) return fehler(a, "Datenstrom zu kurz"); } while (inc == esc);
            if (k + len > ic->max_sfb) return fehler(a, "Ungueltige Sektionslaenge");
            for (int i = 0; i < len; i++) c->cb[g][k + i] = (uint8_t)cb;
            k += len;
        }
        for (int i = ic->max_sfb; i < NSFB; i++) c->cb[g][i] = 0;
    }
    return 0;
}

static int scalefactor_data(struct aac* a, struct ab* r, struct chan* c) {
    struct ics* ic = &c->ics;
    int sf = c->gain, is = 0, noise = c->gain - 90, first_noise = 1;
    for (int g = 0; g < ic->ngroups; g++) {
        for (int s = 0; s < ic->max_sfb; s++) {
            int cb = c->cb[g][s];
            if (cb == ZERO_HCB) { c->sf[g][s] = 0; continue; }
            if (cb == INTENSITY_HCB || cb == INTENSITY_HCB2) {
                is += huff(r, tree_sf) - 60;
                if (is < -155 || is > 100) return fehler(a, "Ungueltige Intensitaetsposition");
                c->sf[g][s] = (int16_t)is;
            } else if (cb == NOISE_HCB) {
                if (first_noise) { noise += (int)ab_u(r, 9) - 256; first_noise = 0; }
                else noise += huff(r, tree_sf) - 60;
                c->sf[g][s] = (int16_t)noise;
            } else {
                sf += huff(r, tree_sf) - 60;
                if (sf < 0 || sf > 255) return fehler(a, "Ungueltiger Skalenfaktor");
                c->sf[g][s] = (int16_t)sf;
            }
            if (r->err) return fehler(a, "Datenstrom zu kurz");
        }
    }
    return 0;
}

static int tns_data(struct aac* a, struct ab* r, struct chan* c) {
    struct ics* ic = &c->ics; struct tns* t = &c->tns;
    int sh = ic->ws == EIGHT_SHORT;
    for (int w = 0; w < ic->nwin; w++) {
        t->nfilt[w] = (int)ab_u(r, sh ? 1 : 2);
        if (!t->nfilt[w]) continue;
        int res = ab_bit(r);
        for (int f = 0; f < t->nfilt[w]; f++) {
            t->len[w][f] = (int)ab_u(r, sh ? 4 : 6);
            t->order[w][f] = (int)ab_u(r, sh ? 3 : 5);
            if (t->order[w][f] > 20) return fehler(a, "Ungueltige TNS-Ordnung");
            if (t->order[w][f]) {
                t->dir[w][f] = ab_bit(r);
                int compress = ab_bit(r);
                int nb = res + 3 - compress;
                for (int i = 0; i < t->order[w][f]; i++) {
                    int v = (int)ab_u(r, nb);
                    if (v >= (1 << (nb - 1))) v -= 1 << nb;      /* vorzeichenbehaftet */
                    int idx = v + (1 << (res + 2));              /* Index in die Tabelle der urspruenglichen Breite */
                    t->coef[w][f][i] = res ? aac_tns_map4[idx] : aac_tns_map3[idx];
                }
            }
        }
    }
    return r->err ? fehler(a, "Datenstrom zu kurz") : 0;
}

/* ───────── Spektraldaten ───────── */
static int spektrum_block(struct aac* a, struct ab* r, int cb, int16_t* dst, int width) {
    const int16_t* tree = tree_sp[cb - 1];
    if (cb <= 4) {   /* Vierergruppen */
        int sgn = cb <= 2;
        for (int i = 0; i < width; i += 4) {
            int idx = huff(r, tree), v[4];
            if (sgn) { v[3] = idx % 3 - 1; v[2] = (idx / 3) % 3 - 1; v[1] = (idx / 9) % 3 - 1; v[0] = idx / 27 - 1; }
            else {
                v[3] = idx % 3; v[2] = (idx / 3) % 3; v[1] = (idx / 9) % 3; v[0] = idx / 27;
                for (int j = 0; j < 4; j++) if (v[j] && ab_bit(r)) v[j] = -v[j];
            }
            for (int j = 0; j < 4; j++) dst[i + j] = (int16_t)v[j];
            if (r->err) return fehler(a, "Datenstrom zu kurz");
        }
    } else {         /* Zweiergruppen */
        for (int i = 0; i < width; i += 2) {
            int idx = huff(r, tree), x, y;
            if (cb <= 6) { y = idx % 9 - 4; x = idx / 9 - 4; }
            else {
                int m = cb <= 8 ? 8 : cb <= 10 ? 13 : 17;
                x = idx / m; y = idx % m;
                if (x && ab_bit(r)) x = -x;
                if (y && ab_bit(r)) y = -y;
                if (cb == 11) {
                    for (int k = 0; k < 2; k++) {
                        int* p = k ? &y : &x;
                        if (*p == 16 || *p == -16) {
                            int sg = *p < 0, nb = 4;
                            while (ab_bit(r)) { nb++; if (nb > 13) return fehler(a, "Ungueltiger Escape-Wert"); }
                            int val = (1 << nb) + (int)ab_u(r, nb);
                            *p = sg ? -val : val;
                        }
                    }
                }
            }
            dst[i] = (int16_t)x; dst[i + 1] = (int16_t)y;
            if (r->err) return fehler(a, "Datenstrom zu kurz");
        }
    }
    return 0;
}

static int spektral_daten(struct aac* a, struct ab* r, struct chan* c) {
    struct ics* ic = &c->ics;
    memset(c->q, 0, sizeof c->q);
    int win0 = 0;
    for (int g = 0; g < ic->ngroups; g++) {
        for (int s = 0; s < ic->max_sfb; s++) {
            int cb = c->cb[g][s];
            if (cb == ZERO_HCB || cb >= NOISE_HCB) continue;
            int off = ic->swb[s], width = ic->swb[s + 1] - off;
            for (int w = 0; w < ic->glen[g]; w++) {
                int16_t* dst = c->q + (ic->nwin == 8 ? (win0 + w) * 128 : 0) + off;
                if (spektrum_block(a, r, cb, dst, width) < 0) return -1;
            }
        }
        win0 += ic->glen[g];
    }
    return 0;
}

/* ───────── Dequantisierung ───────── */
static const uint32_t mant_q30[4] = { 1073741824u, 1276901417u, 1518500250u, 1805811301u };   /* 2^(r/4) */
static inline int32_t deq(int q, int g) {   /* g = Skalenfaktor - 100; Ergebnis Q4 */
    int aq = q < 0 ? -q : q;
    if (aq > 8191) aq = 8191;
    int64_t v = ((int64_t)aac_pow43[aq] * mant_q30[g & 3]) >> 16;   /* Q14 * 2^(r/4) -> Q28 */
    int sh = (g >> 2) - 24;   /* Q28 -> Q4 */
    if (sh >= 0) { if (sh >= 30 || v > (((int64_t)1 << 28) >> sh)) v = (int64_t)1 << 28; else v <<= sh; }
    else { sh = -sh; v = sh > 40 ? 0 : (v + ((int64_t)1 << (sh - 1))) >> sh; }
    if (v > ((int64_t)1 << 28)) v = (int64_t)1 << 28;
    return q < 0 ? (int32_t)-v : (int32_t)v;
}
/* 2^(e/4) als Q16, e kann negativ sein */
static int64_t pow2q16(int e) {
    int sh = (e >> 2) + 16;
    int64_t v = ((int64_t)mant_q30[e & 3]) >> 14;   /* Q16 */
    if (sh >= 16) { sh -= 16; if (sh > 30) sh = 30; return v << sh; }
    sh = 16 - sh; return sh > 60 ? 0 : v >> sh;
}
static uint32_t isqrt64(uint64_t x) {
    uint64_t r = 0, bit = (uint64_t)1 << 62;
    while (bit > x) bit >>= 2;
    while (bit) { if (x >= r + bit) { x -= r + bit; r = (r >> 1) + bit; } else r >>= 1; bit >>= 2; }
    return (uint32_t)r;
}

static void dequant(struct aac* a, struct chan* c) {
    struct ics* ic = &c->ics;
    int win0 = 0;
    memset(c->spec, 0, sizeof c->spec);
    for (int g = 0; g < ic->ngroups; g++) {
        for (int s = 0; s < ic->max_sfb; s++) {
            int cb = c->cb[g][s];
            int off = ic->swb[s], width = ic->swb[s + 1] - off;
            if (cb == ZERO_HCB || cb == INTENSITY_HCB || cb == INTENSITY_HCB2) continue;
            for (int w = 0; w < ic->glen[g]; w++) {
                int base = (ic->nwin == 8 ? (win0 + w) * 128 : 0) + off;
                if (cb == NOISE_HCB) {
                    int16_t rv[128]; uint64_t e = 0;
                    for (int k = 0; k < width; k++) {
                        a->rnd = a->rnd * 1664525u + 1013904223u;
                        rv[k] = (int16_t)((int32_t)a->rnd >> 16);
                        e += (uint64_t)((int)rv[k] * (int)rv[k]);
                    }
                    uint32_t sq = isqrt64(e);
                    if (!sq) sq = 1;
                    /* Zielenergie 2^(nrg/2): Faktor 2^(nrg/4) * 16 (Q4) / sqrt(e) */
                    int64_t gain = pow2q16(c->sf[g][s]);   /* Q16 */
                    if (gain > ((int64_t)1 << 34)) gain = (int64_t)1 << 34;
                    for (int k = 0; k < width; k++) {
                        int64_t v = (int64_t)rv[k] * gain * 16;   /* Q16 */
                        v = v / (int64_t)sq;                      /* Q16, durch Wurzel geteilt */
                        v >>= 16;
                        if (v > ((int64_t)1 << 30)) v = (int64_t)1 << 30; else if (v < -((int64_t)1 << 30)) v = -((int64_t)1 << 30);
                        c->spec[base + k] = (int32_t)v;
                    }
                } else {
                    int gi = c->sf[g][s] - 100;
                    for (int k = 0; k < width; k++) { int q = c->q[base + k]; if (q) c->spec[base + k] = deq(q, gi); }
                }
            }
        }
        win0 += ic->glen[g];
    }
}

/* ───────── TNS ───────── */
static void tns_anwenden(struct chan* c) {
    struct ics* ic = &c->ics; struct tns* t = &c->tns;
    int mmm = imin(ic->tns_max, ic->max_sfb);
    for (int w = 0; w < ic->nwin; w++) {
        int bottom = ic->num_swb;
        for (int f = 0; f < t->nfilt[w]; f++) {
            int top = bottom;
            bottom = imax(0, top - t->len[w][f]);
            int order = t->order[w][f];
            if (!order) continue;
            int64_t lpc[20];
            for (int i = 0; i < order; i++) {
                int64_t r = (int64_t)(t->coef[w][f][i] >> 2);   /* Q28 */
                lpc[i] = r;
                for (int j = 0; j < ((i + 1) >> 1); j++) {
                    int64_t fv = lpc[j], b = lpc[i - 1 - j];
                    lpc[j] = fv + ((r * b) >> 28);
                    lpc[i - 1 - j] = b + ((r * fv) >> 28);
                }
            }
            int start = ic->swb[imin(bottom, mmm)], end = ic->swb[imin(top, mmm)];
            int size = end - start;
            if (size <= 0) continue;
            int inc = 1;
            if (t->dir[w][f]) { inc = -1; start = end - 1; }
            start += w * 128;
            for (int m = 0; m < size; m++, start += inc) {
                int64_t acc = 0;
                for (int i = 1; i <= imin(m, order); i++) acc += (int64_t)c->spec[start - i * inc] * lpc[i - 1];
                int64_t v = (int64_t)c->spec[start] - (acc >> 28);
                if (v > ((int64_t)1 << 30)) v = (int64_t)1 << 30; else if (v < -((int64_t)1 << 30)) v = -((int64_t)1 << 30);
                c->spec[start] = (int32_t)v;
            }
        }
    }
}

/* ───────── IMDCT / Fensterung ───────── */
static uint16_t rev512[512], rev64[64];
static int rev_ok;
static void rev_init(void) {
    if (rev_ok) return;
    for (int i = 0; i < 512; i++) { int v = 0; for (int b = 0; b < 9; b++) if (i & (1 << b)) v |= 1 << (8 - b); rev512[i] = (uint16_t)v; }
    for (int i = 0; i < 64; i++) { int v = 0; for (int b = 0; b < 6; b++) if (i & (1 << b)) v |= 1 << (5 - b); rev64[i] = (uint16_t)v; }
    rev_ok = 1;
}
static inline int32_t mulq30(int32_t x, int32_t w) { return (int32_t)(((int64_t)x * w + ((int64_t)1 << 29)) >> 30); }

/* X: M Spektralwerte (Q4), out: 2M Zeitwerte (Q4, ohne Fenster) */
static void imdct(const int32_t* X, int M, int32_t* out, int32_t* re, int32_t* im) {
    rev_init();
    int H = M / 2;
    const int32_t *tc = M == 1024 ? aac_tw_c_1024 : aac_tw_c_128, *ts = M == 1024 ? aac_tw_s_1024 : aac_tw_s_128;
    const int32_t *fc = M == 1024 ? aac_fft_c_512 : aac_fft_c_64, *fs = M == 1024 ? aac_fft_s_512 : aac_fft_s_64;
    const uint16_t* rv = M == 1024 ? rev512 : rev64;
    for (int k = 0; k < H; k++) {
        int32_t xr = X[2 * k], xi = X[M - 1 - 2 * k];
        int j = rv[k];
        re[j] = mulq30(xr, tc[k]) - mulq30(xi, ts[k]);
        im[j] = mulq30(xr, ts[k]) + mulq30(xi, tc[k]);
    }
    int step = H;
    for (int len = 2; len <= H; len <<= 1) {
        int half = len >> 1; step >>= 1;
        for (int i = 0; i < H; i += len) {
            for (int j = 0; j < half; j++) {
                int32_t wr = fc[j * step], wi = fs[j * step];
                int p = i + j, q = p + half;
                int32_t tr = mulq30(re[q], wr) - mulq30(im[q], wi), ti = mulq30(re[q], wi) + mulq30(im[q], wr);
                int32_t ur = re[p], ui = im[p];
                re[p] = (ur + tr) >> 1; im[p] = (ui + ti) >> 1;
                re[q] = (ur - tr) >> 1; im[q] = (ui - ti) >> 1;
            }
        }
    }
    /* Nachdrehung, Y = DCT-IV (skaliert 2/M); out = Y / 2 entfaltet */
    int h = M / 2;
    for (int k = 0; k < H; k++) {
        int32_t ur = mulq30(re[k], tc[k]) - mulq30(im[k], ts[k]);
        int32_t ui = mulq30(re[k], ts[k]) + mulq30(im[k], tc[k]);
        int32_t y0 = ur >> 1, y1 = -(ui >> 1);   /* Y[2k], Y[M-1-2k] */
        int n0 = 2 * k, n1 = M - 1 - 2 * k;
        /* Entfalten: x[n] = Y[h+n] (n<h); x[n] = -Y[3h-1-n] (h<=n<3h); x[n] = -Y[n-3h] (n>=3h) */
        int32_t y[2] = { y0, y1 }; int idx[2] = { n0, n1 };
        for (int t = 0; t < 2; t++) {
            int m = idx[t];
            if (m >= h) out[m - h] = y[t];
            if (m < h) out[3 * h + m] = -y[t];       /* n = m + 3h */
            out[3 * h - 1 - m] = -y[t];              /* n = 3h-1-m, gilt fuer m < 2h und liegt in [h,3h) */
        }
    }
}

static void fenster(struct chan* c, const int32_t* x, int32_t* tmp, int32_t* re, int32_t* im, int32_t* xs) {
    struct ics* ic = &c->ics;
    const int32_t* wlp = c->prev_shape ? aac_win_kbd_long : aac_win_sine_long;
    const int32_t* wlc = ic->shape ? aac_win_kbd_long : aac_win_sine_long;
    const int32_t* wsp = c->prev_shape ? aac_win_kbd_short : aac_win_sine_short;
    const int32_t* wsc = ic->shape ? aac_win_kbd_short : aac_win_sine_short;
    (void)re; (void)im; (void)xs;
    if (ic->ws == ONLY_LONG) {
        for (int n = 0; n < 1024; n++) { tmp[n] = mulq30(x[n], wlp[n]); tmp[1024 + n] = mulq30(x[1024 + n], wlc[1023 - n]); }
    } else if (ic->ws == LONG_START) {
        for (int n = 0; n < 1024; n++) tmp[n] = mulq30(x[n], wlp[n]);
        for (int n = 0; n < 448; n++) tmp[1024 + n] = x[1024 + n];
        for (int n = 0; n < 128; n++) tmp[1472 + n] = mulq30(x[1472 + n], wsc[127 - n]);
        for (int n = 0; n < 448; n++) tmp[1600 + n] = 0;
    } else {   /* LONG_STOP */
        for (int n = 0; n < 448; n++) tmp[n] = 0;
        for (int n = 0; n < 128; n++) tmp[448 + n] = mulq30(x[448 + n], wsp[n]);
        for (int n = 576; n < 1024; n++) tmp[n] = x[n];
        for (int n = 0; n < 1024; n++) tmp[1024 + n] = mulq30(x[1024 + n], wlc[1023 - n]);
    }
}

static void zeitbereich(struct aac* a, struct chan* c) {
    struct ics* ic = &c->ics;
    int32_t* tmp = a->work;             /* 2048 */
    int32_t* re = a->work + 2048;       /* 512 */
    int32_t* im = a->work + 2048 + 512; /* 512 */
    int32_t* x = a->work + 2048 + 1024; /* 2048 */
    if (ic->ws == EIGHT_SHORT) {
        const int32_t* wsp = c->prev_shape ? aac_win_kbd_short : aac_win_sine_short;
        const int32_t* wsc = ic->shape ? aac_win_kbd_short : aac_win_sine_short;
        memset(tmp, 0, sizeof(int32_t) * 2048);
        for (int w = 0; w < 8; w++) {
            imdct(c->spec + w * 128, 128, x, re, im);
            const int32_t* wl = w == 0 ? wsp : wsc;
            int32_t* d = tmp + 448 + w * 128;
            for (int n = 0; n < 128; n++) d[n] += mulq30(x[n], wl[n]);
            for (int n = 0; n < 128; n++) d[128 + n] += mulq30(x[128 + n], wsc[127 - n]);
        }
    } else {
        imdct(c->spec, 1024, x, re, im);
        fenster(c, x, tmp, re, im, x);
    }
    for (int n = 0; n < 1024; n++) { c->out[n] = c->overlap[n] + tmp[n]; c->overlap[n] = tmp[1024 + n]; }
    c->prev_shape = ic->shape;
}

/* ───────── Kanalelemente ───────── */
static int ics_lesen(struct aac* a, struct ab* r, struct chan* c, int common) {
    c->gain = (int)ab_u(r, 8);
    if (!common && ics_info(a, r, &c->ics) < 0) return -1;
    if (section_data(a, r, c) < 0) return -1;
    if (scalefactor_data(a, r, c) < 0) return -1;
    c->pulse = ab_bit(r);
    if (c->pulse) {
        if (c->ics.ws == EIGHT_SHORT) return fehler(a, "Pulse in kurzen Bloecken ist ungueltig");
        c->pulse_n = (int)ab_u(r, 2) + 1; c->pulse_start = (int)ab_u(r, 6);
        for (int i = 0; i < c->pulse_n; i++) { c->pulse_off[i] = (int)ab_u(r, 5); c->pulse_amp[i] = (int)ab_u(r, 4); }
        if (c->pulse_start >= c->ics.num_swb) return fehler(a, "Ungueltige Pulse");
    }
    c->tns_present = ab_bit(r);
    if (c->tns_present && tns_data(a, r, c) < 0) return -1;
    if (ab_bit(r)) return fehler(a, "Gain-Control (SSR) wird nicht unterstuetzt");
    if (r->err) return fehler(a, "Datenstrom zu kurz");
    if (spektral_daten(a, r, c) < 0) return -1;
    if (c->pulse) {
        int k = c->ics.swb[c->pulse_start];
        for (int i = 0; i < c->pulse_n; i++) {
            k += c->pulse_off[i];
            if (k >= 1024) return fehler(a, "Ungueltige Pulse");
            if (c->q[k] > 0) c->q[k] = (int16_t)(c->q[k] + c->pulse_amp[i]); else c->q[k] = (int16_t)(c->q[k] - c->pulse_amp[i]);
        }
    }
    dequant(a, c);
    return 0;
}

static inline int32_t clamp28(int64_t v) { return v > ((int64_t)1 << 28) ? (1 << 28) : v < -((int64_t)1 << 28) ? -(1 << 28) : (int32_t)v; }
static void ms_anwenden(struct chan* l, struct chan* r, const uint8_t ms[8][NSFB]) {
    struct ics* ic = &l->ics; int win0 = 0;
    for (int g = 0; g < ic->ngroups; g++) {
        for (int s = 0; s < ic->max_sfb; s++) {
            if (!ms[g][s] || l->cb[g][s] >= NOISE_HCB || r->cb[g][s] >= NOISE_HCB) continue;
            int off = ic->swb[s], width = ic->swb[s + 1] - off;
            for (int w = 0; w < ic->glen[g]; w++) {
                int base = (ic->nwin == 8 ? (win0 + w) * 128 : 0) + off;
                for (int k = 0; k < width; k++) {
                    int64_t m = l->spec[base + k], sd = r->spec[base + k];
                    l->spec[base + k] = clamp28(m + sd); r->spec[base + k] = clamp28(m - sd);
                }
            }
        }
        win0 += ic->glen[g];
    }
}
static void intensity_anwenden(struct chan* l, struct chan* r, const uint8_t ms[8][NSFB], int ms_present) {
    struct ics* ic = &l->ics; int win0 = 0;
    for (int g = 0; g < ic->ngroups; g++) {
        for (int s = 0; s < ic->max_sfb; s++) {
            int cb = r->cb[g][s];
            if (cb != INTENSITY_HCB && cb != INTENSITY_HCB2) continue;
            int sign = cb == INTENSITY_HCB ? 1 : -1;
            if (ms_present && ms[g][s]) sign = -sign;
            int64_t gain = pow2q16(-r->sf[g][s]);   /* 2^(-is/4), Q16 */
            int off = ic->swb[s], width = ic->swb[s + 1] - off;
            for (int w = 0; w < ic->glen[g]; w++) {
                int base = (ic->nwin == 8 ? (win0 + w) * 128 : 0) + off;
                for (int k = 0; k < width; k++) {
                    int64_t v = (int64_t)l->spec[base + k] * gain >> 16;
                    r->spec[base + k] = clamp28(sign < 0 ? -v : v);
                }
            }
        }
        win0 += ic->glen[g];
    }
}

static int kanal_fertig(struct aac* a, struct chan* c) {
    if (c->tns_present) tns_anwenden(c);
    for (int i = 0; i < 1024; i++) c->spec[i] = clamp28(c->spec[i]);
    zeitbereich(a, c);
    return 0;
}

static int sce(struct aac* a, struct ab* r, struct chan* c) {
    ab_u(r, 4);   /* element_instance_tag */
    if (ics_lesen(a, r, c, 0) < 0) return -1;
    return kanal_fertig(a, c);
}
static int cpe(struct aac* a, struct ab* r, struct chan* l, struct chan* rc) {
    ab_u(r, 4);
    int common = ab_bit(r), msp = 0;
    memset(a->ms_used, 0, sizeof a->ms_used);
    if (common) {
        if (ics_info(a, r, &l->ics) < 0) return -1;
        rc->ics = l->ics;
        msp = (int)ab_u(r, 2);
        if (msp == 3) return fehler(a, "Ungueltige M/S-Angabe");
        if (msp == 1) { for (int g = 0; g < l->ics.ngroups; g++) for (int s = 0; s < l->ics.max_sfb; s++) a->ms_used[g][s] = (uint8_t)ab_bit(r); }
        else if (msp == 2) { for (int g = 0; g < l->ics.ngroups; g++) for (int s = 0; s < l->ics.max_sfb; s++) a->ms_used[g][s] = 1; }
    }
    if (ics_lesen(a, r, l, common) < 0) return -1;
    if (ics_lesen(a, r, rc, common) < 0) return -1;
    if (common) {
        if (msp) ms_anwenden(l, rc, a->ms_used);
        intensity_anwenden(l, rc, a->ms_used, msp != 0);
    }
    kanal_fertig(a, l);
    return kanal_fertig(a, rc);
}

static int pce_ueberspringen(struct ab* r) {
    ab_u(r, 4); ab_u(r, 2); ab_u(r, 4);
    int nf = (int)ab_u(r, 4), ns = (int)ab_u(r, 4), nb = (int)ab_u(r, 4), nl = (int)ab_u(r, 2), na = (int)ab_u(r, 3), nc = (int)ab_u(r, 4);
    if (ab_bit(r)) ab_u(r, 4);
    if (ab_bit(r)) ab_u(r, 4);
    if (ab_bit(r)) ab_u(r, 3);
    for (int i = 0; i < nf + ns + nb; i++) ab_u(r, 5);
    for (int i = 0; i < nl; i++) ab_u(r, 4);
    for (int i = 0; i < na; i++) ab_u(r, 4);
    for (int i = 0; i < nc; i++) ab_u(r, 5);
    r->pos = (r->pos + 7) & ~7;
    int cm = (int)ab_u(r, 8);
    r->pos += cm * 8;
    return r->err ? -1 : 0;
}

int aac_dekodieren(struct aac* a, const uint8_t* d, int n, int16_t* pcm) {
    if (!a->ok) return -1;
    a->errtext[0] = 0;
    struct ab r = { d, n, 0, 0 };
    int nch = 0;
    for (;;) {
        int id = (int)ab_u(&r, 3);
        if (r.err) return fehler(a, "Datenstrom zu kurz");
        if (id == 7) break;
        if (id == 0 || id == 3) {
            if (nch >= a->nin) return fehler(a, "Zu viele Kanaele im Datenstrom");
            if (sce(a, &r, a->ch[nch]) < 0) return -1;
            nch++;
        } else if (id == 1) {
            if (nch + 2 > a->nin) return fehler(a, "Zu viele Kanaele im Datenstrom");
            if (cpe(a, &r, a->ch[nch], a->ch[nch + 1]) < 0) return -1;
            nch += 2;
        } else if (id == 2) return fehler(a, "Kopplungselemente werden nicht unterstuetzt");
        else if (id == 4) {
            ab_u(&r, 4);
            int al = ab_bit(&r), cnt = (int)ab_u(&r, 8);
            if (cnt == 255) cnt += (int)ab_u(&r, 8);
            if (al) r.pos = (r.pos + 7) & ~7;
            r.pos += cnt * 8;
        } else if (id == 5) {
            if (pce_ueberspringen(&r) < 0) return fehler(a, "Fehler im Programmkonfigurationselement");
        } else if (id == 6) {
            int cnt = (int)ab_u(&r, 4);
            if (cnt == 15) cnt += (int)ab_u(&r, 8) - 1;
            r.pos += cnt * 8;
        }
        if (r.err) return fehler(a, "Datenstrom zu kurz");
    }
    if (nch != a->nin) return fehler(a, "Kanalzahl stimmt nicht");
    /* Ausgabe */
    if (a->nin <= 2) {
        for (int i = 0; i < 1024; i++) for (int k = 0; k < a->nin; k++) {
            int32_t v = (a->ch[k]->out[i] + 8) >> 4;
            pcm[i * a->nin + k] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
        }
        return 1024;
    }
    /* Herunterrechnen auf Stereo: Anordnung C, L, R, [Ls, Rs | Cs], [LFE] */
    int ls = -1, rs = -1, cs = -1;
    if (a->chcfg == 3) { }
    else if (a->chcfg == 4) cs = 3;
    else if (a->chcfg == 5 || a->chcfg == 6) { ls = 3; rs = 4; }
    else if (a->chcfg == 7) { ls = 5; rs = 6; }
    for (int i = 0; i < 1024; i++) {
        int64_t lo = a->ch[1]->out[i], ro = a->ch[2]->out[i], c = a->ch[0]->out[i];
        int64_t cc = (c * 2896) >> 12;    /* 0,707 */
        lo += cc; ro += cc;
        if (ls >= 0) { lo += (a->ch[ls]->out[i] * 2896LL) >> 12; ro += (a->ch[rs]->out[i] * 2896LL) >> 12; }
        if (cs >= 0) { int64_t s = (a->ch[cs]->out[i] * 2896LL) >> 12; lo += s; ro += s; }
        /* Normierung 1 / (1 + 0,707 + 0,707) ~ 0,414 */
        lo = (lo * 1696) >> 12; ro = (ro * 1696) >> 12;
        int32_t vl = (int32_t)((lo + 8) >> 4), vr = (int32_t)((ro + 8) >> 4);
        pcm[i * 2] = (int16_t)(vl > 32767 ? 32767 : vl < -32768 ? -32768 : vl);
        pcm[i * 2 + 1] = (int16_t)(vr > 32767 ? 32767 : vr < -32768 ? -32768 : vr);
    }
    return 1024;
}
