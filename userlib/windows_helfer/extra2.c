/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* w95crt.dll, Zusatzteil 2 (Stufe 5b): user32 / gdi32 / comctl32 — Zwischenablage, Eigenschaften, Monitor, Platzierung, Bildlisten ... */
#include <windows.h>
#include <stdint.h>
#include <string.h>
#include <wchar.h>
#include <wctype.h>

#define W WINAPI
#ifndef CLR_NONE
#define CLR_NONE 0xFFFFFFFFu
#endif
__declspec(dllimport) int w95k_ChildList(HWND h, HWND* buf, int max);

/* ───── Zwischenablage (im Prozess; Text, ANSI und Unicode) ───── */
#define CBN 16
static struct { UINT fmt; HANDLE h; } cb[CBN];
static int cb_offen;
static UINT cb_naechste = 0xC000;
BOOL W w95_OpenClipboard(HWND h) { (void)h; if (cb_offen) return FALSE; cb_offen = 1; return TRUE; }
BOOL W w95_CloseClipboard(void) { cb_offen = 0; return TRUE; }
BOOL W w95_EmptyClipboard(void) { for (int i = 0; i < CBN; i++) { if (cb[i].h) GlobalFree(cb[i].h); cb[i].h = 0; cb[i].fmt = 0; } return TRUE; }
HANDLE W w95_SetClipboardData(UINT f, HANDLE h) {
    for (int i = 0; i < CBN; i++) if (cb[i].fmt == f) { if (cb[i].h && cb[i].h != h) GlobalFree(cb[i].h); cb[i].h = h; return h; }
    for (int i = 0; i < CBN; i++) if (!cb[i].fmt) { cb[i].fmt = f; cb[i].h = h; return h; }
    return 0;
}
HANDLE W w95_GetClipboardData(UINT f) { for (int i = 0; i < CBN; i++) if (cb[i].fmt == f) return cb[i].h; return 0; }
BOOL W w95_IsClipboardFormatAvailable(UINT f) { for (int i = 0; i < CBN; i++) if (cb[i].fmt == f && cb[i].h) return TRUE; return FALSE; }
UINT W w95_RegisterClipboardFormatW(const wchar_t* n) { (void)n; return cb_naechste++; }
HWND W w95_SetClipboardViewer(HWND h) { (void)h; return 0; }
BOOL W w95_ChangeClipboardChain(HWND h, HWND n) { (void)h; (void)n; return TRUE; }

/* ───── Eingabemarke (Caret): unsichtbar, aber gueltig ───── */
static int caret_x, caret_y;
BOOL W w95_CreateCaret(HWND h, HBITMAP b, int w, int hh) { (void)h; (void)b; (void)w; (void)hh; return TRUE; }
BOOL W w95_DestroyCaret(void) { return TRUE; }
BOOL W w95_SetCaretPos(int x, int y) { caret_x = x; caret_y = y; return TRUE; }
BOOL W w95_ShowCaret(HWND h) { (void)h; return TRUE; }
BOOL W w95_HideCaret(HWND h) { (void)h; return TRUE; }
UINT W w95_GetCaretBlinkTime(void) { return 530; }
UINT W w95_GetDoubleClickTime(void) { return 500; }
LONG W w95_GetMessageTime(void) { return (LONG)GetTickCount(); }
HKL W w95_GetKeyboardLayout(DWORD t) { (void)t; return (HKL)(uintptr_t)0x04070407; }
void W w95_mouse_event(DWORD f, DWORD x, DWORD y, DWORD d, ULONG_PTR e) { (void)f; (void)x; (void)y; (void)d; (void)e; }
int W w95_ToAscii(UINT vk, UINT sc, const BYTE* ks, WORD* o, UINT f) { (void)sc; (void)f; int sh = ks && (ks[VK_SHIFT] & 0x80); if (vk >= 'A' && vk <= 'Z') { *o = (WORD)(sh ? vk : vk + 32); return 1; } if (vk >= '0' && vk <= '9') { *o = (WORD)vk; return 1; } if (vk == VK_SPACE) { *o = ' '; return 1; } return 0; }
void W w95_NotifyWinEvent(DWORD e, HWND h, LONG o, LONG c) { (void)e; (void)h; (void)o; (void)c; }
BOOL W w95_FlashWindowEx(void* f) { (void)f; return TRUE; }
BOOL W w95_LockWindowUpdate(HWND h) { (void)h; return TRUE; }
BOOL W w95_SetLayeredWindowAttributes(HWND h, COLORREF k, BYTE a, DWORD f) { (void)h; (void)k; (void)a; (void)f; return TRUE; }
BOOL W w95_SetRectEmpty(RECT* r) { r->left = r->top = r->right = r->bottom = 0; return TRUE; }
int W w95_GetUpdateRgn(HWND h, HRGN r, BOOL e) { (void)h; (void)r; (void)e; return 1; /* SIMPLEREGION */ }
HDC W w95_GetDCEx(HWND h, HRGN r, DWORD f) { (void)r; (void)f; return GetDC(h); }
BOOL W w95_ScrollWindow(HWND h, int dx, int dy, const RECT* r, const RECT* c) { (void)dx; (void)dy; (void)r; (void)c; return InvalidateRect(h, 0, TRUE); }
BOOL W w95_GetMenuBarInfo(HWND h, LONG o, LONG i, void* p) { (void)h; (void)o; (void)i; (void)p; return FALSE; }
BOOL W w95_GetComboBoxInfo(HWND h, void* p) { (void)h; (void)p; return FALSE; }
HWND W w95_GetLastActivePopup(HWND h) { return h; }
HWND W w95_FindWindowW(const wchar_t* c, const wchar_t* n) { (void)c; (void)n; return 0; }
HWND W w95_FindWindowExW(HWND p, HWND a, const wchar_t* c, const wchar_t* n) { (void)p; (void)a; (void)c; (void)n; return 0; }
BOOL W w95_NotifyUnused(void) { return TRUE; }
BOOL W w95_IsCharAlphaW(wchar_t c) { return iswalpha(c) != 0; }
BOOL W w95_IsCharAlphaNumericW(wchar_t c) { return iswalnum(c) != 0; }
BOOL W w95_IsCharLowerW(wchar_t c) { return iswlower(c) != 0; }
wchar_t* W w95_CharLowerW(wchar_t* s) { if ((uintptr_t)s < 0x10000) return (wchar_t*)(uintptr_t)towlower((wint_t)(uintptr_t)s); for (wchar_t* p = s; *p; p++) *p = (wchar_t)towlower(*p); return s; }
wchar_t* W w95_CharUpperW(wchar_t* s) { if ((uintptr_t)s < 0x10000) return (wchar_t*)(uintptr_t)towupper((wint_t)(uintptr_t)s); for (wchar_t* p = s; *p; p++) *p = (wchar_t)towupper(*p); return s; }
static wchar_t rwm_n[32][64]; static int rwm_c;
UINT W w95_RegisterWindowMessageW(const wchar_t* s) { for (int i = 0; i < rwm_c; i++) if (!wcsncmp(rwm_n[i], s, 63)) return 0xC000 + 0x100 + i; if (rwm_c >= 32) return 0xC0FF; wcsncpy(rwm_n[rwm_c], s, 63); return 0xC000 + 0x100 + rwm_c++; }

