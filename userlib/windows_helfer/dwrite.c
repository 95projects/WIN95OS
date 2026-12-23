/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* w95crt.dll (x64): DirectWrite (dwrite.dll) auf Grundlage von ttf.c.
 *
 * Umgesetzt, was Chromium/Skia und Electron-Programme zum Zeichnen von Text brauchen:
 *  - IDWriteFactory/1/2: Systemschriften (C:\Windows\Fonts, bei Win95OS die mitgelieferten Schriften in
 *    \WIN95OS\SCHRIFTEN), eigene Schriftsammlungen ueber Loader (Chromium meldet so seine Schriften an), Schriftdateien
 *    (lokal und ueber fremde Loader), Schriftflaechen, Darstellungsparameter, GDI-Bruecke (LOGFONT), Glyphenlauf-Analyse
 *    (Alphamasken), Schriftersatz (IDWriteFontFallback: erste Schrift, die das Zeichen hat).
 *  - Sammlungen, Familien, Schriften, Schriftflaechen (IDWriteFontFace/1): Metriken, Glyphen, Tabellen, Umrisse.
 * Nicht umgesetzt (melden sich auf der seriellen Konsole und geben E_NOTIMPL): Textlayout/Textformat/Textanalyse
 * (IDWriteTextLayout, Zeilenumbruch, Bidi), Farbschriften, CFF-Umrisse.
 * Familiennamen von Windows-Schriften (Segoe UI, Arial, Times New Roman, Courier New, ...) werden auf die mitgelieferten
 * Schriften gleicher Art abgebildet (Liberation ist masskompatibel zu Arial/Times/Courier). */
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <stdint.h>
#include <string.h>
#include <wchar.h>
#include <stdio.h>
#include <math.h>
#include "ttf.h"

#define DWRITE_E_NOFONT_ ((HRESULT)0x88985002L)
#define DWRITE_E_FILEFORMAT_ ((HRESULT)0x88985000L)

/* ───── kleine Werkzeuge ───── */
static void* neu(size_t n) { return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, n); }
static void weg(void* p) { if (p) HeapFree(GetProcessHeap(), 0, p); }
static void spur(const char* t) { OutputDebugStringA(t); }
static wchar_t klein(wchar_t c) { return (c >= L'A' && c <= L'Z') ? (wchar_t)(c + 32) : c; }
static int ici(const wchar_t* a, const wchar_t* b) { for (;; a++, b++) { wchar_t x = klein(*a), y = klein(*b); if (x != y) return x < y ? -1 : 1; if (!x) return 0; } }
static int geq(const GUID* a, const GUID* b) { return !memcmp(a, b, sizeof *a); }
#define G(n, a, b, c, d0, d1, d2, d3, d4, d5, d6, d7) static const GUID n = { a, b, c, { d0, d1, d2, d3, d4, d5, d6, d7 } }
G(I_Unknown, 0, 0, 0, 0xC0, 0, 0, 0, 0, 0, 0, 0x46);
G(I_Factory, 0xb859ee5a, 0xd838, 0x4b5b, 0xa2, 0xe8, 0x1a, 0xdc, 0x7d, 0x93, 0xdb, 0x48);
G(I_Factory1, 0x30572f99, 0xdac6, 0x41db, 0xa1, 0x6e, 0x04, 0x86, 0x30, 0x7e, 0x60, 0x6a);
G(I_Factory2, 0x0439fc60, 0xca44, 0x4994, 0x8d, 0xee, 0x3a, 0x9a, 0xf7, 0xb7, 0x32, 0xec);
G(I_Collection, 0xa84cee02, 0x3eea, 0x4eee, 0xa8, 0x27, 0x87, 0xc1, 0xa0, 0x2a, 0x0f, 0xcc);
G(I_Family, 0xda20d8ef, 0x812a, 0x4c43, 0x98, 0x02, 0x62, 0xec, 0x4a, 0xbd, 0x7a, 0xdd);
G(I_FontList, 0x1a0d8438, 0x1d97, 0x4ec1, 0xae, 0xf9, 0xa2, 0xfb, 0x86, 0xed, 0x6a, 0xcb);
G(I_Font, 0xacd16696, 0x8c14, 0x4f5d, 0x87, 0x7e, 0xfe, 0x3f, 0xc1, 0xd3, 0x27, 0x37);
G(I_Face, 0x5f49804d, 0x7024, 0x4d43, 0xbf, 0xa9, 0xd2, 0x59, 0x84, 0xf5, 0x38, 0x49);
G(I_Face1, 0xa71efdb4, 0x9fdb, 0x4838, 0xad, 0x90, 0xcf, 0xc3, 0xbe, 0x8c, 0x3d, 0xaf);
G(I_File, 0x739d886a, 0xcef5, 0x47dc, 0x87, 0x69, 0x1a, 0x8b, 0x41, 0xbe, 0xbb, 0xb0);
G(I_FileLoader, 0x727cad4e, 0xd6af, 0x4c9e, 0x8a, 0x08, 0xd6, 0x95, 0xb1, 0x1c, 0xaa, 0x49);
G(I_LocalLoader, 0xb2d9f3ec, 0xc9fe, 0x4a11, 0xa2, 0xec, 0xd8, 0x62, 0x08, 0xf7, 0xc0, 0xa2);
G(I_Stream, 0x6d4865fe, 0x0ab8, 0x4d91, 0x8f, 0x62, 0x5d, 0xd6, 0xbe, 0x34, 0xa3, 0xe0);
G(I_Strings, 0x08256209, 0x099a, 0x4b34, 0xb8, 0x6d, 0xc2, 0x2b, 0x11, 0x0e, 0x77, 0x71);
G(I_Analysis, 0x7d97dbf7, 0xe085, 0x42d4, 0x81, 0xe3, 0x6a, 0x88, 0x3b, 0xde, 0xd1, 0x18);
G(I_Params, 0x2f0da53a, 0x2add, 0x47cd, 0x82, 0xee, 0xd9, 0xec, 0x34, 0x68, 0x8e, 0x75);
G(I_Fallback, 0xefa008f9, 0xf7a1, 0x48bf, 0xb0, 0x5c, 0xf2, 0x24, 0x71, 0x3c, 0xc0, 0xff);
G(I_Gdi, 0x1edd9491, 0x9853, 0x4299, 0x89, 0x8f, 0x64, 0x32, 0x98, 0x3b, 0x6f, 0x3a);

/* COM-Kopf und Platzhalter fuer fehlende Methoden */
struct obj { void** vt; LONG ref; const char* name; };
static HRESULT fehlt(struct obj* o, int n) { char t[120]; snprintf(t, sizeof t, "[dwrite] %s Platz %d fehlt\n", o && o->name ? o->name : "?", n); spur(t); return E_NOTIMPL; }
#define F(n) static HRESULT WINAPI f##n(struct obj* o) { return fehlt(o, n); }
F(0) F(1) F(2) F(3) F(4) F(5) F(6) F(7) F(8) F(9) F(10) F(11) F(12) F(13) F(14) F(15) F(16) F(17) F(18) F(19) F(20) F(21) F(22) F(23)
F(24) F(25) F(26) F(27) F(28) F(29) F(30) F(31) F(32) F(33) F(34) F(35) F(36) F(37) F(38) F(39)
static void* const fehlt_tab[40] = { f0,f1,f2,f3,f4,f5,f6,f7,f8,f9,f10,f11,f12,f13,f14,f15,f16,f17,f18,f19,f20,f21,f22,f23,
    f24,f25,f26,f27,f28,f29,f30,f31,f32,f33,f34,f35,f36,f37,f38,f39 };
typedef void (*frei_fn)(struct obj*);
static ULONG WINAPI o_AddRef(struct obj* o) { return (ULONG)InterlockedIncrement(&o->ref); }
static ULONG WINAPI o_Release(struct obj* o) {
    LONG r = InterlockedDecrement(&o->ref);
    if (r == 0 && o->vt[40]) ((frei_fn)o->vt[40])(o);
    return (ULONG)(r < 0 ? 0 : r);
}
static ULONG WINAPI o_Release_statisch(struct obj* o) { (void)o; return 1; }
/* Tabelle: 0..39 Methoden, 40 Freigabe, 41..44 angenommene IIDs */
static void vt_bauen(void** vt, void* qi, void* const* m, int n, void* frei, const GUID* i1, const GUID* i2, const GUID* i3) {
    for (int i = 0; i < 40; i++) vt[i] = fehlt_tab[i];
    vt[0] = qi; vt[1] = (void*)o_AddRef; vt[2] = (void*)o_Release;
    for (int i = 0; i < n; i++) if (m[i]) vt[3 + i] = m[i];
    vt[40] = frei; vt[41] = (void*)i1; vt[42] = (void*)i2; vt[43] = (void*)i3;
}
static HRESULT WINAPI o_QI(struct obj* o, const GUID* i, void** p) {
    if (!p) return E_POINTER;
    if (geq(i, &I_Unknown) || (o->vt[41] && geq(i, o->vt[41])) || (o->vt[42] && geq(i, o->vt[42])) || (o->vt[43] && geq(i, o->vt[43]))) { *p = o; o_AddRef(o); return S_OK; }
    char t[160]; snprintf(t, sizeof t, "[dwrite] %s QI %08lX-%04X-%04X\n", o->name, (unsigned long)i->Data1, i->Data2, i->Data3); spur(t);
    *p = 0; return E_NOINTERFACE;
}
static void frei_einfach(struct obj* o) { weg(o); }

