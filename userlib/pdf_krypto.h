/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * pdf_krypto.h — Pruefsummen und Chiffren fuer den PDF-Betrachter (userlib/pdfkern.h).
 *
 * Gebraucht fuer verschluesselte PDFs (Standard-Sicherheitsverfahren, leeres Kennwort):
 * MD5 und RC4 (Revision 2-4, 40/128 Bit), AES-128-CBC (Revision 4), SHA-256/384/512 und AES-256
 * (Revision 5/6). Alles ohne Fremdbibliothek, nur <stdint.h>.
 */
#ifndef PDF_KRYPTO_H
#define PDF_KRYPTO_H

#include <stdint.h>
#include <stddef.h>

/* ───────────── MD5 ───────────── */
typedef struct { uint32_t s[4]; uint64_t n; uint8_t buf[64]; } pk_md5_t;

static inline uint32_t pk_rol32(uint32_t v, int c) { return (v << c) | (v >> (32 - c)); }
static inline uint32_t pk_ror32(uint32_t v, int c) { return (v >> c) | (v << (32 - c)); }
static inline uint64_t pk_ror64(uint64_t v, int c) { return (v >> c) | (v << (64 - c)); }

static void pk_md5_block(pk_md5_t* m, const uint8_t* p) {
    static const uint32_t K[64] = {
        0xd76aa478,0xe8c7b756,0x242070db,0xc1bdceee,0xf57c0faf,0x4787c62a,0xa8304613,0xfd469501,
        0x698098d8,0x8b44f7af,0xffff5bb1,0x895cd7be,0x6b901122,0xfd987193,0xa679438e,0x49b40821,
        0xf61e2562,0xc040b340,0x265e5a51,0xe9b6c7aa,0xd62f105d,0x02441453,0xd8a1e681,0xe7d3fbc8,
        0x21e1cde6,0xc33707d6,0xf4d50d87,0x455a14ed,0xa9e3e905,0xfcefa3f8,0x676f02d9,0x8d2a4c8a,
        0xfffa3942,0x8771f681,0x6d9d6122,0xfde5380c,0xa4beea44,0x4bdecfa9,0xf6bb4b60,0xbebfbc70,
        0x289b7ec6,0xeaa127fa,0xd4ef3085,0x04881d05,0xd9d4d039,0xe6db99e5,0x1fa27cf8,0xc4ac5665,
        0xf4292244,0x432aff97,0xab9423a7,0xfc93a039,0x655b59c3,0x8f0ccc92,0xffeff47d,0x85845dd1,
        0x6fa87e4f,0xfe2ce6e0,0xa3014314,0x4e0811a1,0xf7537e82,0xbd3af235,0x2ad7d2bb,0xeb86d391 };
    static const uint8_t R[64] = {
        7,12,17,22,7,12,17,22,7,12,17,22,7,12,17,22, 5,9,14,20,5,9,14,20,5,9,14,20,5,9,14,20,
        4,11,16,23,4,11,16,23,4,11,16,23,4,11,16,23, 6,10,15,21,6,10,15,21,6,10,15,21,6,10,15,21 };
    uint32_t w[16];
    for (int i = 0; i < 16; i++) w[i] = (uint32_t)p[i*4] | ((uint32_t)p[i*4+1] << 8) | ((uint32_t)p[i*4+2] << 16) | ((uint32_t)p[i*4+3] << 24);
    uint32_t a = m->s[0], b = m->s[1], c = m->s[2], d = m->s[3];
    for (int i = 0; i < 64; i++) {
        uint32_t f; int g;
        if (i < 16)      { f = (b & c) | (~b & d); g = i; }
        else if (i < 32) { f = (d & b) | (~d & c); g = (5 * i + 1) & 15; }
        else if (i < 48) { f = b ^ c ^ d;          g = (3 * i + 5) & 15; }
        else             { f = c ^ (b | ~d);       g = (7 * i) & 15; }
        uint32_t t = d; d = c; c = b;
        b = b + pk_rol32(a + f + K[i] + w[g], R[i]);
        a = t;
    }
    m->s[0] += a; m->s[1] += b; m->s[2] += c; m->s[3] += d;
}
static void pk_md5_init(pk_md5_t* m) { m->s[0] = 0x67452301; m->s[1] = 0xefcdab89; m->s[2] = 0x98badcfe; m->s[3] = 0x10325476; m->n = 0; }
static void pk_md5_add(pk_md5_t* m, const uint8_t* d, size_t n) {
    for (size_t i = 0; i < n; i++) {
        m->buf[m->n & 63] = d[i]; m->n++;
        if ((m->n & 63) == 0) pk_md5_block(m, m->buf);
    }
}
static void pk_md5_end(pk_md5_t* m, uint8_t out[16]) {
    uint64_t bits = m->n * 8;
    uint8_t pad = 0x80;
    pk_md5_add(m, &pad, 1);
    pad = 0;
    while ((m->n & 63) != 56) pk_md5_add(m, &pad, 1);
    uint8_t l[8];
    for (int i = 0; i < 8; i++) l[i] = (uint8_t)(bits >> (8 * i));
    pk_md5_add(m, l, 8);
    for (int i = 0; i < 4; i++) for (int j = 0; j < 4; j++) out[i*4+j] = (uint8_t)(m->s[i] >> (8 * j));
}
static void pk_md5(const uint8_t* d, size_t n, uint8_t out[16]) { pk_md5_t m; pk_md5_init(&m); pk_md5_add(&m, d, n); pk_md5_end(&m, out); }