/* ───── Fenstereigenschaften (Props) ───── */
#define PN 128
static struct { HWND h; wchar_t n[48]; uintptr_t atom; HANDLE v; int used; } pr[PN];
static int prop_find(HWND h, const wchar_t* n) { for (int i = 0; i < PN; i++) if (pr[i].used && pr[i].h == h) { if ((uintptr_t)n < 0x10000 ? pr[i].atom == (uintptr_t)n : (!pr[i].atom && !wcsncmp(pr[i].n, n, 47))) return i; } return -1; }
BOOL W w95_SetPropW(HWND h, const wchar_t* n, HANDLE v) {
    int i = prop_find(h, n); if (i < 0) { for (i = 0; i < PN && pr[i].used; i++); if (i == PN) return FALSE; pr[i].used = 1; pr[i].h = h; if ((uintptr_t)n < 0x10000) { pr[i].atom = (uintptr_t)n; pr[i].n[0] = 0; } else { pr[i].atom = 0; wcsncpy(pr[i].n, n, 47); pr[i].n[47] = 0; } }
    pr[i].v = v; return TRUE;
}
HANDLE W w95_GetPropW(HWND h, const wchar_t* n) { int i = prop_find(h, n); return i < 0 ? 0 : pr[i].v; }
HANDLE W w95_RemovePropW(HWND h, const wchar_t* n) { int i = prop_find(h, n); if (i < 0) return 0; pr[i].used = 0; return pr[i].v; }

/* ───── Monitor (genau einer) ───── */
typedef struct { DWORD cbSize; RECT rcMonitor, rcWork; DWORD dwFlags; } MONINFO;
HMONITOR W w95_MonitorFromWindow(HWND h, DWORD f) { (void)h; (void)f; return (HMONITOR)(uintptr_t)1; }
HMONITOR W w95_MonitorFromPoint(POINT p, DWORD f) { (void)p; (void)f; return (HMONITOR)(uintptr_t)1; }
HMONITOR W w95_MonitorFromRect(const RECT* r, DWORD f) { (void)r; (void)f; return (HMONITOR)(uintptr_t)1; }
BOOL W w95_GetMonitorInfoW(HMONITOR m, MONINFO* i) { (void)m; if (!i) return FALSE; i->rcMonitor.left = i->rcMonitor.top = 0; i->rcMonitor.right = GetSystemMetrics(SM_CXSCREEN); i->rcMonitor.bottom = GetSystemMetrics(SM_CYSCREEN); i->rcWork = i->rcMonitor; i->rcWork.bottom -= 28; i->dwFlags = 1; if (i->cbSize >= sizeof(MONINFO) + 64) { wchar_t* n = (wchar_t*)((BYTE*)i + sizeof(MONINFO)); wcscpy(n, L"\\\\.\\DISPLAY1"); } return TRUE; }

/* ───── Fensterplatzierung, Verzoegertes Positionieren ───── */
typedef struct { UINT length, flags, showCmd; POINT ptMinPosition, ptMaxPosition; RECT rcNormalPosition; } WPLACE;
BOOL W w95_GetWindowPlacement(HWND h, WPLACE* p) { RECT r; if (!GetWindowRect(h, &r)) return FALSE; p->length = sizeof *p; p->flags = 0; p->showCmd = IsIconic(h) ? SW_SHOWMINIMIZED : IsZoomed(h) ? SW_SHOWMAXIMIZED : SW_SHOWNORMAL; p->ptMinPosition.x = p->ptMinPosition.y = -1; p->ptMaxPosition.x = p->ptMaxPosition.y = -1; p->rcNormalPosition = r; return TRUE; }
BOOL W w95_SetWindowPlacement(HWND h, const WPLACE* p) { const RECT* r = &p->rcNormalPosition; SetWindowPos(h, 0, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE); ShowWindow(h, (int)p->showCmd); return TRUE; }
typedef struct { int n, max; struct { HWND h, after; int x, y, cx, cy; UINT f; } e[32]; } DEFER;
HANDLE W w95_BeginDeferWindowPos(int n) { DEFER* d = (DEFER*)LocalAlloc(LMEM_FIXED, sizeof *d); if (!d) return 0; d->n = 0; d->max = n < 32 ? n : 32; if (d->max < 1) d->max = 1; return d; }
HANDLE W w95_DeferWindowPos(HANDLE hd, HWND h, HWND after, int x, int y, int cx, int cy, UINT f) {
    DEFER* d = (DEFER*)hd; if (!d) return 0;
    if (d->n >= 32) { SetWindowPos(h, after, x, y, cx, cy, f); return hd; }
    int i = d->n++; d->e[i].h = h; d->e[i].after = after; d->e[i].x = x; d->e[i].y = y; d->e[i].cx = cx; d->e[i].cy = cy; d->e[i].f = f; return hd;
}
BOOL W w95_EndDeferWindowPos(HANDLE hd) { DEFER* d = (DEFER*)hd; if (!d) return FALSE; for (int i = 0; i < d->n; i++) SetWindowPos(d->e[i].h, d->e[i].after, d->e[i].x, d->e[i].y, d->e[i].cx, d->e[i].cy, d->e[i].f); LocalFree(d); return TRUE; }

/* ───── Fenster-Suche / Koordinaten ───── */
typedef BOOL (CALLBACK *ENUMCB)(HWND, LPARAM);
BOOL W w95_EnumChildWindows(HWND p, ENUMCB f, LPARAM l) { HWND k[128]; int n = w95k_ChildList(p, k, 128); for (int i = 0; i < n; i++) { if (!f(k[i], l)) return FALSE; w95_EnumChildWindows(k[i], f, l); } return TRUE; }
BOOL W w95_EnumThreadWindows(DWORD t, ENUMCB f, LPARAM l) { (void)t; (void)f; (void)l; return TRUE; }
HWND W w95_ChildWindowFromPointEx(HWND p, POINT pt, UINT f) {
    (void)f; HWND k[128]; int n = w95k_ChildList(p, k, 128); for (int i = n - 1; i >= 0; i--) { RECT r; POINT o = pt; MapWindowPoints(p, 0, &o, 1); if (GetWindowRect(k[i], &r) && IsWindowVisible(k[i]) && o.x >= r.left && o.x < r.right && o.y >= r.top && o.y < r.bottom) return k[i]; } return p;
}
HWND W w95_ChildWindowFromPoint(HWND p, POINT pt) { return w95_ChildWindowFromPointEx(p, pt, 0); }
/* WindowFromPoint: pt in Bildschirmkoordinaten; vom obersten Fenster abwaerts das tiefste sichtbare Kindfenster unter dem Punkt
 * (vorher wurde pt auf jeder Ebene als Client-Koordinate gelesen: in verschachtelten Fenstern falsch - Tk-Knoepfe meldeten
 * beim Klick "Maus hat den Knopf verlassen") */
