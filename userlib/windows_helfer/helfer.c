/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* w95crt.dll — Hilfs-DLL der Windows-Schicht von Win95OS.
 *
 * Enthaelt C-Laufzeit-Funktionen, die der Kern nicht selbst nachbildet (Mathe, qsort, scanf, strtod, Wide-Zeichen, Zeit,
 * Umgebung, einfache Dateifunktionen ...). Sie wird mit mingw-w64 gebaut (tools/windows_helfer_bauen.sh) und im Kern
 * eingebettet (kernel/windows_helfer.c). Ihre eigenen Importe (malloc, memcpy, kernel32 ...) loest der Kern wie bei jedem Programm auf.
 * Funktionen, die der Kern selbst anbietet, werden hier NICHT exportiert (der Kern hat Vorrang). */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <math.h>
#include <wchar.h>
#include <wctype.h>
#include <time.h>
#include <errno.h>
#include <limits.h>
#include <stdint.h>

BOOL WINAPI DllMain(HINSTANCE h, DWORD r, LPVOID x) { (void)h; (void)r; (void)x; return TRUE; }

/* ───── qsort / bsearch ───── */
static void tausch(char* a, char* b, size_t n) { while (n--) { char t = *a; *a++ = *b; *b++ = t; } }
typedef int (*cmp_t)(const void*, const void*);
typedef int (*cmps_t)(void*, const void*, const void*);
static void sift(char* base, size_t n, size_t sz, size_t i, cmps_t c, void* ctx) {
    for (;;) {
        size_t l = 2 * i + 1, r = l + 1, m = i;
        if (l < n && c(ctx, base + l * sz, base + m * sz) > 0) m = l;
        if (r < n && c(ctx, base + r * sz, base + m * sz) > 0) m = r;
        if (m == i) return;
        tausch(base + i * sz, base + m * sz, sz); i = m;
    }
}
static void insertion(char* base, size_t n, size_t sz, cmps_t c, void* ctx) {
    for (size_t i = 1; i < n; i++) for (size_t j = i; j > 0 && c(ctx, base + (j - 1) * sz, base + j * sz) > 0; j--) tausch(base + (j - 1) * sz, base + j * sz, sz);
}
static void sortiere(char* base, size_t n, size_t sz, cmps_t c, void* ctx, int tiefe) {
    while (n > 16) {
        if (tiefe-- <= 0) { for (size_t i = n / 2; i-- > 0;) sift(base, n, sz, i, c, ctx); for (size_t e = n; e-- > 1;) { tausch(base, base + e * sz, sz); sift(base, e, sz, 0, c, ctx); } return; }
        char* a = base; char* m = base + (n / 2) * sz; char* z = base + (n - 1) * sz;
        if (c(ctx, a, m) > 0) tausch(a, m, sz);
        if (c(ctx, m, z) > 0) { tausch(m, z, sz); if (c(ctx, a, m) > 0) tausch(a, m, sz); }
        tausch(m, base + (n - 2) * sz, sz);   /* Pivot nach n-2 */
        char* piv = base + (n - 2) * sz;
        size_t i = 0, j = n - 2;
        for (;;) {
            while (c(ctx, base + (++i) * sz, piv) < 0) { }
            while (j > 0 && c(ctx, base + (--j) * sz, piv) > 0) { }
            if (i >= j) break;
            tausch(base + i * sz, base + j * sz, sz);
        }
        tausch(base + i * sz, piv, sz);
        size_t links = i, rechts = n - i - 1;
        if (links < rechts) { sortiere(base, links, sz, c, ctx, tiefe); base += (i + 1) * sz; n = rechts; }
        else { sortiere(base + (i + 1) * sz, rechts, sz, c, ctx, tiefe); n = links; }
    }
    insertion(base, n, sz, c, ctx);
}
struct cmpbox { cmp_t f; };
static int cmp_ohne_ctx(void* ctx, const void* a, const void* b) { return ((struct cmpbox*)ctx)->f(a, b); }
void w95_qsort(void* base, size_t n, size_t sz, cmp_t c) { struct cmpbox b = { c }; if (n > 1 && sz) sortiere((char*)base, n, sz, cmp_ohne_ctx, &b, 64); }
void w95_qsort_s(void* base, size_t n, size_t sz, cmps_t c, void* ctx) { if (n > 1 && sz) sortiere((char*)base, n, sz, c, ctx, 64); }
void* w95_bsearch(const void* key, const void* base, size_t n, size_t sz, cmp_t c) {
    size_t lo = 0, hi = n;
    while (lo < hi) { size_t m = lo + (hi - lo) / 2; const char* p = (const char*)base + m * sz; int r = c(key, p); if (!r) return (void*)p; if (r < 0) hi = m; else lo = m + 1; }
    return 0;
}
void* w95_bsearch_s(const void* key, const void* base, size_t n, size_t sz, cmps_t c, void* ctx) {
    size_t lo = 0, hi = n;
    while (lo < hi) { size_t m = lo + (hi - lo) / 2; const char* p = (const char*)base + m * sz; int r = c(ctx, key, p); if (!r) return (void*)p; if (r < 0) hi = m; else lo = m + 1; }
    return 0;
}

/* ───── Mathe (die nicht in libmingwex stehen: ueber long double / Bitoperationen) ───── */
double w95_tan(double x) { return (double)tanl((long double)x); }
double w95_atan(double x) { return (double)atanl((long double)x); }
double w95_asin(double x) { return (double)asinl((long double)x); }
double w95_acos(double x) { return (double)acosl((long double)x); }
double w95_sinh(double x) { return (double)sinhl((long double)x); }
double w95_cosh(double x) { return (double)coshl((long double)x); }
double w95_tanh(double x) { return (double)tanhl((long double)x); }
double w95_log10(double x) { return (double)log10l((long double)x); }
double w95_frexp(double x, int* e) {
    union { double d; uint64_t u; } v = { x };
    int ex = (int)((v.u >> 52) & 0x7FF);
    if (ex == 0x7FF || x == 0.0) { *e = 0; return x; }
    if (ex == 0) { v.d = x * 18014398509481984.0; ex = (int)((v.u >> 52) & 0x7FF) - 54; }
    *e = ex - 1022;
    v.u = (v.u & 0x800FFFFFFFFFFFFFULL) | (1022ULL << 52);
    return v.d;
}
int w95__finite(double x) { union { double d; uint64_t u; } v = { x }; return ((v.u >> 52) & 0x7FF) != 0x7FF; }
int w95__isnan(double x) { return x != x; }
int w95__fpclass(double x) { return x != x ? 2 : (w95__finite(x) ? 0x100 : (x > 0 ? 0x200 : 4)); }
double w95__copysign(double a, double b) { return copysign(a, b); }
double w95__hypot(double a, double b) { return hypot(a, b); }
double w95__logb(double x) { return logb(x); }
double w95__scalb(double x, long e) { return scalbn(x, (int)e); }
double w95__chgsign(double x) { return -x; }
double w95__nextafter(double a, double b) { return nextafter(a, b); }
float w95_frexpf(float x, int* e) { return (float)w95_frexp((double)x, e); }
int w95__clearfp(void) { return 0; }
int w95__statusfp(void) { return 0; }
unsigned w95__controlfp(unsigned a, unsigned b) { (void)a; (void)b; return 0x9001F; }
int w95__matherr(void* e) { (void)e; return 0; }
double w95_cbrt_(double x) { return cbrt(x); }

