/* SPDX-License-Identifier: MPL-2.0
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* w95crt.dll (x64): weitere Funktionen fuer Chromium/Electron (claude.exe). Chromium laedt viele System-DLLs verzoegert
 * ("delay load"); fehlt dort eine Funktion, beendet sich das Programm absichtlich beim ersten Aufruf. Deshalb gibt es hier
 * jede Funktion, die claude.exe verzoegert importiert. Die meisten melden ehrlich "nicht vorhanden" (die Rueckgabe, die
 * Windows ohne die Funktion/das Geraet liefert), einige tun das Noetige:
 *  - Sicherheit (ADVAPI32): Win95OS hat keine Zugriffslisten; Sicherheitsbeschreibungen ohne DACL (= voller Zugriff),
 *    eingeschraenkte Tokens sind Kopien, CreateProcessAsUserW startet wie CreateProcessW. Die Chromium-Sandbox schuetzt
 *    unter Win95OS also NICHT - das steht so in WINDOWS_STATUS.md.
 *  - Bildschirm (USER32): ein Bildschirm, aktuelle Aufloesung; Raw-Input/Zeiger/Hotkeys: keine
 *  - ETW (EventRegister/EventWrite): ohne Wirkung; Druck (WINSPOOL): keine Drucker; Media Foundation, HID, Bluetooth,
 *    WinUSB, TPM, NCrypt, SSPI, UI Automation, DirectComposition: nicht vorhanden
 *  - COM: Schnittstellen zwischen Threads weitergeben (CoMarshalInterThreadInterfaceInStream) direkt, ohne Proxy */
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <stdint.h>
#include <string.h>
#include <wchar.h>
#include <stdio.h>

#define W WINAPI
#define NICHT_DA (HRESULT)0x80004001   /* E_NOTIMPL */
static void* neu(size_t n) { return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, n); }
static BOOL falsch(DWORD e) { SetLastError(e); return FALSE; }
/* ole32 wird nicht gelinkt: ueber GetProcAddress (der Kern stellt CoTaskMemAlloc/Free bereit) */
static void* tm_alloc(SIZE_T n) { typedef void* (WINAPI* f_t)(SIZE_T); static f_t f; if (!f) { HMODULE m = GetModuleHandleA("ole32.dll"); if (!m) m = LoadLibraryA("ole32.dll"); f = m ? (f_t)GetProcAddress(m, "CoTaskMemAlloc") : 0; } return f ? f(n) : 0; }
static void tm_frei(void* p) { typedef void (WINAPI* f_t)(void*); static f_t f; if (!p) return; if (!f) { HMODULE m = GetModuleHandleA("ole32.dll"); if (!m) m = LoadLibraryA("ole32.dll"); f = m ? (f_t)GetProcAddress(m, "CoTaskMemFree") : 0; } if (f) f(p); }
long WINAPI w95_SHGetFolderPathW(HWND h, int f, HANDLE t, DWORD fl, wchar_t* p);   /* extra.c */

/* ════════ ADVAPI32 ════════ */
BOOL W w95_AddConditionalAce(void* a, DWORD r, DWORD f, DWORD t, DWORD m, void* s, wchar_t* c, DWORD* rl) { (void)a; (void)r; (void)f; (void)t; (void)m; (void)s; (void)c; (void)rl; return TRUE; }
BOOL W w95_AddMandatoryAce(void* a, DWORD r, DWORD f, DWORD p, void* s) { (void)a; (void)r; (void)f; (void)p; (void)s; return TRUE; }
typedef struct { void* mult; int mop; int form; int typ; wchar_t* name; } TRUSTEE_;
typedef struct { DWORD rechte; int modus; DWORD erbe; TRUSTEE_ t; } EA_;
void W w95_BuildTrusteeWithSidW(TRUSTEE_* t, void* sid) { if (!t) return; memset(t, 0, sizeof *t); t->form = 0; t->name = sid; }   /* TRUSTEE_IS_SID */
void W w95_BuildExplicitAccessWithNameW(EA_* e, wchar_t* n, DWORD r, int m, DWORD i) { if (!e) return; memset(e, 0, sizeof *e); e->rechte = r; e->modus = m; e->erbe = i; e->t.form = 1; e->t.name = n; }
/* Sicherheitsbeschreibung (selbstbezogen) ohne DACL: SECURITY_DESCRIPTOR_RELATIVE = Revision, Sbz1, Control, 4 Versaetze */
static void* sd_leer(void) {
    BYTE* sd = LocalAlloc(LMEM_ZEROINIT, 20); if (!sd) return 0;
    sd[0] = 1; *(WORD*)(sd + 2) = 0x8000;   /* SE_SELF_RELATIVE, keine DACL: jeder darf alles */
    return sd;
}
DWORD W w95_BuildSecurityDescriptorW(void* o, void* g, ULONG na, void* a, ULONG ne, void* e, void* alt, ULONG* n, void** sd) {
    (void)o; (void)g; (void)na; (void)a; (void)ne; (void)e; (void)alt;
    if (!sd || !n) return ERROR_INVALID_PARAMETER;
    *sd = sd_leer(); *n = 20; return *sd ? ERROR_SUCCESS : ERROR_NOT_ENOUGH_MEMORY;
}
DWORD W w95_SetEntriesInAclW(ULONG n, EA_* e, void* alt, void** neu_acl) {
    (void)n; (void)e; (void)alt; if (!neu_acl) return ERROR_INVALID_PARAMETER;
    BYTE* a = LocalAlloc(LMEM_ZEROINIT, 8); if (!a) return ERROR_NOT_ENOUGH_MEMORY;
    a[0] = 2; *(WORD*)(a + 2) = 8;   /* ACL_REVISION, Groesse 8, keine Eintraege */
    *neu_acl = a; return ERROR_SUCCESS;
}
/* SDDL-Kuerzel fuer bekannte SIDs (Chromium: "WD" = Jeder, "AC" = alle App-Pakete ...) - vorher wurde nur die Zahlenform
 * "S-1-..." verstanden, und Chromium brach beim Setzen von Ordnerrechten ab (leeres std::optional -> ud2) */
static const struct { char k[3]; const char* sid; } sddl_kuerzel[] = {
    { "WD", "S-1-1-0" }, { "CO", "S-1-3-0" }, { "CG", "S-1-3-1" }, { "OW", "S-1-3-4" }, { "NU", "S-1-5-2" }, { "IU", "S-1-5-4" },
    { "SU", "S-1-5-6" }, { "AN", "S-1-5-7" }, { "ED", "S-1-5-9" }, { "PS", "S-1-5-10" }, { "AU", "S-1-5-11" }, { "RC", "S-1-5-12" },
    { "SY", "S-1-5-18" }, { "LS", "S-1-5-19" }, { "NS", "S-1-5-20" }, { "BA", "S-1-5-32-544" }, { "BU", "S-1-5-32-545" },
    { "BG", "S-1-5-32-546" }, { "PU", "S-1-5-32-547" }, { "AO", "S-1-5-32-548" }, { "SO", "S-1-5-32-549" }, { "PO", "S-1-5-32-550" },
    { "BO", "S-1-5-32-551" }, { "RE", "S-1-5-32-552" }, { "RU", "S-1-5-32-554" }, { "RD", "S-1-5-32-555" }, { "NO", "S-1-5-32-556" },
    { "MU", "S-1-5-32-558" }, { "LU", "S-1-5-32-559" }, { "IS", "S-1-5-32-568" }, { "CY", "S-1-5-32-569" }, { "ER", "S-1-5-32-573" },
    { "AC", "S-1-15-2-1" }, { "LW", "S-1-16-4096" }, { "ME", "S-1-16-8192" }, { "MP", "S-1-16-8448" }, { "HI", "S-1-16-12288" },
    { "SI", "S-1-16-16384" },
};
BOOL W w95_ConvertStringSidToSidW(const wchar_t* s, void** sid) {
    wchar_t lang[24];
    if (s && s[0] && s[1] && !s[2]) {   /* zweibuchstabiges SDDL-Kuerzel */
        for (unsigned i = 0; i < sizeof sddl_kuerzel / sizeof sddl_kuerzel[0]; i++) {
            wchar_t a = s[0], b = s[1]; if (a >= L'a' && a <= L'z') a -= 32; if (b >= L'a' && b <= L'z') b -= 32;
            if (a == (wchar_t)sddl_kuerzel[i].k[0] && b == (wchar_t)sddl_kuerzel[i].k[1]) {
                int j = 0; for (; sddl_kuerzel[i].sid[j]; j++) lang[j] = (wchar_t)sddl_kuerzel[i].sid[j]; lang[j] = 0; s = lang; break;
            }
        }
    }
    if (!s || !sid || (s[0] != L'S' && s[0] != L's') || s[1] != L'-') return falsch(ERROR_INVALID_SID);
    const wchar_t* p = s + 2; unsigned long long t[16]; int n = 0;
    while (*p && n < 16) { wchar_t* e; t[n++] = wcstoull(p, &e, 10); if (e == p) return falsch(ERROR_INVALID_SID); p = e; if (*p == L'-') p++; else if (*p) return falsch(ERROR_INVALID_SID); }
    if (n < 2) return falsch(ERROR_INVALID_SID);
    int sub = n - 2; BYTE* d = LocalAlloc(LMEM_ZEROINIT, 8 + 4 * (size_t)sub); if (!d) return FALSE;
    d[0] = (BYTE)t[0]; d[1] = (BYTE)sub;
    for (int i = 0; i < 6; i++) d[2 + i] = (BYTE)(t[1] >> (8 * (5 - i)));
    for (int i = 0; i < sub; i++) *(DWORD*)(d + 8 + 4 * i) = (DWORD)t[2 + i];
    *sid = d; return TRUE;
}
DWORD* W w95_GetSidSubAuthority(void* sid, DWORD i) { return (DWORD*)((BYTE*)sid + 8 + 4 * (size_t)i); }
BYTE* W w95_GetSidSubAuthorityCount(void* sid) { return (BYTE*)sid + 1; }
static HANDLE griff_neu(void) { return CreateEventW(0, TRUE, FALSE, 0); }   /* echter, schliessbarer Griff ohne Bedeutung */
BOOL W w95_CreateRestrictedToken(HANDLE alt, DWORD f, DWORD a, void* b, DWORD c, void* d, DWORD e, void* g, HANDLE* neu_t) { (void)alt; (void)f; (void)a; (void)b; (void)c; (void)d; (void)e; (void)g; if (!neu_t) return FALSE; *neu_t = griff_neu(); return *neu_t != 0; }
BOOL W w95_DuplicateTokenEx(HANDLE h, DWORD acc, void* sa, int imp, int typ, HANDLE* neu_t) { (void)h; (void)acc; (void)sa; (void)imp; (void)typ; if (!neu_t) return FALSE; *neu_t = griff_neu(); return *neu_t != 0; }
BOOL W w95_SetTokenInformation(HANDLE h, int k, void* b, DWORD n) { (void)h; (void)k; (void)b; (void)n; return TRUE; }
BOOL W w95_SetThreadToken(HANDLE* t, HANDLE tok) { (void)t; (void)tok; return TRUE; }
BOOL W w95_ImpersonateAnonymousToken(HANDLE t) { (void)t; return TRUE; }
BOOL W w95_ImpersonateNamedPipeClient(HANDLE p) { (void)p; return TRUE; }
BOOL W w95_CreateProcessAsUserW(HANDLE tok, const wchar_t* app, wchar_t* cmd, SECURITY_ATTRIBUTES* pa, SECURITY_ATTRIBUTES* ta, BOOL inh, DWORD fl, void* env, const wchar_t* cwd, STARTUPINFOW* si, PROCESS_INFORMATION* pi) {
    (void)tok; return CreateProcessW(app, cmd, pa, ta, inh, fl, env, cwd, si, pi);
}
BOOL W w95_CryptGenRandom(ULONG_PTR prov, DWORD n, BYTE* b) {
    (void)prov;
    typedef LONG (WINAPI* bgr)(void*, BYTE*, ULONG, ULONG);
    HMODULE m = GetModuleHandleA("bcrypt.dll"); if (!m) m = LoadLibraryA("bcrypt.dll");
    bgr f = m ? (bgr)GetProcAddress(m, "BCryptGenRandom") : 0;
    if (f && f(0, b, n, 2 /* BCRYPT_USE_SYSTEM_PREFERRED_RNG */) == 0) return TRUE;
    return falsch((DWORD)0x80090020);   /* NTE_FAIL */
}
BOOL W w95_CryptGetProvParam(ULONG_PTR p, DWORD k, BYTE* b, DWORD* n, DWORD f) { (void)p; (void)k; (void)b; (void)n; (void)f; return falsch((DWORD)0x80090029); }
BOOL W w95_CryptSetHashParam(ULONG_PTR h, DWORD k, const BYTE* b, DWORD f) { (void)h; (void)k; (void)b; (void)f; return falsch((DWORD)0x80090029); }
BOOL W w95_CryptSignHashW(ULONG_PTR h, DWORD k, const wchar_t* d, DWORD f, BYTE* s, DWORD* n) { (void)h; (void)k; (void)d; (void)f; (void)s; (void)n; return falsch((DWORD)0x80090029); }
/* ETW: es gibt keinen Ereignisdienst */
ULONG W w95_EventRegister(const GUID* g, void* cb, void* ctx, ULONGLONG* h) { (void)g; (void)cb; (void)ctx; if (h) *h = 1; return ERROR_SUCCESS; }
ULONG W w95_EventUnregister(ULONGLONG h) { (void)h; return ERROR_SUCCESS; }
ULONG W w95_EventSetInformation(ULONGLONG h, int k, void* b, ULONG n) { (void)h; (void)k; (void)b; (void)n; return ERROR_SUCCESS; }
ULONG W w95_EventWrite(ULONGLONG h, const void* d, ULONG n, void* e) { (void)h; (void)d; (void)n; (void)e; return ERROR_SUCCESS; }
ULONG W w95_EventWriteTransfer(ULONGLONG h, const void* d, const GUID* a, const GUID* r, ULONG n, void* e) { (void)h; (void)d; (void)a; (void)r; (void)n; (void)e; return ERROR_SUCCESS; }
BOOL W w95_GetAce(void* acl, DWORD i, void** ace) { (void)acl; (void)i; if (ace) *ace = 0; return falsch(ERROR_INVALID_PARAMETER); }   /* Zugriffslisten sind leer */
BOOL W w95_IsValidAcl(void* acl) { return acl != 0; }
BOOL W w95_GetSecurityDescriptorControl(void* sd, WORD* c, DWORD* r) { if (c) *c = sd ? *(WORD*)((BYTE*)sd + 2) : 0; if (r) *r = 1; return sd != 0; }
BOOL W w95_GetSecurityDescriptorDacl(void* sd, BOOL* da, void** acl, BOOL* def) { (void)sd; if (da) *da = FALSE; if (acl) *acl = 0; if (def) *def = FALSE; return TRUE; }
BOOL W w95_GetSecurityDescriptorSacl(void* sd, BOOL* da, void** acl, BOOL* def) { (void)sd; if (da) *da = FALSE; if (acl) *acl = 0; if (def) *def = FALSE; return TRUE; }
BOOL W w95_GetSecurityDescriptorGroup(void* sd, void** g, BOOL* def) { (void)sd; if (g) *g = 0; if (def) *def = FALSE; return TRUE; }
DWORD W w95_GetSecurityInfo(HANDLE h, int typ, DWORD info, void** o, void** g, void** dacl, void** sacl, void** sd) {
    (void)h; (void)typ; (void)info;
    if (o) *o = 0; if (g) *g = 0; if (dacl) *dacl = 0; if (sacl) *sacl = 0;
    if (sd) { *sd = sd_leer(); if (!*sd) return ERROR_NOT_ENOUGH_MEMORY; }
    return ERROR_SUCCESS;
}
DWORD W w95_SetSecurityInfo(HANDLE h, int t, DWORD i, void* o, void* g, void* d, void* s) { (void)h; (void)t; (void)i; (void)o; (void)g; (void)d; (void)s; return ERROR_SUCCESS; }
DWORD W w95_SetNamedSecurityInfoW(wchar_t* n, int t, DWORD i, void* o, void* g, void* d, void* s) { (void)n; (void)t; (void)i; (void)o; (void)g; (void)d; (void)s; return ERROR_SUCCESS; }
LONG W w95_RegDisablePredefinedCache(void) { return ERROR_SUCCESS; }
LONG W w95_RegNotifyChangeKeyValue(HKEY k, BOOL sub, DWORD f, HANDLE ev, BOOL as) { (void)k; (void)sub; (void)f; (void)ev; (void)as; return ERROR_SUCCESS; }   /* meldet keine Aenderungen */