/* ───────────── RC4 ───────────── */
static void pk_rc4(const uint8_t* key, int klen, const uint8_t* in, uint8_t* out, size_t n) {
    uint8_t S[256]; int i, j = 0;
    for (i = 0; i < 256; i++) S[i] = (uint8_t)i;
    for (i = 0; i < 256; i++) { j = (j + S[i] + key[i % klen]) & 255; uint8_t t = S[i]; S[i] = S[j]; S[j] = t; }
    i = j = 0;
    for (size_t k = 0; k < n; k++) {
        i = (i + 1) & 255; j = (j + S[i]) & 255;
        uint8_t t = S[i]; S[i] = S[j]; S[j] = t;
        out[k] = in[k] ^ S[(S[i] + S[j]) & 255];
    }
}

/* ───────────── SHA-256 ───────────── */
typedef struct { uint32_t h[8]; uint64_t n; uint8_t buf[64]; } pk_sha256_t;
static void pk_sha256_block(pk_sha256_t* s, const uint8_t* p) {
    static const uint32_t K[64] = {
        0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
        0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
        0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
        0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
        0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
        0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
        0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
        0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2 };
    uint32_t w[64];
    for (int i = 0; i < 16; i++) w[i] = ((uint32_t)p[i*4] << 24) | ((uint32_t)p[i*4+1] << 16) | ((uint32_t)p[i*4+2] << 8) | p[i*4+3];
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = pk_ror32(w[i-15], 7) ^ pk_ror32(w[i-15], 18) ^ (w[i-15] >> 3);
        uint32_t s1 = pk_ror32(w[i-2], 17) ^ pk_ror32(w[i-2], 19) ^ (w[i-2] >> 10);
        w[i] = w[i-16] + s0 + w[i-7] + s1;
    }
    uint32_t a=s->h[0],b=s->h[1],c=s->h[2],d=s->h[3],e=s->h[4],f=s->h[5],g=s->h[6],h=s->h[7];
    for (int i = 0; i < 64; i++) {
        uint32_t S1 = pk_ror32(e,6) ^ pk_ror32(e,11) ^ pk_ror32(e,25);
        uint32_t ch = (e & f) ^ (~e & g);
        uint32_t t1 = h + S1 + ch + K[i] + w[i];
        uint32_t S0 = pk_ror32(a,2) ^ pk_ror32(a,13) ^ pk_ror32(a,22);
        uint32_t mj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t t2 = S0 + mj;
        h = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
    }
    s->h[0]+=a; s->h[1]+=b; s->h[2]+=c; s->h[3]+=d; s->h[4]+=e; s->h[5]+=f; s->h[6]+=g; s->h[7]+=h;
}
static void pk_sha256_init(pk_sha256_t* s) {
    static const uint32_t I[8] = {0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19};
    for (int i = 0; i < 8; i++) s->h[i] = I[i];
    s->n = 0;
}
static void pk_sha256_add(pk_sha256_t* s, const uint8_t* d, size_t n) {
    for (size_t i = 0; i < n; i++) { s->buf[s->n & 63] = d[i]; s->n++; if ((s->n & 63) == 0) pk_sha256_block(s, s->buf); }
}
static void pk_sha256_end(pk_sha256_t* s, uint8_t out[32]) {
    uint64_t bits = s->n * 8; uint8_t pad = 0x80;
    pk_sha256_add(s, &pad, 1); pad = 0;
    while ((s->n & 63) != 56) pk_sha256_add(s, &pad, 1);
    uint8_t l[8]; for (int i = 0; i < 8; i++) l[i] = (uint8_t)(bits >> (56 - 8 * i));
    pk_sha256_add(s, l, 8);
    for (int i = 0; i < 8; i++) for (int j = 0; j < 4; j++) out[i*4+j] = (uint8_t)(s->h[i] >> (24 - 8 * j));
}
static void pk_sha256(const uint8_t* d, size_t n, uint8_t out[32]) { pk_sha256_t s; pk_sha256_init(&s); pk_sha256_add(&s, d, n); pk_sha256_end(&s, out); }

