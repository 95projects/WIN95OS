/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * Anbindung von QuickJS (kernel/thirdparty/quickjs) an den Kernel: eine winzige libc (Speicher, Text, Mathe, Zeit),
 * ein Stack-Wechsel auf einen grossen Stapel und die Absicherung gegen abort().
 *
 * Diese Datei und die QuickJS-Quellen werden MIT SSE2 uebersetzt (Makefile: QJS_CFLAGS); der uebrige Kernel nicht.
 * Deshalb sichert task.c beim Taskwechsel den SSE-Zustand (fxsave/fxrstor).
 */
#include <stddef.h>
#include <stdint.h>
#include <stdarg.h>
#include "qjs_libc/qjs_libc.h"
#include "qjs_glue.h"
#include "heap.h"
#include "serial.h"
#include "rtc.h"
#include "timer.h"
#include "jsnum.h"

/* ───────── Speicher: jeder Block steht in der Liste seiner Arena, damit am Ende alles auf einmal frei wird ─────────
 * Arena 0: die Seite (samt Web Workern); Arena 1..8: je eine Service-Worker-Laufzeit (ueberleben den Seitenwechsel). */
typedef struct qblk { size_t size; struct qblk* prev; struct qblk* next; uint32_t magic; uint32_t arena; } qblk;   /* 32 Byte: Nutzdaten bleiben 16-ausgerichtet */
#define QMAGIC 0x514A5342u
#define QARENEN 9
static qblk* q_liste[QARENEN];
static size_t q_belegt_a[QARENEN];
static size_t q_grenze_a[QARENEN];         /* 0 = keine */
static int q_arena = 0;

void* malloc(size_t n) {
    if (n > (size_t)1 << 30) return 0;
    int a = q_arena;
    if (q_grenze_a[a] && q_belegt_a[a] + n > q_grenze_a[a]) return 0;
    qblk* b = (qblk*)kmalloc(n + sizeof(qblk));
    if (!b) return 0;
    b->size = n; b->magic = QMAGIC; b->arena = (uint32_t)a; b->prev = 0; b->next = q_liste[a];
    if (q_liste[a]) q_liste[a]->prev = b;
    q_liste[a] = b; q_belegt_a[a] += n;
    return b + 1;
}
void* calloc(size_t a, size_t b) {
    if (b && a > ((size_t)1 << 30) / b) return 0;
    size_t n = a * b; void* p = malloc(n);
    if (p) memset(p, 0, n);
    return p;
}
void free(void* p) {
    if (!p) return;
    qblk* b = (qblk*)p - 1;
    if (b->magic != QMAGIC) return;                    /* fremder oder doppelt freigegebener Zeiger */
    b->magic = 0;
    uint32_t a = b->arena;
    if (b->prev) b->prev->next = b->next; else q_liste[a] = b->next;
    if (b->next) b->next->prev = b->prev;
    q_belegt_a[a] -= b->size;
    kfree(b);
}
size_t malloc_usable_size(void* p) { return p ? ((qblk*)p - 1)->size : 0; }
void* realloc(void* p, size_t n) {
    if (!p) return malloc(n);
    if (n == 0) { free(p); return 0; }
    size_t alt = malloc_usable_size(p);
    if (n <= alt) return p;
    void* q = malloc(n);
    if (!q) return 0;
    memcpy(q, p, alt);
    free(p);
    return q;
}
static void arena_frei(int a) {
    while (q_liste[a]) { qblk* b = q_liste[a]; q_liste[a] = b->next; b->magic = 0; kfree(b); }
    q_belegt_a[a] = 0;
}
void qg_alles_freigeben(void) { arena_frei(0); }
void qg_arena_freigeben(int a) { if (a >= 0 && a < QARENEN) arena_frei(a); }
size_t qg_belegt(void) { return q_belegt_a[0]; }
size_t qg_arena_belegt(int a) { return (a >= 0 && a < QARENEN) ? q_belegt_a[a] : 0; }
void qg_grenze_setzen(size_t n) { q_grenze_a[q_arena] = n; }
void qg_arena_grenze_setzen(int a, size_t n) { if (a >= 0 && a < QARENEN) q_grenze_a[a] = n; }