HWND W w95_WindowFromPoint(POINT pt) {
    HWND r = GetDesktopWindow();
    for (int t = 0; t < 16; t++) {
        HWND k[128]; int n = w95k_ChildList(r, k, 128), gef = -1;
        for (int i = n - 1; i >= 0; i--) { RECT q; if (IsWindowVisible(k[i]) && GetWindowRect(k[i], &q) && pt.x >= q.left && pt.x < q.right && pt.y >= q.top && pt.y < q.bottom) { gef = i; break; } }
        if (gef < 0) break;
        r = k[gef];
    }
    return r == GetDesktopWindow() ? 0 : r;
}
HWND W w95_GetAncestor(HWND h, UINT f) { if (f == 2) { HWND p = h, q; while ((q = GetParent(p))) p = q; return p; } return GetParent(h); }
int W w95_MapWindowPoints(HWND a, HWND b, POINT* p, UINT n) {
    POINT oa = {0, 0}, ob = {0, 0}; if (a) ClientToScreen(a, &oa); if (b) ClientToScreen(b, &ob);
    int dx = oa.x - ob.x, dy = oa.y - ob.y; for (UINT i = 0; i < n; i++) { p[i].x += dx; p[i].y += dy; } return MAKELONG(dx, dy);
}

/* ───── SystemParametersInfo ───── */
/* Schriften der Fensterteile (NONCLIENTMETRICS, Symboltitel): wie Windows 10 "Segoe UI" 9 pt (die Hilfs-DLL bildet den Namen
 * auf die mitgelieferte Liberation Sans ab). Vorher waren die Namen leer: Chromium fragte DirectWrite nach der Familie ""
 * und danach nach "sans", fand keine, und baute die Ersatzschrift endlos verschachtelt neu - mit je einem Bildschirm-DC, bis
 * keine DCs mehr frei waren (Chromium beendet sich dann absichtlich, "GDI-Mangel"). */
static void lf_w(LOGFONTW* l, int h, int gewicht) { memset(l, 0, sizeof *l); l->lfHeight = h; l->lfWeight = gewicht; l->lfCharSet = DEFAULT_CHARSET; l->lfQuality = CLEARTYPE_QUALITY; wcscpy(l->lfFaceName, L"Segoe UI"); }
static void lf_a(LOGFONTA* l, int h, int gewicht) { memset(l, 0, sizeof *l); l->lfHeight = h; l->lfWeight = gewicht; l->lfCharSet = DEFAULT_CHARSET; l->lfQuality = CLEARTYPE_QUALITY; strcpy(l->lfFaceName, "Segoe UI"); }
static BOOL ncm(UINT u, void* p, int wide) {
    UINT gr = wide ? sizeof(NONCLIENTMETRICSW) : sizeof(NONCLIENTMETRICSA);
    if (!p || u < gr - 4) { SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }   /* mit oder ohne iPaddedBorderWidth */
    if (wide) {
        NONCLIENTMETRICSW* m = p; memset(m, 0, u); m->cbSize = u; m->iBorderWidth = 1; m->iScrollWidth = 17; m->iScrollHeight = 17; m->iCaptionWidth = 36; m->iCaptionHeight = 22;
        m->iSmCaptionWidth = 22; m->iSmCaptionHeight = 22; m->iMenuWidth = 19; m->iMenuHeight = 19;
        lf_w(&m->lfCaptionFont, -12, 400); lf_w(&m->lfSmCaptionFont, -12, 400); lf_w(&m->lfMenuFont, -12, 400); lf_w(&m->lfStatusFont, -12, 400); lf_w(&m->lfMessageFont, -12, 400);
    } else {
        NONCLIENTMETRICSA* m = p; memset(m, 0, u); m->cbSize = u; m->iBorderWidth = 1; m->iScrollWidth = 17; m->iScrollHeight = 17; m->iCaptionWidth = 36; m->iCaptionHeight = 22;
        m->iSmCaptionWidth = 22; m->iSmCaptionHeight = 22; m->iMenuWidth = 19; m->iMenuHeight = 19;
        lf_a(&m->lfCaptionFont, -12, 400); lf_a(&m->lfSmCaptionFont, -12, 400); lf_a(&m->lfMenuFont, -12, 400); lf_a(&m->lfStatusFont, -12, 400); lf_a(&m->lfMessageFont, -12, 400);
    }
    return TRUE;
}
static BOOL spi(UINT a, UINT u, void* p, int wide) {
    switch (a) {
    case 0x29: /* SPI_GETNONCLIENTMETRICS */ return ncm(u, p, wide);
    case 0x1F: /* SPI_GETICONTITLELOGFONT */ if (!p) return FALSE; if (wide) lf_w((LOGFONTW*)p, -12, 400); else lf_a((LOGFONTA*)p, -12, 400); return TRUE;
    case 0x30: /* SPI_GETWORKAREA */ if (p) { RECT* r = (RECT*)p; r->left = r->top = 0; r->right = GetSystemMetrics(SM_CXSCREEN); r->bottom = GetSystemMetrics(SM_CYSCREEN) - 28; } return TRUE;
    case 0x68: /* SPI_GETWHEELSCROLLLINES */ if (p) *(UINT*)p = 3; return TRUE;
    case 0x6A: /* SPI_GETWHEELSCROLLCHARS */ if (p) *(UINT*)p = 3; return TRUE;
    case 0x0A: /* SPI_GETBORDER */ case 0x4A: /* SPI_GETKEYBOARDCUES */ if (p) *(UINT*)p = 1; return TRUE;
    case 0x2000: case 0x1002: case 0x1012: case 0x1014: case 0x1024: case 0x103E: if (p) *(UINT*)p = 0; return TRUE;
    default: if (p && u == 0 && a >= 0x1000 && (a & 1) == 0) *(BOOL*)p = FALSE; return TRUE;
    }
}
BOOL W w95_SystemParametersInfoW(UINT a, UINT u, void* p, UINT f) { (void)f; return spi(a, u, p, 1); }
BOOL W w95_SystemParametersInfoA(UINT a, UINT u, void* p, UINT f) { (void)f; return spi(a, u, p, 0); }

/* ───── Maus verfolgen (WM_MOUSELEAVE/-HOVER werden hier nicht erzeugt; die Anforderung gilt als erfuellt) ───── */
BOOL W w95_TrackMouseEvent(void* t) { (void)t; return TRUE; }
BOOL W w95__TrackMouseEvent(void* t) { (void)t; return TRUE; }