/* ════════ dbghelp: keine Symbole ════════ */
BOOL W w95_SymInitialize(HANDLE p, const char* s, BOOL i) { (void)p; (void)s; (void)i; return TRUE; }
BOOL W w95_SymCleanup(HANDLE p) { (void)p; return TRUE; }
DWORD W w95_SymGetOptions(void) { return 0; }
DWORD W w95_SymSetOptions(DWORD o) { return o; }
BOOL W w95_SymGetSearchPathW(HANDLE p, wchar_t* b, DWORD n) { (void)p; if (b && n) b[0] = 0; return TRUE; }
BOOL W w95_SymSetSearchPathW(HANDLE p, const wchar_t* s) { (void)p; (void)s; return TRUE; }
BOOL W w95_SymFromAddr(HANDLE p, ULONGLONG a, ULONGLONG* d, void* s) { (void)p; (void)a; (void)d; (void)s; return falsch(ERROR_MOD_NOT_FOUND); }
BOOL W w95_SymGetLineFromAddr64(HANDLE p, ULONGLONG a, DWORD* d, void* l) { (void)p; (void)a; (void)d; (void)l; return falsch(ERROR_MOD_NOT_FOUND); }
BOOL W w95_SymGetModuleInfo64(HANDLE p, ULONGLONG a, void* m) { (void)p; (void)a; (void)m; return falsch(ERROR_MOD_NOT_FOUND); }
ULONGLONG W w95_SymGetModuleBase64(HANDLE p, ULONGLONG a) { (void)p; (void)a; return 0; }
void* W w95_SymFunctionTableAccess64(HANDLE p, ULONGLONG a) { (void)p; (void)a; return 0; }
BOOL W w95_StackWalk64(DWORD m, HANDLE p, HANDLE t, void* f, void* c, void* r, void* fa, void* mb, void* tr) { (void)m; (void)p; (void)t; (void)f; (void)c; (void)r; (void)fa; (void)mb; (void)tr; return FALSE; }
BOOL W w95_SymSrvGetFileIndexInfo(const char* f, void* i, DWORD fl) { (void)f; (void)i; (void)fl; return falsch(ERROR_NOT_SUPPORTED); }
DWORD W w95_UnDecorateSymbolName(const char* n, char* o, DWORD max, DWORD f) { (void)f; if (!n || !o || !max) return 0; strncpy(o, n, max - 1); o[max - 1] = 0; return (DWORD)strlen(o); }
BOOL W w95_MiniDumpWriteDump(HANDLE p, DWORD pid, HANDLE f, int t, void* e, void* u, void* c) { (void)p; (void)pid; (void)f; (void)t; (void)e; (void)u; (void)c; return falsch(ERROR_NOT_SUPPORTED); }

/* ════════ GDI32: Metadateien, Pfade, Welttransformation ════════ */
BOOL W w95_CancelDC(HDC h) { (void)h; return TRUE; }
HDC W w95_CreateEnhMetaFileW(HDC r, const wchar_t* f, const RECT* rc, const wchar_t* d) { (void)r; (void)f; (void)rc; (void)d; SetLastError(ERROR_NOT_SUPPORTED); return 0; }
HANDLE W w95_CloseEnhMetaFile(HDC h) { (void)h; return 0; }
BOOL W w95_DeleteEnhMetaFile(HANDLE h) { (void)h; return h != 0; }
BOOL W w95_EnumEnhMetaFile(HDC d, HANDLE h, void* f, void* p, const RECT* r) { (void)d; (void)h; (void)f; (void)p; (void)r; return FALSE; }
UINT W w95_GetEnhMetaFileBits(HANDLE h, UINT n, BYTE* b) { (void)h; (void)n; (void)b; return 0; }
UINT W w95_GetEnhMetaFileHeader(HANDLE h, UINT n, void* b) { (void)h; (void)n; (void)b; return 0; }
BOOL W w95_PlayEnhMetaFile(HDC d, HANDLE h, const RECT* r) { (void)d; (void)h; (void)r; return FALSE; }
BOOL W w95_PlayEnhMetaFileRecord(HDC d, void* t, const void* r, UINT n) { (void)d; (void)t; (void)r; (void)n; return FALSE; }
HANDLE W w95_SetEnhMetaFileBits(UINT n, const BYTE* b) { (void)n; (void)b; return 0; }
BOOL W w95_GdiComment(HDC h, UINT n, const BYTE* b) { (void)h; (void)n; (void)b; return TRUE; }
BOOL W w95_EqualRgn(HRGN a, HRGN b) { RECT x, y; if (GetRgnBox(a, &x) == ERROR || GetRgnBox(b, &y) == ERROR) return FALSE; return EqualRect(&x, &y); }   /* Naeherung: Rechteck-Regionen */
int W w95_ExtEscape(HDC h, int e, int n, const char* i, int no, char* o) { (void)h; (void)e; (void)n; (void)i; (void)no; (void)o; return 0; }
BOOL W w95_GetICMProfileW(HDC h, DWORD* n, wchar_t* f) { (void)h; (void)n; (void)f; return FALSE; }
DWORD W w95_GetObjectType(HGDIOBJ h) {
    if (!h) return 0;
    int n = GetObjectW(h, 0, 0);
    if (n == sizeof(BITMAP) || n == sizeof(DIBSECTION)) return OBJ_BITMAP;
    if (n == sizeof(LOGFONTW)) return OBJ_FONT;
    if (n == sizeof(LOGBRUSH)) return OBJ_BRUSH;
    if (n == sizeof(LOGPEN)) return OBJ_PEN;
    if (GetDeviceCaps((HDC)h, TECHNOLOGY) >= 0 && GetDeviceCaps((HDC)h, HORZRES) > 0) return OBJ_DC;
    return OBJ_REGION;
}
UINT W w95_GetOutlineTextMetricsW(HDC h, UINT n, void* o) { (void)h; (void)n; (void)o; return 0; }
DWORD W w95_GetRegionData(HRGN h, DWORD n, void* d) { (void)h; (void)n; (void)d; return 0; }
BOOL W w95_GetWorldTransform(HDC h, XFORM* x) { (void)h; if (!x) return FALSE; memset(x, 0, sizeof *x); x->eM11 = x->eM22 = 1.0f; return TRUE; }
BOOL W w95_SetWorldTransform(HDC h, const XFORM* x) { (void)h; (void)x; return TRUE; }      /* GDI zeichnet ohne Transformation */
BOOL W w95_ModifyWorldTransform(HDC h, const XFORM* x, DWORD m) { (void)h; (void)x; (void)m; return TRUE; }
BOOL W w95_PolyBezierTo(HDC h, const POINT* p, DWORD n) { if (n) LineTo(h, p[n - 1].x, p[n - 1].y); return TRUE; }   /* Naeherung: Linie zum Endpunkt */
BOOL W w95_SelectClipPath(HDC h, int m) { (void)h; (void)m; return TRUE; }
int W w95_SetAbortProc(HDC h, void* f) { (void)h; (void)f; return 1; }
int W w95_SetArcDirection(HDC h, int d) { (void)h; (void)d; return 1; }   /* AD_COUNTERCLOCKWISE */
BOOL W w95_SetMiterLimit(HDC h, FLOAT f, FLOAT* alt) { (void)h; (void)f; if (alt) *alt = 10.0f; return TRUE; }
BOOL W w95_WidenPath(HDC h) { (void)h; return TRUE; }

