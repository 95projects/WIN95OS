/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "ntlm.h"

/* Siehe ntlm.h. Reine Rechenroutinen; memcpy/memset kommen aus dem Kernel (string.c) bzw. der libc beim Test. */
#define KOPIE(d, s, n) __builtin_memcpy((d), (s), (n))
#define NULLEN(d, n)   __builtin_memset((d), 0, (n))

static inline uint32_t rol(uint32_t x, int n) { return (x << n) | (x >> (32 - n)); }
static inline uint32_t ror(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }
static inline uint32_t le32(const uint8_t* p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static inline void put_le32(uint8_t* p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }
static inline uint32_t be32(const uint8_t* p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | (uint32_t)p[3]; }
static inline void put_be32(uint8_t* p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }

/* ── Auffuellen nach MD-Art: 0x80, Nullen, 64-Bit-Laenge in Bits (MD4/MD5: klein-, SHA-256: grossendig) ── */
static size_t auffuellen(const void* daten, size_t len, uint8_t* blk, int gross) {
    /* liefert die Laenge des letzten (ein oder zwei) Blocks in blk[128]; der Aufrufer verarbeitet die vollen Bloecke selbst */
    size_t rest = len & 63;
    KOPIE(blk, (const uint8_t*)daten + (len - rest), rest);
    blk[rest] = 0x80;
    size_t gesamt = (rest < 56) ? 64 : 128;
    NULLEN(blk + rest + 1, gesamt - rest - 1);
    uint64_t bits = (uint64_t)len * 8;
    for (int i = 0; i < 8; i++) blk[gesamt - 8 + i] = gross ? (uint8_t)(bits >> (56 - 8 * i)) : (uint8_t)(bits >> (8 * i));
    return gesamt;
}

/* ── MD4 (RFC 1320) ── */
static void md4_block(uint32_t s[4], const uint8_t* b) {
    uint32_t x[16]; for (int i = 0; i < 16; i++) x[i] = le32(b + 4 * i);
    uint32_t a = s[0], bb = s[1], c = s[2], d = s[3];
#define F(x, y, z) (((x) & (y)) | (~(x) & (z)))
#define G(x, y, z) (((x) & (y)) | ((x) & (z)) | ((y) & (z)))
#define H(x, y, z) ((x) ^ (y) ^ (z))
#define R1(a, b, c, d, k, sh) a = rol(a + F(b, c, d) + x[k], sh)
#define R2(a, b, c, d, k, sh) a = rol(a + G(b, c, d) + x[k] + 0x5a827999u, sh)
#define R3(a, b, c, d, k, sh) a = rol(a + H(b, c, d) + x[k] + 0x6ed9eba1u, sh)
    for (int i = 0; i < 16; i += 4) { R1(a, bb, c, d, i, 3); R1(d, a, bb, c, i + 1, 7); R1(c, d, a, bb, i + 2, 11); R1(bb, c, d, a, i + 3, 19); }
    for (int i = 0; i < 4; i++)     { R2(a, bb, c, d, i, 3); R2(d, a, bb, c, i + 4, 5); R2(c, d, a, bb, i + 8, 9); R2(bb, c, d, a, i + 12, 13); }
    static const int o3[4] = { 0, 2, 1, 3 };
    for (int j = 0; j < 4; j++) { int i = o3[j]; R3(a, bb, c, d, i, 3); R3(d, a, bb, c, i + 8, 9); R3(c, d, a, bb, i + 4, 11); R3(bb, c, d, a, i + 12, 15); }
    s[0] += a; s[1] += bb; s[2] += c; s[3] += d;
#undef F
#undef G
#undef H
#undef R1
#undef R2
#undef R3
}

void md4(const void* daten, size_t len, uint8_t aus[16]) {
    uint32_t s[4] = { 0x67452301u, 0xefcdab89u, 0x98badcfeu, 0x10325476u };
    size_t voll = len & ~(size_t)63;
    for (size_t i = 0; i < voll; i += 64) md4_block(s, (const uint8_t*)daten + i);
    uint8_t blk[128]; size_t n = auffuellen(daten, len, blk, 0);
    for (size_t i = 0; i < n; i += 64) md4_block(s, blk + i);
    for (int i = 0; i < 4; i++) put_le32(aus + 4 * i, s[i]);
}

/* ── MD5 (RFC 1321) ── */
static const uint32_t MD5_K[64] = {
    0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501,
    0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821,
    0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8,
    0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a,
    0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70,
    0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665,
    0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1,
    0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391 };
static const uint8_t MD5_S[64] = { 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20,
                                   4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21 };

static void md5_block(uint32_t s[4], const uint8_t* b) {
    uint32_t m[16]; for (int i = 0; i < 16; i++) m[i] = le32(b + 4 * i);
    uint32_t a = s[0], bb = s[1], c = s[2], d = s[3];
    for (int i = 0; i < 64; i++) {
        uint32_t f; int g;
        if (i < 16)      { f = (bb & c) | (~bb & d); g = i; }
        else if (i < 32) { f = (d & bb) | (~d & c); g = (5 * i + 1) & 15; }
        else if (i < 48) { f = bb ^ c ^ d; g = (3 * i + 5) & 15; }
        else             { f = c ^ (bb | ~d); g = (7 * i) & 15; }
        uint32_t t = d; d = c; c = bb;
        bb = bb + rol(a + f + MD5_K[i] + m[g], MD5_S[i]);
        a = t;
    }
    s[0] += a; s[1] += bb; s[2] += c; s[3] += d;
}

void md5(const void* daten, size_t len, uint8_t aus[16]) {
    uint32_t s[4] = { 0x67452301u, 0xefcdab89u, 0x98badcfeu, 0x10325476u };
    size_t voll = len & ~(size_t)63;
    for (size_t i = 0; i < voll; i += 64) md5_block(s, (const uint8_t*)daten + i);
    uint8_t blk[128]; size_t n = auffuellen(daten, len, blk, 0);
    for (size_t i = 0; i < n; i += 64) md5_block(s, blk + i);
    for (int i = 0; i < 4; i++) put_le32(aus + 4 * i, s[i]);
}

/* ── SHA-256 (FIPS 180-4) ── */
static const uint32_t SHA_K[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2 };

static void sha_block(uint32_t h[8], const uint8_t* b) {
    uint32_t w[64];
    for (int i = 0; i < 16; i++) w[i] = be32(b + 4 * i);
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = ror(w[i - 15], 7) ^ ror(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = ror(w[i - 2], 17) ^ ror(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = h[0], bb = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
    for (int i = 0; i < 64; i++) {
        uint32_t t1 = hh + (ror(e, 6) ^ ror(e, 11) ^ ror(e, 25)) + ((e & f) ^ (~e & g)) + SHA_K[i] + w[i];
        uint32_t t2 = (ror(a, 2) ^ ror(a, 13) ^ ror(a, 22)) + ((a & bb) ^ (a & c) ^ (bb & c));
        hh = g; g = f; f = e; e = d + t1; d = c; c = bb; bb = a; a = t1 + t2;
    }
    h[0] += a; h[1] += bb; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
}

void sha256(const void* daten, size_t len, uint8_t aus[32]) {
    uint32_t h[8] = { 0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au, 0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u };
    size_t voll = len & ~(size_t)63;
    for (size_t i = 0; i < voll; i += 64) sha_block(h, (const uint8_t*)daten + i);
    uint8_t blk[128]; size_t n = auffuellen(daten, len, blk, 1);
    for (size_t i = 0; i < n; i += 64) sha_block(h, blk + i);
    for (int i = 0; i < 8; i++) put_be32(aus + 4 * i, h[i]);
}

/* ── HMAC (RFC 2104) ── */
void hmac_md5(const uint8_t* schluessel, size_t klen, const void* d1, size_t l1, const void* d2, size_t l2, uint8_t aus[16]) {
    uint8_t k[64]; NULLEN(k, 64);
    if (klen > 64) md5(schluessel, klen, k); else KOPIE(k, schluessel, klen);
    uint8_t ipad[64], opad[64];
    for (int i = 0; i < 64; i++) { ipad[i] = k[i] ^ 0x36; opad[i] = k[i] ^ 0x5c; }
    /* innen: md5(ipad || d1 || d2) in einem Puffer (Nachrichten sind hier klein: Challenge + Blob, wenige KB) */
    size_t n = 64 + l1 + l2;
    uint8_t stapel[512]; uint8_t* buf = stapel; static uint8_t gross[8192];
    if (n > sizeof stapel) { if (n > sizeof gross) { NULLEN(aus, 16); return; } buf = gross; }
    KOPIE(buf, ipad, 64); if (l1) KOPIE(buf + 64, d1, l1); if (l2) KOPIE(buf + 64 + l1, d2, l2);
    uint8_t innen[16]; md5(buf, n, innen);
    uint8_t ob[64 + 16]; KOPIE(ob, opad, 64); KOPIE(ob + 64, innen, 16);
    md5(ob, sizeof ob, aus);
}

void hmac_sha256(const uint8_t* schluessel, size_t klen, const void* daten, size_t len, uint8_t aus[32]) {
    uint8_t k[64]; NULLEN(k, 64);
    if (klen > 64) sha256(schluessel, klen, k); else KOPIE(k, schluessel, klen);
    uint8_t ipad[64], opad[64];
    for (int i = 0; i < 64; i++) { ipad[i] = k[i] ^ 0x36; opad[i] = k[i] ^ 0x5c; }
    /* innen: Zustand nach dem ipad-Block fortsetzen, damit die (bis zu 64 KB grosse) Nachricht nicht kopiert werden muss */
    uint32_t h[8] = { 0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au, 0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u };
    sha_block(h, ipad);
    size_t voll = len & ~(size_t)63;
    for (size_t i = 0; i < voll; i += 64) sha_block(h, (const uint8_t*)daten + i);
    uint8_t blk[128]; size_t rest = len & 63;
    KOPIE(blk, (const uint8_t*)daten + voll, rest); blk[rest] = 0x80;
    size_t gesamt = (rest < 56) ? 64 : 128; NULLEN(blk + rest + 1, gesamt - rest - 1);
    uint64_t bits = ((uint64_t)len + 64) * 8;
    for (int i = 0; i < 8; i++) blk[gesamt - 8 + i] = (uint8_t)(bits >> (56 - 8 * i));
    for (size_t i = 0; i < gesamt; i += 64) sha_block(h, blk + i);
    uint8_t innen[32]; for (int i = 0; i < 8; i++) put_be32(innen + 4 * i, h[i]);
    uint8_t ob[64 + 32]; KOPIE(ob, opad, 64); KOPIE(ob + 64, innen, 32);
    sha256(ob, sizeof ob, aus);
}

/* ── Text ── */
size_t utf8_zu_utf16(const char* s, uint16_t* aus, size_t max) {
    size_t n = 0;
    const uint8_t* p = (const uint8_t*)s;
    while (*p && n < max) {
        uint32_t cp; int extra;
        if (*p < 0x80) { cp = *p; extra = 0; }
        else if ((*p & 0xE0) == 0xC0) { cp = *p & 0x1F; extra = 1; }
        else if ((*p & 0xF0) == 0xE0) { cp = *p & 0x0F; extra = 2; }
        else if ((*p & 0xF8) == 0xF0) { cp = *p & 0x07; extra = 3; }
        else { cp = *p; extra = 0; }   /* kein gueltiges UTF-8: Byte als Latin-1-Zeichen nehmen */
        p++;
        for (int i = 0; i < extra && (*p & 0xC0) == 0x80; i++) cp = (cp << 6) | (*p++ & 0x3F);
        if (cp >= 0x10000) {
            if (n + 2 > max) break;
            cp -= 0x10000; aus[n++] = (uint16_t)(0xD800 + (cp >> 10)); aus[n++] = (uint16_t)(0xDC00 + (cp & 0x3FF));
        } else aus[n++] = (uint16_t)cp;
    }
    return n;
}

static void u16_le(const uint16_t* u, size_t n, uint8_t* aus) { for (size_t i = 0; i < n; i++) { aus[2 * i] = (uint8_t)u[i]; aus[2 * i + 1] = (uint8_t)(u[i] >> 8); } }

void ntlm_nt_hash(const char* kennwort, uint8_t aus[16]) {
    uint16_t u[130]; size_t n = utf8_zu_utf16(kennwort, u, 128);
    uint8_t b[260]; u16_le(u, n, b);
    md4(b, n * 2, aus);
}

void ntlm_v2_antwort(const char* benutzer, const char* domain, const uint8_t nt_hash[16],
                     const uint8_t server_challenge[8], const uint8_t* target_info, uint32_t ti_len,
                     uint64_t zeit, const uint8_t client_challenge[8],
                     uint8_t* nt_antwort, uint32_t* nt_len, uint8_t lm_antwort[24], uint8_t sitzungsschluessel[16]) {
    /* NTOWFv2 = HMAC_MD5(NT-Hash, UTF-16LE(GROSS(benutzer) + domain)) */
    uint16_t u[200]; size_t n = utf8_zu_utf16(benutzer, u, 100);
    for (size_t i = 0; i < n; i++) if (u[i] >= 'a' && u[i] <= 'z') u[i] = (uint16_t)(u[i] - 32);
    n += utf8_zu_utf16(domain, u + n, 100);
    uint8_t id[400]; u16_le(u, n, id);
    uint8_t ntowf[16]; hmac_md5(nt_hash, 16, id, n * 2, 0, 0, ntowf);

    /* temp = 01 01 | 6 Nullen | Zeit | Client-Challenge | 4 Nullen | TargetInfo | 4 Nullen */
    uint8_t* temp = nt_antwort + 16;
    uint32_t t = 0;
    temp[t++] = 1; temp[t++] = 1; for (int i = 0; i < 6; i++) temp[t++] = 0;
    for (int i = 0; i < 8; i++) temp[t++] = (uint8_t)(zeit >> (8 * i));
    KOPIE(temp + t, client_challenge, 8); t += 8;
    put_le32(temp + t, 0); t += 4;
    KOPIE(temp + t, target_info, ti_len); t += ti_len;
    put_le32(temp + t, 0); t += 4;

    uint8_t proof[16];
    hmac_md5(ntowf, 16, server_challenge, 8, temp, t, proof);
    KOPIE(nt_antwort, proof, 16);
    *nt_len = 16 + t;

    hmac_md5(ntowf, 16, server_challenge, 8, client_challenge, 8, lm_antwort);   /* LMv2 = HMAC + Client-Challenge */
    KOPIE(lm_antwort + 16, client_challenge, 8);

    hmac_md5(ntowf, 16, proof, 16, 0, 0, sitzungsschluessel);
}
