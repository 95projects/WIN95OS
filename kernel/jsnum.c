/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* 64-Bit-Gleitkomma fuer die JavaScript-Engine, siehe jsnum.h. */
#include "jsnum.h"

#ifdef JS_HOST
#include <string.h>
#else
#include "string.h"
#endif

typedef unsigned long long u64;
typedef unsigned int u32;
typedef union { double d; u64 u; } DU;
#define LD(a)   ({ DU t_; t_.u = (a); (long double)t_.d; })
#define BITS(x) ({ DU t_; t_.d = (double)(x); t_.u; })
#define SIGN    0x8000000000000000ULL
#define MANT    0x000FFFFFFFFFFFFFULL
#define INF_B   0x7FF0000000000000ULL
#define NAN_B   0x7FF8000000000000ULL

/* ---- x87 einstellen ---- */
static const unsigned short CW53 = 0x027F, CW64 = 0x037F, CW_AB = 0x067F, CW_AUF = 0x0A7F, CW_TRUNC = 0x0E7F;
static void cw(unsigned short w) { __asm__ volatile("fldcw %0" : : "m"(w)); }
void jn_init(void) { __asm__ volatile("fninit"); cw(CW53); }

/* ---- Klassifizierung ---- */
int jn_ist_nan(jn_t a) { return (a & ~SIGN) > INF_B; }
int jn_ist_inf(jn_t a) { return (a & ~SIGN) == INF_B; }
int jn_ist_negativ(jn_t a) { return (a & SIGN) != 0; }
static int ist_endlich(jn_t a) { return (a & ~SIGN) < INF_B; }

int jn_als_ganzzahl(jn_t a, long long* out) {
    if (a == 0) { *out = 0; return 1; }
    if (a == SIGN || !ist_endlich(a)) return 0;
    int e = (int)((a >> 52) & 0x7FF) - 1023;
    if (e < 0 || e > 53) return 0;
    u64 m = (a & MANT) | (1ULL << 52);
    long long v;
    if (e == 53) { if (a & MANT) return 0; v = 1LL << 53; }
    else if (e < 52) { if (m & ((1ULL << (52 - e)) - 1)) return 0; v = (long long)(m >> (52 - e)); }
    else v = (long long)(m << (e - 52));
    *out = (a & SIGN) ? -v : v; return 1;
}

jn_t jn_von_i64(long long n) { return BITS((long double)n); }

/* ---- Grundrechenarten ---- */
/* Ergebnisse im Unternormalbereich: x87 rundet erst auf 53 Bit und dann noch einmal beim Speichern -> hier exakt mit Ganzzahlen */
typedef unsigned __int128 u128;
static void zerl_norm(jn_t g, u64* m, int* e) {
    int ef = (int)((g >> 52) & 0x7FF);
    if (ef == 0) { *m = g & MANT; *e = -1074; } else { *m = (g & MANT) | (1ULL << 52); *e = ef - 1075; }
    if (*m) while (!(*m & (1ULL << 52))) { *m <<= 1; (*e)--; }
}
static jn_t verpacken(u64 sign, int e, u128 m) {      /* Wert = m * 2^e */
    if (m == 0) return sign;
    int p = 127; while (!((m >> p) & 1)) p--;
    int ex = e + p;
    if (ex >= 1024) return sign | INF_B;
    int shift = p - 52; if (ex < -1022) shift += -1022 - ex;
    u64 mant;
    if (shift <= 0) mant = (u64)(m << -shift);
    else if (shift >= 129) mant = 0;
    else {
        u128 half = (u128)1 << (shift - 1), rest = shift >= 128 ? m : (m & (((u128)1 << shift) - 1));
        mant = shift >= 128 ? 0 : (u64)(m >> shift);
        if (shift == 128) { half = (u128)1 << 127; }
        if (rest > half || (rest == half && (mant & 1))) mant++;
    }
    if (ex >= -1022) { u64 bits = ((u64)(ex + 1022) << 52) + mant; if (bits >= INF_B) bits = INF_B; return sign | bits; }
    return sign | mant;
}
static jn_t mul_genau(jn_t a, jn_t b) {
    u64 ma, mb; int ea, eb; zerl_norm(a, &ma, &ea); zerl_norm(b, &mb, &eb);
    return verpacken((a ^ b) & SIGN, ea + eb, (u128)ma * mb);
}
static jn_t div_genau(jn_t a, jn_t b) {
    u64 ma, mb; int ea, eb; zerl_norm(a, &ma, &ea); zerl_norm(b, &mb, &eb);
    u128 q = 0; u64 r = 0;
    for (int i = 116; i >= 0; i--) {
        u64 bit = i >= 64 ? (i - 64 <= 52 ? (ma >> (i - 64)) & 1 : 0) : 0;
        r = (r << 1) | bit; q <<= 1;
        if (r >= mb) { r -= mb; q |= 1; }
    }
    return verpacken((a ^ b) & SIGN, ea - eb - 65, (q << 1) | (r != 0));
}
static int klein_(jn_t r) { return (r & ~SIGN) < 0x0020000000000000ULL; }   /* kleiner als 2^-1022 (Unternormal, 0 eingeschlossen) */
jn_t jn_add(jn_t a, jn_t b) { long double x = LD(a), y = LD(b); return BITS(x + y); }
jn_t jn_sub(jn_t a, jn_t b) { long double x = LD(a), y = LD(b); return BITS(x - y); }
jn_t jn_mul(jn_t a, jn_t b) { long double x = LD(a), y = LD(b); jn_t r = BITS(x * y); if (klein_(r) && ist_endlich(a) && ist_endlich(b) && (a & ~SIGN) && (b & ~SIGN)) return mul_genau(a, b); return r; }
jn_t jn_div(jn_t a, jn_t b) { long double x = LD(a), y = LD(b); jn_t r = BITS(x / y); if (klein_(r) && ist_endlich(a) && ist_endlich(b) && (a & ~SIGN) && (b & ~SIGN)) return div_genau(a, b); return r; }
jn_t jn_neg(jn_t a) { return a ^ SIGN; }
int jn_lt(jn_t a, jn_t b) { long double x = LD(a), y = LD(b); return x < y; }
int jn_le(jn_t a, jn_t b) { long double x = LD(a), y = LD(b); return x <= y; }
int jn_gleich(jn_t a, jn_t b) { long double x = LD(a), y = LD(b); return x == y; }

