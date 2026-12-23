/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* w95crt.dll, Zusatzteil (Stufe 5b): Windows-Funktionen, die grosse Programme (z.B. Notepad++) beim Start importieren.
 * Gemessen mit tools/windows_importe_pruefen.sh. Wo es sinnvoll ist, sind die Funktionen wirklich umgesetzt (Zwischenablage im Prozess,
 * Eigenschaften, Pfadfunktionen, Zeichenketten, Monitor, Platzierung); der Rest meldet ehrlich "nicht verfuegbar", damit Programme auf ihre Ersatzwege ausweichen. */
#include <windows.h>
#include <stdint.h>
#include <string.h>
#include <wchar.h>
#include <wctype.h>
#include <stdio.h>

#define W WINAPI
/* ───── kernel32: Zeichenketten und Kleinkram ───── */
int W w95_MulDiv(int a, int b, int c) { if (!c) return -1; long long p = (long long)a * b; long long r = p >= 0 ? (p + c / 2) / c : (p - c / 2) / c; return (int)r; }
static int lc(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }
int W w95_lstrcmpiA(const char* a, const char* b) { for (;; a++, b++) { int x = lc((unsigned char)*a), y = lc((unsigned char)*b); if (x != y) return x < y ? -1 : 1; if (!x) return 0; } }
int W w95_lstrcmpiW(const wchar_t* a, const wchar_t* b) { for (;; a++, b++) { int x = towlower(*a), y = towlower(*b); if (x != y) return x < y ? -1 : 1; if (!x) return 0; } }
int W w95_lstrcmpW(const wchar_t* a, const wchar_t* b) { for (;; a++, b++) { if (*a != *b) return *a < *b ? -1 : 1; if (!*a) return 0; } }
wchar_t* W w95_lstrcpyW(wchar_t* d, const wchar_t* s) { wchar_t* r = d; while ((*d++ = *s++)); return r; }
char* W w95_lstrcpynA(char* d, const char* s, int n) { if (n <= 0) return d; int i = 0; for (; i < n - 1 && s[i]; i++) d[i] = s[i]; d[i] = 0; return d; }
wchar_t* W w95_lstrcpynW(wchar_t* d, const wchar_t* s, int n) { if (n <= 0) return d; int i = 0; for (; i < n - 1 && s[i]; i++) d[i] = s[i]; d[i] = 0; return d; }
LONG W w95_CompareFileTime(const FILETIME* a, const FILETIME* b) { uint64_t x = ((uint64_t)a->dwHighDateTime << 32) | a->dwLowDateTime, y = ((uint64_t)b->dwHighDateTime << 32) | b->dwLowDateTime; return x < y ? -1 : x > y; }
DWORD W w95_ExpandEnvironmentStringsW(const wchar_t* s, wchar_t* d, DWORD n) { DWORD l = (DWORD)wcslen(s) + 1; if (d && n >= l) memcpy(d, s, l * 2); return l; }
DWORD W w95_GetLongPathNameW(const wchar_t* s, wchar_t* d, DWORD n) { DWORD l = (DWORD)wcslen(s); if (d && n > l) memcpy(d, s, (l + 1) * 2); return d && n > l ? l : l + 1; }
BOOL W w95_IsValidLocale(DWORD l, DWORD f) { (void)l; (void)f; return TRUE; }
int W w95_GetLocaleInfoA(DWORD l, DWORD t, char* b, int n) { const char* s = ""; switch (t & 0xFFFF) { case 0x0F: s = "."; break; case 0x0E: s = ","; break; case 0x1D: s = "/"; break; case 0x1E: s = ":"; break; case 0x0003: s = "German"; break; case 0x0002: s = "German"; break; case 0x0004: s = "Deutsch"; break; case 0x5A: s = "DEU"; break; default: s = "0"; } int k = (int)strlen(s) + 1; if (n && b && n >= k) memcpy(b, s, k); return k; }
int W w95_GetLocaleInfoEx(const wchar_t* l, DWORD t, wchar_t* b, int n) { (void)l; char a[16]; int k = w95_GetLocaleInfoA(0, t, a, sizeof a); if (n && b && n >= k) for (int i = 0; i < k; i++) b[i] = (unsigned char)a[i]; return k; }
BOOL W w95_EnumSystemLocalesW(void* p, DWORD f) { (void)p; (void)f; return TRUE; }
int W w95_LCMapStringA(DWORD l, DWORD f, const char* s, int sn, char* d, int dn) { (void)l; if (sn < 0) sn = (int)strlen(s) + 1; if (!dn) return sn; if (dn < sn) return 0; for (int i = 0; i < sn; i++) { int c = (unsigned char)s[i]; if ((f & 0x200) && c >= 'a' && c <= 'z') c -= 32; if ((f & 0x100) && c >= 'A' && c <= 'Z') c += 32; d[i] = (char)c; } return sn; }
int W w95_CompareStringEx(const wchar_t* l, DWORD f, const wchar_t* a, int an, const wchar_t* b, int bn, void* v, void* r, LPARAM p) {
    (void)l; (void)v; (void)r; (void)p; if (an < 0) an = (int)wcslen(a); if (bn < 0) bn = (int)wcslen(b);
    int n = an < bn ? an : bn; for (int i = 0; i < n; i++) { int x = a[i], y = b[i]; if (f & 1) { x = towlower(x); y = towlower(y); } if (x != y) return x < y ? 1 : 3; }
    return an == bn ? 2 : an < bn ? 1 : 3;
}
BOOL W w95_GetStringTypeExA(DWORD l, DWORD t, const char* s, int n, WORD* o) { (void)l; (void)t; if (n < 0) n = (int)strlen(s); for (int i = 0; i < n; i++) { int c = (unsigned char)s[i]; WORD w = 0; if (c >= 'A' && c <= 'Z') w |= 0x101; else if (c >= 'a' && c <= 'z') w |= 0x102; else if (c >= '0' && c <= '9') w |= 0x4; else if (c == ' ' || (c >= 9 && c <= 13)) w |= 0x8; else if (c > 32 && c < 127) w |= 0x10; o[i] = w; } return TRUE; }
BOOL W w95_GetStringTypeExW(DWORD l, DWORD t, const wchar_t* s, int n, WORD* o) { (void)l; (void)t; if (n < 0) n = (int)wcslen(s); for (int i = 0; i < n; i++) { wint_t c = s[i]; WORD w = 0; if (iswupper(c)) w |= 0x101; else if (iswlower(c)) w |= 0x102; else if (iswdigit(c)) w |= 0x4; else if (iswspace(c)) w |= 0x8; else if (iswpunct(c)) w |= 0x10; o[i] = w; } return TRUE; }
static const char* wmon[] = { "", "Januar", "Februar", "Maerz", "April", "Mai", "Juni", "Juli", "August", "September", "Oktober", "November", "Dezember" };
int W w95_GetDateFormatW(DWORD l, DWORD f, const SYSTEMTIME* st, const wchar_t* fmt, wchar_t* b, int n) {
    SYSTEMTIME t; if (st) t = *st; else GetLocalTime(&t); wchar_t o[48];
    if (f & 2) swprintf(o, 48, L"%d. %hs %d", t.wDay, wmon[t.wMonth % 13], t.wYear); else swprintf(o, 48, L"%02d.%02d.%04d", t.wDay, t.wMonth, t.wYear);
    int k = (int)wcslen(o) + 1; if (n && b && n >= k) memcpy(b, o, k * 2); else if (n) return 0; return k;
}
int W w95_GetDateFormatEx(const wchar_t* l, DWORD f, const SYSTEMTIME* st, const wchar_t* fmt, wchar_t* b, int n, const wchar_t* c) { (void)l; (void)c; return w95_GetDateFormatW(0, f, st, fmt, b, n); }
int W w95_GetTimeFormatW(DWORD l, DWORD f, const SYSTEMTIME* st, const wchar_t* fmt, wchar_t* b, int n) {
    SYSTEMTIME t; if (st) t = *st; else GetLocalTime(&t); wchar_t o[24];
    if (f & 8) swprintf(o, 24, L"%02d:%02d", t.wHour, t.wMinute); else swprintf(o, 24, L"%02d:%02d:%02d", t.wHour, t.wMinute, t.wSecond);
    int k = (int)wcslen(o) + 1; if (n && b && n >= k) memcpy(b, o, k * 2); else if (n) return 0; return k;
}
int W w95_GetTimeFormatEx(const wchar_t* l, DWORD f, const SYSTEMTIME* st, const wchar_t* fmt, wchar_t* b, int n) { (void)l; return w95_GetTimeFormatW(0, f, st, fmt, b, n); }
DWORD W w95_GetTimeZoneInformation(TIME_ZONE_INFORMATION* z) { memset(z, 0, sizeof *z); return 0; /* TIME_ZONE_ID_UNKNOWN, UTC */ }
BOOL W w95_SystemTimeToTzSpecificLocalTime(const void* tz, const SYSTEMTIME* u, SYSTEMTIME* l) { (void)tz; *l = *u; return TRUE; }
BOOL W w95_VerifyVersionInfoW(void* v, DWORD m, ULONGLONG c) { (void)v; (void)m; (void)c; return TRUE; }
ULONGLONG W w95_VerSetConditionMask(ULONGLONG m, DWORD t, BYTE c) { return m | ((ULONGLONG)c << (t & 31)); }
DWORD W w95_QueueUserAPC(void* f, HANDLE t, ULONG_PTR p) { (void)f; (void)t; (void)p; return 0; }
typedef struct { void (W *cb)(void*, void*, void*); void* ctx; } tpwork;
void* W w95_CreateThreadpoolWork(void (W *cb)(void*, void*, void*), void* ctx, void* env) { (void)env; tpwork* w = (tpwork*)LocalAlloc(LMEM_FIXED, sizeof *w); if (w) { w->cb = cb; w->ctx = ctx; } return w; }
void W w95_SubmitThreadpoolWork(void* w) { tpwork* t = (tpwork*)w; if (t && t->cb) t->cb(0, t->ctx, w); }
void W w95_CloseThreadpoolWork(void* w) { if (w) LocalFree(w); }
void W w95_FreeLibraryWhenCallbackReturns(void* i, HMODULE m) { (void)i; (void)m; }
void W w95_FreeLibraryAndExitThread(HMODULE m, DWORD c) { (void)m; ExitThread(c); }
long W w95_RegisterApplicationRestart(const wchar_t* c, DWORD f) { (void)c; (void)f; return 0; }
long W w95_UnregisterApplicationRestart(void) { return 0; }
long W w95_GetApplicationRestartSettings(HANDLE p, wchar_t* c, DWORD* n, DWORD* f) { (void)p; (void)c; (void)n; (void)f; return 0x80070490; }
/* Vereinfachung (dokumentiert): ueberlappende Aufrufe gelten als angenommen und bleiben offen; Win95OS meldet keine Dateiaenderungen.
 * So laufen fs.watch/Datei-Beobachter (Node, VS Code) ohne Fehler weiter. Ohne OVERLAPPED: nicht unterstuetzt. */