/* ───── Typen aus dwrite.h (eigene Kopie, Speicherlayout wie dort) ───── */
typedef struct { UINT16 upem, asc, desc; INT16 gap; UINT16 cap, xh; INT16 ulpos; UINT16 uldicke; INT16 stpos; UINT16 stdicke; } DW_FM;
typedef struct { DW_FM m; INT16 bl, bt, br, bb, subx, suby, subsx, subsy, supx, supy, supsx, supsy; BOOL typo; } DW_FM1;
typedef struct { INT32 lsb; UINT32 adv; INT32 rsb, tsb; UINT32 advh; INT32 bsb, vory; } DW_GM;
typedef struct { FLOAT adv, asc; } DW_GO;
typedef struct { FLOAT m11, m12, m21, m22, dx, dy; } DW_MAT;
typedef struct { void* face; FLOAT em; UINT32 n; const UINT16* idx; const FLOAT* adv; const DW_GO* off; BOOL seitlich; UINT32 bidi; } DW_RUN;
typedef struct { FLOAT x, y; } P2F;
typedef struct { P2F p1, p2, p3; } BEZ;

/* ───── Schriftdateien (im Speicher) und Schriften ───── */
struct datei { wchar_t pfad[MAX_PATH]; uint8_t* d; uint32_t n; LONG ref; void* key; UINT32 keyn; void* fremd_loader; };
struct schrift {    /* eine Schrift (Flaeche) einer Datei */
    struct datei* dt; int index; struct ttf t;
    wchar_t familie[80], stil[80], voll[160], ps[80];
    int gewicht, breite, kursiv;   /* DWRITE_FONT_STYLE: 0 normal, 1 schraeg, 2 kursiv */
};
struct sammlung { struct obj o; struct schrift** s; int n, cap; wchar_t (*fam)[80]; int nfam; };

static struct datei* datei_laden_pfad(const wchar_t* pfad) {
    HANDLE h = CreateFileW(pfad, GENERIC_READ, FILE_SHARE_READ, 0, OPEN_EXISTING, 0, 0);
    if (h == INVALID_HANDLE_VALUE) return 0;
    DWORD gr = GetFileSize(h, 0);
    struct datei* d = neu(sizeof *d);
    if (!d || gr == INVALID_FILE_SIZE || gr > (64u << 20)) { CloseHandle(h); weg(d); return 0; }
    d->d = HeapAlloc(GetProcessHeap(), 0, gr ? gr : 1); DWORD r = 0;
    if (!d->d || !ReadFile(h, d->d, gr, &r, 0) || r != gr) { CloseHandle(h); weg(d->d); weg(d); return 0; }
    CloseHandle(h);
    d->n = gr; d->ref = 1; wcsncpy(d->pfad, pfad, MAX_PATH - 1);
    return d;
}
static void schrift_namen(struct schrift* s) {
    struct ttf* t = &s->t;
    if (!ttf_name(t, 16, s->familie, 80)) ttf_name(t, 1, s->familie, 80);
    if (!ttf_name(t, 17, s->stil, 80)) ttf_name(t, 2, s->stil, 80);
    if (!ttf_name(t, 4, s->voll, 160)) swprintf(s->voll, 160, L"%ls %ls", s->familie, s->stil);
    ttf_name(t, 6, s->ps, 80);
    s->gewicht = t->gewicht ? t->gewicht : 400; s->breite = t->breite ? t->breite : 5;
    s->kursiv = (t->fs_sel & 1) ? 2 : (t->fs_sel & 0x200) ? 1 : (t->mac_stil & 2) ? 2 : 0;
    if (!s->familie[0]) wcscpy(s->familie, L"Unbekannt");
}
static void sammlung_datei(struct sammlung* c, struct datei* d) {
    int n = ttf_anzahl(d->d, d->n);
    for (int i = 0; i < n; i++) {
        struct schrift* s = neu(sizeof *s); if (!s) return;
        if (!ttf_laden(&s->t, d->d, d->n, i)) { weg(s); continue; }
        s->dt = d; InterlockedIncrement(&d->ref); s->index = i; schrift_namen(s);
        if (c->n >= c->cap) {
            int nc = c->cap ? c->cap * 2 : 32; struct schrift** ns = neu(sizeof *ns * (size_t)nc); if (!ns) { weg(s); return; }
            if (c->s) { memcpy(ns, c->s, sizeof *ns * (size_t)c->n); weg(c->s); }
            c->s = ns; c->cap = nc;
        }
        c->s[c->n++] = s;
    }
}
static void sammlung_familien(struct sammlung* c) {
    weg(c->fam); c->fam = neu(sizeof *c->fam * (size_t)(c->n + 1)); c->nfam = 0;
    if (!c->fam) return;
    for (int i = 0; i < c->n; i++) {
        int f = -1; for (int k = 0; k < c->nfam; k++) if (!ici(c->fam[k], c->s[i]->familie)) f = k;
        if (f < 0) wcscpy(c->fam[c->nfam++], c->s[i]->familie);
    }
}
static void sammlung_ordner(struct sammlung* c, const wchar_t* ordner) {
    wchar_t m[MAX_PATH]; swprintf(m, MAX_PATH, L"%ls\\*", ordner);
    WIN32_FIND_DATAW fd; HANDLE f = FindFirstFileW(m, &fd);
    if (f == INVALID_HANDLE_VALUE) return;
    do {
        size_t l = wcslen(fd.cFileName); if (l < 5) continue;
        const wchar_t* e = fd.cFileName + l - 4;
        if (ici(e, L".ttf") && ici(e, L".ttc") && ici(e, L".otf")) continue;
        wchar_t p[MAX_PATH]; swprintf(p, MAX_PATH, L"%ls\\%ls", ordner, fd.cFileName);
        struct datei* d = datei_laden_pfad(p); if (d) { sammlung_datei(c, d); if (InterlockedDecrement(&d->ref) == 0) { weg(d->d); weg(d); } }
    } while (FindNextFileW(f, &fd));
    FindClose(f);
}

/* Windows-Familiennamen -> mitgelieferte Familie */
static const wchar_t* const alias_tab[][2] = {
    { L"Segoe UI", L"Liberation Sans" }, { L"Arial", L"Liberation Sans" }, { L"Helvetica", L"Liberation Sans" }, { L"Tahoma", L"Liberation Sans" },
    { L"Verdana", L"DejaVu Sans" }, { L"Calibri", L"Liberation Sans" }, { L"Microsoft Sans Serif", L"Liberation Sans" }, { L"MS Shell Dlg", L"Liberation Sans" },
    { L"MS Shell Dlg 2", L"Liberation Sans" }, { L"Segoe UI Variable", L"Liberation Sans" }, { L"Segoe UI Variable Text", L"Liberation Sans" },
    { L"system-ui", L"Liberation Sans" }, { L"sans-serif", L"Liberation Sans" }, { L"sans", L"Liberation Sans" }, { L"Inter", L"Liberation Sans" },
    { L"Times New Roman", L"Liberation Serif" }, { L"Times", L"Liberation Serif" }, { L"Georgia", L"Liberation Serif" }, { L"Cambria", L"Liberation Serif" },
    { L"serif", L"Liberation Serif" },
    { L"Courier New", L"Liberation Mono" }, { L"Courier", L"Liberation Mono" }, { L"Consolas", L"Liberation Mono" }, { L"Cascadia Mono", L"Liberation Mono" },
    { L"Cascadia Code", L"Liberation Mono" }, { L"Lucida Console", L"Liberation Mono" }, { L"monospace", L"Liberation Mono" },
    { L"Segoe UI Symbol", L"DejaVu Sans" }, { L"Segoe UI Emoji", L"DejaVu Sans" }, { L"Arial Unicode MS", L"DejaVu Sans" }, { 0, 0 } };
static int familie_index(struct sammlung* c, const wchar_t* name) {
    for (int k = 0; k < c->nfam; k++) if (!ici(c->fam[k], name)) return k;
    for (int a = 0; alias_tab[a][0]; a++) if (!ici(alias_tab[a][0], name)) for (int k = 0; k < c->nfam; k++) if (!ici(c->fam[k], alias_tab[a][1])) return k;
    return -1;
}

static struct sammlung* g_system;
static struct sammlung* system_sammlung(void);

