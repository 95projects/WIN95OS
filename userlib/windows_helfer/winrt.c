/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* w95crt.dll (nur x64): Windows-Runtime-Klassen fuer MSIX-Pakete.
 *
 *  - Windows.Management.Deployment.PackageManager (IPackageManager, IPackageManager2, ...6, ...8): AddPackageAsync /
 *    StagePackageAsync entpacken ein .msix (ZIP) nach %ProgramFiles%\WindowsApps\<Paketname>\, Find* listet die dort
 *    liegenden Pakete (je ein Ordner mit AppxManifest.xml), RemovePackage* loescht den Ordner. Bereitstellen fuer alle
 *    Benutzer (Provision/Deprovision) gelingt ohne weitere Wirkung: Win95OS hat einen gemeinsamen Programmordner.
 *  - Windows.Foundation.Uri (IUriRuntimeClassFactory::CreateUri, Lesen der Teile).
 *  - CoCreateInstance(ApplicationActivationManager): ActivateApplication("<Familienname>!<App-Id>") startet das Programm
 *    aus dem Manifest (Application Executable=...).
 *
 * Asynchrone Vorgaenge laufen sofort durch (beim Zurueckgeben schon fertig); ein Completed-Handler wird beim Setzen gleich
 * aufgerufen, wie es Windows bei bereits abgeschlossenen Vorgaengen tut. Nicht umgesetzte Methoden melden sich auf der
 * seriellen Konsole ("[winrt] <Schnittstelle> Platz <n> fehlt") und geben E_NOTIMPL zurueck; unbekannte Schnittstellen
 * bei QueryInterface ebenso ("[winrt] <Objekt> QI <IID>").
 * Ausgelassen (ehrlich): Signaturpruefung des Pakets, Abhaengigkeiten (Frameworks), Paketvolumes, mehrere Benutzer. */
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <stdint.h>
#include <string.h>
#include <wchar.h>
#include <stdio.h>
#include <wctype.h>
#include "../archiv.h"

typedef void* HSTRG;
#ifndef E_BOUNDS
#define E_BOUNDS ((HRESULT)0x8000000BL)
#endif
HRESULT WINAPI w95_WindowsCreateString(const wchar_t* s, UINT32 n, void** h);
HRESULT WINAPI w95_WindowsDuplicateString(void* h, void** out);
HRESULT WINAPI w95_WindowsDeleteString(void* h);
const wchar_t* WINAPI w95_WindowsGetStringRawBuffer(void* h, UINT32* n);
int hilfs_herausgeber_id(const wchar_t* pub, wchar_t out[14]);   /* ucrt2.c */

static wchar_t w_klein(wchar_t c) { return (c >= L'A' && c <= L'Z') ? (wchar_t)(c + 32) : c; }
static int w_nici(const wchar_t* a, const wchar_t* b, size_t n) { for (size_t i = 0; i < n; i++) { wchar_t x = w_klein(a[i]), y = w_klein(b[i]); if (x != y) return x < y ? -1 : 1; if (!x) return 0; } return 0; }
static int w_ici(const wchar_t* a, const wchar_t* b) { return w_nici(a, b, (size_t)-1); }
static void spur(const char* a, const char* b, long n) {
    char t[200]; snprintf(t, sizeof t, "[winrt] %s %s %ld\n", a, b, n); OutputDebugStringA(t);
}
static HRESULT hs(const wchar_t* s, HSTRG* out) { if (!out) return E_POINTER; *out = 0; return w95_WindowsCreateString(s, (UINT32)wcslen(s), out); }
static const wchar_t* hraw(HSTRG h) { UINT32 n; return h ? w95_WindowsGetStringRawBuffer(h, &n) : L""; }
static void* neu(size_t n) { void* p = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, n); return p; }

/* ───── gemeinsamer Kopf aller Objekte und Schnittstellen-"Gesichter" ───── */
struct kopf { void** vt; LONG ref; const char* name; struct kopf* basis; };   /* basis: Hauptobjekt (Referenzzaehler) */
static ULONG WINAPI k_AddRef(struct kopf* k) { struct kopf* b = k->basis ? k->basis : k; return (ULONG)InterlockedIncrement(&b->ref); }
typedef void (*freigabe_fn)(struct kopf*);
static ULONG WINAPI k_Release(struct kopf* k) {
    struct kopf* b = k->basis ? k->basis : k; LONG r = InterlockedDecrement(&b->ref);
    if (r == 0) { freigabe_fn f = (freigabe_fn)b->vt[47]; if (f) f(b); }
    return (ULONG)(r < 0 ? 0 : r);
}
static HRESULT WINAPI k_GetIids(struct kopf* k, ULONG* n, GUID** ids) { (void)k; if (n) *n = 0; if (ids) *ids = 0; return S_OK; }
static HRESULT WINAPI k_GetRuntimeClassName(struct kopf* k, HSTRG* h) {
    wchar_t w[120]; MultiByteToWideChar(CP_ACP, 0, k->name, -1, w, 120); return hs(w, h);
}
static HRESULT WINAPI k_GetTrustLevel(struct kopf* k, int* t) { (void)k; if (t) *t = 0; return S_OK; }

/* Platzhalter fuer nicht umgesetzte Methoden: wissen ihre Nummer und melden sie */
static HRESULT fehlt(struct kopf* k, int n) { spur(k && k->name ? k->name : "?", "Platz fehlt:", n); return E_NOTIMPL; }
#define F(n) static HRESULT WINAPI f##n(struct kopf* k) { return fehlt(k, n); }
F(0) F(1) F(2) F(3) F(4) F(5) F(6) F(7) F(8) F(9) F(10) F(11) F(12) F(13) F(14) F(15) F(16) F(17) F(18) F(19) F(20) F(21) F(22) F(23)
F(24) F(25) F(26) F(27) F(28) F(29) F(30) F(31) F(32) F(33) F(34) F(35) F(36) F(37) F(38) F(39) F(40) F(41) F(42) F(43) F(44) F(45) F(46)
static void* const fehlt_tab[47] = { f0,f1,f2,f3,f4,f5,f6,f7,f8,f9,f10,f11,f12,f13,f14,f15,f16,f17,f18,f19,f20,f21,f22,f23,
    f24,f25,f26,f27,f28,f29,f30,f31,f32,f33,f34,f35,f36,f37,f38,f39,f40,f41,f42,f43,f44,f45,f46 };
/* Tabelle mit 48 Eintraegen: 0-46 Methoden (fehlende = Platzhalter), 47 = Freigabefunktion des Objekts */
static void vt_fuellen(void** vt, void* qi, void* const* eigene, int n, void* frei) {
    for (int i = 0; i < 47; i++) vt[i] = fehlt_tab[i];
    vt[0] = qi; vt[1] = (void*)k_AddRef; vt[2] = (void*)k_Release; vt[3] = (void*)k_GetIids; vt[4] = (void*)k_GetRuntimeClassName; vt[5] = (void*)k_GetTrustLevel;
    for (int i = 0; i < n; i++) if (eigene[i]) vt[6 + i] = eigene[i];
    vt[47] = frei;
}
static void frei_einfach(struct kopf* k) { HeapFree(GetProcessHeap(), 0, k); }

static const GUID IID_IUnknown_ = { 0x00000000, 0, 0, { 0xC0, 0, 0, 0, 0, 0, 0, 0x46 } };
static const GUID IID_IInspectable_ = { 0xAF86E2E0, 0xB12D, 0x4C6A, { 0x9C, 0x5A, 0xD7, 0xAA, 0x65, 0x10, 0x1E, 0x90 } };
static const GUID IID_IAgileObject_ = { 0x94EA2B94, 0xE9CC, 0x49E0, { 0xC0, 0xFF, 0xEE, 0x64, 0xCA, 0x8F, 0x5B, 0x90 } };
static const GUID IID_IAsyncInfo_ = { 0x00000036, 0, 0, { 0xC0, 0, 0, 0, 0, 0, 0, 0x46 } };
static const GUID IID_IPackageManager_ = { 0x9A7D4B65, 0x5E8F, 0x4FC7, { 0xA2, 0xE5, 0x7F, 0x69, 0x25, 0xCB, 0x8B, 0x53 } };
static const GUID IID_IPackageManager2_ = { 0xF7AAD08D, 0x0840, 0x46F2, { 0xB5, 0xD8, 0xCA, 0xD4, 0x76, 0x93, 0xA0, 0x95 } };
static const GUID IID_IPackageManager6_ = { 0x0847E909, 0x53CD, 0x4E4F, { 0x83, 0x2E, 0x57, 0xD1, 0x80, 0xF6, 0xE4, 0x47 } };
static const GUID IID_IPackageManager8_ = { 0xB8575330, 0x1298, 0x4EE2, { 0x80, 0xEE, 0x7F, 0x65, 0x9C, 0x5D, 0x27, 0x82 } };
static const GUID IID_IUriFactory_ = { 0x44A9796F, 0x723E, 0x4FDF, { 0xA2, 0x18, 0x03, 0x3E, 0x75, 0xB0, 0xC0, 0x84 } };
static const GUID IID_IUri_ = { 0x9E365E57, 0x48B2, 0x4160, { 0x95, 0x6F, 0xC7, 0x38, 0x51, 0x20, 0xBB, 0xFC } };
static const GUID IID_IDeploymentResult_ = { 0x2563B9AE, 0xB77D, 0x4C1F, { 0x8A, 0x7B, 0x20, 0xE6, 0xAD, 0x51, 0x5E, 0xF3 } };
static const GUID IID_IPackage_ = { 0x163C792F, 0xBD75, 0x413C, { 0xBF, 0x23, 0xB1, 0xFE, 0x7B, 0x95, 0xD8, 0x25 } };
static const GUID IID_IPackageId_ = { 0x1ADB665E, 0x37C7, 0x4790, { 0x99, 0x80, 0xDD, 0x7A, 0xE7, 0x4E, 0x8B, 0xB2 } };
static const GUID IID_IStorageItem_ = { 0x4207A996, 0xCA2F, 0x42F7, { 0xBD, 0xE8, 0x8B, 0x10, 0x45, 0x7A, 0x7F, 0x30 } };
static const GUID CLSID_AAM_ = { 0x45BA127D, 0x10A8, 0x46EA, { 0x8A, 0xB7, 0x56, 0xEA, 0x90, 0x78, 0x94, 0x3C } };
static const GUID IID_IAAM_ = { 0x2E941141, 0x7F97, 0x4756, { 0xBA, 0x1D, 0x9D, 0xEC, 0xDE, 0x89, 0x4A, 0x3D } };

static int basis_iid(const GUID* i) { return IsEqualGUID(i, &IID_IUnknown_) || IsEqualGUID(i, &IID_IInspectable_) || IsEqualGUID(i, &IID_IAgileObject_); }
static void iid_spur(const char* obj, const GUID* i) {
    char t[160]; snprintf(t, sizeof t, "[winrt] %s QI %08lX-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X\n", obj, (unsigned long)i->Data1, i->Data2, i->Data3,
        i->Data4[0], i->Data4[1], i->Data4[2], i->Data4[3], i->Data4[4], i->Data4[5], i->Data4[6], i->Data4[7]);
    OutputDebugStringA(t);
}
/* einfaches QueryInterface: Grundschnittstellen + eine eigene */
static HRESULT qi_eins(struct kopf* k, const GUID* i, void** p, const GUID* eigen) {
    if (!p) return E_POINTER;
    if (basis_iid(i) || (eigen && IsEqualGUID(i, eigen))) { *p = k; k_AddRef(k); return S_OK; }
    iid_spur(k->name, i); *p = 0; return E_NOINTERFACE;
}

