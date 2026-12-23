/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* w95crt.dll (x64): Funktionen, die Microsoft Teams (neu, ms-teams.exe + seine DLLs) importiert.
 * Wo Win95OS kein Gegenstueck hat (Fehlerberichte, Anmeldeinformationsspeicher, Ping, WinRT-Fehlerobjekte ...),
 * melden die Funktionen das ehrlich ueber ihren Rueckgabewert/Fehlercode, statt etwas vorzutaeuschen. */
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <stdint.h>
#include <string.h>
#include <wchar.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <errno.h>

#define W WINAPI
extern int __mingw_vsnwprintf(wchar_t*, size_t, const wchar_t*, va_list);
extern size_t w95_strftime(char* d, size_t n, const char* f, const struct tm* t);
extern HRESULT W w95_CoCreateGuid(GUID* g);

/* ───────────── C-Laufzeit ───────────── */
void w95__lock_locales(void) {}
void w95__unlock_locales(void) {}
unsigned w95____lc_collate_cp_func(void) { return 0; }
static const wchar_t* const g_lcnamen[6] = { L"C", L"C", L"C", L"C", L"C", L"C" };
const wchar_t* const* w95____lc_locale_name_func(void) { return g_lcnamen; }
void* w95__set_new_handler(void* h) { (void)h; return 0; }
void* w95_set_terminate(void* h) { (void)h; return 0; }
size_t w95___strncnt(const char* s, size_t n) { size_t i = 0; while (i < n && s[i]) i++; return i; }
/* std::basic_filebuf (MSVCP140) liest die Puffer-Zeiger des FILE ueber diese Funktion. Der Kern fuehrt FILE-Dateien ohne
 * eigenen Puffer (jeder Zugriff geht ueber fgetc/fputc/fread/fwrite); darum bekommt jede Datei einen leeren Puffer
 * (Anfang/Zeiger NULL, Zaehler 0): der Streambuf sieht "nichts gepuffert" und ruft underflow/overflow. */
typedef struct { FILE* f; char* base; char* ptr; int cnt; } fpuf;
static fpuf g_fpuf[64]; static unsigned g_fpuf_n;
int w95__get_stream_buffer_pointers(FILE* f, char*** b, char*** p, int** c) {
    if (!f) return EINVAL;
    fpuf* e = 0; for (int i = 0; i < 64; i++) if (g_fpuf[i].f == f) { e = &g_fpuf[i]; break; }
    if (!e) { e = &g_fpuf[g_fpuf_n++ % 64]; e->f = f; }
    e->base = 0; e->ptr = 0; e->cnt = 0;
    if (b) *b = &e->base; if (p) *p = &e->ptr; if (c) *c = &e->cnt;
    return 0;
}
FILE* w95__fsopen(const char* n, const char* m, int sh) { (void)sh; return fopen(n, m); }
FILE* w95__wfsopen(const wchar_t* n, const wchar_t* m, int sh) { (void)sh; return _wfopen(n, m); }
int w95__wfopen_s(FILE** f, const wchar_t* n, const wchar_t* m) { if (!f || !n || !m) return EINVAL; *f = _wfopen(n, m); return *f ? 0 : ENOENT; }
int w95_fgetpos(FILE* f, long long* p) { long v = ftell(f); if (v < 0 || !p) return EINVAL; *p = v; return 0; }
int w95_fsetpos(FILE* f, const long long* p) { return p ? fseek(f, (long)*p, SEEK_SET) : EINVAL; }
int w95__fseeki64(FILE* f, long long off, int org) { return fseek(f, (long)off, org); }
const wchar_t* w95__get_wide_winmain_command_line(void) {
    const wchar_t* c = GetCommandLineW(); int q = 0;
    while (*c && (q || (*c != L' ' && *c != L'\t'))) { if (*c == L'"') q = !q; c++; }
    while (*c == L' ' || *c == L'\t') c++;
    return c;
}
int w95___stdio_common_vswprintf_s(unsigned long long o, wchar_t* d, size_t n, const wchar_t* f, void* loc, va_list a) {
    (void)o; (void)loc; if (!d || !n || !f) return -1;
    int r = __mingw_vsnwprintf(d, n, f, a); if (r < 0 || (size_t)r >= n) { d[0] = 0; return -1; } return r;
}
int w95___stdio_common_vsnwprintf_s(unsigned long long o, wchar_t* d, size_t n, size_t cnt, const wchar_t* f, void* loc, va_list a) {
    (void)o; (void)loc; if (!d || !n || !f) return -1;
    size_t lim = (cnt == (size_t)-1 || cnt >= n) ? n : cnt + 1;
    int r = __mingw_vsnwprintf(d, lim, f, a);
    if (r < 0 || (size_t)r >= lim) { if (cnt == (size_t)-1) { d[n - 1] = 0; return -1; } if (lim <= n) d[lim - 1] = 0; return -1; }
    return r;
}
unsigned long long w95__wcstoui64(const wchar_t* s, wchar_t** e, int base) {
    const wchar_t* p = s; unsigned long long v = 0;
    while (*p == L' ' || *p == L'\t' || *p == L'\n') p++;
    if (*p == L'+') p++;
    if ((base == 0 || base == 16) && p[0] == L'0' && (p[1] == L'x' || p[1] == L'X')) { p += 2; base = 16; }
    else if (base == 0) base = p[0] == L'0' ? 8 : 10;
    const wchar_t* st = p;
    for (;; p++) { int d; wchar_t c = *p; if (c >= L'0' && c <= L'9') d = c - L'0'; else if (c >= L'a' && c <= L'z') d = c - L'a' + 10; else if (c >= L'A' && c <= L'Z') d = c - L'A' + 10; else break; if (d >= base) break; v = v * (unsigned)base + (unsigned)d; }
    if (e) *e = (wchar_t*)(p == st ? s : p);
    return v;
}
unsigned w95_btowc(int c) { return c == -1 ? 0xFFFFu : (unsigned)(unsigned char)c; }
int w95_wcstombs_s(size_t* ret, char* d, size_t dn, const wchar_t* s, size_t n) {
    if (!s) return EINVAL;
    size_t l = 0; while (l < n && s[l]) l++;
    int need = l ? WideCharToMultiByte(CP_ACP, 0, s, (int)l, 0, 0, 0, 0) : 0;
    if (!d) { if (ret) *ret = (size_t)need + 1; return 0; }
    if ((size_t)need + 1 > dn) { if (dn) d[0] = 0; if (ret) *ret = 0; return ERANGE; }
    if (need) WideCharToMultiByte(CP_ACP, 0, s, (int)l, d, need, 0, 0);
    d[need] = 0; if (ret) *ret = (size_t)need + 1; return 0;
}
int w95_wmemcpy_s(wchar_t* d, size_t dn, const wchar_t* s, size_t n) {
    if (!n) return 0; if (!d) return EINVAL; if (!s) { memset(d, 0, dn * 2); return EINVAL; }
    if (dn < n) { memset(d, 0, dn * 2); return ERANGE; }
    memcpy(d, s, n * 2); return 0;
}
void* w95__recalloc(void* p, size_t num, size_t sz) {
    size_t neu = num * sz, alt = p ? _msize(p) : 0;
    void* q = realloc(p, neu); if (q && neu > alt) memset((char*)q + alt, 0, neu - alt); return q;
}
unsigned long w95__byteswap_ulong(unsigned long v) { return __builtin_bswap32((uint32_t)v); }
unsigned long long w95__byteswap_uint64(unsigned long long v) { return __builtin_bswap64(v); }
int w95__dsign(double d) { uint64_t u; memcpy(&u, &d, 8); return (u >> 63) ? 0x8000 : 0; }
int w95__fdsign(float d) { uint32_t u; memcpy(&u, &d, 4); return (u >> 31) ? 0x8000 : 0; }
int w95__ldsign(double d) { return w95__dsign(d); }   /* long double ist unter Windows x64 ein double */
short w95__dtest(double* px) {
    uint64_t u; memcpy(&u, px, 8); uint32_t e = (uint32_t)(u >> 52) & 0x7FF; uint64_t m = u & 0xFFFFFFFFFFFFFull;
    if (e == 0x7FF) return m ? 2 : 1;      /* _NANCODE / _INFCODE */
    if (e == 0) return m ? -2 : 0;         /* _DENORM / _FINITE(Null) */
    return -1;                             /* _FINITE */
}
/* Tag-/Monatsnamen fuer std::time_get/time_put (C-Gebietsschema) */
static const char* const tk[] = { "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat" };
static const char* const tl[] = { "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday" };
static const char* const mk[] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
static const char* const ml[] = { "January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December" };
static char* namenliste(const char* const* k, const char* const* l, int n) {
    size_t gr = 1; for (int i = 0; i < n; i++) gr += 2 + strlen(k[i]) + strlen(l[i]);
    char* r = (char*)malloc(gr); if (!r) return 0; char* p = r;
    for (int i = 0; i < n; i++) p += sprintf(p, ":%s:%s", k[i], l[i]);
    *p = 0; return r;
}
static wchar_t* namenliste_w(const char* const* k, const char* const* l, int n) {
    char* a = namenliste(k, l, n); if (!a) return 0;
    size_t len = strlen(a); wchar_t* r = (wchar_t*)malloc((len + 1) * 2);
    if (r) { for (size_t i = 0; i <= len; i++) r[i] = (unsigned char)a[i]; }
    free(a); return r;
}
void* w95__Getdays(void) { return namenliste(tk, tl, 7); }
void* w95__Getmonths(void) { return namenliste(mk, ml, 12); }
void* w95__W_Getdays(void) { return namenliste_w(tk, tl, 7); }
void* w95__W_Getmonths(void) { return namenliste_w(mk, ml, 12); }
/* _Gettnames: Zeiger auf ein Gebietsschema-Zeitobjekt; das Layout ist privat (nur _Strftime/_Wcsftime lesen es) */
void* w95__Gettnames(void) { char* p = (char*)calloc(1, 64); if (p) strcpy(p, "C"); return p; }
void* w95__W_Gettnames(void) { return w95__Gettnames(); }
size_t w95__Strftime(char* d, size_t n, const char* f, const struct tm* t, void* lc) {
    (void)lc; size_t r = w95_strftime(d, n, f, t); return r;
}
size_t w95__Wcsftime(wchar_t* d, size_t n, const wchar_t* f, const struct tm* t, void* lc) {
    (void)lc; char fa[256]; size_t i = 0; for (; f[i] && i < 255; i++) fa[i] = (char)(f[i] > 127 ? '?' : f[i]); fa[i] = 0;
    char* tmp = (char*)malloc(n ? n : 1); if (!tmp) return 0;
    size_t r = w95_strftime(tmp, n, fa, t);
    for (size_t k = 0; k < r; k++) d[k] = (unsigned char)tmp[k];
    if (n) d[r < n ? r : n - 1] = 0;
    free(tmp); return r;
}