jn_t jn_mod(jn_t a, jn_t b) {
    if (jn_ist_nan(a) || jn_ist_nan(b) || jn_ist_inf(a) || (b & ~SIGN) == 0) return NAN_B;
    if (jn_ist_inf(b) || (a & ~SIGN) == 0) return a;
    long double x = LD(a), y = LD(b);
    if (x < 0) x = -x;
    if (y < 0) y = -y;
    __asm__ volatile("1: fprem\n\tfnstsw %%ax\n\ttestb $4, %%ah\n\tjnz 1b" : "+t"(x) : "u"(y) : "ax", "cc");
    jn_t r = BITS(x);
    return (a & SIGN) ? (r ^ SIGN) : r;
}

long long jn_zu_int64(jn_t a) {
    if (jn_ist_nan(a)) return 0;
    long double x = LD(a);
    if (x >= 9223372036854775807.0L) return 0x7FFFFFFFFFFFFFFFLL;
    if (x <= -9223372036854775808.0L) return (long long)0x8000000000000000ULL;
    return (long long)x;                       /* gcc stellt dafuer auf Abschneiden um */
}
int jn_zu_int32(jn_t a) {
    if (!ist_endlich(a)) return 0;
    long double x = LD(a);
    if (x < 4294967296.0L && x > -4294967296.0L) return (int)(u32)(long long)x;
    jn_t m = jn_mod(a, BITS(4294967296.0L));
    return (int)(u32)(long long)LD(m);
}

/* ---- Runden ---- */
static long double rint_mode(long double x, unsigned short mode) {
    __asm__ volatile("fldcw %1\n\tfrndint\n\tfldcw %2" : "+t"(x) : "m"(mode), "m"(CW53));
    return x;
}
jn_t jn_floor(jn_t a) { if (!ist_endlich(a)) return a; return BITS(rint_mode(LD(a), CW_AB)); }
jn_t jn_ceil(jn_t a) { if (!ist_endlich(a)) return a; jn_t r = BITS(rint_mode(LD(a), CW_AUF)); if (r == 0 && (a & SIGN)) r = SIGN; return r; }
jn_t jn_trunc(jn_t a) { if (!ist_endlich(a)) return a; jn_t r = BITS(rint_mode(LD(a), CW_TRUNC)); if (r == 0 && (a & SIGN)) r = SIGN; return r; }
jn_t jn_runden(jn_t a) {
    if (!ist_endlich(a)) return a;
    long double x = LD(a);
    if (x >= 4503599627370496.0L || x <= -4503599627370496.0L) return a;
    cw(CW64); long double r = rint_mode(x + 0.5L, CW_AB); cw(CW53);
    jn_t b = BITS(r);
    if (r == 0 && ((a & SIGN) || x < 0)) b = SIGN;
    return b;
}