/* ───────── abort(): zurueck zum Stack-Wechsel, die Seite verliert nur ihr JavaScript ───────── */
static void* q_sprung[5];
static volatile int q_in_aufruf = 0;
static volatile int q_abgebrochen = 0;
void abort(void) {
    serial_debug_print("[qjs] abort()\n");
    q_abgebrochen = 1;
    if (q_in_aufruf) __builtin_longjmp(q_sprung, 1);
    for (;;) __asm__ volatile("hlt");
}
void exit(int c) { (void)c; abort(); }
void __assert_fail(const char* a, const char* f, unsigned l, const char* fn) { (void)a; (void)f; (void)l; (void)fn; abort(); }

extern void qjs_stack_wechsel(void (*fn)(void*), void* arg, void* stack_oben);   /* qjs_stack.asm */

static __attribute__((noinline)) int qg_aufruf_innen(void (*fn)(void*), void* arg, void* stack, size_t stack_gr) {
    if (__builtin_setjmp(q_sprung)) { q_in_aufruf = 0; return 0; }
    q_in_aufruf = 1;
    qjs_stack_wechsel(fn, arg, (char*)stack + stack_gr);
    q_in_aufruf = 0;
    return 1;
}
static void* q_stack = 0;
#define QG_STACK (4 * 1024 * 1024)
int qg_aufruf(void (*fn)(void*), void* arg) {
    if (q_in_aufruf) { fn(arg); return 1; }                 /* schon auf dem grossen Stapel (verschachtelt) */
    if (!q_stack) { q_stack = kmalloc(QG_STACK); if (!q_stack) return 0; }
    q_abgebrochen = 0;
    return qg_aufruf_innen(fn, arg, q_stack, QG_STACK);
}
int qg_aufruf_arena(int arena, void (*fn)(void*), void* arg) {   /* wie qg_aufruf, Speicher aus der gegebenen Arena */
    int alt = q_arena; q_arena = arena;
    int r = qg_aufruf(fn, arg);
    q_arena = alt;
    return r;
}
int qg_arena_aktuell(void) { return q_arena; }
void qg_stack_freigeben(void) { if (q_stack) { kfree(q_stack); q_stack = 0; } }
void* qg_stack_unten(void) { return q_stack; }
size_t qg_stack_groesse(void) { return QG_STACK; }
int qg_war_abbruch(void) { return q_abgebrochen; }