/* ───── LocalizedStrings (ein Eintrag "en-us") ───── */
struct lstr { struct obj o; wchar_t s[160]; };
static void* lstr_vt[44];
static UINT32 WINAPI ls_Count(struct lstr* l) { (void)l; return 1; }
static HRESULT WINAPI ls_Find(struct lstr* l, const wchar_t* loc, UINT32* i, BOOL* ex) { (void)l; (void)loc; if (i) *i = 0; if (ex) *ex = TRUE; return S_OK; }
static HRESULT WINAPI ls_LocLen(struct lstr* l, UINT32 i, UINT32* n) { (void)l; if (i) return E_INVALIDARG; *n = 5; return S_OK; }
static HRESULT WINAPI ls_Loc(struct lstr* l, UINT32 i, wchar_t* b, UINT32 n) { (void)l; if (i || n < 6) return E_INVALIDARG; wcscpy(b, L"en-us"); return S_OK; }
static HRESULT WINAPI ls_Len(struct lstr* l, UINT32 i, UINT32* n) { if (i) return E_INVALIDARG; *n = (UINT32)wcslen(l->s); return S_OK; }
static HRESULT WINAPI ls_Str(struct lstr* l, UINT32 i, wchar_t* b, UINT32 n) { if (i || n <= wcslen(l->s)) return E_NOT_SUFFICIENT_BUFFER; wcscpy(b, l->s); return S_OK; }
static struct lstr* lstr_neu(const wchar_t* s) {
    if (!lstr_vt[0]) { void* m[] = { ls_Count, ls_Find, ls_LocLen, ls_Loc, ls_Len, ls_Str }; vt_bauen(lstr_vt, o_QI, m, 6, frei_einfach, &I_Strings, 0, 0); }
    struct lstr* l = neu(sizeof *l); if (!l) return 0;
    l->o.vt = lstr_vt; l->o.ref = 1; l->o.name = "LocalizedStrings"; wcsncpy(l->s, s, 159); return l;
}

/* ───── Schriftdatei-Objekte, Loader, Stream ───── */
struct dfile { struct obj o; struct datei* dt; };
struct dstream { struct obj o; struct datei* dt; };
static void* dfile_vt[44]; static void* loader_vt[44]; static void* stream_vt[44];
static struct obj g_loader;
static void datei_los(struct datei* d) { if (d && InterlockedDecrement(&d->ref) == 0) { weg(d->d); weg(d->key); weg(d); } }
static void dfile_frei(struct obj* o) { datei_los(((struct dfile*)o)->dt); weg(o); }
static HRESULT WINAPI df_Key(struct dfile* f, const void** key, UINT32* n) {
    if (f->dt->key) { *key = f->dt->key; *n = f->dt->keyn; } else { *key = f->dt->pfad; *n = (UINT32)(wcslen(f->dt->pfad) + 1) * 2; }
    return S_OK;
}
static HRESULT WINAPI df_Loader(struct dfile* f, void** l) {
    if (f->dt->fremd_loader) { *l = f->dt->fremd_loader; ((IUnknown*)*l)->lpVtbl->AddRef((IUnknown*)*l); return S_OK; }
    *l = &g_loader; return S_OK;
}
static HRESULT WINAPI df_Analyze(struct dfile* f, BOOL* ok, int* ftyp, int* ftyp2, UINT32* n) {
    int k = ttf_anzahl(f->dt->d, f->dt->n);
    struct ttf t; int gut = k > 0 && ttf_laden(&t, f->dt->d, f->dt->n, 0);
    if (ok) *ok = gut; if (ftyp) *ftyp = k > 1 ? 4 /* TRUETYPE_COLLECTION */ : 3 /* TRUETYPE */; if (ftyp2) *ftyp2 = k > 1 ? 2 : 1; if (n) *n = (UINT32)(k > 0 ? k : 0);
    return S_OK;
}
static struct dfile* dfile_neu(struct datei* d) {
    if (!dfile_vt[0]) { void* m[] = { df_Key, df_Loader, df_Analyze }; vt_bauen(dfile_vt, o_QI, m, 3, dfile_frei, &I_File, 0, 0); }
    struct dfile* f = neu(sizeof *f); if (!f) return 0;
    f->o.vt = dfile_vt; f->o.ref = 1; f->o.name = "FontFile"; f->dt = d; InterlockedIncrement(&d->ref); return f;
}
static void stream_frei(struct obj* o) { datei_los(((struct dstream*)o)->dt); weg(o); }
static HRESULT WINAPI st_Read(struct dstream* s, const void** frag, UINT64 off, UINT64 n, void** ctx) {
    if (off > s->dt->n || n > s->dt->n - off) { *frag = 0; return E_FAIL; }
    *frag = s->dt->d + off; if (ctx) *ctx = 0; return S_OK;
}
static void WINAPI st_ReleaseFrag(struct dstream* s, void* c) { (void)s; (void)c; }
static HRESULT WINAPI st_Size(struct dstream* s, UINT64* n) { *n = s->dt->n; return S_OK; }
static HRESULT WINAPI st_Time(struct dstream* s, UINT64* t) { (void)s; *t = 0; return S_OK; }
/* Loader fuer eigene Dateien (Schluessel = Pfad, UTF-16 mit Null) */
static HRESULT WINAPI ld_Stream(struct obj* o, const void* key, UINT32 n, void** out) {
    (void)o; (void)n;
    struct datei* d = datei_laden_pfad((const wchar_t*)key); if (!d) return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
    if (!stream_vt[0]) { void* m[] = { st_Read, st_ReleaseFrag, st_Size, st_Time }; vt_bauen(stream_vt, o_QI, m, 4, stream_frei, &I_Stream, 0, 0); }
    struct dstream* s = neu(sizeof *s); if (!s) { datei_los(d); return E_OUTOFMEMORY; }
    s->o.vt = stream_vt; s->o.ref = 1; s->o.name = "FontFileStream"; s->dt = d; *out = s; return S_OK;
}
static HRESULT WINAPI ld_PathLen(struct obj* o, const void* key, UINT32 n, UINT32* l) { (void)o; (void)n; *l = (UINT32)wcslen((const wchar_t*)key); return S_OK; }
static HRESULT WINAPI ld_Path(struct obj* o, const void* key, UINT32 n, wchar_t* b, UINT32 l) { (void)o; (void)n; if (l <= wcslen((const wchar_t*)key)) return E_NOT_SUFFICIENT_BUFFER; wcscpy(b, (const wchar_t*)key); return S_OK; }
static HRESULT WINAPI ld_Time(struct obj* o, const void* key, UINT32 n, FILETIME* t) { (void)o; (void)key; (void)n; memset(t, 0, sizeof *t); return S_OK; }
static void loader_init(void) {
    if (loader_vt[0]) return;
    void* m[] = { ld_Stream, ld_PathLen, ld_Path, ld_Time }; vt_bauen(loader_vt, o_QI, m, 4, 0, &I_FileLoader, &I_LocalLoader, 0);
    loader_vt[2] = (void*)o_Release_statisch;
    g_loader.vt = loader_vt; g_loader.ref = 1; g_loader.name = "LocalFontFileLoader";
}
/* Daten einer fremden Schriftdatei (Chromium: eigener Loader) ueber deren Stream holen */
static struct datei* datei_von_file(void* file) {
    void** vt = *(void***)file;
    if (vt == dfile_vt) { struct datei* d = ((struct dfile*)file)->dt; InterlockedIncrement(&d->ref); return d; }
    typedef HRESULT (WINAPI* key_fn)(void*, const void**, UINT32*); typedef HRESULT (WINAPI* ldr_fn)(void*, void**);
    const void* key = 0; UINT32 kn = 0; void* ldr = 0;
    if (FAILED(((key_fn)vt[3])(file, &key, &kn)) || FAILED(((ldr_fn)vt[4])(file, &ldr)) || !ldr) return 0;
    void** lvt = *(void***)ldr; void* st = 0; struct datei* d = 0;
    typedef HRESULT (WINAPI* cs_fn)(void*, const void*, UINT32, void**);
    if (SUCCEEDED(((cs_fn)lvt[3])(ldr, key, kn, &st)) && st) {
        void** svt = *(void***)st; UINT64 gr = 0;
        typedef HRESULT (WINAPI* sz_fn)(void*, UINT64*); typedef HRESULT (WINAPI* rd_fn)(void*, const void**, UINT64, UINT64, void**); typedef void (WINAPI* rf_fn)(void*, void*);
        if (SUCCEEDED(((sz_fn)svt[5])(st, &gr)) && gr && gr < (64u << 20)) {
            const void* frag = 0; void* ctx = 0;
            if (SUCCEEDED(((rd_fn)svt[3])(st, &frag, 0, gr, &ctx)) && frag) {
                d = neu(sizeof *d);
                if (d) { d->d = HeapAlloc(GetProcessHeap(), 0, (size_t)gr); if (d->d) { memcpy(d->d, frag, (size_t)gr); d->n = (uint32_t)gr; d->ref = 1; } else { weg(d); d = 0; } }
                ((rf_fn)svt[4])(st, ctx);
            }
        }
        ((IUnknown*)st)->lpVtbl->Release((IUnknown*)st);
    }
    if (d) {   /* Schluessel und Loader merken (GetReferenceKey/GetLoader der neuen Datei liefern dieselben) */
        d->key = HeapAlloc(GetProcessHeap(), 0, kn ? kn : 1); if (d->key) { memcpy(d->key, key, kn); d->keyn = kn; }
        d->fremd_loader = ldr; ((IUnknown*)ldr)->lpVtbl->AddRef((IUnknown*)ldr);
        swprintf(d->pfad, MAX_PATH, L"(Loader)");
    }
    ((IUnknown*)ldr)->lpVtbl->Release((IUnknown*)ldr);
    return d;
}