/* ════════ SHELL32 ════════ */
static wchar_t g_aumid[256];
HRESULT W w95_SetCurrentProcessExplicitAppUserModelID(const wchar_t* id) { if (!id) return E_INVALIDARG; wcsncpy(g_aumid, id, 255); return S_OK; }
HRESULT W w95_GetCurrentProcessExplicitAppUserModelID(wchar_t** id) {
    if (!id) return E_INVALIDARG; *id = 0; if (!g_aumid[0]) return E_FAIL;
    size_t n = (wcslen(g_aumid) + 1) * 2; *id = tm_alloc(n); if (!*id) return E_OUTOFMEMORY; memcpy(*id, g_aumid, n); return S_OK;
}
void W w95_SHAddToRecentDocs(UINT f, const void* p) { (void)f; (void)p; }
UINT_PTR W w95_SHAppBarMessage(DWORD m, void* d) { (void)m; (void)d; return 0; }
void W w95_SHChangeNotify(LONG e, UINT f, const void* a, const void* b) { (void)e; (void)f; (void)a; (void)b; }
HRESULT W w95_SHGetDesktopFolder(void** f) { if (f) *f = 0; return NICHT_DA; }
HRESULT W w95_SHGetPropertyStoreForWindow(HWND h, const GUID* i, void** p) { (void)h; (void)i; if (p) *p = 0; return NICHT_DA; }
BOOL W w95_SHGetSpecialFolderPathW(HWND h, wchar_t* p, int csidl, BOOL anlegen) { return SUCCEEDED(w95_SHGetFolderPathW(h, csidl | (anlegen ? 0x8000 : 0), 0, 0, p)); }
HRESULT W w95_SHGetStockIconInfo(int id, UINT f, void* i) { (void)id; (void)f; (void)i; return NICHT_DA; }
HRESULT W w95_SHOpenFolderAndSelectItems(const void* f, UINT n, const void** l, DWORD fl) { (void)f; (void)n; (void)l; (void)fl; return NICHT_DA; }
HRESULT W w95_SHParseDisplayName(const wchar_t* n, void* b, void** l, ULONG s, ULONG* o) { (void)n; (void)b; (void)s; if (l) *l = 0; if (o) *o = 0; return NICHT_DA; }
HRESULT W w95_Shell_NotifyIconGetRect(const void* i, RECT* r) { (void)i; (void)r; return E_FAIL; }

/* ════════ USER32 ════════ */
static RECT bildschirm(void) { RECT r = { 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) }; return r; }
typedef BOOL (CALLBACK* mon_fn)(HMONITOR, HDC, RECT*, LPARAM);
BOOL W w95_EnumDisplayMonitors(HDC dc, const RECT* clip, mon_fn fn, LPARAM p) {
    (void)clip; RECT r = bildschirm(); POINT z = { 0, 0 };
    HMONITOR m = MonitorFromPoint(z, MONITOR_DEFAULTTOPRIMARY);
    if (fn) fn(m, dc, &r, p);
    return TRUE;
}
BOOL W w95_EnumDisplayDevicesW(const wchar_t* dev, DWORD i, DISPLAY_DEVICEW* d, DWORD f) {
    (void)f; if (i != 0 || !d || d->cb < sizeof(DISPLAY_DEVICEW)) return FALSE;
    DWORD cb = d->cb; memset(d, 0, cb); d->cb = cb;
    wcscpy(d->DeviceName, dev ? L"\\\\.\\DISPLAY1\\Monitor0" : L"\\\\.\\DISPLAY1");
    wcscpy(d->DeviceString, dev ? L"Bildschirm" : L"Win95OS Grafik");
    d->StateFlags = 0x1 | 0x4;   /* ATTACHED_TO_DESKTOP | PRIMARY_DEVICE */
    return TRUE;
}
static BOOL modus(DEVMODEW* m, DWORD nr) {
    if (!m || (nr != ENUM_CURRENT_SETTINGS && nr != ENUM_REGISTRY_SETTINGS && nr != 0)) return FALSE;
    WORD gr = m->dmSize >= sizeof(DEVMODEW) ? (WORD)sizeof(DEVMODEW) : m->dmSize; WORD extra = m->dmDriverExtra;
    memset(m, 0, gr); m->dmSize = gr; m->dmDriverExtra = extra;
    wcscpy(m->dmDeviceName, L"\\\\.\\DISPLAY1"); m->dmSpecVersion = 0x0401;
    m->dmFields = DM_BITSPERPEL | DM_PELSWIDTH | DM_PELSHEIGHT | DM_DISPLAYFREQUENCY | DM_POSITION | DM_DISPLAYORIENTATION;
    m->dmBitsPerPel = 32; m->dmPelsWidth = (DWORD)GetSystemMetrics(SM_CXSCREEN); m->dmPelsHeight = (DWORD)GetSystemMetrics(SM_CYSCREEN); m->dmDisplayFrequency = 60;
    return TRUE;
}
BOOL W w95_EnumDisplaySettingsW(const wchar_t* d, DWORD n, DEVMODEW* m) { (void)d; return modus(m, n); }
BOOL W w95_EnumDisplaySettingsExW(const wchar_t* d, DWORD n, DEVMODEW* m, DWORD f) { (void)d; (void)f; return modus(m, n); }
BOOL W w95_GetMonitorInfoA(HMONITOR h, MONITORINFOEXA* mi) {
    MONITORINFOEXW w; memset(&w, 0, sizeof w); w.cbSize = sizeof w;
    if (!mi || !GetMonitorInfoW(h, (MONITORINFO*)&w)) { RECT r = bildschirm(); w.rcMonitor = r; w.rcWork = r; w.dwFlags = 1; }
    mi->rcMonitor = w.rcMonitor; mi->rcWork = w.rcWork; mi->dwFlags = w.dwFlags;
    if (mi->cbSize >= sizeof(MONITORINFOEXA)) strcpy(mi->szDevice, "\\\\.\\DISPLAY1");
    return TRUE;
}
LONG W w95_GetDisplayConfigBufferSizes(UINT32 f, UINT32* p, UINT32* m) { (void)f; if (p) *p = 0; if (m) *m = 0; return ERROR_NOT_SUPPORTED; }
LONG W w95_QueryDisplayConfig(UINT32 f, UINT32* np, void* p, UINT32* nm, void* m, void* t) { (void)f; (void)np; (void)p; (void)nm; (void)m; (void)t; return ERROR_NOT_SUPPORTED; }
LONG W w95_DisplayConfigGetDeviceInfo(void* p) { (void)p; return ERROR_NOT_SUPPORTED; }
BOOL W w95_GetCursorInfo(CURSORINFO* c) {
    if (!c) return FALSE;
    c->flags = CURSOR_SHOWING; c->hCursor = LoadCursorW(0, (const wchar_t*)IDC_ARROW); GetCursorPos(&c->ptScreenPos); return TRUE;
}
BOOL W w95_AddClipboardFormatListener(HWND h) { (void)h; return TRUE; }
BOOL W w95_RemoveClipboardFormatListener(HWND h) { (void)h; return TRUE; }
UINT W w95_EnumClipboardFormats(UINT f) { (void)f; return 0; }
int W w95_GetClipboardFormatNameW(UINT f, wchar_t* b, int n) { (void)f; if (b && n) b[0] = 0; return 0; }
DWORD W w95_GetClipboardSequenceNumber(void) { return 1; }
BOOL W w95_ChangeWindowMessageFilterEx(HWND h, UINT m, DWORD a, void* c) { (void)h; (void)m; (void)a; (void)c; return TRUE; }   /* keine Nachrichtenfilter */
char* W w95_CharUpperA(char* s) {
    if (!((ULONG_PTR)s >> 16)) { char c = (char)(ULONG_PTR)s; return (char*)(ULONG_PTR)(BYTE)((c >= 'a' && c <= 'z') ? c - 32 : c); }
    for (char* p = s; *p; p++) if (*p >= 'a' && *p <= 'z') *p -= 32;
    return s;
}
/* Desktops und Fensterstationen: in kompat.c (x64 und x86) */
BOOL W w95_CloseTouchInputHandle(HANDLE h) { (void)h; return TRUE; }
/* Raw Input, Zeiger, Hotkeys: werden nicht geliefert */
LRESULT W w95_DefRawInputProc(void* r, INT n, UINT h) { (void)r; (void)n; (void)h; return 0; }
UINT W w95_GetRawInputData(HANDLE h, UINT c, void* d, UINT* n, UINT hs) { (void)h; (void)c; (void)d; (void)n; (void)hs; return (UINT)-1; }
UINT W w95_GetRawInputDeviceInfoW(HANDLE h, UINT c, void* d, UINT* n) { (void)h; (void)c; (void)d; (void)n; return (UINT)-1; }
UINT W w95_GetRawInputDeviceList(void* l, UINT* n, UINT g) { (void)l; (void)g; if (n) *n = 0; return 0; }
BOOL W w95_RegisterRawInputDevices(const void* d, UINT n, UINT g) { (void)d; (void)n; (void)g; return TRUE; }
BOOL W w95_GetPointerDevice(HANDLE d, void* p) { (void)d; (void)p; return FALSE; }
BOOL W w95_GetPointerDevices(UINT32* n, void* d) { (void)d; if (n) *n = 0; return TRUE; }
BOOL W w95_GetPointerPenInfo(UINT32 id, void* p) { (void)id; (void)p; return FALSE; }
BOOL W w95_GetPointerType(UINT32 id, int* t) { (void)id; if (t) *t = 4; return FALSE; }   /* PT_MOUSE */
BOOL W w95_RegisterPointerDeviceNotifications(HWND h, BOOL r) { (void)h; (void)r; return TRUE; }
BOOL W w95_RegisterHotKey(HWND h, int id, UINT m, UINT v) { (void)h; (void)id; (void)m; (void)v; return falsch(ERROR_NOT_SUPPORTED); }
BOOL W w95_UnregisterHotKey(HWND h, int id) { (void)h; (void)id; return TRUE; }
BOOL W w95_EqualRect(const RECT* a, const RECT* b) { return a && b && a->left == b->left && a->top == b->top && a->right == b->right && a->bottom == b->bottom; }
DWORD W w95_GetGuiResources(HANDLE p, DWORD f) { (void)p; (void)f; return 100; }
int W w95_GetKeyboardLayoutList(int n, HKL* l) { if (n >= 1 && l) l[0] = (HKL)(ULONG_PTR)0x04070407; return 1; }
BOOL W w95_GetKeyboardLayoutNameW(wchar_t* b) { if (!b) return FALSE; wcscpy(b, L"00000407"); return TRUE; }
LPARAM W w95_GetMessageExtraInfo(void) { return 0; }
BOOL W w95_GetWindowDisplayAffinity(HWND h, DWORD* a) { (void)h; if (a) *a = 0; return TRUE; }
BOOL W w95_SetWindowDisplayAffinity(HWND h, DWORD a) { (void)h; (void)a; return TRUE; }
int W w95_GetWindowRgn(HWND h, HRGN r) { (void)h; (void)r; return ERROR; }   /* Fenster haben keine Form-Region */
int W w95_SetWindowRgn(HWND h, HRGN r, BOOL z) { (void)h; (void)z; if (r) DeleteObject(r); return 1; }   /* Region gehoert jetzt dem System: freigeben, Form bleibt rechteckig */
BOOL W w95_IsWindowArranged(HWND h) { (void)h; return FALSE; }
BOOL W w95_PrintWindow(HWND h, HDC d, UINT f) { (void)h; (void)d; (void)f; return FALSE; }
HANDLE W w95_RegisterDeviceNotificationW(HANDLE h, void* f, DWORD fl) { (void)h; (void)f; (void)fl; return (HANDLE)(ULONG_PTR)1; }
BOOL W w95_UnregisterDeviceNotification(HANDLE h) { (void)h; return TRUE; }
HANDLE W w95_RegisterPowerSettingNotification(HANDLE h, const GUID* g, DWORD f) { (void)h; (void)g; (void)f; return (HANDLE)(ULONG_PTR)1; }
BOOL W w95_UnregisterPowerSettingNotification(HANDLE h) { (void)h; return TRUE; }
HANDLE W w95_RegisterSuspendResumeNotification(HANDLE h, DWORD f) { (void)h; (void)f; return (HANDLE)(ULONG_PTR)1; }
BOOL W w95_UnregisterSuspendResumeNotification(HANDLE h) { (void)h; return TRUE; }
BOOL W w95_SetKeyboardState(BYTE* k) { (void)k; return TRUE; }
HANDLE W w95_SetWinEventHook(DWORD a, DWORD b, HMODULE m, void* f, DWORD p, DWORD t, DWORD fl) { (void)a; (void)b; (void)m; (void)f; (void)p; (void)t; (void)fl; return (HANDLE)(ULONG_PTR)1; }   /* es kommen keine Ereignisse */
BOOL W w95_UnhookWinEvent(HANDLE h) { (void)h; return TRUE; }
HWND W w95_WindowFromDC(HDC d) { return (d && GetObjectType((HGDIOBJ)d) == OBJ_DC) ? GetDesktopWindow() : 0; }   /* Naeherung: jeder gueltige DC gehoert (mindestens) zum Desktop; ANGLE prueft damit die native Anzeige (GetDC(NULL)) */