/* ---- Math ---- */
jn_t jn_sqrt(jn_t a) {
    if (jn_ist_nan(a)) return a;
    if ((a & ~SIGN) == 0) return a;
    if (a & SIGN) return NAN_B;
    long double x = LD(a); __asm__("fsqrt" : "+t"(x)); return BITS(x);
}
jn_t jn_sin(jn_t a) { if (!ist_endlich(a)) return NAN_B; long double x = LD(a); __asm__("fsin" : "+t"(x)); return BITS(x); }
jn_t jn_cos(jn_t a) { if (!ist_endlich(a)) return NAN_B; long double x = LD(a); __asm__("fcos" : "+t"(x)); return BITS(x); }
jn_t jn_tan(jn_t a) { if (!ist_endlich(a)) return NAN_B; long double x = LD(a); __asm__("fptan\n\tfstp %%st(0)" : "+t"(x)); return BITS(x); }
static long double atan2l_(long double y, long double x) { long double r; __asm__("fpatan" : "=t"(r) : "0"(x), "u"(y) : "st(1)"); return r; }
jn_t jn_atan2(jn_t y, jn_t x) {
    if (jn_ist_nan(x) || jn_ist_nan(y)) return NAN_B;
    return BITS(atan2l_(LD(y), LD(x)));
}
jn_t jn_atan(jn_t a) { if (jn_ist_nan(a)) return a; return BITS(atan2l_(LD(a), 1.0L)); }
jn_t jn_asin(jn_t a) {
    long double x = LD(a); if (jn_ist_nan(a) || x > 1 || x < -1) return NAN_B;
    cw(CW64); long double s = (1.0L - x) * (1.0L + x); __asm__("fsqrt" : "+t"(s)); jn_t r = BITS(atan2l_(x, s)); cw(CW53); return r;
}
jn_t jn_acos(jn_t a) {
    long double x = LD(a); if (jn_ist_nan(a) || x > 1 || x < -1) return NAN_B;
    cw(CW64); long double s = (1.0L - x) * (1.0L + x); __asm__("fsqrt" : "+t"(s)); jn_t r = BITS(atan2l_(s, x)); cw(CW53); return r;
}
/* 2^y in erweiterter Genauigkeit */
static long double exp2l_(long double y) {
    if (y > 1100.0L) return 1e4000L;
    if (y < -1200.0L) return 0.0L;
    long double i = rint_mode(y, 0x037F);      /* naechste ganze Zahl */
    long double f = y - i;
    __asm__("f2xm1" : "+t"(f));
    f += 1.0L;
    __asm__("fscale" : "+t"(f) : "u"(i));
    return f;
}
static long double log2l_(long double x) { long double r; __asm__("fld1\n\tfxch\n\tfyl2x" : "=t"(r) : "0"(x) : "st(1)"); return r; }
jn_t jn_exp(jn_t a) {
    if (jn_ist_nan(a)) return a;
    if (a == INF_B) return a;
    if (a == (INF_B | SIGN)) return 0;
    cw(CW64); long double r = exp2l_(LD(a) * 1.4426950408889634073599246810018921L); jn_t b = BITS(r); cw(CW53); return b;
}
jn_t jn_expm1(jn_t a) {
    if (jn_ist_nan(a) || a == INF_B) return a;
    if (a == (INF_B | SIGN)) return BITS(-1.0L);
    long double x = LD(a);
    if (x < 0 && x > -1e-18L) return a;
    if (x > 0 && x < 1e-18L) return a;
    cw(CW64);
    long double y = x * 1.4426950408889634073599246810018921L, r;
    if (y > -1.0L && y < 1.0L) { r = y; __asm__("f2xm1" : "+t"(r)); }
    else r = exp2l_(y) - 1.0L;
    jn_t b = BITS(r); cw(CW53); return b;
}
jn_t jn_log(jn_t a) {
    if (jn_ist_nan(a) || (a & SIGN && (a & ~SIGN))) return NAN_B;
    if ((a & ~SIGN) == 0) return INF_B | SIGN;
    if (a == INF_B) return a;
    cw(CW64); long double r = log2l_(LD(a)) * 0.693147180559945309417232121458176568L; jn_t b = BITS(r); cw(CW53); return b;
}
jn_t jn_log2(jn_t a) {
    if (jn_ist_nan(a) || (a & SIGN && (a & ~SIGN))) return NAN_B;
    if ((a & ~SIGN) == 0) return INF_B | SIGN;
    if (a == INF_B) return a;
    cw(CW64); jn_t b = BITS(log2l_(LD(a))); cw(CW53); return b;
}
jn_t jn_log10(jn_t a) {
    if (jn_ist_nan(a) || (a & SIGN && (a & ~SIGN))) return NAN_B;
    if ((a & ~SIGN) == 0) return INF_B | SIGN;
    if (a == INF_B) return a;
    cw(CW64); jn_t b = BITS(log2l_(LD(a)) * 0.301029995663981195213738894724493027L); cw(CW53); return b;
}
jn_t jn_log1p(jn_t a) {
    if (jn_ist_nan(a)) return a;
    long double x = LD(a);
    if (x < -1) return NAN_B;
    if (x == -1) return INF_B | SIGN;
    if (a == INF_B) return a;
    cw(CW64);
    long double r;
    if (x > -0.29L && x < 0.29L) { __asm__("fldln2\n\tfxch\n\tfyl2xp1" : "=t"(r) : "0"(x) : "st(1)"); }
    else r = log2l_(1.0L + x) * 0.693147180559945309417232121458176568L;
    jn_t b = BITS(r); cw(CW53); return b;
}
static int ist_ganz_(long double y) { return y == rint_mode(y, CW_TRUNC); }
static int ist_ungerade_(long double y) {
    if (y >= 9007199254740992.0L || y <= -9007199254740992.0L) return 0;
    long long n = (long long)y; return (n & 1) != 0;
}
jn_t jn_pow(jn_t a, jn_t b) {
    if ((b & ~SIGN) == 0) return BITS(1.0L);
    if (jn_ist_nan(a) || jn_ist_nan(b)) return NAN_B;
    long double x = LD(a), y = LD(b), ax = x < 0 ? -x : x;
    if (jn_ist_inf(b)) {
        if (ax == 1) return NAN_B;
        return ((ax > 1) == (y > 0)) ? INF_B : 0;
    }
    if ((a & ~SIGN) == 0) {
        int neg = (a & SIGN) && ist_ungerade_(y);
        if (y > 0) return neg ? SIGN : 0;
        return neg ? (INF_B | SIGN) : INF_B;
    }
    if (jn_ist_inf(a)) {
        int neg = x < 0 && ist_ungerade_(y);
        if (y > 0) return neg ? (INF_B | SIGN) : INF_B;
        return neg ? SIGN : 0;
    }
    int yganz = ist_ganz_(y);
    if (x < 0 && !yganz) return NAN_B;
    cw(CW64);
    long double r;
    if (yganz && y >= -64 && y <= 64) {
        long long n = (long long)(y < 0 ? -y : y); long double p = 1, q = x;
        while (n) { if (n & 1) p *= q; q *= q; n >>= 1; }
        r = y < 0 ? 1.0L / p : p;
    } else {
        long double l; __asm__("fyl2x" : "=t"(l) : "0"(ax), "u"(y) : "st(1)");
        r = exp2l_(l);
        if (x < 0 && ist_ungerade_(y)) r = -r;
    }
    jn_t res = BITS(r); cw(CW53); return res;
}
jn_t jn_sinh(jn_t a) {
    if (!ist_endlich(a) || (a & ~SIGN) == 0) return a;
    jn_t pos = a & ~SIGN, r;
    long double x = LD(pos);
    if (x > 700) r = BITS(LD(jn_exp(pos)) / 2);
    else { long double ex = LD(jn_expm1(pos)); cw(CW64); r = BITS((ex + ex / (ex + 1.0L)) / 2.0L); cw(CW53); }
    return (a & SIGN) ? (r ^ SIGN) : r;
}
jn_t jn_cosh(jn_t a) {
    if (jn_ist_nan(a)) return a;
    if (jn_ist_inf(a)) return INF_B;
    long double x = LD(a); if (x < 0) x = -x;
    if (x > 700) return BITS(LD(jn_exp(BITS(x))) / 2);
    cw(CW64); long double ex = exp2l_(x * 1.4426950408889634073599246810018921L); long double r = (ex + 1.0L / ex) / 2.0L; jn_t b = BITS(r); cw(CW53); return b;
}
jn_t jn_tanh(jn_t a) {
    if (jn_ist_nan(a) || (a & ~SIGN) == 0) return a;
    long double x = LD(a);
    if (x > 20) return BITS(1.0L);
    if (x < -20) return BITS(-1.0L);
    jn_t e = jn_expm1(BITS(x + x)); long double em = LD(e);
    cw(CW64); long double r = em / (em + 2.0L); jn_t b = BITS(r); cw(CW53); return b;
}
jn_t jn_cbrt(jn_t a) {
    if (!ist_endlich(a) || (a & ~SIGN) == 0) return a;
    long double x = LD(a), ax = x < 0 ? -x : x;
    cw(CW64);
    long double l; __asm__("fyl2x" : "=t"(l) : "0"(ax), "u"(1.0L / 3.0L) : "st(1)");
    long double r = exp2l_(l);
    r = r - (r * r * r - ax) / (3.0L * r * r);            /* ein Newton-Schritt */
    jn_t b = BITS(x < 0 ? -r : r); cw(CW53); return b;
}
jn_t jn_hypot(jn_t a, jn_t b) {
    if (jn_ist_inf(a) || jn_ist_inf(b)) return INF_B;
    if (jn_ist_nan(a) || jn_ist_nan(b)) return NAN_B;
    long double x = LD(a), y = LD(b); cw(CW64);
    long double s = x * x + y * y; __asm__("fsqrt" : "+t"(s)); jn_t r = BITS(s); cw(CW53); return r;
}