/* ───── Pakete: Manifest lesen, Namen bilden ───── */
struct paket {
    wchar_t name[128], publisher[400], version[40], arch[16], pubid[14];
    wchar_t voll[256], familie[160], ordner[MAX_PATH], app_id[64], exe[MAX_PATH], anzeige[128];
    UINT16 v[4]; int arch_nr;
};
static void xml_entschluesseln(wchar_t* s) {
    wchar_t* d = s;
    while (*s) {
        if (*s == L'&') {
            struct { const wchar_t* e; wchar_t c; } t[] = { { L"&amp;", L'&' }, { L"&quot;", L'"' }, { L"&apos;", L'\'' }, { L"&lt;", L'<' }, { L"&gt;", L'>' } };
            int ok = 0;
            for (int i = 0; i < 5; i++) { size_t n = wcslen(t[i].e); if (!wcsncmp(s, t[i].e, n)) { *d++ = t[i].c; s += n; ok = 1; break; } }
            if (ok) continue;
        }
        *d++ = *s++;
    }
    *d = 0;
}
/* Attribut attr im ersten Element <tag ...> (Text in UTF-16) */
static int xml_attr(const wchar_t* x, const wchar_t* tag, const wchar_t* attr, wchar_t* out, int max) {
    out[0] = 0;
    size_t tl = wcslen(tag);
    for (const wchar_t* p = x; (p = wcschr(p, L'<')); p++) {
        if (wcsncmp(p + 1, tag, tl) || !(p[1 + tl] == L' ' || p[1 + tl] == L'\t' || p[1 + tl] == L'\r' || p[1 + tl] == L'\n')) continue;
        const wchar_t* e = wcschr(p, L'>'); if (!e) return 0;
        size_t al = wcslen(attr);
        for (const wchar_t* q = p + 1 + tl; q < e; q++) {
            if ((q[-1] == L' ' || q[-1] == L'\t' || q[-1] == L'\n' || q[-1] == L'\r') && !wcsncmp(q, attr, al)) {
                const wchar_t* r = q + al; while (*r == L' ') r++;
                if (*r != L'=') continue; r++; while (*r == L' ') r++;
                wchar_t z = *r; if (z != L'"' && z != L'\'') continue; r++;
                int n = 0; while (*r && *r != z && n < max - 1) out[n++] = *r++; out[n] = 0;
                xml_entschluesseln(out); return 1;
            }
        }
        return 0;
    }
    return 0;
}
static void paket_namen(struct paket* p) {
    if (!hilfs_herausgeber_id(p->publisher, p->pubid)) p->pubid[0] = 0;
    swprintf(p->voll, 256, L"%ls_%ls_%ls__%ls", p->name, p->version, p->arch, p->pubid);
    swprintf(p->familie, 160, L"%ls_%ls", p->name, p->pubid);
    unsigned a = 0, b = 0, c = 0, d = 0; swscanf(p->version, L"%u.%u.%u.%u", &a, &b, &c, &d);
    p->v[0] = (UINT16)a; p->v[1] = (UINT16)b; p->v[2] = (UINT16)c; p->v[3] = (UINT16)d;
    p->arch_nr = !w_ici(p->arch, L"x64") ? 9 : !w_ici(p->arch, L"x86") ? 0 : !w_ici(p->arch, L"arm64") ? 12 : !w_ici(p->arch, L"arm") ? 5 : 11;
}
/* Manifest (UTF-8) auswerten. 1 = ok */
static int manifest_lesen(const char* u8, int n, struct paket* p) {
    memset(p, 0, sizeof *p);
    wchar_t* w = neu(((size_t)n + 1) * sizeof(wchar_t)); if (!w) return 0;
    int k = MultiByteToWideChar(CP_UTF8, 0, u8, n, w, n); w[k > 0 ? k : 0] = 0;
    int ok = xml_attr(w, L"Identity", L"Name", p->name, 128) && xml_attr(w, L"Identity", L"Publisher", p->publisher, 400) &&
             xml_attr(w, L"Identity", L"Version", p->version, 40);
    if (!xml_attr(w, L"Identity", L"ProcessorArchitecture", p->arch, 16)) wcscpy(p->arch, L"neutral");
    xml_attr(w, L"Application", L"Id", p->app_id, 64);
    xml_attr(w, L"Application", L"Executable", p->exe, MAX_PATH);
    if (!xml_attr(w, L"uap:VisualElements", L"DisplayName", p->anzeige, 128)) wcscpy(p->anzeige, p->name);
    /* DisplayName im <Properties>-Teil ist Elementtext */
    { const wchar_t* d = wcsstr(w, L"<DisplayName>"); if (d) { d += 13; int i = 0; while (d[i] && d[i] != L'<' && i < 127) { p->anzeige[i] = d[i]; i++; } p->anzeige[i] = 0; xml_entschluesseln(p->anzeige); } }
    HeapFree(GetProcessHeap(), 0, w);
    if (ok) paket_namen(p);
    return ok;
}
static void apps_wurzel(wchar_t* out) {
    wchar_t pf[MAX_PATH]; if (!GetEnvironmentVariableW(L"ProgramFiles", pf, MAX_PATH)) wcscpy(pf, L"C:\\Program Files");
    CreateDirectoryW(pf, 0);
    swprintf(out, MAX_PATH, L"%ls\\WindowsApps", pf); CreateDirectoryW(out, 0);
}
static int datei_lesen(const wchar_t* pfad, char** buf, int* n) {
    HANDLE h = CreateFileW(pfad, GENERIC_READ, FILE_SHARE_READ, 0, OPEN_EXISTING, 0, 0); if (h == INVALID_HANDLE_VALUE) return 0;
    DWORD gr = GetFileSize(h, 0); if (gr > (4u << 20)) { CloseHandle(h); return 0; }
    *buf = neu(gr + 1); DWORD r = 0; ReadFile(h, *buf, gr, &r, 0); CloseHandle(h); *n = (int)r; return 1;
}
/* alle installierten Pakete (Ordner unter WindowsApps mit AppxManifest.xml) */
static int pakete_suchen(struct paket* out, int max) {
    wchar_t w[MAX_PATH], m[MAX_PATH]; apps_wurzel(w);
    wchar_t muster[MAX_PATH]; swprintf(muster, MAX_PATH, L"%ls\\*", w);
    WIN32_FIND_DATAW fd; HANDLE f = FindFirstFileW(muster, &fd); int n = 0;
    if (f == INVALID_HANDLE_VALUE) return 0;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || fd.cFileName[0] == L'.') continue;
        swprintf(m, MAX_PATH, L"%ls\\%ls\\AppxManifest.xml", w, fd.cFileName);
        char* b = 0; int bn = 0;
        if (n < max && datei_lesen(m, &b, &bn)) {
            if (manifest_lesen(b, bn, &out[n])) { swprintf(out[n].ordner, MAX_PATH, L"%ls\\%ls", w, fd.cFileName); n++; }
            HeapFree(GetProcessHeap(), 0, b);
        }
    } while (FindNextFileW(f, &fd));
    FindClose(f);
    return n;
}

/* ───── Entpacken eines .msix ───── */
struct zipq { HANDLE h; };
static int zip_lies(void* u, uint64_t off, void* buf, uint32_t n) {
    struct zipq* q = u; LARGE_INTEGER li; li.QuadPart = (LONGLONG)off;
    if (!SetFilePointerEx(q->h, li, 0, FILE_BEGIN)) return -1;
    DWORD r = 0; if (!ReadFile(q->h, buf, n, &r, 0)) return -1; return (int)r;
}
struct ziel { HANDLE h; char* mem; uint32_t mn, mcap; };
static int zip_schreib(void* u, const uint8_t* d, uint32_t n) {
    struct ziel* z = u;
    if (z->mem) { uint32_t k = z->mcap - z->mn; if (k > n) k = n; memcpy(z->mem + z->mn, d, k); z->mn += k; return 0; }
    DWORD w = 0; return (WriteFile(z->h, d, n, &w, 0) && w == n) ? 0 : 1;
}
static void name_entschluesseln(const char* s, wchar_t* out, int max) {   /* Prozent-Kodierung, '/' -> '\' */
    char t[AR_NAME]; int k = 0;
    for (int i = 0; s[i] && k < AR_NAME - 1; i++) {
        if (s[i] == '%' && s[i + 1] && s[i + 2]) { char h[3] = { s[i + 1], s[i + 2], 0 }; t[k++] = (char)strtol(h, 0, 16); i += 2; }
        else t[k++] = s[i] == '/' ? '\\' : s[i];
    }
    t[k] = 0;
    int n = MultiByteToWideChar(CP_UTF8, 0, t, -1, out, max); if (n <= 0) MultiByteToWideChar(CP_ACP, 0, t, -1, out, max);
}
static void ordner_anlegen(const wchar_t* pfad) {   /* alle Ordner bis zum letzten '\' */
    wchar_t t[MAX_PATH]; wcsncpy(t, pfad, MAX_PATH - 1); t[MAX_PATH - 1] = 0;
    for (wchar_t* p = t + 3; *p; p++) if (*p == L'\\') { *p = 0; CreateDirectoryW(t, 0); *p = L'\\'; }
}
static void ordner_loeschen(const wchar_t* pfad) {
    wchar_t m[MAX_PATH]; swprintf(m, MAX_PATH, L"%ls\\*", pfad);
    /* Loeschen waehrend des Aufzaehlens kann Eintraege ueberspringen: mehrere Durchgaenge, bis der Ordner leer ist */
    for (int durchgang = 0; durchgang < 8; durchgang++) {
    WIN32_FIND_DATAW fd; HANDLE f = FindFirstFileW(m, &fd); int geloescht = 0;
    if (f != INVALID_HANDLE_VALUE) {
        do {
            if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
            wchar_t c[MAX_PATH]; swprintf(c, MAX_PATH, L"%ls\\%ls", pfad, fd.cFileName);
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ordner_loeschen(c); else DeleteFileW(c);
            geloescht++;
        } while (FindNextFileW(f, &fd));
        FindClose(f);
    }
    if (!geloescht) break;
    }
    RemoveDirectoryW(pfad);
}
/* Rueckgabe S_OK oder Fehler; text = Beschreibung fuer DeploymentResult.ErrorText */
static HRESULT msix_installieren(const wchar_t* datei, wchar_t* text, int tmax) {
    text[0] = 0;
    HANDLE h = CreateFileW(datei, GENERIC_READ, FILE_SHARE_READ, 0, OPEN_EXISTING, 0, 0);
    if (h == INVALID_HANDLE_VALUE) { swprintf(text, tmax, L"Paketdatei nicht gefunden: %ls", datei); return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND); }
    LARGE_INTEGER gr; GetFileSizeEx(h, &gr);
    struct zipq q = { h };
    struct ar* a = neu(sizeof *a); int cap = 8192; struct ar_eintrag* e = neu(sizeof *e * (size_t)cap);
    HRESULT hr = S_OK; struct paket p; char* man = 0;
    if (!a || !e) { hr = E_OUTOFMEMORY; goto ende; }
    if (ar_oeffnen(a, zip_lies, &q, (uint64_t)gr.QuadPart, e, cap, "x.zip") <= 0 || a->art != AR_ZIP) {
        swprintf(text, tmax, L"Kein gueltiges Paket (ZIP): %hs", a->fehler); hr = (HRESULT)0x80073CF0; goto ende;   /* ERROR_INSTALL_OPEN_PACKAGE_FAILED */
    }
    int mi = -1; for (int i = 0; i < a->n; i++) if (!strcmp(e[i].name, "AppxManifest.xml")) mi = i;
    if (mi < 0 || e[mi].groesse > (4u << 20)) { swprintf(text, tmax, L"AppxManifest.xml fehlt im Paket"); hr = (HRESULT)0x80073CF0; goto ende; }
    man = neu((size_t)e[mi].groesse + 1);
    struct ziel zm = { 0, man, 0, (uint32_t)e[mi].groesse };
    if (ar_lesen(a, mi, zip_schreib, &zm, 0, ~0ull) != 0 || !manifest_lesen(man, (int)zm.mn, &p)) {
        swprintf(text, tmax, L"AppxManifest.xml unlesbar"); hr = (HRESULT)0x80080204; goto ende;   /* APPX_E_INVALID_MANIFEST */
    }
    wchar_t wurzel[MAX_PATH]; apps_wurzel(wurzel);
    swprintf(p.ordner, MAX_PATH, L"%ls\\%ls", wurzel, p.voll);
    { wchar_t m[MAX_PATH]; swprintf(m, MAX_PATH, L"%ls\\AppxManifest.xml", p.ordner);
      if (GetFileAttributesW(m) != INVALID_FILE_ATTRIBUTES) { spur("PackageManager", "schon installiert", 0); goto ende; } }
    {   char t[400]; snprintf(t, sizeof t, "[winrt] installiere %ls (%d Eintraege) nach %ls\n", p.voll, a->n, p.ordner); OutputDebugStringA(t); }
    CreateDirectoryW(p.ordner, 0);
    for (int i = 0; i < a->n; i++) {
        if (i == mi || e[i].ordner || !strcmp(e[i].name, "[Content_Types].xml") || !strcmp(e[i].name, "%5BContent_Types%5D.xml")) continue;
        wchar_t rel[MAX_PATH], ziel_p[MAX_PATH]; name_entschluesseln(e[i].name, rel, MAX_PATH);
        swprintf(ziel_p, MAX_PATH, L"%ls\\%ls", p.ordner, rel);
        ordner_anlegen(ziel_p);
        HANDLE o = CreateFileW(ziel_p, GENERIC_WRITE, 0, 0, CREATE_ALWAYS, 0, 0);
        if (o == INVALID_HANDLE_VALUE) { swprintf(text, tmax, L"Datei nicht anlegbar: %ls", ziel_p); hr = HRESULT_FROM_WIN32(GetLastError()); break; }
        struct ziel z = { o, 0, 0, 0 };
        int r = ar_lesen(a, i, zip_schreib, &z, 0, ~0ull);
        CloseHandle(o);
        if (r != 0) { swprintf(text, tmax, L"Entpacken fehlgeschlagen (%hs): %ls", a->fehler, rel); hr = (HRESULT)0x80073CF3; break; }
    }
    /* AppxManifest.xml zuletzt: erst dann gilt das Paket als installiert (pakete_suchen sieht nur Ordner mit Manifest) */
    if (SUCCEEDED(hr)) {
        wchar_t m[MAX_PATH]; swprintf(m, MAX_PATH, L"%ls\\AppxManifest.xml", p.ordner);
        HANDLE o = CreateFileW(m, GENERIC_WRITE, 0, 0, CREATE_ALWAYS, 0, 0); DWORD w = 0;
        if (o == INVALID_HANDLE_VALUE || !WriteFile(o, man, zm.mn, &w, 0) || w != zm.mn) { swprintf(text, tmax, L"Manifest nicht schreibbar"); hr = E_FAIL; }
        if (o != INVALID_HANDLE_VALUE) CloseHandle(o);
    }
    if (FAILED(hr)) ordner_loeschen(p.ordner);
ende:
    if (man) HeapFree(GetProcessHeap(), 0, man);
    if (e) HeapFree(GetProcessHeap(), 0, e);
    if (a) HeapFree(GetProcessHeap(), 0, a);
    CloseHandle(h);
    return hr;
}

/* ───── Uri ───── */
struct uri { struct kopf k; wchar_t s[1024]; };
static void* uri_vt[48];
static HRESULT WINAPI uri_qi(struct kopf* k, const GUID* i, void** p) { return qi_eins(k, i, p, &IID_IUri_); }
static HRESULT WINAPI uri_Absolute(struct uri* u, HSTRG* h) { return hs(u->s, h); }
static HRESULT WINAPI uri_Path(struct uri* u, HSTRG* h) {
    const wchar_t* s = u->s; const wchar_t* d = wcsstr(s, L"://"); if (d) { d += 3; d = wcschr(d, L'/'); } else d = s;
    return hs(d ? d : L"", h);
}
static HRESULT WINAPI uri_Scheme(struct uri* u, HSTRG* h) {
    wchar_t t[32]; int i = 0; while (u->s[i] && u->s[i] != L':' && i < 31) { t[i] = u->s[i]; i++; } t[i] = 0; return hs(u->s[i] == L':' ? t : L"", h);
}
static HRESULT WINAPI uri_Leer(struct uri* u, HSTRG* h) { (void)u; return hs(L"", h); }
static HRESULT WINAPI uri_Port(struct uri* u, INT32* p) { (void)u; if (p) *p = 0; return S_OK; }
static HRESULT WINAPI uri_Fals(struct uri* u, BYTE* b) { (void)u; if (b) *b = 0; return S_OK; }
static struct uri* uri_neu(const wchar_t* s) {
    struct uri* u = neu(sizeof *u); if (!u) return 0;
    if (!uri_vt[0]) {
        void* m[] = { uri_Absolute, uri_Absolute, uri_Leer, uri_Leer, uri_Leer, uri_Leer, uri_Leer, uri_Path, uri_Leer, 0, uri_Absolute, uri_Scheme, uri_Leer, uri_Port, uri_Fals };
        vt_fuellen(uri_vt, uri_qi, m, (int)(sizeof m / sizeof m[0]), frei_einfach);
    }
    u->k.vt = uri_vt; u->k.ref = 1; u->k.name = "Windows.Foundation.Uri";
    wcsncpy(u->s, s, 1023);
    return u;
}
/* Datei-Pfad aus einem Uri-Objekt (file:///C:/a%20b/x.msix oder C:\x.msix) */
static void uri_zu_pfad(struct uri* u, wchar_t* out, int max) {
    const wchar_t* s = u ? u->s : L""; int k = 0;
    if (!w_nici(s, L"file:///", 8)) s += 8; else if (!w_nici(s, L"file://", 7)) s += 7;
    for (int i = 0; s[i] && k < max - 1; i++) {
        if (s[i] == L'%' && iswxdigit(s[i + 1]) && iswxdigit(s[i + 2])) { wchar_t h[3] = { s[i + 1], s[i + 2], 0 }; out[k++] = (wchar_t)wcstol(h, 0, 16); i += 2; }
        else out[k++] = s[i] == L'/' ? L'\\' : s[i];
    }
    out[k] = 0;
}
struct uri_fab { struct kopf k; };
static void* urif_vt[48];
static struct uri_fab g_urif;
static HRESULT WINAPI urif_qi(struct kopf* k, const GUID* i, void** p) { return qi_eins(k, i, p, &IID_IUriFactory_); }
static HRESULT WINAPI urif_Create(struct kopf* k, HSTRG s, void** out) {
    (void)k; if (!out) return E_POINTER;
    struct uri* u = uri_neu(hraw(s)); *out = u; return u ? S_OK : E_OUTOFMEMORY;
}
static HRESULT WINAPI urif_CreateRel(struct kopf* k, HSTRG b, HSTRG r, void** out) {
    (void)k; if (!out) return E_POINTER;
    wchar_t t[1024]; swprintf(t, 1024, L"%ls%ls", hraw(b), hraw(r));
    struct uri* u = uri_neu(t); *out = u; return u ? S_OK : E_OUTOFMEMORY;
}
static ULONG WINAPI statisch_Release(struct kopf* k) { (void)k; return 1; }