/* ───── FontFace / FontFace1 ───── */
struct face { struct obj o; struct schrift* s; int sim; struct schrift eigen; };
static void* face_vt[44];
static void face_frei(struct obj* o) { struct face* f = (struct face*)o; if (f->s == &f->eigen) datei_los(f->eigen.dt); weg(o); }
static int WINAPI fc_Type(struct face* f) { return ttf_anzahl(f->s->dt->d, f->s->dt->n) > 1 ? 2 : 1; }   /* TRUETYPE_COLLECTION / TRUETYPE */
static HRESULT WINAPI fc_Files(struct face* f, UINT32* n, void** files) {
    if (!files) { *n = 1; return S_OK; }
    if (*n < 1) return E_INVALIDARG;
    files[0] = dfile_neu(f->s->dt); *n = 1; return files[0] ? S_OK : E_OUTOFMEMORY;
}
static UINT32 WINAPI fc_Index(struct face* f) { return (UINT32)f->s->index; }
static int WINAPI fc_Sim(struct face* f) { return f->sim; }
static BOOL WINAPI fc_Symbol(struct face* f) { return f->s->t.symbol; }
static void metriken(const struct ttf* t, DW_FM* m) {
    m->upem = (UINT16)t->upem; m->asc = (UINT16)t->win_asc; m->desc = (UINT16)t->win_desc;
    m->gap = (INT16)(t->asc + t->desc + t->gap - t->win_asc - t->win_desc); if (m->gap < 0) m->gap = 0;
    m->cap = (UINT16)t->cap_hoehe; m->xh = (UINT16)t->x_hoehe; m->ulpos = (INT16)t->ul_pos; m->uldicke = (UINT16)t->ul_dicke;
    m->stpos = (INT16)t->strike_pos; m->stdicke = (UINT16)t->strike_size;
}
static void WINAPI fc_Metrics(struct face* f, DW_FM* m) { metriken(&f->s->t, m); }
static UINT16 WINAPI fc_GlyphCount(struct face* f) { return (UINT16)f->s->t.nglyph; }
static void glyph_metrik(const struct ttf* t, int g, DW_GM* m) {
    int lsb, x0, y0, x1, y1; int adv = ttf_vorschub(t, g, &lsb);
    if (!ttf_box(t, g, &x0, &y0, &x1, &y1)) { x0 = x1 = y0 = y1 = 0; }
    m->adv = (UINT32)adv; m->lsb = x0; m->rsb = adv - x1;
    m->vory = t->win_asc; m->advh = (UINT32)(t->win_asc + t->win_desc); m->tsb = t->win_asc - y1; m->bsb = (INT32)m->advh - (t->win_asc - y0);
}
static HRESULT WINAPI fc_DesignGM(struct face* f, const UINT16* idx, UINT32 n, DW_GM* m, BOOL seitlich) {
    (void)seitlich; for (UINT32 i = 0; i < n; i++) glyph_metrik(&f->s->t, idx[i], &m[i]); return S_OK;
}
static HRESULT WINAPI fc_Indices(struct face* f, const UINT32* cp, UINT32 n, UINT16* g) { for (UINT32 i = 0; i < n; i++) g[i] = (UINT16)ttf_glyphe(&f->s->t, cp[i]); return S_OK; }
static HRESULT WINAPI fc_Table(struct face* f, UINT32 tag, const void** data, UINT32* size, void** ctx, BOOL* ex) {
    uint32_t be = ((tag & 0xFF) << 24) | ((tag >> 8 & 0xFF) << 16) | ((tag >> 16 & 0xFF) << 8) | (tag >> 24);   /* DWRITE_MAKE_OPENTYPE_TAG ist umgekehrt */
    uint32_t o, l; *ctx = 0;
    if (ttf_tabelle(&f->s->t, be, &o, &l)) { *data = f->s->t.d + o; *size = l; *ex = TRUE; }
    else { *data = 0; *size = 0; *ex = FALSE; }
    return S_OK;
}
static void WINAPI fc_RelTable(struct face* f, void* c) { (void)f; (void)c; }
/* Umriss: y nach unten, in Einheiten von em */
struct umr { void* sink; void** svt; float sk, ox, oy, lx, ly; int offen; };
static void u_anfang(void* u, float x, float y) {
    struct umr* r = u; P2F p = { r->ox + x * r->sk, r->oy - y * r->sk };
    typedef void (WINAPI* bf)(void*, P2F, int); ((bf)r->svt[5])(r->sink, p, 0 /* FILLED */);
    r->lx = p.x; r->ly = p.y; r->offen = 1;
}
static void u_linie(void* u, float x, float y) { struct umr* r = u; P2F p = { r->ox + x * r->sk, r->oy - y * r->sk }; typedef void (WINAPI* al)(void*, const P2F*, UINT); ((al)r->svt[6])(r->sink, &p, 1); r->lx = p.x; r->ly = p.y; }
static void u_kurve(void* u, float cx, float cy, float x, float y) {
    struct umr* r = u; float qx = r->ox + cx * r->sk, qy = r->oy - cy * r->sk, px = r->ox + x * r->sk, py = r->oy - y * r->sk;
    BEZ b = { { r->lx + 2.0f / 3 * (qx - r->lx), r->ly + 2.0f / 3 * (qy - r->ly) }, { px + 2.0f / 3 * (qx - px), py + 2.0f / 3 * (qy - py) }, { px, py } };
    typedef void (WINAPI* ab)(void*, const BEZ*, UINT); ((ab)r->svt[7])(r->sink, &b, 1); r->lx = px; r->ly = py;
}
static void u_schluss(void* u) { struct umr* r = u; typedef void (WINAPI* ef)(void*, int); ((ef)r->svt[8])(r->sink, 1 /* CLOSED */); r->offen = 0; }
static HRESULT WINAPI fc_Outline(struct face* f, FLOAT em, const UINT16* idx, const FLOAT* adv, const DW_GO* off, UINT32 n, BOOL seitlich, BOOL rtl, void* sink) {
    (void)seitlich;
    if (!sink) return E_INVALIDARG;
    struct umr r; memset(&r, 0, sizeof r); r.sink = sink; r.svt = *(void***)sink; r.sk = em / (float)f->s->t.upem;
    struct ttf_pfad cb = { u_anfang, u_linie, u_kurve, u_schluss };
    float x = 0;
    for (UINT32 i = 0; i < n; i++) {
        float a = adv ? adv[i] : (float)ttf_vorschub(&f->s->t, idx[i], 0) * r.sk;
        if (rtl) x -= a;
        r.ox = x + (off ? (rtl ? -off[i].adv : off[i].adv) : 0); r.oy = off ? -off[i].asc : 0;
        ttf_umriss(&f->s->t, idx[i], &cb, &r);
        if (!rtl) x += a;
    }
    return S_OK;
}
static HRESULT WINAPI fc_RecMode(struct face* f, FLOAT em, FLOAT ppd, int mm, void* params, int* mode) { (void)f; (void)em; (void)ppd; (void)mm; (void)params; *mode = 5 /* NATURAL_SYMMETRIC */; return S_OK; }
static HRESULT WINAPI fc_GdiMetrics(struct face* f, FLOAT em, FLOAT ppd, const DW_MAT* t, DW_FM* m) { (void)em; (void)ppd; (void)t; metriken(&f->s->t, m); return S_OK; }
static HRESULT WINAPI fc_GdiGM(struct face* f, FLOAT em, FLOAT ppd, const DW_MAT* t, BOOL nat, const UINT16* idx, UINT32 n, DW_GM* m, BOOL seitlich) {
    (void)em; (void)ppd; (void)t; (void)nat; (void)seitlich; for (UINT32 i = 0; i < n; i++) glyph_metrik(&f->s->t, idx[i], &m[i]); return S_OK;
}
/* IDWriteFontFace1 */
static void WINAPI fc_Metrics1(struct face* f, DW_FM1* m) {
    memset(m, 0, sizeof *m); metriken(&f->s->t, &m->m); const struct ttf* t = &f->s->t;
    m->bl = (INT16)t->xmin; m->bt = (INT16)t->ymax; m->br = (INT16)t->xmax; m->bb = (INT16)t->ymin;
    m->subsx = m->subsy = m->supsx = m->supsy = (INT16)(t->upem * 2 / 3); m->suby = (INT16)(t->upem / 7); m->supy = (INT16)(t->upem / 3);
    m->typo = (t->fs_sel & 0x80) != 0;
}
static HRESULT WINAPI fc_GdiMetrics1(struct face* f, FLOAT em, FLOAT ppd, const DW_MAT* t, DW_FM1* m) { (void)em; (void)ppd; (void)t; fc_Metrics1(f, m); return S_OK; }
static void WINAPI fc_Caret(struct face* f, INT16* c) { (void)f; c[0] = 1; c[1] = 0; c[2] = 0; }
static HRESULT WINAPI fc_Ranges(struct face* f, UINT32 max, void* r, UINT32* n) {
    (void)f; *n = 1; if (max < 1) return E_NOT_SUFFICIENT_BUFFER;
    UINT32* p = r; p[0] = 0; p[1] = 0x10FFFF; return S_OK;   /* grob: alles (HasCharacter prueft genau) */
}
static BOOL WINAPI fc_Mono(struct face* f) { wchar_t n[80]; ttf_name(&f->s->t, 1, n, 80); return wcsstr(n, L"Mono") != 0; }
static HRESULT WINAPI fc_Advances(struct face* f, UINT32 n, const UINT16* idx, INT32* a, BOOL seitlich) { (void)seitlich; for (UINT32 i = 0; i < n; i++) a[i] = ttf_vorschub(&f->s->t, idx[i], 0); return S_OK; }
static HRESULT WINAPI fc_GdiAdvances(struct face* f, FLOAT em, FLOAT ppd, const DW_MAT* t, BOOL nat, BOOL seitlich, UINT32 n, const UINT16* idx, INT32* a) { (void)em; (void)ppd; (void)t; (void)nat; return fc_Advances(f, n, idx, a, seitlich); }
static HRESULT WINAPI fc_Kern(struct face* f, UINT32 n, const UINT16* idx, INT32* a) { (void)f; (void)idx; for (UINT32 i = 0; i < n; i++) a[i] = 0; return S_OK; }
static BOOL WINAPI fc_HasKern(struct face* f) { (void)f; return FALSE; }
static HRESULT WINAPI fc_RecMode1(struct face* f, FLOAT em, FLOAT dx, FLOAT dy, const DW_MAT* t, BOOL seitlich, int ol, int mm, int* mode) { (void)f; (void)em; (void)dx; (void)dy; (void)t; (void)seitlich; (void)ol; (void)mm; *mode = 5; return S_OK; }
static HRESULT WINAPI fc_VertVar(struct face* f, UINT32 n, const UINT16* g, UINT16* v) { (void)f; memcpy(v, g, n * 2); return S_OK; }
static BOOL WINAPI fc_HasVert(struct face* f) { (void)f; return FALSE; }
static struct face* face_neu(struct schrift* s, int sim) {
    if (!face_vt[0]) {
        void* m[] = { fc_Type, fc_Files, fc_Index, fc_Sim, fc_Symbol, fc_Metrics, fc_GlyphCount, fc_DesignGM, fc_Indices, fc_Table, fc_RelTable,
                      fc_Outline, fc_RecMode, fc_GdiMetrics, fc_GdiGM,
                      fc_Metrics1, fc_GdiMetrics1, fc_Caret, fc_Ranges, fc_Mono, fc_Advances, fc_GdiAdvances, fc_Kern, fc_HasKern, fc_RecMode1, fc_VertVar, fc_HasVert };
        vt_bauen(face_vt, o_QI, m, (int)(sizeof m / sizeof m[0]), face_frei, &I_Face, &I_Face1, 0);
    }
    struct face* f = neu(sizeof *f); if (!f) return 0;
    f->o.vt = face_vt; f->o.ref = 1; f->o.name = "FontFace"; f->s = s; f->sim = sim; return f;
}

