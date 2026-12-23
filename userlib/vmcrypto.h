/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef VMCRYPTO_H
#define VMCRYPTO_H
/*
 * vmcrypto.h - Kryptografie fuer die virtuelle Maschine (ohne Bibliotheken):
 *   SHA-1, SHA-256, SHA-384/512, HMAC (fuer das TPM), RSA-Pruefung (PKCS#1 v1.5) mit eigener Grossen-Zahlen-Arithmetik,
 *   ein kleiner DER-Leser, X.509-Zertifikate (RSA) und PKCS#7 (SignedData, Authenticode) fuer Secure Boot.
 * Bewusst einfach: keine Gueltigkeitsdauer, keine Widerrufslisten, nur RSA bis 4096 Bit.
 */
#include <stdint.h>
#include <stddef.h>

/* ================================================================ Hashes */
typedef struct { uint32_t h[5]; uint64_t n; uint8_t b[64]; uint32_t bl; } vm_sha1;
typedef struct { uint32_t h[8]; uint64_t n; uint8_t b[64]; uint32_t bl; } vm_sha256;
typedef struct { uint64_t h[8]; uint64_t n; uint8_t b[128]; uint32_t bl; int ausg; } vm_sha512;
static inline uint32_t vc_rol(uint32_t x, int s) { return (x << s) | (x >> (32 - s)); }
static inline uint32_t vc_ror(uint32_t x, int s) { return (x >> s) | (x << (32 - s)); }
static inline uint64_t vc_ror64(uint64_t x, int s) { return (x >> s) | (x << (64 - s)); }

static void vc_sha1_blk(vm_sha1* c, const uint8_t* p) {
    uint32_t w[80], a = c->h[0], b = c->h[1], cc = c->h[2], d = c->h[3], e = c->h[4];
    for (int i = 0; i < 16; i++) w[i] = ((uint32_t)p[4 * i] << 24) | ((uint32_t)p[4 * i + 1] << 16) | ((uint32_t)p[4 * i + 2] << 8) | p[4 * i + 3];
    for (int i = 16; i < 80; i++) w[i] = vc_rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    for (int i = 0; i < 80; i++) {
        uint32_t f, k;
        if (i < 20) { f = (b & cc) | (~b & d); k = 0x5A827999u; } else if (i < 40) { f = b ^ cc ^ d; k = 0x6ED9EBA1u; }
        else if (i < 60) { f = (b & cc) | (b & d) | (cc & d); k = 0x8F1BBCDCu; } else { f = b ^ cc ^ d; k = 0xCA62C1D6u; }
        uint32_t t = vc_rol(a, 5) + f + e + k + w[i]; e = d; d = cc; cc = vc_rol(b, 30); b = a; a = t;
    }
    c->h[0] += a; c->h[1] += b; c->h[2] += cc; c->h[3] += d; c->h[4] += e;
}
static void vc_sha1_init(vm_sha1* c) { c->h[0] = 0x67452301u; c->h[1] = 0xEFCDAB89u; c->h[2] = 0x98BADCFEu; c->h[3] = 0x10325476u; c->h[4] = 0xC3D2E1F0u; c->n = 0; c->bl = 0; }
static void vc_sha1_up(vm_sha1* c, const void* d, size_t n) {
    const uint8_t* p = (const uint8_t*)d; c->n += n;
    while (n) { uint32_t m = 64 - c->bl; if (m > n) m = (uint32_t)n; for (uint32_t i = 0; i < m; i++) c->b[c->bl + i] = p[i]; c->bl += m; p += m; n -= m; if (c->bl == 64) { vc_sha1_blk(c, c->b); c->bl = 0; } }
}
static void vc_sha1_fin(vm_sha1* c, uint8_t* o) {
    uint64_t bits = c->n * 8; uint8_t pad = 0x80; vc_sha1_up(c, &pad, 1); pad = 0;
    while (c->bl != 56) vc_sha1_up(c, &pad, 1);
    uint8_t l[8]; for (int i = 0; i < 8; i++) l[i] = (uint8_t)(bits >> (56 - 8 * i));
    vc_sha1_up(c, l, 8);
    for (int i = 0; i < 5; i++) { o[4 * i] = (uint8_t)(c->h[i] >> 24); o[4 * i + 1] = (uint8_t)(c->h[i] >> 16); o[4 * i + 2] = (uint8_t)(c->h[i] >> 8); o[4 * i + 3] = (uint8_t)c->h[i]; }
}

static const uint32_t vc_k256[64] = {
    0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
    0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
    0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
    0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2 };