/* ───────────── SHA-512 / SHA-384 ───────────── */
typedef struct { uint64_t h[8]; uint64_t n; uint8_t buf[128]; int is384; } pk_sha512_t;
static void pk_sha512_block(pk_sha512_t* s, const uint8_t* p) {
    static const uint64_t K[80] = {
        0x428a2f98d728ae22ULL,0x7137449123ef65cdULL,0xb5c0fbcfec4d3b2fULL,0xe9b5dba58189dbbcULL,0x3956c25bf348b538ULL,0x59f111f1b605d019ULL,0x923f82a4af194f9bULL,0xab1c5ed5da6d8118ULL,
        0xd807aa98a3030242ULL,0x12835b0145706fbeULL,0x243185be4ee4b28cULL,0x550c7dc3d5ffb4e2ULL,0x72be5d74f27b896fULL,0x80deb1fe3b1696b1ULL,0x9bdc06a725c71235ULL,0xc19bf174cf692694ULL,
        0xe49b69c19ef14ad2ULL,0xefbe4786384f25e3ULL,0x0fc19dc68b8cd5b5ULL,0x240ca1cc77ac9c65ULL,0x2de92c6f592b0275ULL,0x4a7484aa6ea6e483ULL,0x5cb0a9dcbd41fbd4ULL,0x76f988da831153b5ULL,
        0x983e5152ee66dfabULL,0xa831c66d2db43210ULL,0xb00327c898fb213fULL,0xbf597fc7beef0ee4ULL,0xc6e00bf33da88fc2ULL,0xd5a79147930aa725ULL,0x06ca6351e003826fULL,0x142929670a0e6e70ULL,
        0x27b70a8546d22ffcULL,0x2e1b21385c26c926ULL,0x4d2c6dfc5ac42aedULL,0x53380d139d95b3dfULL,0x650a73548baf63deULL,0x766a0abb3c77b2a8ULL,0x81c2c92e47edaee6ULL,0x92722c851482353bULL,
        0xa2bfe8a14cf10364ULL,0xa81a664bbc423001ULL,0xc24b8b70d0f89791ULL,0xc76c51a30654be30ULL,0xd192e819d6ef5218ULL,0xd69906245565a910ULL,0xf40e35855771202aULL,0x106aa07032bbd1b8ULL,
        0x19a4c116b8d2d0c8ULL,0x1e376c085141ab53ULL,0x2748774cdf8eeb99ULL,0x34b0bcb5e19b48a8ULL,0x391c0cb3c5c95a63ULL,0x4ed8aa4ae3418acbULL,0x5b9cca4f7763e373ULL,0x682e6ff3d6b2b8a3ULL,
        0x748f82ee5defb2fcULL,0x78a5636f43172f60ULL,0x84c87814a1f0ab72ULL,0x8cc702081a6439ecULL,0x90befffa23631e28ULL,0xa4506cebde82bde9ULL,0xbef9a3f7b2c67915ULL,0xc67178f2e372532bULL,
        0xca273eceea26619cULL,0xd186b8c721c0c207ULL,0xeada7dd6cde0eb1eULL,0xf57d4f7fee6ed178ULL,0x06f067aa72176fbaULL,0x0a637dc5a2c898a6ULL,0x113f9804bef90daeULL,0x1b710b35131c471bULL,
        0x28db77f523047d84ULL,0x32caab7b40c72493ULL,0x3c9ebe0a15c9bebcULL,0x431d67c49c100d4cULL,0x4cc5d4becb3e42b6ULL,0x597f299cfc657e2aULL,0x5fcb6fab3ad6faecULL,0x6c44198c4a475817ULL };
    uint64_t w[80];
    for (int i = 0; i < 16; i++) { uint64_t v = 0; for (int j = 0; j < 8; j++) v = (v << 8) | p[i*8+j]; w[i] = v; }
    for (int i = 16; i < 80; i++) {
        uint64_t s0 = pk_ror64(w[i-15],1) ^ pk_ror64(w[i-15],8) ^ (w[i-15] >> 7);
        uint64_t s1 = pk_ror64(w[i-2],19) ^ pk_ror64(w[i-2],61) ^ (w[i-2] >> 6);
        w[i] = w[i-16] + s0 + w[i-7] + s1;
    }
    uint64_t a=s->h[0],b=s->h[1],c=s->h[2],d=s->h[3],e=s->h[4],f=s->h[5],g=s->h[6],h=s->h[7];
    for (int i = 0; i < 80; i++) {
        uint64_t S1 = pk_ror64(e,14) ^ pk_ror64(e,18) ^ pk_ror64(e,41);
        uint64_t ch = (e & f) ^ (~e & g);
        uint64_t t1 = h + S1 + ch + K[i] + w[i];
        uint64_t S0 = pk_ror64(a,28) ^ pk_ror64(a,34) ^ pk_ror64(a,39);
        uint64_t mj = (a & b) ^ (a & c) ^ (b & c);
        uint64_t t2 = S0 + mj;
        h = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
    }
    s->h[0]+=a; s->h[1]+=b; s->h[2]+=c; s->h[3]+=d; s->h[4]+=e; s->h[5]+=f; s->h[6]+=g; s->h[7]+=h;
}
static void pk_sha512_init(pk_sha512_t* s, int is384) {
    static const uint64_t I512[8] = {0x6a09e667f3bcc908ULL,0xbb67ae8584caa73bULL,0x3c6ef372fe94f82bULL,0xa54ff53a5f1d36f1ULL,0x510e527fade682d1ULL,0x9b05688c2b3e6c1fULL,0x1f83d9abfb41bd6bULL,0x5be0cd19137e2179ULL};
    static const uint64_t I384[8] = {0xcbbb9d5dc1059ed8ULL,0x629a292a367cd507ULL,0x9159015a3070dd17ULL,0x152fecd8f70e5939ULL,0x67332667ffc00b31ULL,0x8eb44a8768581511ULL,0xdb0c2e0d64f98fa7ULL,0x47b5481dbefa4fa4ULL};
    for (int i = 0; i < 8; i++) s->h[i] = is384 ? I384[i] : I512[i];
    s->n = 0; s->is384 = is384;
}
static void pk_sha512_add(pk_sha512_t* s, const uint8_t* d, size_t n) {
    for (size_t i = 0; i < n; i++) { s->buf[s->n & 127] = d[i]; s->n++; if ((s->n & 127) == 0) pk_sha512_block(s, s->buf); }
}
static void pk_sha512_end(pk_sha512_t* s, uint8_t* out) {
    uint64_t bits = s->n * 8; uint8_t pad = 0x80;
    pk_sha512_add(s, &pad, 1); pad = 0;
    while ((s->n & 127) != 112) pk_sha512_add(s, &pad, 1);
    uint8_t l[16]; for (int i = 0; i < 8; i++) l[i] = 0;
    for (int i = 0; i < 8; i++) l[8 + i] = (uint8_t)(bits >> (56 - 8 * i));
    pk_sha512_add(s, l, 16);
    int words = s->is384 ? 6 : 8;
    for (int i = 0; i < words; i++) for (int j = 0; j < 8; j++) out[i*8+j] = (uint8_t)(s->h[i] >> (56 - 8 * j));
}

