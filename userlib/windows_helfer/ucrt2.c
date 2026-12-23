/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* w95crt.dll, Teil 2 (Nov 2026): Funktionen, die CPython 3.12 (python.org-/python-build-standalone-Fassung, UCRT) und
 * andere MSVC-Programme importieren und die es bisher nicht gab.
 *
 *  - Mathe (api-ms-win-crt-math): sin, cos, exp, log, pow, sqrt, floor, ceil, fmod, atan2, ... aus libmingwex; dazu
 *    _dclass/_fdclass und fuer 32 Bit die Sonderaufrufe _CIxxx (Argumente auf dem x87-Stapel) und
 *    _libm_sse2_*_precise (Argumente in xmm0/xmm1).
 *  - Umgebung/Verzeichnis breit (_wgetenv, _wputenv, _wgetcwd), Zeichenketten (wcsnlen, wcstok_s, ...), Laufzeit
 *    (_getpid, __doserrno, __sys_errlist, raise, ...), Prozesse (_wspawnv, _wexecv, _wsystem), Konsole (_getwch ...).
 *  - Pfade (api-ms-win-core-path): PathCchSkipRoot, PathCchCombineEx, PathCchCanonicalizeEx, ...
 *  - kernel32/advapi32-Ergaenzungen: GetProcessTimes, GetThreadTimes, GetSystemTimeAdjustment, GetUserNameW, ...
 *
 * Ehrlich statt vorgetaeuscht: was es nicht gibt (symbolische Links, Volumes, Prozess-Schnappschuesse), meldet einen
 * Fehler mit passendem Fehlercode. Wird fuer x64 und 32 Bit gebaut (tools/windows_helfer_bauen.sh, ..._32_bauen.sh).
 */
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <wchar.h>
#include <errno.h>
#include <stdint.h>
#include <sys/stat.h>

/* Funktionen des Kerns (windows_crt.c) ueber GetProcAddress: die Hilfs-DLL hat fuer sie keine Importbibliothek */
static FARPROC kern_fn(const char* n) { HMODULE m = GetModuleHandleA("msvcrt.dll"); if (!m) m = LoadLibraryA("msvcrt.dll"); return m ? GetProcAddress(m, n) : 0; }

/* ───── Mathe ───── */
#define M1(n) double w95_##n(double x) { return n(x); }
#define M2(n) double w95_##n(double a, double b) { return n(a, b); }
M1(sin) M1(cos) M1(exp) M1(log) M1(sqrt) M1(floor) M1(ceil) M1(fabs) M1(round) M1(trunc) M1(cbrt) M1(erf) M1(erfc)
M1(log1p) M1(expm1) M1(log2) M1(exp2) M1(acosh) M1(asinh) M1(atanh) M1(tgamma) M1(lgamma) M1(rint) M1(nearbyint) M1(logb)
M2(pow) M2(fmod) M2(atan2) M2(hypot) M2(copysign) M2(fmin) M2(fmax) M2(remainder) M2(fdim)
double w95_fma(double a, double b, double c) { return fma(a, b, c); }
double w95_ldexp(double x, int e) { return ldexp(x, e); }
double w95_scalbn(double x, int e) { return scalbn(x, e); }
double w95_modf(double x, double* i) { return modf(x, i); }
long w95_lround(double x) { return lround(x); }
long long w95_llround(double x) { return llround(x); }
long w95_lrint(double x) { return lrint(x); }
int w95_ilogb(double x) { return ilogb(x); }
double w95_nextafter(double a, double b) {
    if (a != a || b != b) return a + b;
    if (a == b) return b;
    union { double d; uint64_t u; } v = { a };
    if (a == 0.0) { v.u = 1; return b > 0 ? v.d : -v.d; }
    if ((a < b) == (a > 0)) v.u++; else v.u--;
    return v.d;
}
float w95_sinf(float x) { return sinf(x); }
float w95_cosf(float x) { return cosf(x); }
float w95_sqrtf(float x) { return sqrtf(x); }
float w95_powf(float a, float b) { return powf(a, b); }
float w95_expf(float x) { return expf(x); }
float w95_logf(float x) { return logf(x); }
float w95_floorf(float x) { return floorf(x); }
float w95_ceilf(float x) { return ceilf(x); }
float w95_fmodf(float a, float b) { return fmodf(a, b); }
float w95_atan2f(float a, float b) { return atan2f(a, b); }
float w95_roundf(float x) { return roundf(x); }
/* UCRT: FP_INFINITE 1, FP_NAN 2, FP_NORMAL -1, FP_SUBNORMAL -2, FP_ZERO 0 */
short w95__dclass(double x) {
    union { double d; uint64_t u; } v = { x };
    unsigned e = (unsigned)((v.u >> 52) & 0x7FF); uint64_t m = v.u & 0xFFFFFFFFFFFFFULL;
    if (e == 0x7FF) return m ? 2 : 1;
    if (e == 0) return m ? -2 : 0;
    return -1;
}
short w95__fdclass(float x) { return w95__dclass((double)x); }
short w95__ldclass(long double x) { return w95__dclass((double)x); }
int w95___fpe_flt_rounds(void) { return 1; }

#ifdef __i386__
/* _CIxxx: Argumente auf dem x87-Stapel (st0 bzw. st1, st0), Ergebnis in st0, keine Stapelargumente */
#define CI1(n, f) __asm__(".globl _w95__CI" #n "\n_w95__CI" #n ":\n sub $12, %esp\n fstpl (%esp)\n call _" #f "\n add $12, %esp\n ret\n");
#define CI2(n, f) __asm__(".globl _w95__CI" #n "\n_w95__CI" #n ":\n sub $20, %esp\n fstpl 8(%esp)\n fstpl (%esp)\n call _" #f "\n add $20, %esp\n ret\n");
CI1(sin, sin) CI1(cos, cos) CI1(tan, w95_dummy32_tan) CI1(exp, exp) CI1(log, log) CI1(log10, w95_dummy32_log10) CI1(sqrt, sqrt)
CI1(asin, w95_dummy32_asin) CI1(acos, w95_dummy32_acos) CI1(atan, w95_dummy32_atan) CI1(sinh, w95_dummy32_sinh) CI1(cosh, w95_dummy32_cosh) CI1(tanh, w95_dummy32_tanh)
CI2(pow, pow) CI2(fmod, fmod) CI2(atan2, atan2)
double w95_dummy32_tan(double x) { return tan(x); }
double w95_dummy32_log10(double x) { return log10(x); }
double w95_dummy32_asin(double x) { return asin(x); }
double w95_dummy32_acos(double x) { return acos(x); }
double w95_dummy32_atan(double x) { return atan(x); }
double w95_dummy32_sinh(double x) { return sinh(x); }
double w95_dummy32_cosh(double x) { return cosh(x); }
double w95_dummy32_tanh(double x) { return tanh(x); }
/* Sinnvolle Namen fuer nm: Platzhalter, damit die _CI-Symbole als Exporte erkannt werden */
void w95__CIdummy(void) { }
/* _libm_sse2_*_precise: Argument in xmm0 (pow: xmm0, xmm1), Ergebnis in xmm0 */
#define S1(n, f) __asm__(".globl _w95__libm_sse2_" #n "_precise\n_w95__libm_sse2_" #n "_precise:\n sub $12, %esp\n movsd %xmm0, (%esp)\n call _" #f "\n fstpl (%esp)\n movsd (%esp), %xmm0\n add $12, %esp\n ret\n");
S1(sin, sin) S1(cos, cos) S1(tan, w95_dummy32_tan) S1(exp, exp) S1(log, log) S1(log10, w95_dummy32_log10) S1(sqrt, sqrt)
S1(asin, w95_dummy32_asin) S1(acos, w95_dummy32_acos) S1(atan, w95_dummy32_atan)
__asm__(".globl _w95__libm_sse2_pow_precise\n_w95__libm_sse2_pow_precise:\n sub $20, %esp\n movsd %xmm0, (%esp)\n movsd %xmm1, 8(%esp)\n call _pow\n fstpl (%esp)\n movsd (%esp), %xmm0\n add $20, %esp\n ret\n");
/* __control87_2(neu, maske, *x87, *sse2): Steuerworte melden (Rundung zur Naechsten, alle Ausnahmen maskiert) */
int w95___control87_2(unsigned n, unsigned m, unsigned* x87, unsigned* sse) { (void)n; (void)m; if (x87) *x87 = 0x9001F; if (sse) *sse = 0x9001F; return 1; }
#endif

/* ───── Zeichenketten ───── */
static int wci_n(const wchar_t* a, const wchar_t* b, size_t n) {   /* Vergleich ohne Gross/klein (ASCII), wie _wcsnicmp */
    for (size_t i = 0; i < n; i++) {
        wchar_t x = a[i], y = b[i];
        if (x >= L'A' && x <= L'Z') x += 32;
        if (y >= L'A' && y <= L'Z') y += 32;
        if (x != y) return x < y ? -1 : 1;
        if (!x) return 0;
    }
    return 0;
}
size_t w95_wcsnlen(const wchar_t* s, size_t n) { size_t i = 0; while (i < n && s[i]) i++; return i; }
int w95_wcsncpy_s(wchar_t* d, size_t dn, const wchar_t* s, size_t n) {
    if (!d || !dn) return EINVAL;
    if (!s) { d[0] = 0; return EINVAL; }
    size_t l = 0; while (l < n && s[l] && n != (size_t)-1) l++;
    if (n == (size_t)-1) { l = wcslen(s); if (l >= dn) l = dn - 1; }   /* _TRUNCATE */
    if (l >= dn) { d[0] = 0; return ERANGE; }
    memcpy(d, s, l * sizeof(wchar_t)); d[l] = 0; return 0;
}
wchar_t* w95_wcstok_s(wchar_t* s, const wchar_t* d, wchar_t** ctx) {
    if (!s) s = *ctx;
    if (!s) return 0;
    while (*s && wcschr(d, *s)) s++;
    if (!*s) { *ctx = s; return 0; }
    wchar_t* a = s;
    while (*s && !wcschr(d, *s)) s++;
    if (*s) *s++ = 0;
    *ctx = s; return a;
}
wchar_t* w95_wcstok(wchar_t* s, const wchar_t* d, wchar_t** ctx) { static wchar_t* eigen; return w95_wcstok_s(s, d, ctx ? ctx : &eigen); }
size_t w95_wcsxfrm(wchar_t* d, const wchar_t* s, size_t n) { size_t l = wcslen(s); if (d && n) { size_t k = l < n - 1 ? l : n - 1; memcpy(d, s, k * 2); d[k] = 0; } return l; }

/* ───── Umgebung und Arbeitsverzeichnis (breit) ───── */
#define WENV_MAX 64
static struct { wchar_t name[64]; wchar_t* wert; } wenv[WENV_MAX];
wchar_t* w95__wgetenv(const wchar_t* n) {
    DWORD l = GetEnvironmentVariableW(n, 0, 0);
    if (!l) return 0;
    int frei = -1, i;
    for (i = 0; i < WENV_MAX; i++) { if (!wenv[i].wert) { if (frei < 0) frei = i; continue; } if (!wci_n(wenv[i].name, n, (size_t)-1)) break; }
    if (i == WENV_MAX) { if (frei < 0) frei = 0; i = frei; }
    wchar_t* b = (wchar_t*)malloc((l + 1) * sizeof(wchar_t)); if (!b) return 0;
    GetEnvironmentVariableW(n, b, l + 1);
    if (wenv[i].wert) free(wenv[i].wert);   /* Zeiger eines frueheren Aufrufs: unter Windows nach _wputenv ebenso ungueltig */
    wcsncpy(wenv[i].name, n, 63); wenv[i].name[63] = 0; wenv[i].wert = b;
    return b;
}
int w95__wgetenv_s(size_t* r, wchar_t* b, size_t n, const wchar_t* name) {
    DWORD l = GetEnvironmentVariableW(name, 0, 0);
    if (!l) { if (r) *r = 0; if (b && n) b[0] = 0; return 0; }
    if (r) *r = l; if (l > n) return ERANGE;
    GetEnvironmentVariableW(name, b, (DWORD)n); return 0;
}
int w95__wputenv_s(const wchar_t* n, const wchar_t* v) { return SetEnvironmentVariableW(n, (v && v[0]) ? v : 0) ? 0 : EINVAL; }
int w95__wputenv(const wchar_t* s) {
    const wchar_t* g = wcschr(s, L'='); if (!g || g == s) return -1;
    wchar_t n[260]; size_t k = (size_t)(g - s); if (k >= 260) return -1;
    memcpy(n, s, k * 2); n[k] = 0;
    return w95__wputenv_s(n, g + 1) ? -1 : 0;
}
wchar_t* w95__wgetcwd(wchar_t* b, int n) {
    DWORD l = GetCurrentDirectoryW(0, 0); if (!l) return 0;
    if (!b) { if (n < (int)l) n = (int)l; b = (wchar_t*)malloc((size_t)n * 2); if (!b) { errno = ENOMEM; return 0; } }
    else if (n < (int)l) { errno = ERANGE; return 0; }
    GetCurrentDirectoryW((DWORD)n, b); return b;
}
wchar_t* w95__wgetdcwd(int d, wchar_t* b, int n) { (void)d; return w95__wgetcwd(b, n); }
int w95__wchdir(const wchar_t* p) { return SetCurrentDirectoryW(p) ? 0 : -1; }
int w95__wmkdir(const wchar_t* p) { return CreateDirectoryW(p, 0) ? 0 : -1; }
int w95__wrmdir(const wchar_t* p) { return RemoveDirectoryW(p) ? 0 : -1; }
int w95__wunlink(const wchar_t* p) { return DeleteFileW(p) ? 0 : -1; }
int w95__wremove(const wchar_t* p) { return DeleteFileW(p) || RemoveDirectoryW(p) ? 0 : -1; }
int w95__wrename(const wchar_t* a, const wchar_t* b) { return MoveFileW(a, b) ? 0 : -1; }
int w95__waccess(const wchar_t* p, int m) { DWORD a = GetFileAttributesW(p); if (a == INVALID_FILE_ATTRIBUTES) { errno = ENOENT; return -1; } if ((m & 2) && (a & FILE_ATTRIBUTE_READONLY)) { errno = EACCES; return -1; } return 0; }
int w95__wchmod(const wchar_t* p, int m) { DWORD a = GetFileAttributesW(p); if (a == INVALID_FILE_ATTRIBUTES) { errno = ENOENT; return -1; } a = (m & 0x80) ? (a & ~FILE_ATTRIBUTE_READONLY) : (a | FILE_ATTRIBUTE_READONLY); return SetFileAttributesW(p, a) ? 0 : -1; }