/* ---- Ganzzahl-Arithmetik fuer exakte Umwandlung Text <-> Zahl ---- */
#define BN 180
typedef struct { u32 w[BN]; int n; } big;
static void b_trim(big* b) { while (b->n > 0 && b->w[b->n - 1] == 0) b->n--; }
static void b_setu(big* b, u64 v) { b->n = 0; while (v) { b->w[b->n++] = (u32)v; v >>= 32; } }
static void b_muls(big* b, u32 m) {
    u64 c = 0;
    for (int i = 0; i < b->n; i++) { u64 t = (u64)b->w[i] * m + c; b->w[i] = (u32)t; c = t >> 32; }
    if (c && b->n < BN) b->w[b->n++] = (u32)c;
}
static void b_adds(big* b, u32 v) {
    u64 c = v;
    for (int i = 0; i < b->n && c; i++) { u64 t = (u64)b->w[i] + c; b->w[i] = (u32)t; c = t >> 32; }
    if (c && b->n < BN) b->w[b->n++] = (u32)c;
}
static void b_shl(big* b, int bits) {
    if (b->n == 0 || bits <= 0) return;
    int ws = bits / 32, bs = bits % 32;
    int nn = b->n + ws + 1; if (nn > BN) nn = BN;
    for (int i = nn - 1; i >= 0; i--) {
        int s = i - ws; u64 v = 0;
        if (s >= 0 && s < b->n) v = (u64)b->w[s] << bs;
        if (s - 1 >= 0 && s - 1 < b->n && bs) v |= (u64)b->w[s - 1] >> (32 - bs);
        else if (s - 1 >= 0 && s - 1 < b->n && !bs) v |= 0;
        b->w[i] = (u32)v;
    }
    b->n = nn; b_trim(b);
}
static int b_cmp(const big* a, const big* b) {
    if (a->n != b->n) return a->n < b->n ? -1 : 1;
    for (int i = a->n - 1; i >= 0; i--) if (a->w[i] != b->w[i]) return a->w[i] < b->w[i] ? -1 : 1;
    return 0;
}
static void b_pow(big* b, u32 base, u32 chunk, int chunk_exp, int k) {   /* b *= base^k */
    while (k >= chunk_exp) { b_muls(b, chunk); k -= chunk_exp; }
    u32 m = 1; while (k-- > 0) m *= base; if (m > 1) b_muls(b, m);
}
static void b_pow10(big* b, int k) { b_pow(b, 10, 1000000000u, 9, k); }
static void b_pow5(big* b, int k) { b_pow(b, 5, 1220703125u, 13, k); }
static int strncmp_(const char* a, const char* b, int n) { for (int i = 0; i < n; i++) if (a[i] != b[i]) return 1; return 0; }
static u32 b_divs(big* b, u32 d) {
    u64 r = 0;
    for (int i = b->n - 1; i >= 0; i--) { u64 cur = (r << 32) | b->w[i]; b->w[i] = (u32)(cur / d); r = cur % d; }
    b_trim(b); return (u32)r;
}
/* Ziffern der Ganzzahl (zerstoerend) ohne fuehrende Nullen und OHNE Nullen am Ende. *voll = Stellenzahl der ganzen Zahl. */
static int b_dez(big* b, char* out, int max, int* voll) {
    static char tmp[BN * 9 + 16]; int n = 0;
    while (b->n > 0) {
        u32 r = b_divs(b, 1000000000u);
        for (int i = 0; i < 9; i++) { tmp[n++] = (char)('0' + r % 10); r /= 10; }
    }
    while (n > 0 && tmp[n - 1] == '0') n--;      /* fuehrende Nullen (tmp ist rueckwaerts) */
    *voll = n;
    int first = 0; while (first < n && tmp[first] == '0') first++;
    int len = n - first; if (len > max) len = max;
    for (int i = 0; i < len; i++) out[i] = tmp[n - 1 - i];
    return len;
}