/* ───── Bereitstellungsergebnis und asynchroner Vorgang ───── */
struct dres { struct kopf k; HRESULT hr; wchar_t text[400]; };
static void* dres_vt[48];
static HRESULT WINAPI dres_qi(struct kopf* k, const GUID* i, void** p) { return qi_eins(k, i, p, &IID_IDeploymentResult_); }
static HRESULT WINAPI dres_Text(struct dres* d, HSTRG* h) { return hs(d->text, h); }
static HRESULT WINAPI dres_Activity(struct dres* d, GUID* g) { (void)d; if (g) memset(g, 0, sizeof *g); return S_OK; }
static HRESULT WINAPI dres_Code(struct dres* d, HRESULT* h) { if (h) *h = d->hr; return S_OK; }

struct aop { struct kopf k; struct kopf info; struct dres* res; void* fertig_h; void* fort_h; };
static void* aop_vt[48]; static void* ainfo_vt[48];
static void aop_frei(struct kopf* k) {
    struct aop* a = (struct aop*)k;
    if (a->res) k_Release(&a->res->k);
    if (a->fertig_h) ((IUnknown*)a->fertig_h)->lpVtbl->Release((IUnknown*)a->fertig_h);
    if (a->fort_h) ((IUnknown*)a->fort_h)->lpVtbl->Release((IUnknown*)a->fort_h);
    HeapFree(GetProcessHeap(), 0, a);
}
static HRESULT WINAPI aop_qi(struct kopf* k, const GUID* i, void** p) {
    struct aop* a = (struct aop*)(k->basis ? k->basis : k);
    if (!p) return E_POINTER;
    if (IsEqualGUID(i, &IID_IAsyncInfo_)) { *p = &a->info; k_AddRef(&a->k); return S_OK; }
    if (basis_iid(i)) { *p = &a->k; k_AddRef(&a->k); return S_OK; }
    /* IAsyncOperationWithProgress<DeploymentResult, DeploymentProgress> hat eine abgeleitete IID: jede andere Anfrage
     * auf dem Hauptobjekt wird mit diesem selbst beantwortet, wenn sie nicht IAsyncInfo ist (Spur zur Kontrolle). */
    iid_spur("AsyncOperation (angenommen)", i);
    *p = &a->k; k_AddRef(&a->k); return S_OK;
}
static int aop_status(struct aop* a) { return SUCCEEDED(a->res->hr) ? 1 : 3; }   /* Completed / Error */
static HRESULT WINAPI aop_putProgress(struct aop* a, void* h) {
    if (h) ((IUnknown*)h)->lpVtbl->AddRef((IUnknown*)h);
    if (a->fort_h) ((IUnknown*)a->fort_h)->lpVtbl->Release((IUnknown*)a->fort_h);
    a->fort_h = h; return S_OK;
}
static HRESULT WINAPI aop_getProgress(struct aop* a, void** h) { if (!h) return E_POINTER; *h = a->fort_h; if (a->fort_h) ((IUnknown*)a->fort_h)->lpVtbl->AddRef((IUnknown*)a->fort_h); return S_OK; }
static HRESULT WINAPI aop_putCompleted(struct aop* a, void* h) {
    if (!h) return E_POINTER;
    ((IUnknown*)h)->lpVtbl->AddRef((IUnknown*)h);
    if (a->fertig_h) ((IUnknown*)a->fertig_h)->lpVtbl->Release((IUnknown*)a->fertig_h);
    a->fertig_h = h;
    /* schon fertig: sofort melden. Invoke(asyncInfo, status) ist Platz 3 des Delegaten */
    typedef HRESULT (WINAPI* inv_fn)(void*, void*, int);
    inv_fn f = (inv_fn)(*(void***)h)[3];
    f(h, a, aop_status(a));
    return S_OK;
}
static HRESULT WINAPI aop_getCompleted(struct aop* a, void** h) { if (!h) return E_POINTER; *h = a->fertig_h; if (a->fertig_h) ((IUnknown*)a->fertig_h)->lpVtbl->AddRef((IUnknown*)a->fertig_h); return S_OK; }
static HRESULT WINAPI aop_GetResults(struct aop* a, void** r) { if (!r) return E_POINTER; *r = a->res; k_AddRef(&a->res->k); return S_OK; }
static HRESULT WINAPI ai_Id(struct kopf* k, UINT32* id) { (void)k; if (id) *id = 1; return S_OK; }
static HRESULT WINAPI ai_Status(struct kopf* k, int* s) { if (s) *s = aop_status((struct aop*)k->basis); return S_OK; }
static HRESULT WINAPI ai_Error(struct kopf* k, HRESULT* h) { if (h) *h = ((struct aop*)k->basis)->res->hr; return S_OK; }
static HRESULT WINAPI ai_Nichts(struct kopf* k) { (void)k; return S_OK; }

static HRESULT aop_fertig(HRESULT hr, const wchar_t* text, void** out) {
    if (!out) return E_POINTER;
    *out = 0;
    if (!aop_vt[0]) {
        void* m[] = { aop_putProgress, aop_getProgress, aop_putCompleted, aop_getCompleted, aop_GetResults };
        vt_fuellen(aop_vt, aop_qi, m, 5, aop_frei);
        void* m2[] = { ai_Id, ai_Status, ai_Error, ai_Nichts, ai_Nichts };
        vt_fuellen(ainfo_vt, aop_qi, m2, 5, 0);
        void* m3[] = { dres_Text, dres_Activity, dres_Code };
        vt_fuellen(dres_vt, dres_qi, m3, 3, frei_einfach);
    }
    struct aop* a = neu(sizeof *a); struct dres* d = neu(sizeof *d);
    if (!a || !d) return E_OUTOFMEMORY;
    d->k.vt = dres_vt; d->k.ref = 1; d->k.name = "Windows.Management.Deployment.DeploymentResult"; d->hr = hr; wcsncpy(d->text, text ? text : L"", 399);
    a->k.vt = aop_vt; a->k.ref = 1; a->k.name = "AsyncOperationWithProgress<DeploymentResult>";
    a->info.vt = ainfo_vt; a->info.name = "IAsyncInfo"; a->info.basis = &a->k;
    a->res = d;
    *out = a;
    { char t[600]; snprintf(t, sizeof t, "[winrt] Vorgang fertig: %08lX %ls\n", (unsigned long)hr, d->text); OutputDebugStringA(t); }
    return S_OK;
}

/* ───── Package / PackageId / Ordner / Listen ───── */
struct pid_o { struct kopf k; struct paket p; };
struct pkg_o { struct kopf k; struct pid_o* id; };
struct ordner_o { struct kopf k; struct kopf item; wchar_t pfad[MAX_PATH]; };
struct liste_o { struct kopf k; int n; struct pkg_o* e[64]; };
struct iter_o { struct kopf k; struct liste_o* l; int pos; };
static void* pid_vt[48]; static void* pkg_vt[48]; static void* ord_vt[48]; static void* orditem_vt[48]; static void* liste_vt[48]; static void* iter_vt[48]; static void* vv_vt[48];
static HRESULT WINAPI pid_qi(struct kopf* k, const GUID* i, void** p) { return qi_eins(k, i, p, &IID_IPackageId_); }
static HRESULT WINAPI pid_Name(struct pid_o* o, HSTRG* h) { return hs(o->p.name, h); }
static HRESULT WINAPI pid_Version(struct pid_o* o, UINT16* v) { if (v) memcpy(v, o->p.v, 8); return S_OK; }
static HRESULT WINAPI pid_Arch(struct pid_o* o, int* a) { if (a) *a = o->p.arch_nr; return S_OK; }
static HRESULT WINAPI pid_Res(struct pid_o* o, HSTRG* h) { (void)o; return hs(L"", h); }
static HRESULT WINAPI pid_Pub(struct pid_o* o, HSTRG* h) { return hs(o->p.publisher, h); }
static HRESULT WINAPI pid_PubId(struct pid_o* o, HSTRG* h) { return hs(o->p.pubid, h); }
static HRESULT WINAPI pid_Full(struct pid_o* o, HSTRG* h) { return hs(o->p.voll, h); }
static HRESULT WINAPI pid_Fam(struct pid_o* o, HSTRG* h) { return hs(o->p.familie, h); }
static void pkg_frei(struct kopf* k) { struct pkg_o* o = (struct pkg_o*)k; if (o->id) k_Release(&o->id->k); HeapFree(GetProcessHeap(), 0, o); }
static HRESULT WINAPI pkg_qi(struct kopf* k, const GUID* i, void** p) { return qi_eins(k, i, p, &IID_IPackage_); }
static HRESULT WINAPI pkg_Id(struct pkg_o* o, void** r) { if (!r) return E_POINTER; *r = o->id; k_AddRef(&o->id->k); return S_OK; }
static HRESULT WINAPI ord_qi(struct kopf* k, const GUID* i, void** p) {
    struct ordner_o* o = (struct ordner_o*)(k->basis ? k->basis : k);
    if (p && IsEqualGUID(i, &IID_IStorageItem_)) { *p = &o->item; k_AddRef(&o->k); return S_OK; }
    if (p && basis_iid(i)) { *p = &o->k; k_AddRef(&o->k); return S_OK; }
    iid_spur("StorageFolder", i); if (p) *p = 0; return E_NOINTERFACE;
}
static HRESULT WINAPI ord_Name(struct kopf* k, HSTRG* h) { struct ordner_o* o = (struct ordner_o*)k->basis; const wchar_t* b = wcsrchr(o->pfad, L'\\'); return hs(b ? b + 1 : o->pfad, h); }
static HRESULT WINAPI ord_Path(struct kopf* k, HSTRG* h) { return hs(((struct ordner_o*)k->basis)->pfad, h); }
static HRESULT WINAPI pkg_Ort(struct pkg_o* o, void** r) {
    if (!r) return E_POINTER;
    struct ordner_o* f = neu(sizeof *f); if (!f) return E_OUTOFMEMORY;
    f->k.vt = ord_vt; f->k.ref = 1; f->k.name = "Windows.Storage.StorageFolder";
    f->item.vt = orditem_vt; f->item.name = "IStorageItem"; f->item.basis = &f->k;
    wcsncpy(f->pfad, o->id->p.ordner, MAX_PATH - 1);
    *r = f; return S_OK;
}
static HRESULT WINAPI pkg_Fw(struct pkg_o* o, BYTE* b) { (void)o; if (b) *b = 0; return S_OK; }
/* leere IVectorView (Abhaengigkeiten): GetAt, get_Size, IndexOf, GetMany */
static HRESULT WINAPI vv_GetAt(struct kopf* k, UINT32 i, void** r) { (void)k; (void)i; if (r) *r = 0; return E_BOUNDS; }
static HRESULT WINAPI vv_Size(struct kopf* k, UINT32* n) { (void)k; if (n) *n = 0; return S_OK; }
static HRESULT WINAPI vv_Index(struct kopf* k, void* x, UINT32* i, BYTE* f) { (void)k; (void)x; if (i) *i = 0; if (f) *f = 0; return S_OK; }
static HRESULT WINAPI vv_Many(struct kopf* k, UINT32 s, UINT32 c, void** it, UINT32* n) { (void)k; (void)s; (void)c; (void)it; if (n) *n = 0; return S_OK; }
static HRESULT WINAPI vv_qi(struct kopf* k, const GUID* i, void** p) { if (!p) return E_POINTER; *p = k; k_AddRef(k); (void)i; return S_OK; }
static HRESULT WINAPI pkg_Deps(struct pkg_o* o, void** r) {
    (void)o; if (!r) return E_POINTER;
    struct kopf* v = neu(sizeof *v); if (!v) return E_OUTOFMEMORY;
    v->vt = vv_vt; v->ref = 1; v->name = "IVectorView<Package>"; *r = v; return S_OK;
}
static struct pkg_o* pkg_neu(const struct paket* p) {
    struct pkg_o* o = neu(sizeof *o); struct pid_o* d = neu(sizeof *d);
    if (!o || !d) return 0;
    d->k.vt = pid_vt; d->k.ref = 1; d->k.name = "Windows.ApplicationModel.PackageId"; d->p = *p;
    o->k.vt = pkg_vt; o->k.ref = 1; o->k.name = "Windows.ApplicationModel.Package"; o->id = d;
    return o;
}
static void liste_frei(struct kopf* k) { struct liste_o* l = (struct liste_o*)k; for (int i = 0; i < l->n; i++) k_Release(&l->e[i]->k); HeapFree(GetProcessHeap(), 0, l); }
static HRESULT WINAPI it_Current(struct iter_o* it, void** r) {
    if (!r) return E_POINTER;
    if (it->pos >= it->l->n) { *r = 0; return E_BOUNDS; }
    *r = it->l->e[it->pos]; k_AddRef(&it->l->e[it->pos]->k); return S_OK;
}
static HRESULT WINAPI it_Has(struct iter_o* it, BYTE* b) { if (b) *b = it->pos < it->l->n; return S_OK; }
static HRESULT WINAPI it_Next(struct iter_o* it, BYTE* b) { if (it->pos < it->l->n) it->pos++; if (b) *b = it->pos < it->l->n; return S_OK; }
static HRESULT WINAPI it_Many(struct iter_o* it, UINT32 cap, void** items, UINT32* n) {
    UINT32 k = 0; while (k < cap && it->pos < it->l->n) { items[k] = it->l->e[it->pos]; k_AddRef(&it->l->e[it->pos]->k); k++; it->pos++; }
    if (n) *n = k; return S_OK;
}
static void iter_frei(struct kopf* k) { struct iter_o* it = (struct iter_o*)k; k_Release(&it->l->k); HeapFree(GetProcessHeap(), 0, it); }
static HRESULT WINAPI liste_First(struct liste_o* l, void** r) {
    if (!r) return E_POINTER;
    struct iter_o* it = neu(sizeof *it); if (!it) return E_OUTOFMEMORY;
    it->k.vt = iter_vt; it->k.ref = 1; it->k.name = "IIterator<Package>"; it->l = l; k_AddRef(&l->k);
    *r = it; return S_OK;
}
static void obj_tabellen(void) {
    if (pid_vt[0]) return;
    void* a[] = { pid_Name, pid_Version, pid_Arch, pid_Res, pid_Pub, pid_PubId, pid_Full, pid_Fam }; vt_fuellen(pid_vt, pid_qi, a, 8, frei_einfach);
    void* b[] = { pkg_Id, pkg_Ort, pkg_Fw, pkg_Deps }; vt_fuellen(pkg_vt, pkg_qi, b, 4, pkg_frei);
    vt_fuellen(ord_vt, ord_qi, 0, 0, frei_einfach);
    void* c[] = { 0, 0, 0, 0, 0, ord_Name, ord_Path }; vt_fuellen(orditem_vt, ord_qi, c, 7, 0);
    void* d[] = { liste_First }; vt_fuellen(liste_vt, vv_qi, d, 1, liste_frei);
    void* e[] = { it_Current, it_Has, it_Next, it_Many }; vt_fuellen(iter_vt, vv_qi, e, 4, iter_frei);
    void* f[] = { vv_GetAt, vv_Size, vv_Index, vv_Many }; vt_fuellen(vv_vt, vv_qi, f, 4, frei_einfach);
}
/* Liste nach Name/Herausgeber (0 = alle) bzw. Familienname bzw. vollem Namen */
static HRESULT liste_bauen(const wchar_t* name, const wchar_t* pub, const wchar_t* familie, const wchar_t* voll, void** out) {
    if (!out) return E_POINTER;
    obj_tabellen();
    struct liste_o* l = neu(sizeof *l); if (!l) return E_OUTOFMEMORY;
    l->k.vt = liste_vt; l->k.ref = 1; l->k.name = "IIterable<Package>";
    struct paket* ps = neu(sizeof(struct paket) * 64); int n = ps ? pakete_suchen(ps, 64) : 0;
    for (int i = 0; i < n && l->n < 64; i++) {
        if (name && *name && w_ici(name, ps[i].name)) continue;
        if (pub && *pub && wcscmp(pub, ps[i].publisher)) continue;
        if (familie && *familie && w_ici(familie, ps[i].familie)) continue;
        if (voll && *voll && w_ici(voll, ps[i].voll)) continue;
        struct pkg_o* o = pkg_neu(&ps[i]); if (o) l->e[l->n++] = o;
    }
    if (ps) HeapFree(GetProcessHeap(), 0, ps);
    { char t[300]; snprintf(t, sizeof t, "[winrt] Pakete gesucht (%ls/%ls/%ls): %d\n", name ? name : L"", familie ? familie : L"", voll ? voll : L"", l->n); OutputDebugStringA(t); }
    *out = l; return S_OK;
}
static HRESULT einzeln(const wchar_t* voll, void** out) {
    void* l = 0; HRESULT hr = liste_bauen(0, 0, 0, voll, &l); if (FAILED(hr)) return hr;
    struct liste_o* li = l; *out = 0;
    if (li->n) { *out = li->e[0]; k_AddRef(&li->e[0]->k); }
    k_Release(&li->k);
    return S_OK;
}