/* ───── Font, Familie, Liste, Sammlung ───── */
struct font { struct obj o; struct sammlung* c; struct schrift* s; int sim; };
struct familie { struct obj o; struct sammlung* c; int fam; int idx[64]; int n; };
static void* font_vt[44]; static void* fam_vt[44]; static void* coll_vt[44];
static struct familie* familie_neu(struct sammlung* c, int fam);
static void font_frei(struct obj* o) { struct font* f = (struct font*)o; o_Release(&f->c->o); weg(o); }
static HRESULT WINAPI ft_Family(struct font* f, void** r) {
    int k = -1; for (int i = 0; i < f->c->nfam; i++) if (!ici(f->c->fam[i], f->s->familie)) k = i;
    *r = k < 0 ? 0 : familie_neu(f->c, k); return *r ? S_OK : E_FAIL;
}
static int WINAPI ft_Weight(struct font* f) { return f->s->gewicht; }
static int WINAPI ft_Stretch(struct font* f) { return f->s->breite; }
static int WINAPI ft_Style(struct font* f) { return (f->sim & 2) ? 1 : f->s->kursiv; }
static BOOL WINAPI ft_Symbol(struct font* f) { return f->s->t.symbol; }
static HRESULT WINAPI ft_FaceNames(struct font* f, void** r) { *r = lstr_neu(f->s->stil[0] ? f->s->stil : L"Regular"); return *r ? S_OK : E_OUTOFMEMORY; }
static HRESULT WINAPI ft_Info(struct font* f, int id, void** r, BOOL* ex) {
    static const int nid[19] = { -1, 0, 5, 7, 8, 9, 12, 10, 11, 13, 14, 1, 2, 16, 17, 19, 4, 6, 20 };
    wchar_t t[160]; *r = 0; *ex = FALSE;
    if (id <= 0 || id > 18) return S_OK;
    int ok = ttf_name(&f->s->t, nid[id], t, 160);
    if (!ok && id == 13) { wcscpy(t, f->s->familie); ok = 1; }
    if (!ok && id == 14) { wcscpy(t, f->s->stil); ok = 1; }
    if (!ok) return S_OK;
    *r = lstr_neu(t); *ex = *r != 0; return S_OK;
}
static int WINAPI ft_Sim(struct font* f) { return f->sim; }
static void WINAPI ft_Metrics(struct font* f, DW_FM* m) { metriken(&f->s->t, m); }
static HRESULT WINAPI ft_Has(struct font* f, UINT32 c, BOOL* ex) { *ex = ttf_glyphe(&f->s->t, c) != 0; return S_OK; }
static HRESULT WINAPI ft_Face(struct font* f, void** r) { *r = face_neu(f->s, f->sim); return *r ? S_OK : E_OUTOFMEMORY; }
static struct font* font_neu(struct sammlung* c, struct schrift* s, int sim) {
    if (!font_vt[0]) { void* m[] = { ft_Family, ft_Weight, ft_Stretch, ft_Style, ft_Symbol, ft_FaceNames, ft_Info, ft_Sim, ft_Metrics, ft_Has, ft_Face };
        vt_bauen(font_vt, o_QI, m, 11, font_frei, &I_Font, 0, 0); }
    struct font* f = neu(sizeof *f); if (!f) return 0;
    f->o.vt = font_vt; f->o.ref = 1; f->o.name = "Font"; f->c = c; o_AddRef(&c->o); f->s = s; f->sim = sim; return f;
}
static void fam_frei(struct obj* o) { struct familie* f = (struct familie*)o; o_Release(&f->c->o); weg(o); }
static HRESULT WINAPI fa_Coll(struct familie* f, void** r) { *r = f->c; o_AddRef(&f->c->o); return S_OK; }
static UINT32 WINAPI fa_Count(struct familie* f) { return (UINT32)f->n; }
static HRESULT WINAPI fa_Font(struct familie* f, UINT32 i, void** r) { if (i >= (UINT32)f->n) return E_INVALIDARG; *r = font_neu(f->c, f->c->s[f->idx[i]], 0); return *r ? S_OK : E_OUTOFMEMORY; }
static HRESULT WINAPI fa_Names(struct familie* f, void** r) { *r = lstr_neu(f->c->fam[f->fam]); return *r ? S_OK : E_OUTOFMEMORY; }
static int abstand(struct schrift* s, int w, int st, int sty) {
    int d = abs(s->gewicht - w) + abs(s->breite - st) * 100;
    int sk = s->kursiv ? 1 : 0, wk = sty ? 1 : 0; if (sk != wk) d += 10000;
    return d;
}
static HRESULT WINAPI fa_First(struct familie* f, int w, int st, int sty, void** r) {
    int best = -1, bd = 0x7FFFFFFF;
    for (int i = 0; i < f->n; i++) { int d = abstand(f->c->s[f->idx[i]], w, st, sty); if (d < bd) { bd = d; best = i; } }
    if (best < 0) { *r = 0; return DWRITE_E_NOFONT_; }
    struct schrift* s = f->c->s[f->idx[best]];
    int sim = 0; if (sty && !s->kursiv) sim |= 2; if (w >= 600 && s->gewicht < 600) sim |= 1;
    *r = font_neu(f->c, s, sim); return *r ? S_OK : E_OUTOFMEMORY;
}
static HRESULT WINAPI fa_Matching(struct familie* f, int w, int st, int sty, void** r) {
    /* Liste = die Familie selbst, nach Abstand sortiert (IDWriteFontList hat dieselben ersten Plaetze) */
    struct familie* l = familie_neu(f->c, f->fam); if (!l) return E_OUTOFMEMORY;
    for (int i = 1; i < l->n; i++) for (int k = i; k > 0 && abstand(l->c->s[l->idx[k]], w, st, sty) < abstand(l->c->s[l->idx[k - 1]], w, st, sty); k--) { int t = l->idx[k]; l->idx[k] = l->idx[k - 1]; l->idx[k - 1] = t; }
    *r = l; return S_OK;
}
static struct familie* familie_neu(struct sammlung* c, int fam) {
    if (!fam_vt[0]) { void* m[] = { fa_Coll, fa_Count, fa_Font, fa_Names, fa_First, fa_Matching }; vt_bauen(fam_vt, o_QI, m, 6, fam_frei, &I_Family, &I_FontList, 0); }
    struct familie* f = neu(sizeof *f); if (!f) return 0;
    f->o.vt = fam_vt; f->o.ref = 1; f->o.name = "FontFamily"; f->c = c; o_AddRef(&c->o); f->fam = fam;
    for (int i = 0; i < c->n && f->n < 64; i++) if (!ici(c->s[i]->familie, c->fam[fam])) f->idx[f->n++] = i;
    return f;
}
static UINT32 WINAPI co_Count(struct sammlung* c) { return (UINT32)c->nfam; }
static HRESULT WINAPI co_Family(struct sammlung* c, UINT32 i, void** r) { if (i >= (UINT32)c->nfam) return E_INVALIDARG; *r = familie_neu(c, (int)i); return *r ? S_OK : E_OUTOFMEMORY; }
static HRESULT WINAPI co_Find(struct sammlung* c, const wchar_t* name, UINT32* i, BOOL* ex) {
    int k = familie_index(c, name); *i = k < 0 ? 0xFFFFFFFFu : (UINT32)k; *ex = k >= 0;
    if (k < 0) { char t[200]; snprintf(t, sizeof t, "[dwrite] Familie fehlt: %ls\n", name); spur(t); }
    return S_OK;
}
static HRESULT WINAPI co_FromFace(struct sammlung* c, void* face, void** r) {
    *r = 0;
    if (*(void***)face != face_vt) return DWRITE_E_NOFONT_;
    struct face* f = face;
    for (int i = 0; i < c->n; i++) if (c->s[i]->dt->n == f->s->dt->n && c->s[i]->index == f->s->index && !memcmp(c->s[i]->dt->d, f->s->dt->d, 64)) { *r = font_neu(c, c->s[i], f->sim); return S_OK; }
    return DWRITE_E_NOFONT_;
}
static void coll_frei(struct obj* o) {
    struct sammlung* c = (struct sammlung*)o;
    for (int i = 0; i < c->n; i++) { datei_los(c->s[i]->dt); weg(c->s[i]); }
    weg(c->s); weg(c->fam); weg(c);
}
static struct sammlung* sammlung_neu(void) {
    if (!coll_vt[0]) { void* m[] = { co_Count, co_Family, co_Find, co_FromFace }; vt_bauen(coll_vt, o_QI, m, 4, coll_frei, &I_Collection, 0, 0); }
    struct sammlung* c = neu(sizeof *c); if (!c) return 0;
    c->o.vt = coll_vt; c->o.ref = 1; c->o.name = "FontCollection"; return c;
}
static struct sammlung* system_sammlung(void) {
    if (g_system) return g_system;
    struct sammlung* c = sammlung_neu(); if (!c) return 0;
    wchar_t w[MAX_PATH], p[MAX_PATH];
    if (GetWindowsDirectoryW(w, MAX_PATH)) { swprintf(p, MAX_PATH, L"%ls\\Fonts", w); sammlung_ordner(c, p); }
    if (!c->n) sammlung_ordner(c, L"Z:\\WIN95OS\\SCHRIFTEN");
    sammlung_familien(c);
    { char t[120]; snprintf(t, sizeof t, "[dwrite] Systemschriften: %d Schriften, %d Familien\n", c->n, c->nfam); spur(t); }
    c->o.ref = 1 << 30;   /* lebt fuer immer */
    g_system = c; return c;
}