/* ════════ ole32 ════════ */
HRESULT W w95_CoCreateGuid(GUID* g) {
    if (!g) return E_INVALIDARG;
    if (!w95_CryptGenRandom(0, sizeof *g, (BYTE*)g)) { ULONGLONG t = __builtin_ia32_rdtsc(); memcpy(g, &t, 8); t ^= GetTickCount64() * 0x9E3779B97F4A7C15ULL; memcpy((BYTE*)g + 8, &t, 8); }
    g->Data3 = (WORD)((g->Data3 & 0x0FFF) | 0x4000); g->Data4[0] = (BYTE)((g->Data4[0] & 0x3F) | 0x80);
    return S_OK;
}
/* Weitergabe einer Schnittstelle an einen anderen Thread: ohne Apartments genuegt der Zeiger selbst */
struct strom { void** vt; LONG ref; IUnknown* ziel; };
static HRESULT W st_QI(struct strom* s, const GUID* i, void** p) { (void)i; *p = s; InterlockedIncrement(&s->ref); return S_OK; }
static ULONG W st_AddRef(struct strom* s) { return (ULONG)InterlockedIncrement(&s->ref); }
static ULONG W st_Release(struct strom* s) { LONG r = InterlockedDecrement(&s->ref); if (!r) { if (s->ziel) s->ziel->lpVtbl->Release(s->ziel); HeapFree(GetProcessHeap(), 0, s); } return (ULONG)r; }
static void* st_vt[3] = { (void*)st_QI, (void*)st_AddRef, (void*)st_Release };
HRESULT W w95_CoMarshalInterThreadInterfaceInStream(const GUID* i, IUnknown* u, void** st) {
    (void)i; if (!u || !st) return E_INVALIDARG;
    struct strom* s = neu(sizeof *s); if (!s) return E_OUTOFMEMORY;
    s->vt = st_vt; s->ref = 1; s->ziel = u; u->lpVtbl->AddRef(u); *st = s; return S_OK;
}
HRESULT W w95_CoGetInterfaceAndReleaseStream(void* st, const GUID* i, void** p) {
    struct strom* s = st; if (!s || !p) return E_INVALIDARG;
    HRESULT hr = s->ziel ? s->ziel->lpVtbl->QueryInterface(s->ziel, i, p) : E_NOINTERFACE;
    st_Release(s); return hr;
}
HRESULT W w95_CoCreateFreeThreadedMarshaler(IUnknown* o, void** m) { (void)o; if (m) *m = 0; return NICHT_DA; }
HRESULT W w95_CoRegisterClassObject(const GUID* c, IUnknown* u, DWORD k, DWORD f, DWORD* cookie) { (void)c; (void)u; (void)k; (void)f; if (cookie) *cookie = 1; return S_OK; }   /* kein Fremdaufruf moeglich */
HRESULT W w95_CoRevokeClassObject(DWORD c) { (void)c; return S_OK; }
HRESULT W w95_CoResumeClassObjects(void) { return S_OK; }
HRESULT W w95_CoRegisterInitializeSpy(void* s, ULARGE_INTEGER* c) { (void)s; if (c) c->QuadPart = 1; return S_OK; }
HRESULT W w95_CoRevokeInitializeSpy(ULARGE_INTEGER c) { (void)c; return S_OK; }
HRESULT W w95_CoSetProxyBlanket(void* p, DWORD a, DWORD b, wchar_t* n, DWORD c, DWORD d, void* e, DWORD f) { (void)p; (void)a; (void)b; (void)n; (void)c; (void)d; (void)e; (void)f; return S_OK; }
HRESULT W w95_CreateStreamOnHGlobal(HGLOBAL h, BOOL del, void** s) { (void)h; (void)del; if (s) *s = 0; return NICHT_DA; }
HRESULT W w95_CreateILockBytesOnHGlobal(HGLOBAL h, BOOL del, void** s) { (void)h; (void)del; if (s) *s = 0; return NICHT_DA; }
HRESULT W w95_GetHGlobalFromStream(void* s, HGLOBAL* h) { (void)s; if (h) *h = 0; return NICHT_DA; }
HRESULT W w95_GetHGlobalFromILockBytes(void* s, HGLOBAL* h) { (void)s; if (h) *h = 0; return NICHT_DA; }
HRESULT W w95_StgCreateDocfileOnILockBytes(void* l, DWORD m, DWORD r, void** s) { (void)l; (void)m; (void)r; if (s) *s = 0; return NICHT_DA; }
HANDLE W w95_OleDuplicateData(HANDLE h, WORD f, UINT fl) { (void)h; (void)f; (void)fl; return 0; }
HRESULT W w95_RoGetAgileReference(int o, const GUID* i, IUnknown* u, void** r) { (void)o; (void)i; (void)u; if (r) *r = 0; return NICHT_DA; }
/* PROPVARIANT: vt (2 Byte), 6 Reserve, Wert (8/16 Byte) */
HRESULT W w95_PropVariantClear(void* p) {
    if (!p) return S_OK;
    WORD vt = *(WORD*)p; void* v = *(void**)((BYTE*)p + 8);
    if (vt == 31 /* VT_LPWSTR */ || vt == 30 /* VT_LPSTR */ || vt == 72 /* VT_CLSID */) tm_frei(v);
    else if (vt == 8 /* VT_BSTR */) { typedef void (WINAPI* sf)(void*); HMODULE m = GetModuleHandleA("oleaut32.dll"); sf f = m ? (sf)GetProcAddress(m, "SysFreeString") : 0; if (f) f(v); }
    else if (vt == 13 /* VT_UNKNOWN */ || vt == 9 /* VT_DISPATCH */) { if (v) ((IUnknown*)v)->lpVtbl->Release((IUnknown*)v); }
    memset(p, 0, 24); return S_OK;
}
HRESULT W w95_PropVariantCopy(void* z, const void* q) {
    if (!z || !q) return E_INVALIDARG;
    memcpy(z, q, 24);
    WORD vt = *(const WORD*)q; void* v = *(void* const*)((const BYTE*)q + 8);
    if ((vt == 31 || vt == 30) && v) { size_t n = vt == 31 ? (wcslen(v) + 1) * 2 : strlen(v) + 1; void* c = tm_alloc(n); if (!c) return E_OUTOFMEMORY; memcpy(c, v, n); *(void**)((BYTE*)z + 8) = c; }
    else if (vt == 72 && v) { void* c = tm_alloc(16); if (!c) return E_OUTOFMEMORY; memcpy(c, v, 16); *(void**)((BYTE*)z + 8) = c; }
    else if ((vt == 13 || vt == 9) && v) ((IUnknown*)v)->lpVtbl->AddRef((IUnknown*)v);
    else if (vt == 8 && v) { typedef void* (WINAPI* sa)(const wchar_t*); HMODULE m = GetModuleHandleA("oleaut32.dll"); sa f = m ? (sa)GetProcAddress(m, "SysAllocString") : 0; *(void**)((BYTE*)z + 8) = f ? f(v) : 0; }
    return S_OK;
}
HRESULT W w95_InitPropVariantFromCLSID(const GUID* g, void* p) {
    if (!g || !p) return E_INVALIDARG; memset(p, 0, 24);
    void* c = tm_alloc(16); if (!c) return E_OUTOFMEMORY; memcpy(c, g, 16);
    *(WORD*)p = 72; *(void**)((BYTE*)p + 8) = c; return S_OK;
}
HRESULT W w95_PSCreateMemoryPropertyStore(const GUID* i, void** p) { (void)i; if (p) *p = 0; return NICHT_DA; }
int W w95_VariantCompare(const void* a, const void* b) { return memcmp(a, b, 16) ? 1 : 0; }