/* ───── Dateisystem ───── */
static int g_umask;
int w95__umask(int m) { int a = g_umask; g_umask = m & 0777; return a; }
int w95__umask_s(int m, int* alt) { if (alt) *alt = g_umask; g_umask = m & 0777; return 0; }
/* _stat64i32: Groesse 32 Bit, Zeiten 64 Bit (48 Byte) - aus _wstat64 (Kern) umgesetzt */
struct st64i32 { unsigned st_dev; unsigned short st_ino, st_mode; short st_nlink, st_uid, st_gid; unsigned st_rdev; long st_size; long long st_atime_, st_mtime_, st_ctime_; };
static int st_umsetzen(int r, const struct _stat64* a, struct st64i32* b) {
    if (r) return r;
    memset(b, 0, sizeof *b);
    b->st_dev = a->st_dev; b->st_ino = a->st_ino; b->st_mode = a->st_mode; b->st_nlink = a->st_nlink; b->st_rdev = a->st_rdev;
    b->st_size = (long)a->st_size; b->st_atime_ = a->st_atime; b->st_mtime_ = a->st_mtime; b->st_ctime_ = a->st_ctime;
    return 0;
}
/* _wstat64/_stat64 bietet der Kern an (windows_crt.c); ueber GetProcAddress, die Hilfs-DLL hat dafuer keine Importbibliothek */
int w95__wstat64i32(const wchar_t* p, struct st64i32* s) {
    int (*f)(const wchar_t*, struct _stat64*) = (int (*)(const wchar_t*, struct _stat64*))kern_fn("_wstat64");
    struct _stat64 a; if (!f) { errno = ENOSYS; return -1; } return st_umsetzen(f(p, &a), &a, s);
}
int w95__stat64i32(const char* p, struct st64i32* s) {
    int (*f)(const char*, struct _stat64*) = (int (*)(const char*, struct _stat64*))kern_fn("_stat64");
    struct _stat64 a; if (!f) { errno = ENOSYS; return -1; } return st_umsetzen(f(p, &a), &a, s);
}
int w95__locking(int fd, int mode, long n) { (void)fd; (void)mode; (void)n; return 0; }   /* nur ein Prozess je Datei: Sperre gilt als gesetzt */
extern int w95__chsize(int fd, long sz);
int w95__chsize_s(int fd, long long sz) { if (sz < 0 || sz > 0x7FFFFFFF) return EINVAL; return w95__chsize(fd, (long)sz) ? EBADF : 0; }
int w95__heapmin(void) { return 0; }
int w95__resetstkoflw(void) { return 1; }

/* ───── Laufzeit ───── */
int w95__getpid(void) { return (int)GetCurrentProcessId(); }
static unsigned long g_doserrno;
unsigned long* w95___doserrno(void) { return &g_doserrno; }
int w95__get_doserrno(unsigned long* v) { if (v) *v = g_doserrno; return 0; }
int w95__set_doserrno(unsigned long v) { g_doserrno = v; return 0; }
static const char* const fehlertexte[] = {
    "No error", "Operation not permitted", "No such file or directory", "No such process", "Interrupted function call",
    "Input/output error", "No such device or address", "Arg list too long", "Exec format error", "Bad file descriptor",
    "No child processes", "Resource temporarily unavailable", "Not enough space", "Permission denied", "Bad address",
    "Unknown error", "Resource device", "File exists", "Improper link", "No such device", "Not a directory",
    "Is a directory", "Invalid argument", "Too many open files in system", "Too many open files",
    "Inappropriate I/O control operation", "Unknown error", "File too large", "No space left on device", "Invalid seek",
    "Read-only file system", "Too many links", "Broken pipe", "Domain error", "Result too large", "Unknown error",
    "Resource deadlock avoided", "Unknown error", "Filename too long", "No locks available", "Function not implemented",
    "Directory not empty", "Illegal byte sequence", "Unknown error"
};
char** w95___sys_errlist(void) { return (char**)fehlertexte; }
int* w95___sys_nerr(void) { static int n = (int)(sizeof fehlertexte / sizeof fehlertexte[0]); return &n; }
static int g_daylight; static long g_timezone; static long g_dstbias = -3600;
int* w95___daylight(void) { return &g_daylight; }
long* w95___timezone(void) { return &g_timezone; }
long* w95___dstbias(void) { return &g_dstbias; }
int w95__get_timezone(long* s) { if (s) *s = g_timezone; return 0; }
int w95__get_daylight(int* h) { if (h) *h = g_daylight; return 0; }
int w95__get_dstbias(long* s) { if (s) *s = g_dstbias; return 0; }
typedef void (*ipm_t)(const wchar_t*, const wchar_t*, const wchar_t*, unsigned, uintptr_t);
static ipm_t g_ipm_thread;
ipm_t w95__set_thread_local_invalid_parameter_handler(ipm_t h) { ipm_t a = g_ipm_thread; g_ipm_thread = h; return a; }
ipm_t w95__get_thread_local_invalid_parameter_handler(void) { return g_ipm_thread; }
int w95__seh_filter_dll(unsigned long code, void* p) { (void)code; (void)p; return 0; }   /* EXCEPTION_CONTINUE_SEARCH */
int w95__seh_filter_exe(unsigned long code, void* p) { (void)code; (void)p; return 0; }
/* raise: ohne eigene Signalbehandlung beenden wie Windows (SIGABRT 3, sonst Code des Signals) */
int w95_raise(int sig) {
    if (sig == 2 || sig == 21) ExitProcess(0xC000013A);   /* SIGINT/SIGBREAK: wie Strg+C */
    if (sig == 22 || sig == 6) ExitProcess(3);             /* SIGABRT */
    if (sig == 11 || sig == 8 || sig == 4 || sig == 15) ExitProcess((UINT)sig);
    errno = EINVAL; return -1;
}

/* ───── Prozesse ───── */
static wchar_t* befehlszeile(const wchar_t* pfad, const wchar_t* const* argv) {
    size_t n = 1; for (int i = 0; argv && argv[i]; i++) n += wcslen(argv[i]) * 2 + 3;
    if (!argv || !argv[0]) n += wcslen(pfad) + 3;
    wchar_t* c = (wchar_t*)malloc(n * 2); if (!c) return 0;
    size_t k = 0;
    for (int i = 0; argv && argv[i]; i++) {
        const wchar_t* a = argv[i]; int q = !a[0]; for (const wchar_t* z = a; *z; z++) if (*z == L' ' || *z == L'\t' || *z == L'"') q = 1;
        if (i) c[k++] = L' ';
        if (q) c[k++] = L'"';
        for (; *a; a++) { if (*a == L'"') c[k++] = L'\\'; c[k++] = *a; }
        if (q) c[k++] = L'"';
    }
    if (!argv || !argv[0]) { c[k++] = L'"'; for (const wchar_t* a = pfad; *a; a++) c[k++] = *a; c[k++] = L'"'; }
    c[k] = 0; return c;
}
static intptr_t spawn(int mode, const wchar_t* pfad, const wchar_t* const* argv, const wchar_t* const* envp) {
    (void)envp;   /* eigene Umgebung fuer das Kind: nicht umgesetzt, es erbt die des Aufrufers */
    wchar_t* c = befehlszeile(pfad, argv); if (!c) { errno = ENOMEM; return -1; }
    STARTUPINFOW si; PROCESS_INFORMATION pi; memset(&si, 0, sizeof si); si.cb = sizeof si;
    BOOL ok = CreateProcessW(pfad, c, 0, 0, TRUE, 0, 0, 0, &si, &pi);
    free(c);
    if (!ok) { errno = ENOENT; return -1; }
    CloseHandle(pi.hThread);
    if (mode == 0 || mode == 2) {   /* _P_WAIT / _P_OVERLAY (exec) */
        WaitForSingleObject(pi.hProcess, INFINITE);
        DWORD code = 0; GetExitCodeProcess(pi.hProcess, &code); CloseHandle(pi.hProcess);
        if (mode == 2) ExitProcess(code);
        return (intptr_t)code;
    }
    return (intptr_t)pi.hProcess;   /* _P_NOWAIT / _P_DETACH: Prozess-Handle */
}
intptr_t w95__wspawnv(int m, const wchar_t* p, const wchar_t* const* a) { return spawn(m, p, a, 0); }
intptr_t w95__wspawnve(int m, const wchar_t* p, const wchar_t* const* a, const wchar_t* const* e) { return spawn(m, p, a, e); }
intptr_t w95__wspawnvp(int m, const wchar_t* p, const wchar_t* const* a) { return spawn(m, p, a, 0); }
intptr_t w95__wexecv(const wchar_t* p, const wchar_t* const* a) { return spawn(2, p, a, 0); }
intptr_t w95__wexecve(const wchar_t* p, const wchar_t* const* a, const wchar_t* const* e) { return spawn(2, p, a, e); }
intptr_t w95__wexecvp(const wchar_t* p, const wchar_t* const* a) { return spawn(2, p, a, 0); }
/* Es gibt keinen Befehlsinterpreter (cmd.exe) in der Windows-Schicht: ehrlich -1 / ENOENT */
int w95__wsystem(const wchar_t* c) { if (!c) return 0; errno = ENOENT; return -1; }

/* ───── Konsole (breit) ───── */
static int g_zurueck = -1;
wint_t w95__getwch(void) {
    if (g_zurueck >= 0) { wint_t c = (wint_t)g_zurueck; g_zurueck = -1; return c; }
    HANDLE h = GetStdHandle(STD_INPUT_HANDLE); wchar_t c = 0; DWORD n = 0;
    if (!ReadConsoleW(h, &c, 1, &n, 0) || !n) { char b; if (!ReadFile(h, &b, 1, &n, 0) || !n) return WEOF; c = (unsigned char)b; }
    return c;
}
wint_t w95__getwche(void) { wint_t c = w95__getwch(); if (c != WEOF) { wchar_t w = (wchar_t)c; DWORD n; WriteConsoleW(GetStdHandle(STD_OUTPUT_HANDLE), &w, 1, &n, 0); } return c; }
wint_t w95__putwch(wchar_t c) { DWORD n; return WriteConsoleW(GetStdHandle(STD_OUTPUT_HANDLE), &c, 1, &n, 0) ? c : WEOF; }
wint_t w95__ungetwch(wint_t c) { if (g_zurueck >= 0 || c == WEOF) return WEOF; g_zurueck = (int)c; return c; }
int w95__ungetch(int c) { if (g_zurueck >= 0 || c == EOF) return EOF; g_zurueck = c & 0xFF; return c; }

/* ───── _fdopen: Kennung -> Handle (Hilfs-DLL) -> FILE* (Kern) ───── */
extern intptr_t w95__get_osfhandle(int fd);
FILE* w95__fdopen(int fd, const char* mode) {
    intptr_t h = w95__get_osfhandle(fd); if (h == -1) { errno = EBADF; return 0; }
    FILE* (*f)(intptr_t, const char*) = (FILE* (*)(intptr_t, const char*))kern_fn("__w95_fdopen_h");
    if (!f) { errno = ENOSYS; return 0; }
    return f(h, mode);
}
FILE* w95__wfdopen(int fd, const wchar_t* mode) { char m[8]; int i = 0; for (; mode[i] && i < 7; i++) m[i] = (char)mode[i]; m[i] = 0; return w95__fdopen(fd, m); }

/* ───── Ausgabe ───── */
extern int __stdio_common_vsprintf(unsigned long long, char*, size_t, const char*, _locale_t, va_list);
int w95___stdio_common_vsprintf_s(unsigned long long o, char* b, size_t n, const char* f, _locale_t l, va_list a) {
    if (!b || !n || !f) { errno = EINVAL; return -1; }
    int r = __stdio_common_vsprintf(o, b, n, f, l, a);
    if (r < 0 || (size_t)r >= n) { b[0] = 0; errno = ERANGE; return -1; }
    return r;
}

int w95___stdio_common_vsnprintf_s(unsigned long long o, char* b, size_t n, size_t cnt, const char* f, _locale_t l, va_list a) {
    if (!b || !n || !f) { errno = EINVAL; return -1; }
    size_t m = (cnt == (size_t)-1 || cnt + 1 > n) ? n : cnt + 1;   /* _TRUNCATE: auf den Puffer kuerzen */
    int r = __stdio_common_vsprintf(o, b, m, f, l, a);
    if (r < 0 || (size_t)r >= m) { b[m - 1] = 0; return cnt == (size_t)-1 ? -1 : (r < 0 ? -1 : (int)(m - 1)); }
    return r;
}
/* _wsopen_dispatch(path, oflag, shflag, pmode, int* fh, secure): UCRT-Einstieg von _wsopen_s/_wopen */
extern int w95__wopen(const wchar_t* p, int fl, ...);
int w95__wsopen_dispatch(const wchar_t* p, int fl, int sh, int pm, int* fh, int secure) {
    (void)sh; (void)secure; int fd = w95__wopen(p, fl, pm);
    if (fh) *fh = fd;
    return fd < 0 ? (errno ? errno : EINVAL) : 0;
}

/* ───── Pfade (api-ms-win-core-path-l1-1-0) ─────
 * S_OK 0, E_INVALIDARG 0x80070057, STRSAFE_E_INSUFFICIENT_BUFFER 0x8007007A */
