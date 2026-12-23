/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * dateidlg.c - Dateiauswahl fuer Windows-Programme ueber COM (Nov 2026)
 *
 * CoCreateInstance(CLSID_FileOpenDialog / CLSID_FileSaveDialog) liefert hier ein IFileOpenDialog bzw. IFileSaveDialog.
 * Show() ruft GetOpenFileNameW/GetSaveFileNameW des Kerns - das ist der Dateidialog von Win95OS (dialog.c); der Aufruf
 * wartet, bis gewaehlt oder abgebrochen wurde. Das Ergebnis kommt als IShellItem (GetDisplayName mit SIGDN_FILESYSPATH).
 * SHCreateItemFromParsingName legt dieselben IShellItem-Objekte fuer vorhandene Pfade an (z. B. fuer SetFolder).
 * Nicht umgesetzt: Ereignisse (Advise nimmt an, ruft aber nie zurueck), Mehrfachauswahl (GetResults liefert ein Element),
 * Eigenschaften beim Speichern. Der Dateityp-Filter des Programms schraenkt die Anzeige nicht ein - es werden alle Dateien
 * gezeigt; GetFileTypeIndex meldet den gesetzten Index.
 */
#include <windows.h>
#include <stdint.h>
#include <string.h>
#include <wchar.h>

#define W WINAPI
typedef struct { const wchar_t* name; const wchar_t* spec; } dd_spec;

static const GUID dd_CLSID_Open = { 0xDC1C5A9C, 0xE88A, 0x4DDE, { 0xA5, 0xA1, 0x60, 0xF8, 0x2A, 0x20, 0xAE, 0xF7 } };
static const GUID dd_CLSID_Save = { 0xC0B4E2F3, 0xBA21, 0x4773, { 0x8D, 0xBA, 0x33, 0x5E, 0xC9, 0x46, 0xEB, 0x8B } };
static const GUID dd_IID_Unknown = { 0x00000000, 0x0000, 0x0000, { 0xC0, 0, 0, 0, 0, 0, 0, 0x46 } };
static const GUID dd_IID_Modal = { 0xB4DB1657, 0x70D7, 0x485E, { 0x8E, 0x3E, 0x6F, 0xCB, 0x5A, 0x5C, 0x18, 0x02 } };
static const GUID dd_IID_FileDialog = { 0x42F85136, 0xDB7E, 0x439C, { 0x85, 0xF1, 0xE4, 0x07, 0x5D, 0x13, 0x5F, 0xC8 } };
static const GUID dd_IID_FileOpen = { 0xD57C7288, 0xD4AD, 0x4768, { 0xBE, 0x02, 0x9D, 0x96, 0x95, 0x32, 0xD9, 0x60 } };
static const GUID dd_IID_FileSave = { 0x84BCCD23, 0x5FDE, 0x4CDB, { 0xAE, 0xA4, 0xAF, 0x64, 0xB8, 0x3D, 0x78, 0xAB } };
static const GUID dd_IID_ShellItem = { 0x43826D1E, 0xE718, 0x42EE, { 0xBC, 0x55, 0xA1, 0xE2, 0x61, 0xC3, 0x7B, 0xFE } };
static const GUID dd_IID_ItemArray = { 0xB63EA76D, 0x1F85, 0x456F, { 0xA1, 0x9C, 0x48, 0x15, 0x9E, 0xFA, 0x85, 0x8B } };
static int dd_gleich(const GUID* a, const GUID* b) { return a && b && !memcmp(a, b, sizeof(GUID)); }

static void* dd_neu(size_t n) { return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, n); }
static int dd_cmp_i(const wchar_t* a, const wchar_t* b) {
    for (;; a++, b++) { wchar_t x = *a, y = *b; if (x >= L'a' && x <= L'z') x -= 32; if (y >= L'a' && y <= L'z') y -= 32; if (x != y || !x) return (int)x - (int)y; }
}
static void dd_frei(void* p) { if (p) HeapFree(GetProcessHeap(), 0, p); }
/* CoTaskMemAlloc des Kerns (ole32 wird nicht gelinkt) */
static void* dd_tm(SIZE_T n) {
    typedef void* (WINAPI* f_t)(SIZE_T); static f_t f;
    if (!f) { HMODULE m = GetModuleHandleA("ole32.dll"); if (!m) m = LoadLibraryA("ole32.dll"); f = m ? (f_t)GetProcAddress(m, "CoTaskMemAlloc") : 0; }
    return f ? f(n) : 0;
}
static wchar_t* dd_tm_kopie(const wchar_t* s) { size_t n = wcslen(s) + 1; wchar_t* p = dd_tm(n * 2); if (p) memcpy(p, s, n * 2); return p; }