static void vc_sha256_blk(vm_sha256* c, const uint8_t* p) {
    uint32_t w[64], v[8];
    for (int i = 0; i < 16; i++) w[i] = ((uint32_t)p[4 * i] << 24) | ((uint32_t)p[4 * i + 1] << 16) | ((uint32_t)p[4 * i + 2] << 8) | p[4 * i + 3];
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = vc_ror(w[i - 15], 7) ^ vc_ror(w[i - 15], 18) ^ (w[i - 15] >> 3), s1 = vc_ror(w[i - 2], 17) ^ vc_ror(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    for (int i = 0; i < 8; i++) v[i] = c->h[i];
    for (int i = 0; i < 64; i++) {
        uint32_t S1 = vc_ror(v[4], 6) ^ vc_ror(v[4], 11) ^ vc_ror(v[4], 25), ch = (v[4] & v[5]) ^ (~v[4] & v[6]);
        uint32_t t1 = v[7] + S1 + ch + vc_k256[i] + w[i];
        uint32_t S0 = vc_ror(v[0], 2) ^ vc_ror(v[0], 13) ^ vc_ror(v[0], 22), mj = (v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]);
        uint32_t t2 = S0 + mj;
        v[7] = v[6]; v[6] = v[5]; v[5] = v[4]; v[4] = v[3] + t1; v[3] = v[2]; v[2] = v[1]; v[1] = v[0]; v[0] = t1 + t2;
    }
    for (int i = 0; i < 8; i++) c->h[i] += v[i];
}
static void vc_sha256_init(vm_sha256* c) {
    static const uint32_t i0[8] = { 0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19 };
    for (int i = 0; i < 8; i++) c->h[i] = i0[i]; c->n = 0; c->bl = 0;
}
static void vc_sha256_up(vm_sha256* c, const void* d, size_t n) {
    const uint8_t* p = (const uint8_t*)d; c->n += n;
    if (c->bl) { uint32_t m = 64 - c->bl; if (m > n) m = (uint32_t)n; for (uint32_t i = 0; i < m; i++) c->b[c->bl + i] = p[i]; c->bl += m; p += m; n -= m; if (c->bl == 64) { vc_sha256_blk(c, c->b); c->bl = 0; } }
    while (n >= 64) { vc_sha256_blk(c, p); p += 64; n -= 64; }
    if (n) { for (size_t i = 0; i < n; i++) c->b[i] = p[i]; c->bl = (uint32_t)n; }
}
static void vc_sha256_fin(vm_sha256* c, uint8_t* o) {
    uint64_t bits = c->n * 8; uint8_t pad = 0x80; vc_sha256_up(c, &pad, 1); pad = 0;
    while (c->bl != 56) vc_sha256_up(c, &pad, 1);
    uint8_t l[8]; for (int i = 0; i < 8; i++) l[i] = (uint8_t)(bits >> (56 - 8 * i));
    vc_sha256_up(c, l, 8);
    for (int i = 0; i < 8; i++) { o[4 * i] = (uint8_t)(c->h[i] >> 24); o[4 * i + 1] = (uint8_t)(c->h[i] >> 16); o[4 * i + 2] = (uint8_t)(c->h[i] >> 8); o[4 * i + 3] = (uint8_t)c->h[i]; }
}

static const uint64_t vc_k512[80] = {
    0x428a2f98d728ae22ull,0x7137449123ef65cdull,0xb5c0fbcfec4d3b2full,0xe9b5dba58189dbbcull,0x3956c25bf348b538ull,0x59f111f1b605d019ull,0x923f82a4af194f9bull,0xab1c5ed5da6d8118ull,
    0xd807aa98a3030242ull,0x12835b0145706fbeull,0x243185be4ee4b28cull,0x550c7dc3d5ffb4e2ull,0x72be5d74f27b896full,0x80deb1fe3b1696b1ull,0x9bdc06a725c71235ull,0xc19bf174cf692694ull,
    0xe49b69c19ef14ad2ull,0xefbe4786384f25e3ull,0x0fc19dc68b8cd5b5ull,0x240ca1cc77ac9c65ull,0x2de92c6f592b0275ull,0x4a7484aa6ea6e483ull,0x5cb0a9dcbd41fbd4ull,0x76f988da831153b5ull,
    0x983e5152ee66dfabull,0xa831c66d2db43210ull,0xb00327c898fb213full,0xbf597fc7beef0ee4ull,0xc6e00bf33da88fc2ull,0xd5a79147930aa725ull,0x06ca6351e003826full,0x142929670a0e6e70ull,
    0x27b70a8546d22ffcull,0x2e1b21385c26c926ull,0x4d2c6dfc5ac42aedull,0x53380d139d95b3dfull,0x650a73548baf63deull,0x766a0abb3c77b2a8ull,0x81c2c92e47edaee6ull,0x92722c851482353bull,
    0xa2bfe8a14cf10364ull,0xa81a664bbc423001ull,0xc24b8b70d0f89791ull,0xc76c51a30654be30ull,0xd192e819d6ef5218ull,0xd69906245565a910ull,0xf40e35855771202aull,0x106aa07032bbd1b8ull,
    0x19a4c116b8d2d0c8ull,0x1e376c085141ab53ull,0x2748774cdf8eeb99ull,0x34b0bcb5e19b48a8ull,0x391c0cb3c5c95a63ull,0x4ed8aa4ae3418acbull,0x5b9cca4f7763e373ull,0x682e6ff3d6b2b8a3ull,
    0x748f82ee5defb2fcull,0x78a5636f43172f60ull,0x84c87814a1f0ab72ull,0x8cc702081a6439ecull,0x90befffa23631e28ull,0xa4506cebde82bde9ull,0xbef9a3f7b2c67915ull,0xc67178f2e372532bull,
    0xca273eceea26619cull,0xd186b8c721c0c207ull,0xeada7dd6cde0eb1eull,0xf57d4f7fee6ed178ull,0x06f067aa72176fbaull,0x0a637dc5a2c898a6ull,0x113f9804bef90daeull,0x1b710b35131c471bull,
    0x28db77f523047d84ull,0x32caab7b40c72493ull,0x3c9ebe0a15c9bebcull,0x431d67c49c100d4cull,0x4cc5d4becb3e42b6ull,0x597f299cfc657e2aull,0x5fcb6fab3ad6faecull,0x6c44198c4a475817ull };