#define HR_OK 0
#define HR_ARG ((HRESULT)0x80070057L)
#define HR_PLATZ ((HRESULT)0x8007007AL)
static int trenner(wchar_t c) { return c == L'\\' || c == L'/'; }
/* Laenge der Wurzel: "C:\" 3, "C:" 2, "\" 1, "\\server\share\" ..., "\\?\C:\" 7; 0 = relativ */
static size_t wurzel_laenge(const wchar_t* p) {
    if (!p || !p[0]) return 0;
    if (trenner(p[0]) && trenner(p[1])) {
        if ((p[2] == L'?' || p[2] == L'.') && trenner(p[3])) {
            const wchar_t* q = p + 4;
            if (((q[0] | 32) >= L'a' && (q[0] | 32) <= L'z') && q[1] == L':') return trenner(q[2]) ? 7 : 6;
            if (!wci_n(q, L"UNC\\", 4)) { q += 4; int t = 0; while (*q && t < 2) { if (trenner(*q)) t++; q++; } return (size_t)(q - p); }
            return 4;
        }
        const wchar_t* q = p + 2; int t = 0; while (*q && t < 2) { if (trenner(*q)) t++; q++; } return (size_t)(q - p);
    }
    if (((p[0] | 32) >= L'a' && (p[0] | 32) <= L'z') && p[1] == L':') return trenner(p[2]) ? 3 : 2;
    if (trenner(p[0])) return 1;
    return 0;
}
HRESULT WINAPI w95_PathCchSkipRoot(const wchar_t* p, const wchar_t** ende) {
    if (!p || !ende) return HR_ARG;
    size_t n = wurzel_laenge(p); if (!n) return HR_ARG;
    *ende = p + n; return HR_OK;
}
BOOL WINAPI w95_PathCchIsRoot(const wchar_t* p) { size_t n = wurzel_laenge(p); return n && !p[n]; }
BOOL WINAPI w95_PathIsUNCEx(const wchar_t* p, const wchar_t** server) {
    if (!p || !trenner(p[0]) || !trenner(p[1]) || p[2] == L'?' || p[2] == L'.') return FALSE;
    if (server) *server = p + 2; return TRUE;
}
/* Kanonisch: "." und ".." aufloesen, "/" -> "\" ; Ergebnis in o (Platz n) */
static HRESULT kanonisch(wchar_t* o, size_t n, const wchar_t* p) {
    if (!o || !n) return HR_ARG;
    size_t w = wurzel_laenge(p), k = 0;
    wchar_t* t = (wchar_t*)malloc((wcslen(p) + 2) * 2); if (!t) return HR_ARG;
    for (size_t i = 0; i < w; i++) t[k++] = trenner(p[i]) ? L'\\' : p[i];
    size_t basis = k; const wchar_t* s = p + w;
    while (*s) {
        while (trenner(*s)) s++;
        const wchar_t* a = s; while (*s && !trenner(*s)) s++;
        size_t l = (size_t)(s - a);
        if (!l || (l == 1 && a[0] == L'.')) continue;
        if (l == 2 && a[0] == L'.' && a[1] == L'.') {
            if (k > basis) { if (t[k - 1] == L'\\') k--; while (k > basis && t[k - 1] != L'\\') k--; if (k > basis && t[k - 1] == L'\\') k--; }
            continue;
        }
        if (k > basis && t[k - 1] != L'\\') t[k++] = L'\\';
        memcpy(t + k, a, l * 2); k += l;
    }
    if (trenner(p[wcslen(p) ? wcslen(p) - 1 : 0]) && k > basis && t[k - 1] != L'\\') t[k++] = L'\\';
    if (!k) t[k++] = L'\\';
    t[k] = 0;
    HRESULT r = HR_OK;
    if (k + 1 > n) { o[0] = 0; r = HR_PLATZ; } else memcpy(o, t, (k + 1) * 2);
    free(t); return r;
}
HRESULT WINAPI w95_PathCchCanonicalizeEx(wchar_t* o, size_t n, const wchar_t* p, unsigned long fl) { (void)fl; return p ? kanonisch(o, n, p) : HR_ARG; }
HRESULT WINAPI w95_PathCchCanonicalize(wchar_t* o, size_t n, const wchar_t* p) { return w95_PathCchCanonicalizeEx(o, n, p, 0); }
HRESULT WINAPI w95_PathCchCombineEx(wchar_t* o, size_t n, const wchar_t* a, const wchar_t* b, unsigned long fl) {
    if (!o || !n) return HR_ARG;
    if (!a && !b) { o[0] = 0; return HR_ARG; }
    if (!b || !b[0]) return kanonisch(o, n, a ? a : L"");
    if (!a || !a[0] || wurzel_laenge(b) >= 2) return kanonisch(o, n, b);
    size_t la = wcslen(a), lb = wcslen(b);
    wchar_t* t = (wchar_t*)malloc((la + lb + 3) * 2); if (!t) return HR_ARG;
    if (wurzel_laenge(b) == 1) {   /* "\x": an die Laufwerkswurzel von a haengen */
        size_t w = wurzel_laenge(a); if (w > 2) w = 2;
        memcpy(t, a, w * 2); memcpy(t + w, b, (lb + 1) * 2);
    } else {
        memcpy(t, a, la * 2); size_t k = la;
        if (k && !trenner(t[k - 1])) t[k++] = L'\\';
        memcpy(t + k, b, (lb + 1) * 2);
    }
    HRESULT r = kanonisch(o, n, t); free(t); (void)fl; return r;
}
HRESULT WINAPI w95_PathCchCombine(wchar_t* o, size_t n, const wchar_t* a, const wchar_t* b) { return w95_PathCchCombineEx(o, n, a, b, 0); }
HRESULT WINAPI w95_PathCchAppendEx(wchar_t* p, size_t n, const wchar_t* m, unsigned long fl) {
    if (!p) return HR_ARG;
    wchar_t* t = (wchar_t*)malloc((wcslen(p) + 1) * 2); if (!t) return HR_ARG;
    wcscpy(t, p); HRESULT r = w95_PathCchCombineEx(p, n, t, m, fl); free(t); return r;
}
HRESULT WINAPI w95_PathCchAppend(wchar_t* p, size_t n, const wchar_t* m) { return w95_PathCchAppendEx(p, n, m, 0); }
HRESULT WINAPI w95_PathCchAddBackslashEx(wchar_t* p, size_t n, wchar_t** ende, size_t* rest) {
    size_t l = wcslen(p);
    if (l && trenner(p[l - 1])) { if (ende) *ende = p + l; if (rest) *rest = n - l; return 1; }   /* S_FALSE */
    if (l + 2 > n) return HR_PLATZ;
    p[l] = L'\\'; p[l + 1] = 0; if (ende) *ende = p + l + 1; if (rest) *rest = n - l - 1; return HR_OK;
}
HRESULT WINAPI w95_PathCchAddBackslash(wchar_t* p, size_t n) { return w95_PathCchAddBackslashEx(p, n, 0, 0); }
HRESULT WINAPI w95_PathCchRemoveBackslashEx(wchar_t* p, size_t n, wchar_t** ende, size_t* rest) {
    size_t l = wcslen(p), w = wurzel_laenge(p);
    if (l > w && trenner(p[l - 1])) { p[--l] = 0; if (ende) *ende = p + l; if (rest) *rest = n - l; return HR_OK; }
    if (ende) *ende = p + l; if (rest) *rest = n - l; return 1;
}
HRESULT WINAPI w95_PathCchRemoveBackslash(wchar_t* p, size_t n) { return w95_PathCchRemoveBackslashEx(p, n, 0, 0); }
HRESULT WINAPI w95_PathCchRemoveFileSpec(wchar_t* p, size_t n) {
    (void)n; size_t w = wurzel_laenge(p), l = wcslen(p);
    if (l <= w) return 1;
    while (l > w && !trenner(p[l - 1])) l--;
    while (l > w && trenner(p[l - 1])) l--;
    p[l] = 0; return HR_OK;
}
HRESULT WINAPI w95_PathCchStripToRoot(wchar_t* p, size_t n) { (void)n; size_t w = wurzel_laenge(p); if (!w) return HR_ARG; if (!p[w]) return 1; p[w] = 0; return HR_OK; }
HRESULT WINAPI w95_PathCchFindExtension(const wchar_t* p, size_t n, const wchar_t** ext) {
    (void)n; const wchar_t* e = 0; const wchar_t* s;
    for (s = p; *s; s++) { if (trenner(*s)) e = 0; else if (*s == L'.') e = s; }
    *ext = e ? e : s; return HR_OK;
}
HRESULT WINAPI w95_PathCchRemoveExtension(wchar_t* p, size_t n) { const wchar_t* e; w95_PathCchFindExtension(p, n, &e); if (!*e) return 1; *(wchar_t*)e = 0; return HR_OK; }
HRESULT WINAPI w95_PathAllocCanonicalize(const wchar_t* p, unsigned long fl, wchar_t** out) {
    (void)fl; size_t n = wcslen(p) + 4; wchar_t* o = (wchar_t*)LocalAlloc(LMEM_FIXED, n * 2); if (!o) return (HRESULT)0x8007000EL;
    HRESULT r = kanonisch(o, n, p); if (r) { LocalFree(o); return r; } *out = o; return HR_OK;
}
HRESULT WINAPI w95_PathAllocCombine(const wchar_t* a, const wchar_t* b, unsigned long fl, wchar_t** out) {
    size_t n = (a ? wcslen(a) : 0) + (b ? wcslen(b) : 0) + 4; wchar_t* o = (wchar_t*)LocalAlloc(LMEM_FIXED, n * 2); if (!o) return (HRESULT)0x8007000EL;
    HRESULT r = w95_PathCchCombineEx(o, n, a, b, fl); if (r) { LocalFree(o); return r; } *out = o; return HR_OK;
}