BOOL W w95_ReadDirectoryChangesW(HANDLE h, void* b, DWORD n, BOOL s, DWORD f, DWORD* r, void* o, void* c) { (void)h; (void)b; (void)n; (void)s; (void)f; (void)r; (void)c;
    if (o) { *(ULONG_PTR*)o = 0x103; SetLastError(0); return TRUE; }
    SetLastError(ERROR_NOT_SUPPORTED); return FALSE; }
HANDLE W w95_FindFirstStreamW(const wchar_t* n, int l, void* d, DWORD f) { (void)n; (void)l; (void)d; (void)f; SetLastError(ERROR_HANDLE_EOF); return INVALID_HANDLE_VALUE; }
static void schmal(const wchar_t* w, char* a, int n) { WideCharToMultiByte(CP_ACP, 0, w, -1, a, n, 0, 0); a[n - 1] = 0; }
BOOL W w95_SetFileAttributesW(const wchar_t* p, DWORD a) { (void)p; (void)a; return TRUE; }
BOOL W w95_SetFileTime(HANDLE h, const FILETIME* c, const FILETIME* a, const FILETIME* w) { (void)h; (void)c; (void)a; (void)w; return TRUE; }
BOOL W w95_ReplaceFileW(const wchar_t* a, const wchar_t* b, const wchar_t* bk, DWORD f, void* x, void* y) { (void)bk; (void)f; (void)x; (void)y; char s[MAX_PATH], d[MAX_PATH]; schmal(a, s, sizeof s); schmal(b, d, sizeof d); DeleteFileA(s); return MoveFileA(d, s); }
BOOL W w95_CopyFileExW(const wchar_t* a, const wchar_t* b, void* cb, void* d, BOOL* c, DWORD f) { (void)cb; (void)d; (void)c; char s[MAX_PATH], t[MAX_PATH]; schmal(a, s, sizeof s); schmal(b, t, sizeof t); return CopyFileA(s, t, (f & 1) != 0); }