/* ───── Symbole und Bilder: nur Platzhalter (kein Bild geladen) ───── */
BOOL WINAPI w95_DestroyIcon(HICON h);
BOOL W w95_DestroyCursor(HCURSOR h) { return w95_DestroyIcon((HICON)h); }

/* ───── gdi32 ───── */
BOOL W w95_DPtoLP(HDC d, POINT* p, int n) { (void)d; (void)p; (void)n; return TRUE; }
int W w95_GetClipRgn(HDC d, HRGN r) { (void)d; (void)r; return 0; }
BOOL W w95_OffsetWindowOrgEx(HDC d, int x, int y, POINT* o) { (void)d; (void)x; (void)y; if (o) o->x = o->y = 0; return TRUE; }
BOOL W w95_RectVisible(HDC d, const RECT* r) { (void)d; (void)r; return TRUE; }
BOOL W w95_GdiAlphaBlend(HDC d, int x, int y, int w, int h, HDC s, int sx, int sy, int sw, int sh, DWORD bf) { (void)bf; return StretchBlt(d, x, y, w, h, s, sx, sy, sw, sh, SRCCOPY); }
BOOL W w95_GetTextExtentExPointA(HDC d, const char* s, int n, int maxw, int* fit, int* dx, SIZE* sz) {
    int sum = 0, k = 0; SIZE t; for (int i = 0; i < n; i++) { if (!GetTextExtentPoint32A(d, s + i, 1, &t)) return FALSE; if (maxw > 0 && sum + t.cx > maxw) break; sum += t.cx; if (dx) dx[i] = sum; k++; }
    if (fit) *fit = k; if (sz) { GetTextExtentPoint32A(d, s, n, sz); } return TRUE;
}
BOOL W w95_GetTextExtentExPointW(HDC d, const wchar_t* s, int n, int maxw, int* fit, int* dx, SIZE* sz) {
    int sum = 0, k = 0; SIZE t; for (int i = 0; i < n; i++) { if (!GetTextExtentPoint32W(d, s + i, 1, &t)) return FALSE; if (maxw > 0 && sum + t.cx > maxw) break; sum += t.cx; if (dx) dx[i] = sum; k++; }
    if (fit) *fit = k; if (sz) { GetTextExtentPoint32W(d, s, n, sz); } return TRUE;
}
int W w95_StartDocW(HDC d, const void* i) { (void)d; (void)i; return 0; }
int W w95_StartPage(HDC d) { (void)d; return 0; }
int W w95_EndPage(HDC d) { (void)d; return 0; }
int W w95_EndDoc(HDC d) { (void)d; return 0; }

/* ───── Fenster-Unterklassen (comctl32 SetWindowSubclass & Co.) ───── */
typedef LRESULT (CALLBACK *SUBPROC)(HWND, UINT, WPARAM, LPARAM, UINT_PTR, DWORD_PTR);
#define SCN 64
static struct { HWND h; WNDPROC orig; int n; struct { SUBPROC p; UINT_PTR id; DWORD_PTR d; } e[8]; } sc[SCN];
static int sc_tief[SCN]; /* aktuelle Aufruftiefe je Fenster */
static LRESULT CALLBACK sc_proc(HWND h, UINT m, WPARAM wp, LPARAM lp);
static int sc_suche(HWND h) { for (int i = 0; i < SCN; i++) if (sc[i].h == h) return i; return -1; }
static LRESULT sc_weiter(int i, int k, HWND h, UINT m, WPARAM wp, LPARAM lp) {
    if (k < 0) return CallWindowProcA(sc[i].orig, h, m, wp, lp);
    int alt = sc_tief[i]; sc_tief[i] = k; SUBPROC p = sc[i].e[k].p; UINT_PTR id = sc[i].e[k].id; DWORD_PTR d = sc[i].e[k].d;
    LRESULT r = p(h, m, wp, lp, id, d); sc_tief[i] = alt; return r;
}
static LRESULT CALLBACK sc_proc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    int i = sc_suche(h); if (i < 0) return DefWindowProcA(h, m, wp, lp);
    if (m == WM_NCDESTROY) { WNDPROC o = sc[i].orig; int n = sc[i].n; SUBPROC ps[8]; UINT_PTR ids[8]; DWORD_PTR ds[8]; for (int k = 0; k < n; k++) { ps[k] = sc[i].e[k].p; ids[k] = sc[i].e[k].id; ds[k] = sc[i].e[k].d; }
        LRESULT r = sc_weiter(i, n - 1, h, m, wp, lp); (void)ps; (void)ids; (void)ds; (void)o; sc[i].h = 0; return r; }
    return sc_weiter(i, sc[i].n - 1, h, m, wp, lp);
}
BOOL W w95_SetWindowSubclass(HWND h, SUBPROC p, UINT_PTR id, DWORD_PTR d) {
    int i = sc_suche(h);
    if (i < 0) { for (i = 0; i < SCN && sc[i].h; i++); if (i == SCN) return FALSE; sc[i].h = h; sc[i].n = 0; sc[i].orig = (WNDPROC)GetWindowLongPtrA(h, GWLP_WNDPROC); sc_tief[i] = 0; SetWindowLongPtrA(h, GWLP_WNDPROC, (LONG_PTR)sc_proc); }
    for (int k = 0; k < sc[i].n; k++) if (sc[i].e[k].p == p && sc[i].e[k].id == id) { sc[i].e[k].d = d; return TRUE; }
    if (sc[i].n >= 8) return FALSE;
    sc[i].e[sc[i].n].p = p; sc[i].e[sc[i].n].id = id; sc[i].e[sc[i].n].d = d; sc[i].n++; return TRUE;
}
BOOL W w95_GetWindowSubclass(HWND h, SUBPROC p, UINT_PTR id, DWORD_PTR* d) { int i = sc_suche(h); if (i < 0) return FALSE; for (int k = 0; k < sc[i].n; k++) if (sc[i].e[k].p == p && sc[i].e[k].id == id) { if (d) *d = sc[i].e[k].d; return TRUE; } return FALSE; }
BOOL W w95_RemoveWindowSubclass(HWND h, SUBPROC p, UINT_PTR id) {
    int i = sc_suche(h); if (i < 0) return FALSE;
    for (int k = 0; k < sc[i].n; k++) if (sc[i].e[k].p == p && sc[i].e[k].id == id) {
        for (int j = k; j + 1 < sc[i].n; j++) sc[i].e[j] = sc[i].e[j + 1]; sc[i].n--;
        if (!sc[i].n) { SetWindowLongPtrA(h, GWLP_WNDPROC, (LONG_PTR)sc[i].orig); sc[i].h = 0; }
        return TRUE;
    }
    return FALSE;
}
LRESULT W w95_DefSubclassProc(HWND h, UINT m, WPARAM wp, LPARAM lp) { int i = sc_suche(h); if (i < 0) return DefWindowProcA(h, m, wp, lp); return sc_weiter(i, sc_tief[i] - 1, h, m, wp, lp); }