static void vc_sha512_blk(vm_sha512* c, const uint8_t* p) {
    uint64_t w[80], v[8];
    for (int i = 0; i < 16; i++) { w[i] = 0; for (int j = 0; j < 8; j++) w[i] = (w[i] << 8) | p[8 * i + j]; }
    for (int i = 16; i < 80; i++) {
        uint64_t s0 = vc_ror64(w[i - 15], 1) ^ vc_ror64(w[i - 15], 8) ^ (w[i - 15] >> 7), s1 = vc_ror64(w[i - 2], 19) ^ vc_ror64(w[i - 2], 61) ^ (w[i - 2] >> 6);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    for (int i = 0; i < 8; i++) v[i] = c->h[i];
    for (int i = 0; i < 80; i++) {
        uint64_t S1 = vc_ror64(v[4], 14) ^ vc_ror64(v[4], 18) ^ vc_ror64(v[4], 41), ch = (v[4] & v[5]) ^ (~v[4] & v[6]);
        uint64_t t1 = v[7] + S1 + ch + vc_k512[i] + w[i];
        uint64_t S0 = vc_ror64(v[0], 28) ^ vc_ror64(v[0], 34) ^ vc_ror64(v[0], 39), mj = (v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]);
        uint64_t t2 = S0 + mj;
        v[7] = v[6]; v[6] = v[5]; v[5] = v[4]; v[4] = v[3] + t1; v[3] = v[2]; v[2] = v[1]; v[1] = v[0]; v[0] = t1 + t2;
    }
    for (int i = 0; i < 8; i++) c->h[i] += v[i];
}
static void vc_sha512_init(vm_sha512* c, int is384) {
    static const uint64_t i512[8] = { 0x6a09e667f3bcc908ull,0xbb67ae8584caa73bull,0x3c6ef372fe94f82bull,0xa54ff53a5f1d36f1ull,0x510e527fade682d1ull,0x9b05688c2b3e6c1full,0x1f83d9abfb41bd6bull,0x5be0cd19137e2179ull };
    static const uint64_t i384[8] = { 0xcbbb9d5dc1059ed8ull,0x629a292a367cd507ull,0x9159015a3070dd17ull,0x152fecd8f70e5939ull,0x67332667ffc00b31ull,0x8eb44a8768581511ull,0xdb0c2e0d64f98fa7ull,0x47b5481dbefa4fa4ull };
    for (int i = 0; i < 8; i++) c->h[i] = is384 ? i384[i] : i512[i]; c->n = 0; c->bl = 0; c->ausg = is384 ? 48 : 64;
}
static void vc_sha512_up(vm_sha512* c, const void* d, size_t n) {
    const uint8_t* p = (const uint8_t*)d; c->n += n;
    while (n) { uint32_t m = 128 - c->bl; if (m > n) m = (uint32_t)n; for (uint32_t i = 0; i < m; i++) c->b[c->bl + i] = p[i]; c->bl += m; p += m; n -= m; if (c->bl == 128) { vc_sha512_blk(c, c->b); c->bl = 0; } }
}
static void vc_sha512_fin(vm_sha512* c, uint8_t* o) {
    uint64_t bits = c->n * 8; uint8_t pad = 0x80; vc_sha512_up(c, &pad, 1); pad = 0;
    while (c->bl != 112) vc_sha512_up(c, &pad, 1);
    uint8_t l[16]; for (int i = 0; i < 8; i++) l[i] = 0; for (int i = 0; i < 8; i++) l[8 + i] = (uint8_t)(bits >> (56 - 8 * i));
    vc_sha512_up(c, l, 16);
    for (int i = 0; i < c->ausg / 8; i++) for (int j = 0; j < 8; j++) o[8 * i + j] = (uint8_t)(c->h[i] >> (56 - 8 * j));
}

/* einheitliche Hash-Schnittstelle: alg 1 SHA-1, 2 SHA-256, 3 SHA-384, 4 SHA-512 */
typedef struct { int alg; union { vm_sha1 s1; vm_sha256 s256; vm_sha512 s512; } u; } vm_hash;
static int vc_hash_len(int alg) { return alg == 1 ? 20 : alg == 2 ? 32 : alg == 3 ? 48 : alg == 4 ? 64 : 0; }
static int vc_hash_block(int alg) { return alg >= 3 ? 128 : 64; }
static void vc_h_init(vm_hash* h, int alg) {
    h->alg = alg;
    if (alg == 1) vc_sha1_init(&h->u.s1); else if (alg == 2) vc_sha256_init(&h->u.s256); else vc_sha512_init(&h->u.s512, alg == 3);
}
static void vc_h_up(vm_hash* h, const void* d, size_t n) {
    if (h->alg == 1) vc_sha1_up(&h->u.s1, d, n); else if (h->alg == 2) vc_sha256_up(&h->u.s256, d, n); else vc_sha512_up(&h->u.s512, d, n);
}
static void vc_h_fin(vm_hash* h, uint8_t* o) {
    if (h->alg == 1) vc_sha1_fin(&h->u.s1, o); else if (h->alg == 2) vc_sha256_fin(&h->u.s256, o); else vc_sha512_fin(&h->u.s512, o);
}
static void vc_hash(int alg, const void* d, size_t n, uint8_t* o) { vm_hash h; vc_h_init(&h, alg); vc_h_up(&h, d, n); vc_h_fin(&h, o); }

/* HMAC */
static void vc_hmac(int alg, const uint8_t* key, size_t kl, const uint8_t* d1, size_t n1, const uint8_t* d2, size_t n2, uint8_t* o) {
    uint8_t k[128], ip[128], op[128], in[64];
    int bl = vc_hash_block(alg), hl = vc_hash_len(alg);
    for (int i = 0; i < bl; i++) k[i] = 0;
    if (kl > (size_t)bl) vc_hash(alg, key, kl, k); else for (size_t i = 0; i < kl; i++) k[i] = key[i];
    for (int i = 0; i < bl; i++) { ip[i] = k[i] ^ 0x36; op[i] = k[i] ^ 0x5C; }
    vm_hash h; vc_h_init(&h, alg); vc_h_up(&h, ip, bl); if (n1) vc_h_up(&h, d1, n1); if (n2) vc_h_up(&h, d2, n2); vc_h_fin(&h, in);
    vc_h_init(&h, alg); vc_h_up(&h, op, bl); vc_h_up(&h, in, hl); vc_h_fin(&h, o);
}