/* ───── kernel32 / advapi32 ───── */
static void ft_setzen(FILETIME* f, unsigned long long v) { if (f) { f->dwLowDateTime = (DWORD)v; f->dwHighDateTime = (DWORD)(v >> 32); } }
static unsigned long long g_start_ft;
BOOL WINAPI w95_GetProcessTimes(HANDLE h, FILETIME* c, FILETIME* e, FILETIME* k, FILETIME* u) {
    (void)h;
    FILETIME jetzt; GetSystemTimeAsFileTime(&jetzt);
    unsigned long long j = ((unsigned long long)jetzt.dwHighDateTime << 32) | jetzt.dwLowDateTime;
    unsigned long long lauf = (unsigned long long)GetTickCount64() * 10000ULL;
    if (!g_start_ft) g_start_ft = j - lauf;
    ft_setzen(c, g_start_ft); ft_setzen(e, 0); ft_setzen(k, 0);
    ft_setzen(u, lauf);   /* Naeherung: Rechenzeit = Laufzeit seit dem Systemstart; eine Zeitmessung je Prozess gibt es nicht */
    return TRUE;
}
BOOL WINAPI w95_GetThreadTimes(HANDLE h, FILETIME* c, FILETIME* e, FILETIME* k, FILETIME* u) { return w95_GetProcessTimes(h, c, e, k, u); }
BOOL WINAPI w95_GetSystemTimeAdjustment(DWORD* adj, DWORD* inc, BOOL* aus) { if (adj) *adj = 100000; if (inc) *inc = 100000; if (aus) *aus = TRUE; return TRUE; }   /* 10-ms-Takt */
/* CancelIo/CancelIoEx: im Kern (windows_proc.c) - ausstehende Pipe-Vorgaenge werden dort abgebrochen */
BOOL WINAPI w95_CancelSynchronousIo(HANDLE h) { (void)h; SetLastError(ERROR_NOT_FOUND); return FALSE; }
DWORD WINAPI w95_GetLogicalDrives(void) { return 1u << 2; }
BOOL WINAPI w95_GetVolumePathNameW(const wchar_t* p, wchar_t* o, DWORD n) {   /* Wurzel des Laufwerks ("D:\\") */
    if (n < 4) { SetLastError(ERROR_FILENAME_EXCED_RANGE); return FALSE; }
    wchar_t b = L'C'; if (p && p[0] && p[1] == L':') b = p[0];
    else if (p && p[0] == L'\\' && p[1] == L'\\' && (p[2] == L'?' || p[2] == L'.') && p[3] == L'\\' && p[4] && p[5] == L':') b = p[4];
    if (b >= L'a' && b <= L'z') b = (wchar_t)(b - 32);
    o[0] = b; o[1] = L':'; o[2] = L'\\'; o[3] = 0; return TRUE;
}
BOOL WINAPI w95_NeedCurrentDirectoryForExePathW(const wchar_t* n) { (void)n; return TRUE; }
BOOL WINAPI w95_NeedCurrentDirectoryForExePathA(const char* n) { (void)n; return TRUE; }
BOOL WINAPI w95_GetUserNameW(wchar_t* b, DWORD* n) {
    char a[128]; DWORD k = sizeof a;
    if (!GetUserNameA(a, &k)) return FALSE;
    DWORD l = (DWORD)strlen(a) + 1;
    if (!b || *n < l) { *n = l; SetLastError(ERROR_INSUFFICIENT_BUFFER); return FALSE; }
    for (DWORD i = 0; i < l; i++) b[i] = (unsigned char)a[i];
    *n = l; return TRUE;
}
BOOL WINAPI w95_CreateSymbolicLinkW(const wchar_t* a, const wchar_t* b, DWORD f) { (void)a; (void)b; (void)f; SetLastError(ERROR_NOT_SUPPORTED); return FALSE; }   /* FAT32 kennt keine Links */
BOOL WINAPI w95_CreateSymbolicLinkA(const char* a, const char* b, DWORD f) { (void)a; (void)b; (void)f; SetLastError(ERROR_NOT_SUPPORTED); return FALSE; }
BOOL WINAPI w95_CreateHardLinkW(const wchar_t* a, const wchar_t* b, void* s) { (void)a; (void)b; (void)s; SetLastError(ERROR_NOT_SUPPORTED); return FALSE; }
BOOL WINAPI w95_CreateHardLinkA(const char* a, const char* b, void* s) { (void)a; (void)b; (void)s; SetLastError(ERROR_NOT_SUPPORTED); return FALSE; }
HRESULT WINAPI w95_CopyFile2(const wchar_t* a, const wchar_t* b, void* par) {
    DWORD fl = par ? ((DWORD*)par)[1] : 0;   /* COPYFILE2_EXTENDED_PARAMETERS.dwCopyFlags; COPY_FILE_FAIL_IF_EXISTS = 1 */
    if (CopyFileW(a, b, (fl & 1) ? TRUE : FALSE)) return 0;
    return (HRESULT)(0x80070000UL | (GetLastError() & 0xFFFF));
}
HANDLE WINAPI w95_OpenFileMappingW(DWORD acc, BOOL inh, const wchar_t* n) { (void)acc; (void)inh; (void)n; SetLastError(ERROR_FILE_NOT_FOUND); return 0; }   /* benannte Abbildungen gibt es nicht */
HANDLE WINAPI w95_OpenFileMappingA(DWORD acc, BOOL inh, const char* n) { (void)acc; (void)inh; (void)n; SetLastError(ERROR_FILE_NOT_FOUND); return 0; }
HANDLE WINAPI w95_FindFirstVolumeW(wchar_t* n, DWORD l) { (void)n; (void)l; SetLastError(ERROR_NO_MORE_FILES); return INVALID_HANDLE_VALUE; }
BOOL WINAPI w95_FindNextVolumeW(HANDLE h, wchar_t* n, DWORD l) { (void)h; (void)n; (void)l; SetLastError(ERROR_NO_MORE_FILES); return FALSE; }
BOOL WINAPI w95_FindVolumeClose(HANDLE h) { (void)h; return TRUE; }
BOOL WINAPI w95_GetVolumePathNamesForVolumeNameW(const wchar_t* v, wchar_t* o, DWORD n, DWORD* r) { (void)v; (void)o; (void)n; if (r) *r = 0; SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
BOOL WINAPI w95_GetNamedPipeHandleStateW(HANDLE h, DWORD* st, DWORD* inst, DWORD* mc, DWORD* ct, wchar_t* user, DWORD nu) {
    (void)h; (void)mc; (void)ct; (void)user; (void)nu;
    if (st) *st = 0; if (inst) *inst = 1; return TRUE;   /* Byte-Modus, blockierend, eine Instanz */
}
DWORD WINAPI w95_PssCaptureSnapshot(HANDLE p, DWORD f, DWORD c, void** s) { (void)p; (void)f; (void)c; if (s) *s = 0; return ERROR_NOT_SUPPORTED; }
DWORD WINAPI w95_PssFreeSnapshot(HANDLE p, void* s) { (void)p; (void)s; return ERROR_SUCCESS; }
DWORD WINAPI w95_PssQuerySnapshot(void* s, DWORD c, void* b, DWORD n) { (void)s; (void)c; (void)b; (void)n; return ERROR_NOT_SUPPORTED; }
BOOL WINAPI w95_SetWaitableTimerEx(HANDLE t, const LARGE_INTEGER* due, LONG per, PTIMERAPCROUTINE f, void* a, void* ctx, ULONG tol) {
    (void)ctx; (void)tol; return SetWaitableTimer(t, due, per, f, a, FALSE);
}
BOOL WINAPI w95_LookupPrivilegeValueA(const char* s, const char* n, LUID* l) { (void)s; (void)n; (void)l; SetLastError(ERROR_NO_SUCH_PRIVILEGE); return FALSE; }
BOOL WINAPI w95_LookupPrivilegeValueW(const wchar_t* s, const wchar_t* n, LUID* l) { (void)s; (void)n; (void)l; SetLastError(ERROR_NO_SUCH_PRIVILEGE); return FALSE; }
/* Win95OS kennt keine Zugriffslisten: aus jeder SDDL-Zeichenkette wird eine selbstbezogene Beschreibung ohne DACL
 * (= voller Zugriff, wie kompat2.c sd_leer). Vorher: ERROR_NOT_SUPPORTED -> crashpad (Electron) brach den Start ab. */
BOOL WINAPI w95_ConvertStringSecurityDescriptorToSecurityDescriptorW(const wchar_t* s, DWORD r, void** sd, ULONG* n) {
    (void)r; if (sd) *sd = 0; if (n) *n = 0;
    if (!s || !sd) { SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
    BYTE* d = LocalAlloc(LMEM_ZEROINIT, 20); if (!d) { SetLastError(ERROR_NOT_ENOUGH_MEMORY); return FALSE; }
    d[0] = 1; *(WORD*)(d + 2) = 0x8000;   /* SECURITY_DESCRIPTOR_REVISION, SE_SELF_RELATIVE */
    *sd = d; if (n) *n = 20; return TRUE;
}
LONG WINAPI w95_RegCreateKeyW(HKEY h, const wchar_t* s, HKEY* r) { return RegCreateKeyExW(h, s, 0, 0, 0, KEY_ALL_ACCESS, 0, r, 0); }
LONG WINAPI w95_RegCreateKeyA(HKEY h, const char* s, HKEY* r) { return RegCreateKeyExA(h, s, 0, 0, 0, KEY_ALL_ACCESS, 0, r, 0); }
LONG WINAPI w95_RegDeleteKeyExW(HKEY h, const wchar_t* s, REGSAM sam, DWORD res) { (void)sam; (void)res; return RegDeleteKeyW(h, s); }
LONG WINAPI w95_RegConnectRegistryW(const wchar_t* m, HKEY h, HKEY* r) { if (m && m[0]) return ERROR_BAD_NETPATH; *r = h; return ERROR_SUCCESS; }   /* nur der eigene Rechner */
LONG WINAPI w95_RegLoadKeyW(HKEY h, const wchar_t* s, const wchar_t* f) { (void)h; (void)s; (void)f; return ERROR_NOT_SUPPORTED; }
LONG WINAPI w95_RegSaveKeyW(HKEY h, const wchar_t* f, void* sa) { (void)h; (void)f; (void)sa; return ERROR_NOT_SUPPORTED; }

/* ───── Bevorzugte UI-Sprachen (MUI) ─────
 * Liste aus der eingestellten Sprache (GetUserDefaultLCID): Deutsch -> "de-DE", sonst "en-US", jeweils mit "en-US" als Ersatz.
 * Der Claude-Installer (Go) bricht ohne GetUserPreferredUILanguages mit "procedure could not be found" ab. */
static int ui_sprachen(wchar_t* b, ULONG n_max, ULONG* anzahl) {
    LCID l = GetUserDefaultLCID();
    const wchar_t* liste = (PRIMARYLANGID(LANGIDFROMLCID(l)) == LANG_GERMAN) ? L"de-DE\0en-US\0" : L"en-US\0";
    ULONG len = 0; ULONG k = 0; while (liste[len]) { while (liste[len]) len++; len++; k++; } len++;   /* doppelt nullterminiert */
    if (anzahl) *anzahl = k;
    if (b) { if (n_max < len) return -(int)len; memcpy(b, liste, len * sizeof(wchar_t)); }
    return (int)len;
}
static BOOL ui_liste(DWORD fl, ULONG* anz, wchar_t* b, ULONG* n) {
    (void)fl; if (!n) { SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
    int r = ui_sprachen(b, b ? *n : 0, anz);
    if (r < 0) { *n = (ULONG)-r; SetLastError(ERROR_INSUFFICIENT_BUFFER); return FALSE; }
    *n = (ULONG)r; return TRUE;
}
BOOL WINAPI w95_GetUserPreferredUILanguages(DWORD fl, ULONG* anz, wchar_t* b, ULONG* n) { return ui_liste(fl, anz, b, n); }
BOOL WINAPI w95_GetSystemPreferredUILanguages(DWORD fl, ULONG* anz, wchar_t* b, ULONG* n) { return ui_liste(fl, anz, b, n); }
BOOL WINAPI w95_GetThreadPreferredUILanguages(DWORD fl, ULONG* anz, wchar_t* b, ULONG* n) { return ui_liste(fl, anz, b, n); }
BOOL WINAPI w95_GetProcessPreferredUILanguages(DWORD fl, ULONG* anz, wchar_t* b, ULONG* n) { return ui_liste(fl, anz, b, n); }
BOOL WINAPI w95_SetThreadPreferredUILanguages(DWORD fl, const wchar_t* s, ULONG* anz) { (void)fl; (void)s; if (anz) *anz = 1; return TRUE; }
BOOL WINAPI w95_SetProcessPreferredUILanguages(DWORD fl, const wchar_t* s, ULONG* anz) { (void)fl; (void)s; if (anz) *anz = 1; return TRUE; }
LANGID WINAPI w95_GetUserDefaultUILanguage(void) { return LANGIDFROMLCID(GetUserDefaultLCID()); }
LANGID WINAPI w95_GetSystemDefaultUILanguage(void) { return LANGIDFROMLCID(GetUserDefaultLCID()); }

/* ───── Zugriffs-Token (advapi32) ─────
 * Win95OS kennt keine Windows-Rechteverwaltung. Gemeldet wird ehrlich ein gewoehnlicher, nicht erhoehter Benutzer mit fester SID
 * S-1-5-21-0-0-0-1000, mittlere Integritaetsstufe. Unbekannte Abfragen: ERROR_INVALID_PARAMETER. */
static const BYTE sid_benutzer[] = { 1, 5, 0,0,0,0,0,5, 21,0,0,0, 0,0,0,0, 0,0,0,0, 0,0,0,0, 0xE8,3,0,0 };   /* S-1-5-21-0-0-0-1000 */
static const BYTE sid_mittel[] = { 1, 1, 0,0,0,0,0,16, 0,0x20,0,0 };                                           /* S-1-16-8192 */
static BOOL tok_kopie(void* b, DWORD n, DWORD* r, const void* q, DWORD l) { if (r) *r = l; if (!b || n < l) { SetLastError(ERROR_INSUFFICIENT_BUFFER); return FALSE; } memcpy(b, q, l); return TRUE; }
static BOOL tokinfo_(HANDLE t, int cls, void* b, DWORD n, DWORD* r);
BOOL WINAPI w95_GetTokenInformation(HANDLE t, int cls, void* b, DWORD n, DWORD* r) {
    return tokinfo_(t, cls, b, n, r);
}
static BOOL tokinfo_(HANDLE t, int cls, void* b, DWORD n, DWORD* r) {
    (void)t; BYTE z[64]; memset(z, 0, sizeof z);
    switch (cls) {
    case 1: case 4: { /* TokenUser / TokenOwner: SID_AND_ATTRIBUTES bzw. Zeiger + SID dahinter */
        DWORD kopf = cls == 1 ? (DWORD)(2 * sizeof(void*)) : (DWORD)sizeof(void*); DWORD l = kopf + sizeof sid_benutzer;
        if (r) *r = l; if (!b || n < l) { SetLastError(ERROR_INSUFFICIENT_BUFFER); return FALSE; }
        memset(b, 0, kopf); memcpy((BYTE*)b + kopf, sid_benutzer, sizeof sid_benutzer); *(void**)b = (BYTE*)b + kopf; return TRUE; }
    case 2: { /* TokenGroups: Jeder (S-1-1-0) und Benutzer (S-1-5-32-545) */
        static const BYTE sid_jeder[] = { 1, 1, 0,0,0,0,0,1, 0,0,0,0 };
        static const BYTE sid_users[] = { 1, 2, 0,0,0,0,0,5, 32,0,0,0, 0x21,2,0,0 };
        DWORD ps = (DWORD)sizeof(void*); DWORD kopf = ps * 2 > 8 ? 8 : 8; DWORD eint = ps + ps; DWORD l = kopf + 2 * eint + sizeof sid_jeder + sizeof sid_users;
        if (r) *r = l; if (!b || n < l) { SetLastError(ERROR_INSUFFICIENT_BUFFER); return FALSE; }
        BYTE* p = (BYTE*)b; memset(p, 0, l); *(DWORD*)p = 2;
        BYTE* e0 = p + (ps == 8 ? 8 : 4); BYTE* s0 = e0 + 2 * eint; if (ps == 4) { eint = 8; s0 = e0 + 16; l = 4 + 16 + (DWORD)(sizeof sid_jeder + sizeof sid_users); }
        memcpy(s0, sid_jeder, sizeof sid_jeder); memcpy(s0 + sizeof sid_jeder, sid_users, sizeof sid_users);
        *(void**)e0 = s0; *(DWORD*)(e0 + ps) = 7; *(void**)(e0 + eint) = s0 + sizeof sid_jeder; *(DWORD*)(e0 + eint + ps) = 7; return TRUE; }
    case 3: *(DWORD*)z = 0; return tok_kopie(b, n, r, z, 4);   /* TokenPrivileges: keine */
    case 5: { /* TokenPrimaryGroup: Zeiger + SID (S-1-5-21-0-0-0-513) */
        static const BYTE sid_gruppe[] = { 1, 5, 0,0,0,0,0,5, 21,0,0,0, 0,0,0,0, 0,0,0,0, 0,0,0,0, 1,2,0,0 };
        DWORD kopf = (DWORD)sizeof(void*); DWORD l = kopf + sizeof sid_gruppe;
        if (r) *r = l; if (!b || n < l) { SetLastError(ERROR_INSUFFICIENT_BUFFER); return FALSE; }
        memset(b, 0, kopf); memcpy((BYTE*)b + kopf, sid_gruppe, sizeof sid_gruppe); *(void**)b = (BYTE*)b + kopf; return TRUE; }
    case 9: *(DWORD*)z = 0; return tok_kopie(b, n, r, z, 4);   /* TokenImpersonationLevel */
    case 17: return tok_kopie(b, n, r, z, 4);                    /* TokenSandBoxInert */
    case 27: *(DWORD*)z = 1; return tok_kopie(b, n, r, z, 4);    /* TokenMandatoryPolicy: NO_WRITE_UP */
    case 32: return tok_kopie(b, n, r, z, 4);                    /* TokenAppContainerNumber */
    case 25: { /* TokenIntegrityLevel: TOKEN_MANDATORY_LABEL */
        DWORD kopf = (DWORD)(2 * sizeof(void*)); DWORD l = kopf + sizeof sid_mittel;
        if (r) *r = l; if (!b || n < l) { SetLastError(ERROR_INSUFFICIENT_BUFFER); return FALSE; }
        memset(b, 0, kopf); memcpy((BYTE*)b + kopf, sid_mittel, sizeof sid_mittel); *(void**)b = (BYTE*)b + kopf; ((DWORD*)b)[sizeof(void*) / 4] = 0x20; return TRUE; }
    case 18: *(DWORD*)z = 1; return tok_kopie(b, n, r, z, 4);   /* TokenElevationType: Default */
    case 20: return tok_kopie(b, n, r, z, 4);                    /* TokenElevation: nicht erhoeht */
    case 12: return tok_kopie(b, n, r, z, 4);                    /* TokenSessionId 0 */
    case 29: return tok_kopie(b, n, r, z, 4);                    /* TokenUIAccess */
    case 8: *(DWORD*)z = 1; return tok_kopie(b, n, r, z, 4);     /* TokenType: Primary */
    case 21: return tok_kopie(b, n, r, z, 4);                    /* TokenHasRestrictions */
    case 26: return tok_kopie(b, n, r, z, 4);                    /* TokenVirtualizationAllowed */
    case 24: return tok_kopie(b, n, r, z, 4);                    /* TokenVirtualizationEnabled */
    case 28: return tok_kopie(b, n, r, z, 4);                    /* TokenIsAppContainer */
    default: SetLastError(ERROR_INVALID_PARAMETER); return FALSE;
    }
}
BOOL WINAPI w95_IsWow64Process2(HANDLE h, USHORT* proc, USHORT* nativ) {
    (void)h; BOOL wow = FALSE;
#ifdef __i386__
    wow = TRUE;
#endif
    if (proc) *proc = wow ? 0x014C : 0; if (nativ) *nativ = 0x8664; return TRUE;   /* Rechner: x64 */
}
BOOL WINAPI w95_IsWow64Process(HANDLE h, BOOL* w) { (void)h;
#ifdef __i386__
    if (w) *w = TRUE;
#else
    if (w) *w = FALSE;
#endif
    return TRUE; }
DWORD WINAPI w95_GetLengthSid(void* s) { BYTE* p = (BYTE*)s; return p ? 8u + 4u * p[1] : 0; }
BOOL WINAPI w95_IsValidSid(void* s) { BYTE* p = (BYTE*)s; return p && p[0] == 1 && p[1] <= 15; }
BOOL WINAPI w95_ConvertSidToStringSidW(void* s, wchar_t** out) {
    BYTE* p = (BYTE*)s; if (!p || !out) { SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
    wchar_t t[160]; int k = 0; unsigned long long auth = 0; for (int i = 2; i < 8; i++) auth = (auth << 8) | p[i];
    k += swprintf(t + k, 160 - k, L"S-%u-%llu", p[0], auth);
    for (int i = 0; i < p[1] && k < 140; i++) k += swprintf(t + k, 160 - k, L"-%lu", (unsigned long)*(DWORD*)(p + 8 + 4 * i));
    wchar_t* o = (wchar_t*)LocalAlloc(LMEM_FIXED, (size_t)(k + 1) * 2); if (!o) return FALSE; memcpy(o, t, (size_t)(k + 1) * 2); *out = o; return TRUE;
}

/* ───── Dienste (advapi32) ─────
 * Win95OS hat keine Windows-Dienste. Der Dienst-Manager laesst sich oeffnen (Programme fragen damit nach Diensten), jeder einzelne
 * Dienst gilt als nicht vorhanden (ERROR_SERVICE_DOES_NOT_EXIST); Anlegen/Starten melden ERROR_NOT_SUPPORTED. */
#define SCM_HANDLE ((SC_HANDLE)(intptr_t)0x5C30)
SC_HANDLE WINAPI w95_OpenSCManagerW(const wchar_t* m, const wchar_t* d, DWORD a) { (void)d; (void)a; if (m && m[0]) { SetLastError(ERROR_BAD_NETPATH); return 0; } return SCM_HANDLE; }
SC_HANDLE WINAPI w95_OpenSCManagerA(const char* m, const char* d, DWORD a) { (void)d; (void)a; if (m && m[0]) { SetLastError(ERROR_BAD_NETPATH); return 0; } return SCM_HANDLE; }
SC_HANDLE WINAPI w95_OpenServiceW(SC_HANDLE s, const wchar_t* n, DWORD a) { (void)s; (void)n; (void)a; SetLastError(1060); return 0; }
SC_HANDLE WINAPI w95_OpenServiceA(SC_HANDLE s, const char* n, DWORD a) { (void)s; (void)n; (void)a; SetLastError(1060); return 0; }
BOOL WINAPI w95_CloseServiceHandle(SC_HANDLE h) { (void)h; return TRUE; }
SC_HANDLE WINAPI w95_CreateServiceW(SC_HANDLE s, const wchar_t* n, const wchar_t* d, DWORD a, DWORD t, DWORD st, DWORD e, const wchar_t* p, const wchar_t* g, DWORD* tag, const wchar_t* dep, const wchar_t* u, const wchar_t* pw) {
    (void)s; (void)n; (void)d; (void)a; (void)t; (void)st; (void)e; (void)p; (void)g; (void)tag; (void)dep; (void)u; (void)pw; SetLastError(ERROR_NOT_SUPPORTED); return 0; }
BOOL WINAPI w95_StartServiceW(SC_HANDLE h, DWORD n, const wchar_t** a) { (void)h; (void)n; (void)a; SetLastError(ERROR_INVALID_HANDLE); return FALSE; }
BOOL WINAPI w95_QueryServiceStatus(SC_HANDLE h, void* st) { (void)h; (void)st; SetLastError(ERROR_INVALID_HANDLE); return FALSE; }
BOOL WINAPI w95_QueryServiceStatusEx(SC_HANDLE h, int lvl, BYTE* b, DWORD n, DWORD* r) { (void)h; (void)lvl; (void)b; (void)n; if (r) *r = 0; SetLastError(ERROR_INVALID_HANDLE); return FALSE; }
BOOL WINAPI w95_QueryServiceConfigW(SC_HANDLE h, void* c, DWORD n, DWORD* r) { (void)h; (void)c; (void)n; if (r) *r = 0; SetLastError(ERROR_INVALID_HANDLE); return FALSE; }
BOOL WINAPI w95_ControlService(SC_HANDLE h, DWORD c, void* st) { (void)h; (void)c; (void)st; SetLastError(ERROR_INVALID_HANDLE); return FALSE; }
BOOL WINAPI w95_DeleteService(SC_HANDLE h) { (void)h; SetLastError(ERROR_INVALID_HANDLE); return FALSE; }
BOOL WINAPI w95_EnumServicesStatusExW(SC_HANDLE s, int lvl, DWORD t, DWORD st, BYTE* b, DWORD n, DWORD* need, DWORD* ret, DWORD* res, const wchar_t* g) {
    (void)s; (void)lvl; (void)t; (void)st; (void)b; (void)n; (void)g; if (need) *need = 0; if (ret) *ret = 0; if (res) *res = 0; return TRUE; }
BOOL WINAPI w95_StartServiceCtrlDispatcherW(const void* t) { (void)t; SetLastError(1063); return FALSE; }   /* ERROR_FAILED_SERVICE_CONTROLLER_CONNECT: nicht als Dienst gestartet */

/* ───── WinHTTP: nur die Proxy-Abfragen ─────
 * Programme mit eigenem HTTP (Go, Rust ...) fragen hier nur die Proxy-Einstellung ab. Win95OS hat keine: "direkt verbinden". */
typedef struct { BOOL fAutoDetect; wchar_t* lpszAutoConfigUrl; wchar_t* lpszProxy; wchar_t* lpszProxyBypass; } w95_ieproxy;
BOOL WINAPI w95_WinHttpGetIEProxyConfigForCurrentUser(w95_ieproxy* c) { if (!c) { SetLastError(ERROR_INVALID_PARAMETER); return FALSE; } memset(c, 0, sizeof *c); return TRUE; }
BOOL WINAPI w95_WinHttpGetProxyForUrl(void* s, const wchar_t* u, void* o, void* i) { (void)s; (void)u; (void)o; (void)i; SetLastError(12180); return FALSE; }   /* ERROR_WINHTTP_AUTODETECTION_FAILED */
BOOL WINAPI w95_WinHttpDetectAutoProxyConfigUrl(DWORD f, wchar_t** u) { (void)f; if (u) *u = 0; SetLastError(12180); return FALSE; }
BOOL WINAPI w95_WinHttpGetDefaultProxyConfiguration(void* p) { if (p) memset(p, 0, 3 * sizeof(void*)); if (p) *(DWORD*)p = 1; return TRUE; }   /* WINHTTP_ACCESS_TYPE_NO_PROXY */
void* WINAPI w95_WinHttpOpen(const wchar_t* a, DWORD t, const wchar_t* p, const wchar_t* b, DWORD f) { (void)a; (void)t; (void)p; (void)b; (void)f; return (void*)(intptr_t)0x7710; }   /* Sitzung fuer die Proxy-Abfrage */
BOOL WINAPI w95_WinHttpCloseHandle(void* h) { (void)h; return TRUE; }

/* ───── DPI (immer 96, 100 %) ───── */
UINT WINAPI w95_GetDpiForSystem(void) { return 96; }
UINT WINAPI w95_GetDpiForWindow(HWND h) { (void)h; return 96; }
int WINAPI w95_GetSystemMetricsForDpi(int i, UINT dpi) { (void)dpi; return GetSystemMetrics(i); }
BOOL WINAPI w95_SystemParametersInfoForDpi(UINT a, UINT b, void* c, UINT d, UINT dpi) { (void)dpi; return SystemParametersInfoW(a, b, c, d); }
BOOL WINAPI w95_AdjustWindowRectExForDpi(RECT* r, DWORD s, BOOL m, DWORD e, UINT dpi) { (void)dpi; return AdjustWindowRectEx(r, s, m, e); }

/* ───── IP-Hilfsfunktionen: Adapterliste ─────
 * Win95OS gibt (noch) keine Adapterliste heraus: leere Liste mit Erfolg. Go behandelt das als "keine Schnittstellen". */
/* Eine Schleifen-Schnittstelle (127.0.0.1): genuegt libuv/Node (os.networkInterfaces) und Programmen, die nur eine Adapterliste brauchen.
 * Aufbau IP_ADAPTER_ADDRESSES_LH (x64): 0 Length, 4 IfIndex, 8 Next, 16 AdapterName, 24 FirstUnicast, 72 FriendlyName, 64 Description, 88 PhysicalAddressLength, 92 Flags, 96 Mtu, 100 IfType, 104 OperStatus */
ULONG WINAPI w95_GetAdaptersAddresses(ULONG fam, ULONG fl, void* r, void* a, ULONG* len) {
    (void)fl; (void)r; const ULONG ADA = 448, UNI = 64, SA = 16, NAMEA = 8, WN = 40;
    ULONG need = ADA + UNI + SA + NAMEA + WN * 2;
    if (fam != 0 && fam != 2) { if (len) *len = 0; return 232; }   /* ERROR_NO_DATA: keine IPv6-Adapter */
    if (!len) return 87;
    if (!a || *len < need) { *len = need; return 111; }   /* ERROR_BUFFER_OVERFLOW */
    unsigned char* b = (unsigned char*)a; memset(b, 0, need);
    unsigned char* uni = b + ADA; unsigned char* sa = uni + UNI; char* nm = (char*)(sa + SA); wchar_t* wn = (wchar_t*)(nm + NAMEA);
    *(ULONG*)(b + 0) = ADA; *(ULONG*)(b + 4) = 1;
    memcpy(nm, "{loop0}", 8); const char* fn = "Loopback Pseudo-Interface 1"; for (int i = 0; fn[i]; i++) wn[i] = (wchar_t)fn[i];
    *(char**)(b + 16) = nm; *(void**)(b + 24) = uni; *(wchar_t**)(b + 64) = wn; *(wchar_t**)(b + 72) = wn;
    *(ULONG*)(b + 92) = 0x10; *(ULONG*)(b + 96) = 1500; *(ULONG*)(b + 100) = 24; *(ULONG*)(b + 104) = 1; *(ULONG*)(b + 216) = 75;   /* Flags: DHCP aus; IF_TYPE_SOFTWARE_LOOPBACK; IfOperStatusUp */
    *(ULONG*)(uni + 0) = UNI; *(void**)(uni + 16) = sa; *(int*)(uni + 24) = SA; *(ULONG*)(uni + 32) = 1; *(ULONG*)(uni + 36) = 1; *(ULONG*)(uni + 40) = 4; *(unsigned char*)(uni + 56) = 8;
    *(unsigned short*)(sa + 0) = 2; sa[4] = 127; sa[7] = 1;   /* AF_INET 127.0.0.1 */
    *len = need; return 0;
}
ULONG WINAPI w95_GetAdaptersInfo(void* a, ULONG* len) { (void)a; if (len) *len = 0; return 232; }
UINT WINAPI w95_GetSystemWindowsDirectoryW(wchar_t* b, UINT n) { return GetWindowsDirectoryW(b, n); }
UINT WINAPI w95_GetSystemWindowsDirectoryA(char* b, UINT n) { return GetWindowsDirectoryA(b, n); }

/* ───── Aktivierungskontexte (Manifeste) ─────
 * Programme aktivieren damit meist die Common Controls 6; die eingebauten Steuerelemente gelten ohnehin. Ein Kontext
 * wird angelegt und gezaehlt, bewirkt aber nichts. */
HANDLE WINAPI w95_CreateActCtxW(const void* a) { (void)a; return (HANDLE)(intptr_t)0x7720; }
HANDLE WINAPI w95_CreateActCtxA(const void* a) { (void)a; return (HANDLE)(intptr_t)0x7720; }
BOOL WINAPI w95_ActivateActCtx(HANDLE h, ULONG_PTR* c) { (void)h; if (c) *c = 1; return TRUE; }
BOOL WINAPI w95_DeactivateActCtx(DWORD f, ULONG_PTR c) { (void)f; (void)c; return TRUE; }
void WINAPI w95_ReleaseActCtx(HANDLE h) { (void)h; }
void WINAPI w95_AddRefActCtx(HANDLE h) { (void)h; }
BOOL WINAPI w95_GetCurrentActCtx(HANDLE* h) { if (h) *h = 0; return TRUE; }
BOOL WINAPI w95_ZombifyActCtx(HANDLE h) { (void)h; return TRUE; }
BOOL WINAPI w95_FindActCtxSectionStringW(DWORD f, const GUID* g, ULONG id, const wchar_t* s, void* r) { (void)f; (void)g; (void)id; (void)s; (void)r; SetLastError(ERROR_SXS_KEY_NOT_FOUND); return FALSE; }
BOOL WINAPI w95_QueryActCtxW(DWORD f, HANDLE h, void* sub, ULONG cls, void* buf, SIZE_T n, SIZE_T* need) { (void)f; (void)h; (void)sub; (void)cls; (void)buf; (void)n; if (need) *need = 0; SetLastError(ERROR_NOT_SUPPORTED); return FALSE; }

/* ───── Toolhelp-Momentaufnahme ─────
 * Eine Prozessliste des Systems gibt Win95OS Windows-Programmen noch nicht heraus: die Aufnahme enthaelt nur den
 * eigenen Prozess (und sein Hauptmodul). Programme, die pruefen "laeuft X schon?", bekommen damit die richtige Antwort,
 * solange X nicht gleichzeitig laeuft. */
#include <tlhelp32.h>
#define TH_MAGIC ((HANDLE)(intptr_t)0x7730)
static int th_proz_pos, th_mod_pos;
HANDLE WINAPI w95_CreateToolhelp32Snapshot(DWORD fl, DWORD pid) { (void)fl; (void)pid; th_proz_pos = th_mod_pos = 0; return TH_MAGIC; }
static BOOL th_proz(HANDLE h, PROCESSENTRY32W* e, int erst) {
    if (h != TH_MAGIC || !e || e->dwSize < sizeof *e) { SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
    if (erst) th_proz_pos = 0;
    if (th_proz_pos++ > 0) { SetLastError(ERROR_NO_MORE_FILES); return FALSE; }
    DWORD gr = e->dwSize; memset(e, 0, gr); e->dwSize = gr;
    e->cntUsage = 0; e->th32ProcessID = GetCurrentProcessId(); e->cntThreads = 1; e->pcPriClassBase = 8;
    wchar_t p[MAX_PATH]; DWORD n = GetModuleFileNameW(0, p, MAX_PATH); const wchar_t* b = p;
    for (DWORD i = 0; i < n; i++) if (p[i] == L'\\' || p[i] == L'/') b = p + i + 1;
    wcsncpy(e->szExeFile, b, MAX_PATH - 1);
    return TRUE;
}
BOOL WINAPI w95_Process32FirstW(HANDLE h, PROCESSENTRY32W* e) { return th_proz(h, e, 1); }
BOOL WINAPI w95_Process32NextW(HANDLE h, PROCESSENTRY32W* e) { return th_proz(h, e, 0); }
static BOOL th_proz_a(HANDLE h, PROCESSENTRY32* e, int erst) {
    if (!e || e->dwSize < sizeof *e) { SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
    PROCESSENTRY32W w; w.dwSize = sizeof w; if (!th_proz(h, &w, erst)) return FALSE;
    DWORD gr = e->dwSize; memset(e, 0, gr); e->dwSize = gr;
    e->th32ProcessID = w.th32ProcessID; e->cntThreads = w.cntThreads; e->pcPriClassBase = w.pcPriClassBase;
    WideCharToMultiByte(CP_ACP, 0, w.szExeFile, -1, e->szExeFile, MAX_PATH, 0, 0);
    return TRUE;
}
BOOL WINAPI w95_Process32First(HANDLE h, PROCESSENTRY32* e) { return th_proz_a(h, e, 1); }
BOOL WINAPI w95_Process32Next(HANDLE h, PROCESSENTRY32* e) { return th_proz_a(h, e, 0); }
static BOOL th_mod(HANDLE h, MODULEENTRY32W* e, int erst) {
    if (h != TH_MAGIC || !e || e->dwSize < sizeof *e) { SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
    if (erst) th_mod_pos = 0;
    if (th_mod_pos++ > 0) { SetLastError(ERROR_NO_MORE_FILES); return FALSE; }
    DWORD gr = e->dwSize; memset(e, 0, gr); e->dwSize = gr;
    HMODULE m = GetModuleHandleW(0);
    e->th32ModuleID = 1; e->th32ProcessID = GetCurrentProcessId(); e->GlblcntUsage = e->ProccntUsage = 1;
    e->modBaseAddr = (BYTE*)m; e->hModule = m;
    IMAGE_DOS_HEADER* d = (IMAGE_DOS_HEADER*)m; IMAGE_NT_HEADERS* nt = (IMAGE_NT_HEADERS*)((BYTE*)m + d->e_lfanew); e->modBaseSize = nt->OptionalHeader.SizeOfImage;
    GetModuleFileNameW(0, e->szExePath, MAX_PATH);
    const wchar_t* b = e->szExePath; for (const wchar_t* q = e->szExePath; *q; q++) if (*q == L'\\' || *q == L'/') b = q + 1;
    wcsncpy(e->szModule, b, MAX_MODULE_NAME32);
    return TRUE;
}
BOOL WINAPI w95_Module32FirstW(HANDLE h, MODULEENTRY32W* e) { return th_mod(h, e, 1); }
BOOL WINAPI w95_Module32NextW(HANDLE h, MODULEENTRY32W* e) { return th_mod(h, e, 0); }
BOOL WINAPI w95_Thread32First(HANDLE h, THREADENTRY32* e) { (void)h; (void)e; SetLastError(ERROR_NO_MORE_FILES); return FALSE; }
BOOL WINAPI w95_Thread32Next(HANDLE h, THREADENTRY32* e) { (void)h; (void)e; SetLastError(ERROR_NO_MORE_FILES); return FALSE; }

/* ───── WinRT-Grundfunktionen (combase) ─────
 * Win95OS hat keine Windows-Runtime-Klassen (z. B. Windows.Management.Deployment.PackageManager fuer MSIX). Die
 * Initialisierung gelingt, das Anlegen einer Klasse meldet ehrlich "Klasse nicht registriert" - das Programm kann dann
 * seinen Fehlerweg gehen statt abzustuerzen. HSTRING sind echte Zeichenketten. */
/* Layout wie HSTRING_HEADER von Windows (C++/WinRT liest flags/length/ptr direkt aus dem Zeiger): flags (1 = Verweis), length, zwei
 * Fuellfelder (das erste dient hier als Kennung heap-eigener Zeichenketten), ptr; die Zeichen folgen bei heap-eigenen Zeichenketten. */
typedef struct { UINT32 flags, len, magic, pad; const wchar_t* ptr; wchar_t s[1]; } w95_hstr;
HRESULT WINAPI w95_RoInitialize(int typ) { (void)typ; return S_OK; }
void WINAPI w95_RoUninitialize(void) { }
#ifndef _WIN64   /* x64: winrt.c (PackageManager, Uri) */
HRESULT WINAPI w95_RoActivateInstance(void* cls, void** obj) { (void)cls; if (obj) *obj = 0; return (HRESULT)0x80040154; }   /* REGDB_E_CLASSNOTREG */
HRESULT WINAPI w95_RoGetActivationFactory(void* cls, const GUID* iid, void** f) { (void)cls; (void)iid; if (f) *f = 0; return (HRESULT)0x80040154; }
#endif
HRESULT WINAPI w95_WindowsCreateString(const wchar_t* s, UINT32 n, void** h) {
    if (!h) return E_INVALIDARG; *h = 0; if (!n) return S_OK; if (!s) return E_POINTER;
    w95_hstr* x = HeapAlloc(GetProcessHeap(), 0, sizeof *x + n * sizeof(wchar_t)); if (!x) return E_OUTOFMEMORY;
    x->flags = 0; x->pad = 0; x->magic = 0x48535452; x->len = n; memcpy(x->s, s, n * sizeof(wchar_t)); x->s[n] = 0; x->ptr = x->s; *h = x; return S_OK;
}
HRESULT WINAPI w95_WindowsDeleteString(void* h) { w95_hstr* x = h; if (x && x->magic == 0x48535452 && !(x->flags & 1)) { x->magic = 0; HeapFree(GetProcessHeap(), 0, x); } return S_OK; }
const wchar_t* WINAPI w95_WindowsGetStringRawBuffer(void* h, UINT32* n) { w95_hstr* x = h; if (n) *n = x ? x->len : 0; return x ? x->ptr : L""; }
UINT32 WINAPI w95_WindowsGetStringLen(void* h) { w95_hstr* x = h; return x ? x->len : 0; }
/* fuer kompat4.c */
void* w95_hstr_neu_roh(UINT32 n) { w95_hstr* x = HeapAlloc(GetProcessHeap(), 0, sizeof *x + n * sizeof(wchar_t)); if (x) { x->flags = 0; x->pad = 0; x->magic = 0x48535452; x->len = n; x->ptr = x->s; x->s[n] = 0; } return x; }

/* ───── Paketidentitaet (appmodel) ─────
 * Win95OS-Prozesse laufen nie als Paket. PackageFamilyNameFromId rechnet wie Windows: Name + "_" + Herausgeber-ID
 * (13 Zeichen Base32 aus den ersten 8 Byte von SHA-256 ueber den Herausgeber in UTF-16LE). */
static void w95_sha256(const BYTE* d, size_t n, BYTE out[32]) {
    static const UINT32 K[64] = {
        0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,
        0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
        0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,
        0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
        0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,
        0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2 };
    UINT32 h[8] = { 0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19 };
    #define RR(x, k) (((x) >> (k)) | ((x) << (32 - (k))))
    size_t gesamt = ((n + 9 + 63) / 64) * 64;
    for (size_t blk = 0; blk < gesamt; blk += 64) {
        BYTE b[64];
        for (int i = 0; i < 64; i++) {
            size_t p = blk + (size_t)i;
            b[i] = p < n ? d[p] : p == n ? 0x80 : 0;
            if (p >= gesamt - 8) b[i] = (BYTE)(((unsigned long long)n * 8) >> (8 * (gesamt - 1 - p)));
        }
        UINT32 w[64];
        for (int i = 0; i < 16; i++) w[i] = (UINT32)b[4 * i] << 24 | (UINT32)b[4 * i + 1] << 16 | (UINT32)b[4 * i + 2] << 8 | b[4 * i + 3];
        for (int i = 16; i < 64; i++) { UINT32 s0 = RR(w[i - 15], 7) ^ RR(w[i - 15], 18) ^ (w[i - 15] >> 3), s1 = RR(w[i - 2], 17) ^ RR(w[i - 2], 19) ^ (w[i - 2] >> 10); w[i] = w[i - 16] + s0 + w[i - 7] + s1; }
        UINT32 a = h[0], bb = h[1], c = h[2], dd = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
        for (int i = 0; i < 64; i++) {
            UINT32 t1 = hh + (RR(e, 6) ^ RR(e, 11) ^ RR(e, 25)) + ((e & f) ^ (~e & g)) + K[i] + w[i];
            UINT32 t2 = (RR(a, 2) ^ RR(a, 13) ^ RR(a, 22)) + ((a & bb) ^ (a & c) ^ (bb & c));
            hh = g; g = f; f = e; e = dd + t1; dd = c; c = bb; bb = a; a = t1 + t2;
        }
        h[0] += a; h[1] += bb; h[2] += c; h[3] += dd; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
    }
    #undef RR
    for (int i = 0; i < 8; i++) { out[4 * i] = (BYTE)(h[i] >> 24); out[4 * i + 1] = (BYTE)(h[i] >> 16); out[4 * i + 2] = (BYTE)(h[i] >> 8); out[4 * i + 3] = (BYTE)h[i]; }
}
typedef struct { UINT32 reserved, arch; UINT64 version; wchar_t* name; wchar_t* publisher; wchar_t* resourceId; wchar_t* publisherId; } w95_package_id;
int hilfs_herausgeber_id(const wchar_t* pub, wchar_t out[14]) {   /* auch winrt.c */
    size_t n = wcslen(pub); BYTE* u = HeapAlloc(GetProcessHeap(), 0, n * 2 + 1); if (!u) return 0;
    for (size_t i = 0; i < n; i++) { u[2 * i] = (BYTE)pub[i]; u[2 * i + 1] = (BYTE)(pub[i] >> 8); }
    BYTE hsh[32]; w95_sha256(u, n * 2, hsh); HeapFree(GetProcessHeap(), 0, u);
    unsigned long long v = 0; for (int i = 0; i < 8; i++) v = v << 8 | hsh[i];
    static const char a[] = "0123456789abcdefghjkmnpqrstvwxyz";
    for (int i = 0; i < 13; i++) { int sh = 64 - 5 * (i + 1); out[i] = (wchar_t)a[(sh >= 0 ? (v >> sh) : (v << -sh)) & 31]; }
    out[13] = 0; return 1;
}
LONG WINAPI w95_PackageFamilyNameFromId(const w95_package_id* id, UINT32* len, wchar_t* out) {
    if (!id || !len || !id->name || !id->publisher) return ERROR_INVALID_PARAMETER;
    wchar_t pid[14]; if (!hilfs_herausgeber_id(id->publisher, pid)) return ERROR_OUTOFMEMORY;
    UINT32 need = (UINT32)wcslen(id->name) + 1 + 13 + 1;
    if (!out || *len < need) { *len = need; return ERROR_INSUFFICIENT_BUFFER; }
    wcscpy(out, id->name); wcscat(out, L"_"); wcscat(out, pid); *len = need; return ERROR_SUCCESS;
}
#define APPMODEL_ERROR_NO_PACKAGE_ 15700
LONG WINAPI w95_GetCurrentPackageFullName(UINT32* n, wchar_t* s) { (void)s; if (n) *n = 0; return APPMODEL_ERROR_NO_PACKAGE_; }
LONG WINAPI w95_GetCurrentPackageFamilyName(UINT32* n, wchar_t* s) { (void)s; if (n) *n = 0; return APPMODEL_ERROR_NO_PACKAGE_; }
LONG WINAPI w95_GetCurrentPackageId(UINT32* n, BYTE* b) { (void)b; if (n) *n = 0; return APPMODEL_ERROR_NO_PACKAGE_; }
LONG WINAPI w95_GetCurrentApplicationUserModelId(UINT32* n, wchar_t* s) { (void)s; if (n) *n = 0; return APPMODEL_ERROR_NO_PACKAGE_; }
LONG WINAPI w95_GetPackageFamilyName(HANDLE p, UINT32* n, wchar_t* s) { (void)p; (void)s; if (n) *n = 0; return APPMODEL_ERROR_NO_PACKAGE_; }
LONG WINAPI w95_GetPackageFullName(HANDLE p, UINT32* n, wchar_t* s) { (void)p; (void)s; if (n) *n = 0; return APPMODEL_ERROR_NO_PACKAGE_; }
#ifndef _WIN64   /* x64: winrt.c (installierte MSIX-Pakete) */
LONG WINAPI w95_GetPackagesByPackageFamily(const wchar_t* f, UINT32* n, wchar_t** names, UINT32* bl, wchar_t* buf) { (void)f; (void)names; (void)buf; if (n) *n = 0; if (bl) *bl = 0; return ERROR_SUCCESS; }   /* keine Pakete installiert */
#endif

/* ───── Paletten ─────
 * Win95OS zeichnet in Echtfarben (GetDeviceCaps RASTERCAPS ohne RC_PALETTE); jede Palette liefert die 20 festen
 * Systemfarben der Standardpalette (Tk fragt sie beim Start ab). */
static const BYTE w95_syspal[20][3] = {
    {0,0,0},{128,0,0},{0,128,0},{128,128,0},{0,0,128},{128,0,128},{0,128,128},{192,192,192},{192,220,192},{166,202,240},
    {255,251,240},{160,160,164},{128,128,128},{255,0,0},{0,255,0},{255,255,0},{0,0,255},{255,0,255},{0,255,255},{255,255,255} };
UINT WINAPI w95_GetPaletteEntries(HPALETTE p, UINT start, UINT n, PALETTEENTRY* e) {
    (void)p; if (!e) return 20; UINT k = 0;
    for (; k < n && start + k < 20; k++) { e[k].peRed = w95_syspal[start + k][0]; e[k].peGreen = w95_syspal[start + k][1]; e[k].peBlue = w95_syspal[start + k][2]; e[k].peFlags = 0; }
    return k;
}
UINT WINAPI w95_GetSystemPaletteEntries(HDC dc, UINT start, UINT n, PALETTEENTRY* e) { (void)dc; return w95_GetPaletteEntries(0, start, n, e); }
UINT WINAPI w95_GetNearestPaletteIndex(HPALETTE p, COLORREF c) {
    (void)p; UINT best = 0; long bd = 0x7FFFFFFF;
    for (UINT i = 0; i < 20; i++) { long dr = (long)GetRValue(c) - w95_syspal[i][0], dg = (long)GetGValue(c) - w95_syspal[i][1], db = (long)GetBValue(c) - w95_syspal[i][2]; long d = dr * dr + dg * dg + db * db; if (d < bd) { bd = d; best = i; } }
    return best;
}
UINT WINAPI w95_SetPaletteEntries(HPALETTE p, UINT s, UINT n, const PALETTEENTRY* e) { (void)p; (void)s; (void)e; return n; }
BOOL WINAPI w95_ResizePalette(HPALETTE p, UINT n) { (void)p; (void)n; return TRUE; }
BOOL WINAPI w95_AnimatePalette(HPALETTE p, UINT s, UINT n, const PALETTEENTRY* e) { (void)p; (void)s; (void)n; (void)e; return TRUE; }
UINT WINAPI w95_GetSystemPaletteUse(HDC dc) { (void)dc; return 1; }   /* SYSPAL_STATIC */
UINT WINAPI w95_SetSystemPaletteUse(HDC dc, UINT u) { (void)dc; (void)u; return 1; }

/* ───── Tastatur: virtuelle Tasten <-> Scancodes (PC-Satz 1) und Zeichen ─────
 * Tk, SDL u. a. fragen die Zuordnung beim Start ab. Zeichen nach der Grundbelegung (Buchstaben, Ziffern, Leer-/Steuerzeichen). */
static const struct { BYTE vk, sc; } w95_vksc[] = {
    {VK_ESCAPE,0x01},{'1',0x02},{'2',0x03},{'3',0x04},{'4',0x05},{'5',0x06},{'6',0x07},{'7',0x08},{'8',0x09},{'9',0x0A},{'0',0x0B},
    {VK_OEM_MINUS,0x0C},{VK_OEM_PLUS,0x0D},{VK_BACK,0x0E},{VK_TAB,0x0F},{'Q',0x10},{'W',0x11},{'E',0x12},{'R',0x13},{'T',0x14},
    {'Y',0x15},{'U',0x16},{'I',0x17},{'O',0x18},{'P',0x19},{VK_OEM_4,0x1A},{VK_OEM_6,0x1B},{VK_RETURN,0x1C},{VK_CONTROL,0x1D},
    {'A',0x1E},{'S',0x1F},{'D',0x20},{'F',0x21},{'G',0x22},{'H',0x23},{'J',0x24},{'K',0x25},{'L',0x26},{VK_OEM_1,0x27},
    {VK_OEM_7,0x28},{VK_OEM_3,0x29},{VK_SHIFT,0x2A},{VK_OEM_5,0x2B},{'Z',0x2C},{'X',0x2D},{'C',0x2E},{'V',0x2F},{'B',0x30},
    {'N',0x31},{'M',0x32},{VK_OEM_COMMA,0x33},{VK_OEM_PERIOD,0x34},{VK_OEM_2,0x35},{VK_RSHIFT,0x36},{VK_MULTIPLY,0x37},
    {VK_MENU,0x38},{VK_SPACE,0x39},{VK_CAPITAL,0x3A},{VK_F1,0x3B},{VK_F2,0x3C},{VK_F3,0x3D},{VK_F4,0x3E},{VK_F5,0x3F},
    {VK_F6,0x40},{VK_F7,0x41},{VK_F8,0x42},{VK_F9,0x43},{VK_F10,0x44},{VK_NUMLOCK,0x45},{VK_SCROLL,0x46},{VK_HOME,0x47},
    {VK_UP,0x48},{VK_PRIOR,0x49},{VK_SUBTRACT,0x4A},{VK_LEFT,0x4B},{VK_CLEAR,0x4C},{VK_RIGHT,0x4D},{VK_ADD,0x4E},{VK_END,0x4F},
    {VK_DOWN,0x50},{VK_NEXT,0x51},{VK_INSERT,0x52},{VK_DELETE,0x53},{VK_OEM_102,0x56},{VK_F11,0x57},{VK_F12,0x58},
    {VK_LSHIFT,0x2A},{VK_LCONTROL,0x1D},{VK_RCONTROL,0x1D},{VK_LMENU,0x38},{VK_RMENU,0x38} };
static int w95_vk_zeichen(UINT vk, int shift) {
    if (vk >= 'A' && vk <= 'Z') return shift ? (int)vk : (int)vk + 32;
    if (vk >= '0' && vk <= '9') { static const char s[] = "=!\"\xA7$%&/()"; return shift ? (BYTE)s[vk - '0'] : (int)vk; }   /* deutsche Belegung */
    switch (vk) {
    case VK_SPACE: return ' '; case VK_RETURN: return 13; case VK_BACK: return 8; case VK_TAB: return 9; case VK_ESCAPE: return 27;
    case VK_OEM_COMMA: return shift ? ';' : ','; case VK_OEM_PERIOD: return shift ? ':' : '.'; case VK_OEM_MINUS: return shift ? '_' : '-';
    case VK_OEM_PLUS: return shift ? '*' : '+'; case VK_MULTIPLY: return '*'; case VK_ADD: return '+'; case VK_SUBTRACT: return '-';
    case VK_DIVIDE: return '/'; case VK_DECIMAL: return ',';
    }
    if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) return '0' + (int)(vk - VK_NUMPAD0);
    return 0;
}
UINT WINAPI w95_MapVirtualKeyW(UINT code, UINT typ) {
    int n = (int)(sizeof w95_vksc / sizeof w95_vksc[0]);
    switch (typ) {
    case 0: case 4: for (int i = 0; i < n; i++) if (w95_vksc[i].vk == code) return w95_vksc[i].sc; return 0;     /* MAPVK_VK_TO_VSC(_EX) */
    case 1: case 3: for (int i = 0; i < n; i++) if (w95_vksc[i].sc == (code & 0xFF)) return w95_vksc[i].vk; return 0;   /* MAPVK_VSC_TO_VK(_EX) */
    case 2: { int c = w95_vk_zeichen(code, 0); return c >= 'a' && c <= 'z' ? (UINT)(c - 32) : (UINT)c; }        /* MAPVK_VK_TO_CHAR */
    }
    return 0;
}
UINT WINAPI w95_MapVirtualKeyA(UINT c, UINT t) { return w95_MapVirtualKeyW(c, t); }
UINT WINAPI w95_MapVirtualKeyExW(UINT c, UINT t, HKL k) { (void)k; return w95_MapVirtualKeyW(c, t); }
UINT WINAPI w95_MapVirtualKeyExA(UINT c, UINT t, HKL k) { (void)k; return w95_MapVirtualKeyW(c, t); }
int WINAPI w95_ToUnicodeEx(UINT vk, UINT sc, const BYTE* ks, wchar_t* o, int n, UINT f, HKL k) {
    (void)sc; (void)f; (void)k; if (!o || n < 1) return 0;
    int sh = ks && ((ks[VK_SHIFT] & 0x80) || (ks[VK_CAPITAL] & 1 && vk >= 'A' && vk <= 'Z'));
    if (ks && (ks[VK_CONTROL] & 0x80) && vk >= 'A' && vk <= 'Z') { o[0] = (wchar_t)(vk - 'A' + 1); return 1; }
    int c = w95_vk_zeichen(vk, sh); if (!c) return 0; o[0] = (wchar_t)c; if (n > 1) o[1] = 0; return 1;
}
int WINAPI w95_ToUnicode(UINT vk, UINT sc, const BYTE* ks, wchar_t* o, int n, UINT f) { return w95_ToUnicodeEx(vk, sc, ks, o, n, f, 0); }
SHORT WINAPI w95_VkKeyScanW(wchar_t ch) {
    for (UINT vk = 1; vk < 256; vk++) { if (w95_vk_zeichen(vk, 0) == ch) return (SHORT)vk; if (w95_vk_zeichen(vk, 1) == ch) return (SHORT)(0x100 | vk); }
    return -1;
}
SHORT WINAPI w95_VkKeyScanA(char ch) { return w95_VkKeyScanW((wchar_t)(BYTE)ch); }
SHORT WINAPI w95_VkKeyScanExW(wchar_t ch, HKL k) { (void)k; return w95_VkKeyScanW(ch); }
int WINAPI w95_GetKeyNameTextW(LONG lp, wchar_t* b, int n) {
    UINT vk = w95_MapVirtualKeyW((lp >> 16) & 0xFF, 1); if (!b || n < 2) return 0;
    int c = w95_vk_zeichen(vk, 1); if (c > ' ') { b[0] = (wchar_t)c; b[1] = 0; return 1; }
    const wchar_t* t = vk == VK_SPACE ? L"Leer" : vk == VK_RETURN ? L"Eingabe" : vk == VK_ESCAPE ? L"Esc" : vk == VK_SHIFT ? L"Umschalt" : vk == VK_CONTROL ? L"Strg" : vk == VK_MENU ? L"Alt" : L"";
    int l = (int)wcslen(t); if (l >= n) l = n - 1; memcpy(b, t, (size_t)l * 2); b[l] = 0; return l;
}

/* ───── Weitere USER32-Funktionen fuer Tk ───── */
ULONG_PTR WINAPI w95_SetClassLongPtrW(HWND h, int i, LONG_PTR v) { (void)h; (void)i; (void)v; return 0; }   /* wie SetClassLongW: Klassendaten bleiben */
ULONG_PTR WINAPI w95_SetClassLongPtrA(HWND h, int i, LONG_PTR v) { (void)h; (void)i; (void)v; return 0; }
int WINAPI w95_ScrollWindowEx(HWND h, int dx, int dy, const RECT* r, const RECT* c, HRGN rg, RECT* u, UINT f) {
    (void)dx; (void)dy; (void)r; (void)c; (void)rg; (void)f;   /* kein Verschieben der Pixel: alles neu zeichnen lassen */
    if (u) GetClientRect(h, u); InvalidateRect(h, 0, TRUE); return 2;   /* SIMPLEREGION */
}
UINT WINAPI w95_SendInput(UINT n, void* in, int gr) { (void)n; (void)in; (void)gr; SetLastError(ERROR_NOT_SUPPORTED); return 0; }   /* keine kuenstlichen Eingaben */
typedef struct { UINT cbSize; DWORD dwTime; } w95_lii;
BOOL WINAPI w95_GetLastInputInfo(w95_lii* p) { if (!p) return FALSE; p->dwTime = GetTickCount(); return TRUE; }
HWND WINAPI w95_GetClipboardOwner(void) { return 0; }
HCURSOR WINAPI w95_LoadCursorFromFileW(const wchar_t* f) { (void)f; return LoadCursorW(0, (LPCWSTR)IDC_ARROW); }
HCURSOR WINAPI w95_LoadCursorFromFileA(const char* f) { (void)f; return LoadCursorW(0, (LPCWSTR)IDC_ARROW); }

/* ───── Weitere GDI32-Funktionen (Tk) ─────
 * Pfade: Linien, die zwischen BeginPath und EndPath gezeichnet werden, erscheinen sofort (keine echte Pfadaufzeichnung);
 * StrokePath/FillPath haben dann nichts mehr zu tun. Arc/Chord/Pie werden aus Geradenstuecken gezeichnet. */
BOOL WINAPI w95_BeginPath(HDC d) { (void)d; return TRUE; }
BOOL WINAPI w95_EndPath(HDC d) { (void)d; return TRUE; }
BOOL WINAPI w95_CloseFigure(HDC d) { (void)d; return TRUE; }
BOOL WINAPI w95_AbortPath(HDC d) { (void)d; return TRUE; }
BOOL WINAPI w95_StrokePath(HDC d) { (void)d; return TRUE; }
BOOL WINAPI w95_FillPath(HDC d) { (void)d; return TRUE; }
BOOL WINAPI w95_StrokeAndFillPath(HDC d) { (void)d; return TRUE; }
static int w95_bogen(int l, int t, int r, int b, int xs, int ys, int xe, int ye, POINT* p, int max) {
    double cx = (l + r) / 2.0, cy = (t + b) / 2.0, rx = (r - l) / 2.0, ry = (b - t) / 2.0;
    double a0 = atan2(-(ys - cy) * rx, (xs - cx) * ry), a1 = atan2(-(ye - cy) * rx, (xe - cx) * ry);
    if (a1 <= a0) a1 += 2 * 3.14159265358979;   /* gegen den Uhrzeigersinn wie unter Windows */
    int n = max - 1; for (int i = 0; i <= n; i++) { double a = a0 + (a1 - a0) * i / n; p[i].x = (LONG)(cx + rx * cos(a)); p[i].y = (LONG)(cy - ry * sin(a)); }
    return max;
}
BOOL WINAPI w95_Arc(HDC d, int l, int t, int r, int b, int xs, int ys, int xe, int ye) { POINT p[48]; int n = w95_bogen(l, t, r, b, xs, ys, xe, ye, p, 48); return Polyline(d, p, n); }
BOOL WINAPI w95_ArcTo(HDC d, int l, int t, int r, int b, int xs, int ys, int xe, int ye) { POINT p[48]; int n = w95_bogen(l, t, r, b, xs, ys, xe, ye, p, 48); BOOL ok = Polyline(d, p, n); MoveToEx(d, p[n - 1].x, p[n - 1].y, 0); return ok; }
BOOL WINAPI w95_Chord(HDC d, int l, int t, int r, int b, int xs, int ys, int xe, int ye) { POINT p[48]; int n = w95_bogen(l, t, r, b, xs, ys, xe, ye, p, 48); return Polygon(d, p, n); }
BOOL WINAPI w95_Pie(HDC d, int l, int t, int r, int b, int xs, int ys, int xe, int ye) { POINT p[49]; int n = w95_bogen(l, t, r, b, xs, ys, xe, ye, p, 48); p[n].x = (l + r) / 2; p[n].y = (t + b) / 2; return Polygon(d, p, n + 1); }
int WINAPI w95_GetTextFaceW(HDC d, int n, wchar_t* b) {
    LOGFONTW lf; memset(&lf, 0, sizeof lf); HGDIOBJ f = GetCurrentObject(d, OBJ_FONT);
    if (!f || !GetObjectW(f, sizeof lf, &lf) || !lf.lfFaceName[0]) wcscpy(lf.lfFaceName, L"System");
    int l = (int)wcslen(lf.lfFaceName); if (!b) return l + 1; if (n <= 0) return 0; if (l >= n) l = n - 1;
    memcpy(b, lf.lfFaceName, (size_t)l * 2); b[l] = 0; return l;
}
int WINAPI w95_GetTextFaceA(HDC d, int n, char* b) { wchar_t t[LF_FACESIZE]; int l = w95_GetTextFaceW(d, LF_FACESIZE, t); if (!b) return l + 1; return WideCharToMultiByte(CP_ACP, 0, t, -1, b, n, 0, 0) - 1; }
int WINAPI w95_GetTextCharset(HDC d) { (void)d; return ANSI_CHARSET; }
int WINAPI w95_GetTextCharsetInfo(HDC d, void* s, DWORD f) { (void)d; (void)f; if (s) memset(s, 0, 24); return ANSI_CHARSET; }
BOOL WINAPI w95_TranslateCharsetInfo(DWORD* src, CHARSETINFO* cs, DWORD fl) {
    if (!cs) return FALSE; memset(cs, 0, sizeof *cs);
    UINT wert = (UINT)(ULONG_PTR)src; int ansi = (fl == TCI_SRCCODEPAGE && wert == 1252) || (fl == TCI_SRCCHARSET && wert == ANSI_CHARSET);
    if (!ansi) return FALSE;   /* nur Windows-1252 */
    cs->ciCharset = ANSI_CHARSET; cs->ciACP = 1252; cs->fs.fsCsb[0] = 1; return TRUE;
}
BOOL WINAPI w95_GetCharWidthA(HDC d, UINT a, UINT b, int* w) { return GetCharWidth32A(d, a, b, w); }
DWORD WINAPI w95_GetFontData(HDC d, DWORD t, DWORD o, void* b, DWORD n) { (void)d; (void)t; (void)o; (void)b; (void)n; return GDI_ERROR; }   /* Bitmapschrift: keine TrueType-Tabellen */
BOOL WINAPI w95_UpdateColors(HDC d) { (void)d; return TRUE; }
struct w95_eff { FONTENUMPROCW p; LPARAM l; };
int WINAPI w95_EnumFontFamiliesW(HDC d, const wchar_t* fam, FONTENUMPROCW p, LPARAM l) {
    LOGFONTW lf; memset(&lf, 0, sizeof lf); lf.lfCharSet = DEFAULT_CHARSET; if (fam) { wcsncpy(lf.lfFaceName, fam, LF_FACESIZE - 1); }
    return EnumFontFamiliesExW(d, &lf, p, l, 0);
}

/* ───── Sonstiges fuer Tk ───── */
DWORD WINAPI w95_WaitForInputIdle(HANDLE p, DWORD ms) { (void)p; (void)ms; return 0; }   /* Programme gelten sofort als bereit */
BOOL WINAPI w95_GetProfilesDirectoryW(wchar_t* b, DWORD* n) {
    static const wchar_t d[] = L"C:\\BENUTZER"; DWORD need = (DWORD)(sizeof d / 2);
    if (!n) { SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
    if (!b || *n < need) { *n = need; SetLastError(ERROR_INSUFFICIENT_BUFFER); return FALSE; }
    memcpy(b, d, sizeof d); *n = need; return TRUE;
}
BOOL WINAPI w95_EqualSid(PSID a, PSID b) { if (!a || !b) return FALSE; DWORD la = GetLengthSid(a), lb = GetLengthSid(b); return la == lb && !memcmp(a, b, la); }
BOOL WINAPI w95_GetFileSecurityW(const wchar_t* f, DWORD i, void* sd, DWORD n, DWORD* need) { (void)f; (void)i; (void)sd; (void)n; if (need) *need = 0; SetLastError(ERROR_NOT_SUPPORTED); return FALSE; }   /* FAT32: keine Zugriffsrechte */
BOOL WINAPI w95_GetSecurityDescriptorOwner(void* sd, PSID* o, BOOL* d) { (void)sd; if (o) *o = 0; if (d) *d = FALSE; SetLastError(ERROR_NOT_SUPPORTED); return FALSE; }
BOOL WINAPI w95_ChooseFontW(void* c) { (void)c; return FALSE; }   /* Schriftauswahl-Dialog fehlt: wie "Abbrechen" (CommDlgExtendedError 0) */
BOOL WINAPI w95_ChooseFontA(void* c) { (void)c; return FALSE; }

/* ───── Gleitkomma-Umwandlung (der Kern rechnet ohne FPU; hier aus libmingwex) ───── */
double WINAPIV w95_strtod(const char* s, char** e) { return strtod(s, e); }
float WINAPIV w95_strtof(const char* s, char** e) { return strtof(s, e); }
long double WINAPIV w95_strtold(const char* s, char** e) { return (long double)strtod(s, e); }
double WINAPIV w95__strtod_l(const char* s, char** e, void* l) { (void)l; return strtod(s, e); }
float WINAPIV w95__strtof_l(const char* s, char** e, void* l) { (void)l; return strtof(s, e); }
double WINAPIV w95__atof_l(const char* s, void* l) { (void)l; return strtod(s, 0); }
double w95_wcstod(const wchar_t* s, wchar_t** e);
float WINAPIV w95_wcstof(const wchar_t* s, wchar_t** e) { return (float)w95_wcstod(s, e); }

/* ───── Weitere Funktionen fuer Steam (gemeldet als "nicht unterstuetzt") ───── */
DWORD WINAPI w95_ExpandEnvironmentStringsA(const char* s, char* d, DWORD n) {
    if (!s) { SetLastError(ERROR_INVALID_PARAMETER); return 0; }
    wchar_t ws[4096], wd[8192]; MultiByteToWideChar(CP_ACP, 0, s, -1, ws, 4096); ws[4095] = 0;
    DWORD l = ExpandEnvironmentStringsW(ws, wd, 8192); if (!l || l > 8192) return l;
    int need = WideCharToMultiByte(CP_ACP, 0, wd, -1, 0, 0, 0, 0);
    if (d && n >= (DWORD)need) WideCharToMultiByte(CP_ACP, 0, wd, -1, d, (int)n, 0, 0);
    return (DWORD)need;
}
HRESULT WINAPI w95_CoInitializeEx(void* r, DWORD fl) { (void)r; (void)fl; return S_OK; }
DWORD WINAPI w95_WTSGetActiveConsoleSessionId(void) { return 1; }   /* wie ProcessIdToSessionId */
LONG WINAPI w95_RegQueryInfoKeyA(HKEY h, char* cls, DWORD* cl, DWORD* res, DWORD* ns, DWORD* msk, DWORD* mcl, DWORD* nv, DWORD* mvn, DWORD* mvd, DWORD* sd, FILETIME* ft) {
    wchar_t wc[256]; DWORD wcl = 256;
    LONG r = RegQueryInfoKeyW(h, cls ? wc : 0, cls ? &wcl : 0, res, ns, msk, mcl, nv, mvn, mvd, sd, ft);
    if (r == ERROR_SUCCESS && cls && cl) { int k = WideCharToMultiByte(CP_ACP, 0, wc, (int)wcl, cls, (int)*cl, 0, 0); if (k < (int)*cl) cls[k] = 0; *cl = (DWORD)k; }
    return r;
}
/* SHDeleteKey: Schluessel samt Unterschluesseln loeschen */
LONG WINAPI w95_SHDeleteKeyW(HKEY h, const wchar_t* sub) {
    HKEY k; LONG r = RegOpenKeyExW(h, sub, 0, KEY_ALL_ACCESS, &k); if (r != ERROR_SUCCESS) return r;
    for (int runde = 0; runde < 4096; runde++) {
        wchar_t n[256]; DWORD nl = 256; if (RegEnumKeyExW(k, 0, n, &nl, 0, 0, 0, 0) != ERROR_SUCCESS) break;
        if (w95_SHDeleteKeyW(k, n) != ERROR_SUCCESS) break;
    }
    RegCloseKey(k); return RegDeleteKeyW(h, sub);
}
LONG WINAPI w95_SHDeleteKeyA(HKEY h, const char* sub) { wchar_t w[512]; MultiByteToWideChar(CP_ACP, 0, sub ? sub : "", -1, w, 512); w[511] = 0; return w95_SHDeleteKeyW(h, w); }
LONG WINAPI w95_RegDeleteTreeW(HKEY h, const wchar_t* sub) { return sub ? w95_SHDeleteKeyW(h, sub) : ERROR_NOT_SUPPORTED; }
LONG WINAPI w95_RegDeleteTreeA(HKEY h, const char* sub) { return sub ? w95_SHDeleteKeyA(h, sub) : ERROR_NOT_SUPPORTED; }
/* psapi: wie die Toolhelp-Aufnahme nur der eigene Prozess mit seinem Hauptmodul */
BOOL WINAPI w95_EnumProcesses(DWORD* ids, DWORD gr, DWORD* n) { if (!ids || !n || gr < 4) { if (n) *n = 0; SetLastError(ERROR_INVALID_PARAMETER); return FALSE; } ids[0] = GetCurrentProcessId(); *n = 4; return TRUE; }
BOOL WINAPI w95_K32EnumProcesses(DWORD* ids, DWORD gr, DWORD* n) { return w95_EnumProcesses(ids, gr, n); }
BOOL WINAPI w95_EnumProcessModules(HANDLE p, HMODULE* m, DWORD gr, DWORD* n) { (void)p; if (n) *n = sizeof(HMODULE); if (m && gr >= sizeof(HMODULE)) m[0] = GetModuleHandleW(0); return TRUE; }
BOOL WINAPI w95_K32EnumProcessModules(HANDLE p, HMODULE* m, DWORD gr, DWORD* n) { return w95_EnumProcessModules(p, m, gr, n); }
BOOL WINAPI w95_EnumProcessModulesEx(HANDLE p, HMODULE* m, DWORD gr, DWORD* n, DWORD f) { (void)f; return w95_EnumProcessModules(p, m, gr, n); }
DWORD WINAPI w95_GetModuleBaseNameW(HANDLE p, HMODULE m, wchar_t* b, DWORD n) {
    (void)p; wchar_t f[MAX_PATH]; DWORD l = GetModuleFileNameW(m, f, MAX_PATH); if (!l || !b || !n) return 0;
    const wchar_t* s = f; for (DWORD i = 0; i < l; i++) if (f[i] == L'\\' || f[i] == L'/') s = f + i + 1;
    DWORD k = (DWORD)wcslen(s); if (k >= n) k = n - 1; memcpy(b, s, k * 2); b[k] = 0; return k;
}
DWORD WINAPI w95_GetModuleBaseNameA(HANDLE p, HMODULE m, char* b, DWORD n) { wchar_t w[MAX_PATH]; DWORD k = w95_GetModuleBaseNameW(p, m, w, MAX_PATH); if (!k || !b || !n) return 0; return (DWORD)WideCharToMultiByte(CP_ACP, 0, w, -1, b, (int)n, 0, 0) - 1; }
DWORD WINAPI w95_K32GetModuleBaseNameW(HANDLE p, HMODULE m, wchar_t* b, DWORD n) { return w95_GetModuleBaseNameW(p, m, b, n); }
DWORD WINAPI w95_K32GetModuleBaseNameA(HANDLE p, HMODULE m, char* b, DWORD n) { return w95_GetModuleBaseNameA(p, m, b, n); }
DWORD WINAPI w95_GetModuleFileNameExW(HANDLE p, HMODULE m, wchar_t* b, DWORD n) { (void)p; return GetModuleFileNameW(m, b, n); }
DWORD WINAPI w95_GetModuleFileNameExA(HANDLE p, HMODULE m, char* b, DWORD n) { (void)p; return GetModuleFileNameA(m, b, n); }
DWORD WINAPI w95_K32GetModuleFileNameExW(HANDLE p, HMODULE m, wchar_t* b, DWORD n) { (void)p; return GetModuleFileNameW(m, b, n); }
DWORD WINAPI w95_K32GetModuleFileNameExA(HANDLE p, HMODULE m, char* b, DWORD n) { (void)p; return GetModuleFileNameA(m, b, n); }
/* NtQuerySystemInformation: nur Klasse 8 (Prozessorzeiten je Kern, libuv uv_cpu_info). Win95OS fuehrt keine Zeiten je Kern:
 * Benutzerzeit = Laufzeit seit dem Start, Leerlauf/Kern 0 (Naeherung). Andere Klassen (Prozesslisten usw.): "Klasse unbekannt". */
LONG WINAPI w95_NtQuerySystemInformation(ULONG cls, void* b, ULONG n, ULONG* r) {
    if (cls == 8) {
        SYSTEM_INFO si; GetSystemInfo(&si); ULONG k = si.dwNumberOfProcessors ? si.dwNumberOfProcessors : 1, need = k * 48;
        if (r) *r = need;
        if (!b || n < need) return (LONG)0xC0000004;   /* STATUS_INFO_LENGTH_MISMATCH */
        memset(b, 0, need);
        LONGLONG t = (LONGLONG)GetTickCount64() * 10000;
        for (ULONG i = 0; i < k; i++) *(LONGLONG*)((char*)b + i * 48 + 16) = t;   /* UserTime */
        return 0;
    }
    if (r) *r = 0; return (LONG)0xC0000003;   /* STATUS_INVALID_INFO_CLASS */
}

/* ───── fuer die .NET-Laufzeit (coreclr.dll): fehlende UCRT-Funktionen ───── */
#define MF1(n) float w95_##n(float x) { return (float)n((double)x); }
MF1(tanf) MF1(asinf) MF1(acosf) MF1(atanf) MF1(sinhf) MF1(coshf) MF1(acoshf) MF1(asinhf) MF1(atanhf) MF1(cbrtf) MF1(truncf)
int w95_ilogbf(float x) { return ilogb((double)x); }
int w95__isnanf(float x) { return x != x; }
int w95_iswascii(unsigned int c) { return c < 128; }
static int zahl_w(long long v, int vz, wchar_t* b, size_t n, int radix) {
    if (!b || n == 0) return EINVAL;
    if (radix < 2 || radix > 36) { b[0] = 0; return EINVAL; }
    wchar_t t[72]; int k = 0; unsigned long long u = (vz && v < 0) ? (unsigned long long)(-v) : (unsigned long long)v;
    do { int d = (int)(u % (unsigned)radix); t[k++] = (wchar_t)(d < 10 ? '0' + d : 'a' + d - 10); u /= (unsigned)radix; } while (u);
    int neg = vz && v < 0; if ((size_t)(k + neg + 1) > n) { b[0] = 0; return ERANGE; }
    size_t o = 0; if (neg) b[o++] = L'-'; while (k) b[o++] = t[--k]; b[o] = 0; return 0;
}
int w95__itow_s(int v, wchar_t* b, size_t n, int radix) { return zahl_w(v, radix == 10, b, n, radix); }
int w95__ltow_s(long v, wchar_t* b, size_t n, int radix) { return zahl_w(v, radix == 10, b, n, radix); }
int w95_wcsncat_s(wchar_t* d, size_t dn, const wchar_t* s, size_t cnt) {
    if (!d || !dn) return EINVAL;
    size_t l = 0; while (l < dn && d[l]) l++;
    if (l == dn) return EINVAL;
    if (!s) { d[0] = 0; return EINVAL; }
    size_t i = 0; while (s[i] && i < cnt && l + i + 1 < dn) { d[l + i] = s[i]; i++; }
    if (s[i] && i < cnt) { d[0] = 0; return ERANGE; }
    d[l + i] = 0; return 0;
}
int w95__flushall(void) { return 0; }