/* ───────────── Thread-Pool: Zeitgeber, Warten, Gruppen ───────────── */
typedef void (W *TPCB)(void* inst, void* ctx, void* obj);
typedef void (W *TPWAITCB)(void* inst, void* ctx, void* obj, ULONG res);
typedef struct { TPCB cb; void* ctx; volatile LONG gen; volatile LONG laeuft; volatile LONG zu; LONGLONG due100; LONG periode; } tptimer;
typedef struct { TPWAITCB cb; void* ctx; volatile LONG gen; volatile LONG laeuft; volatile LONG zu; HANDLE h; LONGLONG due100; } tpwait;
typedef struct { tptimer* t; LONG gen; } tpt_arg;
typedef struct { tpwait* w; LONG gen; HANDLE h; LONGLONG due100; } tpw_arg;
static DWORD W tpt_thread(void* a) {
    tpt_arg ar = *(tpt_arg*)a; LocalFree(a); tptimer* t = ar.t;
    LONGLONG due = t->due100; DWORD ms;
    if (due < 0) { LONGLONG m = (-due) / 10000; ms = m > 0xFFFFFFF0LL ? 0xFFFFFFF0u : (DWORD)m; }
    else if (due == 0) ms = 0;
    else { FILETIME ft; GetSystemTimeAsFileTime(&ft); LONGLONG jetzt = ((LONGLONG)ft.dwHighDateTime << 32) | ft.dwLowDateTime; LONGLONG m = (due - jetzt) / 10000; ms = m <= 0 ? 0 : (m > 0xFFFFFFF0LL ? 0xFFFFFFF0u : (DWORD)m); }
    for (;;) {
        DWORD w = ms; while (w && t->gen == ar.gen && !t->zu) { DWORD s = w > 50 ? 50 : w; Sleep(s); w -= s; }
        if (t->gen != ar.gen || t->zu) break;
        InterlockedIncrement(&t->laeuft); if (t->cb) t->cb(0, t->ctx, t); InterlockedDecrement(&t->laeuft);
        if (!t->periode) break;
        ms = (DWORD)t->periode;
    }
    return 0;
}
void* W w95_CreateThreadpoolTimer(TPCB cb, void* ctx, void* env) { (void)env; tptimer* t = (tptimer*)LocalAlloc(LPTR, sizeof *t); if (t) { t->cb = cb; t->ctx = ctx; } return t; }
void W w95_SetThreadpoolTimer(void* tt, FILETIME* due, DWORD periode, DWORD fenster) {
    (void)fenster; tptimer* t = (tptimer*)tt; if (!t) return;
    InterlockedIncrement(&t->gen);   /* laufenden Zeitgeber ungueltig machen */
    if (!due) return;
    t->due100 = ((LONGLONG)due->dwHighDateTime << 32) | due->dwLowDateTime; t->periode = (LONG)periode;
    tpt_arg* a = (tpt_arg*)LocalAlloc(LPTR, sizeof *a); if (!a) return; a->t = t; a->gen = t->gen;
    HANDLE h = CreateThread(0, 0, tpt_thread, a, 0, 0); if (h) CloseHandle(h); else LocalFree(a);
}
BOOL W w95_SetThreadpoolTimerEx(void* tt, FILETIME* due, DWORD periode, DWORD fenster) { w95_SetThreadpoolTimer(tt, due, periode, fenster); return TRUE; }
void W w95_WaitForThreadpoolTimerCallbacks(void* tt, BOOL abbrechen) {
    tptimer* t = (tptimer*)tt; if (!t) return; if (abbrechen) InterlockedIncrement(&t->gen);
    for (int i = 0; i < 2000 && t->laeuft; i++) Sleep(5);
}
void W w95_CloseThreadpoolTimer(void* tt) { tptimer* t = (tptimer*)tt; if (!t) return; t->zu = 1; InterlockedIncrement(&t->gen); for (int i = 0; i < 400 && t->laeuft; i++) Sleep(5); /* Speicher bleibt (ein Zeitgeber-Thread kann noch lesen) */ }

static DWORD W tpw_thread(void* a) {
    tpw_arg ar = *(tpw_arg*)a; LocalFree(a); tpwait* t = ar.w;
    DWORD ms = INFINITE;
    if (ar.due100 < 0) { LONGLONG m = (-ar.due100) / 10000; ms = m > 0xFFFFFFF0LL ? 0xFFFFFFF0u : (DWORD)m; }
    else if (ar.due100 == 0) ms = 0;
    DWORD gesamt = ms, gew = 0, res = WAIT_TIMEOUT;
    for (;;) {   /* in Scheiben warten, damit ein neues SetThreadpoolWait/Close den Wartenden beendet */
        DWORD s = (gesamt == INFINITE) ? 50 : (gesamt - gew > 50 ? 50 : gesamt - gew);
        DWORD r = WaitForSingleObject(ar.h, s);
        if (t->gen != ar.gen || t->zu) return 0;
        if (r == WAIT_OBJECT_0 || r == WAIT_ABANDONED) { res = r; break; }
        if (r != WAIT_TIMEOUT) return 0;
        if (gesamt != INFINITE) { gew += s; if (gew >= gesamt) { res = WAIT_TIMEOUT; break; } }
    }
    InterlockedIncrement(&t->laeuft); if (t->cb) t->cb(0, t->ctx, t, res); InterlockedDecrement(&t->laeuft);
    return 0;
}
void* W w95_CreateThreadpoolWait(TPWAITCB cb, void* ctx, void* env) { (void)env; tpwait* t = (tpwait*)LocalAlloc(LPTR, sizeof *t); if (t) { t->cb = cb; t->ctx = ctx; } return t; }
void W w95_SetThreadpoolWait(void* tt, HANDLE h, FILETIME* timeout) {
    tpwait* t = (tpwait*)tt; if (!t) return; InterlockedIncrement(&t->gen);
    if (!h) return;
    tpw_arg* a = (tpw_arg*)LocalAlloc(LPTR, sizeof *a); if (!a) return;
    a->w = t; a->gen = t->gen; a->h = h; a->due100 = timeout ? (((LONGLONG)timeout->dwHighDateTime << 32) | timeout->dwLowDateTime) : 0x7FFFFFFFFFFFFFFFLL;
    HANDLE th = CreateThread(0, 0, tpw_thread, a, 0, 0); if (th) CloseHandle(th); else LocalFree(a);
}
void W w95_WaitForThreadpoolWaitCallbacks(void* tt, BOOL abbrechen) {
    tpwait* t = (tpwait*)tt; if (!t) return; if (abbrechen) InterlockedIncrement(&t->gen);
    for (int i = 0; i < 2000 && t->laeuft; i++) Sleep(5);
}
void W w95_CloseThreadpoolWait(void* tt) { tpwait* t = (tpwait*)tt; if (!t) return; t->zu = 1; InterlockedIncrement(&t->gen); for (int i = 0; i < 400 && t->laeuft; i++) Sleep(5); }
void W w95_WaitForThreadpoolWorkCallbacks(void* w, BOOL abbrechen) { (void)w; (void)abbrechen; }   /* SubmitThreadpoolWork fuehrt die Arbeit sofort aus */
typedef struct { void (W *cb)(void*, void*); void* ctx; } tpsub;
static DWORD W tps_thread(void* a) { tpsub s = *(tpsub*)a; LocalFree(a); s.cb(0, s.ctx); return 0; }
BOOL W w95_TrySubmitThreadpoolCallback(void (W *cb)(void*, void*), void* ctx, void* env) {
    (void)env; if (!cb) { SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
    tpsub* s = (tpsub*)LocalAlloc(LPTR, sizeof *s); if (!s) return FALSE; s->cb = cb; s->ctx = ctx;
    HANDLE h = CreateThread(0, 0, tps_thread, s, 0, 0); if (!h) { LocalFree(s); return FALSE; } CloseHandle(h); return TRUE;
}
void* W w95_CreateThreadpoolCleanupGroup(void) { return LocalAlloc(LPTR, 16); }
void W w95_CloseThreadpoolCleanupGroupMembers(void* g, BOOL abbrechen, void* ctx) { (void)g; (void)abbrechen; (void)ctx; }
void W w95_CloseThreadpoolCleanupGroup(void* g) { if (g) LocalFree(g); }
BOOL W w95_BindIoCompletionCallback(HANDLE h, void* cb, ULONG fl) { (void)h; (void)cb; (void)fl; SetLastError(ERROR_NOT_SUPPORTED); return FALSE; }

/* ───────────── KERNEL32 sonstiges ───────────── */
HANDLE W w95_CreateMutexExW(SECURITY_ATTRIBUTES* a, const wchar_t* n, DWORD fl, DWORD acc) { (void)acc; return CreateMutexW(a, (fl & 1) ? TRUE : FALSE, n); }
HANDLE W w95_CreateSemaphoreExW(SECURITY_ATTRIBUTES* a, LONG init, LONG max, const wchar_t* n, DWORD fl, DWORD acc) { (void)fl; (void)acc; return CreateSemaphoreW(a, init, max, n); }
HANDLE W w95_OpenSemaphoreW(DWORD acc, BOOL erb, const wchar_t* n) { (void)acc; (void)erb; (void)n; SetLastError(ERROR_FILE_NOT_FOUND); return 0; }   /* benannte Semaphoren sind nur im eigenen Prozess sichtbar */
BOOL W w95_GetBinaryTypeW(const wchar_t* pfad, DWORD* typ) {
    HANDLE h = CreateFileW(pfad, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, 0, OPEN_EXISTING, 0, 0);
    if (h == INVALID_HANDLE_VALUE) return FALSE;
    uint8_t b[512]; DWORD n = 0; BOOL ok = ReadFile(h, b, sizeof b, &n, 0); CloseHandle(h);
    if (!ok || n < 0x40 || b[0] != 'M' || b[1] != 'Z') { SetLastError(ERROR_BAD_EXE_FORMAT); return FALSE; }
    uint32_t pe = *(uint32_t*)(b + 0x3C); if (pe + 6 > n || memcmp(b + pe, "PE\0\0", 4)) { SetLastError(ERROR_BAD_EXE_FORMAT); return FALSE; }
    uint16_t m = *(uint16_t*)(b + pe + 4);
    if (typ) *typ = m == 0x8664 ? 6 /*SCS_64BIT_BINARY*/ : 0 /*SCS_32BIT_BINARY*/;
    return TRUE;
}
DWORD W w95_GetProcessIdOfThread(HANDLE t) { (void)t; return GetCurrentProcessId(); }
BOOL W w95_K32EmptyWorkingSet(HANDLE p) { (void)p; return TRUE; }
LONG W w95_FindPackagesByPackageFamily(const wchar_t* fam, ULONG fl, UINT32* cnt, void* namen, UINT32* bl, wchar_t* buf, UINT32* props) {
    (void)fam; (void)fl; (void)namen; (void)bl; (void)buf; (void)props; if (cnt) *cnt = 0; return 0;   /* es sind keine MSIX-Pakete registriert */
}
HRESULT W w95_RegisterApplicationRecoveryCallback(void* cb, void* par, DWORD pinginterval, DWORD fl) { (void)cb; (void)par; (void)pinginterval; (void)fl; return S_OK; }
HRESULT W w95_UnregisterApplicationRecoveryCallback(void) { return S_OK; }
HRESULT W w95_WerRegisterAdditionalProcess(DWORD pid, DWORD fl) { (void)pid; (void)fl; return S_OK; }
HRESULT W w95_WerRegisterFile(const wchar_t* f, int typ, DWORD fl) { (void)f; (void)typ; (void)fl; return S_OK; }
HRESULT W w95_WerRegisterCustomMetadata(const wchar_t* k, const wchar_t* v) { (void)k; (void)v; return S_OK; }
HRESULT W w95_QueryOptionalDelayLoadedAPI(HMODULE m, const char* dll, const char* proc, DWORD fl) {
    (void)m; (void)fl; HMODULE h = GetModuleHandleA(dll); if (!h) h = LoadLibraryA(dll);
    return (h && GetProcAddress(h, proc)) ? S_OK : HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);
}
LONG W w95_RegSetKeyValueW(HKEY k, const wchar_t* sub, const wchar_t* name, DWORD typ, const void* d, DWORD n) {
    HKEY u = k; LONG r;
    if (sub && sub[0]) { r = RegCreateKeyExW(k, sub, 0, 0, 0, KEY_SET_VALUE, 0, &u, 0); if (r) return r; }
    r = RegSetValueExW(u, name, 0, typ, (const BYTE*)d, n);
    if (u != k) RegCloseKey(u); return r;
}