/* ================================================================ Grosse Zahlen (32-Bit-Glieder, bis 4096 Bit) */
#define VC_BN 130
typedef struct { uint32_t w[VC_BN]; int n; } vc_bn;
static void vc_bn_aus_bytes(vc_bn* a, const uint8_t* b, size_t len) {
    for (int i = 0; i < VC_BN; i++) a->w[i] = 0;
    while (len && !*b) { b++; len--; }
    if (len > 4 * (VC_BN - 2)) len = 4 * (VC_BN - 2);
    for (size_t i = 0; i < len; i++) { size_t pos = len - 1 - i; a->w[pos / 4] |= (uint32_t)b[i] << (8 * (pos % 4)); }
    a->n = (int)((len + 3) / 4); if (!a->n) a->n = 1;
}
static void vc_bn_zu_bytes(const vc_bn* a, uint8_t* o, size_t len) {
    for (size_t i = 0; i < len; i++) { size_t pos = len - 1 - i; o[i] = pos / 4 < VC_BN ? (uint8_t)(a->w[pos / 4] >> (8 * (pos % 4))) : 0; }
}
static int vc_bn_cmp(const uint32_t* a, const uint32_t* b, int n) { for (int i = n - 1; i >= 0; i--) { if (a[i] != b[i]) return a[i] > b[i] ? 1 : -1; } return 0; }
static uint32_t vc_bn_sub(uint32_t* r, const uint32_t* a, const uint32_t* b, int n) {
    int64_t br = 0; for (int i = 0; i < n; i++) { int64_t d = (int64_t)a[i] - b[i] - br; br = d < 0; r[i] = (uint32_t)d; } return (uint32_t)br;
}
/* Montgomery: r = a*b/R mod m */
static void vc_mont_mul(uint32_t* r, const uint32_t* a, const uint32_t* b, const uint32_t* m, uint32_t m0inv, int n) {
    uint32_t t[VC_BN + 2]; for (int i = 0; i < n + 2; i++) t[i] = 0;
    for (int i = 0; i < n; i++) {
        uint64_t c = 0;
        for (int j = 0; j < n; j++) { uint64_t s = (uint64_t)t[j] + (uint64_t)a[j] * b[i] + c; t[j] = (uint32_t)s; c = s >> 32; }
        uint64_t s = (uint64_t)t[n] + c; t[n] = (uint32_t)s; t[n + 1] = (uint32_t)(s >> 32);
        uint32_t u = t[0] * m0inv; c = ((uint64_t)t[0] + (uint64_t)u * m[0]) >> 32;
        for (int j = 1; j < n; j++) { s = (uint64_t)t[j] + (uint64_t)u * m[j] + c; t[j - 1] = (uint32_t)s; c = s >> 32; }
        s = (uint64_t)t[n] + c; t[n - 1] = (uint32_t)s; t[n] = t[n + 1] + (uint32_t)(s >> 32);
    }
    if (t[n] || vc_bn_cmp(t, m, n) >= 0) vc_bn_sub(r, t, m, n); else for (int i = 0; i < n; i++) r[i] = t[i];
}
/* r = x^e mod m; m ungerade; Exponent als Bytes (Big Endian) */
static int vc_modexp(vc_bn* r, const vc_bn* x, const uint8_t* e, size_t el, const vc_bn* mod) {
    int n = mod->n; if (n < 1 || n > VC_BN - 2 || !(mod->w[0] & 1)) return 0;
    uint32_t m0inv; { uint32_t inv = mod->w[0]; for (int i = 0; i < 5; i++) inv *= 2 - mod->w[0] * inv; m0inv = (uint32_t)(0 - inv); }
    uint32_t rr[VC_BN + 2], one[VC_BN], xm[VC_BN], acc[VC_BN], t[VC_BN];
    /* R^2 mod m durch wiederholtes Verdoppeln */
    for (int i = 0; i < n; i++) rr[i] = 0;
    { /* R mod m: 2^(32n) mod m */
        uint32_t cur[VC_BN]; for (int i = 0; i < n; i++) cur[i] = 0;
        /* beginne mit 1 und verdopple 32n mal */
        cur[0] = 1;
        for (int k = 0; k < 64 * n; k++) {
            uint32_t c = 0; for (int i = 0; i < n; i++) { uint32_t nc = cur[i] >> 31; cur[i] = (cur[i] << 1) | c; c = nc; }
            if (c || vc_bn_cmp(cur, mod->w, n) >= 0) vc_bn_sub(cur, cur, mod->w, n);
            if (k == 32 * n - 1) for (int i = 0; i < n; i++) acc[i] = cur[i];            /* R mod m = Montgomery-Form von 1 */
        }
        for (int i = 0; i < n; i++) rr[i] = cur[i];                                       /* R^2 mod m */
    }
    for (int i = 0; i < n; i++) one[i] = 0; one[0] = 1;
    uint32_t xr[VC_BN]; for (int i = 0; i < n; i++) xr[i] = i < x->n ? x->w[i] : 0;
    if (vc_bn_cmp(xr, mod->w, n) >= 0) return 0;
    vc_mont_mul(xm, xr, rr, mod->w, m0inv, n);                                            /* x in Montgomery-Form */
    for (size_t bi = 0; bi < el; bi++) for (int b = 7; b >= 0; b--) {
        vc_mont_mul(t, acc, acc, mod->w, m0inv, n); for (int i = 0; i < n; i++) acc[i] = t[i];
        if ((e[bi] >> b) & 1) { vc_mont_mul(t, acc, xm, mod->w, m0inv, n); for (int i = 0; i < n; i++) acc[i] = t[i]; }
    }
    vc_mont_mul(t, acc, one, mod->w, m0inv, n);
    for (int i = 0; i < VC_BN; i++) r->w[i] = i < n ? t[i] : 0; r->n = n;
    return 1;
}

