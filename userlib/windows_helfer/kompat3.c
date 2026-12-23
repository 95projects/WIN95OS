/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* w95crt.dll (x64): weitere Funktionen fuer Programme wie Rufus.
 *  - ANSI-Gegenstuecke vorhandener W-Funktionen (Umwandlung ueber CP_ACP)
 *  - ntdll: Heap (Rtl*Heap ueber Heap*), NtClose/NtDuplicateObject/NtOpenProcess/NtOpenProcessToken/
 *    NtAdjustPrivilegesToken/NtDelayExecution/NtFlushBuffersFile, NtFsControlFile/NtDeviceIoControlFile ueber DeviceIoControl
 *  - Funktionen ohne Gegenstueck unter Win95OS melden ehrlich "nicht unterstuetzt" (erweiterte Attribute, verschluesselte
 *    Dateien, Registrierungs-Hives laden, virtuelle Festplatten, WinINet, Signaturpruefung). */
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <stdint.h>
#include <string.h>
#include <wchar.h>
#include <wctype.h>
#include <stdarg.h>
#include <stdio.h>

#define W WINAPI
static int ci_n(const char* a, const char* b, size_t n) {   /* Gross/Klein egal, nur ASCII */
    for (size_t i = 0; i < n; i++) { int x = (unsigned char)a[i], y = (unsigned char)b[i]; if (x >= 'A' && x <= 'Z') x += 32; if (y >= 'A' && y <= 'Z') y += 32; if (x != y) return x - y; if (!x) return 0; }
    return 0;
}
static int ci(const char* a, const char* b) { return ci_n(a, b, (size_t)-1); }
#define ST_OK 0
#define ST_NICHT ((LONG)0xC0000002)        /* STATUS_NOT_IMPLEMENTED */
#define ST_PARAM ((LONG)0xC000000D)        /* STATUS_INVALID_PARAMETER */
#define ST_UNSUCC ((LONG)0xC0000001)
#define ST_KEIN_EA ((LONG)0xC000004F)      /* STATUS_EAS_NOT_SUPPORTED */
#define ST_NICHT_DA ((LONG)0xC0000034)     /* STATUS_OBJECT_NAME_NOT_FOUND */
#define ST_GRIFF ((LONG)0xC0000008)
#define ST_ZUGRIFF ((LONG)0xC0000022)
#define ST_KLEIN ((LONG)0xC0000023)        /* STATUS_BUFFER_TOO_SMALL */
#define ST_UEBERLAUF ((LONG)0x80000005)

static wchar_t* aw(const char* s, wchar_t* b, int n) { if (!s) return 0; MultiByteToWideChar(CP_ACP, 0, s, -1, b, n); b[n - 1] = 0; return b; }
static void wa(const wchar_t* s, char* b, int n) { WideCharToMultiByte(CP_ACP, 0, s, -1, b, n, 0, 0); b[n - 1] = 0; }
static LONG st_aus_fehler(DWORD e) {
    switch (e) { case 0: return ST_OK; case ERROR_INVALID_HANDLE: return ST_GRIFF; case ERROR_ACCESS_DENIED: return ST_ZUGRIFF;
                 case ERROR_INSUFFICIENT_BUFFER: return ST_KLEIN; case ERROR_MORE_DATA: return ST_UEBERLAUF; case ERROR_NOT_SUPPORTED: return ST_NICHT;
                 case ERROR_INVALID_PARAMETER: return ST_PARAM; case ERROR_FILE_NOT_FOUND: case ERROR_PATH_NOT_FOUND: return ST_NICHT_DA; }
    return ST_UNSUCC;
}