/* ════════ verschiedene ════════ */
BOOL W w95_CryptUIDlgViewCertificateW(const void* i, BOOL* c) { (void)i; if (c) *c = FALSE; return falsch(ERROR_NOT_SUPPORTED); }
BOOL W w95_DwmDefWindowProc(HWND h, UINT m, WPARAM w, LPARAM l, LRESULT* r) { (void)h; (void)m; (void)w; (void)l; if (r) *r = 0; return FALSE; }
HRESULT W w95_DwmExtendFrameIntoClientArea(HWND h, const void* m) { (void)h; (void)m; return S_OK; }
HRESULT W w95_DwmGetCompositionTimingInfo(HWND h, void* t) { (void)h; (void)t; return (HRESULT)0x80263001; }   /* DWM_E_COMPOSITIONDISABLED */
HRESULT W w95_DwmGetWindowAttribute(HWND h, DWORD a, void* b, DWORD n) {
    if (a == 9 && n >= sizeof(RECT)) return GetWindowRect(h, (RECT*)b) ? S_OK : E_HANDLE;   /* DWMWA_EXTENDED_FRAME_BOUNDS */
    if (a == 14 && n >= 4) { *(DWORD*)b = 0; return S_OK; }                                  /* DWMWA_CLOAKED */
    return E_INVALIDARG;
}
HRESULT W w95_WindowsCreateString(const wchar_t* s, UINT32 n, void** h);
typedef struct { UINT32 flags, len, magic, pad; const wchar_t* ptr; } w95_hstr_hdr;   /* wie HSTRING_HEADER */
HRESULT W w95_WindowsCreateStringReference(const wchar_t* s, UINT32 n, void* kopf, void** h) {
    if (!h) return E_INVALIDARG; *h = 0; if (!n) return S_OK; if (!s || !kopf) return E_POINTER;
    w95_hstr_hdr* x = (w95_hstr_hdr*)kopf; x->flags = 1; x->len = n; x->magic = 0; x->pad = 0; x->ptr = s; *h = x; return S_OK;   /* Verweis: kein Kopieren, WindowsDeleteString tut nichts */
}
BOOL W w95_CompareObjectHandles(HANDLE a, HANDLE b) { return a == b; }
/* IPHLPAPI */
BOOL W w95_CancelIPChangeNotify(OVERLAPPED* o) { (void)o; return TRUE; }
DWORD W w95_CancelMibChangeNotify2(HANDLE h) { (void)h; return NO_ERROR; }
DWORD W w95_ConvertInterfaceIndexToLuid(ULONG i, ULONGLONG* l) { if (!l) return ERROR_INVALID_PARAMETER; *l = ((ULONGLONG)6 << 48) | ((ULONGLONG)i << 24); return NO_ERROR; }   /* IF_TYPE_ETHERNET_CSMACD */
DWORD W w95_ConvertInterfaceLuidToNameW(const ULONGLONG* l, wchar_t* n, SIZE_T k) { if (!l || !n || k < 16) return ERROR_INVALID_PARAMETER; swprintf(n, k, L"ethernet_%u", (unsigned)((*l >> 24) & 0xFFFFFF)); return NO_ERROR; }
DWORD W w95_GetBestRoute2(void* a, ULONG b, const void* c, const void* d, ULONG e, void* f, void* g) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; return ERROR_NOT_FOUND; }
DWORD W w95_GetInterfaceInfo(void* t, ULONG* n) { (void)t; (void)n; return ERROR_NOT_SUPPORTED; }
DWORD W w95_IpReleaseAddress(void* a) { (void)a; return ERROR_NOT_SUPPORTED; }
DWORD W w95_IpRenewAddress(void* a) { (void)a; return ERROR_NOT_SUPPORTED; }
DWORD W w95_NotifyAddrChange(HANDLE* h, OVERLAPPED* o) { if (h) *h = 0; return o ? ERROR_IO_PENDING : ERROR_NOT_SUPPORTED; }   /* asynchron: meldet sich nie (keine Adressaenderungen bekannt) */
DWORD W w95_NotifyIpInterfaceChange(int f, void* cb, void* ctx, BOOLEAN init, HANDLE* h) { (void)f; (void)cb; (void)ctx; (void)init; if (h) *h = (HANDLE)(ULONG_PTR)1; return NO_ERROR; }
char* W w95_if_indextoname(ULONG i, char* n) { if (!n) return 0; snprintf(n, 16, "ethernet_%lu", (unsigned long)i); return n; }
ULONG W w95_if_nametoindex(const char* n) { if (!n) return 0; const char* p = strrchr(n, '_'); return p ? (ULONG)strtoul(p + 1, 0, 10) : 0; }
/* SETUPAPI, CFGMGR32: keine Geraeteliste */
#define KEINE_GERAETE { SetLastError(ERROR_NO_MORE_ITEMS); return FALSE; }
/* RPCRT4 */
LONG W w95_UuidFromStringA(const char* s, GUID* g) {
    if (!g) return 1702; if (!s) { memset(g, 0, sizeof *g); return 0; }
    unsigned a, b, c, d[8];
    if (sscanf(s, "%8x-%4x-%4x-%2x%2x-%2x%2x%2x%2x%2x%2x", &a, &b, &c, &d[0], &d[1], &d[2], &d[3], &d[4], &d[5], &d[6], &d[7]) != 11) return 1705;   /* RPC_S_INVALID_STRING_UUID */
    g->Data1 = a; g->Data2 = (WORD)b; g->Data3 = (WORD)c; for (int i = 0; i < 8; i++) g->Data4[i] = (BYTE)d[i];
    return 0;
}
/* pdh: keine Leistungsindikatoren */
#define PDH_KEIN ((LONG)0xC0000BB8)
LONG W w95_PdhOpenQueryW(const wchar_t* s, DWORD_PTR u, HANDLE* q) { (void)s; (void)u; if (q) *q = 0; return PDH_KEIN; }
LONG W w95_PdhAddEnglishCounterW(HANDLE q, const wchar_t* p, DWORD_PTR u, HANDLE* c) { (void)q; (void)p; (void)u; if (c) *c = 0; return PDH_KEIN; }
LONG W w95_PdhCollectQueryData(HANDLE q) { (void)q; return PDH_KEIN; }
LONG W w95_PdhGetFormattedCounterValue(HANDLE c, DWORD f, DWORD* t, void* v) { (void)c; (void)f; (void)t; (void)v; return PDH_KEIN; }
LONG W w95_PdhCloseQuery(HANDLE q) { (void)q; return 0; }
/* WINTRUST: keine Kataloge */
BOOL W w95_CryptCATAdminAcquireContext(HANDLE* h, const GUID* g, DWORD f) { (void)g; (void)f; if (h) *h = 0; return falsch(ERROR_NOT_SUPPORTED); }
BOOL W w95_CryptCATAdminReleaseContext(HANDLE h, DWORD f) { (void)h; (void)f; return TRUE; }
BOOL W w95_CryptCATAdminCalcHashFromFileHandle(HANDLE f, DWORD* n, BYTE* h, DWORD fl) { (void)f; (void)n; (void)h; (void)fl; return falsch(ERROR_NOT_SUPPORTED); }
HANDLE W w95_CryptCATAdminEnumCatalogFromHash(HANDLE a, BYTE* h, DWORD n, DWORD f, HANDLE* p) { (void)a; (void)h; (void)n; (void)f; (void)p; return 0; }
BOOL W w95_CryptCATAdminReleaseCatalogContext(HANDLE a, HANDLE c, DWORD f) { (void)a; (void)c; (void)f; return TRUE; }
BOOL W w95_CryptCATCatalogInfoFromContext(HANDLE c, void* i, DWORD f) { (void)c; (void)i; (void)f; return FALSE; }
/* Media Foundation: nicht vorhanden (Chromium nimmt dann die eigenen Decoder) */
#define MF_KEIN ((HRESULT)0x80004001)
HRESULT W w95_MFStartup(ULONG v, DWORD f) { (void)v; (void)f; return MF_KEIN; }
HRESULT W w95_MFShutdown(void) { return S_OK; }
LONGLONG W w95_MFGetSystemTime(void) { return (LONGLONG)GetTickCount64() * 10000; }
#define MFF(n) HRESULT W w95_##n(void* a, void* b, void* c, void* d, void* e, void* f) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; return MF_KEIN; }
MFF(MFCreateDeviceSource) MFF(MFEnumDeviceSources) MFF(MFCreateAlignedMemoryBuffer) MFF(MFCreateAsyncResult) MFF(MFCreateAttributes) MFF(MFCreateDXGIDeviceManager)
MFF(MFCreateDXGISurfaceBuffer) MFF(MFCreateEventQueue) MFF(MFCreateMediaBufferWrapper) MFF(MFCreateMediaEvent) MFF(MFCreateMediaType) MFF(MFCreateMemoryBuffer)
MFF(MFCreatePresentationDescriptor) MFF(MFCreateSample) MFF(MFCreateStreamDescriptor) MFF(MFCreateWaveFormatExFromMFMediaType) MFF(MFFrameRateToAverageTimePerFrame)
MFF(MFInitMediaTypeFromWaveFormatEx) MFF(MFLockDXGIDeviceManager) MFF(MFSerializeAttributesToStream) MFF(MFTEnumEx) MFF(MFUnlockDXGIDeviceManager) MFF(MFCreateSourceReaderFromMediaSource)
/* wevtapi */
HANDLE W w95_EvtQuery(HANDLE s, const wchar_t* p, const wchar_t* q, DWORD f) { (void)s; (void)p; (void)q; (void)f; SetLastError(ERROR_NOT_SUPPORTED); return 0; }
HANDLE W w95_EvtCreateRenderContext(DWORD n, const wchar_t** v, DWORD f) { (void)n; (void)v; (void)f; SetLastError(ERROR_NOT_SUPPORTED); return 0; }
BOOL W w95_EvtNext(HANDLE r, DWORD n, HANDLE* e, DWORD t, DWORD f, DWORD* k) { (void)r; (void)n; (void)e; (void)t; (void)f; if (k) *k = 0; return falsch(ERROR_NO_MORE_ITEMS); }
BOOL W w95_EvtRender(HANDLE c, HANDLE f, DWORD fl, DWORD n, void* b, DWORD* u, DWORD* p) { (void)c; (void)f; (void)fl; (void)n; (void)b; (void)u; (void)p; return falsch(ERROR_NOT_SUPPORTED); }
BOOL W w95_EvtClose(HANDLE h) { (void)h; return TRUE; }
/* OLEACC, UI Automation: keine Bedienungshilfen-Schnittstelle */
HRESULT W w95_AccessibleChildren(void* a, LONG s, LONG n, void* v, LONG* k) { (void)a; (void)s; (void)n; (void)v; if (k) *k = 0; return NICHT_DA; }
HRESULT W w95_AccessibleObjectFromWindow(HWND h, DWORD i, const GUID* g, void** p) { (void)h; (void)i; (void)g; if (p) *p = 0; return NICHT_DA; }
HRESULT W w95_CreateStdAccessibleObject(HWND h, LONG i, const GUID* g, void** p) { (void)h; (void)i; (void)g; if (p) *p = 0; return NICHT_DA; }
LRESULT W w95_LresultFromObject(const GUID* g, WPARAM w, IUnknown* u) { (void)g; (void)w; (void)u; return (LRESULT)NICHT_DA; }
HRESULT W w95_WindowFromAccessibleObject(void* a, HWND* h) { (void)a; if (h) *h = 0; return E_FAIL; }
HRESULT W w95_UiaHostProviderFromHwnd(HWND h, void** p) { (void)h; if (p) *p = 0; return NICHT_DA; }
LRESULT W w95_UiaReturnRawElementProvider(HWND h, WPARAM w, LPARAM l, void* p) { (void)h; (void)w; (void)l; (void)p; return 0; }
HRESULT W w95_UiaRaiseAutomationEvent(void* p, int id) { (void)p; (void)id; return S_OK; }
HRESULT W w95_UiaRaiseAutomationPropertyChangedEvent(void* p, int id, VARIANT a, VARIANT b) { (void)p; (void)id; (void)a; (void)b; return S_OK; }
HRESULT W w95_UiaRaiseStructureChangedEvent(void* p, int t, int* r, int n) { (void)p; (void)t; (void)r; (void)n; return S_OK; }
HRESULT W w95_UiaDisconnectProvider(void* p) { (void)p; return S_OK; }
HRESULT W w95_UiaDisconnectAllProviders(void) { return S_OK; }
HRESULT W w95_UiaGetReservedNotSupportedValue(IUnknown** p) { if (p) *p = 0; return NICHT_DA; }
HRESULT W w95_UiaGetReservedMixedAttributeValue(IUnknown** p) { if (p) *p = 0; return NICHT_DA; }
/* HID, WinUSB, Bluetooth: keine Geraete */
#define HID_KEIN ((LONG)0xC0110001)   /* HIDP_STATUS_INVALID_PREPARSED_DATA */
BOOL W w95_HidD_GetAttributes(HANDLE h, void* a) { (void)h; (void)a; return FALSE; }
BOOL W w95_HidD_GetPreparsedData(HANDLE h, void** p) { (void)h; if (p) *p = 0; return FALSE; }
BOOL W w95_HidD_FreePreparsedData(void* p) { (void)p; return TRUE; }
BOOL W w95_HidD_GetProductString(HANDLE h, void* b, ULONG n) { (void)h; (void)b; (void)n; return FALSE; }
BOOL W w95_HidD_GetSerialNumberString(HANDLE h, void* b, ULONG n) { (void)h; (void)b; (void)n; return FALSE; }
#define HIDF(n) LONG W w95_##n(void* a, void* b, void* c, void* d, void* e, void* f, void* g, void* h) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; return HID_KEIN; }
HIDF(HidP_GetCaps) HIDF(HidP_GetButtonCaps) HIDF(HidP_GetValueCaps) HIDF(HidP_GetScaledUsageValue) HIDF(HidP_GetUsageValue) HIDF(HidP_GetUsagesEx)
#define USBF(n) BOOL W w95_##n(void* a, void* b, void* c, void* d, void* e, void* f) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; return falsch(ERROR_NOT_SUPPORTED); }
USBF(WinUsb_Initialize) USBF(WinUsb_Free) USBF(WinUsb_ControlTransfer) USBF(WinUsb_GetAssociatedInterface) USBF(WinUsb_GetOverlappedResult) USBF(WinUsb_ReadPipe)
USBF(WinUsb_ResetPipe) USBF(WinUsb_SetCurrentAlternateSetting) USBF(WinUsb_WritePipe)
HANDLE W w95_BluetoothFindFirstRadio(void* p, HANDLE* r) { (void)p; if (r) *r = 0; SetLastError(ERROR_NO_MORE_ITEMS); return 0; }
HANDLE W w95_BluetoothFindFirstDevice(void* p, void* d) { (void)p; (void)d; SetLastError(ERROR_NO_MORE_ITEMS); return 0; }
BOOL W w95_BluetoothFindNextDevice(HANDLE h, void* d) { (void)h; (void)d; return falsch(ERROR_NO_MORE_ITEMS); }
BOOL W w95_BluetoothFindDeviceClose(HANDLE h) { (void)h; return TRUE; }
BOOL W w95_BluetoothFindRadioClose(HANDLE h) { (void)h; return TRUE; }
DWORD W w95_BluetoothGetRadioInfo(HANDLE h, void* i) { (void)h; (void)i; return ERROR_NOT_SUPPORTED; }
BOOL W w95_BluetoothIsConnectable(HANDLE h) { (void)h; return FALSE; }
BOOL W w95_BluetoothEnableDiscovery(HANDLE h, BOOL e) { (void)h; (void)e; return FALSE; }
BOOL W w95_BluetoothEnableIncomingConnections(HANDLE h, BOOL e) { (void)h; (void)e; return FALSE; }
DWORD W w95_BluetoothSdpGetAttributeValue(BYTE* r, ULONG n, USHORT a, void* d) { (void)r; (void)n; (void)a; (void)d; return ERROR_NOT_SUPPORTED; }
DWORD W w95_BluetoothSdpGetContainerElementData(BYTE* c, ULONG n, void* e, void* d) { (void)c; (void)n; (void)e; (void)d; return ERROR_NOT_SUPPORTED; }
/* shcore, Energie, Zeit */
HRESULT W w95_GetDpiForMonitor(HMONITOR m, int t, UINT* x, UINT* y) { (void)m; (void)t; if (x) *x = 96; if (y) *y = 96; return S_OK; }
HRESULT W w95_GetScaleFactorForMonitor(HMONITOR m, int* s) { (void)m; if (s) *s = 100; return S_OK; }
LONG W w95_CallNtPowerInformation(int l, void* i, ULONG ni, void* o, ULONG no) { (void)l; (void)i; (void)ni; if (o && no) memset(o, 0, no); return (LONG)0xC0000002; }
int W w95_PowerDeterminePlatformRoleEx(ULONG v) { (void)v; return 1; }   /* PlatformRoleDesktop */
void W w95_QueryUnbiasedInterruptTimePrecise(ULONGLONG* t) { if (t) { LARGE_INTEGER q, f; QueryPerformanceCounter(&q); QueryPerformanceFrequency(&f); *t = f.QuadPart ? (ULONGLONG)(q.QuadPart / f.QuadPart) * 10000000ULL + (ULONGLONG)(q.QuadPart % f.QuadPart) * 10000000ULL / (ULONGLONG)f.QuadPart : GetTickCount64() * 10000; } }
/* USERENV */
BOOL W w95_CreateEnvironmentBlock(void** env, HANDLE tok, BOOL inh) {
    (void)tok; (void)inh; if (!env) return FALSE;
    wchar_t* q = GetEnvironmentStringsW(); size_t n = 0; while (q[n] || q[n + 1]) n++; n += 2;
    wchar_t* z = HeapAlloc(GetProcessHeap(), 0, n * 2); if (!z) { FreeEnvironmentStringsW(q); return FALSE; }
    memcpy(z, q, n * 2); FreeEnvironmentStringsW(q); *env = z; return TRUE;
}
BOOL W w95_DestroyEnvironmentBlock(void* env) { if (env) HeapFree(GetProcessHeap(), 0, env); return TRUE; }
HRESULT W w95_DeriveAppContainerSidFromAppContainerName(const wchar_t* n, void** s) { (void)n; if (s) *s = 0; return NICHT_DA; }
/* ncrypt, tbs, Secur32: keine Schluesselspeicher, kein TPM, keine Anmeldepakete */
#define NTE_KEIN ((LONG)0x80090029)
#define NCF(n) LONG W w95_##n(void* a, void* b, void* c, void* d, void* e, void* f, void* g, void* h) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; return NTE_KEIN; }
NCF(NCryptOpenKey) NCF(NCryptCreatePersistedKey) NCF(NCryptFinalizeKey) NCF(NCryptExportKey)
NCF(NCryptSetProperty) NCF(NCryptSignHash) NCF(NCryptIsAlgSupported) NCF(NCryptCreateClaim)
UINT32 W w95_Tbsi_GetDeviceInfo(UINT32 n, void* i) { (void)n; (void)i; return 0x8028400F; }   /* TBS_E_TPM_NOT_FOUND */
UINT32 W w95_Tbsip_Submit_Command(void* c, UINT32 l, UINT32 p, const BYTE* b, UINT32 n, BYTE* o, UINT32* on) { (void)c; (void)l; (void)p; (void)b; (void)n; (void)o; (void)on; return 0x8028400F; }
#define SEC_KEIN ((LONG)0x80090305)   /* SEC_E_SECPKG_NOT_FOUND */
LONG W w95_AcquireCredentialsHandleW(void* a, void* b, ULONG c, void* d, void* e, void* f, void* g, void* h, void* i) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; return SEC_KEIN; }
LONG W w95_InitializeSecurityContextW(void* a, void* b, void* c, ULONG d, ULONG e, ULONG f, void* g, ULONG h, void* i, void* j, ULONG* k, void* l) { (void)a; (void)b; (void)c; (void)d; (void)e; (void)f; (void)g; (void)h; (void)i; (void)j; (void)k; (void)l; return SEC_KEIN; }
LONG W w95_QueryContextAttributesW(void* c, ULONG a, void* b) { (void)c; (void)a; (void)b; return SEC_KEIN; }
LONG W w95_QuerySecurityPackageInfoW(wchar_t* n, void** i) { (void)n; if (i) *i = 0; return SEC_KEIN; }
LONG W w95_DeleteSecurityContext(void* c) { (void)c; return 0; }
LONG W w95_FreeCredentialsHandle(void* c) { (void)c; return 0; }
LONG W w95_FreeContextBuffer(void* b) { (void)b; return 0; }
/* WINSPOOL: keine Drucker */
BOOL W w95_OpenPrinterW(wchar_t* n, HANDLE* h, void* d) { (void)n; (void)d; if (h) *h = 0; return falsch(ERROR_INVALID_PRINTER_NAME); }
BOOL W w95_ClosePrinter(HANDLE h) { (void)h; return TRUE; }
BOOL W w95_EnumPrintersW(DWORD f, wchar_t* n, DWORD l, BYTE* b, DWORD cb, DWORD* need, DWORD* ret) { (void)f; (void)n; (void)l; (void)b; (void)cb; if (need) *need = 0; if (ret) *ret = 0; return TRUE; }
BOOL W w95_GetPrinterW(HANDLE h, DWORD l, BYTE* b, DWORD n, DWORD* need) { (void)h; (void)l; (void)b; (void)n; if (need) *need = 0; return falsch(ERROR_INVALID_HANDLE); }
BOOL W w95_GetPrinterDriverW(HANDLE h, wchar_t* e, DWORD l, BYTE* b, DWORD n, DWORD* need) { (void)h; (void)e; (void)l; (void)b; (void)n; if (need) *need = 0; return falsch(ERROR_INVALID_HANDLE); }
int W w95_DeviceCapabilitiesW(const wchar_t* d, const wchar_t* p, WORD c, wchar_t* o, const void* m) { (void)d; (void)p; (void)c; (void)o; (void)m; return -1; }
LONG W w95_DocumentPropertiesW(HWND h, HANDLE p, wchar_t* n, void* o, void* i, DWORD m) { (void)h; (void)p; (void)n; (void)o; (void)i; (void)m; return -1; }
HRESULT W w95_PrintDlgExW(void* p) { (void)p; return NICHT_DA; }
/* DirectComposition: nicht vorhanden (Chromium zeichnet dann ohne) */
HRESULT W w95_DCompositionCreateDevice(void* d, const GUID* i, void** p) { (void)d; (void)i; if (p) *p = 0; return NICHT_DA; }
HRESULT W w95_DCompositionCreateSurfaceHandle(DWORD a, void* s, HANDLE* h) { (void)a; (void)s; if (h) *h = 0; return NICHT_DA; }
/* WINHTTP (Teil): Verbindungen laufen bei Chromium ueber das eigene Netz; WinHTTP nur fuer Proxy-Erkennung */
#define WH_KEIN { SetLastError(12004); return 0; }   /* ERROR_WINHTTP_INTERNAL_ERROR */
HANDLE W w95_WinHttpConnect(HANDLE s, const wchar_t* n, WORD p, DWORD r) { (void)s; (void)n; (void)p; (void)r; WH_KEIN }
HANDLE W w95_WinHttpOpenRequest(HANDLE c, const wchar_t* v, const wchar_t* o, const wchar_t* ver, const wchar_t* r, const wchar_t** a, DWORD f) { (void)c; (void)v; (void)o; (void)ver; (void)r; (void)a; (void)f; WH_KEIN }
BOOL W w95_WinHttpAddRequestHeaders(HANDLE r, const wchar_t* h, DWORD n, DWORD m) { (void)r; (void)h; (void)n; (void)m; WH_KEIN }
BOOL W w95_WinHttpSendRequest(HANDLE r, const wchar_t* h, DWORD hl, void* o, DWORD ol, DWORD t, DWORD_PTR c) { (void)r; (void)h; (void)hl; (void)o; (void)ol; (void)t; (void)c; WH_KEIN }
BOOL W w95_WinHttpReceiveResponse(HANDLE r, void* x) { (void)r; (void)x; WH_KEIN }
BOOL W w95_WinHttpQueryHeaders(HANDLE r, DWORD i, const wchar_t* n, void* b, DWORD* l, DWORD* x) { (void)r; (void)i; (void)n; (void)b; (void)l; (void)x; WH_KEIN }
BOOL W w95_WinHttpReadData(HANDLE r, void* b, DWORD n, DWORD* g) { (void)r; (void)b; (void)n; if (g) *g = 0; WH_KEIN }
BOOL W w95_WinHttpWriteData(HANDLE r, const void* b, DWORD n, DWORD* g) { (void)r; (void)b; (void)n; if (g) *g = 0; WH_KEIN }
BOOL W w95_WinHttpSetTimeouts(HANDLE h, int a, int b, int c, int d) { (void)h; (void)a; (void)b; (void)c; (void)d; return TRUE; }
BOOL W w95_WinHttpCrackUrl(const wchar_t* u, DWORD n, DWORD f, void* c) { (void)u; (void)n; (void)f; (void)c; SetLastError(12006); return FALSE; }   /* ERROR_WINHTTP_UNRECOGNIZED_SCHEME */
HRESULT W w95_CoInternetCreateSecurityManager(void* p, void** m, DWORD r) { (void)p; (void)r; if (m) *m = 0; return NICHT_DA; }
DWORD W w95_DhcpCApiInitialize(DWORD* v) { if (v) *v = 2; return ERROR_NOT_SUPPORTED; }
DWORD W w95_DhcpRequestParams(DWORD f, void* r, wchar_t* a, void* c, void* s, void* rp, BYTE* b, DWORD* n, wchar_t* t) { (void)f; (void)r; (void)a; (void)c; (void)s; (void)rp; (void)b; (void)n; (void)t; return ERROR_NOT_SUPPORTED; }
/* WTSAPI32 */
BOOL W w95_WTSRegisterSessionNotification(HWND h, DWORD f) { (void)h; (void)f; return TRUE; }
BOOL W w95_WTSUnRegisterSessionNotification(HWND h) { (void)h; return TRUE; }
BOOL W w95_WTSQuerySessionInformationW(HANDLE s, DWORD i, int k, wchar_t** b, DWORD* n) { (void)s; (void)i; (void)k; if (b) *b = 0; if (n) *n = 0; return falsch(ERROR_NOT_SUPPORTED); }
void W w95_WTSFreeMemory(void* p) { (void)p; }