/* ───── shell32 SHCreateDirectory, oleaut32 BSTR ───── */
int W w95_SHCreateDirectory(HWND h, const wchar_t* p) { (void)h; char a[MAX_PATH]; WideCharToMultiByte(CP_ACP, 0, p, -1, a, sizeof a, 0, 0); a[MAX_PATH - 1] = 0; for (char* q = a + 3; *q; q++) if (*q == '\\') { *q = 0; CreateDirectoryA(a, 0); *q = '\\'; } return CreateDirectoryA(a, 0) || GetLastError() == ERROR_ALREADY_EXISTS ? 0 : 80; }
wchar_t* W w95_SysAllocStringLen(const wchar_t* s, UINT n) { BYTE* b = (BYTE*)LocalAlloc(LMEM_FIXED, 4 + (n + 1) * 2); if (!b) return 0; *(DWORD*)b = n * 2; wchar_t* r = (wchar_t*)(b + 4); if (s) memcpy(r, s, n * 2); else memset(r, 0, n * 2); r[n] = 0; return r; }
wchar_t* W w95_SysAllocString(const wchar_t* s) { return s ? w95_SysAllocStringLen(s, (UINT)wcslen(s)) : 0; }
void W w95_SysFreeString(wchar_t* s) { if (s) LocalFree((BYTE*)s - 4); }
UINT W w95_SysStringLen(const wchar_t* s) { return s ? *(DWORD*)((BYTE*)s - 4) / 2 : 0; }

/* ───── Bilder laden (Bitmaps echt, Symbole/Zeiger als Platzhalter-Handle) ───── */
static HBITMAP dib_zu_bitmap(const BYTE* d, DWORD n) {
    if (!d || n < 40) return 0;
    const BITMAPINFOHEADER* h = (const BITMAPINFOHEADER*)d; if (h->biSize < 40) return 0;
    DWORD farben = h->biClrUsed ? h->biClrUsed : (h->biBitCount <= 8 ? (1u << h->biBitCount) : 0);
    DWORD mask = (h->biCompression == 3 && h->biSize == 40) ? 12 : 0;
    const BYTE* bits = d + h->biSize + mask + farben * 4; if ((DWORD)(bits - d) > n) return 0;
    HDC dc = GetDC(0); HBITMAP b = CreateDIBitmap(dc, h, CBM_INIT, bits, (const BITMAPINFO*)d, DIB_RGB_COLORS); ReleaseDC(0, dc); return b;
}
static HBITMAP bmp_datei(const char* pfad) {
    HANDLE f = CreateFileA(pfad, GENERIC_READ, FILE_SHARE_READ, 0, OPEN_EXISTING, 0, 0); if (f == INVALID_HANDLE_VALUE) return 0;
    DWORD n = GetFileSize(f, 0); HBITMAP r = 0;
    if (n > 54 && n < 64u * 1024 * 1024) { BYTE* p = (BYTE*)LocalAlloc(LMEM_FIXED, n); DWORD g = 0; if (p) { if (ReadFile(f, p, n, &g, 0) && g == n && p[0] == 'B' && p[1] == 'M') { DWORD off = *(DWORD*)(p + 10); (void)off; r = dib_zu_bitmap(p + 14, n - 14); } LocalFree(p); } }
    CloseHandle(f); return r;
}
static HBITMAP bmp_ressource(HINSTANCE i, const void* name, int wide) {
    HRSRC r = wide ? FindResourceW(i, (LPCWSTR)name, (LPCWSTR)(uintptr_t)RT_BITMAP) : FindResourceA(i, (LPCSTR)name, (LPCSTR)(uintptr_t)RT_BITMAP);
    if (!r) return 0; HGLOBAL g = LoadResource(i, r); if (!g) return 0; return dib_zu_bitmap((const BYTE*)LockResource(g), SizeofResource(i, r));
}
HANDLE w95i_laden(HINSTANCE i, const void* name, int cx, int cy, UINT fl, int wide);
void w95i_zeichnen(HDC dc, int x, int y, int cx, int cy, HICON h, int maske);
__declspec(dllimport) uint64_t w95k_BlitARGB(HDC dc, int x, int y, int dw, int dh, const void* px, uint64_t pack);
BOOL WINAPI w95_DestroyIcon(HICON h);
static int cx_w, cy_w;
static HANDLE bild_laden(HINSTANCE i, const void* name, UINT t, UINT f, int wide) {
    if (t == IMAGE_BITMAP) {
        if (f & LR_LOADFROMFILE) { char a[MAX_PATH]; if (wide) WideCharToMultiByte(CP_ACP, 0, (LPCWSTR)name, -1, a, sizeof a, 0, 0); else { strncpy(a, (const char*)name, sizeof a - 1); } a[MAX_PATH - 1] = 0; return bmp_datei(a); }
        if (!i) i = GetModuleHandleA(0);
        return bmp_ressource(i, name, wide);
    }
    if (t == IMAGE_ICON) { HANDLE r = w95i_laden(i, name, cx_w, cy_w, f, wide); if (r) return r; }
    /* Zeiger und unbekannte Symbole: nur ein gueltiges Handle, damit Programme weiterlaufen */
    return (HANDLE)(uintptr_t)((t == IMAGE_CURSOR ? 0x70000 : 0x71000) + ((uintptr_t)name < 0x10000 ? (uintptr_t)name & 0xFFF : 0x800));
}
HANDLE W w95_LoadBitmapW(HINSTANCE i, const wchar_t* n) { return bild_laden(i ? i : GetModuleHandleA(0), n, IMAGE_BITMAP, 0, 1); }
HANDLE W w95_LoadBitmapA(HINSTANCE i, const char* n) { return bild_laden(i ? i : GetModuleHandleA(0), n, IMAGE_BITMAP, 0, 0); }
HANDLE W w95_LoadImageW(HINSTANCE i, const wchar_t* n, UINT t, int cx, int cy, UINT f) { cx_w = cx; cy_w = cy; return bild_laden(i, n, t, f, 1); }
HICON W w95_LoadIconW(HINSTANCE i, const wchar_t* n) { cx_w = 32; cy_w = 32; return (HICON)bild_laden(i, n, IMAGE_ICON, 0, 1); }
HICON W w95_LoadIconA(HINSTANCE i, const char* n) { cx_w = 32; cy_w = 32; return (HICON)bild_laden(i, n, IMAGE_ICON, 0, 0); }
HANDLE W w95_LoadImageA(HINSTANCE i, const char* n, UINT t, int cx, int cy, UINT f) { cx_w = cx; cy_w = cy; return bild_laden(i, n, t, f, 0); }

