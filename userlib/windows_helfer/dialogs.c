/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* w95crt.dll, Dialoge und Ressourcen: FindResource/LoadResource/LoadString, DialogBox*, CreateDialog*, IsDialogMessage, Dlg-Hilfsfunktionen. */
#include <windows.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>

static int ieq_(const char* a, const char* b) { for (;; a++, b++) { char x = *a, y = *b; if (x >= 'A' && x <= 'Z') x += 32; if (y >= 'A' && y <= 'Z') y += 32; if (x != y) return x < y ? -1 : 1; if (!x) return 0; } }
/* ───── Ressourcen (aus dem PE-Ressourcenverzeichnis im Speicher) ───── */
static const IMAGE_RESOURCE_DIRECTORY* rs_wurzel(HMODULE m, const uint8_t** basis, DWORD* gr) {
    const uint8_t* b = (const uint8_t*)(m ? m : GetModuleHandleA(NULL)); if (!b) return 0;
    /* Griffe der eingebauten System-DLLs (shell32, comctl32 ...) sind Platzhalter ohne Abbild im Speicher (0x7FFE00100000 ff.,
     * kernel/windows_k32.c pseudo_handle): keine Ressourcen. Ebenso als Datendatei geladene Module (unterste Bits gesetzt). */
    if (((uintptr_t)b >> 32) == 0x7FFE || ((uintptr_t)b & 3)) return 0;
    const IMAGE_DOS_HEADER* dh = (const IMAGE_DOS_HEADER*)b; if (dh->e_magic != IMAGE_DOS_SIGNATURE) return 0;
    const IMAGE_NT_HEADERS* nt = (const IMAGE_NT_HEADERS*)(b + dh->e_lfanew); if (nt->Signature != IMAGE_NT_SIGNATURE) return 0;
    const IMAGE_DATA_DIRECTORY* dd = &nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_RESOURCE]; if (!dd->VirtualAddress) return 0; *basis = b; *gr = dd->Size; return (const IMAGE_RESOURCE_DIRECTORY*)(b + dd->VirtualAddress);
}
static int wgleich(const WCHAR* a, int an, const WCHAR* b) { for (int i = 0; i < an; i++) { WCHAR x = a[i], y = b[i]; if (x >= 'A' && x <= 'Z') x += 32; if (y >= 'A' && y <= 'Z') y += 32; if (x != y) return 0; } return b[an] == 0; }
static const IMAGE_RESOURCE_DIRECTORY_ENTRY* rs_suche(const IMAGE_RESOURCE_DIRECTORY* d, const uint8_t* wz, const WCHAR* name, int erstes) {
    const IMAGE_RESOURCE_DIRECTORY_ENTRY* e = (const IMAGE_RESOURCE_DIRECTORY_ENTRY*)(d + 1); int n = d->NumberOfNamedEntries + d->NumberOfIdEntries; if (erstes) return n ? e : 0;
    if ((uintptr_t)name < 0x10000) { for (int i = d->NumberOfNamedEntries; i < n; i++) if (e[i].Id == (WORD)(uintptr_t)name) return &e[i]; return 0; }
    if (name[0] == '#') { int v = 0; for (const WCHAR* p = name + 1; *p >= '0' && *p <= '9'; p++) v = v * 10 + (*p - '0'); for (int i = d->NumberOfNamedEntries; i < n; i++) if (e[i].Id == (WORD)v) return &e[i]; return 0; }
    for (int i = 0; i < d->NumberOfNamedEntries; i++) { const IMAGE_RESOURCE_DIR_STRING_U* s = (const IMAGE_RESOURCE_DIR_STRING_U*)(wz + e[i].NameOffset); if (wgleich(s->NameString, s->Length, name)) return &e[i]; }
    return 0;
}
static HRSRC rs_finde(HMODULE m, const WCHAR* name, const WCHAR* typ) {
    const uint8_t* b; DWORD gr; const IMAGE_RESOURCE_DIRECTORY* w = rs_wurzel(m, &b, &gr); if (!w) { SetLastError(ERROR_RESOURCE_DATA_NOT_FOUND); return 0; } const uint8_t* wz = (const uint8_t*)w;
    const IMAGE_RESOURCE_DIRECTORY_ENTRY* e = rs_suche(w, wz, typ, 0); if (!e || !e->DataIsDirectory) goto nix;
    { const IMAGE_RESOURCE_DIRECTORY* d2 = (const IMAGE_RESOURCE_DIRECTORY*)(wz + e->OffsetToDirectory); e = rs_suche(d2, wz, name, 0); if (!e || !e->DataIsDirectory) goto nix;
      const IMAGE_RESOURCE_DIRECTORY* d3 = (const IMAGE_RESOURCE_DIRECTORY*)(wz + e->OffsetToDirectory); e = rs_suche(d3, wz, 0, 1); if (!e || e->DataIsDirectory) goto nix;
      return (HRSRC)(wz + e->OffsetToData); }
nix: SetLastError(ERROR_RESOURCE_NAME_NOT_FOUND); return 0;
}
static int a2w(const char* a, WCHAR* w, int max) { if ((uintptr_t)a < 0x10000) return 0; return MultiByteToWideChar(CP_ACP, 0, a, -1, w, max); }
HRSRC WINAPI w95_FindResourceW(HMODULE m, LPCWSTR n, LPCWSTR t) { return rs_finde(m, n, t); }
HRSRC WINAPI w95_FindResourceExW(HMODULE m, LPCWSTR t, LPCWSTR n, WORD l) { (void)l; return rs_finde(m, n, t); }
HRSRC WINAPI w95_FindResourceA(HMODULE m, LPCSTR n, LPCSTR t) { WCHAR wn[128], wt[128]; const WCHAR* pn = (const WCHAR*)n; const WCHAR* pt = (const WCHAR*)t; if ((uintptr_t)n >= 0x10000) { a2w(n, wn, 128); pn = wn; } if ((uintptr_t)t >= 0x10000) { a2w(t, wt, 128); pt = wt; } return rs_finde(m, pn, pt); }
HRSRC WINAPI w95_FindResourceExA(HMODULE m, LPCSTR t, LPCSTR n, WORD l) { (void)l; return w95_FindResourceA(m, n, t); }
HGLOBAL WINAPI w95_LoadResource(HMODULE m, HRSRC r) { if (!r) return 0; const uint8_t* b = (const uint8_t*)(m ? m : GetModuleHandleA(NULL)); return (HGLOBAL)(b + ((const IMAGE_RESOURCE_DATA_ENTRY*)r)->OffsetToData); }
LPVOID WINAPI w95_LockResource(HGLOBAL g) { return g; }
DWORD WINAPI w95_SizeofResource(HMODULE m, HRSRC r) { (void)m; return r ? ((const IMAGE_RESOURCE_DATA_ENTRY*)r)->Size : 0; }
BOOL WINAPI w95_FreeResource(HGLOBAL g) { (void)g; return FALSE; }
static int ladestr(HINSTANCE m, UINT id, WCHAR* o, int max) {   /* o==NULL: nur Laenge */
    HRSRC r = rs_finde(m, (const WCHAR*)(uintptr_t)(id / 16 + 1), (const WCHAR*)(uintptr_t)6); if (!r) return 0; const WCHAR* p = (const WCHAR*)w95_LoadResource(m, r);
    for (int i = 0; i < (int)(id & 15); i++) p += 1 + p[0]; int n = p[0]; if (!o) return n; if (n > max - 1) n = max - 1; memcpy(o, p + 1, n * sizeof(WCHAR)); o[n] = 0; return n;
}
int WINAPI w95_LoadStringW(HINSTANCE m, UINT id, LPWSTR o, int max) { if (max <= 0) return 0; return ladestr(m, id, o, max); }
int WINAPI w95_LoadStringA(HINSTANCE m, UINT id, LPSTR o, int max) { if (max <= 0) return 0; WCHAR t[1024]; int n = ladestr(m, id, t, 1024); if (!n) { o[0] = 0; return 0; } int k = WideCharToMultiByte(CP_ACP, 0, t, n, o, max - 1, 0, 0); o[k] = 0; return k; }

