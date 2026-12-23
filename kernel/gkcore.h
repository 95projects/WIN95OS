/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * gkcore.h — Kern der Geraeteverschluesselung (Festplatten > Verschluesselung).
 * Reiner Rechenkern ohne Kernel-Abhaengigkeit (auch am PC getestet: tools/gk_test.c, tools/gk_test.py):
 * AES-256, XTS, SHA-256, HMAC, PBKDF2, Kopf-Format, Schluesselhuelle, absturzfestes Umwandeln.
 *
 * Verfahren (kurz):
 *  - Ein ganzes FAT32-Laufwerk (Partition) wird sektorweise mit AES-256-XTS verschluesselt (Tweak = Sektornummer
 *    ab Partitionsanfang). Die Groesse aendert sich nicht.
 *  - Der Volumenschluessel (VMK, 64 Byte, zufaellig) steht nie im Klartext auf dem Datentraeger. Er liegt in bis zu
 *    drei "Schluesselfaechern" (Kennwort, Wiederherstellungsschluessel, Schluesseldatei) mit AES-256 verpackt; jeder
 *    Schluessel dafuer kommt aus PBKDF2-HMAC-SHA256 (GK_ITER Runden, eigenes Salz) und wird per HMAC geprueft.
 *  - Der Kopf liegt im unbenutzten Bereich vor der FAT (9 Sektoren ab "Basis": zwei Kopien + Journal).
 *    FAT32: Basis 16 (Reservebereich, mind. 32 reservierte Sektoren, Bereich nur Nullen).
 *    exFAT (Nov 2026): Basis direkt hinter den beiden Bootbereichen (24 Sektoren des Dateisystems, also 512-Byte-
 *    Sektor 24 bzw. 192 bei 4096 Byte pro Sektor); der Bereich bis zur FAT ist laut Spezifikation unbenutzt.
 *    Die Basis steht im Kopf (pad[0..3], 0 = 16 wie bei den ersten Koepfen); gesucht wird an 16, 24 und 192.
 *    Diese Sektoren bleiben unverschluesselt, alle anderen werden verschluesselt.
 *  - Umwandeln (Verschluesseln/Entschluesseln) arbeitet in Stuecken zu 896 Sektoren mit Journal (CRC je Sektor):
 *    bricht der Strom mitten in einem Stueck ab, entscheidet beim Fortsetzen der CRC, welche Sektoren schon fertig sind.
 * Grenzen (ehrlich): eigene Umsetzung ohne Fremdpruefung; geprueft mit Teststandards/Gegenrechnung (siehe Tests); 512-Byte-Sektoren;
 * ein halb geschriebener einzelner Sektor wird als unmoeglich angenommen; schuetzt nur Laufwerke, die gesperrt/ausgesteckt sind.
 */
#ifndef GKCORE_H
#define GKCORE_H

#include <stdint.h>
#pragma GCC diagnostic ignored "-Wunused-function"

#ifndef GK_ITER
#define GK_ITER      200000u
#endif
#define GK_BASIS_FAT32 16u       /* FAT32: Kopf A = 16, Kopf B = 17, Journal 18..24 */
#define GK_HDR_A(B)  (B)
#define GK_HDR_B(B)  ((B) + 1u)
#define GK_TAB(B)    ((B) + 2u)
#define GK_TAB_N     7u
#define GK_FREI_ENDE(B) ((B) + 9u)   /* erster Sektor hinter dem unverschluesselten Bereich */
#define GK_LUECKE    9u          /* Anzahl der unverschluesselten Sektoren */
#define GK_CHUNK     896u
#define GK_MINSEK    2048u

enum { GK_Z_FERTIG = 1, GK_Z_VERSCHL = 2, GK_Z_ENTSCHL = 3 };
enum { GK_S_KENNWORT = 1, GK_S_WIEDER = 2, GK_S_DATEI = 3 };
enum { GK_OK = 0, GK_E_IO = -1, GK_E_KEIN_KOPF = -2, GK_E_FALSCH = -3, GK_E_PLATZ = -4, GK_E_FORMAT = -5, GK_E_KLEIN = -6, GK_E_ZUSTAND = -7, GK_E_KOPF_DEFEKT = -8 };

typedef struct {
    void* ctx;
    int (*rd)(void* ctx, uint64_t rel, uint32_t n, void* buf);          /* Sektoren relativ zum Partitionsanfang, 0 = ok */
    int (*wr)(void* ctx, uint64_t rel, uint32_t n, const void* buf);
    int (*zufall)(void* buf, int n);                                    /* 0 = ok */
    uint32_t basis;                                                     /* erster Kopf-Sektor; 0 = suchen (16, 24, 192) */
} gk_io;

/* ───────── SHA-256 / HMAC / PBKDF2 ───────── */
typedef struct { uint32_t h[8]; uint8_t b[64]; uint32_t n; uint64_t len; } gk_sha;
static const uint32_t gk_K[64] = {
 0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
 0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
 0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
 0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2 };
