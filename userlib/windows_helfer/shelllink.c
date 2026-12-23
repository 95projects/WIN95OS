/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* COM-Klassen der Shell fuer w95crt.dll (nur 64 Bit):
 *  - CLSID_ShellLink (IShellLinkW, IPersistFile, IPropertyStore): Verknuepfungen im Speicher; Save/Load schreiben/lesen eine
 *    einfache .lnk-Datei (Windows-Dateikopf, Zeichenketten als Unicode-StringData; Ziel im Feld "relativer Pfad").
 *    Eigenschaften (z. B. AppUserModelID) werden angenommen, aber nicht in der Datei gespeichert.
 *  - CLSID_NetworkListManager (INetworkListManager): meldet "verbunden", Netzwerklisten leer. */
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

static void* com_alloc(size_t n) { typedef void* (WINAPI* F)(SIZE_T); static F f; if (!f) { HMODULE m = LoadLibraryA("ole32.dll"); f = m ? (F)GetProcAddress(m, "CoTaskMemAlloc") : 0; } return f ? f(n) : 0; }
static const GUID IID_IUnknown2 = { 0, 0, 0, { 0xC0, 0, 0, 0, 0, 0, 0, 0x46 } };
static const GUID CLSID_ShellLink2 = { 0x00021401, 0, 0, { 0xC0, 0, 0, 0, 0, 0, 0, 0x46 } };
static const GUID IID_IShellLinkW2 = { 0x000214F9, 0, 0, { 0xC0, 0, 0, 0, 0, 0, 0, 0x46 } };
static const GUID IID_IShellLinkA2 = { 0x000214EE, 0, 0, { 0xC0, 0, 0, 0, 0, 0, 0, 0x46 } };
static const GUID IID_IPersistFile2 = { 0x0000010B, 0, 0, { 0xC0, 0, 0, 0, 0, 0, 0, 0x46 } };
static const GUID IID_IPersist2 = { 0x0000010C, 0, 0, { 0xC0, 0, 0, 0, 0, 0, 0, 0x46 } };
static const GUID IID_IPropertyStore2 = { 0x886D8EEB, 0x8CF2, 0x4446, { 0x8D, 0x02, 0xCD, 0xBA, 0x1D, 0xBD, 0xCF, 0x99 } };
static const GUID CLSID_NLM = { 0xDCB00C01, 0x570F, 0x4A9B, { 0x8D, 0x69, 0x19, 0x9F, 0xDB, 0xA5, 0x72, 0x3B } };
static const GUID IID_ICPC = { 0xB196B284, 0xBAB4, 0x101A, { 0xB6, 0x9C, 0x00, 0xAA, 0x00, 0x34, 0x1D, 0x07 } };
static const GUID CLSID_GOpt = { 0x0000034B, 0, 0, { 0xC0, 0, 0, 0, 0, 0, 0, 0x46 } };
static const GUID IID_IGOpt = { 0x0000015B, 0, 0, { 0xC0, 0, 0, 0, 0, 0, 0, 0x46 } };
static const GUID IID_INLM = { 0xDCB00000, 0x570F, 0x4A9B, { 0x8D, 0x69, 0x19, 0x9F, 0xDB, 0xA5, 0x72, 0x3B } };