/* ───── comctl32: Bildliste (ein breiter Streifen, Transparenz ueber Farbschluessel) ───── */
typedef struct { int cx, cy, n, cap; HBITMAP bmp; HDC dc; COLORREF key; int masked; COLORREF bk; uint32_t** ipx; int ipxn; } ILIST;
HICON w95i_aus_argb(const uint32_t* px, int w, int h);
const uint32_t* w95i_px(HICON h, int* w, int* hh);
static void il_px_setzen(ILIST* l, int idx, const uint32_t* px, int w, int h) {
    if (idx >= l->ipxn) { int nn = idx + 16; uint32_t** np = (uint32_t**)realloc(l->ipx, (size_t)nn * sizeof *np); if (!np) return; memset(np + l->ipxn, 0, (size_t)(nn - l->ipxn) * sizeof *np); l->ipx = np; l->ipxn = nn; }
    free(l->ipx[idx]); l->ipx[idx] = 0; if (!px || w != l->cx || h != l->cy) return; l->ipx[idx] = (uint32_t*)malloc((size_t)w * h * 4); if (l->ipx[idx]) memcpy(l->ipx[idx], px, (size_t)w * h * 4);
}
static int il_platz(ILIST* l, int need) {
    if (need <= l->cap && l->bmp) return 1;
    int nc = l->cap > 0 ? l->cap : 4; while (nc < need) nc *= 2;
    HDC sd = GetDC(0); HBITMAP nb = CreateCompatibleBitmap(sd, nc * l->cx, l->cy); ReleaseDC(0, sd); if (!nb) return 0;
    HDC t = CreateCompatibleDC(0); HGDIOBJ ot = SelectObject(t, nb);
    RECT r = { 0, 0, nc * l->cx, l->cy }; HBRUSH br = CreateSolidBrush(RGB(255, 0, 255)); FillRect(t, &r, br); DeleteObject(br);
    SelectObject(t, ot); DeleteDC(t);
    if (l->bmp) { HDC o = CreateCompatibleDC(0), n2 = CreateCompatibleDC(0); HGDIOBJ a = SelectObject(o, l->bmp), b = SelectObject(n2, nb); BitBlt(n2, 0, 0, l->cap * l->cx, l->cy, o, 0, 0, SRCCOPY); SelectObject(o, a); SelectObject(n2, b); DeleteDC(o); DeleteDC(n2); DeleteObject(l->bmp); }
    l->bmp = nb; l->cap = nc; return 1;
}
HANDLE W w95_ImageList_Create(int cx, int cy, UINT f, int init, int grow) { (void)f; (void)grow; ILIST* l = (ILIST*)LocalAlloc(LMEM_FIXED | LMEM_ZEROINIT, sizeof *l); if (!l) return 0; l->cx = cx > 0 ? cx : 16; l->cy = cy > 0 ? cy : 16; l->bk = 0xFFFFFFFF; l->key = RGB(255, 0, 255); il_platz(l, init > 0 ? init : 4); return l; }
BOOL W w95_ImageList_Destroy(HANDLE h) { ILIST* l = (ILIST*)h; if (!l) return FALSE; for (int k = 0; k < l->ipxn; k++) free(l->ipx[k]); free(l->ipx); if (l->bmp) DeleteObject(l->bmp); LocalFree(l); return TRUE; }
static int il_hinzu(ILIST* l, HBITMAP b, int masked, COLORREF key) {
    if (!l || !b) return -1; BITMAP bm; if (!GetObject(b, sizeof bm, &bm)) return -1;
    int k = bm.bmWidth / l->cx; if (k < 1) k = 1; int first = l->n; if (!il_platz(l, first + k)) return -1;
    HDC s = CreateCompatibleDC(0), d = CreateCompatibleDC(0); HGDIOBJ os = SelectObject(s, b), od = SelectObject(d, l->bmp);
    StretchBlt(d, first * l->cx, 0, k * l->cx, l->cy, s, 0, 0, k * l->cx, bm.bmHeight < l->cy ? bm.bmHeight : l->cy, SRCCOPY);
    SelectObject(s, os); SelectObject(d, od); DeleteDC(s); DeleteDC(d);
    if (masked) { l->masked = 1; l->key = key == CLR_NONE ? RGB(255, 0, 255) : key; }
    l->n += k; return first;
}
int W w95_ImageList_AddMasked(HANDLE h, HBITMAP b, COLORREF c) { return il_hinzu((ILIST*)h, b, 1, c); }
int W w95_ImageList_Add(HANDLE h, HBITMAP b, HBITMAP m) { (void)m; return il_hinzu((ILIST*)h, b, 1, RGB(255, 0, 255)); }
int W w95_ImageList_GetImageCount(HANDLE h) { return h ? ((ILIST*)h)->n : 0; }
COLORREF W w95_ImageList_SetBkColor(HANDLE h, COLORREF c) { ILIST* l = (ILIST*)h; if (!l) return CLR_NONE; COLORREF o = l->bk; l->bk = c; return o; }
COLORREF W w95_ImageList_GetBkColor(HANDLE h) { return h ? ((ILIST*)h)->bk : CLR_NONE; }
int W w95_ImageList_ReplaceIcon(HANDLE h, int i, HICON ic) {
    ILIST* l = (ILIST*)h; if (!l) return -1; int idx = i;
    if (i < 0) { if (!il_platz(l, l->n + 1)) return -1; idx = l->n++; } else if (i >= l->n) return -1;
    HDC m = CreateCompatibleDC(0); HGDIOBJ o = SelectObject(m, l->bmp); RECT r = { idx * l->cx, 0, (idx + 1) * l->cx, l->cy }; HBRUSH br = CreateSolidBrush(RGB(255, 0, 255)); FillRect(m, &r, br); DeleteObject(br);
    w95i_zeichnen(m, idx * l->cx, 0, l->cx, l->cy, ic, 1); SelectObject(m, o); { int pw, ph; const uint32_t* pp = w95i_px(ic, &pw, &ph); il_px_setzen(l, idx, pp, pw, ph); } DeleteDC(m); l->masked = 1; l->key = RGB(255, 0, 255); return idx;
}
BOOL W w95_ImageList_Remove(HANDLE h, int i) { ILIST* l = (ILIST*)h; if (!l) return FALSE; if (i < 0) l->n = 0; else if (l->n > 0) l->n--; return TRUE; }
BOOL W w95_ImageList_Draw(HANDLE h, int i, HDC dc, int x, int y, UINT s) {
    ILIST* l = (ILIST*)h; (void)s; if (!l || i < 0 || i >= l->n) return FALSE;
    /* Aus einem Symbol (ReplaceIcon/AddIcon) liegen die echten ARGB-Pixel vor: mit Alpha mischen wie eine 32-Bit-Bildliste
     * unter Windows. Der Farbschluessel-Streifen kennt nur deckend/durchsichtig und verliert halbdurchsichtige Pixel
     * (Rufus: das "i" im Info-Symbol hat Deckkraft 127). */
    if (i < l->ipxn && l->ipx[i]) { w95k_BlitARGB(dc, x, y, l->cx, l->cy, l->ipx[i], (uint64_t)l->cx | ((uint64_t)l->cy << 20)); return TRUE; }
    HDC m = CreateCompatibleDC(0); HGDIOBJ o = SelectObject(m, l->bmp);
    if (l->masked) TransparentBlt(dc, x, y, l->cx, l->cy, m, i * l->cx, 0, l->cx, l->cy, l->key); else BitBlt(dc, x, y, l->cx, l->cy, m, i * l->cx, 0, SRCCOPY);
    SelectObject(m, o); DeleteDC(m); return TRUE;
}
HICON W w95_ImageList_GetIcon(HANDLE h, int i, UINT f) {
    ILIST* l = (ILIST*)h; (void)f; if (!l || i < 0 || i >= l->n) return 0;
    if (i < l->ipxn && l->ipx[i]) return w95i_aus_argb(l->ipx[i], l->cx, l->cy);
    uint32_t* p = (uint32_t*)calloc((size_t)l->cx * l->cy, 4); if (!p) return 0; HDC m = CreateCompatibleDC(0); HGDIOBJ o = SelectObject(m, l->bmp);
    for (int y = 0; y < l->cy; y++) for (int x = 0; x < l->cx; x++) { COLORREF c = GetPixel(m, i * l->cx + x, y); if (l->masked && (c & 0xFFFFFF) == (l->key & 0xFFFFFF)) continue; p[y * l->cx + x] = 0xFF000000u | ((c & 255) << 16) | (c & 0xFF00) | ((c >> 16) & 255); }
    SelectObject(m, o); DeleteDC(m); HICON r = w95i_aus_argb(p, l->cx, l->cy); free(p); return r;
}
BOOL W w95_ImageList_GetIconSize(HANDLE h, int* cx, int* cy) { ILIST* l = (ILIST*)h; if (!l) return FALSE; if (cx) *cx = l->cx; if (cy) *cy = l->cy; return TRUE; }
BOOL W w95_ImageList_SetIconSize(HANDLE h, int cx, int cy) { ILIST* l = (ILIST*)h; if (!l) return FALSE; if (l->bmp) DeleteObject(l->bmp); l->bmp = 0; l->cap = 0; l->cx = cx; l->cy = cy; l->n = 0; return il_platz(l, 4); }
BOOL W w95_ImageList_GetImageInfo(HANDLE h, int i, void* p) { ILIST* l = (ILIST*)h; if (!l || !p || i < 0 || i >= l->n) return FALSE; struct { HBITMAP bi, bm; RECT r; } *ii = p; ii->bi = l->bmp; ii->bm = 0; ii->r.left = i * l->cx; ii->r.top = 0; ii->r.right = (i + 1) * l->cx; ii->r.bottom = l->cy; return TRUE; }
BOOL W w95_ImageList_BeginDrag(HANDLE h, int i, int x, int y) { (void)h; (void)i; (void)x; (void)y; return FALSE; }
BOOL W w95_ImageList_DragEnter(HWND h, int x, int y) { (void)h; (void)x; (void)y; return FALSE; }
BOOL W w95_ImageList_DragMove(int x, int y) { (void)x; (void)y; return FALSE; }
BOOL W w95_ImageList_DragShowNolock(BOOL s) { (void)s; return FALSE; }
void W w95_ImageList_EndDrag(void) {}