/* ================================================================ DER */
typedef struct { const uint8_t* p; uint32_t n; } vc_der;           /* Verweis auf Bytes */
/* liest Tag/Laenge bei p (< ende); liefert Inhaltsanfang in *c und Laenge in *cl, Gesamtlaenge des Elements in *tot; 0 bei Fehler */
static int vc_tlv(const uint8_t* p, const uint8_t* ende, uint8_t* tag, const uint8_t** c, uint32_t* cl, uint32_t* tot) {
    if (p + 2 > ende) return 0;
    *tag = p[0]; uint32_t l = p[1]; const uint8_t* q = p + 2;
    if (l & 0x80) { int k = l & 0x7F; if (k < 1 || k > 4 || q + k > ende) return 0; l = 0; for (int i = 0; i < k; i++) l = (l << 8) | *q++; }
    if ((uint64_t)(ende - q) < l) return 0;
    *c = q; *cl = l; *tot = (uint32_t)(q - p) + l; return 1;
}
/* naechstes Kind in [*pp, ende): setzt *pp hinter das Element */
static int vc_kind(const uint8_t** pp, const uint8_t* ende, uint8_t* tag, vc_der* inhalt, vc_der* ganz) {
    const uint8_t* c; uint32_t cl, tot;
    if (!vc_tlv(*pp, ende, tag, &c, &cl, &tot)) return 0;
    if (inhalt) { inhalt->p = c; inhalt->n = cl; }
    if (ganz) { ganz->p = *pp; ganz->n = tot; }
    *pp += tot; return 1;
}

/* ================================================================ X.509 (RSA) */
typedef struct {
    vc_der ganz, tbs, issuer, subject, serial, n, e, sig;
    int hash;                    /* Hash der Signatur: 1 SHA-1 ... 4 SHA-512, 0 unbekannt */
    int rsa;                     /* Schluessel ist RSA */
} vc_x509;
static int vc_oid_hash(const uint8_t* o, uint32_t l) {              /* sha*WithRSAEncryption */
    static const uint8_t pre[8] = { 0x2A, 0x86, 0x48, 0x86, 0xF7, 0x0D, 0x01, 0x01 };
    if (l == 9 && !__builtin_memcmp(o, pre, 8)) { switch (o[8]) { case 5: return 1; case 11: return 2; case 12: return 3; case 13: return 4; } }
    return 0;
}
static int vc_x509_lesen(vc_x509* x, const uint8_t* d, uint32_t len) {
    __builtin_memset(x, 0, sizeof *x);
    const uint8_t *p = d, *e = d + len; uint8_t t; vc_der in, ga;
    if (!vc_kind(&p, e, &t, &in, &ga) || t != 0x30) return 0;
    x->ganz.p = d; x->ganz.n = ga.n;
    const uint8_t* q = in.p; const uint8_t* qe = in.p + in.n; vc_der tb, tbg;
    if (!vc_kind(&q, qe, &t, &tb, &tbg) || t != 0x30) return 0;
    x->tbs = tbg;
    vc_der alg, sg; uint8_t t2;
    if (!vc_kind(&q, qe, &t2, &alg, 0) || t2 != 0x30) return 0;
    { const uint8_t* a = alg.p; vc_der oid; if (!vc_kind(&a, alg.p + alg.n, &t2, &oid, 0) || t2 != 6) return 0; x->hash = vc_oid_hash(oid.p, oid.n); }
    if (!vc_kind(&q, qe, &t2, &sg, 0) || t2 != 3 || sg.n < 2) return 0;
    x->sig.p = sg.p + 1; x->sig.n = sg.n - 1;
    /* TBS */
    const uint8_t* r = tb.p; const uint8_t* re = tb.p + tb.n; vc_der f;
    if (!vc_kind(&r, re, &t, &f, 0)) return 0;
    if (t == 0xA0) { if (!vc_kind(&r, re, &t, &f, 0)) return 0; }
    if (t != 2) return 0;
    x->serial = f;
    if (!vc_kind(&r, re, &t, &f, 0) || t != 0x30) return 0;                         /* Signaturalgorithmus */
    if (!vc_kind(&r, re, &t, &f, &x->issuer) || t != 0x30) return 0;
    if (!vc_kind(&r, re, &t, &f, 0) || t != 0x30) return 0;                         /* Gueltigkeit */
    if (!vc_kind(&r, re, &t, &f, &x->subject) || t != 0x30) return 0;
    vc_der spki; if (!vc_kind(&r, re, &t, &spki, 0) || t != 0x30) return 0;
    { const uint8_t* s = spki.p; const uint8_t* se = spki.p + spki.n; vc_der al, bs, oid;
      if (!vc_kind(&s, se, &t, &al, 0) || t != 0x30) return 0;
      if (!vc_kind(&s, se, &t, &bs, 0) || t != 3 || bs.n < 2) return 0;
      const uint8_t* a = al.p; if (!vc_kind(&a, al.p + al.n, &t, &oid, 0) || t != 6) return 0;
      static const uint8_t rsa[9] = { 0x2A, 0x86, 0x48, 0x86, 0xF7, 0x0D, 0x01, 0x01, 0x01 };
      if (oid.n == 9 && !__builtin_memcmp(oid.p, rsa, 9)) {
          const uint8_t* k = bs.p + 1; vc_der ks, nn, ee;
          if (!vc_kind(&k, bs.p + bs.n, &t, &ks, 0) || t != 0x30) return 0;
          const uint8_t* kk = ks.p;
          if (!vc_kind(&kk, ks.p + ks.n, &t, &nn, 0) || t != 2) return 0;
          if (!vc_kind(&kk, ks.p + ks.n, &t, &ee, 0) || t != 2) return 0;
          while (nn.n > 1 && !nn.p[0]) { nn.p++; nn.n--; }
          x->n = nn; x->e = ee; x->rsa = 1;
      } }
    return 1;
}
static int vc_der_gleich(vc_der a, vc_der b) { return a.n == b.n && !__builtin_memcmp(a.p, b.p, a.n); }