/* ───── PackageManager ───── */
struct pm { struct kopf k; struct kopf f2, f6, f8; };
static void* pm_vt[48]; static void* pm2_vt[48]; static void* pm6_vt[48]; static void* pm8_vt[48];
static HRESULT WINAPI pm_qi(struct kopf* k, const GUID* i, void** p) {
    struct pm* m = (struct pm*)(k->basis ? k->basis : k);
    if (!p) return E_POINTER;
    if (basis_iid(i) || IsEqualGUID(i, &IID_IPackageManager_)) { *p = &m->k; }
    else if (IsEqualGUID(i, &IID_IPackageManager2_)) *p = &m->f2;
    else if (IsEqualGUID(i, &IID_IPackageManager6_)) *p = &m->f6;
    else if (IsEqualGUID(i, &IID_IPackageManager8_)) *p = &m->f8;
    else { iid_spur("PackageManager", i); *p = 0; return E_NOINTERFACE; }
    k_AddRef(&m->k); return S_OK;
}
static HRESULT installieren_async(void* uri, void** op) {
    wchar_t pfad[MAX_PATH], text[400]; uri_zu_pfad(uri, pfad, MAX_PATH);
    { char t[400]; snprintf(t, sizeof t, "[winrt] AddPackage %ls\n", pfad); OutputDebugStringA(t); }
    HRESULT hr = msix_installieren(pfad, text, 400);
    return aop_fertig(hr, text, op);
}
static HRESULT WINAPI pm_Add(struct kopf* k, void* uri, void* deps, int opt, void** op) { (void)k; (void)deps; (void)opt; return installieren_async(uri, op); }
static HRESULT WINAPI pm_Stage(struct kopf* k, void* uri, void* deps, void** op) { (void)k; (void)deps; return installieren_async(uri, op); }
static HRESULT WINAPI pm_Register(struct kopf* k, void* uri, void* deps, int opt, void** op) { (void)k; (void)uri; (void)deps; (void)opt; return aop_fertig(S_OK, L"", op); }
static HRESULT entfernen(const wchar_t* voll, void** op) {
    struct paket* ps = neu(sizeof(struct paket) * 64); int n = ps ? pakete_suchen(ps, 64) : 0, gef = 0;
    for (int i = 0; i < n; i++) if (!w_ici(ps[i].voll, voll)) {   /* zuerst das Manifest: ab dann gilt das Paket als entfernt, auch wenn Reste bleiben */
        wchar_t m[MAX_PATH]; swprintf(m, MAX_PATH, L"%ls\\AppxManifest.xml", ps[i].ordner); DeleteFileW(m);
        ordner_loeschen(ps[i].ordner); gef = 1; }
    if (ps) HeapFree(GetProcessHeap(), 0, ps);
    return aop_fertig(gef ? S_OK : (HRESULT)0x80073CF1, gef ? L"" : L"Paket nicht gefunden", op);   /* ERROR_INSTALL_PACKAGE_NOT_FOUND */
}
static HRESULT WINAPI pm_Remove(struct kopf* k, HSTRG n, void** op) { (void)k; return entfernen(hraw(n), op); }
static HRESULT WINAPI pm_FindAll(struct kopf* k, void** r) { (void)k; return liste_bauen(0, 0, 0, 0, r); }
static HRESULT WINAPI pm_FindSid(struct kopf* k, HSTRG sid, void** r) { (void)k; (void)sid; return liste_bauen(0, 0, 0, 0, r); }
static HRESULT WINAPI pm_FindNP(struct kopf* k, HSTRG n, HSTRG p, void** r) { (void)k; return liste_bauen(hraw(n), hraw(p), 0, 0, r); }
static HRESULT WINAPI pm_FindSidNP(struct kopf* k, HSTRG sid, HSTRG n, HSTRG p, void** r) { (void)k; (void)sid; return liste_bauen(hraw(n), hraw(p), 0, 0, r); }
static HRESULT WINAPI pm_FindUsers(struct kopf* k, HSTRG n, void** r) { (void)k; (void)n; obj_tabellen(); struct liste_o* l = neu(sizeof *l); if (!l) return E_OUTOFMEMORY; l->k.vt = liste_vt; l->k.ref = 1; l->k.name = "IIterable<PackageUserInformation>"; *r = l; return S_OK; }
static HRESULT WINAPI pm_SetState(struct kopf* k, HSTRG n, int s) { (void)k; (void)n; (void)s; return S_OK; }
static HRESULT WINAPI pm_FindFull(struct kopf* k, HSTRG n, void** r) { (void)k; return einzeln(hraw(n), r); }
static HRESULT WINAPI pm_Cleanup(struct kopf* k, HSTRG n, HSTRG sid, void** op) { (void)k; (void)n; (void)sid; return aop_fertig(S_OK, L"", op); }
static HRESULT WINAPI pm_FindFam(struct kopf* k, HSTRG f, void** r) { (void)k; return liste_bauen(0, 0, hraw(f), 0, r); }
static HRESULT WINAPI pm_FindSidFam(struct kopf* k, HSTRG sid, HSTRG f, void** r) { (void)k; (void)sid; return liste_bauen(0, 0, hraw(f), 0, r); }
static HRESULT WINAPI pm_FindSidFull(struct kopf* k, HSTRG sid, HSTRG n, void** r) { (void)k; (void)sid; return einzeln(hraw(n), r); }
/* IPackageManager2 */
static HRESULT WINAPI pm2_RemoveOpt(struct kopf* k, HSTRG n, int opt, void** op) { (void)k; (void)opt; return entfernen(hraw(n), op); }
static HRESULT WINAPI pm2_StageOpt(struct kopf* k, void* uri, void* deps, int opt, void** op) { (void)k; (void)deps; (void)opt; return installieren_async(uri, op); }
static HRESULT WINAPI pm2_RegFull(struct kopf* k, HSTRG n, void* deps, int opt, void** op) { (void)k; (void)n; (void)deps; (void)opt; return aop_fertig(S_OK, L"", op); }
static HRESULT WINAPI pm2_FindT(struct kopf* k, int t, void** r) { (void)k; (void)t; return liste_bauen(0, 0, 0, 0, r); }
static HRESULT WINAPI pm2_FindSidT(struct kopf* k, HSTRG s, int t, void** r) { (void)k; (void)s; (void)t; return liste_bauen(0, 0, 0, 0, r); }
static HRESULT WINAPI pm2_FindNPT(struct kopf* k, HSTRG n, HSTRG p, int t, void** r) { (void)k; (void)t; return liste_bauen(hraw(n), hraw(p), 0, 0, r); }
static HRESULT WINAPI pm2_FindSidNPT(struct kopf* k, HSTRG s, HSTRG n, HSTRG p, int t, void** r) { (void)k; (void)s; (void)t; return liste_bauen(hraw(n), hraw(p), 0, 0, r); }
static HRESULT WINAPI pm2_FindFamT(struct kopf* k, HSTRG f, int t, void** r) { (void)k; (void)t; return liste_bauen(0, 0, hraw(f), 0, r); }
static HRESULT WINAPI pm2_FindSidFamT(struct kopf* k, HSTRG s, HSTRG f, int t, void** r) { (void)k; (void)s; (void)t; return liste_bauen(0, 0, hraw(f), 0, r); }
static HRESULT WINAPI pm2_StageUser(struct kopf* k, HSTRG n, void** op) { (void)k; (void)n; return aop_fertig(S_OK, L"", op); }
/* IPackageManager6 Platz 6: ProvisionPackageForAllUsersAsync(Familienname); IPackageManager8 Platz 6: Deprovision... */
static HRESULT WINAPI pm6_Provision(struct kopf* k, HSTRG f, void** op) { (void)k; spur("PackageManager6", "Provision (ohne Wirkung)", 0); (void)f; return aop_fertig(S_OK, L"", op); }
static HRESULT WINAPI pm8_Deprovision(struct kopf* k, HSTRG f, void** op) { (void)k; spur("PackageManager8", "Deprovision (ohne Wirkung)", 0); (void)f; return aop_fertig(S_OK, L"", op); }

static void pm_tabellen(void) {
    if (pm_vt[0]) return;
    void* a[] = { pm_Add, pm_Add /* Update */, pm_Remove, pm_Stage, pm_Register, pm_FindAll, pm_FindSid, pm_FindNP, pm_FindSidNP, pm_FindUsers,
                  pm_SetState, pm_FindFull, pm_Cleanup, pm_FindFam, pm_FindSidFam, pm_FindSidFull };
    vt_fuellen(pm_vt, pm_qi, a, 16, frei_einfach);
    void* b[] = { pm2_RemoveOpt, pm2_StageOpt, pm2_RegFull, pm2_FindT, pm2_FindSidT, pm2_FindNPT, pm2_FindSidNPT, pm2_FindFamT, pm2_FindSidFamT, pm2_StageUser };
    vt_fuellen(pm2_vt, pm_qi, b, 10, 0);
    void* c[] = { pm6_Provision }; vt_fuellen(pm6_vt, pm_qi, c, 1, 0);
    void* d[] = { pm8_Deprovision }; vt_fuellen(pm8_vt, pm_qi, d, 1, 0);
}


/* ───── Windows.Foundation.PropertyValue (Boxing von Werten) und LimitedAccessFeatures ─────
 * IPropertyValueStatics erzeugt Objekte, die IPropertyValue und IReference<T> (bool, Int32, UInt32, Int64, Double, String) anbieten. */