/* ───── IShellItem (ein Pfad) ───── */
struct dd_item { void** vt; LONG ref; wchar_t pfad[MAX_PATH]; };
static HRESULT W it_qi(struct dd_item* t, const GUID* i, void** p) {
    if (!p) return E_POINTER;
    if (dd_gleich(i, &dd_IID_Unknown) || dd_gleich(i, &dd_IID_ShellItem)) { *p = t; InterlockedIncrement(&t->ref); return S_OK; }
    *p = 0; return E_NOINTERFACE;
}
static ULONG W it_addref(struct dd_item* t) { return (ULONG)InterlockedIncrement(&t->ref); }
static ULONG W it_release(struct dd_item* t) { LONG r = InterlockedDecrement(&t->ref); if (!r) dd_frei(t); return (ULONG)r; }
static HRESULT W it_bind(struct dd_item* t, void* a, const GUID* b, const GUID* c, void** p) { (void)t; (void)a; (void)b; (void)c; if (p) *p = 0; return E_NOTIMPL; }
static struct dd_item* dd_item_neu(const wchar_t* pfad);
static HRESULT W it_parent(struct dd_item* t, void** p) {
    if (!p) return E_POINTER;
    wchar_t e[MAX_PATH]; wcsncpy(e, t->pfad, MAX_PATH - 1); e[MAX_PATH - 1] = 0;
    wchar_t* s = wcsrchr(e, L'\\'); if (!s || s == e) { *p = 0; return E_FAIL; }
    if (s == e + 2 && e[1] == L':') s[1] = 0; else *s = 0;
    struct dd_item* n = dd_item_neu(e); *p = n; return n ? S_OK : E_OUTOFMEMORY;
}
static HRESULT W it_name(struct dd_item* t, DWORD art, wchar_t** p) {
    if (!p) return E_POINTER;
    const wchar_t* q = t->pfad;
    if (art == 0 || art == 0x80018001 /* PARENTRELATIVEPARSING */ || art == 0x8001C001 /* PARENTRELATIVEEDITING */) {
        const wchar_t* s = wcsrchr(q, L'\\'); if (s && s[1]) q = s + 1;
    }
    *p = dd_tm_kopie(q); return *p ? S_OK : E_OUTOFMEMORY;
}
static HRESULT W it_attr(struct dd_item* t, DWORD maske, DWORD* a) {
    if (!a) return E_POINTER;
    DWORD x = GetFileAttributesW(t->pfad), r = 0x40000000 /* SFGAO_FILESYSTEM */;
    if (x != INVALID_FILE_ATTRIBUTES && (x & FILE_ATTRIBUTE_DIRECTORY)) r |= 0x20000000 /* SFGAO_FOLDER */ | 0x80000000 /* SFGAO_HASSUBFOLDER */;
    *a = r & maske; return *a == maske ? S_OK : S_FALSE;
}
static HRESULT W it_cmp(struct dd_item* t, struct dd_item* o, DWORD h, int* e) { (void)h; if (!e || !o) return E_POINTER; *e = dd_cmp_i(t->pfad, o->pfad); return *e ? S_FALSE : S_OK; }
static void* it_vt[8] = { (void*)it_qi, (void*)it_addref, (void*)it_release, (void*)it_bind, (void*)it_parent, (void*)it_name, (void*)it_attr, (void*)it_cmp };
static struct dd_item* dd_item_neu(const wchar_t* pfad) {
    struct dd_item* t = dd_neu(sizeof *t); if (!t) return 0;
    t->vt = it_vt; t->ref = 1; wcsncpy(t->pfad, pfad, MAX_PATH - 1);
    return t;
}