/* PKCS#1 v1.5 Signaturpruefung: sig gegen digest (Laenge nach Hash) mit Schluessel n,e */
static int vc_rsa_pruefen(vc_der n, vc_der e, int hash, const uint8_t* sig, uint32_t sl, const uint8_t* digest) {
    static const uint8_t di1[15] = { 0x30,0x21,0x30,0x09,0x06,0x05,0x2B,0x0E,0x03,0x02,0x1A,0x05,0x00,0x04,0x14 };
    static const uint8_t di256[19] = { 0x30,0x31,0x30,0x0D,0x06,0x09,0x60,0x86,0x48,0x01,0x65,0x03,0x04,0x02,0x01,0x05,0x00,0x04,0x20 };
    static const uint8_t di384[19] = { 0x30,0x41,0x30,0x0D,0x06,0x09,0x60,0x86,0x48,0x01,0x65,0x03,0x04,0x02,0x02,0x05,0x00,0x04,0x30 };
    static const uint8_t di512[19] = { 0x30,0x51,0x30,0x0D,0x06,0x09,0x60,0x86,0x48,0x01,0x65,0x03,0x04,0x02,0x03,0x05,0x00,0x04,0x40 };
    const uint8_t* pre = hash == 1 ? di1 : hash == 2 ? di256 : hash == 3 ? di384 : di512; uint32_t pl = hash == 1 ? 15 : 19;
    uint32_t hl = (uint32_t)vc_hash_len(hash);
    if (!hash || n.n < 64 || n.n > 512 || sl != n.n) return 0;
    static vc_bn bn_n, bn_s, bn_m; uint8_t em[512];
    vc_bn_aus_bytes(&bn_n, n.p, n.n); vc_bn_aus_bytes(&bn_s, sig, sl);
    if (!vc_modexp(&bn_m, &bn_s, e.p, e.n, &bn_n)) return 0;
    vc_bn_zu_bytes(&bn_m, em, n.n);
    uint32_t tl = pl + hl;
    if (n.n < tl + 11 || em[0] != 0 || em[1] != 1) return 0;
    uint32_t ps = n.n - tl - 3;
    for (uint32_t i = 0; i < ps; i++) if (em[2 + i] != 0xFF) return 0;
    if (em[2 + ps] != 0) return 0;
    if (__builtin_memcmp(em + 3 + ps, pre, pl)) return 0;
    return !__builtin_memcmp(em + 3 + ps + pl, digest, hl);
}
/* Zertifikat c wurde vom Inhaber des Schluessels von iss signiert */
static int vc_x509_signiert_von(const vc_x509* c, const vc_x509* iss) {
    if (!iss->rsa || !c->hash || c->sig.n == 0) return 0;
    uint8_t d[64]; vc_hash(c->hash, c->tbs.p, c->tbs.n, d);
    return vc_rsa_pruefen(iss->n, iss->e, c->hash, c->sig.p, c->sig.n, d);
}

/* ================================================================ PKCS#7 (SignedData) */
#define VC_VERTRAUEN_MAX 128
typedef struct { const uint8_t* der; uint32_t len; } vc_zert;
typedef struct {
    int digest_alg; const uint8_t* digest; uint32_t digest_len;     /* Authenticode: DigestInfo aus SpcIndirectDataContent */
    vc_zert kette[8]; int kette_n;                                   /* Signer + Aussteller bis zum Vertrauensanker */
    int vertraut;                                                    /* Kette endet in einem vertrauenswuerdigen Zertifikat */
} vc_p7;
static int vc_oid_ist(vc_der o, const uint8_t* b, uint32_t l) { return o.n == l && !__builtin_memcmp(o.p, b, l); }
static int vc_hash_oid(vc_der o) {
    static const uint8_t s1[] = { 0x2B,0x0E,0x03,0x02,0x1A }, s256[] = { 0x60,0x86,0x48,0x01,0x65,0x03,0x04,0x02,0x01 },
        s384[] = { 0x60,0x86,0x48,0x01,0x65,0x03,0x04,0x02,0x02 }, s512[] = { 0x60,0x86,0x48,0x01,0x65,0x03,0x04,0x02,0x03 };
    if (vc_oid_ist(o, s1, 5)) return 1; if (vc_oid_ist(o, s256, 9)) return 2; if (vc_oid_ist(o, s384, 9)) return 3; if (vc_oid_ist(o, s512, 9)) return 4;
    return 0;
}
/*
 * Prueft eine PKCS#7-SignedData-Struktur.
 *  ext: Inhalt, ueber den signiert wurde (abgetrennte Signatur, z. B. UEFI-Variablen); 0 = Inhalt steckt in der Struktur (Authenticode)
 *  vertrauen: Zertifikate (X.509-DER), denen die Kette vertrauen darf
 * Rueckgabe 1 = Signatur stimmt und der Signer ist an einen Vertrauensanker gebunden (p->vertraut), 0 = Signatur ungueltig.
 */