/* ════════ per Ordinal geladene Funktionen (OLEAUT32, SHELL32, SHLWAPI, COMCTL32, UXTHEME, MMDEVAPI) ════════ */
/* SAFEARRAY: cDims, fFeatures, cbElements, cLocks, pvData, rgsabound[] (cElements, lLbound); vt steht 16 Byte davor */
typedef struct { USHORT dims, feat; ULONG gr, locks; void* daten; struct { ULONG n; LONG lo; } b[1]; } SA_;
static ULONG vt_groesse(USHORT vt) {
    switch (vt) { case 16: case 17: return 1; case 2: case 18: case 11: return 2; case 3: case 19: case 4: case 22: case 23: case 10: return 4;
                  case 8: case 13: case 9: return sizeof(void*); case 12: return 24; default: return 8; }
}
static SA_* sa_neu(USHORT vt, UINT dims, const LONG* lo, const ULONG* n) {
    size_t gr = 16 + sizeof(SA_) + (dims > 1 ? (dims - 1) * 8 : 0);
    BYTE* m = neu(gr); if (!m) return 0;
    *(USHORT*)m = vt;
    SA_* a = (SA_*)(m + 16); a->dims = (USHORT)dims; a->feat = 0x0080; a->gr = vt_groesse(vt);   /* FADF_HAVEVARTYPE */
    ULONGLONG k = 1;
    for (UINT i = 0; i < dims; i++) { a->b[i].n = n[dims - 1 - i]; a->b[i].lo = lo[dims - 1 - i]; k *= n[i]; }
    a->daten = neu((size_t)(k ? k : 1) * a->gr);
    if (!a->daten) { HeapFree(GetProcessHeap(), 0, m); return 0; }
    return a;
}
typedef struct { ULONG n; LONG lo; } SAB_;
SA_* W w95_SafeArrayCreate(USHORT vt, UINT dims, const SAB_* b) {
    if (!dims || !b || dims > 8) return 0;
    LONG lo[8]; ULONG n[8]; for (UINT i = 0; i < dims; i++) { lo[i] = b[i].lo; n[i] = b[i].n; }
    return sa_neu(vt, dims, lo, n);
}
SA_* W w95_SafeArrayCreateVector(USHORT vt, LONG lo, ULONG n) { return sa_neu(vt, 1, &lo, &n); }
HRESULT W w95_SafeArrayDestroy(SA_* a) { if (!a) return S_OK; if (a->locks) return (HRESULT)0x8002000D; HeapFree(GetProcessHeap(), 0, a->daten); HeapFree(GetProcessHeap(), 0, (BYTE*)a - 16); return S_OK; }   /* DISP_E_ARRAYISLOCKED */
UINT W w95_SafeArrayGetDim(SA_* a) { return a ? a->dims : 0; }
HRESULT W w95_SafeArrayGetUBound(SA_* a, UINT d, LONG* u) { if (!a || !u || !d || d > a->dims) return (HRESULT)0x8002000B; *u = a->b[a->dims - d].lo + (LONG)a->b[a->dims - d].n - 1; return S_OK; }   /* DISP_E_BADINDEX */
HRESULT W w95_SafeArrayGetLBound(SA_* a, UINT d, LONG* l) { if (!a || !l || !d || d > a->dims) return (HRESULT)0x8002000B; *l = a->b[a->dims - d].lo; return S_OK; }
HRESULT W w95_SafeArrayAccessData(SA_* a, void** p) { if (!a || !p) return E_INVALIDARG; a->locks++; *p = a->daten; return S_OK; }
HRESULT W w95_SafeArrayUnaccessData(SA_* a) { if (!a) return E_INVALIDARG; if (a->locks) a->locks--; return S_OK; }
static void* sa_stelle(SA_* a, const LONG* idx) {
    ULONGLONG o = 0, f = 1;
    for (UINT i = 0; i < a->dims; i++) { UINT d = a->dims - 1 - i; LONG k = idx[i] - a->b[d].lo; if (k < 0 || (ULONG)k >= a->b[d].n) return 0; o += (ULONGLONG)k * f; f *= a->b[d].n; }
    return (BYTE*)a->daten + o * a->gr;
}
HRESULT W w95_SafeArrayGetElement(SA_* a, const LONG* idx, void* out) { void* p = a && idx ? sa_stelle(a, idx) : 0; if (!p) return (HRESULT)0x8002000B; memcpy(out, p, a->gr); return S_OK; }
HRESULT W w95_SafeArrayPutElement(SA_* a, const LONG* idx, void* in) {
    void* p = a && idx ? sa_stelle(a, idx) : 0; if (!p) return (HRESULT)0x8002000B;
    USHORT vt = *(USHORT*)((BYTE*)a - 16);
    if ((vt == 13 || vt == 9) && in) ((IUnknown*)in)->lpVtbl->AddRef((IUnknown*)in);
    if (vt == 13 || vt == 9 || vt == 8) memcpy(p, &in, sizeof in); else memcpy(p, in, a->gr);   /* Zeigertypen werden als Wert uebergeben (BSTR: ohne Kopie) */
    return S_OK;
}
extern wchar_t* WINAPI w95_SysAllocStringLen(const wchar_t*, UINT);
#define w95_SysAllocStringLen_ w95_SysAllocStringLen
HRESULT W w95_SafeArrayLock(SA_* a) { if (!a) return E_INVALIDARG; a->locks++; return S_OK; }
HRESULT W w95_SafeArrayUnlock(SA_* a) { if (!a) return E_INVALIDARG; if (!a->locks) return (HRESULT)0x8002000E; a->locks--; return S_OK; }   /* DISP_E_ARRAYISLOCKED-aehnlich: nicht gesperrt */
HRESULT W w95_SafeArrayCopy(SA_* a, SA_** out) {
    if (!a || !out) return E_INVALIDARG;
    USHORT vt = *(USHORT*)((BYTE*)a - 16); LONG lo[8]; ULONG n[8]; if (a->dims > 8) return E_INVALIDARG;
    for (UINT i = 0; i < a->dims; i++) { lo[a->dims - 1 - i] = a->b[i].lo; n[a->dims - 1 - i] = a->b[i].n; }
    SA_* z = sa_neu(vt, a->dims, lo, n); if (!z) return E_OUTOFMEMORY;
    ULONGLONG k = 1; for (UINT i = 0; i < a->dims; i++) k *= a->b[i].n;
    if (vt == 8) { BSTR* q = (BSTR*)a->daten; BSTR* d = (BSTR*)z->daten; for (ULONGLONG i = 0; i < k; i++) d[i] = q[i] ? w95_SysAllocStringLen_((const wchar_t*)q[i], *(DWORD*)((BYTE*)q[i] - 4) / 2) : 0; }
    else { memcpy(z->daten, a->daten, (size_t)(k * a->gr)); if (vt == 13 || vt == 9) { IUnknown** d = (IUnknown**)z->daten; for (ULONGLONG i = 0; i < k; i++) if (d[i]) d[i]->lpVtbl->AddRef(d[i]); } }
    *out = z; return S_OK;
}
HRESULT W w95_SafeArrayRedim(SA_* a, const SAB_* nb) {
    if (!a || !nb) return E_INVALIDARG; if (a->locks) return (HRESULT)0x8002000D;
    UINT d = 0; /* kleinste (am wenigsten signifikante) Dimension = b[0] */
    ULONGLONG alt = 1, neu_k = 1; for (UINT i = 0; i < a->dims; i++) alt *= a->b[i].n;
    ULONGLONG rest = alt / (a->b[d].n ? a->b[d].n : 1); neu_k = rest * nb->n;
    void* np = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (size_t)(neu_k ? neu_k : 1) * a->gr); if (!np) return E_OUTOFMEMORY;
    memcpy(np, a->daten, (size_t)((alt < neu_k ? alt : neu_k) * a->gr));
    HeapFree(GetProcessHeap(), 0, a->daten); a->daten = np; a->b[d].n = nb->n; a->b[d].lo = nb->lo; return S_OK;
}
HRESULT W w95_SafeArrayGetVartype(SA_* a, USHORT* vt) { if (!a || !vt) return E_INVALIDARG; *vt = *(USHORT*)((BYTE*)a - 16); return S_OK; }
HRESULT W w95_VariantCopy(void* z, const void* q) { return w95_PropVariantCopy(z, q); }   /* VARIANT und PROPVARIANT haben fuer die einfachen Typen dieselbe Form */
HRESULT W w95_LoadRegTypeLib(const GUID* g, WORD a, WORD b, LCID l, void** t) { (void)g; (void)a; (void)b; (void)l; if (t) *t = 0; return (HRESULT)0x8002801D; }   /* TYPE_E_LIBNOTREGISTERED */
HRESULT W w95_VarBstrCmp(const wchar_t* a, const wchar_t* b, LCID l, ULONG f) {
    (void)l; if (!a) a = L""; if (!b) b = L"";
    int r = (f & 1) ? lstrcmpiW(a, b) : wcscmp(a, b);
    return r < 0 ? 0 : r == 0 ? 1 : 2;   /* VARCMP_LT / EQ / GT */
}
void W w95_ILFree(void* p) { tm_frei(p); }
void* W w95_ILCreateFromPathW(const wchar_t* p) { (void)p; return 0; }   /* keine Shell-Namensraeume */
void* W w95_SHCreateMemStream(const BYTE* d, UINT n) { (void)d; (void)n; return 0; }
typedef struct { const GUID* iid; int ofs; } QIT_;
HRESULT W w95_QISearch(void* that, const QIT_* t, const GUID* riid, void** ppv) {
    if (!ppv) return E_POINTER; *ppv = 0;
    static const GUID unk = { 0, 0, 0, { 0xC0, 0, 0, 0, 0, 0, 0, 0x46 } };
    for (int i = 0; t && t[i].iid; i++)
        if (!memcmp(t[i].iid, riid, sizeof *riid) || (i == 0 && !memcmp(riid, &unk, sizeof unk))) {
            IUnknown* u = (IUnknown*)((BYTE*)that + t[i].ofs); u->lpVtbl->AddRef(u); *ppv = u; return S_OK;
        }
    if (t && t[0].iid && !memcmp(riid, &unk, sizeof unk)) { IUnknown* u = (IUnknown*)((BYTE*)that + t[0].ofs); u->lpVtbl->AddRef(u); *ppv = u; return S_OK; }
    return E_NOINTERFACE;
}
/* TaskDialogIndirect: als einfache Meldung (TASKDIALOGCONFIG ist gepackt: Titel bei 28, Hauptanweisung 44, Inhalt 52) */
HRESULT W w95_TaskDialogIndirect(const BYTE* c, int* knopf, int* radio, BOOL* haken) {
    if (!c) return E_INVALIDARG;
    HWND eltern = *(HWND UNALIGNED*)(c + 4);
    const wchar_t* titel = *(const wchar_t* UNALIGNED*)(c + 28), *haupt = *(const wchar_t* UNALIGNED*)(c + 44), *inhalt = *(const wchar_t* UNALIGNED*)(c + 52);
    if ((ULONG_PTR)titel < 0x10000) titel = L""; if ((ULONG_PTR)haupt < 0x10000) haupt = 0; if ((ULONG_PTR)inhalt < 0x10000) inhalt = 0;
    wchar_t t[2048]; swprintf(t, 2048, L"%ls%ls%ls", haupt ? haupt : L"", haupt && inhalt ? L"\n\n" : L"", inhalt ? inhalt : L"");
    MessageBoxW(eltern, t, titel, MB_OK);
    if (knopf) *knopf = IDOK; if (radio) *radio = 0; if (haken) *haken = FALSE;
    return S_OK;
}
HRESULT W w95_DrawThemeBackgroundEx(HANDLE th, HDC d, int p, int s, const RECT* r, const void* o) { (void)th; (void)d; (void)p; (void)s; (void)r; (void)o; return NICHT_DA; }   /* keine Designs */
HRESULT W w95_ActivateAudioInterfaceAsync(const wchar_t* p, const GUID* i, void* a, void* h, void** op) { (void)p; (void)i; (void)a; (void)h; if (op) *op = 0; return NICHT_DA; }