/* ───── Dialog-Verwaltung ───── */
struct dlg { HWND h; DLGPROC proc; int fertig, modal, bx, by; INT_PTR erg; };
static struct dlg* dt[64];
static struct dlg* dlg_hol(HWND h) { for (int i = 0; i < 64; i++) if (dt[i] && dt[i]->h == h) return dt[i]; return 0; }
static LRESULT dlg_def(HWND h, UINT m, WPARAM wp, LPARAM lp);
static LRESULT CALLBACK dlg_wp(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    struct dlg* d = dlg_hol(h);
    if (d && d->proc) {
        DLGPROC dp = (DLGPROC)GetWindowLongPtrA(h, DWLP_DLGPROC); if (!dp) dp = d->proc;   /* Programme koennen die Dialogprozedur ersetzen (SetWindowLong DWL_DLGPROC, z. B. nsDialogs) */
        INT_PTR r = dp(h, m, wp, lp);
        if (m == WM_INITDIALOG) return r;
        if (r) { if ((m >= WM_CTLCOLORMSGBOX && m <= WM_CTLCOLORSTATIC) || m == 0x39 || m == 0x2E || m == 0x2F || m == 0x37) return r; return GetWindowLongPtrA(h, 0); }
    }
    if (m == WM_NCDESTROY) { for (int i = 0; i < 64; i++) if (dt[i] && dt[i]->h == h) { free(dt[i]); dt[i] = 0; } }
    return dlg_def(h, m, wp, lp);
}
static HWND tabstopp(HWND dlg, HWND ctl, int rueck);
static LRESULT dlg_def(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_CLOSE: SendMessageA(h, WM_COMMAND, MAKEWPARAM(IDCANCEL, BN_CLICKED), (LPARAM)GetDlgItem(h, IDCANCEL)); return 0;
    case WM_SETFOCUS: if (GetFocus() == h) { HWND f = tabstopp(h, NULL, 0); if (f) SetFocus(f); } return 0;
    case 0x400: return MAKELONG(IDOK, 0x534B);   /* DM_GETDEFID */
    case 0x401: return 1;                         /* DM_SETDEFID */
    case 0x28: if (!LOWORD(lp)) { HWND z = tabstopp(h, GetFocus(), (int)wp); if (z) SetFocus(z); } else SetFocus((HWND)wp); return 0;   /* WM_NEXTDLGCTL */
    }
    return DefWindowProcA(h, m, wp, lp);
}
static HWND tabstopp(HWND dlg, HWND ctl, int rueck) {
    HWND start = ctl && GetParent(ctl) == dlg ? ctl : NULL; HWND c = start;
    for (int g = 0; g < 512; g++) {
        c = c ? GetWindow(c, rueck ? GW_HWNDPREV : GW_HWNDNEXT) : GetWindow(dlg, rueck ? GW_CHILD : GW_CHILD);
        if (!c) { c = GetWindow(dlg, GW_CHILD); if (rueck) { HWND l = c; while (l && GetWindow(l, GW_HWNDNEXT)) l = GetWindow(l, GW_HWNDNEXT); c = l; } if (!start && !c) return 0; }
        if (c == start) return start;
        DWORD st = (DWORD)GetWindowLongPtrA(c, GWL_STYLE); if ((st & WS_TABSTOP) && (st & WS_VISIBLE) && IsWindowEnabled(c)) return c;
    }
    return start;
}
HWND WINAPI w95_GetNextDlgTabItem(HWND dlg, HWND ctl, BOOL prev) { HWND r = tabstopp(dlg, ctl, prev); return r; }
HWND WINAPI w95_GetNextDlgGroupItem(HWND dlg, HWND ctl, BOOL prev) {
    if (!ctl) return 0; HWND n;
    if (!prev) { n = GetWindow(ctl, GW_HWNDNEXT); if (!n || (GetWindowLongPtrA(n, GWL_STYLE) & WS_GROUP)) { n = ctl; for (;;) { if (GetWindowLongPtrA(n, GWL_STYLE) & WS_GROUP) break; HWND p = GetWindow(n, GW_HWNDPREV); if (!p) break; n = p; } } return n; }
    if (GetWindowLongPtrA(ctl, GWL_STYLE) & WS_GROUP) { n = ctl; for (;;) { HWND x = GetWindow(n, GW_HWNDNEXT); if (!x || (GetWindowLongPtrA(x, GWL_STYLE) & WS_GROUP)) break; n = x; } return n; }
    n = GetWindow(ctl, GW_HWNDPREV); return n ? n : ctl;
}
static int istkind(HWND dlg, HWND c) { while (c) { if (c == dlg) return 1; c = GetParent(c); } return 0; }
static void ersttext(HWND f) { char cn[16]; cn[0] = 0; GetClassNameA(f, cn, sizeof cn); if (!ieq_(cn, "EDIT")) SendMessageA(f, EM_SETSEL, 0, -1); }
BOOL WINAPI w95_IsDialogMessageA(HWND dlg, LPMSG m) {
    if (!m || !m->hwnd || !istkind(dlg, m->hwnd)) return FALSE; HWND f = GetFocus(); if (!f || !istkind(dlg, f)) f = m->hwnd;
    if (m->message != WM_KEYDOWN) return FALSE; LRESULT code = f == dlg ? 0 : SendMessageA(f, WM_GETDLGCODE, 0, 0);
    if (m->wParam == VK_TAB) { if (code & 0x4 /*WANTALLKEYS*/ && !(code & 0x2000)) return FALSE; HWND z = tabstopp(dlg, f, (GetKeyState(VK_SHIFT) & 0x8000) != 0); if (z) { SetFocus(z); ersttext(z); } return TRUE; }
    if (m->wParam == VK_RETURN) {
        if (code & 4) return FALSE; char cn[16]; cn[0] = 0; GetClassNameA(f, cn, sizeof cn);
        if (!ieq_(cn, "BUTTON") && f != dlg && ((GetWindowLongPtrA(f, GWL_STYLE) & 0xF) <= 1)) { SendMessageA(f, BM_CLICK, 0, 0); return TRUE; }
        HWND d = GetDlgItem(dlg, IDOK); if (d && IsWindowEnabled(d)) SendMessageA(dlg, WM_COMMAND, MAKEWPARAM(IDOK, BN_CLICKED), (LPARAM)d); return TRUE; }
    if (m->wParam == VK_ESCAPE) { HWND d = GetDlgItem(dlg, IDCANCEL); SendMessageA(dlg, WM_COMMAND, MAKEWPARAM(IDCANCEL, BN_CLICKED), (LPARAM)d); return TRUE; }
    if ((m->wParam == VK_UP || m->wParam == VK_DOWN || m->wParam == VK_LEFT || m->wParam == VK_RIGHT) && f != dlg && !(code & 1)) {
        char cn[16]; cn[0] = 0; GetClassNameA(f, cn, sizeof cn); int typ = (int)(GetWindowLongPtrA(f, GWL_STYLE) & 0xF);
        if (!ieq_(cn, "BUTTON") && (typ == 4 || typ == 9)) { HWND n = w95_GetNextDlgGroupItem(dlg, f, m->wParam == VK_UP || m->wParam == VK_LEFT); if (n && n != f) { SetFocus(n); SendMessageA(n, BM_CLICK, 0, 0); } return TRUE; }
    }
    return FALSE;
}
BOOL WINAPI w95_IsDialogMessageW(HWND dlg, LPMSG m) { return w95_IsDialogMessageA(dlg, m); }