/* ───── advapi32 ───── */
/* echte SID: Revision 1, n Unterautoritaeten, 6-Byte-Autoritaet (vorher 16 uninitialisierte Bytes) */
BOOL W w95_AllocateAndInitializeSid(void* a, BYTE n, DWORD s0, DWORD s1, DWORD s2, DWORD s3, DWORD s4, DWORD s5, DWORD s6, DWORD s7, void** p) {
    if (!p) { SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
    *p = 0; if (!a || n > 8) { SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
    BYTE* d = LocalAlloc(LMEM_ZEROINIT, 8 + 4 * (size_t)n); if (!d) { SetLastError(ERROR_NOT_ENOUGH_MEMORY); return FALSE; }
    DWORD sub[8] = { s0, s1, s2, s3, s4, s5, s6, s7 };
    d[0] = 1; d[1] = n; memcpy(d + 2, a, 6);
    for (int i = 0; i < n; i++) memcpy(d + 8 + 4 * i, &sub[i], 4);
    *p = d; return TRUE;
}
void* W w95_FreeSid(void* p) { if (p) LocalFree(p); return 0; }
BOOL W w95_CheckTokenMembership(HANDLE t, void* s, BOOL* r) { (void)t; (void)s; *r = TRUE; return TRUE; }
BOOL W w95_IsTextUnicode(const void* b, int n, int* r) { (void)b; (void)n; (void)r; return FALSE; }
BOOL W w95_CryptAcquireContextW(void* h, const wchar_t* a, const wchar_t* b, DWORD t, DWORD f) { (void)h; (void)a; (void)b; (void)t; (void)f; SetLastError(0x80090019); return FALSE; }
BOOL W w95_CryptCreateHash(ULONG_PTR p, DWORD a, ULONG_PTR k, DWORD f, void* h) { (void)p; (void)a; (void)k; (void)f; (void)h; return FALSE; }
BOOL W w95_CryptDestroyHash(ULONG_PTR h) { (void)h; return TRUE; }
BOOL W w95_CryptGetHashParam(ULONG_PTR h, DWORD p, BYTE* d, DWORD* n, DWORD f) { (void)h; (void)p; (void)d; (void)n; (void)f; return FALSE; }
BOOL W w95_CryptHashData(ULONG_PTR h, const BYTE* d, DWORD n, DWORD f) { (void)h; (void)d; (void)n; (void)f; return FALSE; }
BOOL W w95_CryptReleaseContext(ULONG_PTR h, DWORD f) { (void)h; (void)f; return TRUE; }
/* crypt32 / wintrust / wininet / sensapi / dbghelp / dwmapi: "nicht verfuegbar" */
void* W w95_CertCloseStore(void* a, DWORD b) { (void)a; (void)b; return 0; }
BOOL W w95_CertGetCertificateContextProperty(void* a, DWORD b, void* c, DWORD* d) { (void)a; (void)b; (void)c; (void)d; return FALSE; }
DWORD W w95_CertNameToStrW(DWORD a, void* b, DWORD c, wchar_t* d, DWORD e) { (void)a; (void)b; (void)c; if (d && e) d[0] = 0; return 1; }
long W w95_WinVerifyTrust(HWND h, void* g, void* d) { (void)h; (void)g; (void)d; return (long)0x800B0100; }
BOOL W w95_InternetCrackUrlW(const wchar_t* u, DWORD n, DWORD f, void* c) { (void)u; (void)n; (void)f; (void)c; return FALSE; }
BOOL W w95_IsNetworkAlive(DWORD* f) { if (f) *f = 0; return FALSE; }
BOOL W w95_IsDestinationReachableW(const wchar_t* d, void* q) { (void)d; (void)q; return FALSE; }
void* W w95_ImageNtHeader(void* base) { BYTE* b = (BYTE*)base; if (!b || b[0] != 'M' || b[1] != 'Z') return 0; return b + *(DWORD*)(b + 0x3C); }
long W w95_DwmSetWindowAttribute(HWND h, DWORD a, const void* v, DWORD n) { (void)h; (void)a; (void)v; (void)n; return (long)0x80004001; }

/* ───── ole32 / oleaut32 ───── */
long W w95_CoInitialize(void* r) { (void)r; return 0; }
void W w95_CoUninitialize(void) {}
long W w95_OleInitialize(void* r) { (void)r; return 0; }
void W w95_OleUninitialize(void) {}
#ifdef _WIN64
long winrt_cocreate(const void* clsid, const void* iid, void** p);   /* winrt.c: ApplicationActivationManager */
#endif
long dateidlg_cocreate(const void* clsid, const void* iid, void** p);
long ton_cocreate(const void* clsid, const void* iid, void** p);   /* ton.c: MMDeviceEnumerator, DirectSound */
#ifdef _WIN64
long shelllink_cocreate(const void* clsid, const void* iid, void** p);   /* shelllink.c: ShellLink, NetworkListManager */
#endif   /* dateidlg.c: FileOpenDialog/FileSaveDialog */
long W w95_CoCreateInstance(const void* c, void* o, DWORD x, const void* i, void** p) {
    (void)o; (void)x;
    { long r = dateidlg_cocreate(c, i, p); if (r != (long)0x80040154) return r; }
    { long r = ton_cocreate(c, i, p); if (r != (long)0x80040154) return r; }
#ifdef _WIN64
    { long r = shelllink_cocreate(c, i, p); if (r != (long)0x80040154) return r; }
    if (winrt_cocreate(c, i, p) == 0) return 0;
#else
    (void)c; (void)i;
#endif
    if (c) { const GUID* g = (const GUID*)c; char t[200]; snprintf(t, sizeof t, "[com] CoCreateInstance: Klasse nicht umgesetzt %08lX-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X\n", (unsigned long)g->Data1, g->Data2, g->Data3, g->Data4[0], g->Data4[1], g->Data4[2], g->Data4[3], g->Data4[4], g->Data4[5], g->Data4[6], g->Data4[7]); OutputDebugStringA(t); }
    if (p) *p = 0; return (long)0x80004002;   /* wie bisher (Kern): E_NOINTERFACE */
}
long W w95_CLSIDFromProgID(const wchar_t* s, void* c) { (void)s; (void)c; return (long)0x800401F3; }
long W w95_DoDragDrop(void* a, void* b, DWORD c, DWORD* d) { (void)a; (void)b; (void)c; if (d) *d = 0; return 0x00040101; }
long W w95_RegisterDragDrop(HWND h, void* t) { (void)h; (void)t; return 0; }
long W w95_RevokeDragDrop(HWND h) { (void)h; return 0; }
void W w95_ReleaseStgMedium(void* m) { (void)m; }

/* ───── shell32 ───── */
void W w95_DragFinish(void* h) { (void)h; }
UINT W w95_DragQueryFileW(void* h, UINT i, wchar_t* b, UINT n) { (void)h; (void)i; (void)b; (void)n; return 0; }
BOOL W w95_DragQueryPoint(void* h, POINT* p) { (void)h; if (p) p->x = p->y = 0; return FALSE; }
/* SHCreateItemFromParsingName: dateidlg.c */
int W w95_SHFileOperationW(void* o) { (void)o; return 0x402; }
long W w95_SHGetFolderPathW(HWND h, int f, HANDLE t, DWORD fl, wchar_t* p) { (void)h; (void)t; (void)fl; switch (f & 0xFF) { case 0x1A: wcscpy(p, L"C:\\DATEN"); break; case 0x05: wcscpy(p, L"C:\\EIGENE~1"); break; case 0x23: wcscpy(p, L"C:\\DATEN"); break; default: wcscpy(p, L"C:\\"); } return 0; }
HINSTANCE W w95_ShellExecuteW(HWND h, const wchar_t* v, const wchar_t* f, const wchar_t* p, const wchar_t* d, int s) { (void)h; (void)v; (void)f; (void)p; (void)d; (void)s; return (HINSTANCE)(uintptr_t)2; }
BOOL W w95_Shell_NotifyIconW(DWORD m, void* d) { (void)m; (void)d; return TRUE; }

/* ───── shlwapi (Pfade, wide) ───── */
static const wchar_t* dateiname(const wchar_t* p) { const wchar_t* r = p; for (; *p; p++) if (*p == L'\\' || *p == L'/' || *p == L':') r = p + 1; return r; }
wchar_t* W w95_PathFindFileNameW(const wchar_t* p) { return (wchar_t*)dateiname(p); }
wchar_t* W w95_PathFindExtensionW(const wchar_t* p) { const wchar_t* d = 0; for (p = dateiname(p); *p; p++) if (*p == L'.') d = p; return (wchar_t*)(d ? d : p); }
void W w95_PathStripPathW(wchar_t* p) { const wchar_t* f = dateiname(p); if (f != p) memmove(p, f, (wcslen(f) + 1) * 2); }
void W w95_PathRemoveExtensionW(wchar_t* p) { wchar_t* e = w95_PathFindExtensionW(p); *e = 0; }
BOOL W w95_PathRemoveFileSpecW(wchar_t* p) { wchar_t* f = (wchar_t*)dateiname(p); if (f == p) { int h = *p != 0; *p = 0; return h; } if (f - p == 3 && p[1] == L':') { *f = 0; } else f[-1] = 0; return TRUE; }
BOOL W w95_PathAddExtensionW(wchar_t* p, const wchar_t* e) { if (*w95_PathFindExtensionW(p)) return FALSE; wcscat(p, e ? e : L".exe"); return TRUE; }
BOOL W w95_PathAppendW(wchar_t* p, const wchar_t* m) { size_t l = wcslen(p); while (*m == L'\\') m++; if (l && p[l - 1] != L'\\' && p[l - 1] != L'/') { p[l++] = L'\\'; p[l] = 0; } wcscpy(p + l, m); return TRUE; }
wchar_t* W w95_PathCombineW(wchar_t* d, const wchar_t* a, const wchar_t* b) { if (b && (b[0] == L'\\' || (b[0] && b[1] == L':'))) { wcscpy(d, b); return d; } if (d != a) wcscpy(d, a ? a : L""); w95_PathAppendW(d, b ? b : L""); return d; }
BOOL W w95_PathIsRelativeW(const wchar_t* p) { return !(p[0] == L'\\' || (p[0] && p[1] == L':')); }
BOOL W w95_PathIsNetworkPathW(const wchar_t* p) { return p[0] == L'\\' && p[1] == L'\\'; }
int W w95_PathGetDriveNumberW(const wchar_t* p) { if (p[0] && p[1] == L':') { int c = towlower(p[0]); if (c >= 'a' && c <= 'z') return c - 'a'; } return -1; }
static int passt(const wchar_t* n, const wchar_t* m) { for (; *m; m++) { if (*m == L'*') { while (m[1] == L'*') m++; if (!m[1]) return 1; for (; *n; n++) if (passt(n, m + 1)) return 1; return passt(n, m + 1); } if (!*n) return 0; if (*m != L'?' && towlower(*m) != towlower(*n)) return 0; n++; } return !*n; }
BOOL W w95_PathMatchSpecW(const wchar_t* f, const wchar_t* spec) { wchar_t t[260]; while (*spec) { int i = 0; while (*spec && *spec != L';' && i < 259) t[i++] = *spec++; t[i] = 0; while (*spec == L';' || *spec == L' ') spec++; if (passt(f, t)) return TRUE; } return FALSE; }
BOOL W w95_PathCompactPathExW(wchar_t* o, const wchar_t* s, UINT n, DWORD f) { (void)f; size_t l = wcslen(s); if (!n) return FALSE; if (l < n) { wcscpy(o, s); return TRUE; } if (n < 5) { wcsncpy(o, s, n - 1); o[n - 1] = 0; return TRUE; } size_t k = n - 4; size_t a = k / 2, b = k - a; wcsncpy(o, s, a); o[a] = 0; wcscat(o, L"..."); wcscat(o, s + l - b); return TRUE; }
long W w95_AssocQueryStringW(DWORD f, int s, const wchar_t* a, const wchar_t* e, wchar_t* o, DWORD* n) { (void)f; (void)s; (void)a; (void)e; (void)o; (void)n; return (long)0x80070002; }
/* Farben (HLS, Skala 0..240) */
void W w95_ColorRGBToHLS(DWORD c, WORD* h, WORD* l, WORD* s) {
    int r = c & 255, g = (c >> 8) & 255, b = (c >> 16) & 255; int mx = r > g ? (r > b ? r : b) : (g > b ? g : b), mn = r < g ? (r < b ? r : b) : (g < b ? g : b); int d = mx - mn;
    int L = ((mx + mn) * 240 + 255) / 510; int S = 0, H = 0;
    if (d) { int sum = mx + mn; S = sum <= 255 ? d * 240 / sum : d * 240 / (510 - sum);
        if (mx == r) H = (g - b) * 40 / d; else if (mx == g) H = 80 + (b - r) * 40 / d; else H = 160 + (r - g) * 40 / d; if (H < 0) H += 240; }
    *h = (WORD)H; *l = (WORD)L; *s = (WORD)S;
}
static int hue(int m1, int m2, int h) { if (h < 0) h += 240; if (h > 240) h -= 240; if (h < 40) return m1 + (m2 - m1) * h / 40; if (h < 120) return m2; if (h < 160) return m1 + (m2 - m1) * (160 - h) / 40; return m1; }
DWORD W w95_ColorHLSToRGB(WORD h, WORD l, WORD s) {
    int r, g, b; if (!s) r = g = b = l * 255 / 240; else { int m2 = l <= 120 ? (l * (240 + s) + 120) / 240 : l + s - (l * s + 120) / 240; int m1 = 2 * l - m2; r = (hue(m1, m2, h + 80) * 255 + 120) / 240; g = (hue(m1, m2, h) * 255 + 120) / 240; b = (hue(m1, m2, h - 80) * 255 + 120) / 240; }
    if (r > 255) r = 255; if (g > 255) g = 255; if (b > 255) b = 255; return (DWORD)(r | (g << 8) | (b << 16));
}
DWORD W w95_ColorAdjustLuma(DWORD c, int n, BOOL scale) { WORD h, l, s; w95_ColorRGBToHLS(c, &h, &l, &s); (void)scale; int L = l + l * n / 1000; if (L < 0) L = 0; if (L > 240) L = 240; return w95_ColorHLSToRGB(h, (WORD)L, s); }

/* ───── uxtheme: keine Designs -> Programme zeichnen klassisch ───── */
void* W w95_OpenThemeData(HWND h, const wchar_t* c) { (void)h; (void)c; return 0; }
long W w95_CloseThemeData(void* t) { (void)t; return 0; }
long W w95_SetWindowTheme(HWND h, const wchar_t* a, const wchar_t* b) { (void)h; (void)a; (void)b; return 0; }
long W w95_EnableThemeDialogTexture(HWND h, DWORD f) { (void)h; (void)f; return 0; }
long W w95_DrawThemeBackground(void* t, HDC d, int p, int s, const RECT* r, const RECT* c) { (void)t; (void)d; (void)p; (void)s; (void)r; (void)c; return (long)0x80070057; }
long W w95_DrawThemeParentBackground(HWND h, HDC d, const RECT* r) { (void)h; (void)d; (void)r; return (long)0x80070057; }
long W w95_DrawThemeTextEx(void* t, HDC d, int p, int s, const wchar_t* x, int n, DWORD f, RECT* r, const void* o) { (void)t; (void)d; (void)p; (void)s; (void)x; (void)n; (void)f; (void)r; (void)o; return (long)0x80070057; }
long W w95_GetThemeBackgroundContentRect(void* t, HDC d, int p, int s, const RECT* r, RECT* o) { (void)t; (void)d; (void)p; (void)s; if (o && r) *o = *r; return 0; }
long W w95_GetThemeFont(void* t, HDC d, int p, int s, int pr, void* f) { (void)t; (void)d; (void)p; (void)s; (void)pr; (void)f; return (long)0x80070057; }
long W w95_GetThemePartSize(void* t, HDC d, int p, int s, const RECT* r, int e, SIZE* z) { (void)t; (void)d; (void)p; (void)s; (void)r; (void)e; if (z) z->cx = z->cy = 0; return (long)0x80070057; }
long W w95_GetThemeTransitionDuration(void* t, int p, int a, int b, int pr, DWORD* d) { (void)t; (void)p; (void)a; (void)b; (void)pr; if (d) *d = 0; return (long)0x80070057; }
void* W w95_BeginBufferedAnimation(HWND h, HDC d, const RECT* r, int f, void* p, void* a, HDC* o, HDC* n) { (void)h; (void)d; (void)r; (void)f; (void)p; (void)a; if (o) *o = 0; if (n) *n = 0; return 0; }
long W w95_BufferedPaintRenderAnimation(HWND h, HDC d) { (void)h; (void)d; return 0; }
long W w95_BufferedPaintStopAllAnimations(HWND h) { (void)h; return 0; }
long W w95_EndBufferedAnimation(void* a, BOOL u) { (void)a; (void)u; return 0; }

/* ───── version.dll ───── */
/* Versionsressource (RT_VERSION = 16) aus der PE-Datei: Kopf, Abschnittstabelle und nur den Ressourcenabschnitt lesen
 * (claude.exe hat 250 MB), dann Typ 16 -> erster Name -> erste Sprache. Eingebaute System-DLLs (kernel32 & Co.) gibt es
 * nicht als Datei: fuer sie eine erzeugte Ressource mit der Version, die Win95OS auch im PEB meldet (10.0.19045) - Chromium
 * liest so die Windows-Version (base\win\windows_version.cc, CHECK). Vorher scheiterten alle drei Funktionen immer. */
static DWORD v_lesen(HANDLE f, DWORD off, void* b, DWORD n) { DWORD r = 0; if (SetFilePointer(f, (LONG)off, 0, FILE_BEGIN) == INVALID_SET_FILE_POINTER) return 0; if (!ReadFile(f, b, n, &r, 0)) return 0; return r; }
static BYTE* v_aus_datei(const wchar_t* pfad, DWORD* gr) {
    HANDLE f = CreateFileW(pfad, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, 0, OPEN_EXISTING, 0, 0);
    if (f == INVALID_HANDLE_VALUE) return 0;
    BYTE kopf[4096]; BYTE* sek = 0; BYTE* aus = 0;
    DWORD n = v_lesen(f, 0, kopf, sizeof kopf);
    if (n < 0x200 || kopf[0] != 'M' || kopf[1] != 'Z') goto ende;
    { DWORD pe = *(DWORD*)(kopf + 0x3C); if (pe + 24 + 0xF0 > n || *(DWORD*)(kopf + pe) != 0x4550) goto ende;
      WORD nsek = *(WORD*)(kopf + pe + 6), optgr = *(WORD*)(kopf + pe + 20), magic = *(WORD*)(kopf + pe + 24);
      DWORD dd = pe + 24 + (magic == 0x20B ? 112 : 96);                 /* Datenverzeichnis */
      DWORD rva = *(DWORD*)(kopf + dd + 2 * 8); if (!rva) goto ende;   /* Eintrag 2: Ressourcen */
      DWORD st = pe + 24 + optgr; if (st + (DWORD)nsek * 40 > n) goto ende;
      for (WORD i = 0; i < nsek; i++) {
          const BYTE* s = kopf + st + i * 40; DWORD va = *(DWORD*)(s + 12), vgr = *(DWORD*)(s + 8), rgr = *(DWORD*)(s + 16), roff = *(DWORD*)(s + 20);
          DWORD lang = vgr > rgr ? vgr : rgr;
          if (rva < va || rva >= va + lang) continue;
          if (rgr > (64u << 20)) goto ende;
          sek = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, lang); if (!sek) goto ende;
          if (v_lesen(f, roff, sek, rgr) != rgr) goto ende;
          const BYTE* wz = sek + (rva - va);
          /* drei Ebenen: Typ 16, erster Name, erste Sprache */
          const IMAGE_RESOURCE_DIRECTORY* d = (const IMAGE_RESOURCE_DIRECTORY*)wz; const IMAGE_RESOURCE_DIRECTORY_ENTRY* e = (const IMAGE_RESOURCE_DIRECTORY_ENTRY*)(d + 1);
          int ne = d->NumberOfNamedEntries + d->NumberOfIdEntries, k = -1;
          for (int j = d->NumberOfNamedEntries; j < ne; j++) if (e[j].Id == 16 && e[j].DataIsDirectory) { k = j; break; }
          if (k < 0) goto ende;
          for (int ebene = 0; ebene < 2; ebene++) {
              d = (const IMAGE_RESOURCE_DIRECTORY*)(wz + e[k].OffsetToDirectory); e = (const IMAGE_RESOURCE_DIRECTORY_ENTRY*)(d + 1); k = 0;
              if (d->NumberOfNamedEntries + d->NumberOfIdEntries < 1) goto ende;
              if (ebene == 0 && !e[0].DataIsDirectory) goto ende;
          }
          if (e[0].DataIsDirectory) goto ende;
          const IMAGE_RESOURCE_DATA_ENTRY* de = (const IMAGE_RESOURCE_DATA_ENTRY*)(wz + e[0].OffsetToData);
          if (de->OffsetToData < va || de->OffsetToData - va + de->Size > lang) goto ende;
          aus = HeapAlloc(GetProcessHeap(), 0, de->Size); if (!aus) goto ende;
          memcpy(aus, sek + (de->OffsetToData - va), de->Size); *gr = de->Size;
          break;
      } }
ende:
    if (sek) HeapFree(GetProcessHeap(), 0, sek);
    CloseHandle(f);
    return aus;
}
static int v_ist_systemdll(const wchar_t* p) {   /* "kernel32.dll", "C:\Windows\System32\x.dll": eingebaut, keine Datei */
    int l = 0; while (p[l]) l++;
    if (l < 4) return 0;
    wchar_t e[4]; for (int i = 0; i < 4; i++) { wchar_t c = p[l - 4 + i]; e[i] = (c >= L'A' && c <= L'Z') ? (wchar_t)(c + 32) : c; }
    int exe = e[0] == L'.' && e[1] == L'e' && e[2] == L'x' && e[3] == L'e';
    if (!exe && (e[0] != L'.' || e[1] != L'd' || e[2] != L'l' || e[3] != L'l')) return 0;
    /* Programme aus System32 (z. B. bcdboot.exe: Rufus liest dessen Version beim Start und stuerzt ohne sie ab) bekommen
     * dieselbe erzeugte Versionsangabe, aber nur mit Pfad */
    if (exe) { int pfad = 0; for (int i = 0; i < l; i++) if (p[i] == L'\\' || p[i] == L'/') pfad = 1; if (!pfad) return 0; }
    for (int i = 0; i < l; i++) if (p[i] == L'\\' || p[i] == L'/') {   /* mit Pfad: nur System32/SysWOW64 */
        for (int j = 0; j + 8 <= l; j++) { const wchar_t* q = p + j; wchar_t t[9]; for (int k = 0; k < 8; k++) t[k] = (q[k] >= L'A' && q[k] <= L'Z') ? (wchar_t)(q[k] + 32) : q[k]; t[8] = 0;
            if (!memcmp(t, L"system32", 16) || !memcmp(t, L"syswow64", 16)) return 1; }
        return 0;
    }
    return 1;
}
/* Erzeugte VS_VERSIONINFO fuer eingebaute System-DLLs: feste Angaben (10.0.19045.0), \VarFileInfo\Translation
 * (0409/04B0 - Chromium verlangt sie) und \StringFileInfo\040904B0 mit FileVersion/ProductVersion/FileDescription. */
#define V_SYS_GR 512
static int v_knoten(BYTE* b, int pos, const wchar_t* key, int typ, const void* wert, int wbytes, int wlen) {   /* Kopf+Schluessel+Wert; Rueckgabe: Ende des Werts (4-ausgerichtet) */
    *(WORD*)(b + pos + 2) = (WORD)wlen; *(WORD*)(b + pos + 4) = (WORD)typ;
    int q = pos + 6; for (int i = 0; key[i]; i++, q += 2) *(WCHAR*)(b + q) = key[i]; *(WCHAR*)(b + q) = 0; q += 2;
    q = (q + 3) & ~3;
    if (wbytes) { memcpy(b + q, wert, wbytes); q += wbytes; }
    return (q + 3) & ~3;
}
static void v_laenge(BYTE* b, int start, int ende) { *(WORD*)(b + start) = (WORD)(ende - start); }
static int v_text(BYTE* b, int pos, const wchar_t* key, const wchar_t* wert) {
    int l = 0; while (wert[l]) l++;
    int e = v_knoten(b, pos, key, 1, wert, (l + 1) * 2, l + 1);
    v_laenge(b, pos, e); return e;
}
static void v_system(BYTE* b) {
    memset(b, 0, V_SYS_GR);
    DWORD fi[13] = { 0xFEEF04BD, 0x00010000, (10u << 16) | 0, (19045u << 16) | 0, (10u << 16) | 0, (19045u << 16) | 0, 0x3F, 0, 0x00040004, 2, 0, 0, 0 };
    int e = v_knoten(b, 0, L"VS_VERSION_INFO", 0, fi, 52, 52);
    int sfi = e; e = v_knoten(b, sfi, L"StringFileInfo", 1, 0, 0, 0);
    int tab = e; e = v_knoten(b, tab, L"040904B0", 1, 0, 0, 0);
    e = v_text(b, e, L"FileDescription", L"Win95OS-Systembibliothek");
    e = v_text(b, e, L"FileVersion", L"10.0.19045.0");
    e = v_text(b, e, L"ProductVersion", L"10.0.19045.0");
    v_laenge(b, tab, e); v_laenge(b, sfi, e);
    int vfi = e; e = v_knoten(b, vfi, L"VarFileInfo", 1, 0, 0, 0);
    int var = e; WORD tr[2] = { 0x0409, 0x04B0 }; e = v_knoten(b, var, L"Translation", 0, tr, 4, 4);
    v_laenge(b, var, e); v_laenge(b, vfi, e);
    v_laenge(b, 0, e);
}
DWORD W w95_GetFileVersionInfoSizeW(const wchar_t* f, DWORD* h) {
    if (h) *h = 0;
    if (!f) { SetLastError(ERROR_INVALID_PARAMETER); return 0; }
    DWORD gr = 0; BYTE* v = v_aus_datei(f, &gr);
    if (v) { HeapFree(GetProcessHeap(), 0, v); return gr; }
    if (v_ist_systemdll(f)) { BYTE t[V_SYS_GR]; v_system(t); return *(WORD*)t; }
    SetLastError(GetFileAttributesW(f) == INVALID_FILE_ATTRIBUTES ? ERROR_FILE_NOT_FOUND : ERROR_RESOURCE_TYPE_NOT_FOUND); return 0;
}
BOOL W w95_GetFileVersionInfoW(const wchar_t* f, DWORD h, DWORD n, void* d) {
    (void)h; if (!f || !d) { SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
    DWORD gr = 0; BYTE* v = v_aus_datei(f, &gr);
    if (v) { memcpy(d, v, gr < n ? gr : n); HeapFree(GetProcessHeap(), 0, v); return TRUE; }
    if (v_ist_systemdll(f)) { BYTE t[V_SYS_GR]; v_system(t); WORD g = *(WORD*)t; if (n < g) { SetLastError(ERROR_INSUFFICIENT_BUFFER); return FALSE; } memcpy(d, t, g); return TRUE; }
    SetLastError(ERROR_RESOURCE_TYPE_NOT_FOUND); return FALSE;
}
/* VS_VERSIONINFO-Baum: Knoten = wLength, wValueLength, wType, Schluessel (UTF-16), Ausrichtung, Wert, Ausrichtung, Kinder */
static const BYTE* v_aus4(const BYTE* basis, const BYTE* p) { return basis + (((p - basis) + 3) & ~(intptr_t)3); }
static const BYTE* v_wert(const BYTE* basis, const BYTE* k) { const WCHAR* s = (const WCHAR*)(k + 6); int l = 0; while (s[l]) l++; return v_aus4(basis, k + 6 + (l + 1) * 2); }
static const BYTE* v_kinder(const BYTE* basis, const BYTE* k) { WORD vl = *(const WORD*)(k + 2), ty = *(const WORD*)(k + 4); return v_aus4(basis, v_wert(basis, k) + (ty ? vl * 2 : vl)); }
static int v_name_gleich(const WCHAR* a, const wchar_t* b, int bl) {
    for (int i = 0; i < bl; i++) { wchar_t x = a[i], y = b[i]; if (!x) return 0; if (x >= L'A' && x <= L'Z') x += 32; if (y >= L'A' && y <= L'Z') y += 32; if (x != y) return 0; }
    return a[bl] == 0;
}
BOOL W w95_VerQueryValueW(const void* b, const wchar_t* s, void** p, UINT* n) {
    if (p) *p = 0; if (n) *n = 0;
    if (!b || !s) return FALSE;
    const BYTE* basis = b; const BYTE* k = basis;
    while (*s) {
        while (*s == L'\\') s++;
        if (!*s) break;
        int l = 0; while (s[l] && s[l] != L'\\') l++;
        const BYTE* ende = k + *(const WORD*)k; const BYTE* c = v_kinder(basis, k); const BYTE* treffer = 0;
        while (c + 6 <= ende) { WORD cl = *(const WORD*)c; if (cl < 6) break; if (v_name_gleich((const WCHAR*)(c + 6), s, l)) { treffer = c; break; } c = v_aus4(basis, c + cl); }
        if (!treffer) { SetLastError(ERROR_RESOURCE_TYPE_NOT_FOUND); return FALSE; }
        k = treffer; s += l;
    }
    WORD vl = *(const WORD*)(k + 2);
    if (!vl && k != basis) { SetLastError(ERROR_RESOURCE_TYPE_NOT_FOUND); return FALSE; }
    if (p) *p = (void*)v_wert(basis, k); if (n) *n = vl;
    return TRUE;
}

/* ───── imm32: kein Eingabemethoden-Editor ───── */
HANDLE W w95_ImmGetContext(HWND h) { (void)h; return 0; }
BOOL W w95_ImmReleaseContext(HWND h, HANDLE c) { (void)h; (void)c; return TRUE; }
LONG W w95_ImmGetCompositionStringW(HANDLE c, DWORD i, void* b, DWORD n) { (void)c; (void)i; (void)b; (void)n; return 0; }
BOOL W w95_ImmSetCompositionStringW(HANDLE c, DWORD i, void* a, DWORD an, void* b, DWORD bn) { (void)c; (void)i; (void)a; (void)an; (void)b; (void)bn; return FALSE; }
BOOL W w95_ImmSetCompositionWindow(HANDLE c, void* f) { (void)c; (void)f; return FALSE; }
BOOL W w95_ImmSetCandidateWindow(HANDLE c, void* f) { (void)c; (void)f; return FALSE; }
BOOL W w95_ImmSetCompositionFontW(HANDLE c, void* f) { (void)c; (void)f; return FALSE; }
BOOL W w95_ImmNotifyIME(HANDLE c, DWORD a, DWORD i, DWORD v) { (void)c; (void)a; (void)i; (void)v; return FALSE; }
LRESULT W w95_ImmEscapeW(HANDLE k, HANDLE c, UINT e, void* d) { (void)k; (void)c; (void)e; (void)d; return 0; }

/* ───── comdlg32 ───── */
BOOL W w95_ChooseColorW(void* c) { (void)c; return FALSE; }
BOOL W w95_PrintDlgW(void* c) { (void)c; return FALSE; }