static const GUID IID_IPropertyValue_ = { 0x4BD682DD, 0x7554, 0x40E9, { 0x9A, 0x9B, 0x82, 0x65, 0x4E, 0xDE, 0x7E, 0x62 } };
static const GUID IID_IPVStatics_ = { 0x629BDBC8, 0xD932, 0x4FF4, { 0x96, 0xB9, 0x8D, 0x96, 0xC5, 0xC1, 0xE8, 0x58 } };
static const GUID IID_IRef_bool_ = { 0x3C00FD60, 0x2950, 0x5939, { 0xA2, 0x1A, 0x2D, 0x12, 0xC5, 0xA0, 0x1B, 0x8A } };
static const GUID IID_IRef_i32_ = { 0x548CEFBD, 0xBC8A, 0x5FA0, { 0x8D, 0xF2, 0x95, 0x74, 0x40, 0xFC, 0x8B, 0xF4 } };
static const GUID IID_IRef_u32_ = { 0x513EF3AF, 0xE784, 0x5325, { 0xA9, 0x1E, 0x97, 0xC2, 0xB8, 0x11, 0x1C, 0xF3 } };
static const GUID IID_IRef_i64_ = { 0x4DDA9E24, 0xE69F, 0x5C6A, { 0xA0, 0xA6, 0x93, 0x42, 0x73, 0x65, 0xAF, 0x2A } };
static const GUID IID_IRef_dbl_ = { 0x2F2D6C29, 0x5473, 0x5F3E, { 0x92, 0xE7, 0x96, 0x57, 0x2B, 0xB9, 0x90, 0xE2 } };
static const GUID IID_IRef_str_ = { 0xFD416DFB, 0x2A07, 0x52EB, { 0xAA, 0xE3, 0xDF, 0xCE, 0x14, 0x11, 0x6C, 0x05 } };
enum { PV_U8 = 1, PV_I16, PV_U16, PV_I32, PV_U32, PV_I64, PV_U64, PV_F32, PV_F64, PV_C16, PV_BOOL, PV_STR };
struct pv { struct kopf k; struct kopf f_pv, f_ref; int typ; long long i; double d; HSTRG str; };
static void* pv_vt[48], *pvp_vt[48], *pvr_vt[48];
static int pv_gleich(const GUID* a, const GUID* b) { return IsEqualGUID(a, b); }
static HRESULT WINAPI pv_qi(struct kopf* k, const GUID* i, void** p) {
    struct pv* o = (struct pv*)(k->basis ? k->basis : k); if (!p) return E_POINTER;
    if (basis_iid(i)) { *p = &o->k; k_AddRef(&o->k); return S_OK; }
    if (pv_gleich(i, &IID_IPropertyValue_)) { *p = &o->f_pv; k_AddRef(&o->k); return S_OK; }
    if ((o->typ == PV_BOOL && pv_gleich(i, &IID_IRef_bool_)) || (o->typ == PV_I32 && pv_gleich(i, &IID_IRef_i32_)) || (o->typ == PV_U32 && pv_gleich(i, &IID_IRef_u32_)) ||
        (o->typ == PV_I64 && pv_gleich(i, &IID_IRef_i64_)) || (o->typ == PV_F64 && pv_gleich(i, &IID_IRef_dbl_)) || (o->typ == PV_STR && pv_gleich(i, &IID_IRef_str_))) { *p = &o->f_ref; k_AddRef(&o->k); return S_OK; }
    iid_spur("PropertyValue", i); *p = 0; return E_NOINTERFACE;
}
static void pv_frei(struct kopf* k) { struct pv* o = (struct pv*)k; if (o->str) w95_WindowsDeleteString(o->str); HeapFree(GetProcessHeap(), 0, o); }
static struct pv* PV(struct kopf* k) { return (struct pv*)(k->basis ? k->basis : k); }
static double pv_zahl(struct pv* o) { return o->typ == PV_F32 || o->typ == PV_F64 ? o->d : (double)o->i; }
static HRESULT WINAPI pvp_Type(struct kopf* k, int* t) { if (!t) return E_POINTER; *t = PV(k)->typ; return S_OK; }
static HRESULT WINAPI pvp_Numeric(struct kopf* k, BOOL* b) { int t = PV(k)->typ; if (!b) return E_POINTER; *b = t != PV_BOOL && t != PV_STR && t != PV_C16; return S_OK; }
#define PVG(name, ty, expr) static HRESULT WINAPI pvp_##name(struct kopf* k, ty* r) { struct pv* o = PV(k); if (!r) return E_POINTER; if (o->typ == PV_STR || o->typ == PV_BOOL) return (HRESULT)0x80004001; (void)o; *r = (ty)(expr); return S_OK; }
PVG(U8, UINT8, pv_zahl(o)) PVG(I16, INT16, pv_zahl(o)) PVG(U16, UINT16, pv_zahl(o)) PVG(I32, INT32, pv_zahl(o)) PVG(U32, UINT32, pv_zahl(o)) PVG(I64, INT64, o->typ >= PV_F32 && o->typ <= PV_F64 ? (long long)o->d : o->i) PVG(U64, UINT64, o->typ >= PV_F32 && o->typ <= PV_F64 ? (long long)o->d : o->i) PVG(F32, float, pv_zahl(o)) PVG(F64, double, pv_zahl(o))
static HRESULT WINAPI pvp_C16(struct kopf* k, wchar_t* r) { struct pv* o = PV(k); if (!r || o->typ != PV_C16) return (HRESULT)0x80004001; *r = (wchar_t)o->i; return S_OK; }
static HRESULT WINAPI pvp_Bool(struct kopf* k, BOOL* r) { struct pv* o = PV(k); if (!r) return E_POINTER; if (o->typ != PV_BOOL) return (HRESULT)0x80004001; *(UINT8*)r = (UINT8)(o->i != 0); return S_OK; }
static HRESULT WINAPI pvp_Str(struct kopf* k, HSTRG* r) { struct pv* o = PV(k); if (!r) return E_POINTER; if (o->typ != PV_STR) return (HRESULT)0x80004001; return w95_WindowsDuplicateString(o->str, r); }
static HRESULT WINAPI pvr_Bool(struct kopf* k, UINT8* r) { if (!r) return E_POINTER; *r = (UINT8)(PV(k)->i != 0); return S_OK; }
static HRESULT WINAPI pvr_I32(struct kopf* k, INT32* r) { if (!r) return E_POINTER; *r = (INT32)PV(k)->i; return S_OK; }
static HRESULT WINAPI pvr_I64(struct kopf* k, INT64* r) { if (!r) return E_POINTER; *r = PV(k)->i; return S_OK; }
static HRESULT WINAPI pvr_Dbl(struct kopf* k, double* r) { if (!r) return E_POINTER; *r = pv_zahl(PV(k)); return S_OK; }
static HRESULT WINAPI pvr_Str(struct kopf* k, HSTRG* r) { if (!r) return E_POINTER; return w95_WindowsDuplicateString(PV(k)->str, r); }
static void pv_tabellen(void) {
    if (pv_vt[0]) return;
    vt_fuellen(pv_vt, pv_qi, 0, 0, pv_frei);
    void* b[] = { pvp_Type, pvp_Numeric, pvp_U8, pvp_I16, pvp_U16, pvp_I32, pvp_U32, pvp_I64, pvp_U64, pvp_F32, pvp_F64, pvp_C16, pvp_Bool, pvp_Str };
    vt_fuellen(pvp_vt, pv_qi, b, 14, 0);
    vt_fuellen(pvr_vt, pv_qi, 0, 0, 0);
}
static HRESULT pv_neu(int typ, long long i, double d, HSTRG str, void** out) {
    if (!out) return E_POINTER; pv_tabellen();
    struct pv* o = neu(sizeof *o); if (!o) return E_OUTOFMEMORY;
    o->k.vt = pv_vt; o->k.ref = 1; o->k.name = "Windows.Foundation.PropertyValue";
    o->f_pv.vt = pvp_vt; o->f_pv.name = "IPropertyValue"; o->f_pv.basis = &o->k;
    o->f_ref.vt = pvr_vt; o->f_ref.name = "IReference"; o->f_ref.basis = &o->k;
    switch (typ) { case PV_BOOL: pvr_vt[6] = (void*)pvr_Bool; break; case PV_I32: case PV_U32: pvr_vt[6] = (void*)pvr_I32; break; case PV_I64: pvr_vt[6] = (void*)pvr_I64; break; case PV_F64: pvr_vt[6] = (void*)pvr_Dbl; break; case PV_STR: pvr_vt[6] = (void*)pvr_Str; break; }
    o->typ = typ; o->i = i; o->d = d; if (str) w95_WindowsDuplicateString(str, &o->str); *out = &o->k; return S_OK;
}
#define PVC(name, typ, ty, ie, de) static HRESULT WINAPI pvs_##name(struct kopf* k, ty v, void** out) { (void)k; return pv_neu(typ, ie, de, 0, out); }
PVC(U8, PV_U8, UINT8, v, 0) PVC(I16, PV_I16, INT16, v, 0) PVC(U16, PV_U16, UINT16, v, 0) PVC(I32, PV_I32, INT32, v, 0) PVC(U32, PV_U32, UINT32, v, 0) PVC(I64, PV_I64, INT64, v, 0) PVC(U64, PV_U64, UINT64, (long long)v, 0)
PVC(F32, PV_F32, float, 0, v) PVC(F64, PV_F64, double, 0, v) PVC(C16, PV_C16, wchar_t, v, 0)
static HRESULT WINAPI pvs_Bool(struct kopf* k, UINT8 v, void** out) { (void)k; return pv_neu(PV_BOOL, v != 0, 0, 0, out); }
static HRESULT WINAPI pvs_Str(struct kopf* k, HSTRG v, void** out) { (void)k; return pv_neu(PV_STR, 0, 0, v, out); }
static HRESULT WINAPI pvs_Empty(struct kopf* k, void** out) { (void)k; if (!out) return E_POINTER; *out = 0; return S_OK; }
static void* pvs_vt[48]; static struct kopf g_pvs;
static HRESULT WINAPI pvs_qi(struct kopf* k, const GUID* i, void** p) { return qi_eins(k, i, p, &IID_IPVStatics_); }

/* LimitedAccessFeatures: es gibt keine freigeschalteten Funktionen -> Status "nicht verfuegbar" (0) */
struct lafr { struct kopf k; };
static void* lafr_vt[48], *laf_vt[48]; static struct kopf g_laf;
static HRESULT WINAPI lafr_qi(struct kopf* k, const GUID* i, void** p) { if (!p) return E_POINTER; if (basis_iid(i)) { *p = k; k_AddRef(k); return S_OK; } iid_spur("LimitedAccessFeatureRequestResult", i); *p = k; k_AddRef(k); return S_OK; }
static HRESULT WINAPI lafr_FeatureId(struct kopf* k, HSTRG* r) { (void)k; if (!r) return E_POINTER; *r = 0; return S_OK; }
static HRESULT WINAPI lafr_Status(struct kopf* k, int* r) { (void)k; if (!r) return E_POINTER; *r = 0; return S_OK; }
static HRESULT WINAPI lafr_Date(struct kopf* k, void** r) { (void)k; if (!r) return E_POINTER; *r = 0; return S_OK; }
static HRESULT WINAPI laf_qi(struct kopf* k, const GUID* i, void** p) { if (!p) return E_POINTER; *p = k; k_AddRef(k); if (!basis_iid(i)) iid_spur("LimitedAccessFeatures", i); return S_OK; }
static HRESULT WINAPI laf_Try(struct kopf* k, HSTRG id, HSTRG tok, HSTRG att, void** r) {
    (void)k; (void)id; (void)tok; (void)att; if (!r) return E_POINTER;
    if (!lafr_vt[0]) { void* m[] = { lafr_FeatureId, lafr_Status, lafr_Date }; vt_fuellen(lafr_vt, lafr_qi, m, 3, frei_einfach); }
    struct lafr* o = neu(sizeof *o); if (!o) return E_OUTOFMEMORY; o->k.vt = lafr_vt; o->k.ref = 1; o->k.name = "LimitedAccessFeatureRequestResult"; *r = o; return S_OK;
}
static HRESULT WINAPI laf_Check(struct kopf* k, HSTRG id, void** r) { return laf_Try(k, id, 0, 0, r); }


/* ───── Windows.System.DispatcherQueue (CoreMessaging) ─────
 * Jede Steuerung besitzt einen eigenen Arbeits-Thread, der eingereihte DispatcherQueueHandler nacheinander aufruft.
 * Auch fuer "aktueller Thread" (Typ 2) wird ein eigener Thread benutzt: HasThreadAccess gilt dann nur fuer diesen Thread. */
static const GUID IID_IDQCtl_ = { 0x22F34E66, 0x50DB, 0x4E36, { 0xA9, 0x8D, 0x61, 0xC0, 0x1B, 0x38, 0x4D, 0x20 } };
static const GUID IID_IDQ_ = { 0x603E88E4, 0xA338, 0x4FFE, { 0xA4, 0x57, 0xA5, 0xCF, 0x9C, 0xEB, 0x89, 0x9B } };
struct dq_item { struct dq_item* next; void* handler; };
struct dq { struct kopf k; struct kopf f_q, f_q2; struct kopf* ctl; CRITICAL_SECTION cs; HANDLE ev, th; DWORD tid; struct dq_item *kopf_, *ende; volatile int stop; };
static void* dqc_vt[48], *dq_vt[48], *dq2_vt[48];
static struct dq* DQ(struct kopf* k) { return (struct dq*)(k->basis ? k->basis : k); }
static DWORD WINAPI dq_thread(void* arg) {
    struct dq* d = (struct dq*)arg;
    for (;;) {
        WaitForSingleObject(d->ev, INFINITE);
        for (;;) {
            EnterCriticalSection(&d->cs); struct dq_item* it = d->kopf_; if (it) { d->kopf_ = it->next; if (!d->kopf_) d->ende = 0; } LeaveCriticalSection(&d->cs);
            if (!it) break;
            void** h = (void**)it->handler; ((HRESULT(WINAPI*)(void*))((void**)*h)[3])(h);   /* Invoke */
            ((ULONG(WINAPI*)(void*))((void**)*h)[2])(h);                                       /* Release */
            HeapFree(GetProcessHeap(), 0, it);
        }
        if (d->stop) break;
    }
    return 0;
}
static HRESULT WINAPI dq_qi(struct kopf* k, const GUID* i, void** p) {
    struct dq* d = DQ(k); if (!p) return E_POINTER;
    if (basis_iid(i)) { *p = &d->k; k_AddRef(&d->k); return S_OK; }
    if (IsEqualGUID(i, &IID_IDQCtl_)) { *p = &d->k; k_AddRef(&d->k); return S_OK; }
    if (IsEqualGUID(i, &IID_IDQ_)) { *p = &d->f_q; k_AddRef(&d->k); return S_OK; }
    iid_spur("DispatcherQueue", i); *p = &d->f_q2; k_AddRef(&d->k); return S_OK;   /* IDispatcherQueue2 (HasThreadAccess) o. a. */
}
static void dq_frei(struct kopf* k) { struct dq* d = (struct dq*)k; d->stop = 1; SetEvent(d->ev); WaitForSingleObject(d->th, 2000); CloseHandle(d->th); CloseHandle(d->ev); DeleteCriticalSection(&d->cs); HeapFree(GetProcessHeap(), 0, d); }
static HRESULT WINAPI dqc_get_Queue(struct kopf* k, void** r) { struct dq* d = DQ(k); if (!r) return E_POINTER; *r = &d->f_q; k_AddRef(&d->k); return S_OK; }
static HRESULT WINAPI dqc_Shutdown(struct kopf* k, void** r) { (void)k; if (r) *r = 0; return S_OK; }
static HRESULT dq_einreihen(struct dq* d, void* h, BYTE* ok) {
    if (!h) return E_POINTER; struct dq_item* it = neu(sizeof *it); if (!it) return E_OUTOFMEMORY;
    ((ULONG(WINAPI*)(void*))((void**)*(void**)h)[1])(h); it->handler = h;
    EnterCriticalSection(&d->cs); if (d->ende) d->ende->next = it; else d->kopf_ = it; d->ende = it; LeaveCriticalSection(&d->cs); SetEvent(d->ev);
    if (ok) *ok = 1; return S_OK;
}
static HRESULT WINAPI dq_TryEnqueue(struct kopf* k, void* h, BYTE* ok) { return dq_einreihen(DQ(k), h, ok); }
static HRESULT WINAPI dq_TryEnqueueP(struct kopf* k, int prio, void* h, BYTE* ok) { (void)prio; return dq_einreihen(DQ(k), h, ok); }
static HRESULT WINAPI dq_addEv(struct kopf* k, void* h, INT64* tok) { (void)k; (void)h; if (tok) *tok = 1; return S_OK; }
static HRESULT WINAPI dq_remEv(struct kopf* k, INT64 tok) { (void)k; (void)tok; return S_OK; }
static HRESULT WINAPI dq2_HasThreadAccess(struct kopf* k, BYTE* r) { if (!r) return E_POINTER; *r = GetCurrentThreadId() == DQ(k)->tid; return S_OK; }
HRESULT WINAPI w95_CreateDispatcherQueueController(const UINT32* opt, void** pp) {
    if (!pp) return E_POINTER; *pp = 0; if (opt && opt[0] < 12) return E_INVALIDARG;
    if (!dqc_vt[0]) {
        vt_fuellen(dqc_vt, dq_qi, (void* const[]){ dqc_get_Queue, dqc_Shutdown }, 2, dq_frei);
        vt_fuellen(dq_vt, dq_qi, (void* const[]){ 0, dq_TryEnqueue, dq_TryEnqueueP, dq_addEv, dq_remEv, dq_addEv, dq_remEv }, 7, 0);
        vt_fuellen(dq2_vt, dq_qi, (void* const[]){ dq2_HasThreadAccess }, 1, 0);
    }
    struct dq* d = neu(sizeof *d); if (!d) return E_OUTOFMEMORY;
    d->k.vt = dqc_vt; d->k.ref = 1; d->k.name = "Windows.System.DispatcherQueueController";
    d->f_q.vt = dq_vt; d->f_q.name = "Windows.System.DispatcherQueue"; d->f_q.basis = &d->k;
    d->f_q2.vt = dq2_vt; d->f_q2.name = "Windows.System.IDispatcherQueue2"; d->f_q2.basis = &d->k;
    InitializeCriticalSection(&d->cs); d->ev = CreateEventW(0, FALSE, FALSE, 0);
    d->th = CreateThread(0, 0, dq_thread, d, 0, &d->tid);
    if (!d->th) { HeapFree(GetProcessHeap(), 0, d); return E_FAIL; }
    *pp = &d->k; return S_OK;
}