/* ───── Glyphenlauf-Analyse (Alphamaske) ───── */
struct analyse { struct obj o; RECT r; uint8_t* a; };   /* a: Abdeckung (r.right-r.left) x (r.bottom-r.top) */
static void* ana_vt[44];
static void ana_frei(struct obj* o) { weg(((struct analyse*)o)->a); weg(o); }
static HRESULT WINAPI an_Bounds(struct analyse* a, int typ, RECT* r) { (void)typ; *r = a->r; return S_OK; }
static HRESULT WINAPI an_Texture(struct analyse* a, int typ, const RECT* b, BYTE* buf, UINT32 n) {
    int w = b->right - b->left, h = b->bottom - b->top, bpp = typ == 1 ? 3 : 1;   /* 0 = ALIASED_1x1, 1 = CLEARTYPE_3x1 */
    if (w <= 0 || h <= 0) return S_OK;
    if ((UINT64)w * (UINT64)h * (UINT64)bpp > n) return E_NOT_SUFFICIENT_BUFFER;
    memset(buf, 0, (size_t)w * (size_t)h * (size_t)bpp);
    int aw = a->r.right - a->r.left;
    for (int y = 0; y < h; y++) {
        int sy = b->top + y - a->r.top; if (sy < 0 || sy >= a->r.bottom - a->r.top) continue;
        for (int x = 0; x < w; x++) {
            int sx = b->left + x - a->r.left; if (sx < 0 || sx >= aw) continue;
            BYTE v = a->a[sy * aw + sx];
            if (typ == 0) v = v >= 128 ? 255 : 0;
            for (int k = 0; k < bpp; k++) buf[((size_t)y * (size_t)w + (size_t)x) * (size_t)bpp + (size_t)k] = v;
        }
    }
    return S_OK;
}
static HRESULT WINAPI an_Blend(struct analyse* a, void* p, FLOAT* g, FLOAT* c, FLOAT* ct) { (void)a; (void)p; *g = 1.8f; *c = 0.5f; *ct = 0; return S_OK; }
static HRESULT analyse_bauen(const DW_RUN* run, FLOAT ppd, const DW_MAT* tr, FLOAT bx, FLOAT by, void** out) {
    if (!run || !run->face || *(void***)run->face != face_vt) { spur("[dwrite] Glyphenlauf mit fremder Schriftflaeche\n"); return E_INVALIDARG; }
    struct face* f = run->face; const struct ttf* t = &f->s->t;
    DW_MAT m = tr ? *tr : (DW_MAT){ 1, 0, 0, 1, 0, 0 };
    float px = run->em * ppd;
    float mm[4] = { m.m11, -m.m12, -m.m21, m.m22 };
    if (f->sim & 2) { mm[2] += 0.2f * m.m11; mm[3] += 0.0f; }   /* Schraegstellung (vereinfacht) */
    /* Glyphen einzeln rastern, Begrenzung sammeln */
    struct ttf_bild* b = neu(sizeof *b * (run->n ? run->n : 1)); int* gx = neu(sizeof(int) * 2 * (run->n ? run->n : 1));
    if (!b || !gx) { weg(b); weg(gx); return E_OUTOFMEMORY; }
    RECT r = { 0x7FFFFFFF, 0x7FFFFFFF, -0x7FFFFFFF, -0x7FFFFFFF };
    float pen = 0;
    for (UINT32 i = 0; i < run->n; i++) {
        float a = run->adv ? run->adv[i] : (float)ttf_vorschub(t, run->idx[i], 0) * run->em / (float)t->upem;
        float lx = bx + pen + (run->off ? run->off[i].adv : 0), ly = by - (run->off ? run->off[i].asc : 0);
        if (run->bidi & 1) lx = bx - pen - a + (run->off ? -run->off[i].adv : 0);
        float dx = (m.m11 * lx + m.m21 * ly) * ppd + m.dx, dy = (m.m12 * lx + m.m22 * ly) * ppd + m.dy;
        int ix = (int)floorf(dx), iy = (int)floorf(dy);
        ttf_rastern(t, run->idx[i], px, mm, dx - (float)ix, dy - (float)iy, &b[i]);
        gx[2 * i] = ix; gx[2 * i + 1] = iy;
        if (b[i].px) {
            int l = ix + b[i].links, o = iy + b[i].oben;
            if (l < r.left) r.left = l; if (o < r.top) r.top = o;
            if (l + b[i].w > r.right) r.right = l + b[i].w; if (o + b[i].h > r.bottom) r.bottom = o + b[i].h;
        }
        pen += a;
    }
    if (!ana_vt[0]) { void* mt[] = { an_Bounds, an_Texture, an_Blend }; vt_bauen(ana_vt, o_QI, mt, 3, ana_frei, &I_Analysis, 0, 0); }
    struct analyse* an = neu(sizeof *an);
    if (!an) { for (UINT32 i = 0; i < run->n; i++) ttf_bild_frei(&b[i]); weg(b); weg(gx); return E_OUTOFMEMORY; }
    an->o.vt = ana_vt; an->o.ref = 1; an->o.name = "GlyphRunAnalysis";
    if (r.right > r.left && r.bottom > r.top) {
        int w = r.right - r.left, h = r.bottom - r.top;
        an->a = neu((size_t)w * (size_t)h); an->r = r;
        if (an->a) for (UINT32 i = 0; i < run->n; i++) if (b[i].px) {
            int l = gx[2 * i] + b[i].links - r.left, o = gx[2 * i + 1] + b[i].oben - r.top;
            for (int y = 0; y < b[i].h; y++) for (int x = 0; x < b[i].w; x++) { int v = an->a[(o + y) * w + l + x] + b[i].px[y * b[i].w + x]; an->a[(o + y) * w + l + x] = (uint8_t)(v > 255 ? 255 : v); }
        }
    }
    for (UINT32 i = 0; i < run->n; i++) ttf_bild_frei(&b[i]);
    weg(b); weg(gx);
    *out = an; return S_OK;
}