/* ───── Vorlage -> Fenster ───── */
static const WORD* zeichenkette(const WORD* p, char* o, int max, int* ordinal) {   /* 0x0000 | 0xFFFF,ord | Text */
    *ordinal = -1; o[0] = 0; if (*p == 0) return p + 1; if (*p == 0xFFFF) { *ordinal = p[1]; return p + 2; }
    int n = 0; const WORD* q = p; while (*q) q++; WideCharToMultiByte(CP_ACP, 0, (LPCWSTR)p, (int)(q - p), o, max - 1, 0, 0); n = (int)(q - p); (void)n; o[max - 1] = 0; { int k = WideCharToMultiByte(CP_ACP, 0, (LPCWSTR)p, (int)(q - p), o, max - 1, 0, 0); o[k] = 0; } return q + 1;
}
static const WORD* ausrichten(const WORD* p, const WORD* start) { uintptr_t o = (uintptr_t)p - (uintptr_t)start; o = (o + 3) & ~(uintptr_t)3; return (const WORD*)((const uint8_t*)start + o); }
static HWND dlg_bauen(HINSTANCE inst, const void* tmpl, HWND owner, DLGPROC proc, LPARAM param, int modal) {
    const WORD* st = (const WORD*)tmpl; const WORD* p = st; int ex = (p[0] == 1 && p[1] == 0xFFFF); DWORD style, exs; int cdit, X, Y, CX, CY;
    if (ex) { p += 4; exs = *(const DWORD*)p; p += 2; style = *(const DWORD*)p; p += 2; } else { style = *(const DWORD*)p; p += 2; exs = *(const DWORD*)p; p += 2; }
    cdit = *p++; X = (short)*p++; Y = (short)*p++; CX = (short)*p++; CY = (short)*p++;
    char tmp[256], cls[64], titel[256]; int ord; p = zeichenkette(p, tmp, sizeof tmp, &ord); p = zeichenkette(p, cls, sizeof cls, &ord); p = zeichenkette(p, titel, sizeof titel, &ord);
    if (style & DS_SETFONT) { p += ex ? 3 : 1; char f[64]; p = zeichenkette(p, f, sizeof f, &ord); }
    int sw = GetSystemMetrics(SM_CXSCREEN), sh = GetSystemMetrics(SM_CYSCREEN); int bx = 8, by = 16;
    while (bx > 5 && CX * bx / 4 + 10 > sw - 10) bx--; while (by > 9 && CY * by / 8 + 28 > sh - 40) by--;
    WNDCLASSA wc; if (!GetClassInfoA(NULL, "#32770", &wc)) { memset(&wc, 0, sizeof wc); wc.lpfnWndProc = dlg_wp; wc.lpszClassName = "#32770"; wc.cbWndExtra = 30; wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1); RegisterClassA(&wc); }
    int cw = CX * bx / 4, chh = CY * by / 8; int child = (style & WS_CHILD) && owner; int ow = child ? cw : cw + 10, oh = child ? chh : chh + 28;
    int px = child ? X * bx / 4 : (sw - ow) / 2, py = child ? Y * by / 8 : (sh - oh) / 3; if (!child) style = (style & ~(DWORD)WS_VISIBLE) | WS_CAPTION | WS_SYSMENU;
    struct dlg* d = calloc(1, sizeof *d); if (!d) return 0; d->proc = proc; d->modal = modal; d->bx = bx; d->by = by; int slot = -1; for (int i = 0; i < 64; i++) if (!dt[i]) { slot = i; break; } if (slot < 0) { free(d); return 0; }
    dt[slot] = d; const char* nm = cls[0] ? cls : "#32770"; WNDCLASSA wc2; if (cls[0] && !GetClassInfoA(NULL, cls, &wc2)) nm = "#32770";
    HWND h = CreateWindowExA(exs, nm, titel, style & ~(DWORD)WS_VISIBLE, px, py, ow, oh, owner, 0, inst, 0); if (!h) { dt[slot] = 0; free(d); return 0; }
    d->h = h; SetWindowLongPtrA(h, DWLP_DLGPROC, (LONG_PTR)proc); if (strcmp(nm, "#32770")) { /* eigene Klasse: Dialog-Proc als Unterklasse einhaengen */ }
    for (int i = 0; i < cdit; i++) {
        p = ausrichten(p, st); DWORD is, ie; int ix, iy, icx, icy; DWORD id;
        if (ex) { p += 2; ie = *(const DWORD*)p; p += 2; is = *(const DWORD*)p; p += 2; } else { is = *(const DWORD*)p; p += 2; ie = *(const DWORD*)p; p += 2; }
        ix = (short)*p++; iy = (short)*p++; icx = (short)*p++; icy = (short)*p++; if (ex) { id = *(const DWORD*)p; p += 2; } else id = *p++;
        char ic[64], it[512]; int co, to; if (*p == 0xFFFF) { co = p[1]; p += 2; ic[0] = 0; static const char* k[] = { "", "", "", "", "", "BUTTON", "EDIT", "STATIC", "LISTBOX", "SCROLLBAR", "COMBOBOX" }; (void)k; const char* nn = co == 0x80 ? "BUTTON" : co == 0x81 ? "EDIT" : co == 0x82 ? "STATIC" : co == 0x83 ? "LISTBOX" : co == 0x84 ? "SCROLLBAR" : co == 0x85 ? "COMBOBOX" : "STATIC"; strcpy(ic, nn); }
        else { p = zeichenkette(p, ic, sizeof ic, &co); }
        p = zeichenkette(p, it, sizeof it, &to); if (to >= 0) it[0] = 0; int extra = *p++; p = (const WORD*)((const uint8_t*)p + extra);
        CreateWindowExA(ie, ic, it, is | WS_CHILD, ix * bx / 4, iy * by / 8, icx * bx / 4, icy * by / 8, h, (HMENU)(INT_PTR)(id & 0xFFFF), inst, 0);
    }
    LRESULT r = SendMessageA(h, WM_INITDIALOG, (WPARAM)tabstopp(h, NULL, 0), param);
    if (r) { HWND f = tabstopp(h, NULL, 0); if (f) { SetFocus(f); ersttext(f); } }
    return h;
}
static HWND dlg_vorl(HINSTANCE inst, LPCSTR name, int wide, const void** t) {
    HRSRC r = wide ? w95_FindResourceW(inst, (LPCWSTR)name, (LPCWSTR)(uintptr_t)RT_DIALOG) : w95_FindResourceA(inst, name, (LPCSTR)(uintptr_t)RT_DIALOG); if (!r) return 0; *t = w95_LockResource(w95_LoadResource(inst, r)); return (HWND)1;
}
static INT_PTR modal_lauf(HWND h, HWND owner) {
    struct dlg* d = dlg_hol(h); if (!d) return -1; if (owner) EnableWindow(owner, FALSE); ShowWindow(h, SW_SHOW); InvalidateRect(h, 0, TRUE); UpdateWindow(h);
    MSG msg; while (!d->fertig) { int g = (int)GetMessageA(&msg, 0, 0, 0); if (g <= 0) { if (g == 0) PostQuitMessage((int)msg.wParam); break; } if (!w95_IsDialogMessageA(h, &msg)) { TranslateMessage(&msg); DispatchMessageA(&msg); } }
    INT_PTR r = d->erg; if (owner) EnableWindow(owner, TRUE); DestroyWindow(h); return r;
}
INT_PTR WINAPI w95_DialogBoxIndirectParamA(HINSTANCE i, LPCDLGTEMPLATEA t, HWND o, DLGPROC p, LPARAM a) { HWND h = dlg_bauen(i, t, o, p, a, 1); return h ? modal_lauf(h, o) : -1; }
INT_PTR WINAPI w95_DialogBoxIndirectParamW(HINSTANCE i, LPCDLGTEMPLATEW t, HWND o, DLGPROC p, LPARAM a) { return w95_DialogBoxIndirectParamA(i, (LPCDLGTEMPLATEA)t, o, p, a); }
INT_PTR WINAPI w95_DialogBoxParamA(HINSTANCE i, LPCSTR n, HWND o, DLGPROC p, LPARAM a) { const void* t; if (!dlg_vorl(i, n, 0, &t)) return -1; return w95_DialogBoxIndirectParamA(i, t, o, p, a); }
INT_PTR WINAPI w95_DialogBoxParamW(HINSTANCE i, LPCWSTR n, HWND o, DLGPROC p, LPARAM a) { const void* t; if (!dlg_vorl(i, (LPCSTR)n, 1, &t)) return -1; return w95_DialogBoxIndirectParamA(i, t, o, p, a); }
HWND WINAPI w95_CreateDialogIndirectParamA(HINSTANCE i, LPCDLGTEMPLATEA t, HWND o, DLGPROC p, LPARAM a) { HWND h = dlg_bauen(i, t, o, p, a, 0); if (h) { DWORD st = *(const DWORD*)t; if (((const WORD*)t)[1] == 0xFFFF) st = *(const DWORD*)((const WORD*)t + 6); if (st & WS_VISIBLE) { ShowWindow(h, SW_SHOW); InvalidateRect(h, 0, TRUE); } } return h; }
HWND WINAPI w95_CreateDialogIndirectParamW(HINSTANCE i, LPCDLGTEMPLATEW t, HWND o, DLGPROC p, LPARAM a) { return w95_CreateDialogIndirectParamA(i, (LPCDLGTEMPLATEA)t, o, p, a); }
HWND WINAPI w95_CreateDialogParamA(HINSTANCE i, LPCSTR n, HWND o, DLGPROC p, LPARAM a) { const void* t; if (!dlg_vorl(i, n, 0, &t)) return 0; return w95_CreateDialogIndirectParamA(i, t, o, p, a); }
HWND WINAPI w95_CreateDialogParamW(HINSTANCE i, LPCWSTR n, HWND o, DLGPROC p, LPARAM a) { const void* t; if (!dlg_vorl(i, (LPCSTR)n, 1, &t)) return 0; return w95_CreateDialogIndirectParamA(i, t, o, p, a); }
/* Wie Windows: EndDialog weckt die Nachrichtenschleife des Dialogs (WM_NULL). Ohne das wartete DialogBox weiter auf die naechste
 * Nachricht, wenn EndDialog aus einer inneren Schleife kam - der Steam-Installer blieb nach "Fertig stellen" offen. */