/* ───── Zeichenketten ───── */
char* w95_strpbrk(const char* s, const char* a) { for (; *s; s++) for (const char* q = a; *q; q++) if (*s == *q) return (char*)s; return 0; }
size_t w95_strspn(const char* s, const char* a) { size_t n = 0; for (; s[n]; n++) { const char* q = a; while (*q && *q != s[n]) q++; if (!*q) break; } return n; }
size_t w95_strcspn(const char* s, const char* a) { size_t n = 0; for (; s[n]; n++) for (const char* q = a; *q; q++) if (s[n] == *q) return n; return n; }
char* w95_strtok_s(char* s, const char* d, char** ctx) {
    if (!s) s = *ctx; if (!s) return 0;
    s += w95_strspn(s, d); if (!*s) { *ctx = 0; return 0; }
    char* e = s + w95_strcspn(s, d);
    if (*e) { *e = 0; *ctx = e + 1; } else *ctx = 0;
    return s;
}
static char* tok_zustand;
char* w95_strtok(char* s, const char* d) { return w95_strtok_s(s, d, &tok_zustand); }
char* w95__strlwr(char* s) { for (char* p = s; *p; p++) if (*p >= 'A' && *p <= 'Z') *p += 32; return s; }
char* w95__strupr(char* s) { for (char* p = s; *p; p++) if (*p >= 'a' && *p <= 'z') *p -= 32; return s; }
char* w95__strrev(char* s) { size_t n = strlen(s); for (size_t i = 0; i < n / 2; i++) { char t = s[i]; s[i] = s[n - 1 - i]; s[n - 1 - i] = t; } return s; }
int w95_strcoll(const char* a, const char* b) { return strcmp(a, b); }
size_t w95_strxfrm(char* d, const char* s, size_t n) { size_t l = strlen(s); if (d && n) { size_t k = l < n - 1 ? l : n - 1; memcpy(d, s, k); d[k] = 0; } return l; }
void* w95_memccpy(void* d, const void* s, int c, size_t n) { unsigned char* dd = d; const unsigned char* ss = s; while (n--) { *dd = *ss++; if (*dd++ == (unsigned char)c) return dd; } return 0; }
char* w95_stpcpy(char* d, const char* s) { while ((*d = *s++)) d++; return d; }
char* w95_strndup(const char* s, size_t n) { size_t l = strnlen(s, n); char* p = malloc(l + 1); if (p) { memcpy(p, s, l); p[l] = 0; } return p; }
/* sichere Varianten (_s) */
int w95_strcpy_s(char* d, size_t n, const char* s) { if (!d || !n) return EINVAL; if (!s) { d[0] = 0; return EINVAL; } size_t l = strlen(s); if (l >= n) { d[0] = 0; return ERANGE; } memcpy(d, s, l + 1); return 0; }
int w95_strncpy_s(char* d, size_t n, const char* s, size_t c) { if (!d || !n) return EINVAL; if (!s) { d[0] = 0; return EINVAL; } size_t l = strnlen(s, c); if (l >= n) { d[0] = 0; return ERANGE; } memcpy(d, s, l); d[l] = 0; return 0; }
int w95_strcat_s(char* d, size_t n, const char* s) { if (!d || !n) return EINVAL; size_t a = strnlen(d, n); if (a == n) return EINVAL; size_t l = strlen(s); if (a + l >= n) { d[0] = 0; return ERANGE; } memcpy(d + a, s, l + 1); return 0; }
int w95_strncat_s(char* d, size_t n, const char* s, size_t c) { if (!d || !n) return EINVAL; size_t a = strnlen(d, n); if (a == n) return EINVAL; size_t l = strnlen(s, c); if (a + l >= n) { d[0] = 0; return ERANGE; } memcpy(d + a, s, l); d[a + l] = 0; return 0; }
int w95_memcpy_s(void* d, size_t n, const void* s, size_t c) { if (!c) return 0; if (!d) return EINVAL; if (!s) { memset(d, 0, n); return EINVAL; } if (c > n) { memset(d, 0, n); return ERANGE; } memcpy(d, s, c); return 0; }
int w95_memmove_s(void* d, size_t n, const void* s, size_t c) { if (!c) return 0; if (!d || !s) return EINVAL; if (c > n) return ERANGE; memmove(d, s, c); return 0; }
int w95_wcscpy_s(wchar_t* d, size_t n, const wchar_t* s) { if (!d || !n) return EINVAL; if (!s) { d[0] = 0; return EINVAL; } size_t l = wcslen(s); if (l >= n) { d[0] = 0; return ERANGE; } memcpy(d, s, (l + 1) * 2); return 0; }
int w95_wcscat_s(wchar_t* d, size_t n, const wchar_t* s) { if (!d || !n) return EINVAL; size_t a = wcsnlen(d, n); if (a == n) return EINVAL; size_t l = wcslen(s); if (a + l >= n) { d[0] = 0; return ERANGE; } memcpy(d + a, s, (l + 1) * 2); return 0; }

/* ───── Zahlen <-> Text ───── */
double w95_atof(const char* s) { return strtod(s, 0); }
static char* ganzzahl(unsigned long long v, int neg, char* buf, int radix) {
    char t[72]; int n = 0; if (!v) t[n++] = '0';
    while (v) { int d = (int)(v % (unsigned)radix); t[n++] = (char)(d < 10 ? '0' + d : 'a' + d - 10); v /= (unsigned)radix; }
    char* o = buf; if (neg) *o++ = '-'; while (n) *o++ = t[--n]; *o = 0; return buf;
}
char* w95__itoa(int v, char* b, int r) { return ganzzahl(v < 0 && r == 10 ? (unsigned long long)(-(long long)v) : (unsigned)v, v < 0 && r == 10, b, r); }
char* w95__ltoa(long v, char* b, int r) { return ganzzahl(v < 0 && r == 10 ? (unsigned long long)(-(long long)v) : (unsigned long)v, v < 0 && r == 10, b, r); }
char* w95__ultoa(unsigned long v, char* b, int r) { return ganzzahl(v, 0, b, r); }
char* w95__i64toa(long long v, char* b, int r) { return ganzzahl(v < 0 && r == 10 ? (unsigned long long)(-v) : (unsigned long long)v, v < 0 && r == 10, b, r); }
char* w95__ui64toa(unsigned long long v, char* b, int r) { return ganzzahl(v, 0, b, r); }
int w95__itoa_s(int v, char* b, size_t n, int r) { char t[72]; w95__itoa(v, t, r); if (strlen(t) >= n) { if (n) b[0] = 0; return ERANGE; } strcpy(b, t); return 0; }
int w95__ltoa_s(long v, char* b, size_t n, int r) { char t[72]; w95__ltoa(v, t, r); if (strlen(t) >= n) { if (n) b[0] = 0; return ERANGE; } strcpy(b, t); return 0; }
int w95__ui64toa_s(unsigned long long v, char* b, size_t n, int r) { char t[72]; w95__ui64toa(v, t, r); if (strlen(t) >= n) { if (n) b[0] = 0; return ERANGE; } strcpy(b, t); return 0; }
int w95__i64toa_s(long long v, char* b, size_t n, int r) { char t[72]; w95__i64toa(v, t, r); if (strlen(t) >= n) { if (n) b[0] = 0; return ERANGE; } strcpy(b, t); return 0; }
wchar_t* w95__itow(int v, wchar_t* b, int r) { char t[72]; w95__itoa(v, t, r); int i = 0; do b[i] = (unsigned char)t[i]; while (t[i++]); return b; }
int w95__wtoi(const wchar_t* s) { return (int)wcstol(s, 0, 10); }
long w95__wtol(const wchar_t* s) { return wcstol(s, 0, 10); }
double w95__wtof(const wchar_t* s) { return wcstod(s, 0); }