/* ───────────── USER32 / GDI32 ───────────── */
BOOL W w95_IsProcessDPIAware(void) { return TRUE; }
BOOL W w95_IsGUIThread(BOOL umwandeln) { (void)umwandeln; return TRUE; }
LONG W w95_SetDisplayConfig(UINT a, void* b, UINT c, void* d, UINT fl) { (void)a; (void)b; (void)c; (void)d; (void)fl; return ERROR_NOT_SUPPORTED; }
BOOL W w95_CalculatePopupWindowPosition(const POINT* anker, const SIZE* fenster, UINT fl, RECT* ausschl, RECT* out) {
    if (!anker || !fenster || !out) { SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
    int bw = GetSystemMetrics(SM_CXSCREEN), bh = GetSystemMetrics(SM_CYSCREEN);
    int x = anker->x, y = anker->y;
    if (fl & 0x0004 /*TPM_CENTERALIGN*/) x -= fenster->cx / 2; else if (fl & 0x0008 /*TPM_RIGHTALIGN*/) x -= fenster->cx;
    if (fl & 0x0010 /*TPM_VCENTERALIGN*/) y -= fenster->cy / 2; else if (fl & 0x0020 /*TPM_BOTTOMALIGN*/) y -= fenster->cy;
    (void)ausschl;
    if (x + fenster->cx > bw) x = bw - fenster->cx; if (y + fenster->cy > bh) y = bh - fenster->cy;
    if (x < 0) x = 0; if (y < 0) y = 0;
    out->left = x; out->top = y; out->right = x + fenster->cx; out->bottom = y + fenster->cy; return TRUE;
}
HRGN W w95_CreateRoundRectRgn(int l, int t, int r, int b, int bw, int bh) { (void)bw; (void)bh; return CreateRectRgn(l, t, r, b); }   /* abgerundete Ecken werden nicht dargestellt */

/* ───────────── ADVAPI32: Anmeldeinformationen, Ereignisprotokoll, Ablaufverfolgung, SIDs ───────────── */
BOOL W w95_CredReadW(const wchar_t* ziel, DWORD typ, DWORD fl, void** cred) { (void)ziel; (void)typ; (void)fl; if (cred) *cred = 0; SetLastError(ERROR_NOT_FOUND); return FALSE; }
BOOL W w95_CredWriteW(void* cred, DWORD fl) { (void)cred; (void)fl; SetLastError(ERROR_NOT_SUPPORTED); return FALSE; }   /* kein Anmeldeinformationstresor */
void W w95_CredFree(void* p) { (void)p; }
HANDLE W w95_OpenEventLogW(const wchar_t* srv, const wchar_t* q) { (void)srv; (void)q; SetLastError(ERROR_NOT_SUPPORTED); return 0; }
BOOL W w95_ReadEventLogW(HANDLE h, DWORD fl, DWORD off, void* b, DWORD n, DWORD* gel, DWORD* min) { (void)h; (void)fl; (void)off; (void)b; (void)n; if (gel) *gel = 0; if (min) *min = 0; SetLastError(ERROR_HANDLE_EOF); return FALSE; }
BOOL W w95_CloseEventLog(HANDLE h) { (void)h; return TRUE; }
ULONG W w95_StartTraceW(void* h, const wchar_t* n, void* p) { (void)h; (void)n; (void)p; return ERROR_NOT_SUPPORTED; }
ULONG W w95_ControlTraceW(unsigned long long h, const wchar_t* n, void* p, ULONG c) { (void)h; (void)n; (void)p; (void)c; return ERROR_NOT_SUPPORTED; }
ULONG W w95_EnableTraceEx2(unsigned long long h, const GUID* g, ULONG c, UCHAR l, unsigned long long a, unsigned long long b, ULONG t, void* p) { (void)h; (void)g; (void)c; (void)l; (void)a; (void)b; (void)t; (void)p; return ERROR_NOT_SUPPORTED; }
static GUID g_aktivitaet;
ULONG W w95_EventActivityIdControl(ULONG c, GUID* g) {
    if (!g) return ERROR_INVALID_PARAMETER;
    switch (c) { case 1: case 4: *g = g_aktivitaet; return 0; case 2: g_aktivitaet = *g; return 0; case 3: w95_CoCreateGuid(g); return 0; case 5: w95_CoCreateGuid(g); g_aktivitaet = *g; return 0; }
    return ERROR_INVALID_PARAMETER;
}
BOOL W w95_CopySid(DWORD n, void* d, void* s) {
    if (!s || !d) { SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
    DWORD l = 8 + 4 * ((uint8_t*)s)[1]; if (n < l) { SetLastError(ERROR_INSUFFICIENT_BUFFER); return FALSE; } memcpy(d, s, l); return TRUE;
}
BOOL W w95_CreateWellKnownSid(int typ, void* dom, void* sid, DWORD* n) {
    (void)dom; uint8_t auth = 5; uint32_t sub[2] = {0, 0}; int ns = 0;
    switch (typ) {
    case 0: auth = 0; ns = 1; sub[0] = 0; break;                 /* WinNullSid S-1-0-0 */
    case 1: auth = 1; ns = 1; sub[0] = 0; break;                 /* WinWorldSid S-1-1-0 */
    case 2: auth = 2; ns = 1; sub[0] = 0; break;                 /* WinLocalSid */
    case 4: ns = 1; sub[0] = 4; break;                           /* WinInteractiveSid S-1-5-4 */
    case 11: ns = 1; sub[0] = 11; break;                         /* WinAuthenticatedUserSid S-1-5-11 */
    case 17: ns = 1; sub[0] = 11; break;
    case 22: ns = 1; sub[0] = 18; break;                         /* WinLocalSystemSid S-1-5-18 */
    case 23: ns = 1; sub[0] = 19; break;                         /* WinLocalServiceSid */
    case 24: ns = 1; sub[0] = 20; break;                         /* WinNetworkServiceSid */
    case 26: ns = 2; sub[0] = 32; sub[1] = 544; break;           /* WinBuiltinAdministratorsSid */
    case 27: ns = 2; sub[0] = 32; sub[1] = 545; break;           /* WinBuiltinUsersSid */
    case 28: ns = 2; sub[0] = 32; sub[1] = 546; break;           /* WinBuiltinGuestsSid */
    default: SetLastError(ERROR_INVALID_PARAMETER); return FALSE;
    }
    DWORD l = 8 + 4 * (DWORD)ns; if (!n) { SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
    if (*n < l) { *n = l; SetLastError(ERROR_INSUFFICIENT_BUFFER); return FALSE; }
    uint8_t* s = (uint8_t*)sid; memset(s, 0, l); s[0] = 1; s[1] = (uint8_t)ns; s[7] = auth;
    for (int i = 0; i < ns; i++) memcpy(s + 8 + 4 * i, &sub[i], 4);
    *n = l; return TRUE;
}
BOOL W w95_MakeSelfRelativeSD(void* a, void* b, DWORD* n) { (void)a; (void)b; (void)n; SetLastError(ERROR_CALL_NOT_IMPLEMENTED); return FALSE; }
BOOL W w95_ConvertSecurityDescriptorToStringSecurityDescriptorW(void* sd, DWORD rev, DWORD info, wchar_t** out, ULONG* n) { (void)sd; (void)rev; (void)info; if (out) *out = 0; if (n) *n = 0; SetLastError(ERROR_CALL_NOT_IMPLEMENTED); return FALSE; }
BOOLEAN W w95_GetUserNameExW(int fmt, wchar_t* b, ULONG* n) {
    (void)fmt; wchar_t u[64]; DWORD ul = 64; if (!GetUserNameW(u, &ul)) { wcscpy(u, L"Benutzer"); }
    size_t l = wcslen(u); if (!n) return FALSE;
    if (!b || *n < l + 1) { *n = (ULONG)l + 1; SetLastError(ERROR_MORE_DATA); return FALSE; }
    wcscpy(b, u); *n = (ULONG)l; return TRUE;
}

/* ───────────── IPHLPAPI, WinHTTP, WS2_32 ───────────── */
HANDLE W w95_IcmpCreateFile(void) { SetLastError(ERROR_NOT_SUPPORTED); return INVALID_HANDLE_VALUE; }   /* kein Ping */
HANDLE W w95_Icmp6CreateFile(void) { SetLastError(ERROR_NOT_SUPPORTED); return INVALID_HANDLE_VALUE; }
BOOL W w95_IcmpCloseHandle(HANDLE h) { (void)h; return TRUE; }
DWORD W w95_IcmpSendEcho2(HANDLE h, ...) { (void)h; SetLastError(ERROR_NOT_SUPPORTED); return 0; }
DWORD W w95_Icmp6SendEcho2(HANDLE h, ...) { (void)h; SetLastError(ERROR_NOT_SUPPORTED); return 0; }
ULONG W w95_GetIpForwardTable2(USHORT f, void** t) { (void)f; if (t) *t = 0; return ERROR_NOT_SUPPORTED; }
ULONG W w95_GetIpNetTable2(USHORT f, void** t) { (void)f; if (t) *t = 0; return ERROR_NOT_SUPPORTED; }
void W w95_FreeMibTable(void* t) { (void)t; }
BOOL W w95_WinHttpSetOption(void* h, DWORD opt, void* v, DWORD n) { (void)h; (void)opt; (void)v; (void)n; return TRUE; }   /* Optionen werden angenommen und nicht ausgewertet */
BOOL W w95_WinHttpQueryOption(void* h, DWORD opt, void* v, DWORD* n) { (void)h; (void)opt; (void)v; (void)n; SetLastError(12009 /*ERROR_WINHTTP_INVALID_OPTION*/); return FALSE; }
BOOL W w95_WinHttpSetCredentials(void* h, DWORD t, DWORD s, const wchar_t* u, const wchar_t* p, void* r) { (void)h; (void)t; (void)s; (void)u; (void)p; (void)r; SetLastError(ERROR_NOT_SUPPORTED); return FALSE; }
void* W w95_WinHttpSetStatusCallback(void* h, void* cb, DWORD fl, DWORD_PTR r) { (void)h; (void)cb; (void)fl; (void)r; return 0; }

static int ipv4_text(const uint8_t* a, wchar_t* o, size_t n) { wchar_t t[20]; int l = swprintf(t, 20, L"%u.%u.%u.%u", a[0], a[1], a[2], a[3]); if ((size_t)l + 1 > n) return -1; wcscpy(o, t); return l; }
static int ipv6_text(const uint8_t* a, wchar_t* o, size_t n) {
    uint16_t g[8]; for (int i = 0; i < 8; i++) g[i] = (uint16_t)(a[2 * i] << 8 | a[2 * i + 1]);
    int bs = -1, bl = 0; for (int i = 0; i < 8;) { if (g[i]) { i++; continue; } int j = i; while (j < 8 && !g[j]) j++; if (j - i > bl && j - i >= 2) { bs = i; bl = j - i; } i = j; }
    wchar_t t[48]; int p = 0;
    for (int i = 0; i < 8; i++) { if (i == bs) { t[p++] = L':'; if (i == 0) t[p++] = L':'; i += bl - 1; continue; } p += swprintf(t + p, 48 - p, L"%x", g[i]); if (i < 7) t[p++] = L':'; }
    t[p] = 0; if ((size_t)p + 1 > n) return -1; wcscpy(o, t); return p;
}
const wchar_t* W w95_InetNtopW(int fam, const void* a, wchar_t* o, size_t n) {
    int r = fam == AF_INET ? ipv4_text((const uint8_t*)a, o, n) : fam == 23 /*AF_INET6*/ ? ipv6_text((const uint8_t*)a, o, n) : -2;
    if (r < 0) { SetLastError(r == -2 ? 10047 /*WSAEAFNOSUPPORT*/ : 10014); return 0; } return o;
}
static int ipv4_lesen(const wchar_t* s, uint8_t* o) {
    int teile = 0; unsigned v = 0, st = 0; const wchar_t* p = s;
    for (;; p++) { if (*p >= L'0' && *p <= L'9') { v = v * 10 + (unsigned)(*p - L'0'); st++; if (v > 255 || st > 3) return 0; } else if (*p == L'.' || !*p) { if (!st || teile > 3) return 0; o[teile++] = (uint8_t)v; v = 0; st = 0; if (!*p) break; } else return 0; }
    return teile == 4;
}
static int ipv6_lesen(const wchar_t* s, uint8_t* o) {
    uint16_t g[8] = {0}; int n = 0, luecke = -1; const wchar_t* p = s;
    if (p[0] == L':' && p[1] == L':') { luecke = 0; p += 2; if (!*p) { memset(o, 0, 16); return 1; } } else if (p[0] == L':') return 0;
    for (;;) {
        unsigned v = 0, st = 0; while ((*p >= L'0' && *p <= L'9') || (*p >= L'a' && *p <= L'f') || (*p >= L'A' && *p <= L'F')) { v = v * 16 + (unsigned)(*p <= L'9' ? *p - L'0' : (*p | 32) - L'a' + 10); st++; p++; if (st > 4) return 0; }
        if (!st || n >= 8) return 0; g[n++] = (uint16_t)v;
        if (!*p) break; if (*p != L':') return 0; p++;
        if (*p == L':') { if (luecke >= 0) return 0; luecke = n; p++; if (!*p) break; }
    }
    if (luecke < 0 && n != 8) return 0;
    uint16_t r[8] = {0}; if (luecke < 0) memcpy(r, g, 16); else { for (int i = 0; i < luecke; i++) r[i] = g[i]; int rest = n - luecke; for (int i = 0; i < rest; i++) r[8 - rest + i] = g[luecke + i]; }
    for (int i = 0; i < 8; i++) { o[2 * i] = (uint8_t)(r[i] >> 8); o[2 * i + 1] = (uint8_t)r[i]; }
    return 1;
}
int W w95_InetPtonW(int fam, const wchar_t* s, void* o) {
    if (!s || !o) { SetLastError(10014); return -1; }
    if (fam == AF_INET) return ipv4_lesen(s, (uint8_t*)o);
    if (fam == 23) return ipv6_lesen(s, (uint8_t*)o);
    SetLastError(10047); return -1;
}
int W w95_WSAStringToAddressW(wchar_t* s, int fam, void* info, void* addr, int* len) {
    (void)info; if (!s || !addr || !len) { SetLastError(10014); return -1; }
    if (fam == AF_INET) {
        if (*len < 16) { *len = 16; SetLastError(10014); return -1; }
        wchar_t t[64]; wcsncpy(t, s, 63); t[63] = 0; unsigned port = 0; wchar_t* c = wcschr(t, L':'); if (c) { port = (unsigned)wcstoul(c + 1, 0, 10); *c = 0; }
        uint8_t* a = (uint8_t*)addr; memset(a, 0, 16); if (!ipv4_lesen(t, a + 4)) { SetLastError(10022); return -1; }
        a[0] = AF_INET; a[2] = (uint8_t)(port >> 8); a[3] = (uint8_t)port; *len = 16; return 0;
    }
    if (fam == 23) {
        if (*len < 28) { *len = 28; SetLastError(10014); return -1; }
        wchar_t t[80]; const wchar_t* q = s; unsigned port = 0;
        if (s[0] == L'[') { const wchar_t* e = wcschr(s, L']'); if (!e || e - s > 70) { SetLastError(10022); return -1; } wcsncpy(t, s + 1, (size_t)(e - s - 1)); t[e - s - 1] = 0; if (e[1] == L':') port = (unsigned)wcstoul(e + 2, 0, 10); q = t; }
        uint8_t* a = (uint8_t*)addr; memset(a, 0, 28); if (!ipv6_lesen(q, a + 8)) { SetLastError(10022); return -1; }
        a[0] = 23; a[2] = (uint8_t)(port >> 8); a[3] = (uint8_t)port; *len = 28; return 0;
    }
    SetLastError(10047); return -1;
}
int W w95_WSAAddressToStringW(void* addr, DWORD alen, void* info, wchar_t* out, DWORD* n) {
    (void)info; (void)alen; if (!addr || !out || !n) { SetLastError(10014); return -1; }
    uint8_t* a = (uint8_t*)addr; wchar_t t[96]; int fam = a[0] | a[1] << 8; unsigned port = (unsigned)(a[2] << 8 | a[3]);
    if (fam == AF_INET) { wchar_t ip[20]; ipv4_text(a + 4, ip, 20); if (port) swprintf(t, 96, L"%ls:%u", ip, port); else wcscpy(t, ip); }
    else if (fam == 23) { wchar_t ip[48]; ipv6_text(a + 8, ip, 48); if (port) swprintf(t, 96, L"[%ls]:%u", ip, port); else wcscpy(t, ip); }
    else { SetLastError(10047); return -1; }
    DWORD l = (DWORD)wcslen(t) + 1; if (*n < l) { *n = l; SetLastError(10014); return -1; }
    wcscpy(out, t); *n = l; return 0;
}

/* ───────────── COM / OLE / WinRT / RPC ───────────── */
static volatile LONG g_serverproz;
ULONG W w95_CoAddRefServerProcess(void) { return (ULONG)InterlockedIncrement(&g_serverproz); }
ULONG W w95_CoReleaseServerProcess(void) { LONG v = g_serverproz; if (v > 0) v = InterlockedDecrement(&g_serverproz); return (ULONG)v; }
HRESULT W w95_CoGetObjectContext(const GUID* riid, void** pp) { (void)riid; if (pp) *pp = 0; return E_NOINTERFACE; }
HRESULT W w95_IIDFromString(const wchar_t* s, GUID* g) {
    if (!s) { memset(g, 0, sizeof *g); return S_OK; }
    unsigned a, b, c, d[8]; int n = 0;
    if (swscanf(s, L"{%8x-%4x-%4x-%2x%2x-%2x%2x%2x%2x%2x%2x}%n", &a, &b, &c, &d[0], &d[1], &d[2], &d[3], &d[4], &d[5], &d[6], &d[7], &n) < 11 || !n) return 0x80070057 /*E_INVALIDARG*/;
    g->Data1 = a; g->Data2 = (WORD)b; g->Data3 = (WORD)c; for (int i = 0; i < 8; i++) g->Data4[i] = (BYTE)d[i]; return S_OK;
}
HRESULT W w95_CoGetClassObject(const GUID* c, DWORD ctx, void* srv, const GUID* riid, void** pp) { (void)c; (void)ctx; (void)srv; (void)riid; if (pp) *pp = 0; return 0x80040154; /*REGDB_E_CLASSNOTREG*/ }
HRESULT W w95_CreateBindCtx(DWORD r, void** pp) { (void)r; if (pp) *pp = 0; return E_NOTIMPL; }
HRESULT W w95_OleLockRunning(void* o, BOOL l, BOOL c) { (void)o; (void)l; (void)c; return E_NOTIMPL; }
HRESULT W w95_OleSetContainedObject(void* o, BOOL c) { (void)o; (void)c; return E_NOTIMPL; }
HRESULT W w95_CreateDirect3D11DeviceFromDXGIDevice(void* dxgi, void** pp) { (void)dxgi; if (pp) *pp = 0; return E_NOTIMPL; }
HRESULT W w95_SHCreateAssociationRegistration(const GUID* riid, void** pp) { (void)riid; if (pp) *pp = 0; return E_NOTIMPL; }
HRESULT W w95_SHQueryUserNotificationState(int* s) { if (s) *s = 5; /*QUNS_ACCEPTS_NOTIFICATIONS*/ return S_OK; }
BOOL W w95_RoOriginateLanguageException(HRESULT hr, void* msg, void* obj) { (void)hr; (void)msg; (void)obj; return FALSE; }   /* es gibt keine WinRT-Fehlerobjekte */
BOOL W w95_RoTransformError(HRESULT alt, HRESULT neu, void* msg) { (void)alt; (void)neu; (void)msg; return FALSE; }
void W w95_RoFailFastWithErrorContext(HRESULT hr) { (void)hr; ExitProcess(0xC0000409); }
static uint64_t g_uz;
LONG W w95_UuidCreate(GUID* g) {
    if (!g) return 87;
    if (!g_uz) { LARGE_INTEGER q; QueryPerformanceCounter(&q); g_uz = (uint64_t)q.QuadPart * 0x9E3779B97F4A7C15ull ^ GetTickCount64() ^ ((uint64_t)GetCurrentProcessId() << 32) ^ (uint64_t)(uintptr_t)g; }
    uint8_t b[16]; for (int i = 0; i < 16; i += 8) { g_uz ^= g_uz << 13; g_uz ^= g_uz >> 7; g_uz ^= g_uz << 17; memcpy(b + i, &g_uz, 8); }
    b[6] = (uint8_t)((b[6] & 0x0F) | 0x40); b[8] = (uint8_t)((b[8] & 0x3F) | 0x80);
    memcpy(g, b, 16); return 0;
}
/* ntdll: Registrierung per NT-Namen ist nicht nachgebildet (die Win32-Funktionen Reg* gehen) */
LONG W w95_NtOpenKeyEx(void* h, DWORD acc, void* oa, DWORD opt) { (void)h; (void)acc; (void)oa; (void)opt; return (LONG)0xC0000034; }
LONG W w95_NtQueryValueKey(HANDLE h, void* n, int c, void* b, ULONG l, ULONG* r) { (void)h; (void)n; (void)c; (void)b; (void)l; if (r) *r = 0; return (LONG)0xC0000002; }
LONG W w95_NtQueryInformationThread(HANDLE h, int c, void* b, ULONG l, ULONG* r) { (void)h; (void)c; (void)b; (void)l; if (r) *r = 0; return (LONG)0xC0000002; }

/* ───────────── SHLWAPI: URLs ───────────── */
HRESULT W w95_UrlCreateFromPathW(const wchar_t* p, wchar_t* o, DWORD* n, DWORD fl) {
    (void)fl; if (!p || !o || !n) return E_INVALIDARG;
    wchar_t t[2200]; size_t k = 0; const wchar_t* pre = L"file:///";
    if (!wcsncmp(p, L"\\\\", 2)) { pre = L"file:"; }
    else if (!(p[0] && p[1] == L':')) { pre = L"file:///"; }
    for (const wchar_t* q = pre; *q; q++) t[k++] = *q;
    for (; *p && k < 2100; p++) { wchar_t c = *p == L'\\' ? L'/' : *p; if (c == L' ') { t[k++] = L'%'; t[k++] = L'2'; t[k++] = L'0'; } else if (c == L'%') { t[k++] = L'%'; t[k++] = L'2'; t[k++] = L'5'; } else if (c == L'#') { t[k++] = L'%'; t[k++] = L'2'; t[k++] = L'3'; } else t[k++] = c; }
    t[k] = 0; if (*n < k + 1) { *n = (DWORD)k + 1; return E_POINTER; }
    wcscpy(o, t); *n = (DWORD)k; return S_OK;
}
HRESULT W w95_UrlEscapeW(const wchar_t* u, wchar_t* o, DWORD* n, DWORD fl) {
    (void)fl; if (!u || !o || !n) return E_INVALIDARG;
    size_t k = 0; wchar_t* t = (wchar_t*)malloc((wcslen(u) * 9 + 2) * 2); if (!t) return E_OUTOFMEMORY;
    for (; *u; u++) {
        wchar_t c = *u; int roh = (c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z') || wcschr(L"-._~!$&'()*+,;=:@/?#[]%", c);
        if (roh && c < 128) t[k++] = c;
        else { uint8_t b[4]; int bn; if (c < 0x80) { b[0] = (uint8_t)c; bn = 1; } else if (c < 0x800) { b[0] = (uint8_t)(0xC0 | c >> 6); b[1] = (uint8_t)(0x80 | (c & 63)); bn = 2; } else { b[0] = (uint8_t)(0xE0 | c >> 12); b[1] = (uint8_t)(0x80 | ((c >> 6) & 63)); b[2] = (uint8_t)(0x80 | (c & 63)); bn = 3; }
            for (int i = 0; i < bn; i++) { t[k++] = L'%'; t[k++] = L"0123456789ABCDEF"[b[i] >> 4]; t[k++] = L"0123456789ABCDEF"[b[i] & 15]; } }
    }
    t[k] = 0; HRESULT r = S_OK; if (*n < k + 1) { *n = (DWORD)k + 1; r = E_POINTER; } else { wcscpy(o, t); *n = (DWORD)k; } free(t); return r;
}
HRESULT W w95_UrlUnescapeW(wchar_t* u, wchar_t* o, DWORD* n, DWORD fl) {
    if (!u) return E_INVALIDARG; int inplace = (fl & 0x10000000) != 0; /*URL_UNESCAPE_INPLACE*/
    size_t l = wcslen(u); wchar_t* t = (wchar_t*)malloc((l + 1) * 2); if (!t) return E_OUTOFMEMORY; size_t k = 0;
    for (size_t i = 0; i < l;) {
        if (u[i] == L'%' && i + 2 < l + 0 && iswxdigit(u[i + 1]) && iswxdigit(u[i + 2])) {
            unsigned v = (unsigned)wcstoul((wchar_t[]){u[i + 1], u[i + 2], 0}, 0, 16);
            if (v < 0x80) { t[k++] = (wchar_t)v; i += 3; continue; }
            int bn = (v & 0xE0) == 0xC0 ? 2 : (v & 0xF0) == 0xE0 ? 3 : 0; unsigned cp = bn == 2 ? v & 0x1F : v & 0x0F; size_t j = i + 3; int ok = bn != 0;
            for (int q = 1; ok && q < bn; q++) { if (j + 2 < l + 0 + 1 && u[j] == L'%' && iswxdigit(u[j + 1]) && iswxdigit(u[j + 2])) { unsigned w = (unsigned)wcstoul((wchar_t[]){u[j + 1], u[j + 2], 0}, 0, 16); cp = cp << 6 | (w & 63); j += 3; } else ok = 0; }
            if (ok) { t[k++] = (wchar_t)cp; i = j; continue; }
            t[k++] = (wchar_t)v; i += 3; continue;
        }
        t[k++] = u[i++];
    }
    t[k] = 0; HRESULT r = S_OK;
    if (inplace) { wcscpy(u, t); }
    else if (!o || !n) r = E_INVALIDARG;
    else if (*n < k + 1) { *n = (DWORD)k + 1; r = E_POINTER; }
    else { wcscpy(o, t); *n = (DWORD)k; }
    free(t); return r;
}
HRESULT W w95_UrlGetPartW(const wchar_t* u, wchar_t* o, DWORD* n, DWORD teil, DWORD fl) {
    (void)fl; if (!u || !o || !n) return E_INVALIDARG;
    const wchar_t* sc = wcschr(u, L':'); const wchar_t* a = 0; const wchar_t* e = 0;
    if (teil == 1 /*URL_PART_SCHEME*/) { if (!sc) return 1 /*S_FALSE*/; a = u; e = sc; }
    else {
        if (!sc) return 1;
        const wchar_t* r = sc + 1; if (r[0] == L'/' && r[1] == L'/') r += 2; else return 1;
        const wchar_t* ende = r; while (*ende && *ende != L'/' && *ende != L'?' && *ende != L'#') ende++;
        const wchar_t* at = 0; for (const wchar_t* q = r; q < ende; q++) if (*q == L'@') at = q;
        const wchar_t* host = at ? at + 1 : r; const wchar_t* dp = 0;
        if (*host != L'[') for (const wchar_t* q = host; q < ende; q++) if (*q == L':') dp = q;
        if (teil == 2 /*HOSTNAME*/) { a = host; e = dp ? dp : ende; }
        else if (teil == 3 /*USERNAME*/ || teil == 4 /*PASSWORD*/) { if (!at) return 1; const wchar_t* cp = 0; for (const wchar_t* q = r; q < at; q++) if (*q == L':') { cp = q; break; } if (teil == 3) { a = r; e = cp ? cp : at; } else { if (!cp) return 1; a = cp + 1; e = at; } }
        else if (teil == 5 /*PORT*/) { if (!dp) return 1; a = dp + 1; e = ende; }
        else if (teil == 6 /*QUERY*/) { const wchar_t* qm = wcschr(r, L'?'); if (!qm) return 1; a = qm + 1; e = a; while (*e && *e != L'#') e++; }
        else return E_INVALIDARG;
    }
    size_t l = (size_t)(e - a); if (*n < l + 1) { *n = (DWORD)l + 1; return E_POINTER; }
    wmemcpy(o, a, l); o[l] = 0; *n = (DWORD)l; return l ? S_OK : 1;
}

/* ───────────── weitere Funktionen aus dem Teams-Start (zweiter Durchgang) ───────────── */
BOOL W w95_CreateDirectoryExW(const wchar_t* vorlage, const wchar_t* pfad, SECURITY_ATTRIBUTES* sa) { (void)vorlage; return CreateDirectoryW(pfad, sa); }
HANDLE W w95_CreateWaitableTimerA(SECURITY_ATTRIBUTES* sa, BOOL manuell, const char* name) {
    wchar_t wn[260]; if (name) { int i = 0; for (; name[i] && i < 259; i++) wn[i] = (unsigned char)name[i]; wn[i] = 0; }
    return CreateWaitableTimerW(sa, manuell, name ? wn : 0);
}
HANDLE W w95_RegisterEventSourceA(const char* srv, const char* quelle) { (void)srv; (void)quelle; SetLastError(ERROR_NOT_SUPPORTED); return 0; }
BOOL W w95_ReportEventA(HANDLE h, WORD typ, WORD kat, DWORD id, void* sid, WORD n, DWORD dn, const char** s, void* d) { (void)h; (void)typ; (void)kat; (void)id; (void)sid; (void)n; (void)dn; (void)s; (void)d; SetLastError(ERROR_INVALID_HANDLE); return FALSE; }
int w95_isgraph(int c) { return c > 32 && c < 127; }
int w95_iswgraph(unsigned c) { return (c > 32 && c < 127) || (c > 0xA0 && c != 0xFFFF && c != 0xFFFE); }
/* Geraeteschnittstellen: es gibt keine Geraeteschnittstellen-Liste, also eine leere Liste */
ULONG W w95_CM_Get_Device_Interface_List_SizeW(ULONG* n, const GUID* g, const wchar_t* id, ULONG fl) { (void)g; (void)id; (void)fl; if (!n) return 3 /*CR_INVALID_POINTER*/; *n = 1; return 0; }
ULONG W w95_CM_Get_Device_Interface_ListW(const GUID* g, const wchar_t* id, wchar_t* b, ULONG n, ULONG fl) { (void)g; (void)id; (void)fl; if (!b || n < 1) return 3; b[0] = 0; if (n > 1) b[1] = 0; return 0; }
ULONG W w95_CM_Get_Device_Interface_PropertyW(const wchar_t* id, const void* key, ULONG* typ, BYTE* b, ULONG* n, ULONG fl) { (void)id; (void)key; (void)typ; (void)b; (void)n; (void)fl; return 0x25; /*CR_NO_SUCH_VALUE*/ }
ULONG W w95_CM_Register_Notification(void* f, void* ctx, void* cb, void** h) { (void)f; (void)ctx; (void)cb; if (h) *h = 0; return 0x13; /*CR_FAILURE: keine Geraete-Benachrichtigungen*/ }
ULONG W w95_CM_Unregister_Notification(void* h) { (void)h; return 0; }
/* ncrypt/bcrypt: Entschluesselung mit Schluesselobjekt ist hier nicht nachgebildet */
LONG W w95_BCryptGenerateSymmetricKey(void* alg, void** key, void* obj, ULONG ol, void* sec, ULONG sl, ULONG fl) { (void)alg; (void)obj; (void)ol; (void)sec; (void)sl; (void)fl; if (key) *key = 0; return (LONG)0xC00000BB; /*STATUS_NOT_SUPPORTED*/ }
LONG W w95_BCryptSetProperty(void* o, const wchar_t* p, void* b, ULONG n, ULONG fl) { (void)o; (void)p; (void)b; (void)n; (void)fl; return (LONG)0xC00000BB; }
LONG W w95_BCryptDecrypt(void* k, void* in, ULONG il, void* pad, void* iv, ULONG ivl, void* out, ULONG ol, ULONG* r, ULONG fl) { (void)k; (void)in; (void)il; (void)pad; (void)iv; (void)ivl; (void)out; (void)ol; if (r) *r = 0; (void)fl; return (LONG)0xC00000BB; }
LONG W w95_NCryptDecrypt(void* k, void* in, ULONG il, void* pad, void* out, ULONG ol, ULONG* r, ULONG fl) { (void)k; (void)in; (void)il; (void)pad; (void)out; (void)ol; if (r) *r = 0; (void)fl; return (LONG)0x80090029; /*NTE_NOT_SUPPORTED*/ }
HRESULT W w95_SHCreateStreamOnFileEx(const wchar_t* f, DWORD mode, DWORD attr, BOOL neu, void* vorlage, void** pp) { (void)f; (void)mode; (void)attr; (void)neu; (void)vorlage; if (pp) *pp = 0; return E_NOTIMPL; }

/* ───────────── HSTRING (WinRT-Zeichenketten): weitere Funktionen ───────────── */
extern void* w95_hstr_neu_roh(UINT32 n);
extern HRESULT W w95_WindowsCreateString(const wchar_t* s, UINT32 n, void** h);
extern const wchar_t* W w95_WindowsGetStringRawBuffer(void* h, UINT32* n);
HRESULT W w95_WindowsDuplicateString(void* h, void** out) { UINT32 n; const wchar_t* s = w95_WindowsGetStringRawBuffer(h, &n); return w95_WindowsCreateString(s, n, out); }
BOOL W w95_WindowsIsStringEmpty(void* h) { UINT32 n; w95_WindowsGetStringRawBuffer(h, &n); return n == 0; }
HRESULT W w95_WindowsStringHasEmbeddedNull(void* h, BOOL* r) { UINT32 n; const wchar_t* s = w95_WindowsGetStringRawBuffer(h, &n); BOOL e = FALSE; for (UINT32 i = 0; i < n; i++) if (!s[i]) { e = TRUE; break; } if (r) *r = e; return S_OK; }
HRESULT W w95_WindowsCompareStringOrdinal(void* a, void* b, INT32* r) {
    UINT32 na, nb; const wchar_t* sa = w95_WindowsGetStringRawBuffer(a, &na); const wchar_t* sb = w95_WindowsGetStringRawBuffer(b, &nb);
    UINT32 m = na < nb ? na : nb; INT32 v = 0; for (UINT32 i = 0; i < m && !v; i++) v = (INT32)sa[i] - (INT32)sb[i];
    if (!v) v = na < nb ? -1 : na > nb ? 1 : 0; if (r) *r = v < 0 ? -1 : v > 0 ? 1 : 0; return S_OK;
}
HRESULT W w95_WindowsConcatString(void* a, void* b, void** out) {
    UINT32 na, nb; const wchar_t* sa = w95_WindowsGetStringRawBuffer(a, &na); const wchar_t* sb = w95_WindowsGetStringRawBuffer(b, &nb);
    if (!out) return E_INVALIDARG; if (!na) return w95_WindowsDuplicateString(b, out); if (!nb) return w95_WindowsDuplicateString(a, out);
    wchar_t* t = (wchar_t*)malloc((na + nb + 1) * 2); if (!t) return E_OUTOFMEMORY; memcpy(t, sa, na * 2); memcpy(t + na, sb, nb * 2);
    HRESULT r = w95_WindowsCreateString(t, na + nb, out); free(t); return r;
}
HRESULT W w95_WindowsSubstring(void* h, UINT32 start, void** out) {
    UINT32 n; const wchar_t* s = w95_WindowsGetStringRawBuffer(h, &n); if (!out) return E_INVALIDARG; if (start > n) return ((HRESULT)0x8000000B); return w95_WindowsCreateString(s + start, n - start, out);
}
HRESULT W w95_WindowsSubstringWithSpecifiedLength(void* h, UINT32 start, UINT32 len, void** out) {
    UINT32 n; const wchar_t* s = w95_WindowsGetStringRawBuffer(h, &n); if (!out) return E_INVALIDARG; if (start > n || len > n - start) return ((HRESULT)0x8000000B); return w95_WindowsCreateString(s + start, len, out);
}
/* Zeichenkette in zwei Schritten aufbauen: der Puffer ist selbst schon die fertige heap-Zeichenkette */
HRESULT W w95_WindowsPreallocateStringBuffer(UINT32 n, wchar_t** buf, void** h) {
    if (!buf || !h) return E_POINTER; if (!n) { *buf = 0; *h = 0; return S_OK; }
    void* x = w95_hstr_neu_roh(n); if (!x) return E_OUTOFMEMORY;
    *buf = (wchar_t*)((char*)x + 24); *h = x; return S_OK;   /* Zeichen folgen direkt hinter dem 24-Byte-Kopf (x64) */
}
HRESULT W w95_WindowsPromoteStringBuffer(void* h, void** out) { if (!out) return E_POINTER; *out = h; return S_OK; }
HRESULT W w95_WindowsDeleteStringBuffer(void* h) { if (h) { extern HRESULT W w95_WindowsDeleteString(void*); w95_WindowsDeleteString(h); } return S_OK; }

/* ───── weitere Einsprungpunkte (Teams: Netzwerk-/Zertifikatsbibliotheken) ───── */
extern int w95__wsopen_dispatch(const wchar_t* p, int fl, int sh, int pm, int* fh, int secure);
errno_t __cdecl w95__wsopen_s(int* fh, const wchar_t* p, int fl, int sh, int pm) { if (!fh) return EINVAL; return w95__wsopen_dispatch(p, fl, sh, pm, fh, 1); }
errno_t __cdecl w95_strerror_s(char* b, size_t n, int e) { if (!b || !n) return EINVAL; const char* t = strerror(e); size_t l = strlen(t); if (l >= n) { b[0] = 0; return ERANGE; } memcpy(b, t, l + 1); return 0; }
static int b64w(wchar_t c) { if (c >= L'A' && c <= L'Z') return c - L'A'; if (c >= L'a' && c <= L'z') return c - L'a' + 26; if (c >= L'0' && c <= L'9') return c - L'0' + 52; if (c == L'+') return 62; if (c == L'/') return 63; return -1; }
/* CRYPT_STRING_BASE64 (1), BASE64HEADER (0), BINARY (2), BASE64_ANY (6), ANY (7), BASE64REQUESTHEADER (3), BASE64X509CRLHEADER (9): Base64 mit/ohne Kopfzeilen */
BOOL WINAPI w95_CryptStringToBinaryW(const wchar_t* s, DWORD cch, DWORD fl, BYTE* out, DWORD* n, DWORD* skip, DWORD* used) {
    if (!s || !n) { SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
    if (!cch) cch = (DWORD)wcslen(s);
    DWORD f = fl & 0xFFFF; if (skip) *skip = 0; if (used) *used = 0;
    if (f == 2) { if (out && *n >= cch) memcpy(out, s, cch); BOOL ok = out && *n >= cch; *n = cch; if (!ok && out) SetLastError(ERROR_MORE_DATA); return ok || !out; }
    if (f != 0 && f != 1 && f != 3 && f != 6 && f != 7 && f != 9 && f != 0xB) { SetLastError(ERROR_NOT_SUPPORTED); return FALSE; }
    DWORD o = 0; unsigned acc = 0; int bits = 0; DWORD i = 0;
    while (i < cch) {
        if (s[i] == L'-' && i + 4 < cch && s[i + 1] == L'-' && s[i + 2] == L'-') { while (i < cch && s[i] != L'\n') i++; continue; }   /* ----- BEGIN ... ----- */
        int v = b64w(s[i++]); if (v < 0) { if (s[i - 1] == L'=') break; continue; }
        acc = (acc << 6) | (unsigned)v; bits += 6;
        if (bits >= 8) { bits -= 8; if (out && o < *n) out[o] = (BYTE)(acc >> bits); o++; }
    }
    if (used) *used = 1;
    if (out && o > *n) { *n = o; SetLastError(ERROR_MORE_DATA); return FALSE; }
    *n = o; return TRUE;
}
void* WINAPI w95_PFXImportCertStore(void* blob, const wchar_t* pw, DWORD fl) { (void)blob; (void)pw; (void)fl; SetLastError(ERROR_NOT_SUPPORTED); return 0; }   /* kein Zertifikatsspeicher fuer PKCS#12 */
void* WINAPI w95_InitSecurityInterfaceW(void) { return 0; }   /* kein SSPI/Schannel vorhanden */

/* ───── WinINet: Sitzungen lassen sich oeffnen, Verbindungen schlagen ehrlich fehl (ERROR_INTERNET_CANNOT_CONNECT 12029) ───── */
#define WI_FEHL do { SetLastError(12029); } while (0)
static char g_wi_h[16];
void* WINAPI w95_InternetOpenW(const wchar_t* a, DWORD t, const wchar_t* p, const wchar_t* b, DWORD f) { (void)a; (void)t; (void)p; (void)b; (void)f; return g_wi_h; }
void* WINAPI w95_InternetConnectW(void* h, const wchar_t* s, WORD port, const wchar_t* u, const wchar_t* pw, DWORD sv, DWORD f, DWORD_PTR c) { (void)h; (void)s; (void)port; (void)u; (void)pw; (void)sv; (void)f; (void)c; WI_FEHL; return 0; }
void* WINAPI w95_HttpOpenRequestW(void* h, const wchar_t* v, const wchar_t* o, const wchar_t* ver, const wchar_t* r, const wchar_t** a, DWORD f, DWORD_PTR c) { (void)h; (void)v; (void)o; (void)ver; (void)r; (void)a; (void)f; (void)c; WI_FEHL; return 0; }
BOOL WINAPI w95_HttpSendRequestW(void* h, const wchar_t* hd, DWORD hl, void* o, DWORD ol) { (void)h; (void)hd; (void)hl; (void)o; (void)ol; WI_FEHL; return FALSE; }
BOOL WINAPI w95_HttpAddRequestHeadersW(void* h, const wchar_t* hd, DWORD hl, DWORD m) { (void)h; (void)hd; (void)hl; (void)m; WI_FEHL; return FALSE; }
BOOL WINAPI w95_HttpQueryInfoW(void* h, DWORD l, void* b, DWORD* n, DWORD* i) { (void)h; (void)l; (void)b; (void)n; (void)i; WI_FEHL; return FALSE; }
BOOL WINAPI w95_InternetQueryDataAvailable(void* h, DWORD* n, DWORD f, DWORD_PTR c) { (void)h; (void)f; (void)c; if (n) *n = 0; WI_FEHL; return FALSE; }
BOOL WINAPI w95_InternetQueryOptionW(void* h, DWORD o, void* b, DWORD* n) { (void)h; (void)o; (void)b; (void)n; SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
BOOL WINAPI w95_InternetSetOptionW(void* h, DWORD o, void* b, DWORD n) { (void)h; (void)o; (void)b; (void)n; return TRUE; }
void* WINAPI w95_InternetSetStatusCallbackA(void* h, void* cb) { (void)h; (void)cb; return 0; }
void* WINAPI w95_InternetSetStatusCallbackW(void* h, void* cb) { (void)h; (void)cb; return 0; }
BOOL WINAPI w95_InternetCheckConnectionA(const char* u, DWORD f, DWORD r) { (void)u; (void)f; (void)r; WI_FEHL; return FALSE; }
BOOL WINAPI w95_InternetCheckConnectionW(const wchar_t* u, DWORD f, DWORD r) { (void)u; (void)f; (void)r; WI_FEHL; return FALSE; }

/* NETAPI32: dieser Rechner ist nicht in Azure AD / Entra eingebunden */
HRESULT WINAPI w95_NetGetAadJoinInformation(const wchar_t* tenant, void** info) { (void)tenant; if (info) *info = 0; return S_OK; }
void WINAPI w95_NetFreeAadJoinInformation(void* info) { (void)info; }

/* ───── ehrlich fehlschlagende Ersatz-Einsprungpunkte fuer System-DLLs, die Win95OS nicht besitzt (Teams laedt sie per Delay-Load) ───── */
void WINAPI w95_GdiplusShutdown(ULONG_PTR t) { (void)t; }
int WINAPI w95_GdiplusStartup(ULONG_PTR* t, const void* in, void* out) { (void)in; (void)out; if (t) *t = 0; return 6; }
void* WINAPI w95_GdipAlloc(size_t n) { return HeapAlloc(GetProcessHeap(), 0, n); }
void WINAPI w95_GdipFree(void* p) { if (p) HeapFree(GetProcessHeap(), 0, p); }
int WINAPI w95_GdipBitmapLockBits(void* a, void* b, void* c, void* d, void* e) { (void)a; (void)b; (void)c; (void)d; (void)e; return 6; }
int WINAPI w95_GdipBitmapUnlockBits(void* a, void* b, void* c, void* d, void* e) { (void)a; (void)b; (void)c; (void)d; (void)e; return 6; }
int WINAPI w95_GdipCloneImage(void* a, void* b, void* c, void* d, void* e) { (void)a; (void)b; (void)c; (void)d; (void)e; return 6; }
int WINAPI w95_GdipCreateBitmapFromHBITMAP(void* a, void* b, void* c, void* d, void* e) { (void)a; (void)b; (void)c; (void)d; (void)e; return 6; }
int WINAPI w95_GdipDisposeImage(void* a, void* b, void* c, void* d, void* e) { (void)a; (void)b; (void)c; (void)d; (void)e; return 6; }
int WINAPI w95_GdipGetImageEncoders(void* a, void* b, void* c, void* d, void* e) { (void)a; (void)b; (void)c; (void)d; (void)e; return 6; }
int WINAPI w95_GdipGetImageEncodersSize(void* a, void* b, void* c, void* d, void* e) { (void)a; (void)b; (void)c; (void)d; (void)e; return 6; }
int WINAPI w95_GdipGetImageHeight(void* a, void* b, void* c, void* d, void* e) { (void)a; (void)b; (void)c; (void)d; (void)e; return 6; }
int WINAPI w95_GdipGetImageWidth(void* a, void* b, void* c, void* d, void* e) { (void)a; (void)b; (void)c; (void)d; (void)e; return 6; }
int WINAPI w95_GdipSaveImageToStream(void* a, void* b, void* c, void* d, void* e) { (void)a; (void)b; (void)c; (void)d; (void)e; return 6; }
void WINAPI w95_HidD_GetHidGuid(GUID* g) { static const GUID h = { 0x4D1E55B2, 0xF16F, 0x11CF, { 0x88, 0xCB, 0x00, 0x11, 0x11, 0x00, 0x00, 0x30 } }; if (g) *g = h; }
BOOLEAN WINAPI w95_HidD_GetFeature(void* h, void* b, ULONG n, ULONG m) { (void)h; (void)b; (void)n; (void)m; return FALSE; }
BOOLEAN WINAPI w95_HidD_GetIndexedString(void* h, void* b, ULONG n, ULONG m) { (void)h; (void)b; (void)n; (void)m; return FALSE; }
BOOLEAN WINAPI w95_HidD_GetManufacturerString(void* h, void* b, ULONG n, ULONG m) { (void)h; (void)b; (void)n; (void)m; return FALSE; }
BOOLEAN WINAPI w95_HidD_GetPhysicalDescriptor(void* h, void* b, ULONG n, ULONG m) { (void)h; (void)b; (void)n; (void)m; return FALSE; }
BOOLEAN WINAPI w95_HidD_SetFeature(void* h, void* b, ULONG n, ULONG m) { (void)h; (void)b; (void)n; (void)m; return FALSE; }
BOOLEAN WINAPI w95_HidD_SetOutputReport(void* h, void* b, ULONG n, ULONG m) { (void)h; (void)b; (void)n; (void)m; return FALSE; }
LONG WINAPI w95_HidP_GetSpecificButtonCaps(void* a, void* b, void* c, void* d, void* e, void* f, void* g, void* h) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; return (LONG)0xC0110001; }
LONG WINAPI w95_HidP_GetSpecificValueCaps(void* a, void* b, void* c, void* d, void* e, void* f, void* g, void* h) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; return (LONG)0xC0110001; }
LONG WINAPI w95_HidP_GetUsageValueArray(void* a, void* b, void* c, void* d, void* e, void* f, void* g, void* h) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; return (LONG)0xC0110001; }
LONG WINAPI w95_HidP_InitializeReportForID(void* a, void* b, void* c, void* d, void* e, void* f, void* g, void* h) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; return (LONG)0xC0110001; }
LONG WINAPI w95_HidP_MaxUsageListLength(void* a, void* b, void* c, void* d, void* e, void* f, void* g, void* h) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; return (LONG)0xC0110001; }
LONG WINAPI w95_HidP_SetUsageValue(void* a, void* b, void* c, void* d, void* e, void* f, void* g, void* h) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; return (LONG)0xC0110001; }
LONG WINAPI w95_HidP_SetUsageValueArray(void* a, void* b, void* c, void* d, void* e, void* f, void* g, void* h) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; return (LONG)0xC0110001; }
LONG WINAPI w95_HidP_SetUsages(void* a, void* b, void* c, void* d, void* e, void* f, void* g, void* h) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; return (LONG)0xC0110001; }
LONG WINAPI w95_HidP_UnsetUsages(void* a, void* b, void* c, void* d, void* e, void* f, void* g, void* h) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; return (LONG)0xC0110001; }
DWORD WINAPI w95_CredUIPromptForWindowsCredentialsW(void* a, DWORD b, ULONG* c, const void* d, ULONG e, void** f, ULONG* g, BOOL* h, DWORD i) { (void)a; (void)b; (void)c; (void)d; (void)e; if (f) *f = 0; if (g) *g = 0; (void)h; (void)i; return 1223; }
BOOL WINAPI w95_CredUnPackAuthenticationBufferW(DWORD a, void* b, DWORD c, wchar_t* d, DWORD* e, wchar_t* f, DWORD* g, wchar_t* h, DWORD* i) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; SetLastError(ERROR_NOT_SUPPORTED); return FALSE; }
HRESULT WINAPI w95_FindMimeFromData(void* a, const wchar_t* u, void* b, DWORD n, const wchar_t* m, DWORD f, wchar_t** o, DWORD r) { (void)a; (void)u; (void)b; (void)n; (void)m; (void)f; (void)r; if (o) *o = 0; return (HRESULT)0x80004005; }
BOOL WINAPI w95_SymFromAddrW(HANDLE p, DWORD64 a, DWORD64* d, void* s) { (void)p; (void)a; if (d) *d = 0; (void)s; return FALSE; }
BOOL WINAPI w95_SymGetModuleInfoW64(HANDLE p, DWORD64 a, void* i) { (void)p; (void)a; (void)i; return FALSE; }
DWORD WINAPI w95_RasEnumConnectionsW(void* r, DWORD* cb, DWORD* c) { (void)r; if (cb) *cb = 0; if (c) *c = 0; return 0; }
DWORD WINAPI w95_WlanOpenHandle(DWORD v, void* r, DWORD* nv, HANDLE* h) { (void)v; (void)r; if (nv) *nv = 0; if (h) *h = 0; return 1062; }
DWORD WINAPI w95_WlanCloseHandle(HANDLE h, void* r) { (void)h; (void)r; return 0; }
DWORD WINAPI w95_WlanEnumInterfaces(HANDLE h, void* r, void** l) { (void)h; (void)r; if (l) *l = 0; return 1062; }
DWORD WINAPI w95_WlanQueryInterface(HANDLE h, const GUID* g, int o, void* r, DWORD* n, void** d, int* t) { (void)h; (void)g; (void)o; (void)r; if (n) *n = 0; if (d) *d = 0; (void)t; return 1062; }
void WINAPI w95_WlanFreeMemory(void* p) { (void)p; }
BOOL WINAPI w95_WinHttpQueryDataAvailable(HANDLE h, DWORD* n) { (void)h; if (n) *n = 0; SetLastError(12029); return FALSE; }
DWORD WINAPI w95_WinHttpWebSocketClose(HANDLE h, USHORT s, void* r, DWORD l) { (void)h; (void)s; (void)r; (void)l; return 12029; }
DWORD WINAPI w95_WinHttpWebSocketShutdown(HANDLE h, USHORT s, void* r, DWORD l) { (void)h; (void)s; (void)r; (void)l; return 12029; }
HANDLE WINAPI w95_WinHttpWebSocketCompleteUpgrade(HANDLE h, DWORD_PTR c) { (void)h; (void)c; SetLastError(12029); return 0; }
void* WINAPI w95_CertCreateSelfSignCertificate(void* a, void* b, DWORD c, void* d, void* e, void* f, void* g, void* h) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; SetLastError(ERROR_NOT_SUPPORTED); return 0; }
BOOL WINAPI w95_CryptEncodeObjectEx(void* a, void* b, void* c, void* d, void* e, void* f, void* g, void* h) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; SetLastError(ERROR_NOT_SUPPORTED); return FALSE; }
BOOL WINAPI w95_CryptExportPublicKeyInfo(void* a, void* b, void* c, void* d, void* e, void* f, void* g, void* h) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; SetLastError(ERROR_NOT_SUPPORTED); return FALSE; }
BOOL WINAPI w95_CryptHashCertificate2(void* a, void* b, void* c, void* d, void* e, void* f, void* g, void* h) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; SetLastError(ERROR_NOT_SUPPORTED); return FALSE; }
BOOL WINAPI w95_CryptSignAndEncodeCertificate(void* a, void* b, void* c, void* d, void* e, void* f, void* g, void* h) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; SetLastError(ERROR_NOT_SUPPORTED); return FALSE; }
HRESULT WINAPI w95_MFCreateDeviceSourceActivate(void* a, void* b, void* c, void* d, void* e, void* f) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; return (HRESULT)0x80004001; }
HRESULT WINAPI w95_MFCreateMPEG4MediaSink(void* a, void* b, void* c, void* d, void* e, void* f) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; return (HRESULT)0x80004001; }
HRESULT WINAPI w95_MFCreateTranscodeProfile(void* a, void* b, void* c, void* d, void* e, void* f) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; return (HRESULT)0x80004001; }
HRESULT WINAPI w95_MFCreateTranscodeSinkActivate(void* a, void* b, void* c, void* d, void* e, void* f) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; return (HRESULT)0x80004001; }
HRESULT WINAPI w95_MFCreateSinkWriterFromMediaSink(void* a, void* b, void* c, void* d, void* e, void* f) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; return (HRESULT)0x80004001; }
HRESULT WINAPI w95_MFCreateSinkWriterFromURL(void* a, void* b, void* c, void* d, void* e, void* f) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; return (HRESULT)0x80004001; }
HRESULT WINAPI w95_MFCreateSourceReaderFromURL(void* a, void* b, void* c, void* d, void* e, void* f) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; return (HRESULT)0x80004001; }
HRESULT WINAPI w95_MFCreateFile(void* a, void* b, void* c, void* d, void* e, void* f) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; return (HRESULT)0x80004001; }
HRESULT WINAPI w95_MFCreateMediaTypeFromProperties(void* a, void* b, void* c, void* d, void* e, void* f) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; return (HRESULT)0x80004001; }
HRESULT WINAPI w95_MFCreatePropertiesFromMediaType(void* a, void* b, void* c, void* d, void* e, void* f) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; return (HRESULT)0x80004001; }
HRESULT WINAPI w95_MFCreateVideoSampleAllocatorEx(void* a, void* b, void* c, void* d, void* e, void* f) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; return (HRESULT)0x80004001; }
HRESULT WINAPI w95_MFTRegisterLocal(void* a, void* b, void* c, void* d, void* e, void* f) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; return (HRESULT)0x80004001; }
HRESULT WINAPI w95_MFShutdownObject(void* o) { (void)o; return 0; }
HRESULT WINAPI w95_MFCopyImage(BYTE* d, LONG ds, const BYTE* s, LONG ss, DWORD w, DWORD h) { if (!d || !s) return (HRESULT)0x80070057; for (DWORD y = 0; y < h; y++) memcpy(d + (LONG64)y * ds, s + (LONG64)y * ss, w); return 0; }
BOOL WINAPI w95_RoOriginateError(HRESULT h, void* m) { (void)h; (void)m; return TRUE; }
HRESULT WINAPI w95_D3DGetBlobPart(const void* a, size_t b, int c, const void* d, void** e) { (void)a; (void)b; (void)c; (void)d; if (e) *e = 0; return (HRESULT)0x80004001; }
HRESULT WINAPI w95_D3DReflect(const void* a, size_t b, int c, const void* d, void** e) { (void)a; (void)b; (void)c; (void)d; if (e) *e = 0; return (HRESULT)0x80004001; }
HRESULT WINAPI w95_D3DReflectLibrary(const void* a, size_t b, int c, const void* d, void** e) { (void)a; (void)b; (void)c; (void)d; if (e) *e = 0; return (HRESULT)0x80004001; }
HRESULT WINAPI w95_MddTryCreatePackageDependency(void* a, const wchar_t* b, void* c, int d, int e, const wchar_t* f, int g, void** h) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; if (h) *h = 0; return (HRESULT)0x80004001; }
HRESULT WINAPI w95_MddAddPackageDependency(const wchar_t* a, void* b, int c, void** d, wchar_t** e) { (void)a; (void)b; (void)c; if (d) *d = 0; if (e) *e = 0; return (HRESULT)0x80004001; }
void WINAPI w95_MddRemovePackageDependency(void* c) { (void)c; }
HANDLE WINAPI w95_OpenThreadWaitChainSession(DWORD f, void* c) { (void)f; (void)c; SetLastError(ERROR_NOT_SUPPORTED); return 0; }
BOOL WINAPI w95_GetThreadWaitChain(HANDLE h, DWORD_PTR c, DWORD f, DWORD t, DWORD* n, void* a, BOOL* cy) { (void)h; (void)c; (void)f; (void)t; if (n) *n = 0; (void)a; if (cy) *cy = FALSE; SetLastError(ERROR_NOT_SUPPORTED); return FALSE; }
void WINAPI w95_CloseThreadWaitChainSession(HANDLE h) { (void)h; }
void WINAPI w95_RegisterWaitChainCOMCallback(void* a, void* b) { (void)a; (void)b; }
HRESULT WINAPI w95_WerReportCreate(void* a, void* b, void* c, void* d, void* e, void* f) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; return (HRESULT)0x80004001; }
HRESULT WINAPI w95_WerReportAddDump(void* a, void* b, void* c, void* d, void* e, void* f) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; return (HRESULT)0x80004001; }
HRESULT WINAPI w95_WerReportSetParameter(void* a, void* b, void* c, void* d, void* e, void* f) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; return (HRESULT)0x80004001; }
HRESULT WINAPI w95_WerReportSubmit(void* a, void* b, void* c, void* d, void* e, void* f) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; return (HRESULT)0x80004001; }
HRESULT WINAPI w95_WerReportCloseHandle(void* h) { (void)h; return 0; }
/* DXCore: keine Adapter-Fabrik (Grafikadapter werden ueber das Win95OS-eigene DXGI-Modul gemeldet) */
HRESULT WINAPI w95_DXCoreCreateAdapterFactory(const GUID* iid, void** out) { (void)iid; if (out) *out = 0; return (HRESULT)0x80004001; }
/* ntdll: Heap-Zuordnung loesen (Win95OS verfolgt keine Modul-Heap-Zuordnung) und Geraetefamilie */
LONG WINAPI w95_RtlDisownModuleHeapAllocation(HANDLE heap, void* mem) { (void)heap; (void)mem; return 0; }
LONG WINAPI w95_RtlVerifyVersionInfo(void* vi, DWORD mask, ULONGLONG cond) { (void)vi; (void)mask; (void)cond; return 0; }
DWORD WINAPI w95_RtlConvertDeviceFamilyInfoToString(DWORD* sf, DWORD* sd, wchar_t* fam, wchar_t* form) {
    static const wchar_t f[] = L"Windows.Desktop", d[] = L"Desktop"; DWORD nf = sizeof f, nd = sizeof d;
    if (!sf || !sd) return 0xC000000D;
    if (*sf < nf || *sd < nd) { *sf = nf; *sd = nd; return 0xC0000023; }
    *sf = nf; *sd = nd; if (fam) memcpy(fam, f, nf); if (form) memcpy(form, d, nd); return 0;
}