BOOL WINAPI w95_EndDialog(HWND h, INT_PTR r) { struct dlg* d = dlg_hol(h); if (!d) return FALSE; d->erg = r; d->fertig = 1; if (!d->modal) ShowWindow(h, SW_HIDE); else PostMessageA(h, WM_NULL, 0, 0); return TRUE; }
LRESULT WINAPI w95_DefDlgProcA(HWND h, UINT m, WPARAM wp, LPARAM lp) { return dlg_def(h, m, wp, lp); }
LRESULT WINAPI w95_DefDlgProcW(HWND h, UINT m, WPARAM wp, LPARAM lp) { return dlg_def(h, m, wp, lp); }
LONG WINAPI w95_GetDialogBaseUnits(void) { return MAKELONG(8, 16); }
BOOL WINAPI w95_MapDialogRect(HWND h, LPRECT r) { struct dlg* d = dlg_hol(h); int bx = d ? d->bx : 8, by = d ? d->by : 16; if (!r) return FALSE; r->left = r->left * bx / 4; r->right = r->right * bx / 4; r->top = r->top * by / 8; r->bottom = r->bottom * by / 8; return TRUE; }

/* ───── Dlg-Hilfsfunktionen ───── */
LRESULT WINAPI w95_SendDlgItemMessageA(HWND h, int id, UINT m, WPARAM wp, LPARAM lp) { HWND c = GetDlgItem(h, id); return c ? SendMessageA(c, m, wp, lp) : 0; }
LRESULT WINAPI w95_SendDlgItemMessageW(HWND h, int id, UINT m, WPARAM wp, LPARAM lp) { HWND c = GetDlgItem(h, id); return c ? SendMessageW(c, m, wp, lp) : 0; }
BOOL WINAPI w95_SetDlgItemTextA(HWND h, int id, LPCSTR s) { HWND c = GetDlgItem(h, id); return c ? SetWindowTextA(c, s) : FALSE; }
BOOL WINAPI w95_SetDlgItemTextW(HWND h, int id, LPCWSTR s) { HWND c = GetDlgItem(h, id); return c ? SetWindowTextW(c, s) : FALSE; }
UINT WINAPI w95_GetDlgItemTextA(HWND h, int id, LPSTR s, int max) { HWND c = GetDlgItem(h, id); if (!c) { if (max > 0) s[0] = 0; return 0; } return GetWindowTextA(c, s, max); }
UINT WINAPI w95_GetDlgItemTextW(HWND h, int id, LPWSTR s, int max) { HWND c = GetDlgItem(h, id); if (!c) { if (max > 0) s[0] = 0; return 0; } return GetWindowTextW(c, s, max); }
BOOL WINAPI w95_SetDlgItemInt(HWND h, int id, UINT v, BOOL sg) { char t[24]; if (sg && (int)v < 0) wsprintfA(t, "%d", (int)v); else wsprintfA(t, "%u", v); return w95_SetDlgItemTextA(h, id, t); }
UINT WINAPI w95_GetDlgItemInt(HWND h, int id, BOOL* ok, BOOL sg) {
    char t[32]; if (ok) *ok = FALSE; if (!w95_GetDlgItemTextA(h, id, t, sizeof t)) return 0; const char* p = t; while (*p == ' ') p++; int neg = 0; if (sg && *p == '-') { neg = 1; p++; }
    if (*p < '0' || *p > '9') return 0; unsigned long long v = 0; while (*p >= '0' && *p <= '9') { v = v * 10 + (*p - '0'); if (v > 0xFFFFFFFFull) return 0; p++; } if (*p) return 0; if (ok) *ok = TRUE; return neg ? (UINT)(-(int)v) : (UINT)v;
}
BOOL WINAPI w95_CheckDlgButton(HWND h, int id, UINT s) { HWND c = GetDlgItem(h, id); if (!c) return FALSE; SendMessageA(c, BM_SETCHECK, s, 0); return TRUE; }
UINT WINAPI w95_IsDlgButtonChecked(HWND h, int id) { HWND c = GetDlgItem(h, id); return c ? (UINT)SendMessageA(c, BM_GETCHECK, 0, 0) : 0; }
BOOL WINAPI w95_CheckRadioButton(HWND h, int a, int b, int sel) { for (int i = a; i <= b; i++) { HWND c = GetDlgItem(h, i); if (c) SendMessageA(c, BM_SETCHECK, i == sel, 0); } return TRUE; }
BOOL WINAPI w95_IsChild(HWND par, HWND c) { while (c) { c = GetParent(c); if (c == par) return TRUE; } return FALSE; }