/* ───── IShellItemArray mit genau einem Element (GetResults) ───── */
struct dd_arr { void** vt; LONG ref; struct dd_item* it; };
static HRESULT W ar_qi(struct dd_arr* t, const GUID* i, void** p) {
    if (!p) return E_POINTER;
    if (dd_gleich(i, &dd_IID_Unknown) || dd_gleich(i, &dd_IID_ItemArray)) { *p = t; InterlockedIncrement(&t->ref); return S_OK; }
    *p = 0; return E_NOINTERFACE;
}
static ULONG W ar_addref(struct dd_arr* t) { return (ULONG)InterlockedIncrement(&t->ref); }
static ULONG W ar_release(struct dd_arr* t) { LONG r = InterlockedDecrement(&t->ref); if (!r) { it_release(t->it); dd_frei(t); } return (ULONG)r; }
static HRESULT W ar_nicht(struct dd_arr* t) { (void)t; return E_NOTIMPL; }
static HRESULT W ar_count(struct dd_arr* t, DWORD* n) { (void)t; if (!n) return E_POINTER; *n = 1; return S_OK; }
static HRESULT W ar_at(struct dd_arr* t, DWORD i, struct dd_item** p) { if (!p) return E_POINTER; if (i) { *p = 0; return E_INVALIDARG; } *p = t->it; it_addref(t->it); return S_OK; }
/* 3 BindToHandler 4 GetPropertyStore 5 GetPropertyDescriptionList 6 GetAttributes 7 GetCount 8 GetItemAt 9 EnumItems */
static void* ar_vt[10] = { (void*)ar_qi, (void*)ar_addref, (void*)ar_release, (void*)ar_nicht, (void*)ar_nicht, (void*)ar_nicht, (void*)ar_nicht, (void*)ar_count, (void*)ar_at, (void*)ar_nicht };