/* ───── Wide-Zeichen ───── */
wchar_t* w95_wcsncpy(wchar_t* d, const wchar_t* s, size_t n) { size_t i = 0; for (; i < n && s[i]; i++) d[i] = s[i]; for (; i < n; i++) d[i] = 0; return d; }
wchar_t* w95_wcscat(wchar_t* d, const wchar_t* s) { wchar_t* p = d + wcslen(d); while ((*p++ = *s++)) { } return d; }
wchar_t* w95_wcsncat(wchar_t* d, const wchar_t* s, size_t n) { wchar_t* p = d + wcslen(d); while (n-- && *s) *p++ = *s++; *p = 0; return d; }
wchar_t* w95_wcsrchr(const wchar_t* s, wchar_t c) { const wchar_t* r = 0; for (;; s++) { if (*s == c) r = s; if (!*s) break; } return (wchar_t*)r; }
wchar_t* w95_wcsstr(const wchar_t* h, const wchar_t* n) { size_t l = wcslen(n); if (!l) return (wchar_t*)h; for (; *h; h++) if (!wcsncmp(h, n, l)) return (wchar_t*)h; return 0; }
int w95_wcsncmp(const wchar_t* a, const wchar_t* b, size_t n) { for (; n; n--, a++, b++) { if (*a != *b) return *a < *b ? -1 : 1; if (!*a) break; } return 0; }
static wchar_t tl(wchar_t c) { return c < 128 ? (c >= 'A' && c <= 'Z' ? c + 32 : c) : (c >= 0xC0 && c <= 0xDE && c != 0xD7 ? c + 32 : c); }
static wchar_t tu(wchar_t c) { return c < 128 ? (c >= 'a' && c <= 'z' ? c - 32 : c) : (c >= 0xE0 && c <= 0xFE && c != 0xF7 ? c - 32 : c); }
wint_t w95_towlower(wint_t c) { return tl((wchar_t)c); }
wint_t w95_towupper(wint_t c) { return tu((wchar_t)c); }
int w95__wcsicmp(const wchar_t* a, const wchar_t* b) { for (;; a++, b++) { wchar_t x = tl(*a), y = tl(*b); if (x != y) return x < y ? -1 : 1; if (!x) return 0; } }
int w95__wcsnicmp(const wchar_t* a, const wchar_t* b, size_t n) { for (; n; n--, a++, b++) { wchar_t x = tl(*a), y = tl(*b); if (x != y) return x < y ? -1 : 1; if (!x) break; } return 0; }
wchar_t* w95__wcsdup(const wchar_t* s) { size_t n = wcslen(s) + 1; wchar_t* p = malloc(n * 2); if (p) memcpy(p, s, n * 2); return p; }
wchar_t* w95__wcslwr(wchar_t* s) { for (wchar_t* p = s; *p; p++) *p = tl(*p); return s; }
wchar_t* w95__wcsupr(wchar_t* s) { for (wchar_t* p = s; *p; p++) *p = tu(*p); return s; }
int w95_wcscoll(const wchar_t* a, const wchar_t* b) { return wcscmp(a, b); }
int w95_iswalpha(wint_t c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= 0xC0 && c != 0xD7 && c != 0xF7 && c < 0x2000); }
int w95_iswdigit(wint_t c) { return c >= '0' && c <= '9'; }
int w95_iswalnum(wint_t c) { return w95_iswalpha(c) || w95_iswdigit(c); }
int w95_iswspace(wint_t c) { return c == ' ' || (c >= 9 && c <= 13) || c == 0xA0 || c == 0x3000; }
int w95_iswupper(wint_t c) { return (c >= 'A' && c <= 'Z') || (c >= 0xC0 && c <= 0xDE && c != 0xD7); }
int w95_iswlower(wint_t c) { return (c >= 'a' && c <= 'z') || (c >= 0xDF && c <= 0xFF && c != 0xF7); }
int w95_iswprint(wint_t c) { return c >= 32 && c != 127 && !(c >= 0x80 && c < 0xA0); }
int w95_iswpunct(wint_t c) { return w95_iswprint(c) && !w95_iswalnum(c) && c != ' '; }
int w95_iswxdigit(wint_t c) { return w95_iswdigit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }
int w95_iswcntrl(wint_t c) { return c < 32 || c == 127 || (c >= 0x80 && c < 0xA0); }
int w95_iswctype(wint_t c, unsigned t) { return (t & 4 && w95_iswdigit(c)) || (t & 1 && w95_iswupper(c)) || (t & 2 && w95_iswlower(c)) || (t & 8 && w95_iswspace(c)) || (t & 0x10 && w95_iswpunct(c)) || (t & 0x20 && w95_iswcntrl(c)) || (t & 0x80 && w95_iswxdigit(c)); }
unsigned short w95_wctype_dummy;
long w95_wcstol(const wchar_t* s, wchar_t** e, int r) { char t[80]; int n = 0; const wchar_t* p = s; while (*p && n < 78 && *p < 128) t[n++] = (char)*p++; t[n] = 0; char* ee; long v = strtol(t, &ee, r); if (e) *e = (wchar_t*)(s + (ee - t)); return v; }
unsigned long w95_wcstoul(const wchar_t* s, wchar_t** e, int r) { char t[80]; int n = 0; const wchar_t* p = s; while (*p && n < 78 && *p < 128) t[n++] = (char)*p++; t[n] = 0; char* ee; unsigned long v = strtoul(t, &ee, r); if (e) *e = (wchar_t*)(s + (ee - t)); return v; }
double w95_wcstod(const wchar_t* s, wchar_t** e) { char t[400]; int n = 0; const wchar_t* p = s; while (*p && n < 398 && *p < 128) t[n++] = (char)*p++; t[n] = 0; char* ee; double v = strtod(t, &ee); if (e) *e = (wchar_t*)(s + (ee - t)); return v; }
/* Mehrbyte <-> Wide (Kodierung: UTF-8, wie von Win95OS-Programmen erwartet) */
static int utf8_dec(const unsigned char* s, size_t n, wchar_t* out, int* len) {
    if (!n) return 0; unsigned c = s[0];
    if (c < 0x80) { *out = (wchar_t)c; *len = 1; return 1; }
    if ((c >> 5) == 6 && n >= 2) { *out = (wchar_t)(((c & 31) << 6) | (s[1] & 63)); *len = 2; return 1; }
    if ((c >> 4) == 14 && n >= 3) { *out = (wchar_t)(((c & 15) << 12) | ((s[1] & 63) << 6) | (s[2] & 63)); *len = 3; return 1; }
    *out = '?'; *len = 1; return 1;
}
size_t w95_mbstowcs(wchar_t* d, const char* s, size_t n) {
    size_t o = 0; const unsigned char* p = (const unsigned char*)s;
    while (*p) { wchar_t w; int l; utf8_dec(p, 4, &w, &l); if (d) { if (o >= n) break; d[o] = w; } o++; p += l; }
    if (d && o < n) d[o] = 0; return o;
}
size_t w95_wcstombs(char* d, const wchar_t* s, size_t n) {
    size_t o = 0;
    for (; *s; s++) {
        unsigned c = *s; char t[3]; int l;
        if (c < 0x80) { t[0] = (char)c; l = 1; } else if (c < 0x800) { t[0] = (char)(0xC0 | (c >> 6)); t[1] = (char)(0x80 | (c & 63)); l = 2; } else { t[0] = (char)(0xE0 | (c >> 12)); t[1] = (char)(0x80 | ((c >> 6) & 63)); t[2] = (char)(0x80 | (c & 63)); l = 3; }
        if (d) { if (o + (size_t)l > n) break; memcpy(d + o, t, (size_t)l); }
        o += (size_t)l;
    }
    if (d && o < n) d[o] = 0; return o;
}
int w95_mbtowc(wchar_t* w, const char* s, size_t n) { if (!s) return 0; if (!n) return -1; wchar_t t; int l; utf8_dec((const unsigned char*)s, n, &t, &l); if (w) *w = t; return t ? l : 0; }
int w95_wctomb(char* s, wchar_t w) { if (!s) return 0; wchar_t t[2] = { w, 0 }; return (int)w95_wcstombs(s, t, 4); }
size_t w95_mbrtowc(wchar_t* w, const char* s, size_t n, void* st) { (void)st; if (!s) return 0; int r = w95_mbtowc(w, s, n); return r < 0 ? (size_t)-1 : (size_t)r; }
size_t w95_wcrtomb(char* s, wchar_t w, void* st) { (void)st; if (!s) return 1; return (size_t)w95_wctomb(s, w); }
size_t w95_mbstowcs_s(size_t* ret, wchar_t* d, size_t dn, const char* s, size_t n) { (void)n; size_t r = w95_mbstowcs(d, s, dn); if (ret) *ret = r + 1; return 0; }
size_t w95_mbrlen(const char* s, size_t n, void* st) { return w95_mbrtowc(0, s, n, st); }