/* ───── Darstellungsparameter ───── */
struct params { struct obj o; FLOAT g, c, ct; int geo, mode; };
static void* par_vt[44];
static FLOAT WINAPI pa_Gamma(struct params* p) { return p->g; }
static FLOAT WINAPI pa_Contrast(struct params* p) { return p->c; }
static FLOAT WINAPI pa_CT(struct params* p) { return p->ct; }
static int WINAPI pa_Geo(struct params* p) { return p->geo; }
static int WINAPI pa_Mode(struct params* p) { return p->mode; }
static FLOAT WINAPI pa_Gray(struct params* p) { return p->c; }
static HRESULT params_neu(FLOAT g, FLOAT c, FLOAT ct, int geo, int mode, void** out) {
    if (!par_vt[0]) { void* m[] = { pa_Gamma, pa_Contrast, pa_CT, pa_Geo, pa_Mode, pa_Gray }; vt_bauen(par_vt, o_QI, m, 6, frei_einfach, &I_Params, 0, 0); }
    struct params* p = neu(sizeof *p); if (!p) return E_OUTOFMEMORY;
    p->o.vt = par_vt; p->o.ref = 1; p->o.name = "RenderingParams"; p->g = g; p->c = c; p->ct = ct; p->geo = geo; p->mode = mode; *out = p; return S_OK;
}

/* ───── Schriftersatz (IDWriteFontFallback::MapCharacters) ───── */
static struct obj g_fallback; static void* fb_vt[44];
static HRESULT WINAPI fb_Map(struct obj* o, void* quelle, UINT32 pos, UINT32 len, void* basis, const wchar_t* famname, int w, int sty, int st,
                             UINT32* mlen, void** font, FLOAT* skal) {
    (void)o; (void)basis;
    *mlen = len; *font = 0; *skal = 1;
    struct sammlung* c = system_sammlung(); if (!c || !c->n) return S_OK;
    /* Text holen: IDWriteTextAnalysisSource::GetTextAtPosition (Platz 3) */
    const wchar_t* txt = 0; UINT32 tl = 0;
    typedef HRESULT (WINAPI* gt_fn)(void*, UINT32, const wchar_t**, UINT32*);
    if (FAILED(((gt_fn)(*(void***)quelle)[3])(quelle, pos, &txt, &tl)) || !txt) return S_OK;
    if (tl > len) tl = len;
    if (!tl) { *mlen = len; return S_OK; }
    UINT32 c0 = txt[0]; int k = 1; if (c0 >= 0xD800 && c0 < 0xDC00 && tl > 1) { c0 = 0x10000 + ((c0 - 0xD800) << 10) + (txt[1] - 0xDC00); k = 2; }
    /* zuerst die gewuenschte Familie, dann alle anderen */
    int best = -1, bd = 0x7FFFFFFF;
    int fw = famname ? familie_index(c, famname) : -1;
    for (int pass = 0; pass < 2 && best < 0; pass++)
        for (int i = 0; i < c->n; i++) {
            if (pass == 0 && (fw < 0 || ici(c->s[i]->familie, c->fam[fw]))) continue;
            if (!ttf_glyphe(&c->s[i]->t, c0)) continue;
            int d = abstand(c->s[i], w, st, sty); if (d < bd) { bd = d; best = i; }
        }
    if (best < 0) { *mlen = (UINT32)k; return S_OK; }   /* niemand hat das Zeichen: ohne Schrift weiter */
    UINT32 n = (UINT32)k;
    while (n < tl) {   /* so viele Zeichen wie dieselbe Schrift abdeckt */
        UINT32 ch = txt[n]; int kk = 1; if (ch >= 0xD800 && ch < 0xDC00 && n + 1 < tl) { ch = 0x10000 + ((ch - 0xD800) << 10) + (txt[n + 1] - 0xDC00); kk = 2; }
        if (!ttf_glyphe(&c->s[best]->t, ch) && ch != ' ') break;
        n += (UINT32)kk;
    }
    *mlen = n; *font = font_neu(c, c->s[best], 0);
    return S_OK;
}

/* ───── GDI-Bruecke ───── */
static struct obj g_gdi; static void* gdi_vt[44];
static HRESULT WINAPI gd_FromLogfont(struct obj* o, const LOGFONTW* lf, void** font) {
    (void)o; *font = 0;
    struct sammlung* c = system_sammlung(); if (!c || !c->nfam) return DWRITE_E_NOFONT_;
    int k = familie_index(c, lf->lfFaceName); if (k < 0) k = familie_index(c, L"Liberation Sans"); if (k < 0) k = 0;
    struct familie* f = familie_neu(c, k); if (!f) return E_OUTOFMEMORY;
    HRESULT hr = fa_First(f, lf->lfWeight ? (int)lf->lfWeight : 400, 5, lf->lfItalic ? 2 : 0, font);
    o_Release(&f->o); return hr;
}
static HRESULT WINAPI gd_ToLogfont(struct obj* o, struct font* f, LOGFONTW* lf, BOOL* sys) {
    (void)o; memset(lf, 0, sizeof *lf);
    wcsncpy(lf->lfFaceName, f->s->familie, LF_FACESIZE - 1); lf->lfWeight = f->s->gewicht; lf->lfItalic = f->s->kursiv != 0; lf->lfCharSet = DEFAULT_CHARSET;
    if (sys) *sys = f->c == g_system; return S_OK;
}
static HRESULT WINAPI gd_FaceToLogfont(struct obj* o, struct face* f, LOGFONTW* lf) {
    (void)o; memset(lf, 0, sizeof *lf); wcsncpy(lf->lfFaceName, f->s->familie, LF_FACESIZE - 1); lf->lfWeight = f->s->gewicht; lf->lfItalic = f->s->kursiv != 0; return S_OK;
}