/* ───── IFileOpenDialog / IFileSaveDialog ───── */
struct dd_dlg {
    void** vt; LONG ref; int speichern;
    DWORD optionen; UINT typ_index, typ_anzahl;
    wchar_t name[MAX_PATH], titel[128], ext[16], ordner[MAX_PATH], ergebnis[MAX_PATH];
    int hat_ergebnis;
};
static HRESULT W dl_qi(struct dd_dlg* t, const GUID* i, void** p) {
    if (!p) return E_POINTER;
    if (dd_gleich(i, &dd_IID_Unknown) || dd_gleich(i, &dd_IID_Modal) || dd_gleich(i, &dd_IID_FileDialog) ||
        (!t->speichern && dd_gleich(i, &dd_IID_FileOpen)) || (t->speichern && dd_gleich(i, &dd_IID_FileSave))) { *p = t; InterlockedIncrement(&t->ref); return S_OK; }
    *p = 0; return E_NOINTERFACE;
}
static ULONG W dl_addref(struct dd_dlg* t) { return (ULONG)InterlockedIncrement(&t->ref); }
static ULONG W dl_release(struct dd_dlg* t) { LONG r = InterlockedDecrement(&t->ref); if (!r) dd_frei(t); return (ULONG)r; }
static HRESULT W dl_show(struct dd_dlg* t, HWND h) {
    typedef BOOL (WINAPI* f_t)(OPENFILENAMEW*);
    HMODULE m = GetModuleHandleA("comdlg32.dll"); if (!m) m = LoadLibraryA("comdlg32.dll");
    f_t f = m ? (f_t)GetProcAddress(m, t->speichern ? "GetSaveFileNameW" : "GetOpenFileNameW") : 0;
    if (!f) return E_FAIL;
    wchar_t puf[MAX_PATH]; wcsncpy(puf, t->name, MAX_PATH - 1); puf[MAX_PATH - 1] = 0;
    OPENFILENAMEW o; memset(&o, 0, sizeof o);
    o.lStructSize = sizeof o; o.hwndOwner = h; o.lpstrFile = puf; o.nMaxFile = MAX_PATH;
    o.lpstrInitialDir = t->ordner[0] ? t->ordner : 0; o.lpstrTitle = t->titel[0] ? t->titel : 0;
    o.lpstrDefExt = t->ext[0] ? t->ext : 0; o.nFilterIndex = t->typ_index;
    if (!f(&o)) return (HRESULT)0x800704C7;   /* HRESULT_FROM_WIN32(ERROR_CANCELLED) */
    /* Speichern: fehlende Endung wie unter Windows anhaengen */
    if (t->speichern && t->ext[0] && o.nFileExtension == 0 && wcslen(puf) + wcslen(t->ext) + 2 < MAX_PATH) { wcscat(puf, L"."); wcscat(puf, t->ext); }
    wcsncpy(t->ergebnis, puf, MAX_PATH - 1); t->hat_ergebnis = 1;
    { const wchar_t* b = wcsrchr(puf, L'\\'); wcsncpy(t->name, b ? b + 1 : puf, MAX_PATH - 1); }
    return S_OK;
}
static HRESULT W dl_types(struct dd_dlg* t, UINT n, const dd_spec* s) { (void)s; t->typ_anzahl = n; if (!t->typ_index && n) t->typ_index = 1; return S_OK; }
static HRESULT W dl_settypeidx(struct dd_dlg* t, UINT i) { t->typ_index = i; return S_OK; }
static HRESULT W dl_gettypeidx(struct dd_dlg* t, UINT* i) { if (!i) return E_POINTER; *i = t->typ_index ? t->typ_index : 1; return S_OK; }
static HRESULT W dl_advise(struct dd_dlg* t, void* e, DWORD* c) { (void)t; (void)e; if (c) *c = 1; return S_OK; }
static HRESULT W dl_unadvise(struct dd_dlg* t, DWORD c) { (void)t; (void)c; return S_OK; }
static HRESULT W dl_setopt(struct dd_dlg* t, DWORD o) { t->optionen = o; return S_OK; }
static HRESULT W dl_getopt(struct dd_dlg* t, DWORD* o) { if (!o) return E_POINTER; *o = t->optionen; return S_OK; }
static HRESULT W dl_setfolder(struct dd_dlg* t, struct dd_item* i) { if (i) wcsncpy(t->ordner, i->pfad, MAX_PATH - 1); return S_OK; }
static HRESULT W dl_getfolder(struct dd_dlg* t, struct dd_item** p) {
    if (!p) return E_POINTER;
    if (!t->ordner[0]) { *p = 0; return E_FAIL; }
    *p = dd_item_neu(t->ordner); return *p ? S_OK : E_OUTOFMEMORY;
}
static HRESULT W dl_result(struct dd_dlg* t, struct dd_item** p) {
    if (!p) return E_POINTER;
    if (!t->hat_ergebnis) { *p = 0; return E_UNEXPECTED; }
    *p = dd_item_neu(t->ergebnis); return *p ? S_OK : E_OUTOFMEMORY;
}
static HRESULT W dl_setname(struct dd_dlg* t, const wchar_t* n) { if (n) { wcsncpy(t->name, n, MAX_PATH - 1); t->name[MAX_PATH - 1] = 0; } else t->name[0] = 0; return S_OK; }
static HRESULT W dl_getname(struct dd_dlg* t, wchar_t** p) { if (!p) return E_POINTER; *p = dd_tm_kopie(t->name); return *p ? S_OK : E_OUTOFMEMORY; }
static HRESULT W dl_settitle(struct dd_dlg* t, const wchar_t* s) { if (s) { wcsncpy(t->titel, s, 127); t->titel[127] = 0; } return S_OK; }
static HRESULT W dl_ok(struct dd_dlg* t, const wchar_t* s) { (void)t; (void)s; return S_OK; }
static HRESULT W dl_addplace(struct dd_dlg* t, void* i, int w) { (void)t; (void)i; (void)w; return S_OK; }
static HRESULT W dl_defext(struct dd_dlg* t, const wchar_t* e) { if (e) { if (*e == L'.') e++; wcsncpy(t->ext, e, 15); t->ext[15] = 0; } else t->ext[0] = 0; return S_OK; }
static HRESULT W dl_close(struct dd_dlg* t, HRESULT h) { (void)t; (void)h; return S_OK; }
static HRESULT W dl_guid(struct dd_dlg* t, const GUID* g) { (void)t; (void)g; return S_OK; }
static HRESULT W dl_clear(struct dd_dlg* t) { (void)t; return S_OK; }
static HRESULT W dl_filter(struct dd_dlg* t, void* f) { (void)t; (void)f; return S_OK; }
static HRESULT W dl_results(struct dd_dlg* t, struct dd_arr** p) {   /* IFileOpenDialog::GetResults / GetSelectedItems */
    if (!p) return E_POINTER;
    if (!t->hat_ergebnis) { *p = 0; return E_UNEXPECTED; }
    struct dd_arr* a = dd_neu(sizeof *a); if (!a) return E_OUTOFMEMORY;
    a->vt = ar_vt; a->ref = 1; a->it = dd_item_neu(t->ergebnis); if (!a->it) { dd_frei(a); return E_OUTOFMEMORY; }
    *p = a; return S_OK;
}
static HRESULT W dl_saveitem(struct dd_dlg* t, struct dd_item* i) {   /* IFileSaveDialog::SetSaveAsItem */
    if (!i) return E_INVALIDARG;
    const wchar_t* b = wcsrchr(i->pfad, L'\\');
    if (b) { size_t n = (size_t)(b - i->pfad); if (n < MAX_PATH) { wcsncpy(t->ordner, i->pfad, n); t->ordner[n] = 0; } dl_setname(t, b + 1); }
    else dl_setname(t, i->pfad);
    return S_OK;
}
static HRESULT W dl_nicht(struct dd_dlg* t) { (void)t; return E_NOTIMPL; }
/* 0-2 IUnknown, 3 Show, 4 SetFileTypes, 5 SetFileTypeIndex, 6 GetFileTypeIndex, 7 Advise, 8 Unadvise, 9 SetOptions,
 * 10 GetOptions, 11 SetDefaultFolder, 12 SetFolder, 13 GetFolder, 14 GetCurrentSelection, 15 SetFileName, 16 GetFileName,
 * 17 SetTitle, 18 SetOkButtonLabel, 19 SetFileNameLabel, 20 GetResult, 21 AddPlace, 22 SetDefaultExtension, 23 Close,
 * 24 SetClientGuid, 25 ClearClientData, 26 SetFilter; Oeffnen: 27 GetResults, 28 GetSelectedItems;
 * Speichern: 27 SetSaveAsItem, 28 SetProperties, 29 SetCollectedProperties, 30 GetProperties, 31 ApplyProperties */