/* gemeinsamer Aufbau: mehrere Schnittstellen-Gesichter teilen einen Zaehler */
struct kopf2 { void** vt; struct obj2* o; };
struct obj2 {
    struct kopf2 f[3]; volatile LONG ref; int art;      /* art: 1 = ShellLink, 2 = NetworkListManager */
    wchar_t pfad[MAX_PATH], arg[512], arbeit[MAX_PATH], beschr[256], symbol[MAX_PATH], datei[MAX_PATH]; int sym_nr, zeige; WORD hotkey;
};
#define OBJ(p) (((struct kopf2*)(p))->o)
static ULONG WINAPI o_AddRef(void* p) { return (ULONG)InterlockedIncrement(&OBJ(p)->ref); }
static ULONG WINAPI o_Release(void* p) { struct obj2* o = OBJ(p); LONG r = InterlockedDecrement(&o->ref); if (!r) HeapFree(GetProcessHeap(), 0, o); return (ULONG)r; }
static HRESULT WINAPI o_QI(void* p, const GUID* i, void** out) {
    struct obj2* o = OBJ(p); if (!out) return E_POINTER; *out = 0;
    int k = -1;
    if (IsEqualGUID(i, &IID_IUnknown2)) k = 0;
    else if (o->art == 1) { if (IsEqualGUID(i, &IID_IShellLinkW2)) k = 0; else if (IsEqualGUID(i, &IID_IPersistFile2) || IsEqualGUID(i, &IID_IPersist2)) k = 1; else if (IsEqualGUID(i, &IID_IPropertyStore2)) k = 2; }
    else if (o->art == 3) { if (IsEqualGUID(i, &IID_IGOpt)) k = 0; }
    else if (o->art == 2) { if (IsEqualGUID(i, &IID_INLM)) k = 0; else if (IsEqualGUID(i, &IID_ICPC)) k = 1; }
    if (k < 0) { char t[160]; snprintf(t, sizeof t, "[com] %s QI %08lX-%04X-%04X nicht unterstuetzt\n", o->art == 1 ? "ShellLink" : "NetworkListManager", (unsigned long)i->Data1, i->Data2, i->Data3); OutputDebugStringA(t); return E_NOINTERFACE; }
    *out = &o->f[k]; InterlockedIncrement(&o->ref); return S_OK;
}
static void kopieren(wchar_t* z, int n, const wchar_t* q) { if (!q) q = L""; wcsncpy(z, q, n - 1); z[n - 1] = 0; }
static HRESULT liefern(wchar_t* z, int zn, const wchar_t* q) { if (!z) return E_POINTER; wcsncpy(z, q, zn - 1); z[zn - 1] = 0; return S_OK; }
/* IShellLinkW */
static HRESULT WINAPI sl_GetPath(void* p, wchar_t* b, int n, void* fd, DWORD fl) { (void)fd; (void)fl; return liefern(b, n, OBJ(p)->pfad); }
static HRESULT WINAPI sl_GetIDList(void* p, void** l) { (void)p; if (l) *l = 0; return S_FALSE; }
static HRESULT WINAPI sl_SetIDList(void* p, void* l) { (void)p; (void)l; return E_NOTIMPL; }
static HRESULT WINAPI sl_GetDescription(void* p, wchar_t* b, int n) { return liefern(b, n, OBJ(p)->beschr); }
static HRESULT WINAPI sl_SetDescription(void* p, const wchar_t* s) { kopieren(OBJ(p)->beschr, 256, s); return S_OK; }
static HRESULT WINAPI sl_GetWorkingDirectory(void* p, wchar_t* b, int n) { return liefern(b, n, OBJ(p)->arbeit); }
static HRESULT WINAPI sl_SetWorkingDirectory(void* p, const wchar_t* s) { kopieren(OBJ(p)->arbeit, MAX_PATH, s); return S_OK; }
static HRESULT WINAPI sl_GetArguments(void* p, wchar_t* b, int n) { return liefern(b, n, OBJ(p)->arg); }
static HRESULT WINAPI sl_SetArguments(void* p, const wchar_t* s) { kopieren(OBJ(p)->arg, 512, s); return S_OK; }
static HRESULT WINAPI sl_GetHotkey(void* p, WORD* h) { if (h) *h = OBJ(p)->hotkey; return S_OK; }
static HRESULT WINAPI sl_SetHotkey(void* p, WORD h) { OBJ(p)->hotkey = h; return S_OK; }
static HRESULT WINAPI sl_GetShowCmd(void* p, int* s) { if (s) *s = OBJ(p)->zeige ? OBJ(p)->zeige : 1; return S_OK; }
static HRESULT WINAPI sl_SetShowCmd(void* p, int s) { OBJ(p)->zeige = s; return S_OK; }
static HRESULT WINAPI sl_GetIconLocation(void* p, wchar_t* b, int n, int* i) { if (i) *i = OBJ(p)->sym_nr; return liefern(b, n, OBJ(p)->symbol); }
static HRESULT WINAPI sl_SetIconLocation(void* p, const wchar_t* s, int i) { kopieren(OBJ(p)->symbol, MAX_PATH, s); OBJ(p)->sym_nr = i; return S_OK; }
static HRESULT WINAPI sl_SetRelativePath(void* p, const wchar_t* s, DWORD r) { (void)p; (void)s; (void)r; return S_OK; }
static HRESULT WINAPI sl_Resolve(void* p, HWND h, DWORD f) { (void)h; (void)f; return GetFileAttributesW(OBJ(p)->pfad) == INVALID_FILE_ATTRIBUTES ? (HRESULT)0x80070002 : S_OK; }
static HRESULT WINAPI sl_SetPath(void* p, const wchar_t* s) { kopieren(OBJ(p)->pfad, MAX_PATH, s); return S_OK; }
static void* sl_vt[21] = { o_QI, o_AddRef, o_Release, sl_GetPath, sl_GetIDList, sl_SetIDList, sl_GetDescription, sl_SetDescription, sl_GetWorkingDirectory, sl_SetWorkingDirectory,
    sl_GetArguments, sl_SetArguments, sl_GetHotkey, sl_SetHotkey, sl_GetShowCmd, sl_SetShowCmd, sl_GetIconLocation, sl_SetIconLocation, sl_SetRelativePath, sl_Resolve, sl_SetPath };