/* ───── scanf-Familie, Wide-printf (mingw-Implementierungen) ───── */
extern int __mingw_vsscanf(const char*, const char*, va_list);
extern int __mingw_vfscanf(FILE*, const char*, va_list);
extern int __mingw_vscanf(const char*, va_list);
extern int __mingw_vswscanf(const wchar_t*, const wchar_t*, va_list);
extern int __mingw_vsnwprintf(wchar_t*, size_t, const wchar_t*, va_list);
int w95_vsscanf(const char* s, const char* f, va_list a) { return __mingw_vsscanf(s, f, a); }
int w95_sscanf(const char* s, const char* f, ...) { va_list a; va_start(a, f); int r = __mingw_vsscanf(s, f, a); va_end(a); return r; }
int w95_vfscanf(FILE* fp, const char* f, va_list a) { return __mingw_vfscanf(fp, f, a); }
int w95_fscanf(FILE* fp, const char* f, ...) { va_list a; va_start(a, f); int r = __mingw_vfscanf(fp, f, a); va_end(a); return r; }
int w95_vscanf(const char* f, va_list a) { return __mingw_vscanf(f, a); }
int w95_scanf(const char* f, ...) { va_list a; va_start(a, f); int r = __mingw_vscanf(f, a); va_end(a); return r; }
int w95_vswscanf(const wchar_t* s, const wchar_t* f, va_list a) { return __mingw_vswscanf(s, f, a); }
int w95_swscanf(const wchar_t* s, const wchar_t* f, ...) { va_list a; va_start(a, f); int r = __mingw_vswscanf(s, f, a); va_end(a); return r; }
/* UCRT: __stdio_common_v[s|f]scanf(options, quelle, [laenge], format, locale, args) */
int w95___stdio_common_vsscanf(unsigned long long o, const char* b, size_t n, const char* f, void* loc, va_list a) { (void)o; (void)n; (void)loc; return __mingw_vsscanf(b, f, a); }
int w95___stdio_common_vfscanf(unsigned long long o, FILE* fp, const char* f, void* loc, va_list a) { (void)o; (void)loc; return __mingw_vfscanf(fp, f, a); }
int w95___stdio_common_vswscanf(unsigned long long o, const wchar_t* b, size_t n, const wchar_t* f, void* loc, va_list a) { (void)o; (void)n; (void)loc; return __mingw_vswscanf(b, f, a); }
int w95_vswprintf(wchar_t* d, size_t n, const wchar_t* f, va_list a) { int r = __mingw_vsnwprintf(d, n, f, a); if (r >= 0 && (size_t)r >= n && n) { d[n - 1] = 0; return -1; } return r; }
int w95_swprintf(wchar_t* d, size_t n, const wchar_t* f, ...) { va_list a; va_start(a, f); int r = w95_vswprintf(d, n, f, a); va_end(a); return r; }
int w95__vsnwprintf(wchar_t* d, size_t n, const wchar_t* f, va_list a) { return __mingw_vsnwprintf(d, n, f, a); }
int w95__snwprintf(wchar_t* d, size_t n, const wchar_t* f, ...) { va_list a; va_start(a, f); int r = __mingw_vsnwprintf(d, n, f, a); va_end(a); return r; }
int w95___stdio_common_vswprintf(unsigned long long o, wchar_t* d, size_t n, const wchar_t* f, void* loc, va_list a) { (void)loc; int r = __mingw_vsnwprintf(d, n, f, a); if ((o & 2) == 0 && r >= 0 && (size_t)r >= n) { if (n) d[n - 1] = 0; return -1; } return r; }
int w95_vfwprintf(FILE* fp, const wchar_t* f, va_list a) { wchar_t t[2048]; int r = __mingw_vsnwprintf(t, 2048, f, a); if (r < 0) return r; char u[6200]; size_t n = w95_wcstombs(u, t, sizeof u); fwrite(u, 1, n, fp); return r; }
int w95_fwprintf(FILE* fp, const wchar_t* f, ...) { va_list a; va_start(a, f); int r = w95_vfwprintf(fp, f, a); va_end(a); return r; }
int w95_wprintf(const wchar_t* f, ...) { va_list a; va_start(a, f); int r = w95_vfwprintf(stdout, f, a); va_end(a); return r; }
int w95_vwprintf(const wchar_t* f, va_list a) { return w95_vfwprintf(stdout, f, a); }
int w95___stdio_common_vfwprintf(unsigned long long o, FILE* fp, const wchar_t* f, void* loc, va_list a) { (void)o; (void)loc; return w95_vfwprintf(fp, f, a); }
int w95_fputws(const wchar_t* s, FILE* fp) { char u[6200]; size_t n = w95_wcstombs(u, s, sizeof u); return (int)fwrite(u, 1, n, fp) == (int)n ? 0 : -1; }
/* sichere printf-Varianten */
int w95_sprintf_s(char* d, size_t n, const char* f, ...) { va_list a; va_start(a, f); int r = vsnprintf(d, n, f, a); va_end(a); if (r < 0 || (size_t)r >= n) { if (n) d[0] = 0; return -1; } return r; }
int w95_vsprintf_s(char* d, size_t n, const char* f, va_list a) { int r = vsnprintf(d, n, f, a); if (r < 0 || (size_t)r >= n) { if (n) d[0] = 0; return -1; } return r; }
int w95__snprintf_s(char* d, size_t n, size_t c, const char* f, ...) { va_list a; va_start(a, f); int r = vsnprintf(d, c < n ? c + 1 : n, f, a); va_end(a); (void)n; return r; }
int w95__vsnprintf_s(char* d, size_t n, size_t c, const char* f, va_list a) { return vsnprintf(d, c < n ? c + 1 : n, f, a); }
int w95_printf_s(const char* f, ...) { va_list a; va_start(a, f); int r = vprintf(f, a); va_end(a); return r; }
int w95_fprintf_s(FILE* fp, const char* f, ...) { va_list a; va_start(a, f); int r = vfprintf(fp, f, a); va_end(a); return r; }