static void* dl_vt_open[29], *dl_vt_save[32];
static void dl_vt_fuellen(void** v) {
    void* g[27] = { (void*)dl_qi, (void*)dl_addref, (void*)dl_release, (void*)dl_show, (void*)dl_types, (void*)dl_settypeidx, (void*)dl_gettypeidx,
        (void*)dl_advise, (void*)dl_unadvise, (void*)dl_setopt, (void*)dl_getopt, (void*)dl_setfolder, (void*)dl_setfolder, (void*)dl_getfolder,
        (void*)dl_result, (void*)dl_setname, (void*)dl_getname, (void*)dl_settitle, (void*)dl_ok, (void*)dl_ok, (void*)dl_result,
        (void*)dl_addplace, (void*)dl_defext, (void*)dl_close, (void*)dl_guid, (void*)dl_clear, (void*)dl_filter };
    for (int i = 0; i < 27; i++) v[i] = g[i];
}
HRESULT dateidlg_cocreate(const GUID* clsid, const GUID* iid, void** p) {
    int sp = dd_gleich(clsid, &dd_CLSID_Save);
    if (!sp && !dd_gleich(clsid, &dd_CLSID_Open)) return (HRESULT)0x80040154;   /* REGDB_E_CLASSNOTREG: nicht von hier */
    if (!p) return E_POINTER;
    if (!dl_vt_open[0]) {
        dl_vt_fuellen(dl_vt_open); dl_vt_open[27] = (void*)dl_results; dl_vt_open[28] = (void*)dl_results;
        dl_vt_fuellen(dl_vt_save); dl_vt_save[27] = (void*)dl_saveitem; for (int i = 28; i < 32; i++) dl_vt_save[i] = (void*)dl_nicht;
    }
    struct dd_dlg* t = dd_neu(sizeof *t); if (!t) return E_OUTOFMEMORY;
    t->vt = sp ? dl_vt_save : dl_vt_open; t->ref = 1; t->speichern = sp;
    HRESULT hr = dl_qi(t, iid, p); dl_release(t);
    return hr;
}
HRESULT W w95_SHCreateItemFromParsingName(const wchar_t* pfad, void* bc, const GUID* iid, void** p) {
    (void)bc;
    if (!p) return E_POINTER;
    *p = 0;
    if (!pfad || !*pfad) return E_INVALIDARG;
    if (GetFileAttributesW(pfad) == INVALID_FILE_ATTRIBUTES) return (HRESULT)0x80070002;   /* HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) */
    if (!dd_gleich(iid, &dd_IID_ShellItem) && !dd_gleich(iid, &dd_IID_Unknown)) return E_NOINTERFACE;   /* kein IShellItem2 */
    struct dd_item* t = dd_item_neu(pfad); if (!t) return E_OUTOFMEMORY;
    *p = t; return S_OK;
}