/* ───── Fabrik ───── */
static struct obj g_fab; static void* fab_vt[44];
static HRESULT WINAPI fa_SysColl(struct obj* o, void** c, BOOL check) { (void)o; (void)check; struct sammlung* s = system_sammlung(); *c = s; if (!s) return E_OUTOFMEMORY; o_AddRef(&s->o); return S_OK; }
static HRESULT WINAPI fa_Custom(struct obj* o, void* loader, const void* key, UINT32 kn, void** out) {
    *out = 0;
    typedef HRESULT (WINAPI* ce_fn)(void*, void*, const void*, UINT32, void**);
    void* en = 0; HRESULT hr = ((ce_fn)(*(void***)loader)[3])(loader, o, key, kn, &en);
    if (FAILED(hr) || !en) return FAILED(hr) ? hr : E_FAIL;
    struct sammlung* c = sammlung_neu(); if (!c) { ((IUnknown*)en)->lpVtbl->Release((IUnknown*)en); return E_OUTOFMEMORY; }
    typedef HRESULT (WINAPI* mn_fn)(void*, BOOL*); typedef HRESULT (WINAPI* cf_fn)(void*, void**);
    for (;;) {
        BOOL hat = FALSE; if (FAILED(((mn_fn)(*(void***)en)[3])(en, &hat)) || !hat) break;
        void* file = 0; if (FAILED(((cf_fn)(*(void***)en)[4])(en, &file)) || !file) continue;
        struct datei* d = datei_von_file(file);
        if (d) { sammlung_datei(c, d); datei_los(d); }
        ((IUnknown*)file)->lpVtbl->Release((IUnknown*)file);
    }
    ((IUnknown*)en)->lpVtbl->Release((IUnknown*)en);
    sammlung_familien(c);
    { char t[120]; snprintf(t, sizeof t, "[dwrite] eigene Sammlung: %d Schriften, %d Familien\n", c->n, c->nfam); spur(t); }
    *out = c; return S_OK;
}
static HRESULT WINAPI fa_RegColl(struct obj* o, void* l) { (void)o; (void)l; return S_OK; }
static HRESULT WINAPI fa_FileRef(struct obj* o, const wchar_t* pfad, const FILETIME* t, void** file) {
    (void)o; (void)t; struct datei* d = datei_laden_pfad(pfad); *file = 0;
    if (!d) return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
    *file = dfile_neu(d); datei_los(d); return *file ? S_OK : E_OUTOFMEMORY;
}
static HRESULT WINAPI fa_CustomFileRef(struct obj* o, const void* key, UINT32 kn, void* loader, void** file) {
    (void)o; *file = 0;
    if (loader == &g_loader) return fa_FileRef(o, (const wchar_t*)key, 0, file);
    /* fremder Loader: Stream holen und Daten kopieren */
    typedef HRESULT (WINAPI* cs_fn)(void*, const void*, UINT32, void**);
    void* st = 0; HRESULT hr = ((cs_fn)(*(void***)loader)[3])(loader, key, kn, &st);
    if (FAILED(hr) || !st) return FAILED(hr) ? hr : E_FAIL;
    void** svt = *(void***)st; UINT64 gr = 0; struct datei* d = 0;
    typedef HRESULT (WINAPI* sz_fn)(void*, UINT64*); typedef HRESULT (WINAPI* rd_fn)(void*, const void**, UINT64, UINT64, void**); typedef void (WINAPI* rf_fn)(void*, void*);
    if (SUCCEEDED(((sz_fn)svt[5])(st, &gr)) && gr && gr < (64u << 20)) {
        const void* frag = 0; void* ctx = 0;
        if (SUCCEEDED(((rd_fn)svt[3])(st, &frag, 0, gr, &ctx)) && frag) {
            d = neu(sizeof *d);
            if (d) { d->d = HeapAlloc(GetProcessHeap(), 0, (size_t)gr); if (d->d) { memcpy(d->d, frag, (size_t)gr); d->n = (uint32_t)gr; d->ref = 1; } else { weg(d); d = 0; } }
            ((rf_fn)svt[4])(st, ctx);
        }
    }
    ((IUnknown*)st)->lpVtbl->Release((IUnknown*)st);
    if (!d) return E_FAIL;
    d->key = HeapAlloc(GetProcessHeap(), 0, kn ? kn : 1); if (d->key) { memcpy(d->key, key, kn); d->keyn = kn; }
    d->fremd_loader = loader; ((IUnknown*)loader)->lpVtbl->AddRef((IUnknown*)loader);
    *file = dfile_neu(d); datei_los(d); return *file ? S_OK : E_OUTOFMEMORY;
}
static HRESULT WINAPI fa_Face(struct obj* o, int typ, UINT32 n, void* const* files, UINT32 index, int sim, void** out) {
    (void)o; (void)typ; *out = 0;
    if (n < 1 || !files[0]) return E_INVALIDARG;
    struct datei* d = datei_von_file(files[0]); if (!d) return E_FAIL;
    struct face* f = face_neu(0, sim); if (!f) { datei_los(d); return E_OUTOFMEMORY; }
    f->s = &f->eigen;
    if (!ttf_laden(&f->eigen.t, d->d, d->n, (int)index)) { weg(f); datei_los(d); spur("[dwrite] CreateFontFace: keine TrueType-Schrift\n"); return DWRITE_E_FILEFORMAT_; }
    f->eigen.dt = d; f->eigen.index = (int)index; schrift_namen(&f->eigen);
    *out = f; return S_OK;
}
static HRESULT WINAPI fa_Params(struct obj* o, void** p) { (void)o; return params_neu(1.8f, 0.5f, 0.0f, 0, 5, p); }
static HRESULT WINAPI fa_MonParams(struct obj* o, HMONITOR m, void** p) { (void)o; (void)m; return params_neu(1.8f, 0.5f, 0.0f, 0, 5, p); }
static HRESULT WINAPI fa_CustParams(struct obj* o, FLOAT g, FLOAT c, FLOAT ct, int geo, int mode, void** p) { (void)o; return params_neu(g, c, ct, geo, mode, p); }
static HRESULT WINAPI fa_RegFile(struct obj* o, void* l) { (void)o; (void)l; return S_OK; }
static HRESULT WINAPI fa_Gdi(struct obj* o, void** g) {
    (void)o;
    if (!gdi_vt[0]) { void* m[] = { gd_FromLogfont, gd_ToLogfont, gd_FaceToLogfont }; vt_bauen(gdi_vt, o_QI, m, 3, 0, &I_Gdi, 0, 0); gdi_vt[2] = (void*)o_Release_statisch; g_gdi.vt = gdi_vt; g_gdi.ref = 1; g_gdi.name = "GdiInterop"; }
    *g = &g_gdi; return S_OK;
}
static HRESULT WINAPI fa_Analysis(struct obj* o, const DW_RUN* run, FLOAT ppd, const DW_MAT* t, int rm, int mm, FLOAT bx, FLOAT by, void** out) { (void)o; (void)rm; (void)mm; return analyse_bauen(run, ppd, t, bx, by, out); }
static HRESULT WINAPI fa_Eudc(struct obj* o, void** c, BOOL chk) { (void)o; (void)chk; struct sammlung* s = sammlung_neu(); *c = s; return s ? S_OK : E_OUTOFMEMORY; }
static HRESULT WINAPI fa_CustParams1(struct obj* o, FLOAT g, FLOAT c, FLOAT gc, FLOAT ct, int geo, int mode, void** p) { (void)o; (void)gc; return params_neu(g, c, ct, geo, mode, p); }
static HRESULT WINAPI fa_Fallback(struct obj* o, void** f) {
    (void)o;
    if (!fb_vt[0]) { void* m[] = { fb_Map }; vt_bauen(fb_vt, o_QI, m, 1, 0, &I_Fallback, 0, 0); fb_vt[2] = (void*)o_Release_statisch; g_fallback.vt = fb_vt; g_fallback.ref = 1; g_fallback.name = "FontFallback"; }
    *f = &g_fallback; return S_OK;
}
static HRESULT WINAPI fa_ColorRun(struct obj* o) { (void)o; return (HRESULT)0x8898500C; }   /* DWRITE_E_NOCOLOR */
static HRESULT WINAPI fa_CustParams2(struct obj* o, FLOAT g, FLOAT c, FLOAT gc, FLOAT ct, int geo, int mode, int fit, void** p) { (void)o; (void)gc; (void)fit; return params_neu(g, c, ct, geo, mode, p); }
static HRESULT WINAPI fa_Analysis2(struct obj* o, const DW_RUN* run, const DW_MAT* t, int rm, int mm, int fit, int aa, FLOAT bx, FLOAT by, void** out) { (void)o; (void)rm; (void)mm; (void)fit; (void)aa; return analyse_bauen(run, 1.0f, t, bx, by, out); }

/* DWriteCreateFactory(Typ, IID, &Fabrik): eine gemeinsame Fabrik (auch bei ISOLATED) */
HRESULT WINAPI w95_DWriteCreateFactory(int typ, const GUID* iid, void** out) {
    (void)typ;
    if (!out) return E_POINTER;
    loader_init();
    if (!fab_vt[0]) {
        void* m[] = { fa_SysColl, fa_Custom, fa_RegColl, fa_RegColl, fa_FileRef, fa_CustomFileRef, fa_Face, fa_Params, fa_MonParams, fa_CustParams,
                      fa_RegFile, fa_RegFile, 0 /* TextFormat */, 0, fa_Gdi, 0, 0, 0, 0, 0, fa_Analysis,
                      fa_Eudc, fa_CustParams1, fa_Fallback, 0 /* FallbackBuilder */, fa_ColorRun, fa_CustParams2, fa_Analysis2 };
        vt_bauen(fab_vt, o_QI, m, (int)(sizeof m / sizeof m[0]), 0, &I_Factory, &I_Factory1, &I_Factory2);
        fab_vt[2] = (void*)o_Release_statisch;
        g_fab.vt = fab_vt; g_fab.ref = 1; g_fab.name = "DWriteFactory";
    }
    return o_QI(&g_fab, iid, out);
}