static int vc_p7_pruefen(const uint8_t* d, uint32_t len, const uint8_t* ext, uint32_t extlen, const vc_zert* vertrauen, int nv, vc_p7* o) {
    static vc_x509 zs[24], vz[1]; int nz = 0; (void)vz;
    __builtin_memset(o, 0, sizeof *o);
    const uint8_t *p = d, *e = d + len; uint8_t t; vc_der in, ga;
    if (!vc_kind(&p, e, &t, &in, &ga) || t != 0x30) return 0;
    const uint8_t* q = in.p; const uint8_t* qe = in.p + in.n; vc_der f;
    const uint8_t* sd; const uint8_t* sde; vc_der v;
    if (q < qe && *q == 2) { sd = in.p; sde = in.p + in.n; }                         /* SignedData ohne ContentInfo (UEFI-Variablen) */
    else {
        if (!vc_kind(&q, qe, &t, &f, 0) || t != 6) return 0;                        /* OID signedData */
        if (!vc_kind(&q, qe, &t, &f, 0) || t != 0xA0) return 0;
        const uint8_t* s = f.p; if (!vc_kind(&s, f.p + f.n, &t, &f, 0) || t != 0x30) return 0;   /* SignedData */
        sd = f.p; sde = f.p + f.n;
    }
    if (!vc_kind(&sd, sde, &t, &v, 0) || t != 2) return 0;                          /* Version */
    if (!vc_kind(&sd, sde, &t, &v, 0) || t != 0x31) return 0;                       /* digestAlgorithms */
    vc_der ci; if (!vc_kind(&sd, sde, &t, &ci, 0) || t != 0x30) return 0;           /* contentInfo */
    /* eingebetteter Inhalt */
    vc_der inh = { 0, 0 }; int hat_inh = 0;
    { const uint8_t* c = ci.p; vc_der oid, ex; if (!vc_kind(&c, ci.p + ci.n, &t, &oid, 0) || t != 6) return 0;
      if (c < ci.p + ci.n) {
          if (!vc_kind(&c, ci.p + ci.n, &t, &ex, 0) || t != 0xA0) return 0;
          const uint8_t* x = ex.p; vc_der obj; uint8_t ot;
          if (vc_kind(&x, ex.p + ex.n, &ot, &obj, 0)) { inh = obj; hat_inh = 1;
              if (ot == 4) { /* OCTET STRING: Inhalt direkt */ } }
      } }
    /* Zertifikate */
    vc_der certs = { 0, 0 }; int hat_certs = 0;
    for (;;) {
        const uint8_t* save = sd; vc_der x;
        if (!vc_kind(&sd, sde, &t, &x, 0)) return 0;
        if (t == 0xA0) { certs = x; hat_certs = 1; continue; }
        if (t == 0xA1) continue;
        sd = save; break;
    }
    if (hat_certs) {
        const uint8_t* c = certs.p; vc_der cg;
        while (c < certs.p + certs.n && nz < 24) { if (!vc_kind(&c, certs.p + certs.n, &t, 0, &cg)) return 0; if (t == 0x30 && vc_x509_lesen(&zs[nz], cg.p, cg.n)) nz++; }
    }
    vc_der sis; if (!vc_kind(&sd, sde, &t, &sis, 0) || t != 0x31) return 0;           /* signerInfos */
    const uint8_t* si = sis.p; vc_der sinfo; if (!vc_kind(&si, sis.p + sis.n, &t, &sinfo, 0) || t != 0x30) return 0;
    const uint8_t* sp = sinfo.p; const uint8_t* spe = sinfo.p + sinfo.n; vc_der x, ias;
    if (!vc_kind(&sp, spe, &t, &x, 0) || t != 2) return 0;                          /* Version */
    if (!vc_kind(&sp, spe, &t, &ias, 0) || t != 0x30) return 0;                     /* issuerAndSerialNumber */
    vc_der siss, sser;
    { const uint8_t* a = ias.p; if (!vc_kind(&a, ias.p + ias.n, &t, 0, &siss) || t != 0x30) return 0; if (!vc_kind(&a, ias.p + ias.n, &t, &sser, 0) || t != 2) return 0; }
    vc_der dal; if (!vc_kind(&sp, spe, &t, &dal, 0) || t != 0x30) return 0;
    int dalg; { const uint8_t* a = dal.p; vc_der oid; if (!vc_kind(&a, dal.p + dal.n, &t, &oid, 0) || t != 6) return 0; dalg = vc_hash_oid(oid); }
    if (!dalg) return 0;
    vc_der attrs = { 0, 0 }, attrs_ganz = { 0, 0 }; int hat_attrs = 0;
    { const uint8_t* save = sp; vc_der g; if (!vc_kind(&sp, spe, &t, &x, &g)) return 0; if (t == 0xA0) { attrs = x; attrs_ganz = g; hat_attrs = 1; } else sp = save; }
    vc_der sal; if (!vc_kind(&sp, spe, &t, &sal, 0) || t != 0x30) return 0;
    vc_der sig; if (!vc_kind(&sp, spe, &t, &sig, 0) || t != 4) return 0;
    /* Signer-Zertifikat finden */
    int si_idx = -1;
    for (int i = 0; i < nz; i++) if (vc_der_gleich(zs[i].issuer, siss) && vc_der_gleich(zs[i].serial, sser)) { si_idx = i; break; }
    if (si_idx < 0) return 0;
    /* Inhalt-Hash */
    uint8_t dig[64]; int dl = vc_hash_len(dalg);
    const uint8_t* hdat; uint32_t hlen;
    if (ext) { hdat = ext; hlen = extlen; } else { if (!hat_inh) return 0; hdat = inh.p; hlen = inh.n; }
    vc_hash(dalg, hdat, hlen, dig);
    uint8_t sdig[64]; int shash = 0;
    if (hat_attrs) {
        /* messageDigest-Attribut pruefen */
        static const uint8_t md_oid[9] = { 0x2A,0x86,0x48,0x86,0xF7,0x0D,0x01,0x09,0x04 };
        int ok = 0; const uint8_t* a = attrs.p;
        while (a < attrs.p + attrs.n) {
            vc_der at; if (!vc_kind(&a, attrs.p + attrs.n, &t, &at, 0) || t != 0x30) return 0;
            const uint8_t* b = at.p; vc_der oid, vals;
            if (!vc_kind(&b, at.p + at.n, &t, &oid, 0) || t != 6 || !vc_kind(&b, at.p + at.n, &t, &vals, 0) || t != 0x31) return 0;
            if (vc_oid_ist(oid, md_oid, 9)) { const uint8_t* c = vals.p; vc_der dv; if (vc_kind(&c, vals.p + vals.n, &t, &dv, 0) && t == 4 && (int)dv.n == dl && !__builtin_memcmp(dv.p, dig, dl)) ok = 1; }
        }
        if (!ok) return 0;
        /* Signatur ist ueber die Attribute mit Tag 0x31 */
        static uint8_t tmp[4096]; if (attrs_ganz.n > sizeof tmp) return 0;
        __builtin_memcpy(tmp, attrs_ganz.p, attrs_ganz.n); tmp[0] = 0x31;
        vc_hash(dalg, tmp, attrs_ganz.n, sdig); shash = dalg;
    } else { __builtin_memcpy(sdig, dig, dl); shash = dalg; }
    (void)sal;
    if (!zs[si_idx].rsa) return 0;
    if (!vc_rsa_pruefen(zs[si_idx].n, zs[si_idx].e, shash, sig.p, sig.n, sdig)) return 0;
    /* Authenticode: DigestInfo aus SpcIndirectDataContent */
    if (!ext && hat_inh) {
        const uint8_t* c = inh.p; vc_der a1, di;
        if (vc_kind(&c, inh.p + inh.n, &t, &a1, 0) && t == 0x30 && vc_kind(&c, inh.p + inh.n, &t, &di, 0) && t == 0x30) {
            const uint8_t* g = di.p; vc_der al, dg;
            if (vc_kind(&g, di.p + di.n, &t, &al, 0) && t == 0x30 && vc_kind(&g, di.p + di.n, &t, &dg, 0) && t == 4) {
                const uint8_t* h = al.p; vc_der oid;
                if (vc_kind(&h, al.p + al.n, &t, &oid, 0) && t == 6) { o->digest_alg = vc_hash_oid(oid); o->digest = dg.p; o->digest_len = dg.n; }
            }
        }
    }
    /* Kette aufbauen */
    int cur = si_idx; o->kette_n = 0;
    for (int tiefe = 0; tiefe < 8; tiefe++) {
        o->kette[o->kette_n].der = zs[cur].ganz.p; o->kette[o->kette_n].len = zs[cur].ganz.n; o->kette_n++;
        for (int i = 0; i < nv; i++) if (vertrauen[i].len == zs[cur].ganz.n && !__builtin_memcmp(vertrauen[i].der, zs[cur].ganz.p, zs[cur].ganz.n)) { o->vertraut = 1; return 1; }
        /* Aussteller unter den Vertrauenszertifikaten? */
        for (int i = 0; i < nv; i++) {
            static vc_x509 ta; if (!vc_x509_lesen(&ta, vertrauen[i].der, vertrauen[i].len)) continue;
            if (vc_der_gleich(ta.subject, zs[cur].issuer) && vc_x509_signiert_von(&zs[cur], &ta)) {
                if (o->kette_n < 8) { o->kette[o->kette_n].der = ta.ganz.p; o->kette[o->kette_n].len = ta.ganz.n; o->kette_n++; }
                o->vertraut = 1; return 1;
            }
        }
        /* Aussteller unter den eingebetteten Zertifikaten */
        int nxt = -1;
        for (int i = 0; i < nz; i++) if (i != cur && vc_der_gleich(zs[i].subject, zs[cur].issuer) && vc_x509_signiert_von(&zs[cur], &zs[i])) { nxt = i; break; }
        if (nxt < 0) break;
        cur = nxt;
    }
    return 1;                                                                       /* Signatur gueltig, aber nicht vertraut */
}
/* ================================================================ Authenticode: PE-Hash und Signatur-Tabelle */
static inline uint32_t vc_le32(const uint8_t* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }
static inline uint16_t vc_le16(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }
/* Hash des PE-Abbilds nach Authenticode-Regeln; *sig/*siglen = Signatur-Tabelle (WIN_CERTIFICATE) falls vorhanden.
   Rueckgabe 0 = kein gueltiges PE */