/* IPersistFile: .lnk-Datei */
static void schreibe_str(HANDLE h, const wchar_t* s) { WORD n = (WORD)wcslen(s); DWORD w; WriteFile(h, &n, 2, &w, 0); if (n) WriteFile(h, s, n * 2u, &w, 0); }
static HRESULT WINAPI pf_GetClassID(void* p, GUID* g) { (void)p; if (g) *g = CLSID_ShellLink2; return S_OK; }
static HRESULT WINAPI pf_IsDirty(void* p) { (void)p; return S_FALSE; }
static HRESULT WINAPI pf_Load(void* p, const wchar_t* f, DWORD m) {
    struct obj2* o = OBJ(p); (void)m; HANDLE h = CreateFileW(f, GENERIC_READ, FILE_SHARE_READ, 0, OPEN_EXISTING, 0, 0); if (h == INVALID_HANDLE_VALUE) return HRESULT_FROM_WIN32(GetLastError());
    BYTE k[76]; DWORD r; if (!ReadFile(h, k, 76, &r, 0) || r != 76 || *(DWORD*)k != 0x4C) { CloseHandle(h); return (HRESULT)0x80070057; }
    DWORD fl = *(DWORD*)(k + 20); o->sym_nr = *(int*)(k + 56); o->zeige = *(int*)(k + 60); o->hotkey = *(WORD*)(k + 64);
    if (fl & 1) { WORD n; ReadFile(h, &n, 2, &r, 0); SetFilePointer(h, 0, 0, FILE_CURRENT); LARGE_INTEGER d; d.QuadPart = (LONGLONG)(n * 0) ; (void)d; /* ID-Liste uebergehen */ SetFilePointer(h, n, 0, FILE_CURRENT); }
    if (fl & 2) { DWORD sz; ReadFile(h, &sz, 4, &r, 0); if (sz > 4) SetFilePointer(h, (LONG)sz - 4, 0, FILE_CURRENT); }
    wchar_t* ziele[5] = { o->beschr, o->pfad, o->arbeit, o->arg, o->symbol }; int gr[5] = { 256, MAX_PATH, MAX_PATH, 512, MAX_PATH }; DWORD bit[5] = { 4, 8, 16, 32, 64 };
    for (int i = 0; i < 5; i++) if (fl & bit[i]) { WORD n = 0; ReadFile(h, &n, 2, &r, 0); wchar_t t[1024]; DWORD m2 = n < 1023 ? n : 1023; ReadFile(h, t, n * 2u, &r, 0); t[m2] = 0; kopieren(ziele[i], gr[i], t); }
    CloseHandle(h); kopieren(o->datei, MAX_PATH, f); return S_OK;
}
static HRESULT WINAPI pf_Save(void* p, const wchar_t* f, BOOL rem) {
    struct obj2* o = OBJ(p); (void)rem; const wchar_t* ziel = f ? f : o->datei; if (!ziel || !*ziel) return (HRESULT)0x80070057;
    { wchar_t d[MAX_PATH]; wcsncpy(d, ziel, MAX_PATH - 1); d[MAX_PATH - 1] = 0; for (wchar_t* q = d + 3; *q; q++) if (*q == L'\\') { *q = 0; CreateDirectoryW(d, 0); *q = L'\\'; } }   /* fehlende Ordner (Startmenue) anlegen */
    HANDLE h = CreateFileW(ziel, GENERIC_WRITE, 0, 0, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, 0); if (h == INVALID_HANDLE_VALUE) return HRESULT_FROM_WIN32(GetLastError());
    BYTE k[76]; memset(k, 0, sizeof k); *(DWORD*)k = 0x4C; static const BYTE clsid[16] = { 0x01, 0x14, 0x02, 0, 0, 0, 0, 0, 0xC0, 0, 0, 0, 0, 0, 0, 0x46 }; memcpy(k + 4, clsid, 16);
    DWORD fl = 0x80;   /* IsUnicode */
    if (o->beschr[0]) fl |= 4; if (o->pfad[0]) fl |= 8; if (o->arbeit[0]) fl |= 16; if (o->arg[0]) fl |= 32; if (o->symbol[0]) fl |= 64;
    *(DWORD*)(k + 20) = fl; *(DWORD*)(k + 24) = FILE_ATTRIBUTE_NORMAL; *(int*)(k + 56) = o->sym_nr; *(int*)(k + 60) = o->zeige ? o->zeige : 1; *(WORD*)(k + 64) = o->hotkey;
    DWORD w; WriteFile(h, k, 76, &w, 0);
    if (fl & 4) schreibe_str(h, o->beschr); if (fl & 8) schreibe_str(h, o->pfad); if (fl & 16) schreibe_str(h, o->arbeit); if (fl & 32) schreibe_str(h, o->arg); if (fl & 64) schreibe_str(h, o->symbol);
    CloseHandle(h); if (f && rem) kopieren(o->datei, MAX_PATH, f); return S_OK;
}
static HRESULT WINAPI pf_SaveCompleted(void* p, const wchar_t* f) { (void)p; (void)f; return S_OK; }
static HRESULT WINAPI pf_GetCurFile(void* p, wchar_t** f) { struct obj2* o = OBJ(p); if (!f) return E_POINTER; size_t n = (wcslen(o->datei) + 1) * 2; *f = (wchar_t*)com_alloc(n); if (!*f) return E_OUTOFMEMORY; memcpy(*f, o->datei, n); return o->datei[0] ? S_OK : S_FALSE; }
static void* pf_vt[9] = { o_QI, o_AddRef, o_Release, pf_GetClassID, pf_IsDirty, pf_Load, pf_Save, pf_SaveCompleted, pf_GetCurFile };
/* IPropertyStore: Werte werden angenommen, aber nicht aufbewahrt */
static HRESULT WINAPI ps_GetCount(void* p, DWORD* n) { (void)p; if (n) *n = 0; return S_OK; }
static HRESULT WINAPI ps_GetAt(void* p, DWORD i, void* k) { (void)p; (void)i; (void)k; return E_INVALIDARG; }
static HRESULT WINAPI ps_GetValue(void* p, const void* k, void* v) { (void)p; (void)k; if (v) memset(v, 0, 24); return S_OK; }
static HRESULT WINAPI ps_SetValue(void* p, const void* k, const void* v) { (void)p; (void)k; (void)v; return S_OK; }
static HRESULT WINAPI ps_Commit(void* p) { (void)p; return S_OK; }
static void* ps_vt[8] = { o_QI, o_AddRef, o_Release, ps_GetCount, ps_GetAt, ps_GetValue, ps_SetValue, ps_Commit };
/* INetworkListManager */
static HRESULT WINAPI nl_Leer(void* p, void* a, void* b) { (void)p; (void)a; (void)b; return (HRESULT)0x80004001; }   /* Netzwerklisten werden nicht gefuehrt */
static HRESULT WINAPI nl_Bool(void* p, short* r) { (void)p; if (r) *r = -1; return S_OK; }
static HRESULT WINAPI nl_Konn(void* p, int* r) { (void)p; if (r) *r = 0x40 | 0x10; return S_OK; }   /* IPV4_INTERNET | IPV6_LOCALNETWORK-aehnlich: nur "Internet verfuegbar" */
static HRESULT WINAPI nl_Nichts(void* p) { (void)p; return E_NOTIMPL; }
static HRESULT WINAPI cp_Enum(void* p, void** r) { (void)p; if (r) *r = 0; return E_NOTIMPL; }
static HRESULT WINAPI cp_Find(void* p, const GUID* g, void** r) { (void)p; (void)g; if (r) *r = 0; return (HRESULT)0x80040200; }   /* CONNECT_E_NOCONNECTION: keine Ereignisse */
static void* cp_vt[5] = { o_QI, o_AddRef, o_Release, cp_Enum, cp_Find };
static void* nl_vt[12] = { o_QI, o_AddRef, o_Release, nl_Leer, nl_Leer, nl_Leer, nl_Leer, nl_Bool, nl_Bool, nl_Konn, nl_Nichts, nl_Nichts };

