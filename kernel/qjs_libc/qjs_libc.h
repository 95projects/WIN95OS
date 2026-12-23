/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef QJS_LIBC_H
#define QJS_LIBC_H
/*
 * Minimale "libc" fuer QuickJS im Kernel (kernel/thirdparty/quickjs). Nur das, was QuickJS braucht; die Implementierungen stehen in
 * kernel/qjs_glue.c. Absichtlich winzig: kein Dateisystem, keine Threads (Stubs), keine Gebietsschemata.
 */
#include <stddef.h>
#include <stdint.h>
#include <stdarg.h>
#include <stdbool.h>
#include <float.h>

typedef long ssize_t_;
#ifndef _SSIZE_T_DEFINED
#define _SSIZE_T_DEFINED
typedef long ssize_t;
#endif
typedef long time_t;
typedef long suseconds_t;
struct timeval { time_t tv_sec; suseconds_t tv_usec; };
struct timespec { time_t tv_sec; long tv_nsec; };
struct tm { int tm_sec, tm_min, tm_hour, tm_mday, tm_mon, tm_year, tm_wday, tm_yday, tm_isdst; long tm_gmtoff; const char* tm_zone; };
typedef int clockid_t;
#define CLOCK_REALTIME 0
#define CLOCK_MONOTONIC 1
int gettimeofday(struct timeval* tv, void* tz);
int clock_gettime(clockid_t id, struct timespec* ts);
time_t time(time_t* t);
struct tm* localtime_r(const time_t* t, struct tm* out);
struct tm* gmtime_r(const time_t* t, struct tm* out);
time_t mktime(struct tm* tm);
double difftime(time_t a, time_t b);

/* inttypes */
#define PRId8 "d"
#define PRId16 "d"
#define PRId32 "d"
#define PRId64 "ld"
#define PRIu8 "u"
#define PRIu16 "u"
#define PRIu32 "u"
#define PRIu64 "lu"
#define PRIx32 "x"
#define PRIx64 "lx"
#define PRIX32 "X"
#define PRIX64 "lX"
#define PRIi64 "li"
#define SCNd64 "ld"

/* string */
void* memcpy(void* d, const void* s, size_t n);
void* memmove(void* d, const void* s, size_t n);
void* memset(void* d, int c, size_t n);
int memcmp(const void* a, const void* b, size_t n);
void* memchr(const void* s, int c, size_t n);
size_t strlen(const char* s);
int strcmp(const char* a, const char* b);
int strncmp(const char* a, const char* b, size_t n);
char* strcpy(char* d, const char* s);
char* strncpy(char* d, const char* s, size_t n);
char* strchr(const char* s, int c);
char* strrchr(const char* s, int c);
char* strstr(const char* h, const char* n);

/* ctype */
int isdigit(int c); int isalpha(int c); int isalnum(int c); int isspace(int c); int isupper(int c); int islower(int c); int isxdigit(int c);
int toupper(int c); int tolower(int c);

/* stdlib */
void* malloc(size_t n);
void* calloc(size_t a, size_t b);
void* realloc(void* p, size_t n);
void free(void* p);
size_t malloc_usable_size(void* p);
void abort(void) __attribute__((noreturn));
void exit(int) __attribute__((noreturn));
void qsort(void* base, size_t n, size_t sz, int (*cmp)(const void*, const void*));
double strtod(const char* s, char** end);
long strtol(const char* s, char** end, int base);
unsigned long strtoul(const char* s, char** end, int base);
int abs(int);
long labs(long);
int atoi(const char*);
#define EXIT_FAILURE 1
#define EXIT_SUCCESS 0
#define RAND_MAX 2147483647
int rand(void);
#define alloca __builtin_alloca

/* stdio (Ausgabe geht ins Nichts bzw. auf die serielle Schnittstelle) */
typedef struct qjs_FILE FILE;
extern FILE* stdout; extern FILE* stderr;
int snprintf(char* b, size_t n, const char* f, ...) __attribute__((format(printf, 3, 4)));
int vsnprintf(char* b, size_t n, const char* f, va_list ap);
int sprintf(char* b, const char* f, ...);
int printf(const char* f, ...) __attribute__((format(printf, 1, 2)));
int fprintf(FILE* fp, const char* f, ...) __attribute__((format(printf, 2, 3)));
int vfprintf(FILE* fp, const char* f, va_list ap);
int fputc(int c, FILE* fp); int putc(int c, FILE* fp); int putchar(int c);
int puts(const char* s); int fputs(const char* s, FILE* fp);
size_t fwrite(const void* p, size_t a, size_t b, FILE* fp);
int fflush(FILE* fp);