static int vc_pe_hash(const uint8_t* im, uint32_t len, int alg, uint8_t* out, const uint8_t** sig, uint32_t* siglen) {
    if (sig) *sig = 0; if (siglen) *siglen = 0;
    if (len < 0x40 || im[0] != 'M' || im[1] != 'Z') return 0;
    uint32_t pe = vc_le32(im + 0x3C);
    if (pe > len || pe + 0x18 > len || pe + 0x78 > len || im[pe] != 'P' || im[pe + 1] != 'E') return 0;
    uint16_t nsec = vc_le16(im + pe + 6), osz = vc_le16(im + pe + 20);
    uint32_t opt = pe + 24; uint16_t mg = vc_le16(im + opt);
    uint32_t dd = opt + (mg == 0x20B ? 112 : 96);
    if (mg != 0x20B && mg != 0x10B) return 0;
    if (dd + 8 * 5 > len || opt + osz > len) return 0;
    uint32_t cks = opt + 64, secdir = dd + 4 * 8, shdr = vc_le32(im + opt + 60);
    uint32_t cert = vc_le32(im + secdir), certsz = vc_le32(im + secdir + 4);
    uint32_t sectab = opt + osz;
    if (shdr > len || shdr < secdir + 8 || sectab + 40u * nsec > len) return 0;
    if (certsz && (cert > len || certsz > len - cert)) return 0;
    vm_hash h; vc_h_init(&h, alg);
    vc_h_up(&h, im, cks); vc_h_up(&h, im + cks + 4, secdir - (cks + 4)); vc_h_up(&h, im + secdir + 8, shdr - (secdir + 8));
    uint32_t summe = shdr;
    /* Abschnitte nach Dateiposition sortiert */
    uint8_t used[96]; if (nsec > 96) return 0; for (int i = 0; i < nsec; i++) used[i] = 0;
    for (int k = 0; k < nsec; k++) {
        int best = -1; uint32_t bp = 0xFFFFFFFFu;
        for (int i = 0; i < nsec; i++) if (!used[i]) { uint32_t pr = vc_le32(im + sectab + 40 * i + 20); if (best < 0 || pr < bp) { best = i; bp = pr; } }
        used[best] = 1;
        uint32_t sz = vc_le32(im + sectab + 40 * best + 16);
        if (!sz) continue;
        if (bp > len || sz > len - bp) return 0;
        vc_h_up(&h, im + bp, sz); summe += sz;
    }
    uint32_t ende = certsz ? cert : len;
    if (len > summe) { uint32_t rest = ende > summe ? ende - summe : 0; if (rest) vc_h_up(&h, im + summe, rest); }
    vc_h_fin(&h, out);
    if (sig && certsz >= 8) { *sig = im + cert; *siglen = certsz; }
    return 1;
}
#endif