long W w95_LoadIconWithScaleDown(HINSTANCE i, const wchar_t* n, int cx, int cy, HICON* out) { (void)cx; (void)cy; if (!out) return (long)0x80070057; { cx_w = cx; cy_w = cy; *out = (HICON)bild_laden(i, n, IMAGE_ICON, 0, 1); } return *out ? 0 : (long)0x80004005; }
long W w95_LoadIconMetric(HINSTANCE i, const wchar_t* n, int w, HICON* out) { (void)w; if (!out) return (long)0x80070057; { cx_w = cy_w = w ? 32 : 16; *out = (HICON)bild_laden(i, n, IMAGE_ICON, 0, 1); } return *out ? 0 : (long)0x80004005; }

/* ───── Geschichtete Fenster (WS_EX_LAYERED) ─────
 * UpdateLayeredWindow: das Programm liefert das ganze Fensterbild als Speicher-DC (oft 32 Bit mit Alpha). Hier wird das Fenster
 * verschoben/vergroessert, sichtbar gemacht und das Bild hineingezeichnet - mit Alpha ueber dem Fensterhintergrund, ohne echte
 * Durchsicht auf den Desktop (die gibt es im Fenstermanager nicht). Steams Fenster "Updating Steam" ist so ein Fenster; vorher fehlte
 * die Funktion und es blieb unsichtbar. */
BOOL W w95_UpdateLayeredWindow(HWND h, HDC dst, POINT* pt, SIZE* sz, HDC src, POINT* ps, COLORREF key, BLENDFUNCTION* bl, DWORD fl) {
    (void)dst; (void)key; (void)fl;
    RECT r; GetWindowRect(h, &r);
    int x = pt ? pt->x : r.left, y = pt ? pt->y : r.top;
    int w = sz ? sz->cx : r.right - r.left, hh = sz ? sz->cy : r.bottom - r.top;
    if (pt || sz) SetWindowPos(h, 0, x, y, w, hh, SWP_NOZORDER | SWP_NOACTIVATE);
    if (!IsWindowVisible(h)) ShowWindow(h, SW_SHOWNA);
    if (!src) return TRUE;
    HDC dc = GetDC(h); if (!dc) return FALSE;
    RECT cr; GetClientRect(h, &cr);
    int sx = ps ? ps->x : 0, sy = ps ? ps->y : 0;
    int cw = cr.right < w ? cr.right : w, ch = cr.bottom < hh ? cr.bottom : hh;
    BOOL ok;
    if (bl && bl->AlphaFormat) ok = GdiAlphaBlend(dc, 0, 0, cw, ch, src, sx, sy, cw, ch, *bl);
    else ok = BitBlt(dc, 0, 0, cw, ch, src, sx, sy, SRCCOPY);
    ReleaseDC(h, dc);
    return ok;
}
typedef struct { DWORD cbSize; HDC hdcDst; const POINT* pptDst; const SIZE* psize; HDC hdcSrc; const POINT* pptSrc; COLORREF crKey; const BLENDFUNCTION* pblend; DWORD dwFlags; const RECT* prcDirty; } w95_ulwinfo;
BOOL W w95_UpdateLayeredWindowIndirect(HWND h, const w95_ulwinfo* i) {
    if (!i) return FALSE;
    return w95_UpdateLayeredWindow(h, i->hdcDst, (POINT*)i->pptDst, (SIZE*)i->psize, i->hdcSrc, (POINT*)i->pptSrc, i->crKey, (BLENDFUNCTION*)i->pblend, i->dwFlags);
}
BOOL W w95_GetLayeredWindowAttributes(HWND h, COLORREF* k, BYTE* a, DWORD* f) { (void)h; if (k) *k = 0; if (a) *a = 255; if (f) *f = 2; return TRUE; }