/* ───── TaskDialogIndirect (comctl32) fuer die 32-Bit-Fassung ─────
 * Wird als Meldungsfenster gezeigt (Hauptanweisung + Inhalt). TASKDIALOGCONFIG ist gepackt; x86: Titel bei 20, Hauptanweisung 28,
 * Inhalt 32, Knopfzahl 36, Knopfliste 40 (Eintrag: Kennung, Text). Die x64-Fassung steht in kompat2.c. Ohne diese Funktion beendete sich
 * Squirrel-Setup (Claude-Setup.exe) ohne jede Meldung, wenn .NET fehlt. */
#ifndef _WIN64
/* 32 Bit: ntdatei.c ruft diese Funktion (x64: kompat3.c, in der 32-Bit-Fassung nicht gebaut); Naeherung: Daten des Laufwerks C: */
BOOL WINAPI w95_GetVolumeInformationByHandleW(HANDLE h, WCHAR* name, DWORD nn, DWORD* ser, DWORD* maxk, DWORD* fl, WCHAR* fs, DWORD fsn) {
    (void)h; return GetVolumeInformationW(L"C:\\", name, nn, ser, maxk, fl, fs, fsn);
}
HRESULT WINAPI w95_TaskDialogIndirect(const BYTE* c, int* knopf, int* radio, BOOL* haken) {
    if (!c) return E_INVALIDARG;
    DWORD ger = *(const DWORD*)(c + 12), allg = *(const DWORD*)(c + 16);
    HWND eltern = *(HWND*)(c + 4);
    const WCHAR* titel = *(const WCHAR* const*)(c + 20), *haupt = *(const WCHAR* const*)(c + 28), *inhalt = *(const WCHAR* const*)(c + 32);
    UINT nk = *(const UINT*)(c + 36); const BYTE* kl = *(const BYTE* const*)(c + 40);
    (void)ger;
    HINSTANCE hi = *(HINSTANCE*)(c + 8);
    /* Zeichenketten als Ressourcen-Nummer (MAKEINTRESOURCE): aus dem Programm laden (Squirrel-Setup tut das) */
    WCHAR bt[160], bh[512], bi[1024];
    if ((uintptr_t)titel < 0x10000) { if (titel && LoadStringW(hi, (UINT)(uintptr_t)titel, bt, 160) > 0) titel = bt; else titel = L""; }
    if ((uintptr_t)haupt < 0x10000) { if (haupt && LoadStringW(hi, (UINT)(uintptr_t)haupt, bh, 512) > 0) haupt = bh; else haupt = 0; }
    if ((uintptr_t)inhalt < 0x10000) { if (inhalt && LoadStringW(hi, (UINT)(uintptr_t)inhalt, bi, 1024) > 0) inhalt = bi; else inhalt = 0; }
    WCHAR t[2048]; int n = 0;
    for (const WCHAR* p = haupt; p && *p && n < 1000; p++) t[n++] = *p;
    if (haupt && inhalt) { t[n++] = '\n'; t[n++] = '\n'; }
    for (const WCHAR* p = inhalt; p && *p && n < 2040; p++) t[n++] = *p;
    t[n] = 0;
    UINT typ = MB_OK; int ja = IDOK, nein = IDCANCEL;
    if (nk >= 2 && kl) { typ = MB_YESNO; ja = *(const int*)(kl + 0); nein = *(const int*)(kl + 8); }
    else if (nk == 1 && kl) { ja = *(const int*)(kl + 0); }
    else if (allg & 0x6) { typ = (allg & 0x4) ? MB_YESNO : MB_OK; ja = IDYES; nein = IDNO; }   /* TDCBF_YES_BUTTON 2, TDCBF_NO_BUTTON 4 */
    else if (allg & 0x8) { typ = MB_OKCANCEL; ja = IDOK; nein = IDCANCEL; }                    /* TDCBF_CANCEL_BUTTON 8 */
    int r = MessageBoxW(eltern, t, titel, typ);
    if (knopf) *knopf = (r == IDYES || r == IDOK) ? ja : nein;
    if (radio) *radio = 0; if (haken) *haken = FALSE;
    return S_OK;
}
#endif