/* assert: wie bei NDEBUG */
#define assert(x) ((void)0)

/* errno */
extern int qjs_errno;
#define errno qjs_errno
#define EINVAL 22
#define ENOMEM 12
#define ETIMEDOUT 110
#define EAGAIN 11
#define EPERM 1
#define ENOENT 2
#define EINTR 4

/* unistd / pthread: Einzelfaden, Stubs */
long sysconf(int name);
#define _SC_PAGESIZE 30
typedef int pthread_once_t; typedef int pthread_mutex_t; typedef struct { int dummy; } pthread_cond_t; typedef int pthread_t;
typedef int pthread_condattr_t; typedef int pthread_attr_t; typedef int pthread_mutexattr_t;
#define PTHREAD_ONCE_INIT 0
int pthread_once(pthread_once_t* o, void (*f)(void));
int pthread_mutex_init(pthread_mutex_t* m, const pthread_mutexattr_t* a); int pthread_mutex_destroy(pthread_mutex_t* m);
int pthread_mutex_lock(pthread_mutex_t* m); int pthread_mutex_unlock(pthread_mutex_t* m);
int pthread_cond_init(pthread_cond_t* c, const pthread_condattr_t* a); int pthread_cond_destroy(pthread_cond_t* c);
int pthread_cond_signal(pthread_cond_t* c); int pthread_cond_broadcast(pthread_cond_t* c);
int pthread_cond_wait(pthread_cond_t* c, pthread_mutex_t* m);
int pthread_cond_timedwait(pthread_cond_t* c, pthread_mutex_t* m, const struct timespec* t);
int pthread_condattr_init(pthread_condattr_t* a); int pthread_condattr_destroy(pthread_condattr_t* a); int pthread_condattr_setclock(pthread_condattr_t* a, clockid_t c);

int pthread_attr_init(pthread_attr_t* a); int pthread_attr_destroy(pthread_attr_t* a); int pthread_attr_setstacksize(pthread_attr_t* a, size_t n);
int pthread_attr_setdetachstate(pthread_attr_t* a, int s); int pthread_create(pthread_t* t, const pthread_attr_t* a, void* (*f)(void*), void* arg); int pthread_join(pthread_t t, void** r);
#define PTHREAD_CREATE_DETACHED 1
/* math */
#define M_PI 3.14159265358979323846
#define M_E 2.7182818284590452354
#define M_LN2 0.69314718055994530942
#define M_LN10 2.30258509299404568402
#define M_LOG2E 1.4426950408889634074
#define M_LOG10E 0.43429448190325182765
#define M_SQRT2 1.41421356237309504880
#define M_SQRT1_2 0.70710678118654752440
#define NAN (__builtin_nan(""))
#define INFINITY (__builtin_inf())
#define HUGE_VAL (__builtin_huge_val())
#define isnan(x) __builtin_isnan(x)
#define isinf(x) __builtin_isinf(x)
#define isfinite(x) __builtin_isfinite(x)
#define signbit(x) __builtin_signbit(x)
#define fabs(x) __builtin_fabs(x)
#define copysign(a, b) __builtin_copysign(a, b)
#define fmax(a, b) __builtin_fmax(a, b)
#define fmin(a, b) __builtin_fmin(a, b)
#define sqrt(x) __builtin_sqrt(x)
double floor(double); double ceil(double); double trunc(double); double round(double); double fmod(double, double);
double sin(double); double cos(double); double tan(double); double asin(double); double acos(double); double atan(double); double atan2(double, double);
double sinh(double); double cosh(double); double tanh(double); double asinh(double); double acosh(double); double atanh(double);
double exp(double); double expm1(double); double log(double); double log2(double); double log10(double); double log1p(double);
double pow(double, double); double cbrt(double); double hypot(double, double);
double scalbn(double, int); double frexp(double, int*); double modf(double, double*); long lrint(double); double rint(double); double nearbyint(double);
float fabsf(float);

#endif