/* ════════ OpenGL: gdi32-Pixelformat-Funktionen ════════
 * Wie unter Windows leitet gdi32 an den OpenGL-Treiber weiter: liegt eine echte opengl32.dll vor (Mesa, siehe OPENGL_STATUS.md),
 * ruft sie ihre wgl*-Pixelformatfunktionen. Ohne echte Datei (Kern-Platzhalter) bleibt es bei "nicht unterstuetzt". */
typedef int  (WINAPI* gl_choose_fn)(HDC, const PIXELFORMATDESCRIPTOR*);
typedef int  (WINAPI* gl_describe_fn)(HDC, int, UINT, PIXELFORMATDESCRIPTOR*);
typedef BOOL (WINAPI* gl_set_fn)(HDC, int, const PIXELFORMATDESCRIPTOR*);
typedef int  (WINAPI* gl_get_fn)(HDC);
typedef BOOL (WINAPI* gl_swap_fn)(HDC);
static FARPROC gl_echt(const char* name) {
    static HMODULE m; static int versucht;
    if (!versucht) {
        versucht = 1; HMODULE h = LoadLibraryA("opengl32.dll"); char pf[8];
        if (h && GetModuleFileNameA(h, pf, sizeof pf) != 0) m = h;
    }
    return m ? GetProcAddress(m, name) : 0;
}
int W w95_ChoosePixelFormat(HDC dc, const PIXELFORMATDESCRIPTOR* p) { gl_choose_fn f = (gl_choose_fn)gl_echt("wglChoosePixelFormat"); return f ? f(dc, p) : 0; }
int W w95_DescribePixelFormat(HDC dc, int i, UINT n, PIXELFORMATDESCRIPTOR* p) { gl_describe_fn f = (gl_describe_fn)gl_echt("wglDescribePixelFormat"); return f ? f(dc, i, n, p) : 0; }
BOOL W w95_SetPixelFormat(HDC dc, int i, const PIXELFORMATDESCRIPTOR* p) { gl_set_fn f = (gl_set_fn)gl_echt("wglSetPixelFormat"); if (f) return f(dc, i, p); SetLastError(ERROR_CALL_NOT_IMPLEMENTED); return FALSE; }
int W w95_GetPixelFormat(HDC dc) { gl_get_fn f = (gl_get_fn)gl_echt("wglGetPixelFormat"); return f ? f(dc) : 0; }
BOOL W w95_SwapBuffers(HDC dc) { gl_swap_fn f = (gl_swap_fn)gl_echt("wglSwapBuffers"); if (f) return f(dc); SetLastError(ERROR_CALL_NOT_IMPLEMENTED); return FALSE; }

/* ════════ EnumDisplaySettingsA/ExA (Mesa opengl32 fragt die Bildwiederholrate; ein Modus: aktuelle Aufloesung, 32 Bit, 60 Hz) ════════ */
static BOOL modus_a(DEVMODEA* m, DWORD nr) {
    if (!m || (nr != ENUM_CURRENT_SETTINGS && nr != ENUM_REGISTRY_SETTINGS && nr != 0)) return FALSE;
    WORD gr = m->dmSize >= sizeof(DEVMODEA) ? (WORD)sizeof(DEVMODEA) : m->dmSize; WORD extra = m->dmDriverExtra;
    memset(m, 0, gr); m->dmSize = gr; m->dmDriverExtra = extra;
    strcpy((char*)m->dmDeviceName, "\\\\.\\DISPLAY1"); m->dmSpecVersion = 0x0401;
    m->dmFields = DM_BITSPERPEL | DM_PELSWIDTH | DM_PELSHEIGHT | DM_DISPLAYFREQUENCY;
    m->dmBitsPerPel = 32; m->dmPelsWidth = (DWORD)GetSystemMetrics(SM_CXSCREEN); m->dmPelsHeight = (DWORD)GetSystemMetrics(SM_CYSCREEN); m->dmDisplayFrequency = 60;
    return TRUE;
}
BOOL W w95_EnumDisplaySettingsA(const char* d, DWORD n, DEVMODEA* m) { (void)d; return modus_a(m, n); }
BOOL W w95_EnumDisplaySettingsExA(const char* d, DWORD n, DEVMODEA* m, DWORD f) { (void)d; (void)f; return modus_a(m, n); }

/* ole32: .NET-Laufzeit fragt das Kontext-Token ab und ruft darauf COM-Methoden auf; es gibt kein COM-Apartment-Modell, also wie bei einem
 * Thread ohne CoInitialize: CO_E_NOTINITIALIZED (die Laufzeit behandelt das als "kein Kontext") */
HRESULT WINAPI w95_CoGetContextToken(ULONG_PTR* tok) { if (tok) *tok = 0; return (HRESULT)0x800401F0L; }

/* CONTEXT-Hilfsfunktionen (.NET-Laufzeit kopiert beim Behandeln von Ausnahmen den Kontext; erweiterter Zustand (AVX) ist nicht eingeschaltet:
 * GetEnabledXStateFeatures meldet nur x87 und SSE) */
#ifdef _WIN64
PVOID WINAPI w95_LocateXStateFeature(PCONTEXT c, DWORD id, PDWORD len) {
    if (id == 0) { if (len) *len = 32; return (char*)c + offsetof(CONTEXT, FltSave); }
    if (id == 1) { if (len) *len = 256; return &c->Xmm0; }
    if (len) *len = 0; return 0;
}
BOOL WINAPI w95_GetXStateFeaturesMask(PCONTEXT c, PDWORD64 mask) { (void)c; if (mask) *mask = 3; return TRUE; }
BOOL WINAPI w95_SetXStateFeaturesMask(PCONTEXT c, DWORD64 mask) { (void)c; (void)mask; return TRUE; }
BOOL WINAPI w95_CopyContext(PCONTEXT dst, DWORD flags, PCONTEXT src) {
    if (!dst || !src) { SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
    DWORD keep = dst->ContextFlags; (void)keep;
    memcpy(dst, src, sizeof(CONTEXT)); dst->ContextFlags = (src->ContextFlags & ~0x0010003Fu) | (flags & 0x0010003Fu); return TRUE;
}
BOOL WINAPI w95_InitializeContext(PVOID buf, DWORD flags, PCONTEXT* out, PDWORD len) {
    if (!len) { SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
    DWORD need = sizeof(CONTEXT);
    if (!buf || *len < need) { *len = need; SetLastError(ERROR_INSUFFICIENT_BUFFER); return FALSE; }
    memset(buf, 0, need); ((PCONTEXT)buf)->ContextFlags = flags & ~0x40u; if (out) *out = (PCONTEXT)buf; *len = need; return TRUE;
}
#endif