/* ───────────── AES (128/256, CBC) ───────────── */
typedef struct { uint8_t rk[240]; int nr; } pk_aes_t;
static uint8_t pk_sbox[256], pk_isbox[256]; static int pk_aes_bereit;
static inline uint8_t pk_xt(uint8_t x) { return (uint8_t)((x << 1) ^ ((x >> 7) * 0x1b)); }
static uint8_t pk_gmul(uint8_t a, uint8_t b) { uint8_t p = 0; while (b) { if (b & 1) p ^= a; a = pk_xt(a); b >>= 1; } return p; }
static void pk_aes_tabellen(void) {
    if (pk_aes_bereit) return;
    uint8_t p = 1, q = 1;
    do {   /* S-Box nach dem Standardverfahren (Multiplikation in GF(2^8)) */
        p = (uint8_t)(p ^ (p << 1) ^ ((p & 0x80) ? 0x1b : 0));
        q ^= (uint8_t)(q << 1); q ^= (uint8_t)(q << 2); q ^= (uint8_t)(q << 4);
        if (q & 0x80) q ^= 0x09;
        uint8_t x = (uint8_t)(q ^ ((q << 1) | (q >> 7)) ^ ((q << 2) | (q >> 6)) ^ ((q << 3) | (q >> 5)) ^ ((q << 4) | (q >> 4)));
        pk_sbox[p] = (uint8_t)(x ^ 0x63);
    } while (p != 1);
    pk_sbox[0] = 0x63;
    for (int i = 0; i < 256; i++) pk_isbox[pk_sbox[i]] = (uint8_t)i;
    pk_aes_bereit = 1;
}
static void pk_aes_key(pk_aes_t* a, const uint8_t* key, int klen) {
    pk_aes_tabellen();
    int nk = klen / 4; a->nr = nk + 6;
    int total = 16 * (a->nr + 1);
    for (int i = 0; i < klen; i++) a->rk[i] = key[i];
    uint8_t rc = 1;
    for (int i = klen; i < total; i += 4) {
        uint8_t t[4]; for (int j = 0; j < 4; j++) t[j] = a->rk[i - 4 + j];
        int w = i / 4;
        if (w % nk == 0) {
            uint8_t u = t[0]; t[0] = (uint8_t)(pk_sbox[t[1]] ^ rc); t[1] = pk_sbox[t[2]]; t[2] = pk_sbox[t[3]]; t[3] = pk_sbox[u];
            rc = pk_xt(rc);
        } else if (nk > 6 && w % nk == 4) {
            for (int j = 0; j < 4; j++) t[j] = pk_sbox[t[j]];
        }
        for (int j = 0; j < 4; j++) a->rk[i + j] = (uint8_t)(a->rk[i - klen + j] ^ t[j]);
    }
}
static void pk_aes_enc_block(const pk_aes_t* a, const uint8_t in[16], uint8_t out[16]) {
    uint8_t s[16];
    for (int i = 0; i < 16; i++) s[i] = (uint8_t)(in[i] ^ a->rk[i]);
    for (int r = 1; r <= a->nr; r++) {
        uint8_t t[16];
        for (int i = 0; i < 16; i++) t[i] = pk_sbox[s[i]];
        uint8_t u[16];   /* ShiftRows */
        for (int c = 0; c < 4; c++) for (int rr = 0; rr < 4; rr++) u[c*4+rr] = t[((c + rr) & 3) * 4 + rr];
        if (r < a->nr) {
            for (int c = 0; c < 4; c++) {
                uint8_t* p = u + c * 4; uint8_t a0 = p[0], a1 = p[1], a2 = p[2], a3 = p[3];
                p[0] = (uint8_t)(pk_xt(a0) ^ (pk_xt(a1) ^ a1) ^ a2 ^ a3);
                p[1] = (uint8_t)(a0 ^ pk_xt(a1) ^ (pk_xt(a2) ^ a2) ^ a3);
                p[2] = (uint8_t)(a0 ^ a1 ^ pk_xt(a2) ^ (pk_xt(a3) ^ a3));
                p[3] = (uint8_t)((pk_xt(a0) ^ a0) ^ a1 ^ a2 ^ pk_xt(a3));
            }
        }
        for (int i = 0; i < 16; i++) s[i] = (uint8_t)(u[i] ^ a->rk[r * 16 + i]);
    }
    for (int i = 0; i < 16; i++) out[i] = s[i];
}
static void pk_aes_dec_block(const pk_aes_t* a, const uint8_t in[16], uint8_t out[16]) {
    uint8_t s[16];
    for (int i = 0; i < 16; i++) s[i] = (uint8_t)(in[i] ^ a->rk[a->nr * 16 + i]);
    for (int r = a->nr - 1; r >= 0; r--) {
        uint8_t u[16];   /* InvShiftRows + InvSubBytes */
        for (int c = 0; c < 4; c++) for (int rr = 0; rr < 4; rr++) u[((c + rr) & 3) * 4 + rr] = s[c*4+rr];
        for (int i = 0; i < 16; i++) u[i] = pk_isbox[u[i]];
        for (int i = 0; i < 16; i++) u[i] ^= a->rk[r * 16 + i];
        if (r > 0) {
            for (int c = 0; c < 4; c++) {
                uint8_t* p = u + c * 4; uint8_t a0 = p[0], a1 = p[1], a2 = p[2], a3 = p[3];
                p[0] = (uint8_t)(pk_gmul(a0,14) ^ pk_gmul(a1,11) ^ pk_gmul(a2,13) ^ pk_gmul(a3,9));
                p[1] = (uint8_t)(pk_gmul(a0,9) ^ pk_gmul(a1,14) ^ pk_gmul(a2,11) ^ pk_gmul(a3,13));
                p[2] = (uint8_t)(pk_gmul(a0,13) ^ pk_gmul(a1,9) ^ pk_gmul(a2,14) ^ pk_gmul(a3,11));
                p[3] = (uint8_t)(pk_gmul(a0,11) ^ pk_gmul(a1,13) ^ pk_gmul(a2,9) ^ pk_gmul(a3,14));
            }
        }
        for (int i = 0; i < 16; i++) s[i] = u[i];
    }
    for (int i = 0; i < 16; i++) out[i] = s[i];
}
/* CBC entschluesseln; n muss Vielfaches von 16 sein. in == out erlaubt. */
static void pk_aes_cbc_dec(const pk_aes_t* a, const uint8_t iv[16], const uint8_t* in, uint8_t* out, size_t n) {
    uint8_t prev[16], cur[16], t[16];
    for (int i = 0; i < 16; i++) prev[i] = iv[i];
    for (size_t o = 0; o + 16 <= n; o += 16) {
        for (int i = 0; i < 16; i++) cur[i] = in[o + i];
        pk_aes_dec_block(a, cur, t);
        for (int i = 0; i < 16; i++) out[o + i] = (uint8_t)(t[i] ^ prev[i]);
        for (int i = 0; i < 16; i++) prev[i] = cur[i];
    }
}
static void pk_aes_cbc_enc(const pk_aes_t* a, const uint8_t iv[16], const uint8_t* in, uint8_t* out, size_t n) {
    uint8_t prev[16], t[16];
    for (int i = 0; i < 16; i++) prev[i] = iv[i];
    for (size_t o = 0; o + 16 <= n; o += 16) {
        for (int i = 0; i < 16; i++) t[i] = (uint8_t)(in[o + i] ^ prev[i]);
        pk_aes_enc_block(a, t, prev);
        for (int i = 0; i < 16; i++) out[o + i] = prev[i];
    }
}

#endif /* PDF_KRYPTO_H */