/* ───── Zeit ───── */
static const int mt[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
static int schalt(int y) { return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0; }
static struct tm tmpuf;
static int gmtime_core(long long t, struct tm* r) {
    long long tage = t / 86400, rest = t % 86400; if (rest < 0) { rest += 86400; tage--; }
    r->tm_hour = (int)(rest / 3600); r->tm_min = (int)(rest % 3600 / 60); r->tm_sec = (int)(rest % 60);
    r->tm_wday = (int)((tage + 4) % 7); if (r->tm_wday < 0) r->tm_wday += 7;
    int y = 1970;
    while (tage < 0) { y--; tage += schalt(y) ? 366 : 365; }
    for (;;) { int n = schalt(y) ? 366 : 365; if (tage < n) break; tage -= n; y++; }
    r->tm_year = y - 1900; r->tm_yday = (int)tage;
    int m = 0; for (; m < 12; m++) { int n = mt[m] + (m == 1 && schalt(y)); if (tage < n) break; tage -= n; }
    r->tm_mon = m; r->tm_mday = (int)tage + 1; r->tm_isdst = 0;
    return 0;
}
struct tm* w95__gmtime64(const __time64_t* t) { gmtime_core(*t, &tmpuf); return &tmpuf; }
struct tm* w95__localtime64(const __time64_t* t) { return w95__gmtime64(t); }   /* Zeitzone: UTC */
struct tm* w95_gmtime(const time_t* t) { return w95__gmtime64((const __time64_t*)t); }
struct tm* w95_localtime(const time_t* t) { return w95__gmtime64((const __time64_t*)t); }
int w95__gmtime64_s(struct tm* r, const __time64_t* t) { if (!r || !t) return EINVAL; gmtime_core(*t, r); return 0; }
int w95__localtime64_s(struct tm* r, const __time64_t* t) { return w95__gmtime64_s(r, t); }
int w95_gmtime_s(struct tm* r, const time_t* t) { return w95__gmtime64_s(r, (const __time64_t*)t); }
int w95_localtime_s(struct tm* r, const time_t* t) { return w95__gmtime64_s(r, (const __time64_t*)t); }
long long w95__mkgmtime64(struct tm* t) {
    long long y = t->tm_year + 1900LL, m = t->tm_mon; y += m / 12; m %= 12; if (m < 0) { m += 12; y--; }
    long long tage = 0;
    if (y >= 1970) for (long long i = 1970; i < y; i++) tage += schalt((int)i) ? 366 : 365; else for (long long i = y; i < 1970; i++) tage -= schalt((int)i) ? 366 : 365;
    for (int i = 0; i < m; i++) tage += mt[i] + (i == 1 && schalt((int)y));
    tage += t->tm_mday - 1;
    long long r = tage * 86400 + t->tm_hour * 3600LL + t->tm_min * 60LL + t->tm_sec;
    gmtime_core(r, t); return r;
}
long long w95__mktime64(struct tm* t) { return w95__mkgmtime64(t); }
time_t w95_mktime(struct tm* t) { return (time_t)w95__mkgmtime64(t); }
time_t w95_timegm(struct tm* t) { return (time_t)w95__mkgmtime64(t); }
double w95_difftime(time_t a, time_t b) { return (double)(a - b); }
double w95__difftime64(long long a, long long b) { return (double)(a - b); }
static const char* const tagk[] = { "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat" };
static const char* const tagl[] = { "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday" };
static const char* const monk[] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
static const char* const monl[] = { "January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December" };
size_t w95_strftime(char* d, size_t n, const char* f, const struct tm* t) {
    size_t o = 0; char b[32];
#define PUT(s) do { const char* _s = (s); while (*_s) { if (o + 1 >= n) return 0; d[o++] = *_s++; } } while (0)
    for (; *f; f++) {
        if (*f != '%') { if (o + 1 >= n) return 0; d[o++] = *f; continue; }
        f++;
        switch (*f) {
        case 'a': PUT(tagk[t->tm_wday % 7]); break; case 'A': PUT(tagl[t->tm_wday % 7]); break;
        case 'b': case 'h': PUT(monk[t->tm_mon % 12]); break; case 'B': PUT(monl[t->tm_mon % 12]); break;
        case 'd': snprintf(b, 32, "%02d", t->tm_mday); PUT(b); break; case 'e': snprintf(b, 32, "%2d", t->tm_mday); PUT(b); break;
        case 'H': snprintf(b, 32, "%02d", t->tm_hour); PUT(b); break;
        case 'I': snprintf(b, 32, "%02d", t->tm_hour % 12 ? t->tm_hour % 12 : 12); PUT(b); break;
        case 'j': snprintf(b, 32, "%03d", t->tm_yday + 1); PUT(b); break;
        case 'm': snprintf(b, 32, "%02d", t->tm_mon + 1); PUT(b); break; case 'M': snprintf(b, 32, "%02d", t->tm_min); PUT(b); break;
        case 'p': PUT(t->tm_hour < 12 ? "AM" : "PM"); break; case 'S': snprintf(b, 32, "%02d", t->tm_sec); PUT(b); break;
        case 'y': snprintf(b, 32, "%02d", t->tm_year % 100); PUT(b); break; case 'Y': snprintf(b, 32, "%d", t->tm_year + 1900); PUT(b); break;
        case 'w': snprintf(b, 32, "%d", t->tm_wday); PUT(b); break;
        case 'Z': PUT("UTC"); break; case 'z': PUT("+0000"); break; case '%': PUT("%"); break;
        case 'F': snprintf(b, 32, "%04d-%02d-%02d", t->tm_year + 1900, t->tm_mon + 1, t->tm_mday); PUT(b); break;
        case 'T': case 'X': snprintf(b, 32, "%02d:%02d:%02d", t->tm_hour, t->tm_min, t->tm_sec); PUT(b); break;
        case 'R': snprintf(b, 32, "%02d:%02d", t->tm_hour, t->tm_min); PUT(b); break;
        case 'D': case 'x': snprintf(b, 32, "%02d/%02d/%02d", t->tm_mon + 1, t->tm_mday, t->tm_year % 100); PUT(b); break;
        case 'c': snprintf(b, 32, "%s %s %2d %02d:%02d:%02d %d", tagk[t->tm_wday % 7], monk[t->tm_mon % 12], t->tm_mday, t->tm_hour, t->tm_min, t->tm_sec, t->tm_year + 1900); PUT(b); break;
        default: if (o + 2 >= n) return 0; d[o++] = '%'; d[o++] = *f; break;
        }
    }
    if (o >= n) return 0; d[o] = 0; return o;
}
char* w95_asctime(const struct tm* t) { static char b[32]; snprintf(b, 32, "%s %s %2d %02d:%02d:%02d %d\n", tagk[t->tm_wday % 7], monk[t->tm_mon % 12], t->tm_mday, t->tm_hour, t->tm_min, t->tm_sec, t->tm_year + 1900); return b; }
char* w95_ctime(const time_t* t) { return w95_asctime(w95_gmtime(t)); }
char* w95__ctime64(const __time64_t* t) { return w95_asctime(w95__gmtime64(t)); }
int w95_timespec_get(struct timespec* ts, int base) {
    if (base != 1) return 0; FILETIME ft; GetSystemTimeAsFileTime(&ft);
    unsigned long long v = ((unsigned long long)ft.dwHighDateTime << 32 | ft.dwLowDateTime) - 116444736000000000ULL;
    ts->tv_sec = (time_t)(v / 10000000ULL); ts->tv_nsec = (long)(v % 10000000ULL * 100); return 1;
}
void w95__tzset(void) { }
long w95_dummy_timezone;

/* ───── Umgebung, Gebietsschema ───── */
char* w95_getenv(const char* n) {
    static char puf[4][1024]; static int k;
    char* b = puf[k++ & 3]; DWORD r = GetEnvironmentVariableA(n, b, 1024);
    return r && r < 1024 ? b : 0;
}
int w95_getenv_s(size_t* r, char* b, size_t n, const char* name) { char* v = w95_getenv(name); if (!v) { if (r) *r = 0; if (b && n) b[0] = 0; return 0; } size_t l = strlen(v); if (r) *r = l + 1; if (l + 1 > n) return ERANGE; memcpy(b, v, l + 1); return 0; }
int w95__dupenv_s(char** b, size_t* n, const char* name) { char* v = w95_getenv(name); if (!v) { *b = 0; if (n) *n = 0; return 0; } size_t l = strlen(v) + 1; *b = malloc(l); if (!*b) return ENOMEM; memcpy(*b, v, l); if (n) *n = l; return 0; }
int w95__putenv(const char* s) { char n[256]; const char* e = strchr(s, '='); if (!e || e - s > 250) return -1; memcpy(n, s, (size_t)(e - s)); n[e - s] = 0; return SetEnvironmentVariableA(n, e[1] ? e + 1 : 0) ? 0 : -1; }
int w95__putenv_s(const char* n, const char* v) { return SetEnvironmentVariableA(n, v && v[0] ? v : 0) ? 0 : EINVAL; }
char* w95_setlocale(int c, const char* l) { (void)c; (void)l; return (char*)"C"; }
int w95__configthreadlocale(int x) { (void)x; return 0; }
void* w95__create_locale(int c, const char* l) { (void)c; (void)l; return (void*)1; }
void w95__free_locale(void* l) { (void)l; }
void* w95__get_current_locale(void) { return (void*)1; }
int w95_system(const char* c) { (void)c; return -1; }

/* ───── Dateisystem (ueber kernel32) ───── */
int w95_remove(const char* p) { return DeleteFileA(p) || RemoveDirectoryA(p) ? 0 : -1; }
int w95_rename(const char* a, const char* b) { return MoveFileA(a, b) ? 0 : -1; }
int w95__unlink(const char* p) { return DeleteFileA(p) ? 0 : -1; }
int w95__access(const char* p, int m) { DWORD a = GetFileAttributesA(p); if (a == INVALID_FILE_ATTRIBUTES) { errno = ENOENT; return -1; } if ((m & 2) && (a & FILE_ATTRIBUTE_READONLY)) { errno = EACCES; return -1; } return 0; }
int w95__mkdir(const char* p) { return CreateDirectoryA(p, 0) ? 0 : -1; }
int w95__rmdir(const char* p) { return RemoveDirectoryA(p) ? 0 : -1; }
char* w95__getcwd(char* b, int n) { DWORD r = GetCurrentDirectoryA((DWORD)n, b); if (!r || (int)r >= n) return 0; return b; }
int w95__chdir(const char* p) { return SetCurrentDirectoryA(p) ? 0 : -1; }
/* Dateikennungen (_open/_read/_write ...) ueber Win32-Handles */
#define MAXFD 64
static HANDLE fdtab[MAXFD]; static unsigned char fdbelegt[MAXFD];
static int fd_neu(HANDLE h) { for (int i = 3; i < MAXFD; i++) if (!fdbelegt[i]) { fdbelegt[i] = 1; fdtab[i] = h; return i; } return -1; }
/* 64-79: FILE*-Dateien des Kerns (fopen); ihr Handle liefert der Kern (__w95_fd_handle, windows_crt.c) */
static HANDLE kern_fd_handle(int fd) {
    static intptr_t (*k)(int) = 0;
    if (!k) { HMODULE m = GetModuleHandleA("msvcrt.dll"); if (!m) m = LoadLibraryA("msvcrt.dll"); if (m) k = (intptr_t (*)(int))GetProcAddress(m, "__w95_fd_handle"); }
    return k ? (HANDLE)k(fd) : INVALID_HANDLE_VALUE;
}
static HANDLE fd_h(int fd) { if (fd == 0) return GetStdHandle(STD_INPUT_HANDLE); if (fd == 1) return GetStdHandle(STD_OUTPUT_HANDLE); if (fd == 2) return GetStdHandle(STD_ERROR_HANDLE); if (fd >= 3 && fd < MAXFD && fdbelegt[fd]) return fdtab[fd]; if (fd >= 64 && fd < 80) return kern_fd_handle(fd); return INVALID_HANDLE_VALUE; }
int w95__open(const char* p, int fl, ...) {
    DWORD acc = (fl & 3) == 0 ? GENERIC_READ : (fl & 3) == 1 ? GENERIC_WRITE : GENERIC_READ | GENERIC_WRITE, dis;
    if ((fl & 0x100) && (fl & 0x400)) dis = CREATE_NEW; else if ((fl & 0x100) && (fl & 0x200)) dis = CREATE_ALWAYS; else if (fl & 0x100) dis = OPEN_ALWAYS; else if (fl & 0x200) dis = TRUNCATE_EXISTING; else dis = OPEN_EXISTING;
    HANDLE h = CreateFileA(p, acc, FILE_SHARE_READ | FILE_SHARE_WRITE, 0, dis, FILE_ATTRIBUTE_NORMAL, 0);
    if (h == INVALID_HANDLE_VALUE) { errno = ENOENT; return -1; }
    if (fl & 8) SetFilePointer(h, 0, 0, FILE_END);
    int fd = fd_neu(h); if (fd < 0) { CloseHandle(h); errno = EMFILE; } return fd;
}
int w95__sopen(const char* p, int fl, int sh, ...) { (void)sh; return w95__open(p, fl); }
int w95__wopen(const wchar_t* p, int fl, ...) {   /* wie _open, Breitzeichen-Pfad */
    DWORD acc = (fl & 3) == 0 ? GENERIC_READ : (fl & 3) == 1 ? GENERIC_WRITE : GENERIC_READ | GENERIC_WRITE, dis;
    if ((fl & 0x100) && (fl & 0x400)) dis = CREATE_NEW; else if ((fl & 0x100) && (fl & 0x200)) dis = CREATE_ALWAYS; else if (fl & 0x100) dis = OPEN_ALWAYS; else if (fl & 0x200) dis = TRUNCATE_EXISTING; else dis = OPEN_EXISTING;
    HANDLE h = CreateFileW(p, acc, FILE_SHARE_READ | FILE_SHARE_WRITE, 0, dis, FILE_ATTRIBUTE_NORMAL, 0);
    if (h == INVALID_HANDLE_VALUE) { errno = ENOENT; return -1; }
    if (fl & 8) SetFilePointer(h, 0, 0, FILE_END);
    int fd = fd_neu(h); if (fd < 0) { CloseHandle(h); errno = EMFILE; } return fd;
}
int w95__wsopen(const wchar_t* p, int fl, int sh, ...) { (void)sh; return w95__wopen(p, fl); }
int w95__dup(int fd) {
    HANDLE h = fd_h(fd), n; if (h == INVALID_HANDLE_VALUE) { errno = EBADF; return -1; }
    if (!DuplicateHandle(GetCurrentProcess(), h, GetCurrentProcess(), &n, 0, FALSE, DUPLICATE_SAME_ACCESS)) { errno = EBADF; return -1; }
    int r = fd_neu(n); if (r < 0) { CloseHandle(n); errno = EMFILE; } return r;
}
int w95__dup2(int a, int b) {   /* b wird zur Kopie von a (b < 3: Standardgeraet wird umgelenkt) */
    HANDLE h = fd_h(a), n; if (h == INVALID_HANDLE_VALUE || b < 0 || b >= MAXFD) { errno = EBADF; return -1; }
    if (a == b) return 0;
    if (!DuplicateHandle(GetCurrentProcess(), h, GetCurrentProcess(), &n, 0, FALSE, DUPLICATE_SAME_ACCESS)) { errno = EBADF; return -1; }
    if (b < 3) { SetStdHandle(b == 0 ? STD_INPUT_HANDLE : b == 1 ? STD_OUTPUT_HANDLE : STD_ERROR_HANDLE, n); return 0; }
    if (fdbelegt[b]) CloseHandle(fdtab[b]);
    fdbelegt[b] = 1; fdtab[b] = n; return 0;
}
int w95__chmod(const char* p, int m) {   /* nur das Schreibschutz-Attribut (_S_IWRITE 0x80) */
    DWORD a = GetFileAttributesA(p); if (a == INVALID_FILE_ATTRIBUTES) { errno = ENOENT; return -1; }
    a = (m & 0x80) ? (a & ~FILE_ATTRIBUTE_READONLY) : (a | FILE_ATTRIBUTE_READONLY);
    return SetFileAttributesA(p, a ? a : FILE_ATTRIBUTE_NORMAL) ? 0 : -1;
}
int w95__close(int fd) { if (fd < 3) return 0; HANDLE h = fd_h(fd); if (h == INVALID_HANDLE_VALUE) { errno = EBADF; return -1; } CloseHandle(h); fdbelegt[fd] = 0; return 0; }
int w95__read(int fd, void* b, unsigned n) { HANDLE h = fd_h(fd); DWORD r; if (h == INVALID_HANDLE_VALUE) { errno = EBADF; return -1; } if (!ReadFile(h, b, n, &r, 0)) { DWORD e = GetLastError(); if (e == 109 || e == 38) return 0; /* Pipe-Ende/Dateiende = EOF wie in der echten CRT */ errno = EIO; return -1; } return (int)r; }
int w95__write(int fd, const void* b, unsigned n) { HANDLE h = fd_h(fd); DWORD r; if (h == INVALID_HANDLE_VALUE) { errno = EBADF; return -1; } if (!WriteFile(h, b, n, &r, 0)) return -1; return (int)r; }
long long w95__lseeki64(int fd, long long off, int org) { HANDLE h = fd_h(fd); if (h == INVALID_HANDLE_VALUE) { errno = EBADF; return -1; } LARGE_INTEGER a, r; a.QuadPart = off; if (!SetFilePointerEx(h, a, &r, org)) return -1; return r.QuadPart; }
long w95__lseek(int fd, long off, int org) { return (long)w95__lseeki64(fd, off, org); }
long long w95__telli64(int fd) { return w95__lseeki64(fd, 0, 1); }
long w95__tell(int fd) { return (long)w95__lseeki64(fd, 0, 1); }
long long w95__filelengthi64(int fd) { HANDLE h = fd_h(fd); LARGE_INTEGER s; if (h == INVALID_HANDLE_VALUE || !GetFileSizeEx(h, &s)) return -1; return s.QuadPart; }
long w95__filelength(int fd) { return (long)w95__filelengthi64(fd); }
int w95__isatty(int fd) { return fd >= 0 && fd < 3; }
intptr_t w95__get_osfhandle(int fd) { return (intptr_t)fd_h(fd); }
int w95__open_osfhandle(intptr_t h, int fl) { (void)fl; return fd_neu((HANDLE)h); }
int w95__commit(int fd) { (void)fd; return 0; }
int w95__eof(int fd) { long long p = w95__telli64(fd), l = w95__filelengthi64(fd); return p >= l; }
int w95__chsize(int fd, long sz) { HANDLE h = fd_h(fd); LARGE_INTEGER a; a.QuadPart = sz; if (h == INVALID_HANDLE_VALUE || !SetFilePointerEx(h, a, 0, 0)) return -1; return SetEndOfFile(h) ? 0 : -1; }

/* ───── Verschiedenes ───── */
unsigned w95__rotl(unsigned v, int s) { return (v << (s & 31)) | (v >> ((32 - s) & 31)); }
unsigned w95__rotr(unsigned v, int s) { return (v >> (s & 31)) | (v << ((32 - s) & 31)); }
unsigned long long w95__rotl64(unsigned long long v, int s) { return (v << (s & 63)) | (v >> ((64 - s) & 63)); }
unsigned long long w95__rotr64(unsigned long long v, int s) { return (v >> (s & 63)) | (v << ((64 - s) & 63)); }
int w95_div_dummy;
div_t w95_div(int a, int b) { div_t r = { a / b, a % b }; return r; }
ldiv_t w95_ldiv(long a, long b) { ldiv_t r = { a / b, a % b }; return r; }
lldiv_t w95_lldiv(long long a, long long b) { lldiv_t r = { a / b, a % b }; return r; }
void w95__invalid_parameter_noinfo(void) { }
void w95__invalid_parameter_noinfo_noreturn(void) { ExitProcess(3); }
void w95__invoke_watson(void) { ExitProcess(3); }
void w95_terminate(void) { ExitProcess(3); }
int w95__callnewh(size_t n) { (void)n; return 0; }
void* w95__expand(void* p, size_t n) { (void)n; return 0 * (size_t)p ? p : 0; }
int w95__set_errno(int e) { errno = e; return 0; }
int w95__get_errno(int* e) { if (e) *e = errno; return 0; }
int w95_rand_s(unsigned* v) { static unsigned long long s = 0x9E3779B97F4A7C15ULL; LARGE_INTEGER c; QueryPerformanceCounter(&c); s ^= (unsigned long long)c.QuadPart; s = s * 6364136223846793005ULL + 1442695040888963407ULL; *v = (unsigned)(s >> 33); return 0; }
int w95__sleep_dummy;
void w95__sleep(unsigned long ms) { Sleep(ms); }
unsigned w95_sleep(unsigned s) { Sleep(s * 1000); return 0; }
int w95_usleep(unsigned us) { Sleep(us / 1000); return 0; }
int w95_gettimeofday(struct timeval* tv, void* tz) { (void)tz; FILETIME ft; GetSystemTimeAsFileTime(&ft); unsigned long long v = ((unsigned long long)ft.dwHighDateTime << 32 | ft.dwLowDateTime) - 116444736000000000ULL; tv->tv_sec = (long)(v / 10000000ULL); tv->tv_usec = (long)(v % 10000000ULL / 10); return 0; }

/* Hilfssymbole, die libmingwex erwartet */
void __mingw_raise_matherr(int typ, const char* name, double a1, double a2, double r) { (void)typ; (void)name; (void)a1; (void)a2; (void)r; }
int __ms_fwprintf(FILE* fp, const wchar_t* f, ...) { va_list a; va_start(a, f); int r = w95_vfwprintf(fp, f, a); va_end(a); return r; }

/* Eigene Exporte, die libmingwex unter dem Standardnamen erwartet: lokal aufloesen statt ueber den Import */
__asm__(".globl frexp\n.set frexp, w95_frexp\n"
        ".globl iswctype\n.set iswctype, w95_iswctype\n"
        ".globl towlower\n.set towlower, w95_towlower\n"
        ".globl mbrlen\n.set mbrlen, w95_mbrlen\n"
        ".globl mbrtowc\n.set mbrtowc, w95_mbrtowc\n"
        ".globl wcrtomb\n.set wcrtomb, w95_wcrtomb\n"
        ".globl wcsncmp\n.set wcsncmp, w95_wcsncmp\n"
        ".globl wcstol\n.set wcstol, w95_wcstol\n"
        ".globl wcstoul\n.set wcstoul, w95_wcstoul\n"
        ".globl fputwc\n.set fputwc, w95_fputwc\n"
        ".globl fgetwc\n.set fgetwc, w95_fgetwc\n"
        ".globl ungetwc\n.set ungetwc, w95_ungetwc\n"
        ".globl _hypot\n.set _hypot, w95__hypot\n"
        ".globl nextafter\n.set nextafter, w95__nextafter\n");
wint_t w95_fputwc(wchar_t c, FILE* fp) { char u[4]; wchar_t t[2] = { c, 0 }; size_t n = w95_wcstombs(u, t, 4); return fwrite(u, 1, n, fp) == n ? (wint_t)c : (wint_t)-1; }
wint_t w95_fgetwc(FILE* fp) { int c = fgetc(fp); if (c < 0) return (wint_t)-1; if (c < 0x80) return (wint_t)c; int n = (c >> 5) == 6 ? 1 : (c >> 4) == 14 ? 2 : 0; unsigned v = n == 1 ? (unsigned)(c & 31) : (unsigned)(c & 15); while (n-- > 0) { int d = fgetc(fp); if (d < 0) break; v = (v << 6) | (unsigned)(d & 63); } return (wint_t)v; }
wint_t w95_ungetwc(wint_t c, FILE* fp) { return ungetc((int)(c & 0xFF), fp) < 0 ? (wint_t)-1 : c; }

/* ════════ fuer Mesa (opengl32): _vscprintf, _aligned_realloc, _set_error_mode, wcsftime ════════ */
int w95__vscprintf(const char* f, va_list a) { return vsnprintf(0, 0, f, a); }
void* w95__aligned_realloc(void* p, size_t n, size_t al) {
    if (!p) return _aligned_malloc(n, al);
    if (!n) { _aligned_free(p); return 0; }
    void* raw = ((void**)p)[-1]; size_t alt = _msize(raw) - (size_t)((char*)p - (char*)raw);
    void* q = _aligned_malloc(n, al); if (!q) return 0;
    memcpy(q, p, alt < n ? alt : n); _aligned_free(p); return q;
}
int w95__set_error_mode(int m) { (void)m; return 0; }
size_t w95_wcsftime(wchar_t* d, size_t n, const wchar_t* f, const struct tm* t) {
    char fn[128], out[256]; size_t i = 0;
    for (; f[i] && i < sizeof fn - 1; i++) fn[i] = (char)f[i];
    fn[i] = 0;
    size_t r = w95_strftime(out, sizeof out, fn, t);
    if (r + 1 > n) return 0;
    for (size_t k = 0; k <= r; k++) d[k] = (wchar_t)(unsigned char)out[k];
    return r;
}