/* ---- Text -> Zahl ---- */
/* Vergleich: D * 10^k  gegen  M * 2^e2 */
static int vergleich_dez(const big* D, int k, u64 M, int e2) {
    static big L, R;     /* nur aus der Hauptschleife der Engine genutzt */
    L = *D; b_setu(&R, M);
    if (k >= 0) b_pow10(&L, k); else b_pow10(&R, -k);
    if (e2 >= 0) b_shl(&R, e2); else b_shl(&L, -e2);
    return b_cmp(&L, &R);
}
static void zerlege(jn_t g, u64* m, int* e, int* ef) {
    *ef = (int)((g >> 52) & 0x7FF);
    if (*ef == 0) { *m = g & MANT; *e = -1074; } else { *m = (g & MANT) | (1ULL << 52); *e = *ef - 1075; }
}
static jn_t dez_zu_double(const char* digs, int nd, int dexp, int sticky) {
    (void)sticky;
    if (nd == 0) return 0;
    int top = nd + dexp;
    if (top > 310) return INF_B;
    if (top < -324) return 0;
    if (nd <= 15 && dexp >= -22 && dexp <= 22) {
        u64 v = 0; for (int i = 0; i < nd; i++) v = v * 10 + (u64)(digs[i] - '0');
        long double d = (long double)v, p = 1.0L;
        for (int i = 0; i < (dexp < 0 ? -dexp : dexp); i++) p *= 10.0L;
        return BITS(dexp < 0 ? d / p : d * p);
    }
    static big D; D.n = 0;
    for (int i = 0; i < nd;) {
        int c = nd - i < 9 ? nd - i : 9; u32 chunk = 0, mul = 1;
        for (int j = 0; j < c; j++) { chunk = chunk * 10 + (u32)(digs[i + j] - '0'); mul *= 10; }
        b_muls(&D, mul); b_adds(&D, chunk); i += c;
    }
    /* erste Schaetzung in erweiterter Genauigkeit */
    cw(CW64);
    u64 w = 0; int used = nd < 19 ? nd : 19;
    for (int i = 0; i < used; i++) w = w * 10 + (u64)(digs[i] - '0');
    int e10 = dexp + (nd - used);
    long double ld = (long double)w, p = 1.0L, q = 10.0L;
    for (int n = e10 < 0 ? -e10 : e10; n; n >>= 1) { if (n & 1) p *= q; q *= q; }
    ld = e10 < 0 ? ld / p : ld * p;
    jn_t g = BITS(ld);
    cw(CW53);
    if (jn_ist_inf(g)) g = INF_B - 1;
    for (int iter = 0; iter < 12; iter++) {
        u64 m; int e, ef; zerlege(g, &m, &e, &ef);
        int c = vergleich_dez(&D, dexp, 2 * m + 1, e - 1);
        if (c > 0 || (c == 0 && (m & 1))) { if (g == INF_B - 1) return INF_B; g++; continue; }
        if (m != 0) {
            c = (m == (1ULL << 52) && ef > 1) ? vergleich_dez(&D, dexp, 4 * m - 1, e - 2) : vergleich_dez(&D, dexp, 2 * m - 1, e - 1);
            if (c < 0 || (c == 0 && (m & 1))) { g--; continue; }
        }
        break;
    }
    return g;
}
jn_t jn_lesen(const char* s, int* benutzt) {
    int i = 0, neg = 0; *benutzt = 0;
    if (s[i] == '+' || s[i] == '-') { neg = s[i] == '-'; i++; }
    if (s[i] == 'I' && !strncmp_(s + i, "Infinity", 8)) { *benutzt = i + 8; return neg ? (INF_B | SIGN) : INF_B; }
    char digs[800]; int nd = 0, dexp = 0, punkt = 0, sah = 0, sticky = 0;
    for (;; i++) {
        char c = s[i];
        if (c >= '0' && c <= '9') {
            sah = 1;
            if (nd == 0 && c == '0') { if (punkt) dexp--; }
            else if (nd < 770) { digs[nd++] = c; if (punkt) dexp--; }
            else { if (c != '0') sticky = 1; if (!punkt) dexp++; }
        } else if (c == '.' && !punkt) punkt = 1;
        else break;
    }
    if (!sah) return 0;
    if (s[i] == 'e' || s[i] == 'E') {
        int j = i + 1, eneg = 0, ev = 0, ed = 0;
        if (s[j] == '+' || s[j] == '-') { eneg = s[j] == '-'; j++; }
        while (s[j] >= '0' && s[j] <= '9') { if (ev < 100000) ev = ev * 10 + (s[j] - '0'); j++; ed++; }
        if (ed) { dexp += eneg ? -ev : ev; i = j; }
    }
    if (sticky && nd == 770) { digs[nd++] = '1'; dexp--; }
    while (nd > 0 && digs[nd - 1] == '0') { nd--; dexp++; }
    *benutzt = i;
    jn_t r = dez_zu_double(digs, nd, dexp, sticky);
    return neg ? (r ^ SIGN) : r;
}