static HRESULT WINAPI go_Set(void* p, int opt, ULONG_PTR v) { (void)p; (void)opt; (void)v; return S_OK; }
static HRESULT WINAPI go_Query(void* p, int opt, ULONG_PTR* v) { (void)p; (void)opt; if (v) *v = 0; return S_OK; }
static void* go_vt[5] = { o_QI, o_AddRef, o_Release, go_Set, go_Query };

HRESULT shelllink_cocreate(const GUID* clsid, const GUID* iid, void** p) {
    int art = IsEqualGUID(clsid, &CLSID_ShellLink2) ? 1 : IsEqualGUID(clsid, &CLSID_NLM) ? 2 : IsEqualGUID(clsid, &CLSID_GOpt) ? 3 : 0;
    if (!art) return (HRESULT)0x80040154;
    struct obj2* o = (struct obj2*)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *o); if (!o) return E_OUTOFMEMORY;
    o->ref = 1; o->art = art; for (int i = 0; i < 3; i++) o->f[i].o = o;
    if (art == 3) { o->f[0].vt = go_vt; o->f[1].vt = go_vt; o->f[2].vt = go_vt; } else if (art == 1) { o->f[0].vt = sl_vt; o->f[1].vt = pf_vt; o->f[2].vt = ps_vt; } else { o->f[0].vt = nl_vt; o->f[1].vt = cp_vt; o->f[2].vt = nl_vt; }
    HRESULT h = o_QI(&o->f[0], iid, p); o_Release(&o->f[0]); return h;
}