/* Job-Objekte: Win95OS fuehrt keine Prozessgruppen; Abfragen liefern leere/Null-Angaben (keine zugeordneten Prozesse) */
BOOL WINAPI w95_QueryInformationJobObject(HANDLE j, int k, void* b, DWORD n, DWORD* r) {
    (void)j; DWORD l;
    switch (k) { case 1: l = 48; break; case 2: l = 64; break; case 3: l = 8 + sizeof(ULONG_PTR); break; case 4: l = 72; break; case 9: l = 144; break; case 12: l = 16; break; default: SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
    if (r) *r = l; if (!b || n < l) { SetLastError(ERROR_BAD_LENGTH); return FALSE; }
    memset(b, 0, l); return TRUE;
}

UINT_PTR WINAPI w95_Ord_OLEAUT32_146(void) { OutputDebugStringA("[windows] Aufruf OLEAUT32 #146 (Name unbekannt, nicht unterstuetzt)\n"); return 0; }
UINT_PTR WINAPI w95_Ord_OLEAUT32_161(void) { OutputDebugStringA("[windows] Aufruf OLEAUT32 #161 (Name unbekannt, nicht unterstuetzt)\n"); return 0; }
UINT_PTR WINAPI w95_Ord_OLEAUT32_163(void) { OutputDebugStringA("[windows] Aufruf OLEAUT32 #163 (Name unbekannt, nicht unterstuetzt)\n"); return 0; }
UINT_PTR WINAPI w95_Ord_OLEAUT32_183(void) { OutputDebugStringA("[windows] Aufruf OLEAUT32 #183 (Name unbekannt, nicht unterstuetzt)\n"); return 0; }
UINT_PTR WINAPI w95_Ord_OLEAUT32_184(void) { OutputDebugStringA("[windows] Aufruf OLEAUT32 #184 (Name unbekannt, nicht unterstuetzt)\n"); return 0; }
UINT_PTR WINAPI w95_Ord_OLEAUT32_186(void) { OutputDebugStringA("[windows] Aufruf OLEAUT32 #186 (Name unbekannt, nicht unterstuetzt)\n"); return 0; }
UINT_PTR WINAPI w95_Ord_OLEAUT32_277(void) { OutputDebugStringA("[windows] Aufruf OLEAUT32 #277 (Name unbekannt, nicht unterstuetzt)\n"); return 0; }
UINT_PTR WINAPI w95_Ord_OLEAUT32_417(void) { OutputDebugStringA("[windows] Aufruf OLEAUT32 #417 (Name unbekannt, nicht unterstuetzt)\n"); return 0; }
UINT_PTR WINAPI w95_Ord_OLEAUT32_420(void) { OutputDebugStringA("[windows] Aufruf OLEAUT32 #420 (Name unbekannt, nicht unterstuetzt)\n"); return 0; }
UINT_PTR WINAPI w95_Ord_OLEAUT32_442(void) { OutputDebugStringA("[windows] Aufruf OLEAUT32 #442 (Name unbekannt, nicht unterstuetzt)\n"); return 0; }
UINT_PTR WINAPI w95_Ord_SHELL32_2(void) { OutputDebugStringA("[windows] Aufruf SHELL32 #2 (Name unbekannt, nicht unterstuetzt)\n"); return 0; }
UINT_PTR WINAPI w95_Ord_SHELL32_4(void) { OutputDebugStringA("[windows] Aufruf SHELL32 #4 (Name unbekannt, nicht unterstuetzt)\n"); return 0; }
UINT_PTR WINAPI w95_Ord_SHELL32_644(void) { OutputDebugStringA("[windows] Aufruf SHELL32 #644 (Name unbekannt, nicht unterstuetzt)\n"); return 0; }
UINT_PTR WINAPI w95_Ord_SHELL32_645(void) { OutputDebugStringA("[windows] Aufruf SHELL32 #645 (Name unbekannt, nicht unterstuetzt)\n"); return 0; }
UINT_PTR WINAPI w95_Ord_SHLWAPI_184(void) { OutputDebugStringA("[windows] Aufruf SHLWAPI #184 (Name unbekannt, nicht unterstuetzt)\n"); return 0; }
UINT_PTR WINAPI w95_Ord_SHLWAPI_213(void) { OutputDebugStringA("[windows] Aufruf SHLWAPI #213 (Name unbekannt, nicht unterstuetzt)\n"); return 0; }
UINT_PTR WINAPI w95_Ord_SHLWAPI_214(void) { OutputDebugStringA("[windows] Aufruf SHLWAPI #214 (Name unbekannt, nicht unterstuetzt)\n"); return 0; }
UINT_PTR WINAPI w95_Ord_SHLWAPI_633(void) { OutputDebugStringA("[windows] Aufruf SHLWAPI #633 (Name unbekannt, nicht unterstuetzt)\n"); return 0; }
UINT_PTR WINAPI w95_Ord_WINSPOOL_203(void) { OutputDebugStringA("[windows] Aufruf WINSPOOL.DRV #203 (Name unbekannt, nicht unterstuetzt)\n"); return 0; }