/* ───────── Text ───────── */
void* memchr(const void* s, int c, size_t n) { const unsigned char* p = (const unsigned char*)s; for (; n; n--, p++) if (*p == (unsigned char)c) return (void*)p; return 0; }
int strncmp(const char* a, const char* b, size_t n) { for (; n; n--, a++, b++) { if (*a != *b) return (unsigned char)*a - (unsigned char)*b; if (!*a) return 0; } return 0; }
char* strncpy(char* d, const char* s, size_t n) { size_t i = 0; for (; i < n && s[i]; i++) d[i] = s[i]; for (; i < n; i++) d[i] = 0; return d; }
char* strrchr(const char* s, int c) { const char* r = 0; for (;; s++) { if (*s == (char)c) r = s; if (!*s) return (char*)r; } }
int isdigit(int c) { return c >= '0' && c <= '9'; }
int isalpha(int c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
int isalnum(int c) { return isdigit(c) || isalpha(c); }
int isspace(int c) { return c == ' ' || (c >= 9 && c <= 13); }
int isupper(int c) { return c >= 'A' && c <= 'Z'; }
int islower(int c) { return c >= 'a' && c <= 'z'; }
int isxdigit(int c) { return isdigit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }
int toupper(int c) { return islower(c) ? c - 32 : c; }
int tolower(int c) { return isupper(c) ? c + 32 : c; }
int abs(int a) { return a < 0 ? -a : a; }
long labs(long a) { return a < 0 ? -a : a; }
int qjs_errno;

unsigned long strtoul(const char* s, char** end, int base) {
    while (isspace(*s)) s++;
    if ((base == 0 || base == 16) && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) { s += 2; base = 16; } else if (base == 0) base = s[0] == '0' ? 8 : 10;
    unsigned long v = 0; const char* st = s;
    for (;; s++) { int d; char c = *s; if (c >= '0' && c <= '9') d = c - '0'; else if (c >= 'a' && c <= 'z') d = c - 'a' + 10; else if (c >= 'A' && c <= 'Z') d = c - 'A' + 10; else break; if (d >= base) break; v = v * (unsigned)base + (unsigned)d; }
    if (end) *end = (char*)(s == st ? st : s);
    return v;
}
long strtol(const char* s, char** end, int base) {
    while (isspace(*s)) s++;
    int neg = 0; if (*s == '-') { neg = 1; s++; } else if (*s == '+') s++;
    long v = (long)strtoul(s, end, base); return neg ? -v : v;
}
int atoi(const char* s) { return (int)strtol(s, 0, 10); }
double strtod(const char* s, char** end) {
    const char* p = s; while (isspace(*p)) p++;
    int used; jn_t r = jn_lesen(p, &used);
    if (end) *end = (char*)(used ? p + used : s);
    union { double d; jn_t u; } x; x.u = used ? r : 0; return x.d;
}
int rand(void) { static unsigned long long s = 88172645463325252ULL; s ^= s << 13; s ^= s >> 7; s ^= s << 17; return (int)(s >> 33); }
void qsort(void* base, size_t n, size_t sz, int (*cmp)(const void*, const void*)) {
    char* a = (char*)base; char tmp[64];
    if (sz > sizeof tmp) return;
    for (size_t i = 1; i < n; i++) {                                    /* Einfuegesortierung: wird von QuickJS nicht benutzt */
        memcpy(tmp, a + i * sz, sz); size_t j = i;
        while (j > 0 && cmp(a + (j - 1) * sz, tmp) > 0) { memcpy(a + j * sz, a + (j - 1) * sz, sz); j--; }
        memcpy(a + j * sz, tmp, sz);
    }
}

/* ───────── Ausgabe (nur serielle Schnittstelle) ───────── */
struct qjs_FILE { int fd; };
static struct qjs_FILE q_out = { 1 }, q_err = { 2 };
FILE* stdout = &q_out;
FILE* stderr = &q_err;

typedef struct { char* b; size_t n, pos; } qout;
static void q_put(qout* o, char c) { if (o->n && o->pos < o->n - 1) o->b[o->pos] = c; o->pos++; }
static void q_puts_n(qout* o, const char* s, int len) { for (int i = 0; i < len; i++) q_put(o, s[i]); }
static void q_pad(qout* o, char c, int n) { while (n-- > 0) q_put(o, c); }
static int q_ulltoa(unsigned long long v, int base, int upper, char* t) {
    int n = 0; const char* dg = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    if (!v) t[n++] = '0';
    while (v) { t[n++] = dg[v % (unsigned)base]; v /= (unsigned)base; }
    return n;
}
int vsnprintf(char* buf, size_t n, const char* f, va_list ap) {
    qout o = { buf, n, 0 };
    for (; *f; f++) {
        if (*f != '%') { q_put(&o, *f); continue; }
        f++;
        int minus = 0, zero = 0, plus = 0, space = 0, alt = 0;
        for (;; f++) { if (*f == '-') minus = 1; else if (*f == '0') zero = 1; else if (*f == '+') plus = 1; else if (*f == ' ') space = 1; else if (*f == '#') alt = 1; else break; }
        int w = 0, prec = -1;
        if (*f == '*') { w = va_arg(ap, int); if (w < 0) { minus = 1; w = -w; } f++; } else while (*f >= '0' && *f <= '9') w = w * 10 + (*f++ - '0');
        if (*f == '.') { f++; prec = 0; if (*f == '*') { prec = va_arg(ap, int); f++; } else while (*f >= '0' && *f <= '9') prec = prec * 10 + (*f++ - '0'); }
        int lng = 0;
        for (;; f++) { if (*f == 'l') lng++; else if (*f == 'z' || *f == 'j' || *f == 't') lng = 2; else if (*f == 'h' || *f == 'L') {} else break; }
        char c = *f; if (!c) break;
        char t[80]; int tn = 0; const char* s = 0; int slen = 0; char sign = 0; int base = 10, upper = 0, isnum = 0;
        switch (c) {
        case '%': q_put(&o, '%'); continue;
        case 'c': t[0] = (char)va_arg(ap, int); s = t; slen = 1; break;
        case 's': s = va_arg(ap, const char*); if (!s) s = "(null)"; slen = 0; while (s[slen] && (prec < 0 || slen < prec)) slen++; break;
        case 'p': { unsigned long long v = (unsigned long long)va_arg(ap, void*); tn = q_ulltoa(v, 16, 0, t); q_put(&o, '0'); q_put(&o, 'x'); s = 0; isnum = 1; base = 16; alt = 0;
                    char r[80]; for (int i = 0; i < tn; i++) r[i] = t[tn - 1 - i]; int pad = w - tn - 2; if (!minus) q_pad(&o, ' ', pad); q_puts_n(&o, r, tn); if (minus) q_pad(&o, ' ', pad); continue; }
        case 'd': case 'i': { long long v = lng >= 2 ? va_arg(ap, long long) : lng == 1 ? va_arg(ap, long) : va_arg(ap, int);
                    unsigned long long u = v < 0 ? 0ULL - (unsigned long long)v : (unsigned long long)v; if (v < 0) sign = '-'; else if (plus) sign = '+'; else if (space) sign = ' ';
                    tn = q_ulltoa(u, 10, 0, t); isnum = 1; break; }
        case 'u': case 'x': case 'X': case 'o': { unsigned long long v = lng >= 2 ? va_arg(ap, unsigned long long) : lng == 1 ? va_arg(ap, unsigned long) : va_arg(ap, unsigned int);
                    base = c == 'o' ? 8 : c == 'u' ? 10 : 16; upper = c == 'X'; tn = q_ulltoa(v, base, upper, t); isnum = 1; if (alt && v && base == 16) { t[tn++] = upper ? 'X' : 'x'; t[tn++] = '0'; } break; }
        case 'f': case 'F': case 'e': case 'E': case 'g': case 'G': {
            union { double d; jn_t u; } x; x.d = va_arg(ap, double); char tmp[400]; int len;
            if (c == 'f' || c == 'F') len = jn_text_fest(x.u, prec < 0 ? 6 : prec, tmp, sizeof tmp);
            else if (c == 'e' || c == 'E') len = jn_text_exponent(x.u, prec < 0 ? 6 : prec, tmp, sizeof tmp);
            else len = prec < 0 ? jn_text(x.u, tmp, sizeof tmp) : jn_text_praezision(x.u, prec == 0 ? 1 : prec, tmp, sizeof tmp);
            int pad = w - len; if (!minus) q_pad(&o, ' ', pad); q_puts_n(&o, tmp, len); if (minus) q_pad(&o, ' ', pad); continue; }
        default: q_put(&o, '%'); q_put(&o, c); continue;
        }
        if (isnum) {
            int digits = tn; int zeros = prec > digits ? prec - digits : 0; int total = digits + zeros + (sign ? 1 : 0);
            if (prec == 0 && digits == 1 && t[0] == '0') { digits = 0; total = zeros + (sign ? 1 : 0); }
            int pad = w > total ? w - total : 0;
            if (!minus && !(zero && prec < 0)) q_pad(&o, ' ', pad);
            if (sign) q_put(&o, sign);
            if (!minus && zero && prec < 0) q_pad(&o, '0', pad);
            q_pad(&o, '0', zeros);
            for (int i = digits - 1; i >= 0; i--) q_put(&o, t[i]);
            if (minus) q_pad(&o, ' ', pad);
        } else {
            int pad = w > slen ? w - slen : 0;
            if (!minus) q_pad(&o, ' ', pad);
            q_puts_n(&o, s, slen);
            if (minus) q_pad(&o, ' ', pad);
        }
    }
    if (n) o.b[o.pos < n ? o.pos : n - 1] = 0;
    return (int)o.pos;
}
int snprintf(char* b, size_t n, const char* f, ...) { va_list ap; va_start(ap, f); int r = vsnprintf(b, n, f, ap); va_end(ap); return r; }
int sprintf(char* b, const char* f, ...) { va_list ap; va_start(ap, f); int r = vsnprintf(b, (size_t)1 << 20, f, ap); va_end(ap); return r; }
int vfprintf(struct qjs_FILE* fp, const char* f, va_list ap) { (void)fp; char t[512]; int r = vsnprintf(t, sizeof t, f, ap); serial_debug_print(t); return r; }
int fprintf(struct qjs_FILE* fp, const char* f, ...) { va_list ap; va_start(ap, f); int r = vfprintf(fp, f, ap); va_end(ap); return r; }
int printf(const char* f, ...) { va_list ap; va_start(ap, f); int r = vfprintf(stdout, f, ap); va_end(ap); return r; }
int fputc(int c, struct qjs_FILE* fp) { (void)fp; char t[2] = { (char)c, 0 }; serial_debug_print(t); return c; }
int putc(int c, struct qjs_FILE* fp) { return fputc(c, fp); }
int putchar(int c) { return fputc(c, stdout); }
int fputs(const char* s, struct qjs_FILE* fp) { (void)fp; serial_debug_print(s); return 0; }
int puts(const char* s) { serial_debug_print(s); serial_debug_print("\n"); return 0; }
size_t fwrite(const void* p, size_t a, size_t b, struct qjs_FILE* fp) { (void)fp; const char* s = (const char*)p; char t[2] = { 0, 0 }; for (size_t i = 0; i < a * b; i++) { t[0] = s[i]; serial_debug_print(t); } return b; }
int fflush(struct qjs_FILE* fp) { (void)fp; return 0; }

/* ───────── Mathematik: die FPU-Schicht jsnum.c ───────── */
#define isfinite_(x) __builtin_isfinite(x)
typedef union { double d; jn_t u; } QD;
#define IN(x)  ({ QD q_; q_.d = (x); q_.u; })
#define OUT(b) ({ QD q_; q_.u = (b); q_.d; })
double floor(double x) { return OUT(jn_floor(IN(x))); }
double ceil(double x) { return OUT(jn_ceil(IN(x))); }
double trunc(double x) { return OUT(jn_trunc(IN(x))); }
double round(double x) { if (!isfinite_(x)) return x; double t = trunc(x), d = x - t; if (d >= 0.5) t += 1; else if (d <= -0.5) t -= 1; if (t == 0 && __builtin_signbit(x)) return -0.0; return t; }
double rint(double x) { jn_t b = IN(x); if (!isfinite_(x)) return x; double f = floor(x), d = x - f; if (d < 0.5) return f; if (d > 0.5) return f + 1; return ((long long)f & 1) ? f + 1 : f; }
double nearbyint(double x) { return rint(x); }
long lrint(double x) { return (long)rint(x); }
double fmod(double a, double b) { return OUT(jn_mod(IN(a), IN(b))); }
double sin(double x) { return OUT(jn_sin(IN(x))); }
double cos(double x) { return OUT(jn_cos(IN(x))); }
double tan(double x) { return OUT(jn_tan(IN(x))); }
double asin(double x) { return OUT(jn_asin(IN(x))); }
double acos(double x) { return OUT(jn_acos(IN(x))); }
double atan(double x) { return OUT(jn_atan(IN(x))); }
double atan2(double y, double x) { return OUT(jn_atan2(IN(y), IN(x))); }
double sinh(double x) { return OUT(jn_sinh(IN(x))); }
double cosh(double x) { return OUT(jn_cosh(IN(x))); }
double tanh(double x) { return OUT(jn_tanh(IN(x))); }
double exp(double x) { return OUT(jn_exp(IN(x))); }
double expm1(double x) { return OUT(jn_expm1(IN(x))); }
double log(double x) { return OUT(jn_log(IN(x))); }
double log2(double x) { return OUT(jn_log2(IN(x))); }
double log10(double x) { return OUT(jn_log10(IN(x))); }
double log1p(double x) { return OUT(jn_log1p(IN(x))); }
double pow(double x, double y) { return OUT(jn_pow(IN(x), IN(y))); }
double cbrt(double x) { return OUT(jn_cbrt(IN(x))); }
double hypot(double x, double y) { return OUT(jn_hypot(IN(x), IN(y))); }
double asinh(double x) { if (!isfinite_(x) || x == 0) return x; double a = __builtin_fabs(x); double r = log1p(a + a * a / (1.0 + __builtin_sqrt(1.0 + a * a))); return x < 0 ? -r : r; }
double acosh(double x) { if (x < 1) return __builtin_nan(""); return log(x + __builtin_sqrt(x * x - 1.0)); }
double atanh(double x) { if (x > 1 || x < -1) return __builtin_nan(""); return 0.5 * log1p(2.0 * x / (1.0 - x)); }
double scalbn(double x, int n) {
    if (!isfinite_(x) || x == 0) return x;
    while (n > 1000) { x *= 0x1p1000; n -= 1000; }
    while (n < -1000) { x *= 0x1p-1000; n += 1000; }
    QD m; m.u = (jn_t)(0x3FF + n) << 52; if (n < -1022) { /* Unternormal: in zwei Schritten */ x *= 0x1p-1000; n += 1000; m.u = (jn_t)(0x3FF + n) << 52; }
    return x * m.d;
}
double frexp(double x, int* e) {
    QD q; q.d = x; *e = 0;
    if (!isfinite_(x) || x == 0) return x;
    int ex = (int)((q.u >> 52) & 0x7FF);
    if (ex == 0) { q.d = x * 0x1p64; ex = (int)((q.u >> 52) & 0x7FF) - 64; }
    *e = ex - 1022; q.u = (q.u & ~(0x7FFULL << 52)) | (0x3FEULL << 52); return q.d;
}
double modf(double x, double* ip) { double t = trunc(x); *ip = t; if (!isfinite_(x)) return __builtin_isnan(x) ? x : 0.0 * x; return x - t; }
float fabsf(float x) { return __builtin_fabsf(x); }

/* ───────── Zeit ───────── */
static long long tage_ab_1970(int y, int m, int d) {
    y -= m <= 2; long long era = (y >= 0 ? y : y - 399) / 400; long long yoe = y - era * 400;
    long long doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1; long long doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}
static long long q_wand0_ms = 0; static unsigned long long q_tick0 = 0; static int q_zeit_init = 0;
static long long q_jetzt_ms(void) {
    if (!q_zeit_init) {
        struct rtc_time t; rtc_read(&t);
        q_wand0_ms = (tage_ab_1970(t.year, t.month, t.day) * 86400LL + t.hours * 3600 + t.minutes * 60 + t.seconds) * 1000LL;
        q_tick0 = timer_get_ticks(); q_zeit_init = 1;
    }
    return q_wand0_ms + (long long)(timer_get_ticks() - q_tick0) * 10;      /* 100-Hz-Zeitgeber */
}
int gettimeofday(struct timeval* tv, void* tz) { (void)tz; long long ms = q_jetzt_ms(); tv->tv_sec = (time_t)(ms / 1000); tv->tv_usec = (long)(ms % 1000) * 1000; return 0; }
int clock_gettime(int id, struct timespec* ts) {
    long long ms = id == 1 ? (long long)timer_get_ticks() * 10 : q_jetzt_ms();
    ts->tv_sec = (time_t)(ms / 1000); ts->tv_nsec = (long)(ms % 1000) * 1000000; return 0;
}
time_t time(time_t* t) { time_t r = (time_t)(q_jetzt_ms() / 1000); if (t) *t = r; return r; }
struct tm* gmtime_r(const time_t* tp, struct tm* o) {
    long long t = *tp, days = t >= 0 ? t / 86400 : -((-t + 86399) / 86400); long long s = t - days * 86400;
    o->tm_hour = (int)(s / 3600); o->tm_min = (int)(s % 3600 / 60); o->tm_sec = (int)(s % 60);
    long long z = days + 719468, era = (z >= 0 ? z : z - 146096) / 146097, doe = z - era * 146097, yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    long long y = yoe + era * 400, doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153, d = doy - (153 * mp + 2) / 5 + 1, m = mp < 10 ? mp + 3 : mp - 9;
    if (m <= 2) y++;
    o->tm_year = (int)(y - 1900); o->tm_mon = (int)(m - 1); o->tm_mday = (int)d; o->tm_wday = (int)(((days % 7) + 11) % 7);
    static const int kum[] = { 0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334 };
    int leap = (y % 4 == 0 && y % 100 != 0) || y % 400 == 0; o->tm_yday = kum[m - 1] + (int)d - 1 + (leap && m > 2 ? 1 : 0);
    o->tm_isdst = 0; o->tm_gmtoff = 0; o->tm_zone = "UTC"; return o;
}
/* Die Uhr des Systems (RTC) zeigt Ortszeit; JavaScript bekommt sie unveraendert als "lokale" Zeit (Zeitzonenversatz 0). */
struct tm* localtime_r(const time_t* t, struct tm* o) { return gmtime_r(t, o); }
time_t mktime(struct tm* tm) {
    int y = tm->tm_year + 1900, m = tm->tm_mon; y += m / 12; m %= 12; if (m < 0) { m += 12; y--; }
    return (time_t)(tage_ab_1970(y, m + 1, 1) * 86400LL + (long long)(tm->tm_mday - 1) * 86400 + tm->tm_hour * 3600 + tm->tm_min * 60 + tm->tm_sec);
}
double difftime(time_t a, time_t b) { return (double)(a - b); }
long sysconf(int n) { (void)n; return 4096; }

void qg_init(void) { jn_init(); }