/* ───── Windows.Networking.Connectivity.NetworkInformation: kein Netzwerkprofil (Win95OS verwaltet keine Windows-Verbindungsprofile) ───── */
static const GUID IID_INetInfoStatics_ = { 0x5074F851, 0x950D, 0x4165, { 0x9C, 0x15, 0x36, 0x56, 0x19, 0x48, 0x1E, 0xEA } };
static void* ni_vt[48]; static struct kopf g_ni;
static HRESULT WINAPI ni_qi(struct kopf* k, const GUID* i, void** p) { return qi_eins(k, i, p, &IID_INetInfoStatics_); }
static HRESULT WINAPI ni_Null(struct kopf* k, void** r) { (void)k; if (!r) return E_POINTER; *r = 0; return S_OK; }
static HRESULT WINAPI ni_add(struct kopf* k, void* h, INT64* tok) { (void)k; (void)h; if (tok) *tok = 1; return S_OK; }
static HRESULT WINAPI ni_rem(struct kopf* k, INT64 tok) { (void)k; (void)tok; return S_OK; }

/* ───── Windows.System.UserProfile.GlobalizationPreferences: Sprachen/Region aus dem Win95OS-Gebietsschema ─────
 * Listen sind IVectorView<String> (auch als IIterable<String> abrufbar); GetAt/Size/IndexOf/First umgesetzt. */
static const GUID IID_IGlobPrefStatics_ = { 0x01BF4326, 0xED37, 0x4E96, { 0xB0, 0xE9, 0xC1, 0x34, 0x0D, 0x1E, 0xA1, 0x58 } };
static const GUID IID_IVectorViewStr_ = { 0x2F13C006, 0xA03A, 0x5F69, { 0xB0, 0x90, 0x75, 0xA4, 0x3E, 0x33, 0x42, 0x3E } };
static const GUID IID_IIterableStr_ = { 0xE2FCC7C1, 0x3BFC, 0x5A0B, { 0xB2, 0xB0, 0x72, 0xE7, 0x69, 0xD1, 0xCB, 0x7E } };
static const GUID IID_IIteratorStr_ = { 0x8C304EBB, 0x6615, 0x50A4, { 0x88, 0x29, 0x87, 0x9E, 0xCD, 0x44, 0x32, 0x36 } };
struct svec { struct kopf k; struct kopf f_it; int n; int pos; wchar_t* s[8]; };
static void* sv_vt[48], *svi_vt[48], *sit_vt[48];
static HRESULT WINAPI sv_qi(struct kopf* k, const GUID* i, void** p) {
    struct svec* o = (struct svec*)(k->basis ? k->basis : k); if (!p) return E_POINTER;
    if (basis_iid(i) || IsEqualGUID(i, &IID_IVectorViewStr_)) { *p = &o->k; k_AddRef(&o->k); return S_OK; }
    if (IsEqualGUID(i, &IID_IIterableStr_)) { *p = &o->f_it; k_AddRef(&o->k); return S_OK; }
    iid_spur("Vektor<String>", i); *p = 0; return E_NOINTERFACE;
}
static void sv_frei(struct kopf* k) { struct svec* o = (struct svec*)k; for (int i = 0; i < o->n; i++) HeapFree(GetProcessHeap(), 0, o->s[i]); HeapFree(GetProcessHeap(), 0, o); }
static HRESULT WINAPI sv_GetAt(struct kopf* k, UINT32 i, HSTRG* r) { struct svec* o = (struct svec*)k; if (!r) return E_POINTER; if (i >= (UINT32)o->n) return (HRESULT)0x8000000B; return hs(o->s[i], r); }
static HRESULT WINAPI sv_Size(struct kopf* k, UINT32* r) { if (!r) return E_POINTER; *r = (UINT32)((struct svec*)k)->n; return S_OK; }
static HRESULT WINAPI sv_IndexOf(struct kopf* k, HSTRG v, UINT32* idx, BYTE* ok) { struct svec* o = (struct svec*)k; if (idx) *idx = 0; if (ok) *ok = 0; for (int i = 0; i < o->n; i++) if (!wcscmp(o->s[i], hraw(v))) { if (idx) *idx = (UINT32)i; if (ok) *ok = 1; break; } return S_OK; }
static HRESULT WINAPI sv_GetMany(struct kopf* k, UINT32 st, UINT32 cap, HSTRG* items, UINT32* got) { struct svec* o = (struct svec*)k; UINT32 g = 0; for (UINT32 i = st; i < (UINT32)o->n && g < cap; i++) hs(o->s[i], &items[g++]); if (got) *got = g; return S_OK; }
/* Iterator = eigenes Objekt mit Zeiger auf die Liste */
struct sit { struct kopf k; struct svec* v; int pos; };
static HRESULT WINAPI sit_qi(struct kopf* k, const GUID* i, void** p) { if (!p) return E_POINTER; if (basis_iid(i) || IsEqualGUID(i, &IID_IIteratorStr_)) { *p = k; k_AddRef(k); return S_OK; } iid_spur("Iterator<String>", i); *p = 0; return E_NOINTERFACE; }
static void sit_frei(struct kopf* k) { struct sit* o = (struct sit*)k; k_Release(&o->v->k); HeapFree(GetProcessHeap(), 0, o); }
static HRESULT WINAPI sit_Current(struct kopf* k, HSTRG* r) { struct sit* o = (struct sit*)k; if (!r) return E_POINTER; if (o->pos >= o->v->n) return (HRESULT)0x8000000B; return hs(o->v->s[o->pos], r); }
static HRESULT WINAPI sit_Has(struct kopf* k, BYTE* r) { struct sit* o = (struct sit*)k; if (!r) return E_POINTER; *r = o->pos < o->v->n; return S_OK; }
static HRESULT WINAPI sit_Next(struct kopf* k, BYTE* r) { struct sit* o = (struct sit*)k; if (o->pos < o->v->n) o->pos++; if (r) *r = o->pos < o->v->n; return S_OK; }
static HRESULT WINAPI sit_GetMany(struct kopf* k, UINT32 cap, HSTRG* items, UINT32* got) { struct sit* o = (struct sit*)k; UINT32 g = 0; while (o->pos < o->v->n && g < cap) hs(o->v->s[o->pos++], &items[g++]); if (got) *got = g; return S_OK; }
static HRESULT WINAPI svi_First(struct kopf* k, void** r) {
    struct svec* v = (struct svec*)(k->basis ? k->basis : k); if (!r) return E_POINTER;
    if (!sit_vt[0]) { void* m[] = { sit_Current, sit_Has, sit_Next, sit_GetMany }; vt_fuellen(sit_vt, sit_qi, m, 4, sit_frei); }
    struct sit* o = neu(sizeof *o); if (!o) return E_OUTOFMEMORY; o->k.vt = sit_vt; o->k.ref = 1; o->k.name = "Iterator<String>"; o->v = v; k_AddRef(&v->k); *r = o; return S_OK;
}
static struct svec* sv_neu(int n, const wchar_t* const* w) {
    if (!sv_vt[0]) {
        void* m[] = { sv_GetAt, sv_Size, sv_IndexOf, sv_GetMany }; vt_fuellen(sv_vt, sv_qi, m, 4, sv_frei);
        void* m2[] = { svi_First }; vt_fuellen(svi_vt, sv_qi, m2, 1, 0);
    }
    struct svec* o = neu(sizeof *o); if (!o) return 0; o->k.vt = sv_vt; o->k.ref = 1; o->k.name = "IVectorView<String>"; o->f_it.vt = svi_vt; o->f_it.name = "IIterable<String>"; o->f_it.basis = &o->k;
    for (int i = 0; i < n && i < 8; i++) { size_t l = wcslen(w[i]) + 1; o->s[i] = neu(l * 2); if (o->s[i]) { memcpy(o->s[i], w[i], l * 2); o->n++; } }
    return o;
}
static HRESULT WINAPI gp_List(struct kopf* k, int art, void** r) {
    (void)k; if (!r) return E_POINTER; wchar_t loc[LOCALE_NAME_MAX_LENGTH]; if (!GetUserDefaultLocaleName(loc, LOCALE_NAME_MAX_LENGTH)) wcscpy(loc, L"en-US");
    const wchar_t* eine[1]; struct svec* v;
    if (art == 0) eine[0] = L"GregorianCalendar"; else if (art == 1) eine[0] = L"24HourClock"; else if (art == 2) eine[0] = (wcsncmp(loc, L"en-US", 5) ? L"EUR" : L"USD"); else eine[0] = loc;
    v = sv_neu(1, eine); if (!v) return E_OUTOFMEMORY; *r = &v->k; return S_OK;
}
static HRESULT WINAPI gp_Calendars(struct kopf* k, void** r) { return gp_List(k, 0, r); }
static HRESULT WINAPI gp_Clocks(struct kopf* k, void** r) { return gp_List(k, 1, r); }
static HRESULT WINAPI gp_Currencies(struct kopf* k, void** r) { return gp_List(k, 2, r); }
static HRESULT WINAPI gp_Languages(struct kopf* k, void** r) { return gp_List(k, 3, r); }
static HRESULT WINAPI gp_Region(struct kopf* k, HSTRG* r) { (void)k; if (!r) return E_POINTER; wchar_t loc[LOCALE_NAME_MAX_LENGTH]; if (!GetUserDefaultLocaleName(loc, LOCALE_NAME_MAX_LENGTH)) wcscpy(loc, L"en-US"); const wchar_t* d = wcschr(loc, L'-'); return hs(d ? d + 1 : L"US", r); }
static HRESULT WINAPI gp_Week(struct kopf* k, int* r) { (void)k; if (!r) return E_POINTER; *r = 1; return S_OK; }   /* Montag */
static void* gp_vt[48]; static struct kopf g_gp;
static HRESULT WINAPI gp_qi(struct kopf* k, const GUID* i, void** p) { return qi_eins(k, i, p, &IID_IGlobPrefStatics_); }