/* ---- Zahl -> Text ---- */
/* exakte Dezimalziffern von a > 0 (endlich): Wert = 0.ds * 10^n10, ohne Nullen am Ende */
static int exakte_ziffern(jn_t a, char* ds, int max, int* n10) {
    u64 m; int e, ef; zerlege(a, &m, &e, &ef);
    static big B; b_setu(&B, m);
    int voll, len;
    if (e >= 0) { b_shl(&B, e); len = b_dez(&B, ds, max, &voll); *n10 = voll; }
    else { b_pow5(&B, -e); len = b_dez(&B, ds, max, &voll); *n10 = voll + e; }
    return len;
}
/* gerundete (halb nach oben) nd Ziffern; Rueckgabe: ggf. erhoehter n10 */
static int runde_ziffern(const char* ds, int len, int nd, char* out, int n10) {
    if (nd >= len) { for (int i = 0; i < nd; i++) out[i] = i < len ? ds[i] : '0'; return n10; }
    for (int i = 0; i < nd; i++) out[i] = ds[i];
    if (ds[nd] >= '5') {
        int i = nd - 1;
        while (i >= 0) { if (out[i] == '9') { out[i] = '0'; i--; } else { out[i]++; break; } }
        if (i < 0) { for (int j = nd - 1; j > 0; j--) out[j] = out[j - 1]; out[0] = '1'; return n10 + 1; }
    }
    return n10;
}
static int kurz_ziffern(jn_t a, char* out, int* n10) {       /* kuerzeste Ziffern, die zurueckfuehren */
    static char ds[820]; int e10;
    int len = exakte_ziffern(a, ds, 800, &e10);
    for (int nd = 1; nd <= 17; nd++) {
        char c[24]; int n = runde_ziffern(ds, len, nd, c, e10);
        int k = nd; while (k > 1 && c[k - 1] == '0') k--;
        if (dez_zu_double(c, k, n - k, 0) == a) { for (int i = 0; i < k; i++) out[i] = c[i]; *n10 = n; return k; }
    }
    int n = runde_ziffern(ds, len, 17, out, e10); *n10 = n; return 17;
}
static int anh(char* o, int p, int max, char c) { if (p < max - 1) o[p] = c; return p + 1; }
static int anh_zahl(char* o, int p, int max, int v) {
    char t[12]; int n = 0; if (v == 0) t[n++] = '0'; while (v > 0) { t[n++] = (char)('0' + v % 10); v /= 10; }
    while (n) p = anh(o, p, max, t[--n]); return p;
}
static int fertig(char* o, int p, int max) { if (p > max - 1) p = max - 1; o[p] = 0; return p; }
static int sonder(jn_t a, char* out, int max) {
    const char* t = 0;
    if (jn_ist_nan(a)) t = "NaN";
    else if (a == INF_B) t = "Infinity";
    else if (a == (INF_B | SIGN)) t = "-Infinity";
    else if ((a & ~SIGN) == 0) t = "0";
    if (!t) return -1;
    int p = 0; while (t[p]) p = anh(out, p, max, t[p]);
    return fertig(out, p, max);
}
int jn_text(jn_t a, char* out, int max) {
    int r = sonder(a, out, max); if (r >= 0) return r;
    int p = 0; if (a & SIGN) { p = anh(out, p, max, '-'); a &= ~SIGN; }
    char d[24]; int n, k = kurz_ziffern(a, d, &n);
    if (k <= n && n <= 21) { for (int i = 0; i < k; i++) p = anh(out, p, max, d[i]); for (int i = k; i < n; i++) p = anh(out, p, max, '0'); }
    else if (0 < n && n <= 21) { for (int i = 0; i < n; i++) p = anh(out, p, max, d[i]); p = anh(out, p, max, '.'); for (int i = n; i < k; i++) p = anh(out, p, max, d[i]); }
    else if (-6 < n && n <= 0) { p = anh(out, p, max, '0'); p = anh(out, p, max, '.'); for (int i = 0; i < -n; i++) p = anh(out, p, max, '0'); for (int i = 0; i < k; i++) p = anh(out, p, max, d[i]); }
    else {
        p = anh(out, p, max, d[0]);
        if (k > 1) { p = anh(out, p, max, '.'); for (int i = 1; i < k; i++) p = anh(out, p, max, d[i]); }
        p = anh(out, p, max, 'e'); int e = n - 1; p = anh(out, p, max, e < 0 ? '-' : '+'); p = anh_zahl(out, p, max, e < 0 ? -e : e);
    }
    return fertig(out, p, max);
}
int jn_text_fest(jn_t a, int f, char* out, int max) {
    int r = sonder(a, out, max); if (jn_ist_nan(a) || jn_ist_inf(a)) return r;
    int p = 0; jn_t b = a & ~SIGN;
    if (LD(b) >= 1e21L) return jn_text(a, out, max);
    if (f < 0) f = 0; if (f > 100) f = 100;
    char z[900]; int zl = 0;               /* Ziffern von round(x*10^f) */
    if (b == 0) { z[zl++] = '0'; }
    else {
        static char ds[820]; int n10; int len = exakte_ziffern(b, ds, 800, &n10);
        int ip = n10 + f;                  /* Ziffern vor dem Rundungspunkt */
        if (ip < 0) { z[zl++] = '0'; }
        else {
            char t[900]; for (int i = 0; i < ip; i++) t[i] = i < len ? ds[i] : '0';
            int up = ip < len ? ds[ip] >= '5' : 0;
            if (ip == 0) { zl = 0; if (up) z[zl++] = '1'; else z[zl++] = '0'; }
            else {
                if (up) { int i = ip - 1; while (i >= 0) { if (t[i] == '9') { t[i] = '0'; i--; } else { t[i]++; break; } } if (i < 0) { z[zl++] = '1'; } }
                for (int i = 0; i < ip; i++) z[zl++] = t[i];
            }
        }
    }
    int ganz = 0; for (int i = 0; i < zl; i++) if (z[i] != '0') { ganz = 1; break; }
    if ((a & SIGN) && (b != 0 || 1)) { if (ganz || b != 0) p = anh(out, p, max, '-'); }
    while (zl < f + 1) { for (int i = zl; i > 0; i--) z[i] = z[i - 1]; z[0] = '0'; zl++; }
    for (int i = 0; i < zl - f; i++) p = anh(out, p, max, z[i]);
    if (f > 0) { p = anh(out, p, max, '.'); for (int i = zl - f; i < zl; i++) p = anh(out, p, max, z[i]); }
    return fertig(out, p, max);
}
static int expo_format(char* out, int p, int max, const char* d, int nd, int e) {
    p = anh(out, p, max, d[0]);
    if (nd > 1) { p = anh(out, p, max, '.'); for (int i = 1; i < nd; i++) p = anh(out, p, max, d[i]); }
    p = anh(out, p, max, 'e'); p = anh(out, p, max, e < 0 ? '-' : '+'); p = anh_zahl(out, p, max, e < 0 ? -e : e);
    return p;
}
int jn_text_exponent(jn_t a, int f, char* out, int max) {
    int r = sonder(a, out, max); if (jn_ist_nan(a) || jn_ist_inf(a)) return r;
    int p = 0; if (a & SIGN) { p = anh(out, p, max, '-'); a &= ~SIGN; }
    char d[110]; int n10, nd;
    if (a == 0) { nd = f < 0 ? 1 : f + 1; for (int i = 0; i < nd; i++) d[i] = '0'; n10 = 1; }
    else if (f < 0) { nd = kurz_ziffern(a, d, &n10); }
    else { if (f > 100) f = 100; static char ds[820]; int e10; int len = exakte_ziffern(a, ds, 800, &e10); nd = f + 1; n10 = runde_ziffern(ds, len, nd, d, e10); }
    p = expo_format(out, p, max, d, nd, n10 - 1);
    return fertig(out, p, max);
}
int jn_text_praezision(jn_t a, int pr, char* out, int max) {
    int r = sonder(a, out, max); if (jn_ist_nan(a) || jn_ist_inf(a)) return r;
    int p = 0; if (a & SIGN) { p = anh(out, p, max, '-'); a &= ~SIGN; }
    if (pr < 1) pr = 1; if (pr > 100) pr = 100;
    char d[110]; int n10;
    if (a == 0) { for (int i = 0; i < pr; i++) d[i] = '0'; n10 = 1; }
    else { static char ds[820]; int e10; int len = exakte_ziffern(a, ds, 800, &e10); n10 = runde_ziffern(ds, len, pr, d, e10); }
    int e = n10 - 1;
    if (e < -6 || e >= pr) { p = expo_format(out, p, max, d, pr, e); return fertig(out, p, max); }
    if (e >= 0) {
        for (int i = 0; i <= e; i++) p = anh(out, p, max, d[i]);
        if (pr > e + 1) { p = anh(out, p, max, '.'); for (int i = e + 1; i < pr; i++) p = anh(out, p, max, d[i]); }
    } else {
        p = anh(out, p, max, '0'); p = anh(out, p, max, '.');
        for (int i = 0; i < -(e + 1); i++) p = anh(out, p, max, '0');
        for (int i = 0; i < pr; i++) p = anh(out, p, max, d[i]);
    }
    return fertig(out, p, max);
}
int jn_text_basis(jn_t a, int basis, char* out, int max) {
    if (basis == 10) return jn_text(a, out, max);
    int r = sonder(a, out, max); if (jn_ist_nan(a) || jn_ist_inf(a) || (a & ~SIGN) == 0) return r;
    int p = 0; if (a & SIGN) { p = anh(out, p, max, '-'); a &= ~SIGN; }
    static const char Z[] = "0123456789abcdefghijklmnopqrstuvwxyz";
    long double x = LD(a), ip = rint_mode(x, CW_TRUNC), fr = x - ip;
    char t[1100]; int n = 0;
    if (ip < 18446744073709551615.0L) { u64 v = (u64)ip; if (!v) t[n++] = '0'; while (v) { t[n++] = Z[v % (u32)basis]; v /= (u32)basis; } }
    else { long double q = ip; while (q >= 1 && n < 1050) { long double dv = rint_mode(q / basis, CW_TRUNC); int dg = (int)(q - dv * basis); t[n++] = Z[dg < 0 ? 0 : dg % basis]; q = dv; } }
    while (n) p = anh(out, p, max, t[--n]);
    if (fr > 0) {
        p = anh(out, p, max, '.');
        for (int i = 0; i < 52 && fr > 0; i++) { fr *= basis; long double dg = rint_mode(fr, CW_TRUNC); p = anh(out, p, max, Z[(int)dg]); fr -= dg; }
    }
    return fertig(out, p, max);
}