/* ───── kernel32 ───── */
extern LANGID W w95_GetUserDefaultUILanguage(void);
extern BOOL W w95_GetVolumeInformationW(const wchar_t*, wchar_t*, DWORD, DWORD*, DWORD*, DWORD*, wchar_t*, DWORD);
extern BOOL W w95_GetVolumePathNameW(const wchar_t*, wchar_t*, DWORD);
extern BOOL W w95_QueryFullProcessImageNameW(HANDLE, DWORD, wchar_t*, DWORD*);
static LANGID ui_sprache;
LANGID W w95_GetSystemDefaultLangID(void) { return LANGIDFROMLCID(GetSystemDefaultLCID()); }
LANGID W w95_GetThreadUILanguage(void) { return ui_sprache ? ui_sprache : w95_GetUserDefaultUILanguage(); }
LANGID W w95_SetThreadUILanguage(LANGID l) { if (l) ui_sprache = l; return w95_GetThreadUILanguage(); }
BOOL W w95_SetThreadLocale(LCID l) { (void)l; return TRUE; }   /* Win95OS kennt nur das Gebietsschema des Systems */
typedef BOOL (CALLBACK* ui_fn)(wchar_t*, LONG_PTR);
BOOL W w95_EnumUILanguagesW(ui_fn fn, DWORD fl, LONG_PTR p) {   /* die Sprache der Oberflaeche: Deutsch */
    if (!fn) { SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
    wchar_t s[16];
    if (fl & 0x4) swprintf(s, 16, L"%04x", (unsigned)w95_GetUserDefaultUILanguage()); else wcscpy(s, L"de-DE");   /* MUI_LANGUAGE_ID */
    fn(s, p); return TRUE;
}
BOOL W w95_GetVolumeInformationA(const char* r, char* name, DWORD nn, DWORD* ser, DWORD* maxk, DWORD* fl, char* fs, DWORD fsn) {
    wchar_t rw[MAX_PATH], n2[64] = L"", f2[32] = L"";
    if (!w95_GetVolumeInformationW(aw(r, rw, MAX_PATH), n2, 64, ser, maxk, fl, f2, 32)) return FALSE;
    if (name && nn) wa(n2, name, (int)nn); if (fs && fsn) wa(f2, fs, (int)fsn);
    return TRUE;
}
BOOL W w95_GetVolumeInformationByHandleW(HANDLE h, wchar_t* name, DWORD nn, DWORD* ser, DWORD* maxk, DWORD* fl, wchar_t* fs, DWORD fsn) {
    wchar_t p[MAX_PATH + 8];
    DWORD n = GetFinalPathNameByHandleW(h, p, MAX_PATH, 0);
    const wchar_t* q = (n && n < MAX_PATH) ? p : L"C:\\";
    if (q[0] == L'\\' && q[1] == L'\\' && q[2] == L'?' && q[3] == L'\\') q += 4;
    return w95_GetVolumeInformationW(q, name, nn, ser, maxk, fl, fs, fsn);
}
BOOL W w95_GetVolumePathNameA(const char* p, char* o, DWORD n) {
    wchar_t pw[MAX_PATH], ow[8]; if (n < 4) { SetLastError(ERROR_FILENAME_EXCED_RANGE); return FALSE; }
    if (!w95_GetVolumePathNameW(aw(p, pw, MAX_PATH), ow, 8)) return FALSE;
    wa(ow, o, (int)n); return TRUE;
}
/* Datentraeger-Bezeichnung schreiben: FAT32-Bootsektor (0x47) und - falls vorhanden - der Bezeichnungs-Eintrag im
 * Stammordner muessten beide geaendert werden; das Dateisystem von Win95OS bietet das nicht an. */
BOOL W w95_SetVolumeLabelA(const char* r, const char* l) { (void)r; (void)l; SetLastError(ERROR_NOT_SUPPORTED); return FALSE; }
BOOL W w95_SetVolumeLabelW(const wchar_t* r, const wchar_t* l) { (void)r; (void)l; SetLastError(ERROR_NOT_SUPPORTED); return FALSE; }
BOOL W w95_GetOverlappedResultEx(HANDLE h, OVERLAPPED* o, DWORD* n, DWORD ms, BOOL alert) {
    (void)alert;
    if (ms && ms != INFINITE && o && o->hEvent && WaitForSingleObject(o->hEvent, ms) == WAIT_TIMEOUT) { SetLastError(WAIT_TIMEOUT); return FALSE; }
    return GetOverlappedResult(h, o, n, ms != 0);
}
DWORD W w95_K32GetProcessImageFileNameW(HANDLE p, wchar_t* b, DWORD n) {   /* NT-Form: \Device\HarddiskVolume1\... */
    wchar_t d[MAX_PATH]; DWORD l = MAX_PATH;
    if (!w95_QueryFullProcessImageNameW(p, 0, d, &l)) return 0;
    wchar_t o[MAX_PATH + 32]; int k = swprintf(o, MAX_PATH + 32, L"\\Device\\HarddiskVolume%d%ls", d[1] == L':' ? (towupper(d[0]) - L'C' + 1) : 1, d[1] == L':' ? d + 2 : d);
    if (!b || (DWORD)k >= n) { SetLastError(ERROR_INSUFFICIENT_BUFFER); return 0; }
    wcscpy(b, o); return (DWORD)k;
}

/* ───── ntdll ───── */
typedef struct { union { LONG Status; void* Pointer; }; ULONG_PTR Information; } IOSB_;
static LONG io_fertig(IOSB_* io, LONG st, ULONG_PTR n) { if (io) { io->Status = st; io->Information = n; } return st; }
static LONG ioctl(HANDLE h, HANDLE ev, IOSB_* io, ULONG code, void* in, ULONG ni, void* out, ULONG no) {
    DWORD r = 0;
    if (!DeviceIoControl(h, code, in, ni, out, no, &r, 0)) { DWORD e = GetLastError(); return io_fertig(io, e == ERROR_INVALID_FUNCTION ? (LONG)0xC0000010 : st_aus_fehler(e), r); }
    if (ev) SetEvent(ev);
    return io_fertig(io, ST_OK, r);
}
LONG W w95_NtFsControlFile(HANDLE h, HANDLE ev, void* apc, void* actx, IOSB_* io, ULONG code, void* in, ULONG ni, void* out, ULONG no) { (void)apc; (void)actx; return ioctl(h, ev, io, code, in, ni, out, no); }
LONG W w95_NtFlushBuffersFile(HANDLE h, IOSB_* io) { return FlushFileBuffers(h) ? io_fertig(io, ST_OK, 0) : io_fertig(io, st_aus_fehler(GetLastError()), 0); }
LONG W w95_NtQueryEaFile(HANDLE h, IOSB_* io, void* b, ULONG n, BOOLEAN one, void* l, ULONG ln, ULONG* idx, BOOLEAN rs) { (void)h; (void)b; (void)n; (void)one; (void)l; (void)ln; (void)idx; (void)rs; return io_fertig(io, ST_KEIN_EA, 0); }
LONG W w95_NtSetEaFile(HANDLE h, IOSB_* io, void* b, ULONG n) { (void)h; (void)b; (void)n; return io_fertig(io, ST_KEIN_EA, 0); }
/* Sicherheitsbeschreibungen: FAT32 hat keine; Abfrage liefert eine leere (alle duerfen alles), Setzen wird angenommen */
LONG W w95_NtQuerySecurityObject(HANDLE h, ULONG info, void* sd, ULONG n, ULONG* need) {
    (void)h; (void)info; if (need) *need = sizeof(SECURITY_DESCRIPTOR_RELATIVE);
    if (!sd || n < sizeof(SECURITY_DESCRIPTOR_RELATIVE)) return ST_KLEIN;
    SECURITY_DESCRIPTOR_RELATIVE* r = (SECURITY_DESCRIPTOR_RELATIVE*)sd; memset(r, 0, sizeof *r);
    r->Revision = SECURITY_DESCRIPTOR_REVISION; r->Control = SE_SELF_RELATIVE; return ST_OK;
}
LONG W w95_NtSetSecurityObject(HANDLE h, ULONG info, void* sd) { (void)h; (void)info; (void)sd; return ST_OK; }
LONG W w95_NtOpenSymbolicLinkObject(HANDLE* h, ACCESS_MASK a, void* oa) { (void)a; (void)oa; if (h) *h = 0; return ST_NICHT_DA; }
LONG W w95_NtDelayExecution(BOOLEAN alert, const LARGE_INTEGER* t) {
    if (!t) return ST_PARAM;
    LONGLONG v = t->QuadPart; DWORD ms;
    if (v < 0) ms = (DWORD)((-v + 9999) / 10000);
    else { FILETIME f; GetSystemTimeAsFileTime(&f); LONGLONG jetzt = ((LONGLONG)f.dwHighDateTime << 32) | f.dwLowDateTime; ms = v > jetzt ? (DWORD)((v - jetzt + 9999) / 10000) : 0; }
    SleepEx(ms, alert); return ST_OK;
}
LONG W w95_NtClose(HANDLE h) { return CloseHandle(h) ? ST_OK : ST_GRIFF; }
LONG W w95_NtDuplicateObject(HANDLE sp, HANDLE sh, HANDLE tp, HANDLE* th, ACCESS_MASK a, ULONG attr, ULONG opt) {
    (void)attr; HANDLE z = 0;
    if (!DuplicateHandle(sp, sh, tp, th ? th : &z, a, FALSE, opt)) return st_aus_fehler(GetLastError());
    return ST_OK;
}
typedef struct { HANDLE UniqueProcess, UniqueThread; } CID_;
LONG W w95_NtOpenProcess(HANDLE* h, ACCESS_MASK a, void* oa, CID_* cid) {
    (void)oa; if (!h || !cid) return ST_PARAM;
    *h = OpenProcess(a, FALSE, (DWORD)(ULONG_PTR)cid->UniqueProcess);
    return *h ? ST_OK : (LONG)0xC000000B;   /* STATUS_INVALID_CID */
}
LONG W w95_NtOpenProcessToken(HANDLE p, ACCESS_MASK a, HANDLE* t) { return OpenProcessToken(p, a, t) ? ST_OK : st_aus_fehler(GetLastError()); }
LONG W w95_NtAdjustPrivilegesToken(HANDLE t, BOOLEAN alle, TOKEN_PRIVILEGES* neu, ULONG n, TOKEN_PRIVILEGES* alt, ULONG* rn) {
    return AdjustTokenPrivileges(t, alle, neu, n, alt, rn) ? ST_OK : st_aus_fehler(GetLastError());
}
void* W w95_RtlCreateHeap(ULONG fl, void* basis, SIZE_T res, SIZE_T commit, void* lock, void* par) {
    (void)basis; (void)lock; (void)par; return HeapCreate(fl & HEAP_NO_SERIALIZE, commit, res);
}
void* W w95_RtlDestroyHeap(void* h) { return HeapDestroy(h) ? 0 : h; }
void* W w95_RtlAllocateHeap(void* h, ULONG fl, SIZE_T n) { return HeapAlloc(h, fl, n); }
BOOLEAN W w95_RtlFreeHeap(void* h, ULONG fl, void* p) { return p ? (BOOLEAN)HeapFree(h, fl, p) : TRUE; }

/* ───── user32 ───── */
BOOL W w95_SetProcessDefaultLayout(DWORD l) { return l == 0 ? TRUE : (SetLastError(ERROR_NOT_SUPPORTED), FALSE); }   /* nur links nach rechts */
BOOL W w95_GetWindowInfo(HWND h, WINDOWINFO* i) {
    if (!i || !IsWindow(h)) { SetLastError(ERROR_INVALID_WINDOW_HANDLE); return FALSE; }
    GetWindowRect(h, &i->rcWindow);
    RECT c; GetClientRect(h, &c); POINT p = { 0, 0 }; ClientToScreen(h, &p);
    i->rcClient.left = p.x; i->rcClient.top = p.y; i->rcClient.right = p.x + c.right; i->rcClient.bottom = p.y + c.bottom;
    i->dwStyle = (DWORD)GetWindowLongW(h, GWL_STYLE); i->dwExStyle = (DWORD)GetWindowLongW(h, GWL_EXSTYLE);
    i->dwWindowStatus = GetForegroundWindow() == h ? WS_ACTIVECAPTION : 0;
    i->cxWindowBorders = (UINT)(i->rcClient.left - i->rcWindow.left); i->cyWindowBorders = (UINT)(i->rcWindow.bottom - i->rcClient.bottom);
    i->atomWindowType = 0; i->wCreatorVersion = 0x0400;
    return TRUE;
}
DWORD W w95_CharUpperBuffW(wchar_t* s, DWORD n) { for (DWORD i = 0; s && i < n; i++) s[i] = (wchar_t)towupper(s[i]); return s ? n : 0; }
char* W w95_CharLowerA(char* s) {
    /* Codepage 1252: A-Z und die Grossbuchstaben 0xC0-0xDE (ausser 0xD7) */
    #define KLEIN(c) ((((c) >= 'A' && (c) <= 'Z') || ((c) >= 0xC0 && (c) <= 0xDE && (c) != 0xD7)) ? (c) + 32 : (c))
    if (!((ULONG_PTR)s >> 16)) { unsigned c = (unsigned)(ULONG_PTR)s & 0xFF; return (char*)(ULONG_PTR)KLEIN(c); }
    for (unsigned char* p = (unsigned char*)s; *p; p++) *p = (unsigned char)KLEIN(*p);
    #undef KLEIN
    return s;
}
HWND W w95_FindWindowA(const char* k, const char* n) {
    wchar_t kw[256], nw[256];
    return FindWindowW(((ULONG_PTR)k >> 16) ? aw(k, kw, 256) : (const wchar_t*)k, n ? aw(n, nw, 256) : 0);
}
BOOL W w95_GetKeyboardLayoutNameA(char* b) { wchar_t w[KL_NAMELENGTH]; if (!b || !GetKeyboardLayoutNameW(w)) return FALSE; wa(w, b, KL_NAMELENGTH); return TRUE; }

/* ───── advapi32 ───── */
LSTATUS W w95_RegGetValueA(HKEY k, const char* sub, const char* wert, DWORD fl, DWORD* typ, void* d, DWORD* n) {
    HKEY h = k; LSTATUS r;
    if (sub && *sub) { r = RegOpenKeyExA(k, sub, 0, KEY_QUERY_VALUE, &h); if (r) return r; }
    DWORD t = 0, gr = n ? *n : 0;
    r = RegQueryValueExA(h, wert, 0, &t, (BYTE*)d, n);
    if (h != k) RegCloseKey(h);
    if (r && r != ERROR_MORE_DATA) return r;
    DWORD erlaubt = (t == REG_SZ ? RRF_RT_REG_SZ : t == REG_EXPAND_SZ ? RRF_RT_REG_EXPAND_SZ : t == REG_BINARY ? RRF_RT_REG_BINARY :
                     t == REG_DWORD ? RRF_RT_REG_DWORD : t == REG_MULTI_SZ ? RRF_RT_REG_MULTI_SZ : t == REG_QWORD ? RRF_RT_REG_QWORD : 0);
    if ((fl & 0xFFFF) && !(fl & erlaubt)) return ERROR_UNSUPPORTED_TYPE;
    if (typ) *typ = t;
    if (!r && d && (t == REG_SZ || t == REG_EXPAND_SZ || t == REG_MULTI_SZ) && n && *n < gr) ((char*)d)[*n] = 0;
    return r;
}
extern BOOL W w95_ConvertStringSecurityDescriptorToSecurityDescriptorW(const wchar_t*, DWORD, void**, ULONG*);
extern BOOL W w95_ConvertStringSidToSidW(const wchar_t*, void**);
extern BOOL W w95_ConvertSidToStringSidW(void*, wchar_t**);
BOOL W w95_ConvertStringSecurityDescriptorToSecurityDescriptorA(const char* s, DWORD r, void** sd, ULONG* n) { wchar_t b[1024]; return w95_ConvertStringSecurityDescriptorToSecurityDescriptorW(aw(s, b, 1024), r, sd, n); }
BOOL W w95_ConvertStringSidToSidA(const char* s, void** sid) { wchar_t b[256]; return w95_ConvertStringSidToSidW(aw(s, b, 256), sid); }
BOOL W w95_ConvertSidToStringSidA(void* sid, char** out) {
    wchar_t* w = 0; if (!out || !w95_ConvertSidToStringSidW(sid, &w)) return FALSE;
    int l = (int)wcslen(w) + 1; char* a = (char*)LocalAlloc(LMEM_FIXED, (SIZE_T)l * 2);
    if (!a) { LocalFree(w); SetLastError(ERROR_NOT_ENOUGH_MEMORY); return FALSE; }
    wa(w, a, l * 2); LocalFree(w); *out = a; return TRUE;
}
/* Registrierungs-Hives (Dateien) laden: die Registrierung von Win95OS ist eine einzige Datei ohne Hive-Format */
LSTATUS W w95_RegLoadKeyA(HKEY k, const char* s, const char* f) { (void)k; (void)s; (void)f; return ERROR_NOT_SUPPORTED; }
LSTATUS W w95_RegUnLoadKeyA(HKEY k, const char* s) { (void)k; (void)s; return ERROR_NOT_SUPPORTED; }
LSTATUS W w95_RegUnLoadKeyW(HKEY k, const wchar_t* s) { (void)k; (void)s; return ERROR_NOT_SUPPORTED; }
/* verschluesselte Dateien (EFS): gibt es auf FAT32 nicht */
DWORD W w95_OpenEncryptedFileRawW(const wchar_t* f, ULONG fl, void** ctx) { (void)f; (void)fl; if (ctx) *ctx = 0; return ERROR_NOT_SUPPORTED; }
DWORD W w95_ReadEncryptedFileRaw(void* fn, void* p, void* ctx) { (void)fn; (void)p; (void)ctx; return ERROR_NOT_SUPPORTED; }
DWORD W w95_WriteEncryptedFileRaw(void* fn, void* p, void* ctx) { (void)fn; (void)p; (void)ctx; return ERROR_NOT_SUPPORTED; }
void W w95_CloseEncryptedFileRaw(void* ctx) { (void)ctx; }
/* RSA-Signaturpruefung ueber CryptoAPI-Schluessel (Rufus prueft damit Aktualisierungen): nicht vorhanden */
BOOL W w95_CryptImportKey(ULONG_PTR prov, const BYTE* d, DWORD n, ULONG_PTR pub, DWORD fl, ULONG_PTR* k) { (void)prov; (void)d; (void)n; (void)pub; (void)fl; if (k) *k = 0; SetLastError((DWORD)0x80090009); return FALSE; }   /* NTE_BAD_FLAGS */
BOOL W w95_CryptVerifySignatureW(ULONG_PTR h, const BYTE* s, DWORD n, ULONG_PTR k, const wchar_t* d, DWORD fl) { (void)h; (void)s; (void)n; (void)k; (void)d; (void)fl; SetLastError((DWORD)0x80090006); return FALSE; }   /* NTE_BAD_SIGNATURE */

/* ───── crypt32 / wintrust ───── */
BOOL W w95_CryptDecodeObjectEx(DWORD enc, const char* typ, const BYTE* d, DWORD n, DWORD fl, void* para, void* out, DWORD* on) {
    (void)enc; (void)typ; (void)d; (void)n; (void)fl; (void)para; (void)out; if (on) *on = 0; SetLastError((DWORD)0x80093102); return FALSE;   /* CRYPT_E_ASN1_BADTAG */
}
void* W w95_CryptMsgOpenToDecode(DWORD enc, DWORD fl, DWORD typ, ULONG_PTR prov, void* r, void* s) { (void)enc; (void)fl; (void)typ; (void)prov; (void)r; (void)s; SetLastError((DWORD)0x8009200C); return 0; }   /* CRYPT_E_INVALID_MSG_TYPE */
BOOL W w95_CryptMsgUpdate(void* m, const BYTE* d, DWORD n, BOOL fin) { (void)m; (void)d; (void)n; (void)fin; SetLastError(ERROR_INVALID_HANDLE); return FALSE; }
LONG W w95_WinVerifyTrustEx(HWND h, GUID* g, void* d) { (void)h; (void)g; (void)d; return (LONG)0x800B0100; }   /* TRUST_E_NOSIGNATURE, wie WinVerifyTrust */

/* ───── ole32 / dwmapi ───── */
HRESULT W w95_CoInitializeSecurity(void* sd, LONG n, void* a, void* r, DWORD al, DWORD il, void* au, DWORD c, void* r3) {
    (void)sd; (void)n; (void)a; (void)r; (void)al; (void)il; (void)au; (void)c; (void)r3; return S_OK;
}
HRESULT W w95_DwmGetColorizationColor(DWORD* c, BOOL* deckend) { if (!c || !deckend) return E_INVALIDARG; *c = 0xFF000080; *deckend = TRUE; return S_OK; }   /* Titelleisten-Blau */

/* ───── shell32 / shlwapi / version ───── */
int W w95_SHCreateDirectoryExW(HWND h, const wchar_t* p, const SECURITY_ATTRIBUTES* sa) {
    (void)h; if (!p || !p[0]) return ERROR_BAD_PATHNAME;
    DWORD at = GetFileAttributesW(p);
    if (at != INVALID_FILE_ATTRIBUTES) return (at & FILE_ATTRIBUTE_DIRECTORY) ? ERROR_ALREADY_EXISTS : ERROR_FILE_EXISTS;
    wchar_t t[MAX_PATH]; size_t l = wcslen(p); if (l >= MAX_PATH) return ERROR_FILENAME_EXCED_RANGE;
    wcscpy(t, p);
    for (size_t i = 3; i <= l; i++) {
        if (t[i] == L'\\' || t[i] == L'/' || t[i] == 0) {
            wchar_t c = t[i]; t[i] = 0;
            if (GetFileAttributesW(t) == INVALID_FILE_ATTRIBUTES && !CreateDirectoryW(t, (SECURITY_ATTRIBUTES*)sa)) { DWORD e = GetLastError(); if (e != ERROR_ALREADY_EXISTS) return (int)e; }
            t[i] = c;
        }
    }
    return ERROR_SUCCESS;
}
int W w95_SHCreateDirectoryExA(HWND h, const char* p, const SECURITY_ATTRIBUTES* sa) { wchar_t b[MAX_PATH]; return w95_SHCreateDirectoryExW(h, aw(p, b, MAX_PATH), sa); }
HINSTANCE W w95_ShellExecuteA(HWND h, const char* v, const char* f, const char* p, const char* d, int s) {
    wchar_t vw[64], fw[MAX_PATH], pw[1024], dw[MAX_PATH];
    typedef HINSTANCE (W* se_fn)(HWND, const wchar_t*, const wchar_t*, const wchar_t*, const wchar_t*, int);   /* ShellExecuteW des Kerns */
    HMODULE m = GetModuleHandleA("shell32.dll"); if (!m) m = LoadLibraryA("shell32.dll");
    se_fn fn = m ? (se_fn)(void*)GetProcAddress(m, "ShellExecuteW") : 0;
    if (!fn) return (HINSTANCE)(ULONG_PTR)SE_ERR_NOASSOC;
    return fn(h, v ? aw(v, vw, 64) : 0, f ? aw(f, fw, MAX_PATH) : 0, p ? aw(p, pw, 1024) : 0, d ? aw(d, dw, MAX_PATH) : 0, s);
}
extern int W w95_wvsprintfW(wchar_t*, const wchar_t*, va_list);
int W w95_wnsprintfW(wchar_t* b, int n, const wchar_t* fmt, ...) {
    if (!b || n <= 0) return 0;
    wchar_t t[1024]; va_list a; va_start(a, fmt); int r = w95_wvsprintfW(t, fmt, a); va_end(a);   /* Windows-Formate (%s = breit), wie wsprintfW hoechstens 1024 Zeichen */
    if (r < 0) r = 0; if (r >= n) r = n - 1;
    memcpy(b, t, (size_t)r * 2); b[r] = 0; return r;
}
BOOL W w95_PathFileExistsW(const wchar_t* p) { return p && GetFileAttributesW(p) != INVALID_FILE_ATTRIBUTES; }
BOOL W w95_PathFileExistsA(const char* p) { return p && GetFileAttributesA(p) != INVALID_FILE_ATTRIBUTES; }
char* W w95_StrStrIA(const char* h, const char* n) {
    if (!h || !n) return 0; size_t l = strlen(n); if (!l) return (char*)h;
    for (; *h; h++) if (!ci_n(h, n, l)) return (char*)h;
    return 0;
}
extern BOOL W w95_VerQueryValueW(const void*, const wchar_t*, void**, UINT*);
BOOL W w95_VerQueryValueA(const void* b, const char* s, void** p, UINT* n) {   /* Texte werden in einen Puffer je Aufruf als ANSI umgewandelt */
    wchar_t sw[256]; if (!w95_VerQueryValueW(b, aw(s ? s : "\\", sw, 256), p, n)) return FALSE;
    if (s && !ci_n(s, "\\StringFileInfo\\", 16) && p && *p) {
        static char puf[8][512]; static int z; char* o = puf[z++ & 7];
        wa((const wchar_t*)*p, o, 512); *p = o; if (n) *n = (UINT)strlen(o) + 1;
    }
    return TRUE;
}

/* ───── VirtDisk: virtuelle Festplatten (VHD/ISO einhaengen) gibt es unter Win95OS nicht ───── */
DWORD W w95_OpenVirtualDisk(void* t, const wchar_t* p, DWORD m, DWORD fl, void* par, HANDLE* h) { (void)t; (void)p; (void)m; (void)fl; (void)par; if (h) *h = 0; return ERROR_NOT_SUPPORTED; }
DWORD W w95_CreateVirtualDisk(void* t, const wchar_t* p, DWORD m, void* sd, DWORD fl, ULONG pf, void* par, OVERLAPPED* o, HANDLE* h) { (void)t; (void)p; (void)m; (void)sd; (void)fl; (void)pf; (void)par; (void)o; if (h) *h = 0; return ERROR_NOT_SUPPORTED; }
DWORD W w95_AttachVirtualDisk(HANDLE h, void* sd, DWORD fl, ULONG pf, void* par, OVERLAPPED* o) { (void)h; (void)sd; (void)fl; (void)pf; (void)par; (void)o; return ERROR_NOT_SUPPORTED; }
DWORD W w95_DetachVirtualDisk(HANDLE h, DWORD fl, ULONG pf) { (void)h; (void)fl; (void)pf; return ERROR_NOT_SUPPORTED; }
DWORD W w95_GetVirtualDiskPhysicalPath(HANDLE h, ULONG* n, wchar_t* p) { (void)h; (void)n; (void)p; return ERROR_NOT_SUPPORTED; }
DWORD W w95_GetVirtualDiskInformation(HANDLE h, ULONG* n, void* i, ULONG* u) { (void)h; (void)n; (void)i; (void)u; return ERROR_NOT_SUPPORTED; }
DWORD W w95_GetVirtualDiskOperationProgress(HANDLE h, OVERLAPPED* o, void* p) { (void)h; (void)o; (void)p; return ERROR_NOT_SUPPORTED; }

/* ───── WinINet: nicht vorhanden. Programme pruefen vorher InternetGetConnectedState und lassen Aktualisierungs-
 * pruefungen und Downloads dann aus (Rufus: "keine Internetverbindung"). ───── */
#define KEIN_INET(r) { SetLastError(12007); return r; }   /* ERROR_INTERNET_NAME_NOT_RESOLVED */
BOOL W w95_InternetGetConnectedState(DWORD* fl, DWORD r) { (void)r; if (fl) *fl = 0x20; SetLastError(ERROR_NOT_SUPPORTED); return FALSE; }   /* INTERNET_CONNECTION_OFFLINE */
void* W w95_InternetOpenA(const char* a, DWORD t, const char* p, const char* b, DWORD fl) { (void)a; (void)t; (void)p; (void)b; (void)fl; KEIN_INET(0) }
void* W w95_InternetConnectA(void* h, const char* s, WORD port, const char* u, const char* pw, DWORD d, DWORD fl, DWORD_PTR c) { (void)h; (void)s; (void)port; (void)u; (void)pw; (void)d; (void)fl; (void)c; KEIN_INET(0) }
void* W w95_HttpOpenRequestA(void* h, const char* v, const char* o, const char* ver, const char* r, const char** a, DWORD fl, DWORD_PTR c) { (void)h; (void)v; (void)o; (void)ver; (void)r; (void)a; (void)fl; (void)c; KEIN_INET(0) }
BOOL W w95_HttpSendRequestA(void* h, const char* k, DWORD kl, void* o, DWORD ol) { (void)h; (void)k; (void)kl; (void)o; (void)ol; KEIN_INET(FALSE) }
BOOL W w95_HttpAddRequestHeadersA(void* h, const char* k, DWORD kl, DWORD m) { (void)h; (void)k; (void)kl; (void)m; KEIN_INET(FALSE) }
BOOL W w95_HttpQueryInfoA(void* h, DWORD i, void* b, DWORD* n, DWORD* x) { (void)h; (void)i; (void)b; (void)n; (void)x; KEIN_INET(FALSE) }
BOOL W w95_InternetReadFile(void* h, void* b, DWORD n, DWORD* r) { (void)h; (void)b; (void)n; if (r) *r = 0; KEIN_INET(FALSE) }
BOOL W w95_InternetQueryOptionA(void* h, DWORD o, void* b, DWORD* n) { (void)h; (void)o; (void)b; (void)n; KEIN_INET(FALSE) }
BOOL W w95_InternetSetOptionA(void* h, DWORD o, void* b, DWORD n) { (void)h; (void)o; (void)b; (void)n; return TRUE; }
BOOL W w95_InternetCloseHandle(void* h) { (void)h; return TRUE; }
/* InternetCrackUrlA: reines Zerlegen einer Adresse (kein Netz noetig) - Schema, Rechner, Port, Benutzer, Kennwort, Pfad, Rest */
typedef struct { DWORD gr; char* schema; DWORD schemal; int nschema; char* host; DWORD hostl; WORD port; char* ben; DWORD benl; char* pw; DWORD pwl; char* pfad; DWORD pfadl; char* extra; DWORD extral; } URLK_;
static BOOL url_teil(char** ziel, DWORD* zl, const char* s, DWORD n) {
    if (!*ziel) { if (*zl) { *ziel = (char*)s; *zl = n; } return TRUE; }   /* nur Zeiger + Laenge */
    if (*zl <= n) { *zl = n + 1; SetLastError(ERROR_INSUFFICIENT_BUFFER); return FALSE; }
    memcpy(*ziel, s, n); (*ziel)[n] = 0; *zl = n; return TRUE;
}
BOOL W w95_InternetCrackUrlA(const char* u, DWORD n, DWORD fl, void* cv) {
    (void)fl; URLK_* c = (URLK_*)cv;
    if (!u || !c || c->gr < sizeof(URLK_)) { SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
    if (!n) n = (DWORD)strlen(u);
    const char* e = u + n; const char* p = u; while (p < e && *p != ':') p++;
    if (p >= e || p + 2 >= e || p[1] != '/' || p[2] != '/') { SetLastError(12006); return FALSE; }   /* ERROR_INTERNET_UNRECOGNIZED_SCHEME */
    DWORD sl = (DWORD)(p - u); int https = sl == 5 && !ci_n(u, "https", 5), http = sl == 4 && !ci_n(u, "http", 4), ftp = sl == 3 && !ci_n(u, "ftp", 3);
    c->nschema = https ? 4 : http ? 3 : ftp ? 1 : 0;   /* INTERNET_SCHEME_HTTPS/HTTP/FTP, sonst DEFAULT */
    const char* h = p + 3; const char* he = h; while (he < e && *he != '/' && *he != '?' && *he != '#') he++;
    const char* at = 0; for (const char* q = h; q < he; q++) if (*q == '@') at = q;
    const char *bn = h, *bne = h, *pw = h, *pwe = h;
    if (at) { bne = h; while (bne < at && *bne != ':') bne++; pw = bne < at ? bne + 1 : at; pwe = at; h = at + 1; }
    const char* hp = h; while (hp < he && *hp != ':') hp++;
    WORD port = https ? 443 : http ? 80 : ftp ? 21 : 0;
    if (hp < he) { unsigned v = 0; for (const char* q = hp + 1; q < he && *q >= '0' && *q <= '9'; q++) v = v * 10 + (unsigned)(*q - '0'); port = (WORD)v; }
    c->port = port;
    const char* pf = he; const char* pfe = pf; while (pfe < e && *pfe != '?' && *pfe != '#') pfe++;
    if (!url_teil(&c->schema, &c->schemal, u, sl) || !url_teil(&c->host, &c->hostl, h, (DWORD)(hp - h)) ||
        !url_teil(&c->ben, &c->benl, bn, (DWORD)(bne - bn)) || !url_teil(&c->pw, &c->pwl, pw, (DWORD)(pwe - pw)) ||
        !url_teil(&c->pfad, &c->pfadl, pf, (DWORD)(pfe - pf)) || !url_teil(&c->extra, &c->extral, pfe, (DWORD)(e - pfe))) return FALSE;
    return TRUE;
}