/* ───── IWeakReferenceSource / IWeakReference (C++/WinRT: get_weak / auto_revoke) ───── */
static const GUID IID_IWeakRefSrc_ = { 0x00000038, 0, 0, { 0xC0, 0, 0, 0, 0, 0, 0, 0x46 } };
static const GUID IID_IWeakRef_ = { 0x00000037, 0, 0, { 0xC0, 0, 0, 0, 0, 0, 0, 0x46 } };
struct wkblock { struct kopf k; struct kopf* ziel; CRITICAL_SECTION cs; };
static void* wk_vt[48], *wks_vt[48];
static HRESULT WINAPI wk_qi(struct kopf* k, const GUID* i, void** p) { if (!p) return E_POINTER; if (IsEqualGUID(i, &IID_IUnknown_) || IsEqualGUID(i, &IID_IWeakRef_)) { *p = k; k_AddRef(k); return S_OK; } *p = 0; return E_NOINTERFACE; }
static void wk_frei(struct kopf* k) { struct wkblock* b = (struct wkblock*)k; DeleteCriticalSection(&b->cs); HeapFree(GetProcessHeap(), 0, b); }
static HRESULT WINAPI wk_Resolve(struct kopf* k, const GUID* iid, void** out) {
    struct wkblock* b = (struct wkblock*)k; if (!out) return E_POINTER; *out = 0;
    EnterCriticalSection(&b->cs); struct kopf* z = b->ziel; HRESULT h = S_OK;
    if (z) { typedef HRESULT (WINAPI* qif)(void*, const GUID*, void**); h = ((qif)z->vt[0])(z, iid, out); }
    LeaveCriticalSection(&b->cs); return h;
}
/* gemeinsamer Besitzer-Anteil: Zeiger auf den Block steht im Hauptobjekt; beim Freigeben wird ziel geloescht */
static struct wkblock* wk_neu(struct kopf* ziel) {
    if (!wk_vt[0]) { void* m[] = { wk_Resolve }; vt_fuellen(wk_vt, wk_qi, m, 1, wk_frei); wk_vt[3] = (void*)wk_Resolve; }
    struct wkblock* b = neu(sizeof *b); if (!b) return 0; b->k.vt = wk_vt; b->k.ref = 1; b->k.name = "IWeakReference"; b->ziel = ziel; InitializeCriticalSection(&b->cs); return b;
}
static void wk_tot(struct wkblock* b) { if (!b) return; EnterCriticalSection(&b->cs); b->ziel = 0; LeaveCriticalSection(&b->cs); k_Release(&b->k); }
/* ───── Windows.UI.ViewManagement.UISettings (hell, Akzent blau; keine Systemeinstellungs-Verwaltung) ───── */
static const GUID IID_IUISettings_ = { 0x85361600, 0x1C63, 0x4627, { 0xBC, 0xB1, 0x3A, 0x89, 0xE0, 0xBC, 0x9C, 0x55 } };
static const GUID IID_IUISettings2_ = { 0xBAD82401, 0x2721, 0x44F9, { 0xBB, 0x91, 0x2B, 0xB2, 0x28, 0xBE, 0x44, 0x2F } };
static const GUID IID_IUISettings3_ = { 0x03021BE4, 0x5254, 0x4781, { 0x81, 0x94, 0x51, 0x68, 0xF7, 0xD0, 0x6D, 0x7B } };
static const GUID IID_IUISettings4_ = { 0x52BB3002, 0x919B, 0x4D6B, { 0x9B, 0x78, 0x8D, 0xD6, 0x6F, 0xF4, 0xB9, 0x3B } };
static const GUID IID_IUISettings5_ = { 0x5349D588, 0x0CB5, 0x5F05, { 0xBD, 0x34, 0x70, 0x6B, 0x38, 0x85, 0x23, 0x0D } };
static const GUID IID_IActivationFactory_ = { 0x00000035, 0, 0, { 0xC0, 0, 0, 0, 0, 0, 0, 0x46 } };
struct uis { struct kopf k, f2, f3, f4, f5, fw; struct wkblock* wk; };
static void* uisw_vt[48];
static void* uis_vt[48], *uis2_vt[48], *uis3_vt[48], *uis4_vt[48], *uis5_vt[48];
static HRESULT WINAPI uis_qi(struct kopf* k, const GUID* i, void** p) {
    struct uis* o = (struct uis*)(k->basis ? k->basis : k); if (!p) return E_POINTER;
    struct kopf* r = 0;
    if (basis_iid(i) || IsEqualGUID(i, &IID_IUISettings_)) r = &o->k; else if (IsEqualGUID(i, &IID_IUISettings2_)) r = &o->f2; else if (IsEqualGUID(i, &IID_IUISettings3_)) r = &o->f3;
    else if (IsEqualGUID(i, &IID_IUISettings4_)) r = &o->f4; else if (IsEqualGUID(i, &IID_IUISettings5_)) r = &o->f5; else if (IsEqualGUID(i, &IID_IWeakRefSrc_)) r = &o->fw;
    if (!r) { iid_spur("UISettings", i); *p = 0; return E_NOINTERFACE; }
    *p = r; k_AddRef(&o->k); return S_OK;
}
static HRESULT WINAPI uis_UInt(struct kopf* k, UINT32* r) { (void)k; if (r) *r = 0; return S_OK; }
static HRESULT WINAPI uis_Bool(struct kopf* k, BYTE* r) { (void)k; if (r) *r = 1; return S_OK; }
static HRESULT WINAPI uis_Bool0(struct kopf* k, BYTE* r) { (void)k; if (r) *r = 0; return S_OK; }
static HRESULT WINAPI uis_Size(struct kopf* k, float* r) { (void)k; if (r) { r[0] = 17.0f; r[1] = 17.0f; } return S_OK; }
static HRESULT WINAPI uis_Ms(struct kopf* k, UINT32* r) { (void)k; if (r) *r = 500; return S_OK; }
static HRESULT WINAPI uis_ElemColor(struct kopf* k, int typ, BYTE* c) { (void)k; if (!c) return E_POINTER; BYTE v = (typ == 0 || typ == 1 || typ == 3) ? 255 : 0; c[0] = 255; c[1] = c[2] = c[3] = v; return S_OK; }
static HRESULT WINAPI uis_Dbl(struct kopf* k, double* r) { (void)k; if (r) *r = 1.0; return S_OK; }
static HRESULT WINAPI uis_Evt(struct kopf* k, void* h, INT64* t) { (void)k; (void)h; if (t) *t = 1; return S_OK; }
static HRESULT WINAPI uis_EvtRem(struct kopf* k, INT64 t) { (void)k; (void)t; return S_OK; }
static HRESULT WINAPI uis_Color(struct kopf* k, int typ, BYTE* c) {
    (void)k; if (!c) return E_POINTER;
    BYTE a = 255, r = 0, g = 120, b = 215;   /* Akzent */
    if (typ == 0) { r = g = b = 255; } else if (typ == 1) { r = g = b = 0; }   /* Hintergrund weiss, Vordergrund schwarz */
    c[0] = a; c[1] = r; c[2] = g; c[3] = b; return S_OK;
}
static HRESULT WINAPI uisw_Get(struct kopf* k, void** r) { struct uis* o = (struct uis*)(k->basis ? k->basis : k); if (!r) return E_POINTER; if (!o->wk) o->wk = wk_neu(&o->k); if (!o->wk) return E_OUTOFMEMORY; k_AddRef(&o->wk->k); *r = &o->wk->k; return S_OK; }
static void uis_frei(struct kopf* k) { struct uis* o = (struct uis*)k; wk_tot(o->wk); HeapFree(GetProcessHeap(), 0, k); }
static HRESULT uis_neu(void** out) {
    if (!out) return E_POINTER;
    if (!uis_vt[0]) {
        void* m[] = { uis_UInt, uis_Size, uis_Size, uis_Size, uis_Size, uis_Ms, uis_Bool, uis_Bool0, uis_Ms, uis_UInt, uis_Ms, uis_Ms, uis_ElemColor };
        vt_fuellen(uis_vt, uis_qi, m, 13, uis_frei);
        void* m2[] = { uis_Dbl, uis_Evt, uis_EvtRem }; vt_fuellen(uis2_vt, uis_qi, m2, 3, 0);
        void* m3[] = { uis_Color, uis_Evt, uis_EvtRem }; vt_fuellen(uis3_vt, uis_qi, m3, 3, 0);
        void* m4[] = { uis_Bool, uis_Evt, uis_EvtRem }; vt_fuellen(uis4_vt, uis_qi, m4, 3, 0);
        void* m5[] = { uis_Bool, uis_Evt, uis_EvtRem }; vt_fuellen(uis5_vt, uis_qi, m5, 3, 0);
        void* mw[] = { uisw_Get }; vt_fuellen(uisw_vt, uis_qi, mw, 0, 0); uisw_vt[3] = (void*)uisw_Get;
    }
    struct uis* o = neu(sizeof *o); if (!o) return E_OUTOFMEMORY;
    o->k.vt = uis_vt; o->k.ref = 1; o->k.name = "Windows.UI.ViewManagement.UISettings";
    o->f2.vt = uis2_vt; o->f2.name = "IUISettings2"; o->f2.basis = &o->k; o->f3.vt = uis3_vt; o->f3.name = "IUISettings3"; o->f3.basis = &o->k;
    o->f4.vt = uis4_vt; o->f4.name = "IUISettings4"; o->f4.basis = &o->k; o->fw.vt = uisw_vt; o->fw.name = "IWeakReferenceSource"; o->fw.basis = &o->k; o->f5.vt = uis5_vt; o->f5.name = "IUISettings5"; o->f5.basis = &o->k;
    *out = o; return S_OK;
}
/* allgemeine Fabrik fuer Klassen mit Standardkonstruktor: IActivationFactory::ActivateInstance */
struct fab_k { struct kopf k; HRESULT (*neu)(void**); };
static void* fabk_vt[48];
static HRESULT WINAPI fabk_qi(struct kopf* k, const GUID* i, void** p) { if (!p) return E_POINTER; if (basis_iid(i) || IsEqualGUID(i, &IID_IActivationFactory_)) { *p = k; k_AddRef(k); return S_OK; } iid_spur(k->name, i); *p = 0; return E_NOINTERFACE; }
static HRESULT WINAPI fabk_Activate(struct kopf* k, void** r) { return ((struct fab_k*)k)->neu(r); }
static HRESULT fabrik_fuer(HRESULT (*ctor)(void**), const char* name, const GUID* iid, void** f) {
    if (!fabk_vt[0]) { void* m[] = { fabk_Activate }; vt_fuellen(fabk_vt, fabk_qi, m, 1, frei_einfach); }
    struct fab_k* o = neu(sizeof *o); if (!o) return E_OUTOFMEMORY; o->k.vt = fabk_vt; o->k.ref = 1; o->k.name = name; o->neu = ctor;
    HRESULT h = fabk_qi(&o->k, iid, f); k_Release(&o->k); return h;
}

/* OnlineIdServiceTicketRequest: Anfrage-Objekt (Dienst + Richtlinie); ein Windows-Konto zum Beantworten gibt es nicht */
struct oitr { struct kopf k; HSTRG dienst, richtl; };
static void* oitr_vt[48], *oitf_vt[48]; static struct kopf g_oitf;
static void oitr_frei(struct kopf* k) { struct oitr* o = (struct oitr*)k; if (o->dienst) w95_WindowsDeleteString(o->dienst); if (o->richtl) w95_WindowsDeleteString(o->richtl); HeapFree(GetProcessHeap(), 0, o); }
static HRESULT WINAPI oitr_qi(struct kopf* k, const GUID* i, void** p) { if (!p) return E_POINTER; if (!basis_iid(i)) iid_spur("OnlineIdServiceTicketRequest", i); *p = k; k_AddRef(k); return S_OK; }
static HRESULT WINAPI oitr_Service(struct kopf* k, HSTRG* r) { struct oitr* o = (struct oitr*)k; if (!r) return E_POINTER; *r = 0; return o->dienst ? w95_WindowsDuplicateString(o->dienst, (void**)r) : S_OK; }
static HRESULT WINAPI oitr_Policy(struct kopf* k, HSTRG* r) { struct oitr* o = (struct oitr*)k; if (!r) return E_POINTER; *r = 0; return o->richtl ? w95_WindowsDuplicateString(o->richtl, (void**)r) : S_OK; }
static HRESULT oitr_neu(HSTRG d, HSTRG p, void** r) {
    if (!r) return E_POINTER;
    if (!oitr_vt[0]) { void* m[] = { oitr_Service, oitr_Policy }; vt_fuellen(oitr_vt, oitr_qi, m, 2, oitr_frei); }
    struct oitr* o = neu(sizeof *o); if (!o) return E_OUTOFMEMORY; o->k.vt = oitr_vt; o->k.ref = 1; o->k.name = "OnlineIdServiceTicketRequest";
    if (d) w95_WindowsDuplicateString(d, (void**)&o->dienst); if (p) w95_WindowsDuplicateString(p, (void**)&o->richtl);
    *r = o; return S_OK;
}
static HRESULT WINAPI oitf_Create(struct kopf* k, HSTRG d, HSTRG p, void** r) { (void)k; return oitr_neu(d, p, r); }
static HRESULT WINAPI oitf_Adv(struct kopf* k, HSTRG d, void** r) { (void)k; return oitr_neu(d, 0, r); }
static HRESULT WINAPI oitf_qi(struct kopf* k, const GUID* i, void** p) { if (!p) return E_POINTER; if (!basis_iid(i)) iid_spur("OnlineIdServiceTicketRequest-Fabrik", i); *p = k; k_AddRef(k); return S_OK; }


/* OnlineIdSystemAuthenticator: kein Windows-Konto-Dienst vorhanden -> GetTicketAsync endet sofort mit "Dienstverbindungsfehler".
 * Statics: 6 get_Default, 7 CreateForUser. ForUser: 6 GetTicketAsync, 7 put_ApplicationId, 8 get_ApplicationId, 9 get_User.
 * Ergebnis (OnlineIdSystemTicketResult): 6 Identity (leer), 7 Status (2 = ServiceConnectionError), 8 ExtendedError. */