/* ════════ claude-native-binding.node (Node-Erweiterung von Claude) ════════
 * Direkt importiert: ohne diese Funktionen laedt das Modul nicht ("LoadLibrary: nicht gefunden"). */
/* KERNEL32 */
LONG W w95_GetApplicationUserModelId(HANDLE p, UINT32* n, wchar_t* s) { (void)p; (void)s; if (n) *n = 0; return 15703; }   /* APPMODEL_ERROR_NO_APPLICATION: wie GetCurrentPackageFullName kein Paketprozess */
HANDLE W w95_OpenFileById(HANDLE v, void* id, DWORD a, DWORD s, void* sa, DWORD f) { (void)v; (void)id; (void)a; (void)s; (void)sa; (void)f; SetLastError(ERROR_NOT_SUPPORTED); return INVALID_HANDLE_VALUE; }   /* FAT32 hat keine Datei-IDs */
BOOL W w95_QueryUnbiasedInterruptTime(ULONGLONG* t) { if (!t) return falsch(ERROR_INVALID_PARAMETER); *t = GetTickCount64() * 10000ULL; return TRUE; }   /* 100-ns-Einheiten seit Start (kein Ruhezustand) */
BOOL W w95_IsProcessInJob(HANDLE p, HANDLE j, BOOL* r) { (void)p; (void)j; if (!r) return falsch(ERROR_INVALID_PARAMETER); *r = FALSE; return TRUE; }
/* USER32 */
BOOL W w95_GetGUIThreadInfo(DWORD tid, GUITHREADINFO* g) {
    (void)tid; if (!g || g->cbSize != sizeof *g) return falsch(ERROR_INVALID_PARAMETER);
    DWORD cb = g->cbSize; memset(g, 0, cb); g->cbSize = cb;
    g->hwndActive = GetActiveWindow(); g->hwndFocus = GetFocus(); g->hwndCapture = GetCapture();
    return TRUE;
}
/* OLE32 */
HRESULT W w95_CoIncrementMTAUsage(void** c) { if (!c) return E_INVALIDARG; *c = (void*)1; return S_OK; }   /* COM-Wohnungen gibt es nur eine */
HRESULT W w95_CoDecrementMTAUsage(void* c) { (void)c; return S_OK; }
/* DWMAPI */
HRESULT W w95_DwmFlush(void) { return S_OK; }   /* Win95OS zeichnet sofort, nichts aufzuschieben */
/* SHLWAPI / SHELL32 */
HRESULT W w95_AssocCreate(CLSID c, REFIID i, void** p) { (void)c; (void)i; if (p) *p = 0; return NICHT_DA; }
HRESULT W w95_SHGetKnownFolderItem(REFGUID f, DWORD fl, HANDLE t, REFIID i, void** p) { (void)f; (void)fl; (void)t; (void)i; if (p) *p = 0; return NICHT_DA; }   /* keine Shell-Elemente (IShellItem) */
/* ADVAPI32: bekannte SIDs (S-1-<Autoritaet>-<Unterautoritaeten>) */
BOOL W w95_IsWellKnownSid(PSID s, int typ) {
    static const struct { int typ; BYTE aut; BYTE n; DWORD sub[2]; } t[] = {
        { 1, 1, 1, { 0 } },          /* WinWorldSid: S-1-1-0 */
        { 4, 5, 1, { 4 } },          /* WinInteractiveSid */
        { 17, 5, 1, { 11 } },        /* WinAuthenticatedUserSid */
        { 22, 5, 1, { 18 } },        /* WinLocalSystemSid */
        { 23, 5, 1, { 19 } },        /* WinLocalServiceSid */
        { 24, 5, 1, { 20 } },        /* WinNetworkServiceSid */
        { 26, 5, 2, { 32, 544 } },   /* WinBuiltinAdministratorsSid */
        { 27, 5, 2, { 32, 545 } },   /* WinBuiltinUsersSid */
    };
    const BYTE* b = s; if (!b || b[0] != 1) return FALSE;
    for (unsigned i = 0; i < sizeof t / sizeof t[0]; i++) if (t[i].typ == typ) {
        if (b[1] != t[i].n || b[7] != t[i].aut || b[2] || b[3] || b[4] || b[5] || b[6]) return FALSE;
        for (int k = 0; k < t[i].n; k++) if (*(const DWORD*)(b + 8 + 4 * k) != t[i].sub[k]) return FALSE;
        return TRUE;
    }
    return FALSE;
}
/* IPHLPAPI: Win95OS fuehrt keine Tabelle offener TCP-Verbindungen je Prozess -> leere Tabelle */
DWORD W w95_GetExtendedTcpTable(void* tab, DWORD* n, BOOL sort, ULONG af, int cls, ULONG r) {
    (void)sort; (void)af; (void)cls; (void)r; if (!n) return ERROR_INVALID_PARAMETER;
    if (!tab || *n < 4) { *n = 4; return ERROR_INSUFFICIENT_BUFFER; }
    *(DWORD*)tab = 0; return NO_ERROR;
}
/* MPR: keine Netzlaufwerke/Freigaben */
DWORD W w95_WNetOpenEnumW(DWORD sc, DWORD ty, DWORD us, void* nr, HANDLE* h) { (void)sc; (void)ty; (void)us; (void)nr; if (h) *h = 0; return ERROR_NO_NETWORK; }
DWORD W w95_WNetEnumResourceW(HANDLE h, DWORD* n, void* b, DWORD* sz) { (void)h; (void)b; (void)sz; if (n) *n = 0; return ERROR_NO_MORE_ITEMS; }
DWORD W w95_WNetCloseEnum(HANDLE h) { (void)h; return NO_ERROR; }
/* PROPSYS: Umwandlungen fuer die einfachen Typen */
wchar_t* W w95_SysAllocString(const wchar_t* s);   /* extra2.c */
static int w_gleich_klein(const wchar_t* a, const char* b) { for (; *a && *b; a++, b++) { wchar_t c = *a >= L'A' && *a <= L'Z' ? *a + 32 : *a; if (c != (wchar_t)*b) return 0; } return !*a && !*b; }
static void w_zahl(LONGLONG x, wchar_t* t) { wchar_t r[24]; int n = 0; ULONGLONG u = x < 0 ? (ULONGLONG)(-(x + 1)) + 1 : (ULONGLONG)x; do { r[n++] = (wchar_t)(L'0' + u % 10); u /= 10; } while (u); int k = 0; if (x < 0) t[k++] = L'-'; while (n) t[k++] = r[--n]; t[k] = 0; }
static int pv_ganz(const BYTE* v, LONGLONG* x) {
    USHORT vt = *(const USHORT*)v; const BYTE* d = v + 8;
    switch (vt) { case 2: *x = *(const SHORT*)d; return 1; case 3: case 22: *x = *(const LONG*)d; return 1; case 16: *x = *(const signed char*)d; return 1;
                  case 17: *x = *d; return 1; case 18: *x = *(const USHORT*)d; return 1; case 19: case 23: *x = *(const ULONG*)d; return 1;
                  case 20: case 21: *x = *(const LONGLONG*)d; return 1; case 11: *x = *(const SHORT*)d ? 1 : 0; return 1; }
    return 0;
}
HRESULT W w95_PropVariantToBSTR(const void* pv, wchar_t** b) {
    if (!pv || !b) return E_INVALIDARG; *b = 0;
    const BYTE* v = pv; USHORT vt = *(const USHORT*)v; LONGLONG x;
    if (vt == 8 || vt == 31) { const wchar_t* s = *(wchar_t* const*)(v + 8); *b = w95_SysAllocString(s ? s : L""); }
    else if (vt == 0) *b = w95_SysAllocString(L"");
    else if (vt == 11) *b = w95_SysAllocString(*(const SHORT*)(v + 8) ? L"TRUE" : L"FALSE");
    else if (pv_ganz(v, &x)) { wchar_t t[24]; w_zahl(x, t); *b = w95_SysAllocString(t); }
    else return (HRESULT)0x80028CA0;   /* TYPE_E_TYPEMISMATCH */
    return *b ? S_OK : E_OUTOFMEMORY;
}
HRESULT W w95_VariantToBoolean(const void* var, BOOL* r) {
    if (!var || !r) return E_INVALIDARG; LONGLONG x; *r = FALSE;
    const BYTE* v = var; USHORT vt = *(const USHORT*)v;
    if (vt == 8) { const wchar_t* s = *(wchar_t* const*)(v + 8); if (s && w_gleich_klein(s, "true")) { *r = TRUE; return S_OK; } if (s && w_gleich_klein(s, "false")) return S_OK; return (HRESULT)0x80020005; }   /* DISP_E_TYPEMISMATCH */
    if (!pv_ganz(v, &x)) return (HRESULT)0x80020005;
    *r = x != 0; return S_OK;
}
HRESULT W w95_VariantToPropVariant(const void* var, void* pv) { if (!var || !pv) return E_INVALIDARG; return w95_PropVariantCopy(pv, var); }
/* WINTRUST: WinVerifyTrust prueft unter Win95OS keine Signaturen (extra.c: TRUST_E_NOSIGNATURE) - es gibt keine Anbieterdaten */
void* W w95_WTHelperProvDataFromStateData(HANDLE h) { (void)h; return 0; }
void* W w95_WTHelperGetProvSignerFromChain(void* d, DWORD i, BOOL c, DWORD j) { (void)d; (void)i; (void)c; (void)j; return 0; }
void* W w95_WTHelperGetProvCertFromChain(void* s, DWORD i) { (void)s; (void)i; return 0; }
/* POWRPROF: keine Energieverwaltung; ein festes Schema "Ausbalanciert", keine gespeicherten Werte */
BOOLEAN W w95_GetPwrCapabilities(SYSTEM_POWER_CAPABILITIES* c) { if (!c) { SetLastError(ERROR_INVALID_PARAMETER); return FALSE; } memset(c, 0, sizeof *c); return TRUE; }
DWORD W w95_PowerGetActiveScheme(HKEY k, GUID** g) {
    (void)k; if (!g) return ERROR_INVALID_PARAMETER;
    static const GUID ausbalanciert = { 0x381b4222, 0xf694, 0x41f0, { 0x96, 0x85, 0xff, 0x5b, 0xb2, 0x60, 0xdf, 0x2e } };
    *g = LocalAlloc(LMEM_FIXED, sizeof(GUID)); if (!*g) return ERROR_NOT_ENOUGH_MEMORY;
    **g = ausbalanciert; return ERROR_SUCCESS;
}
DWORD W w95_PowerReadACValueIndex(HKEY k, const GUID* s, const GUID* u, const GUID* e, DWORD* v) { (void)k; (void)s; (void)u; (void)e; if (v) *v = 0; return ERROR_FILE_NOT_FOUND; }
DWORD W w95_PowerReadDCValueIndex(HKEY k, const GUID* s, const GUID* u, const GUID* e, DWORD* v) { (void)k; (void)s; (void)u; (void)e; if (v) *v = 0; return ERROR_FILE_NOT_FOUND; }
/* OLEAUT32 (per Ordinal importiert): keine COM-Fehlerinformationen, keine Tabelle laufender Objekte */
HRESULT W w95_GetErrorInfo(ULONG r, void** e) { (void)r; if (e) *e = 0; return S_FALSE; }
HRESULT W w95_SetErrorInfo(ULONG r, void* e) { (void)r; (void)e; return S_OK; }
HRESULT W w95_GetActiveObject(const CLSID* c, void* r, void** u) { (void)c; (void)r; if (u) *u = 0; return (HRESULT)0x800401E3; }   /* MK_E_UNAVAILABLE */
/* CFGMGR32 (Geraeteverwaltung): Win95OS fuehrt keinen Windows-Geraetebaum. Die Geraeteliste ist leer, jede Abfrage eines
 * Geraeteknotens meldet CR_NO_SUCH_DEVNODE. Der Vulkan-Lader (vulkan-1.dll) sucht damit Grafiktreiber und nimmt danach den
 * per Umgebung/JSON angegebenen (SwiftShader). */