#define GK_ROR(x, n) (((x) >> (n)) | ((x) << (32 - (n))))
static void gk_sha_blk(uint32_t* h, const uint8_t* p) {
    uint32_t w[64], a, b, c, d, e, f, g, hh;
    for (int i = 0; i < 16; i++) w[i] = ((uint32_t)p[i*4] << 24) | ((uint32_t)p[i*4+1] << 16) | ((uint32_t)p[i*4+2] << 8) | p[i*4+3];
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = GK_ROR(w[i-15], 7) ^ GK_ROR(w[i-15], 18) ^ (w[i-15] >> 3), s1 = GK_ROR(w[i-2], 17) ^ GK_ROR(w[i-2], 19) ^ (w[i-2] >> 10);
        w[i] = w[i-16] + s0 + w[i-7] + s1;
    }
    a = h[0]; b = h[1]; c = h[2]; d = h[3]; e = h[4]; f = h[5]; g = h[6]; hh = h[7];
    for (int i = 0; i < 64; i++) {
        uint32_t t1 = hh + (GK_ROR(e, 6) ^ GK_ROR(e, 11) ^ GK_ROR(e, 25)) + ((e & f) ^ (~e & g)) + gk_K[i] + w[i];
        uint32_t t2 = (GK_ROR(a, 2) ^ GK_ROR(a, 13) ^ GK_ROR(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
        hh = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
}
static void gk_sha_init(gk_sha* s) {
    static const uint32_t iv[8] = { 0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19 };
    for (int i = 0; i < 8; i++) s->h[i] = iv[i];
    s->n = 0; s->len = 0;
}
static void gk_sha_add(gk_sha* s, const uint8_t* d, uint32_t n) {
    s->len += n;
    while (n) {
        uint32_t t = 64 - s->n; if (t > n) t = n;
        for (uint32_t i = 0; i < t; i++) s->b[s->n + i] = d[i];
        s->n += t; d += t; n -= t;
        if (s->n == 64) { gk_sha_blk(s->h, s->b); s->n = 0; }
    }
}
static void gk_sha_end(gk_sha* s, uint8_t out[32]) {
    uint64_t bits = s->len * 8;
    uint8_t pad = 0x80; gk_sha_add(s, &pad, 1);
    pad = 0; while (s->n != 56) gk_sha_add(s, &pad, 1);
    uint8_t l[8]; for (int i = 0; i < 8; i++) l[i] = (uint8_t)(bits >> (56 - 8 * i));
    gk_sha_add(s, l, 8);
    for (int i = 0; i < 8; i++) { out[i*4] = (uint8_t)(s->h[i] >> 24); out[i*4+1] = (uint8_t)(s->h[i] >> 16); out[i*4+2] = (uint8_t)(s->h[i] >> 8); out[i*4+3] = (uint8_t)s->h[i]; }
}
static void gk_sha256(const uint8_t* d, uint32_t n, uint8_t out[32]) { gk_sha s; gk_sha_init(&s); gk_sha_add(&s, d, n); gk_sha_end(&s, out); }

typedef struct { gk_sha i, o; } gk_hmacx;
static void gk_hmac_init(gk_hmacx* m, const uint8_t* key, uint32_t kn) {
    uint8_t k[64] = {0};
    if (kn > 64) gk_sha256(key, kn, k); else for (uint32_t i = 0; i < kn; i++) k[i] = key[i];
    uint8_t p[64];
    for (int i = 0; i < 64; i++) p[i] = k[i] ^ 0x36;
    gk_sha_init(&m->i); gk_sha_add(&m->i, p, 64);
    for (int i = 0; i < 64; i++) p[i] = k[i] ^ 0x5c;
    gk_sha_init(&m->o); gk_sha_add(&m->o, p, 64);
}
static void gk_hmac_run(const gk_hmacx* m, const uint8_t* d, uint32_t n, uint8_t out[32]) {
    gk_sha s = m->i; uint8_t t[32];
    gk_sha_add(&s, d, n); gk_sha_end(&s, t);
    s = m->o; gk_sha_add(&s, t, 32); gk_sha_end(&s, out);
}
static void gk_hmac(const uint8_t* key, uint32_t kn, const uint8_t* d, uint32_t n, uint8_t out[32]) { gk_hmacx m; gk_hmac_init(&m, key, kn); gk_hmac_run(&m, d, n, out); }

static void gk_pbkdf2(const uint8_t* pw, uint32_t pn, const uint8_t* salt, uint32_t sn, uint32_t iter, uint8_t* out, uint32_t on) {
    gk_hmacx m; gk_hmac_init(&m, pw, pn);
    for (uint32_t blk = 1; on; blk++) {
        uint8_t sb[64 + 4]; uint32_t l = sn > 64 ? 64 : sn;
        for (uint32_t i = 0; i < l; i++) sb[i] = salt[i];
        sb[l] = (uint8_t)(blk >> 24); sb[l+1] = (uint8_t)(blk >> 16); sb[l+2] = (uint8_t)(blk >> 8); sb[l+3] = (uint8_t)blk;
        uint8_t u[32], t[32];
        gk_hmac_run(&m, sb, l + 4, u);
        for (int i = 0; i < 32; i++) t[i] = u[i];
        for (uint32_t r = 1; r < iter; r++) { uint8_t v[32]; gk_hmac_run(&m, u, 32, v); for (int i = 0; i < 32; i++) { u[i] = v[i]; t[i] ^= v[i]; } }
        uint32_t c = on > 32 ? 32 : on;
        for (uint32_t i = 0; i < c; i++) out[i] = t[i];
        out += c; on -= c;
    }
}

static uint32_t gk_crc32(const uint8_t* p, uint32_t n) {
    static uint32_t tab[256]; static int init;
    if (!init) { for (uint32_t i = 0; i < 256; i++) { uint32_t c = i; for (int k = 0; k < 8; k++) c = (c & 1) ? (c >> 1) ^ 0xEDB88320u : c >> 1; tab[i] = c; } init = 1; }
    uint32_t c = 0xFFFFFFFFu;
    for (uint32_t i = 0; i < n; i++) c = tab[(c ^ p[i]) & 255] ^ (c >> 8);
    return ~c;
}

/* ───────── AES-256 ───────── */
static uint8_t gk_sb[256], gk_isb[256];
static uint32_t gk_te[256], gk_td[256];
static int gk_aes_init_done;
static uint8_t gk_xt(uint8_t x) { return (uint8_t)((x << 1) ^ ((x & 0x80) ? 0x1b : 0)); }
static uint8_t gk_gm(uint8_t a, uint8_t b) { uint8_t r = 0; while (b) { if (b & 1) r ^= a; a = gk_xt(a); b >>= 1; } return r; }
static void gk_aes_tabellen(void) {
    if (gk_aes_init_done) return;
    uint8_t p = 1, q = 1;
    do {
        p = (uint8_t)(p ^ (p << 1) ^ ((p & 0x80) ? 0x1b : 0));
        q ^= (uint8_t)(q << 1); q ^= (uint8_t)(q << 2); q ^= (uint8_t)(q << 4); if (q & 0x80) q ^= 0x09;
        uint8_t x = (uint8_t)(q ^ ((q << 1) | (q >> 7)) ^ ((q << 2) | (q >> 6)) ^ ((q << 3) | (q >> 5)) ^ ((q << 4) | (q >> 4)));
        gk_sb[p] = (uint8_t)(x ^ 0x63);
    } while (p != 1);
    gk_sb[0] = 0x63;
    for (int i = 0; i < 256; i++) gk_isb[gk_sb[i]] = (uint8_t)i;
    for (int i = 0; i < 256; i++) {
        uint8_t s = gk_sb[i], si = gk_isb[i];
        gk_te[i] = ((uint32_t)gk_gm(s, 2) << 24) | ((uint32_t)s << 16) | ((uint32_t)s << 8) | gk_gm(s, 3);
        gk_td[i] = ((uint32_t)gk_gm(si, 14) << 24) | ((uint32_t)gk_gm(si, 9) << 16) | ((uint32_t)gk_gm(si, 13) << 8) | gk_gm(si, 11);
    }
    gk_aes_init_done = 1;
}
typedef struct { uint32_t ek[60], dk[60]; } gk_aes;
static uint32_t gk_sub(uint32_t w) { return ((uint32_t)gk_sb[w >> 24] << 24) | ((uint32_t)gk_sb[(w >> 16) & 255] << 16) | ((uint32_t)gk_sb[(w >> 8) & 255] << 8) | gk_sb[w & 255]; }
static void gk_aes_key(gk_aes* a, const uint8_t key[32]) {
    gk_aes_tabellen();
    for (int i = 0; i < 8; i++) a->ek[i] = ((uint32_t)key[i*4] << 24) | ((uint32_t)key[i*4+1] << 16) | ((uint32_t)key[i*4+2] << 8) | key[i*4+3];
    uint32_t rc = 1;
    for (int i = 8; i < 60; i++) {
        uint32_t t = a->ek[i - 1];
        if (i % 8 == 0) { t = gk_sub((t << 8) | (t >> 24)) ^ (rc << 24); rc = gk_xt((uint8_t)rc); }
        else if (i % 8 == 4) t = gk_sub(t);
        a->ek[i] = a->ek[i - 8] ^ t;
    }
    /* Schluessel fuer die "gleichwertige Umkehrung": Runden umdrehen, innere Runden mit InvMixColumns */
    for (int r = 0; r <= 14; r++) {
        for (int c = 0; c < 4; c++) {
            uint32_t w = a->ek[(14 - r) * 4 + c];
            if (r > 0 && r < 14) w = gk_td[gk_sb[w >> 24]] ^ GK_ROR(gk_td[gk_sb[(w >> 16) & 255]], 8) ^ GK_ROR(gk_td[gk_sb[(w >> 8) & 255]], 16) ^ GK_ROR(gk_td[gk_sb[w & 255]], 24);
            a->dk[r * 4 + c] = w;
        }
    }
}
static uint32_t gk_rd32(const uint8_t* p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
static void gk_wr32(uint8_t* p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }
static uint32_t gk_ld(const uint8_t* p) { return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]; }
static void gk_st(uint8_t* p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }
static void gk_aes_enc(const gk_aes* a, const uint8_t in[16], uint8_t out[16]) {
    const uint32_t* rk = a->ek;
    uint32_t s0 = gk_ld(in) ^ rk[0], s1 = gk_ld(in + 4) ^ rk[1], s2 = gk_ld(in + 8) ^ rk[2], s3 = gk_ld(in + 12) ^ rk[3], t0, t1, t2, t3;
    for (int r = 1; r < 14; r++) {
        rk += 4;
        t0 = gk_te[s0 >> 24] ^ GK_ROR(gk_te[(s1 >> 16) & 255], 8) ^ GK_ROR(gk_te[(s2 >> 8) & 255], 16) ^ GK_ROR(gk_te[s3 & 255], 24) ^ rk[0];
        t1 = gk_te[s1 >> 24] ^ GK_ROR(gk_te[(s2 >> 16) & 255], 8) ^ GK_ROR(gk_te[(s3 >> 8) & 255], 16) ^ GK_ROR(gk_te[s0 & 255], 24) ^ rk[1];
        t2 = gk_te[s2 >> 24] ^ GK_ROR(gk_te[(s3 >> 16) & 255], 8) ^ GK_ROR(gk_te[(s0 >> 8) & 255], 16) ^ GK_ROR(gk_te[s1 & 255], 24) ^ rk[2];
        t3 = gk_te[s3 >> 24] ^ GK_ROR(gk_te[(s0 >> 16) & 255], 8) ^ GK_ROR(gk_te[(s1 >> 8) & 255], 16) ^ GK_ROR(gk_te[s2 & 255], 24) ^ rk[3];
        s0 = t0; s1 = t1; s2 = t2; s3 = t3;
    }
    rk += 4;
    t0 = ((uint32_t)gk_sb[s0 >> 24] << 24) ^ ((uint32_t)gk_sb[(s1 >> 16) & 255] << 16) ^ ((uint32_t)gk_sb[(s2 >> 8) & 255] << 8) ^ gk_sb[s3 & 255] ^ rk[0];
    t1 = ((uint32_t)gk_sb[s1 >> 24] << 24) ^ ((uint32_t)gk_sb[(s2 >> 16) & 255] << 16) ^ ((uint32_t)gk_sb[(s3 >> 8) & 255] << 8) ^ gk_sb[s0 & 255] ^ rk[1];
    t2 = ((uint32_t)gk_sb[s2 >> 24] << 24) ^ ((uint32_t)gk_sb[(s3 >> 16) & 255] << 16) ^ ((uint32_t)gk_sb[(s0 >> 8) & 255] << 8) ^ gk_sb[s1 & 255] ^ rk[2];
    t3 = ((uint32_t)gk_sb[s3 >> 24] << 24) ^ ((uint32_t)gk_sb[(s0 >> 16) & 255] << 16) ^ ((uint32_t)gk_sb[(s1 >> 8) & 255] << 8) ^ gk_sb[s2 & 255] ^ rk[3];
    gk_st(out, t0); gk_st(out + 4, t1); gk_st(out + 8, t2); gk_st(out + 12, t3);
}
static void gk_aes_dec(const gk_aes* a, const uint8_t in[16], uint8_t out[16]) {
    const uint32_t* rk = a->dk;
    uint32_t s0 = gk_ld(in) ^ rk[0], s1 = gk_ld(in + 4) ^ rk[1], s2 = gk_ld(in + 8) ^ rk[2], s3 = gk_ld(in + 12) ^ rk[3], t0, t1, t2, t3;
    for (int r = 1; r < 14; r++) {
        rk += 4;
        t0 = gk_td[s0 >> 24] ^ GK_ROR(gk_td[(s3 >> 16) & 255], 8) ^ GK_ROR(gk_td[(s2 >> 8) & 255], 16) ^ GK_ROR(gk_td[s1 & 255], 24) ^ rk[0];
        t1 = gk_td[s1 >> 24] ^ GK_ROR(gk_td[(s0 >> 16) & 255], 8) ^ GK_ROR(gk_td[(s3 >> 8) & 255], 16) ^ GK_ROR(gk_td[s2 & 255], 24) ^ rk[1];
        t2 = gk_td[s2 >> 24] ^ GK_ROR(gk_td[(s1 >> 16) & 255], 8) ^ GK_ROR(gk_td[(s0 >> 8) & 255], 16) ^ GK_ROR(gk_td[s3 & 255], 24) ^ rk[2];
        t3 = gk_td[s3 >> 24] ^ GK_ROR(gk_td[(s2 >> 16) & 255], 8) ^ GK_ROR(gk_td[(s1 >> 8) & 255], 16) ^ GK_ROR(gk_td[s0 & 255], 24) ^ rk[3];
        s0 = t0; s1 = t1; s2 = t2; s3 = t3;
    }
    rk += 4;
    t0 = ((uint32_t)gk_isb[s0 >> 24] << 24) ^ ((uint32_t)gk_isb[(s3 >> 16) & 255] << 16) ^ ((uint32_t)gk_isb[(s2 >> 8) & 255] << 8) ^ gk_isb[s1 & 255] ^ rk[0];
    t1 = ((uint32_t)gk_isb[s1 >> 24] << 24) ^ ((uint32_t)gk_isb[(s0 >> 16) & 255] << 16) ^ ((uint32_t)gk_isb[(s3 >> 8) & 255] << 8) ^ gk_isb[s2 & 255] ^ rk[1];
    t2 = ((uint32_t)gk_isb[s2 >> 24] << 24) ^ ((uint32_t)gk_isb[(s1 >> 16) & 255] << 16) ^ ((uint32_t)gk_isb[(s0 >> 8) & 255] << 8) ^ gk_isb[s3 & 255] ^ rk[2];
    t3 = ((uint32_t)gk_isb[s3 >> 24] << 24) ^ ((uint32_t)gk_isb[(s2 >> 16) & 255] << 16) ^ ((uint32_t)gk_isb[(s1 >> 8) & 255] << 8) ^ gk_isb[s0 & 255] ^ rk[3];
    gk_st(out, t0); gk_st(out + 4, t1); gk_st(out + 8, t2); gk_st(out + 12, t3);
}

/* ───────── XTS (512-Byte-Sektor) ───────── */
typedef struct { gk_aes k1, k2; } gk_xts;
static void gk_xts_key(gk_xts* x, const uint8_t vmk[64]) { gk_aes_key(&x->k1, vmk); gk_aes_key(&x->k2, vmk + 32); }
static void gk_xts_sektor(const gk_xts* x, uint64_t sektor, const uint8_t* in, uint8_t* out, int verschluesseln) {
    uint8_t t[16], b[16];
    for (int i = 0; i < 16; i++) t[i] = i < 8 ? (uint8_t)(sektor >> (8 * i)) : 0;
    gk_aes_enc(&x->k2, t, t);
    for (int blk = 0; blk < 32; blk++) {
        for (int i = 0; i < 16; i++) b[i] = in[blk * 16 + i] ^ t[i];
        if (verschluesseln) gk_aes_enc(&x->k1, b, b); else gk_aes_dec(&x->k1, b, b);
        for (int i = 0; i < 16; i++) out[blk * 16 + i] = b[i] ^ t[i];
        uint8_t c = (uint8_t)(t[15] >> 7);
        for (int i = 15; i > 0; i--) t[i] = (uint8_t)((t[i] << 1) | (t[i - 1] >> 7));
        t[0] = (uint8_t)(t[0] << 1); if (c) t[0] ^= 0x87;
    }
}

/* ───────── Kopf ───────── */
typedef struct __attribute__((packed)) { uint32_t typ; uint8_t salt[16]; uint8_t wrap[64]; uint8_t mac[32]; } gk_slot;
typedef struct __attribute__((packed)) {
    char magic[8];            /* 0   "W95CRYPT" */
    uint32_t version;         /* 8 */
    uint32_t zustand;         /* 12 */
    uint32_t iter;            /* 16 */
    uint32_t jvalid;          /* 20 */
    uint64_t total;           /* 24 Sektoren der Partition */
    uint64_t fortschritt;     /* 32 logische Sektoren, die schon umgewandelt sind */
    uint32_t jn;              /* 40 Sektoren im Journal-Stueck */
    uint32_t slots_mask;      /* 44 */
    gk_slot slot[3];          /* 48..395 */
    uint32_t seq;             /* 396 */
    uint8_t pad[80];          /* 400..479 */
    uint8_t hmac[32];         /* 480 */
} gk_kopf;
_Static_assert(sizeof(gk_kopf) == 512, "gk_kopf muss 512 Byte sein");

typedef struct {
    int offen;                /* Schluessel bekannt */
    gk_kopf kopf;
    uint8_t vmk[64];
    gk_xts xts;
} gk_vol;

static int gk_gleich(const uint8_t* a, const uint8_t* b, int n) { uint8_t d = 0; for (int i = 0; i < n; i++) d |= (uint8_t)(a[i] ^ b[i]); return d == 0; }
static void gk_null(void* p, uint32_t n) { volatile uint8_t* q = p; while (n--) *q++ = 0; }
static void gk_kopf_hmac(const gk_vol* v, uint8_t out[32]) { gk_hmac(v->vmk, 32, (const uint8_t*)&v->kopf, 480, out); }

/* Kopf (beide Kopien) schreiben; seq steigt. Nur mit bekanntem Schluessel. */
static uint32_t gk_kopf_basis(const gk_kopf* k) { uint32_t b = gk_rd32(k->pad); return b ? b : GK_BASIS_FAT32; }
static uint32_t gk_b(const gk_io* io) { return io->basis ? io->basis : GK_BASIS_FAT32; }
static int gk_kopf_schreiben(const gk_io* io, gk_vol* v) {
    uint32_t B = gk_b(io);
    v->kopf.seq++;
    gk_wr32(v->kopf.pad, B);
    gk_kopf_hmac(v, v->kopf.hmac);
    if (io->wr(io->ctx, GK_HDR_A(B), 1, &v->kopf) != 0) return GK_E_IO;
    if (io->wr(io->ctx, GK_HDR_B(B), 1, &v->kopf) != 0) return GK_E_IO;
    return GK_OK;
}
static int gk_kopf_pruefbar(const gk_kopf* k) {
    const char m[8] = { 'W', '9', '5', 'C', 'R', 'Y', 'P', 'T' };
    for (int i = 0; i < 8; i++) if (k->magic[i] != m[i]) return 0;
    return k->version == 1 && k->zustand >= 1 && k->zustand <= 3;
}
/* Beide Kopien lesen, die neuere pruefbare nehmen. 0 = ok, GK_E_KEIN_KOPF. other = die andere Kopie (oder 0).
 * Ist io->basis 0, wird an allen moeglichen Stellen gesucht; *basis (falls nicht 0) bekommt die gefundene. */
static int gk_kopf_lesen_b(const gk_io* io, gk_kopf* a, gk_kopf* b, int* hat_b, uint32_t* basis) {
    static const uint32_t kand[3] = { GK_BASIS_FAT32, 24u, 192u };
    for (int i = 0; i < 3; i++) {
        uint32_t B = io->basis ? io->basis : kand[i];
        int ok_a = io->rd(io->ctx, GK_HDR_A(B), 1, a) == 0 && gk_kopf_pruefbar(a) && gk_kopf_basis(a) == B;
        int ok_b = io->rd(io->ctx, GK_HDR_B(B), 1, b) == 0 && gk_kopf_pruefbar(b) && gk_kopf_basis(b) == B;
        *hat_b = ok_b;
        if (ok_a || ok_b) {
            if (!ok_a || (ok_b && b->seq > a->seq)) { *a = *b; }
            if (basis) *basis = B;
            return GK_OK;
        }
        if (io->basis) break;
    }
    return GK_E_KEIN_KOPF;
}
static int gk_kopf_lesen(const gk_io* io, gk_kopf* a, gk_kopf* b, int* hat_b) { return gk_kopf_lesen_b(io, a, b, hat_b, 0); }

/* Hat die Partition einen Verschluesselungskopf? Liefert Zustand (1..3) oder 0. */
static int gk_erkennen(const gk_io* io, uint64_t* total, int* zustand) {
    gk_kopf a, b; int hb;
    if (gk_kopf_lesen(io, &a, &b, &hb) != GK_OK) return 0;
    if (total) *total = a.total;
    if (zustand) *zustand = (int)a.zustand;
    return 1;
}

static void gk_kek(const uint8_t* secret, uint32_t sn, const uint8_t salt[16], uint32_t iter, uint8_t kek[64]) { gk_pbkdf2(secret, sn, salt, 16, iter, kek, 64); }
static void gk_slot_mac(const uint8_t kek[64], const gk_slot* s, uint8_t out[32]) { gk_hmac(kek + 32, 32, (const uint8_t*)s, 4 + 16 + 64, out); }
static void gk_slot_fuellen(const gk_io* io, gk_slot* s, uint32_t typ, const uint8_t* secret, uint32_t sn, uint32_t iter, const uint8_t vmk[64]) {
    s->typ = typ;
    io->zufall(s->salt, 16);
    uint8_t kek[64]; gk_kek(secret, sn, s->salt, iter, kek);
    gk_aes a; gk_aes_key(&a, kek);
    for (int i = 0; i < 4; i++) gk_aes_enc(&a, vmk + i * 16, s->wrap + i * 16);
    gk_slot_mac(kek, s, s->mac);
    gk_null(kek, 64);
}
/* Wiederherstellungsschluessel: 8 Gruppen zu 6 Ziffern, jede durch 11 teilbar (wie bei BitLocker) -> 16 Byte */
static void gk_wieder_text(const uint8_t r[16], char out[56]) {
    int p = 0;
    for (int g = 0; g < 8; g++) {
        uint32_t v = ((uint32_t)(r[g*2] | (r[g*2+1] << 8))) * 11u;
        char d[6]; for (int i = 5; i >= 0; i--) { d[i] = (char)('0' + v % 10); v /= 10; }
        for (int i = 0; i < 6; i++) out[p++] = d[i];
        if (g < 7) out[p++] = '-';
    }
    out[p] = 0;
}
/* Text -> 16 Byte. Nimmt Ziffern, ignoriert Trennzeichen; 0 = ok */
static int gk_wieder_lesen(const char* t, uint8_t r[16]) {
    uint32_t grp[8]; int n = 0, nd = 0; uint32_t v = 0;
    for (; *t; t++) {
        if (*t < '0' || *t > '9') continue;
        v = v * 10 + (uint32_t)(*t - '0'); nd++;
        if (nd == 6) { if (n >= 8) return -1; grp[n++] = v; v = 0; nd = 0; }
    }
    if (n != 8 || nd != 0) return -1;
    for (int g = 0; g < 8; g++) {
        if (grp[g] % 11 != 0 || grp[g] / 11 > 65535) return -1;
        uint32_t x = grp[g] / 11; r[g*2] = (uint8_t)x; r[g*2+1] = (uint8_t)(x >> 8);
    }
    return 0;
}

/* Schluesseldatei -> Geheimnis (SHA-256 des Inhalts) */
static void gk_datei_geheimnis(const uint8_t* d, uint32_t n, uint8_t out[32]) { gk_sha256(d, n, out); }

/* Boot-Sektor pruefen und die Lage des Kopfes bestimmen (*basis):
 *  FAT32 (512..4096 B/Sektor, Reservebereich bis mind. 512er-Sektor 32): Basis 16, Platz 16..24 muss leer sein.
 *  exFAT (512..4096 B/Sektor): Basis hinter den zwei Bootbereichen (24 Dateisystem-Sektoren); die FAT muss dahinter
 *  noch mind. 9 Sektoren Abstand haben. Dieser Bereich ist laut Spezifikation unbenutzt - er muss nicht leer sein. */
static int gk_vorpruefen(const gk_io* io, uint64_t total, uint32_t* basis) {
    if (total < GK_MINSEK) return GK_E_KLEIN;
    uint8_t s[512];
    if (io->rd(io->ctx, 0, 1, s) != 0) return GK_E_IO;
    if (s[510] != 0x55 || s[511] != 0xAA) return GK_E_FORMAT;
    if (s[3] == 'E' && s[4] == 'X' && s[5] == 'F' && s[6] == 'A' && s[7] == 'T') {
        if (s[108] < 9 || s[108] > 12) return GK_E_FORMAT;
        uint32_t f = 1u << (s[108] - 9);
        uint64_t fat_off = (uint64_t)gk_rd32(s + 80) * f;
        uint32_t B = 24u * f;
        if (fat_off < GK_FREI_ENDE(B)) return GK_E_PLATZ;
        *basis = B;
        return GK_OK;
    }
    uint32_t bps = s[11] | (s[12] << 8), res = s[14] | (s[15] << 8);
    if ((bps != 512 && bps != 1024 && bps != 2048 && bps != 4096) || res * (bps / 512) < 32 ||
        s[82] != 'F' || s[83] != 'A' || s[84] != 'T' || s[85] != '3' || s[86] != '2') return GK_E_FORMAT;
    for (uint32_t r = GK_HDR_A(GK_BASIS_FAT32); r < GK_FREI_ENDE(GK_BASIS_FAT32); r++) {
        if (io->rd(io->ctx, r, 1, s) != 0) return GK_E_IO;
        for (int i = 0; i < 512; i++) if (s[i]) return GK_E_PLATZ;
    }
    *basis = GK_BASIS_FAT32;
    return GK_OK;
}

/* Verschluesselung einrichten: Kopf mit Zustand "verschluesselt gerade" (Fortschritt 0) schreiben.
 * pw: Kennwort (Pflicht), datei: Geheimnis einer Schluesseldatei (oder 0). wieder_text: Ausgabe des Wiederherstellungsschluessels. */
static int gk_einrichten(const gk_io* io0, gk_vol* v, uint64_t total, const uint8_t* pw, uint32_t pn, const uint8_t* datei, uint32_t dn, char wieder_text[56]) {
    gk_io io_b = *io0; const gk_io* io = &io_b;
    int r = gk_vorpruefen(io, total, &io_b.basis); if (r != GK_OK) return r;
    gk_null(v, sizeof *v);
    const char m[8] = { 'W', '9', '5', 'C', 'R', 'Y', 'P', 'T' };
    for (int i = 0; i < 8; i++) v->kopf.magic[i] = m[i];
    v->kopf.version = 1; v->kopf.zustand = GK_Z_VERSCHL; v->kopf.iter = GK_ITER; v->kopf.total = total; v->kopf.fortschritt = 0; v->kopf.seq = 0;
    if (io->zufall(v->vmk, 64) != 0) return GK_E_IO;
    uint8_t rec[16]; if (io->zufall(rec, 16) != 0) return GK_E_IO;
    gk_wieder_text(rec, wieder_text);
    gk_slot_fuellen(io, &v->kopf.slot[0], GK_S_KENNWORT, pw, pn, GK_ITER, v->vmk);
    gk_slot_fuellen(io, &v->kopf.slot[1], GK_S_WIEDER, rec, 16, GK_ITER, v->vmk);
    v->kopf.slots_mask = 3;
    if (datei) { gk_slot_fuellen(io, &v->kopf.slot[2], GK_S_DATEI, datei, dn, GK_ITER, v->vmk); v->kopf.slots_mask |= 4; }
    gk_xts_key(&v->xts, v->vmk);
    v->offen = 1;
    gk_null(rec, 16);
    return gk_kopf_schreiben(io, v);
}

/* Entsperren mit Kennwort / Wiederherstellungsschluessel / Schluesseldatei. typ = GK_S_*. */
static int gk_entsperren(const gk_io* io, gk_vol* v, int typ, const uint8_t* secret, uint32_t sn) {
    gk_kopf a, b; int hb;
    gk_null(v, sizeof *v);
    if (gk_kopf_lesen(io, &a, &b, &hb) != GK_OK) return GK_E_KEIN_KOPF;
    gk_kopf* kand[2] = { &a, hb ? &b : 0 };
    int fehler = GK_E_FALSCH;
    for (int ci = 0; ci < 2; ci++) {
        gk_kopf* k = kand[ci]; if (!k) continue;
        for (int si = 0; si < 3; si++) {
            if (!(k->slots_mask & (1u << si)) || k->slot[si].typ != (uint32_t)typ) continue;
            uint8_t kek[64], mac[32]; gk_kek(secret, sn, k->slot[si].salt, k->iter, kek);
            gk_slot_mac(kek, &k->slot[si], mac);
            if (!gk_gleich(mac, k->slot[si].mac, 32)) { gk_null(kek, 64); continue; }
            gk_aes ak; gk_aes_key(&ak, kek);
            for (int i = 0; i < 4; i++) gk_aes_dec(&ak, k->slot[si].wrap + i * 16, v->vmk + i * 16);
            gk_null(kek, 64);
            v->kopf = *k;
            uint8_t h[32]; gk_kopf_hmac(v, h);
            if (!gk_gleich(h, k->hmac, 32)) { gk_null(v->vmk, 64); fehler = GK_E_KOPF_DEFEKT; continue; }
            gk_xts_key(&v->xts, v->vmk); v->offen = 1;
            return GK_OK;
        }
        if (ci == 0 && !hb) break;
    }
    gk_null(v, sizeof *v);
    return fehler;
}

/* Neues Kennwort (ersetzt Fach 1). Schluessel muss bekannt sein. */
static int gk_kennwort_aendern(const gk_io* io, gk_vol* v, const uint8_t* pw, uint32_t pn) {
    if (!v->offen) return GK_E_ZUSTAND;
    gk_slot_fuellen(io, &v->kopf.slot[0], GK_S_KENNWORT, pw, pn, v->kopf.iter, v->vmk);
    return gk_kopf_schreiben(io, v);
}
/* Schluesseldatei hinzufuegen/ersetzen (Fach 3) oder (datei=0) entfernen. */
static int gk_datei_setzen(const gk_io* io, gk_vol* v, const uint8_t* datei, uint32_t dn) {
    if (!v->offen) return GK_E_ZUSTAND;
    if (datei) { gk_slot_fuellen(io, &v->kopf.slot[2], GK_S_DATEI, datei, dn, v->kopf.iter, v->vmk); v->kopf.slots_mask |= 4; }
    else { gk_null(&v->kopf.slot[2], sizeof v->kopf.slot[2]); v->kopf.slots_mask &= ~4u; }
    return gk_kopf_schreiben(io, v);
}
/* Neuer Wiederherstellungsschluessel (ersetzt Fach 2); der alte wird ungueltig. */
static int gk_wieder_neu(const gk_io* io, gk_vol* v, char wieder_text[56]) {
    if (!v->offen) return GK_E_ZUSTAND;
    uint8_t rec[16]; if (io->zufall(rec, 16) != 0) return GK_E_IO;
    gk_wieder_text(rec, wieder_text);
    gk_slot_fuellen(io, &v->kopf.slot[1], GK_S_WIEDER, rec, 16, v->kopf.iter, v->vmk);
    gk_null(rec, 16);
    return gk_kopf_schreiben(io, v);
}

/* ───────── Umwandeln mit Journal ───────── */
static uint64_t gk_logisch_gesamt(const gk_vol* v) { return v->kopf.total - GK_LUECKE; }
static uint64_t gk_physisch(uint64_t p, uint32_t B) { return p < GK_HDR_A(B) ? p : p + GK_LUECKE; }

/* Beim Entschluesseln: Umwandeln starten (Zustand 3). Zustand muss "fertig" sein. */
static int gk_entschl_start(const gk_io* io, gk_vol* v) {
    if (!v->offen || v->kopf.zustand != GK_Z_FERTIG) return GK_E_ZUSTAND;
    v->kopf.zustand = GK_Z_ENTSCHL; v->kopf.fortschritt = 0; v->kopf.jvalid = 0;
    return gk_kopf_schreiben(io, v);
}

static int gk_sektor_umwandeln(const gk_vol* v, uint64_t rel, uint8_t* sek, int verschluesseln) {
    gk_xts_sektor(&v->xts, rel, sek, sek, verschluesseln);
    return 0;
}

/* Ein Stueck verarbeiten. puffer: mindestens GK_CHUNK*512 Byte.
 * Rueckgabe: 1 = es gibt noch mehr, 0 = fertig, <0 = Fehler. */
static int gk_job_schritt(const gk_io* io, gk_vol* v, uint8_t* puffer) {
    if (!v->offen) return GK_E_ZUSTAND;
    uint32_t B = gk_b(io);
    int verschl = v->kopf.zustand == GK_Z_VERSCHL;
    if (!verschl && v->kopf.zustand != GK_Z_ENTSCHL) return GK_E_ZUSTAND;
    uint64_t ges = gk_logisch_gesamt(v);
    if (v->kopf.fortschritt >= ges) goto fertig;
    uint64_t p = v->kopf.fortschritt;
    uint32_t n;
    if (v->kopf.jvalid) {
        /* Wiederaufnahme nach Abbruch: Stueck steht im Kopf */
        n = v->kopf.jn;
        if (n == 0 || n > GK_CHUNK || p + n > ges) return GK_E_KOPF_DEFEKT;
        uint8_t tab[GK_TAB_N * 512];
        if (io->rd(io->ctx, GK_TAB(B), GK_TAB_N, tab) != 0) return GK_E_IO;
        uint64_t ph = gk_physisch(p, B);
        if (io->rd(io->ctx, ph, n, puffer) != 0) return GK_E_IO;
        for (uint32_t i = 0; i < n; i++) {
            uint32_t alt = gk_rd32(tab + i * 4);
            if (gk_crc32(puffer + i * 512, 512) == alt) {                /* noch im alten Zustand */
                gk_sektor_umwandeln(v, ph + i, puffer + i * 512, verschl);
                if (io->wr(io->ctx, ph + i, 1, puffer + i * 512) != 0) return GK_E_IO;
            }
        }
    } else {
        n = p < GK_HDR_A(B) ? (uint32_t)(GK_HDR_A(B) - p) : GK_CHUNK;
        if (n > GK_CHUNK) n = GK_CHUNK;
        if (p + n > ges) n = (uint32_t)(ges - p);
        uint64_t ph = gk_physisch(p, B);
        if (io->rd(io->ctx, ph, n, puffer) != 0) return GK_E_IO;
        uint8_t tab[GK_TAB_N * 512]; gk_null(tab, sizeof tab);
        for (uint32_t i = 0; i < n; i++) gk_wr32(tab + i * 4, gk_crc32(puffer + i * 512, 512));
        if (io->wr(io->ctx, GK_TAB(B), GK_TAB_N, tab) != 0) return GK_E_IO;
        v->kopf.jvalid = 1; v->kopf.jn = n;
        int r = gk_kopf_schreiben(io, v); if (r != GK_OK) return r;
        for (uint32_t i = 0; i < n; i++) gk_sektor_umwandeln(v, ph + i, puffer + i * 512, verschl);
        if (io->wr(io->ctx, ph, n, puffer) != 0) return GK_E_IO;
    }
    v->kopf.fortschritt = p + n; v->kopf.jvalid = 0; v->kopf.jn = 0;
    { int r = gk_kopf_schreiben(io, v); if (r != GK_OK) return r; }
    if (v->kopf.fortschritt < ges) return 1;
fertig:
    if (verschl) {
        v->kopf.zustand = GK_Z_FERTIG; v->kopf.fortschritt = 0; v->kopf.jvalid = 0;
        { int r = gk_kopf_schreiben(io, v); if (r != GK_OK) return r; }
        return 0;
    } else {
        /* Entschluesselt: Kopf und Journal entfernen (Reservebereich wieder leer) */
        uint8_t z[512]; gk_null(z, sizeof z);
        if (io->wr(io->ctx, GK_HDR_A(B), 1, z) != 0) return GK_E_IO;
        if (io->wr(io->ctx, GK_HDR_B(B), 1, z) != 0) return GK_E_IO;
        for (uint32_t i = 0; i < GK_TAB_N; i++) if (io->wr(io->ctx, GK_TAB(B) + i, 1, z) != 0) return GK_E_IO;
        gk_null(v, sizeof *v);
        return 0;
    }
}

/* Kopf (beide Kopien + Journal) ohne Schluessel entfernen — fuer "Laufwerk formatieren". Ist io->basis 0, wird der
 * Kopf erst gesucht; ohne Kopf wird nichts geschrieben (bei exFAT laege an Sektor 16 der zweite Bootbereich). */
static int gk_kopf_loeschen(const gk_io* io) {
    uint32_t B = io->basis;
    if (!B) { gk_kopf a, b; int hb; if (gk_kopf_lesen_b(io, &a, &b, &hb, &B) != GK_OK) return GK_OK; }
    uint8_t z[512]; gk_null(z, sizeof z);
    for (uint32_t r = GK_HDR_A(B); r < GK_FREI_ENDE(B); r++) if (io->wr(io->ctx, r, 1, z) != 0) return GK_E_IO;
    return GK_OK;
}

#endif