struct oir { struct kopf k; };
struct gao { struct kopf k; struct kopf info; struct oir* res; void* fertig_h; };
static void* oir_vt[48], *gao_vt[48], *gaoi_vt[48], *oia_vt[48], *oias_vt[48]; static struct kopf g_oias;
static HRESULT WINAPI oir_qi(struct kopf* k, const GUID* i, void** p) { return qi_eins(k, i, p, i); }
static HRESULT WINAPI oir_Identity(struct kopf* k, void** r) { (void)k; if (!r) return E_POINTER; *r = 0; return S_OK; }
static HRESULT WINAPI oir_Status(struct kopf* k, int* r) { (void)k; if (!r) return E_POINTER; *r = 2; return S_OK; }
static HRESULT WINAPI oir_Err(struct kopf* k, HRESULT* r) { (void)k; if (!r) return E_POINTER; *r = (HRESULT)0x80072EE7; return S_OK; }   /* ERROR_INTERNET_NAME_NOT_RESOLVED */
static void gao_frei(struct kopf* k) { struct gao* a = (struct gao*)k; if (a->res) k_Release(&a->res->k); if (a->fertig_h) ((IUnknown*)a->fertig_h)->lpVtbl->Release((IUnknown*)a->fertig_h); HeapFree(GetProcessHeap(), 0, a); }
static HRESULT WINAPI gao_qi(struct kopf* k, const GUID* i, void** p) {
    struct gao* a = (struct gao*)(k->basis ? k->basis : k); if (!p) return E_POINTER;
    if (IsEqualGUID(i, &IID_IAsyncInfo_)) { *p = &a->info; k_AddRef(&a->k); return S_OK; }
    *p = &a->k; k_AddRef(&a->k); return S_OK;
}
static HRESULT WINAPI gao_putCompleted(struct gao* a, void* h) {
    if (!h) return E_POINTER;
    ((IUnknown*)h)->lpVtbl->AddRef((IUnknown*)h); if (a->fertig_h) ((IUnknown*)a->fertig_h)->lpVtbl->Release((IUnknown*)a->fertig_h); a->fertig_h = h;
    typedef HRESULT (WINAPI* inv_fn)(void*, void*, int); ((inv_fn)(*(void***)h)[3])(h, a, 1); return S_OK;
}
static HRESULT WINAPI gao_getCompleted(struct gao* a, void** h) { if (!h) return E_POINTER; *h = a->fertig_h; if (a->fertig_h) ((IUnknown*)a->fertig_h)->lpVtbl->AddRef((IUnknown*)a->fertig_h); return S_OK; }
static HRESULT WINAPI gao_GetResults(struct gao* a, void** r) { if (!r) return E_POINTER; *r = a->res; k_AddRef(&a->res->k); return S_OK; }
static HRESULT WINAPI gaoi_Id(struct kopf* k, UINT32* id) { (void)k; if (id) *id = 2; return S_OK; }
static HRESULT WINAPI gaoi_Status(struct kopf* k, int* s) { (void)k; if (s) *s = 1; return S_OK; }
static HRESULT WINAPI gaoi_Error(struct kopf* k, HRESULT* h) { (void)k; if (h) *h = 0; return S_OK; }
static HRESULT WINAPI gaoi_Nichts(struct kopf* k) { (void)k; return S_OK; }
static HRESULT WINAPI oia_GetTicket(struct kopf* k, void* req, void** op) {
    (void)k; (void)req; if (!op) return E_POINTER; *op = 0;
    if (!gao_vt[0]) {
        void* m[] = { gao_putCompleted, gao_getCompleted, gao_GetResults }; vt_fuellen(gao_vt, gao_qi, m, 3, gao_frei);
        void* m2[] = { gaoi_Id, gaoi_Status, gaoi_Error, gaoi_Nichts, gaoi_Nichts }; vt_fuellen(gaoi_vt, gao_qi, m2, 5, 0);
        void* m3[] = { oir_Identity, oir_Status, oir_Err }; vt_fuellen(oir_vt, oir_qi, m3, 3, frei_einfach);
    }
    struct gao* a = neu(sizeof *a); struct oir* r = neu(sizeof *r); if (!a || !r) return E_OUTOFMEMORY;
    r->k.vt = oir_vt; r->k.ref = 1; r->k.name = "OnlineIdSystemTicketResult";
    a->k.vt = gao_vt; a->k.ref = 1; a->k.name = "AsyncOperation<OnlineIdSystemTicketResult>"; a->info.vt = gaoi_vt; a->info.name = "IAsyncInfo"; a->info.basis = &a->k; a->res = r;
    *op = a; return S_OK;
}
static HRESULT WINAPI oia_PutApp(struct kopf* k, GUID* g) { (void)k; (void)g; return S_OK; }
static HRESULT WINAPI oia_GetApp(struct kopf* k, GUID* g) { (void)k; if (g) memset(g, 0, sizeof *g); return S_OK; }
static HRESULT WINAPI oia_GetUser(struct kopf* k, void** r) { (void)k; if (r) *r = 0; return S_OK; }
static HRESULT WINAPI oia_qi(struct kopf* k, const GUID* i, void** p) { if (!p) return E_POINTER; if (!basis_iid(i)) iid_spur("OnlineIdSystemAuthenticator", i); *p = k; k_AddRef(k); return S_OK; }
static HRESULT oia_neu(void** r) {
    if (!r) return E_POINTER;
    if (!oia_vt[0]) { void* m[] = { oia_GetTicket, oia_PutApp, oia_GetApp, oia_GetUser }; vt_fuellen(oia_vt, oia_qi, m, 4, frei_einfach); }
    struct kopf* o = neu(sizeof *o); if (!o) return E_OUTOFMEMORY; o->vt = oia_vt; o->ref = 1; o->name = "OnlineIdSystemAuthenticatorForUser"; *r = o; return S_OK;
}
static HRESULT WINAPI oias_Default(struct kopf* k, void** r) { (void)k; return oia_neu(r); }
static HRESULT WINAPI oias_ForUser(struct kopf* k, void* u, void** r) { (void)k; (void)u; return oia_neu(r); }
/* ───── Einstiegspunkte (combase) ───── */
HRESULT WINAPI w95_RoActivateInstance(HSTRG cls, void** obj) {
    const wchar_t* n = hraw(cls);
    if (!obj) return E_POINTER;
    *obj = 0;
    if (!wcscmp(n, L"Windows.Management.Deployment.PackageManager")) {
        pm_tabellen();
        struct pm* m = neu(sizeof *m); if (!m) return E_OUTOFMEMORY;
        m->k.vt = pm_vt; m->k.ref = 1; m->k.name = "Windows.Management.Deployment.PackageManager";
        m->f2.vt = pm2_vt; m->f2.name = "IPackageManager2"; m->f2.basis = &m->k;
        m->f6.vt = pm6_vt; m->f6.name = "IPackageManager6"; m->f6.basis = &m->k;
        m->f8.vt = pm8_vt; m->f8.name = "IPackageManager8"; m->f8.basis = &m->k;
        *obj = m; return S_OK;
    }
    if (!wcscmp(n, L"Windows.UI.ViewManagement.UISettings")) return uis_neu(obj);
    { char t[260]; int k = snprintf(t, sizeof t, "[winrt] RoActivateInstance: Klasse fehlt: "); for (int i = 0; n[i] && k < 250; i++) t[k++] = n[i] < 128 ? (char)n[i] : '?'; t[k++] = '\n'; t[k] = 0; OutputDebugStringA(t); }
    return (HRESULT)0x80040154;   /* REGDB_E_CLASSNOTREG */
}
HRESULT WINAPI w95_RoGetActivationFactory(HSTRG cls, const GUID* iid, void** f) {
    const wchar_t* n = hraw(cls);
    if (!f) return E_POINTER;
    *f = 0;
    if (!wcscmp(n, L"Windows.Foundation.Uri")) {
        if (!urif_vt[0]) { void* m[] = { urif_Create, urif_CreateRel }; vt_fuellen(urif_vt, urif_qi, m, 2, 0); urif_vt[2] = (void*)statisch_Release; }
        g_urif.k.vt = urif_vt; g_urif.k.ref = 1; g_urif.k.name = "Windows.Foundation.Uri (Fabrik)";
        return urif_qi(&g_urif.k, iid, f);
    }
    if (!wcscmp(n, L"Windows.Foundation.PropertyValue")) {
        if (!pvs_vt[0]) { void* m[] = { pvs_Empty, pvs_U8, pvs_I16, pvs_U16, pvs_I32, pvs_U32, pvs_I64, pvs_U64, pvs_F32, pvs_F64, pvs_C16, pvs_Bool, pvs_Str }; vt_fuellen(pvs_vt, pvs_qi, m, 13, 0); pvs_vt[2] = (void*)statisch_Release; }
        g_pvs.vt = pvs_vt; g_pvs.ref = 1; g_pvs.name = "Windows.Foundation.PropertyValue (Fabrik)";
        return pvs_qi(&g_pvs, iid, f);
    }
    if (!wcscmp(n, L"Windows.UI.ViewManagement.UISettings")) return fabrik_fuer(uis_neu, "Windows.UI.ViewManagement.UISettings (Fabrik)", iid, f);
    if (!wcscmp(n, L"Windows.System.UserProfile.GlobalizationPreferences")) {
        if (!gp_vt[0]) { void* m[] = { gp_Calendars, gp_Clocks, gp_Currencies, gp_Languages, gp_Region, gp_Week }; vt_fuellen(gp_vt, gp_qi, m, 6, 0); gp_vt[2] = (void*)statisch_Release; }
        g_gp.vt = gp_vt; g_gp.ref = 1; g_gp.name = "Windows.System.UserProfile.GlobalizationPreferences (Fabrik)";
        return gp_qi(&g_gp, iid, f);
    }
    if (!wcscmp(n, L"Windows.Networking.Connectivity.NetworkInformation")) {
        if (!ni_vt[0]) { void* m[] = { ni_Null, ni_Null, ni_Null, ni_Null, ni_Null, ni_Null, ni_add, ni_rem }; vt_fuellen(ni_vt, ni_qi, m, 8, 0); ni_vt[2] = (void*)statisch_Release; }
        g_ni.vt = ni_vt; g_ni.ref = 1; g_ni.name = "Windows.Networking.Connectivity.NetworkInformation (Fabrik)";
        return ni_qi(&g_ni, iid, f);
    }
    if (!wcscmp(n, L"Windows.ApplicationModel.LimitedAccessFeatures")) {
        if (!laf_vt[0]) { void* m[] = { laf_Try, laf_Check }; vt_fuellen(laf_vt, laf_qi, m, 2, 0); laf_vt[2] = (void*)statisch_Release; }
        g_laf.vt = laf_vt; g_laf.ref = 1; g_laf.name = "Windows.ApplicationModel.LimitedAccessFeatures";
        *f = &g_laf; return S_OK;
    }
    if (!wcscmp(n, L"Windows.Security.Authentication.OnlineId.OnlineIdServiceTicketRequest")) {
        if (!oitf_vt[0]) { void* m[] = { oitf_Create, oitf_Adv }; vt_fuellen(oitf_vt, oitf_qi, m, 2, 0); oitf_vt[2] = (void*)statisch_Release; }
        g_oitf.vt = oitf_vt; g_oitf.ref = 1; g_oitf.name = "OnlineIdServiceTicketRequest (Fabrik)";
        *f = &g_oitf; return S_OK;
    }
    if (!wcscmp(n, L"Windows.Security.Authentication.OnlineId.OnlineIdSystemAuthenticator")) {
        if (!oias_vt[0]) { void* m[] = { oias_Default, oias_ForUser }; vt_fuellen(oias_vt, oia_qi, m, 2, 0); oias_vt[2] = (void*)statisch_Release; }
        g_oias.vt = oias_vt; g_oias.ref = 1; g_oias.name = "OnlineIdSystemAuthenticator (Fabrik)";
        *f = &g_oias; return S_OK;
    }
    { char t[260]; int k = snprintf(t, sizeof t, "[winrt] RoGetActivationFactory: Klasse fehlt: "); for (int i = 0; n[i] && k < 250; i++) t[k++] = n[i] < 128 ? (char)n[i] : '?'; t[k++] = '\n'; t[k] = 0; OutputDebugStringA(t); }
    return (HRESULT)0x80040154;
}

/* ───── ApplicationActivationManager (CoCreateInstance) ─────
 * IApplicationActivationManager: 3 ActivateApplication(AUMID, Argumente, Optionen, &pid), 4 ActivateForFile, 5 ActivateForProtocol */
struct aam { struct kopf k; };
static void* aam_vt[48];
static HRESULT WINAPI aam_qi(struct kopf* k, const GUID* i, void** p) { return qi_eins(k, i, p, &IID_IAAM_); }
static HRESULT WINAPI aam_Activate(struct kopf* k, const wchar_t* aumid, const wchar_t* args, int opt, DWORD* pid) {
    (void)k; (void)opt;
    if (pid) *pid = 0;
    if (!aumid) return E_INVALIDARG;
    wchar_t fam[200]; const wchar_t* ausr = wcschr(aumid, L'!'); size_t fl = ausr ? (size_t)(ausr - aumid) : wcslen(aumid);
    if (fl >= 200) return E_INVALIDARG;
    wcsncpy(fam, aumid, fl); fam[fl] = 0;
    struct paket* ps = neu(sizeof(struct paket) * 64); int n = ps ? pakete_suchen(ps, 64) : 0;
    HRESULT hr = (HRESULT)0x80073D54;   /* ERROR_INSTALL_PACKAGE_NOT_FOUND fuer die App */
    for (int i = 0; i < n; i++) {
        if (w_ici(ps[i].familie, fam) || !ps[i].exe[0]) continue;
        if (ausr && ps[i].app_id[0] && w_ici(ausr + 1, ps[i].app_id)) continue;
        wchar_t exe[MAX_PATH], cmd[2048]; swprintf(exe, MAX_PATH, L"%ls\\%ls", ps[i].ordner, ps[i].exe);
        swprintf(cmd, 2048, L"\"%ls\"%ls%ls", exe, args && *args ? L" " : L"", args ? args : L"");
        STARTUPINFOW si; PROCESS_INFORMATION pi; memset(&si, 0, sizeof si); si.cb = sizeof si;
        if (CreateProcessW(exe, cmd, 0, 0, FALSE, 0, 0, ps[i].ordner, &si, &pi)) {
            if (pid) *pid = pi.dwProcessId; CloseHandle(pi.hThread); CloseHandle(pi.hProcess); hr = S_OK;
        } else hr = HRESULT_FROM_WIN32(GetLastError());
        { char t[600]; snprintf(t, sizeof t, "[winrt] ActivateApplication %ls -> %ls: %08lX\n", aumid, exe, (unsigned long)hr); OutputDebugStringA(t); }
        break;
    }
    if (ps) HeapFree(GetProcessHeap(), 0, ps);
    return hr;
}
/* Rueckgabe S_OK, wenn die Klasse hier umgesetzt ist (extra.c: CoCreateInstance fragt zuerst hier) */
HRESULT winrt_cocreate(const GUID* clsid, const GUID* iid, void** p) {
    if (!clsid || !p) return E_POINTER;
    if (IsEqualGUID(clsid, &CLSID_AAM_)) {
        if (!aam_vt[0]) { vt_fuellen(aam_vt, aam_qi, 0, 0, frei_einfach); aam_vt[3] = (void*)aam_Activate; }   /* IUnknown-Schnittstelle: Platz 3 */
        struct aam* a = neu(sizeof *a); if (!a) return E_OUTOFMEMORY;
        a->k.vt = aam_vt; a->k.ref = 1; a->k.name = "ApplicationActivationManager";
        HRESULT hr = aam_qi(&a->k, iid, p); k_Release(&a->k); return hr;
    }
    return (HRESULT)0x80040154;
}

/* Paketfunktionen (appmodel) mit den installierten Paketen */
LONG WINAPI w95_GetPackagesByPackageFamily(const wchar_t* f, UINT32* n, wchar_t** names, UINT32* bl, wchar_t* buf) {
    if (!f || !n || !bl) return ERROR_INVALID_PARAMETER;
    struct paket* ps = neu(sizeof(struct paket) * 64); int k = ps ? pakete_suchen(ps, 64) : 0;
    UINT32 cnt = 0, need = 0;
    for (int i = 0; i < k; i++) if (!w_ici(ps[i].familie, f)) { cnt++; need += (UINT32)wcslen(ps[i].voll) + 1; }
    LONG r = ERROR_SUCCESS;
    if (*n < cnt || *bl < need || (cnt && (!names || !buf))) r = ERROR_INSUFFICIENT_BUFFER;
    else { UINT32 o = 0, j = 0; for (int i = 0; i < k; i++) if (!w_ici(ps[i].familie, f)) { names[j++] = buf + o; wcscpy(buf + o, ps[i].voll); o += (UINT32)wcslen(ps[i].voll) + 1; } }
    *n = cnt; *bl = need;
    if (ps) HeapFree(GetProcessHeap(), 0, ps);
    return r;
}

/* GetPackagePathByFullName: Ordner eines installierten Pakets (%ProgramFiles%\\WindowsApps\\<voller Name>) */
LONG WINAPI w95_GetPackagePathByFullName(const wchar_t* voll, UINT32* n, wchar_t* pfad) {
    if (!voll || !n) return ERROR_INVALID_PARAMETER;
    struct paket* ps = neu(sizeof(struct paket) * 64); int k = ps ? pakete_suchen(ps, 64) : 0; LONG r = ERROR_NOT_FOUND;
    for (int i = 0; i < k; i++) if (!w_ici(ps[i].voll, voll)) {
        UINT32 l = (UINT32)wcslen(ps[i].ordner) + 1;
        if (!pfad || *n < l) r = ERROR_INSUFFICIENT_BUFFER; else { wcscpy(pfad, ps[i].ordner); r = ERROR_SUCCESS; }
        *n = l; break;
    }
    if (ps) HeapFree(GetProcessHeap(), 0, ps);
    return r;
}