#define CR_OK 0
#define CR_KEIN_KNOTEN 0x0D
#define CR_PUFFER_KLEIN 0x1A


/* VariantChangeType: Zahlen untereinander, Zahl <-> BSTR, gleicher Typ = Kopie; alles andere DISP_E_TYPEMISMATCH */
static int vc_zahl(USHORT vt) { return vt == 2 || vt == 3 || vt == 4 || vt == 5 || vt == 11 || vt == 16 || vt == 17 || vt == 18 || vt == 19 || vt == 20 || vt == 21 || vt == 22 || vt == 23; }
HRESULT W w95_VariantChangeType(void* dst, const void* src, USHORT fl, USHORT vt) {
    (void)fl; if (!dst || !src) return E_INVALIDARG;
    USHORT sv = *(const USHORT*)src; const BYTE* sd = (const BYTE*)src + 8;
    if (sv == vt) { if (dst == src) return S_OK; return w95_VariantCopy(dst, src); }
    double d = 0; long long i = 0; int isf = 0, ok = 1; wchar_t tmp[64];
    switch (sv) {
    case 2: i = *(const short*)sd; break; case 3: case 22: i = *(const int*)sd; break; case 4: d = *(const float*)sd; isf = 1; break; case 5: d = *(const double*)sd; isf = 1; break;
    case 11: i = *(const short*)sd ? -1 : 0; break; case 16: i = *(const signed char*)sd; break; case 17: i = *sd; break; case 18: i = *(const unsigned short*)sd; break;
    case 19: case 23: i = *(const unsigned int*)sd; break; case 20: i = *(const long long*)sd; break; case 21: i = (long long)*(const unsigned long long*)sd; break;
    case 8: { const wchar_t* w = *(wchar_t* const*)sd; if (!w) w = L""; if (vt == 11) { i = (!wcscmp(w, L"True") || !wcscmp(w, L"-1") || !wcscmp(w, L"1")); i = i ? -1 : 0; }
              else if (vc_zahl(vt)) { wchar_t* e; if (vt == 4 || vt == 5) { d = wcstod(w, &e); isf = 1; } else i = wcstoll(w, &e, 10); if (e == w) ok = 0; } else ok = 0; break; }
    default: ok = 0; }
    if (!ok || (!vc_zahl(sv) && sv != 8) || (!vc_zahl(vt) && vt != 8)) return (HRESULT)0x80020005;   /* DISP_E_TYPEMISMATCH */
    BYTE nv[16]; memset(nv, 0, sizeof nv); *(USHORT*)nv = vt; BYTE* dd = nv + 8; if (!isf) d = (double)i; else i = (long long)d;
    switch (vt) {
    case 2: *(short*)dd = (short)i; break; case 3: case 22: *(int*)dd = (int)i; break; case 4: *(float*)dd = (float)d; break; case 5: *(double*)dd = d; break;
    case 11: *(short*)dd = (isf ? d != 0 : i != 0) ? -1 : 0; break; case 16: *(signed char*)dd = (signed char)i; break; case 17: *dd = (BYTE)i; break; case 18: *(unsigned short*)dd = (unsigned short)i; break;
    case 19: case 23: *(unsigned int*)dd = (unsigned int)i; break; case 20: *(long long*)dd = i; break; case 21: *(unsigned long long*)dd = (unsigned long long)i; break;
    case 8: if (vt == 8) { if (vc_zahl(sv) && sv != 4 && sv != 5) { if (sv == 11) swprintf(tmp, 64, L"%ls", i ? L"True" : L"False"); else swprintf(tmp, 64, L"%lld", i); } else swprintf(tmp, 64, L"%g", d); *(wchar_t**)dd = w95_SysAllocStringLen(tmp, (UINT)wcslen(tmp)); } break;
    }
    if (dst != src) { HRESULT h = w95_PropVariantClear(dst); if (h < 0) return h; } else w95_PropVariantClear(dst);
    memcpy(dst, nv, 16); return S_OK;
}
HRESULT W w95_VariantChangeTypeEx(void* dst, const void* src, DWORD lcid, USHORT fl, USHORT vt) { (void)lcid; return w95_VariantChangeType(dst, src, fl, vt); }
/* Ordinal-Importe ohne bekannten Namen: ehrlicher Fehlschlag (Aufruf wird einmalig gemeldet) */
UINT_PTR W w95_OrdinalUnbekannt(void) { static int g; if (!g) { g = 1; OutputDebugStringA("[windows] Aufruf eines Ordinal-Imports ohne bekannten Namen (nicht unterstuetzt)\n"); } return 0; }
HRESULT W w95_D2D1CreateFactory(int typ, const GUID* iid, const void* opt, void** out) { (void)typ; (void)iid; (void)opt; if (out) *out = 0; return (HRESULT)0x88985000; }   /* WINCODEC/D2D-Fehler: Direct2D nicht vorhanden */
