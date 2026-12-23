/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* w95crt.dll, GUI-Teil: alles, was Fensterprozeduren aufruft (CreateWindowEx, SendMessage, DispatchMessage, DefWindowProc, DestroyWindow ...).
 * Der Kern bietet dafuer die Bausteine w95k_* (Fenstertabelle, Zeichenflaeche, Standardverhalten). */
#include <windows.h>
#include <stdint.h>
#include <string.h>

__declspec(dllimport) HWND w95k_CreateWindowRaw(const void* cs, int wide);
__declspec(dllimport) BOOL w95k_DestroyRaw(HWND h);
__declspec(dllimport) WNDPROC w95k_WndProc(HWND h);
__declspec(dllimport) int w95k_ChildList(HWND h, HWND* buf, int max);
__declspec(dllimport) BOOL w95k_PaintPending(HWND h);
__declspec(dllimport) LRESULT w95k_DefProc(HWND h, UINT m, WPARAM wp, LPARAM lp);
__declspec(dllimport) HDC w95k_BeginPaint(HWND h, PAINTSTRUCT* ps);

/* SendMessage ueber Threadgrenzen wie unter Windows: gehoert das Fenster einem anderen Thread, wird die Nachricht in dessen
 * Warteschlange gestellt und dort (in GetMessage/PeekMessage) ausgefuehrt; der Absender wartet und arbeitet derweil an ihn
 * gesendete Nachrichten ab. Vorher lief die Fensterprozedur im Thread des Absenders: beim Steam-Installer lief so die Seite
 * "Fertigstellen" (nsDialogs) im Installations-Thread, das Fenster blieb danach offen. */
#define W95_GESENDET 0xBFFE
#define W95_GESENDET_MAGIC 0x57395344
struct w95_gesendet { HWND h; UINT m; WPARAM wp; LPARAM lp; LRESULT r; HANDLE fertig; };
__declspec(dllimport) BOOL w95k_GetMessage(MSG* m, HWND h, UINT a, UINT b);
__declspec(dllimport) BOOL w95k_PeekMessage(MSG* m, HWND h, UINT a, UINT b, UINT fl);
static LRESULT senden_hier(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    WNDPROC p = w95k_WndProc(h); if (!p) return 0;
    return p(h, m, wp, lp);
}
static int gesendet_ausfuehren(const MSG* msg) {   /* 1 = war eine gesendete Nachricht (erledigt) */
    if (msg->message != W95_GESENDET || msg->wParam != W95_GESENDET_MAGIC || !msg->lParam) return 0;
    struct w95_gesendet* g = (struct w95_gesendet*)msg->lParam;
    g->r = senden_hier(g->h, g->m, g->wp, g->lp); SetEvent(g->fertig); return 1;
}
static void gesendete_abarbeiten(void) { MSG m; while (w95k_PeekMessage(&m, 0, W95_GESENDET, W95_GESENDET, PM_REMOVE)) gesendet_ausfuehren(&m); }
static LRESULT senden(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    DWORD besitzer = h ? GetWindowThreadProcessId(h, NULL) : 0;
    if (!besitzer || besitzer == GetCurrentThreadId()) return senden_hier(h, m, wp, lp);
    struct w95_gesendet g; g.h = h; g.m = m; g.wp = wp; g.lp = lp; g.r = 0; g.fertig = CreateEventA(NULL, TRUE, FALSE, NULL);
    if (!g.fertig || !PostMessageA(h, W95_GESENDET, W95_GESENDET_MAGIC, (LPARAM)&g)) { if (g.fertig) CloseHandle(g.fertig); return senden_hier(h, m, wp, lp); }
    for (;;) {
        if (WaitForSingleObject(g.fertig, 10) == WAIT_OBJECT_0) break;
        gesendete_abarbeiten();   /* der Empfaenger kann zuruecksenden */
        if (!IsWindow(h)) { /* Fenster weg: wie Windows 0 */ g.r = 0; break; }
    }
    CloseHandle(g.fertig); return g.r;
}
/* GetMessage/PeekMessage: gesendete Nachrichten zuerst ausfuehren und nicht an das Programm zurueckgeben */
BOOL WINAPI w95_GetMessageA(MSG* m, HWND h, UINT a, UINT b) { gesendete_abarbeiten(); for (;;) { BOOL r = w95k_GetMessage(m, h, a, b); if (r > 0 && gesendet_ausfuehren(m)) continue; return r; } }
BOOL WINAPI w95_GetMessageW(MSG* m, HWND h, UINT a, UINT b) { return w95_GetMessageA(m, h, a, b); }
BOOL WINAPI w95_PeekMessageA(MSG* m, HWND h, UINT a, UINT b, UINT fl) {
    gesendete_abarbeiten();
    for (;;) {
        BOOL r = w95k_PeekMessage(m, h, a, b, fl);
        if (!r || m->message != W95_GESENDET || m->wParam != W95_GESENDET_MAGIC) return r;
        if (!(fl & PM_REMOVE)) { MSG x; if (w95k_PeekMessage(&x, m->hwnd, W95_GESENDET, W95_GESENDET, PM_REMOVE)) gesendet_ausfuehren(&x); continue; }
        gesendet_ausfuehren(m);
    }
}
BOOL WINAPI w95_PeekMessageW(MSG* m, HWND h, UINT a, UINT b, UINT fl) { return w95_PeekMessageA(m, h, a, b, fl); }

__declspec(dllimport) UINT_PTR w95k_ClassMenu(HWND h, int* wide);
__declspec(dllimport) BOOL w95k_ShowWindow(HWND h, int cmd);

/* ShowWindow wie unter Windows: bei geaenderter Sichtbarkeit gehen WM_SHOWWINDOW und WM_WINDOWPOSCHANGED noch waehrend des
 * Aufrufs an die Fensterprozedur (Tk ordnet darin sein Inhaltsfenster ein und zeigt es; nachgereicht kam es zu spaet). */
BOOL WINAPI w95_ShowWindow(HWND h, int cmd) {
    BOOL vorher = IsWindowVisible(h);
    BOOL r = w95k_ShowWindow(h, cmd);
    BOOL jetzt = IsWindowVisible(h);
    if (vorher != jetzt && IsWindow(h)) {
        senden(h, WM_SHOWWINDOW, (WPARAM)jetzt, 0);
        WINDOWPOS wp; memset(&wp, 0, sizeof wp); RECT rc; GetWindowRect(h, &rc);
        HWND par = GetParent(h); if (par && (GetWindowLongW(h, GWL_STYLE) & WS_CHILD)) MapWindowPoints(0, par, (POINT*)&rc, 2);
        wp.hwnd = h; wp.x = rc.left; wp.y = rc.top; wp.cx = rc.right - rc.left; wp.cy = rc.bottom - rc.top;
        wp.flags = SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | (jetzt ? SWP_SHOWWINDOW : SWP_HIDEWINDOW);
        senden(h, WM_WINDOWPOSCHANGED, 0, (LPARAM)&wp);
    }
    return r;
}
void w95k_integriert(const char* name);
static int ieq(const char* a, const char* b) { for (; *a && *b; a++, b++) { char x = *a, y = *b; if (x >= 'A' && x <= 'Z') x += 32; if (y >= 'A' && y <= 'Z') y += 32; if (x != y) return 0; } return !*a && !*b; }
static HWND erzeugen(DWORD ex, const void* cls, const void* name, DWORD style, int x, int y, int w, int h, HWND par, HMENU menu, HINSTANCE inst, LPVOID param, int wide) {
    char cn[64], nn[1024]; cn[0] = 0;
    if (cls && (uintptr_t)cls >= 0x10000) {
        if (wide) { WideCharToMultiByte(CP_ACP, 0, (LPCWSTR)cls, -1, cn, sizeof cn, 0, 0); cn[sizeof cn - 1] = 0; } else { strncpy(cn, (const char*)cls, sizeof cn - 1); cn[sizeof cn - 1] = 0; }
        w95k_integriert(cn);
        if (wide && (ieq(cn, "BUTTON") || ieq(cn, "STATIC") || ieq(cn, "EDIT") || ieq(cn, "LISTBOX") || ieq(cn, "COMBOBOX") || ieq(cn, "SCROLLBAR") || ieq(cn, "RichEdit20W") || ieq(cn, "RichEdit20A") || ieq(cn, "RICHEDIT50W"))) {
            nn[0] = 0; if (name && (uintptr_t)name >= 0x10000) { WideCharToMultiByte(CP_ACP, 0, (LPCWSTR)name, -1, nn, sizeof nn, 0, 0); nn[sizeof nn - 1] = 0; }
            cls = cn; name = nn; wide = 0;
        }
    }
    CREATESTRUCTW cs; memset(&cs, 0, sizeof cs);
    cs.lpCreateParams = param; cs.hInstance = inst; cs.hMenu = menu; cs.hwndParent = par; cs.cy = h; cs.cx = w; cs.y = y; cs.x = x; cs.style = (LONG)style;
    cs.lpszName = (LPCWSTR)name; cs.lpszClass = (LPCWSTR)cls; cs.dwExStyle = ex;
    HWND hw = w95k_CreateWindowRaw(&cs, wide); if (!hw) return 0;
    if (!(style & WS_CHILD) && menu && (uintptr_t)menu >= 0x10000) { /* HMENU des Fensters */ }
    if (!senden(hw, WM_NCCREATE, 0, (LPARAM)&cs)) { w95k_DestroyRaw(hw); return 0; }
    if (senden(hw, WM_CREATE, 0, (LPARAM)&cs) == -1) { w95k_DestroyRaw(hw); return 0; }
    RECT rc; GetClientRect(hw, &rc);
    senden(hw, WM_SIZE, 0, MAKELPARAM(rc.right - rc.left, rc.bottom - rc.top));
    senden(hw, WM_MOVE, 0, MAKELPARAM(0, 0));
    if (!(style & WS_CHILD) && menu && (uintptr_t)menu >= 0x10000) { extern BOOL WINAPI w95_SetMenu(HWND, HMENU); w95_SetMenu(hw, menu); }
    else if (!(style & WS_CHILD) && !menu) {   /* Menue aus der Fensterklasse (lpszMenuName) */
        extern BOOL WINAPI w95_SetMenu(HWND, HMENU); extern HMENU WINAPI w95_LoadMenuA(HINSTANCE, LPCSTR); extern HMENU WINAPI w95_LoadMenuW(HINSTANCE, LPCWSTR);
        int mw = 0; uintptr_t mn = (uintptr_t)w95k_ClassMenu(hw, &mw);
        if (mn) { HMENU hm = mw ? w95_LoadMenuW(inst, (LPCWSTR)mn) : w95_LoadMenuA(inst, (LPCSTR)mn); if (hm) w95_SetMenu(hw, hm); }
    }
    return hw;
}
HWND WINAPI w95_CreateWindowExA(DWORD ex, LPCSTR c, LPCSTR n, DWORD s, int x, int y, int w, int h, HWND p, HMENU m, HINSTANCE i, LPVOID a) { return erzeugen(ex, c, n, s, x, y, w, h, p, m, i, a, 0); }
HWND WINAPI w95_CreateWindowExW(DWORD ex, LPCWSTR c, LPCWSTR n, DWORD s, int x, int y, int w, int h, HWND p, HMENU m, HINSTANCE i, LPVOID a) { return erzeugen(ex, c, n, s, x, y, w, h, p, m, i, a, 1); }

BOOL WINAPI w95_DestroyWindow(HWND h) {
    if (!IsWindow(h)) return FALSE;
    HWND kids[64]; int n = w95k_ChildList(h, kids, 64);
    for (int i = 0; i < n; i++) w95_DestroyWindow(kids[i]);
    WNDPROC p = w95k_WndProc(h);
    if (p) { p(h, WM_DESTROY, 0, 0); p(h, WM_NCDESTROY, 0, 0); }
    return w95k_DestroyRaw(h);
}
/* Text-Nachrichten, die gerade per SendMessageA unterwegs sind: erreicht so eine Nachricht DefWindowProcW (Fenster mit Unicode-
 * Fensterprozedur), ist ihr Text trotzdem ANSI - Windows wandelt dabei um. Vorher wurde "Steam" als UTF-16 gelesen ("??m"). */
static LPARAM g_ansi_text;
LRESULT WINAPI w95_SendMessageA(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    if (m != WM_SETTEXT && m != WM_GETTEXT) return senden(h, m, wp, lp);
    LPARAM alt = g_ansi_text; g_ansi_text = lp; LRESULT r = senden(h, m, wp, lp); g_ansi_text = alt; return r;
}
static int integriert(HWND h) { char c[16]; c[0] = 0; GetClassNameA(h, c, sizeof c); return ieq(c, "BUTTON") || ieq(c, "STATIC") || ieq(c, "EDIT") || ieq(c, "LISTBOX") || ieq(c, "COMBOBOX") || ieq(c, "SCROLLBAR") || ieq(c, "RichEdit20W") || ieq(c, "RichEdit20A") || ieq(c, "RICHEDIT50W"); }
LRESULT WINAPI w95_SendMessageW(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    /* eingebaute Steuerelemente sprechen ANSI: Zeichenketten umwandeln */
    if (!IsWindow(h) || !integriert(h)) return senden(h, m, wp, lp);
    int ein = m == WM_SETTEXT || m == EM_REPLACESEL || m == LB_ADDSTRING || m == LB_INSERTSTRING || m == LB_FINDSTRING || m == LB_FINDSTRINGEXACT || m == LB_SELECTSTRING || m == CB_ADDSTRING || m == CB_INSERTSTRING || m == CB_FINDSTRING || m == CB_FINDSTRINGEXACT || m == CB_SELECTSTRING;
    if (ein && lp) { char a[1024]; WideCharToMultiByte(CP_ACP, 0, (LPCWSTR)lp, -1, a, sizeof a, 0, 0); a[sizeof a - 1] = 0; return senden(h, m, wp, (LPARAM)a); }
    if ((m == WM_GETTEXT && wp && lp) || ((m == LB_GETTEXT || m == CB_GETLBTEXT) && lp)) {
        UINT ml = m == WM_GETTEXT ? WM_GETTEXTLENGTH : m == LB_GETTEXT ? LB_GETTEXTLEN : CB_GETLBTEXTLEN; WPARAM wl = m == WM_GETTEXT ? 0 : wp; int n = (int)senden(h, ml, wl, 0); if (n < 0) return n;
        char* t = (char*)LocalAlloc(LMEM_FIXED, n + 2); if (!t) return 0; LRESULT r = senden(h, m, m == WM_GETTEXT ? (WPARAM)(n + 1) : wp, (LPARAM)t); if (r < 0) { LocalFree(t); return r; }
        int k = r > n ? n : (int)r; if (m == WM_GETTEXT && k > (int)wp - 1) k = (int)wp - 1; MultiByteToWideChar(CP_ACP, 0, t, k, (LPWSTR)lp, k); ((LPWSTR)lp)[k] = 0; LocalFree(t); return k;
    }
    return senden(h, m, wp, lp);
}
LRESULT WINAPI w95_SendMessageTimeoutA(HWND h, UINT m, WPARAM wp, LPARAM lp, UINT fl, UINT to, PDWORD_PTR res) { LRESULT r = senden(h, m, wp, lp); if (res) *res = (DWORD_PTR)r; return 1; }
LRESULT WINAPI w95_SendMessageTimeoutW(HWND h, UINT m, WPARAM wp, LPARAM lp, UINT fl, UINT to, PDWORD_PTR res) { LRESULT r = senden(h, m, wp, lp); if (res) *res = (DWORD_PTR)r; return 1; }
BOOL WINAPI w95_SendNotifyMessageA(HWND h, UINT m, WPARAM wp, LPARAM lp) { senden(h, m, wp, lp); return TRUE; }
BOOL WINAPI w95_SendNotifyMessageW(HWND h, UINT m, WPARAM wp, LPARAM lp) { senden(h, m, wp, lp); return TRUE; }
LRESULT WINAPI w95_CallWindowProcA(WNDPROC p, HWND h, UINT m, WPARAM wp, LPARAM lp) { return p ? p(h, m, wp, lp) : 0; }
LRESULT WINAPI w95_CallWindowProcW(WNDPROC p, HWND h, UINT m, WPARAM wp, LPARAM lp) { return p ? p(h, m, wp, lp) : 0; }

static LRESULT verteilen(const MSG* msg) {
    if (!msg) return 0;
    if (msg->message == WM_TIMER && msg->lParam) { TIMERPROC tp = (TIMERPROC)msg->lParam; tp(msg->hwnd, WM_TIMER, msg->wParam, GetTickCount()); return 0; }
    if (!msg->hwnd) return 0;
    return senden(msg->hwnd, msg->message, msg->wParam, msg->lParam);
}
LRESULT WINAPI w95_DispatchMessageA(const MSG* m) { return verteilen(m); }
LRESULT WINAPI w95_DispatchMessageW(const MSG* m) { return verteilen(m); }

BOOL WINAPI w95_UpdateWindow(HWND h) { if (w95k_PaintPending(h)) senden(h, WM_PAINT, 0, 0); return TRUE; }
HDC WINAPI w95_BeginPaint(HWND h, PAINTSTRUCT* ps) { return w95k_BeginPaint(h, ps); }

static LRESULT standard(HWND h, UINT m, WPARAM wp, LPARAM lp, int wide) {
    if (wide && lp && lp == g_ansi_text && (m == WM_SETTEXT || m == WM_GETTEXT)) wide = 0;
    if (m == WM_CLOSE) { w95_DestroyWindow(h); return 0; }
    if (m == WM_PAINT) { PAINTSTRUCT ps; BeginPaint(h, &ps); EndPaint(h, &ps); return 0; }
    if (m >= WM_CTLCOLORMSGBOX && m <= WM_CTLCOLORSTATIC) { HDC dc = (HDC)wp; SetBkColor(dc, RGB(192, 192, 192)); SetTextColor(dc, 0); return (LRESULT)GetStockObject(LTGRAY_BRUSH); }
    if (wide && m == WM_SETTEXT && lp) { char t[1024]; WideCharToMultiByte(CP_ACP, 0, (LPCWSTR)lp, -1, t, sizeof t, 0, 0); t[sizeof t - 1] = 0; return w95k_DefProc(h, m, wp, (LPARAM)t); }
    if (wide && m == WM_GETTEXT && lp && wp) {
        char t[1024]; int n = (int)w95k_DefProc(h, m, sizeof t, (LPARAM)t); if (n < 0) n = 0; if (n >= (int)wp) n = (int)wp - 1;
        MultiByteToWideChar(CP_ACP, 0, t, n, (LPWSTR)lp, n); ((LPWSTR)lp)[n] = 0; return n;
    }
    return w95k_DefProc(h, m, wp, lp);
}
LRESULT WINAPI w95_DefWindowProcA(HWND h, UINT m, WPARAM wp, LPARAM lp) { return standard(h, m, wp, lp, 0); }
LRESULT WINAPI w95_DefWindowProcW(HWND h, UINT m, WPARAM wp, LPARAM lp) { return standard(h, m, wp, lp, 1); }

/* wsprintf / Hilfen */
#include <stdio.h>
#include <stdarg.h>
#include <wchar.h>
#ifdef __i386__
/* 32 Bit: der Kern-vsnprintf liest 64-Bit-Argumentplaetze; hier eigener Formatierer (Windows-wsprintf-Teilmenge) */
static int fmt32(void* out, int wide_out, const void* fmt, int wide_fmt, va_list ap) {
    int o = 0;
#define PUT(c) do { unsigned _c = (unsigned)(c); if (o < 1023) { if (wide_out) ((WCHAR*)out)[o] = (WCHAR)_c; else ((char*)out)[o] = (char)_c; } o++; } while (0)
    for (int i = 0;; i++) {
        unsigned c = wide_fmt ? ((const WCHAR*)fmt)[i] : ((const unsigned char*)fmt)[i];
        if (!c) break;
        if (c != '%') { PUT(c); continue; }
        int links = 0, nullen = 0, breite = 0, praez = -1, lang = 0;
        for (;; ) { unsigned d = wide_fmt ? ((const WCHAR*)fmt)[i + 1] : ((const unsigned char*)fmt)[i + 1]; if (d == '-') links = 1; else if (d == '0') nullen = 1; else if (d == '+' || d == ' ' || d == '#') ; else break; i++; }
        for (;; ) { unsigned d = wide_fmt ? ((const WCHAR*)fmt)[i + 1] : ((const unsigned char*)fmt)[i + 1]; if (d == '*') { breite = va_arg(ap, int); i++; } else if (d >= '0' && d <= '9') { breite = breite * 10 + (int)(d - '0'); i++; } else break; }
        { unsigned d = wide_fmt ? ((const WCHAR*)fmt)[i + 1] : ((const unsigned char*)fmt)[i + 1]; if (d == '.') { i++; praez = 0; for (;; ) { d = wide_fmt ? ((const WCHAR*)fmt)[i + 1] : ((const unsigned char*)fmt)[i + 1]; if (d == '*') { praez = va_arg(ap, int); i++; } else if (d >= '0' && d <= '9') { praez = praez * 10 + (int)(d - '0'); i++; } else break; } } }
        for (;; ) { unsigned d = wide_fmt ? ((const WCHAR*)fmt)[i + 1] : ((const unsigned char*)fmt)[i + 1]; if (d == 'l') lang = 1; else if (d == 'h') lang = -1; else break; i++; }
        unsigned t = wide_fmt ? ((const WCHAR*)fmt)[i + 1] : ((const unsigned char*)fmt)[i + 1]; if (!t) break; i++;
        char tmp[40]; int tn = 0; const char* sa = 0; const WCHAR* sw = 0; int sl = 0;
        if (t == '%') { PUT('%'); continue; }
        if (t == 'd' || t == 'i' || t == 'u' || t == 'x' || t == 'X' || t == 'p') {
            unsigned v = va_arg(ap, unsigned); int neg = 0;
            if ((t == 'd' || t == 'i')) { if (lang == -1) v = (unsigned)(int)(short)v; if ((int)v < 0) { neg = 1; v = 0u - v; } }
            else if (lang == -1) v &= 0xFFFF;
            unsigned bas = (t == 'x' || t == 'X' || t == 'p') ? 16 : 10; const char* hx = t == 'X' ? "0123456789ABCDEF" : "0123456789abcdef";
            do { tmp[tn++] = hx[v % bas]; v /= bas; } while (v && tn < 38);
            if (neg) tmp[tn++] = '-';
            sa = tmp; sl = tn;
            int pad = breite > sl ? breite - sl : 0;
            if (!links && !nullen) for (int q = 0; q < pad; q++) PUT(' ');
            if (nullen && !links && neg) { PUT('-'); tn--; sl--; for (int q = 0; q < pad; q++) PUT('0'); }
            else if (nullen && !links) for (int q = 0; q < pad; q++) PUT('0');
            for (int q = sl - 1; q >= 0; q--) PUT((unsigned char)sa[q]);
            if (links) for (int q = 0; q < pad; q++) PUT(' ');
            continue;
        }
        if (t == 'c' || t == 'C') {
            int wc = (t == 'C') ? !wide_out : wide_out; if (lang == 1) wc = 1; unsigned v = (unsigned)va_arg(ap, int); (void)wc;
            int pad = breite > 1 ? breite - 1 : 0; if (!links) for (int q = 0; q < pad; q++) PUT(' ');
            PUT(v); if (links) for (int q = 0; q < pad; q++) PUT(' ');
            continue;
        }
        if (t == 's' || t == 'S') {
            int ws = (t == 's') ? wide_out : !wide_out; if (lang == 1) ws = 1; else if (lang == -1) ws = 0;
            if (ws) { sw = va_arg(ap, const WCHAR*); if (!sw) sw = L"(null)"; while (sw[sl] && (praez < 0 || sl < praez)) sl++; }
            else { sa = va_arg(ap, const char*); if (!sa) sa = "(null)"; while (sa[sl] && (praez < 0 || sl < praez)) sl++; }
            int pad = breite > sl ? breite - sl : 0; if (!links) for (int q = 0; q < pad; q++) PUT(' ');
            for (int q = 0; q < sl; q++) PUT(ws ? (unsigned)sw[q] : (unsigned)(unsigned char)sa[q]);
            if (links) for (int q = 0; q < pad; q++) PUT(' ');
            continue;
        }
        PUT('%'); PUT(t);
    }
    if (o > 1023) o = 1023;
    if (wide_out) ((WCHAR*)out)[o] = 0; else ((char*)out)[o] = 0;
    return o;
#undef PUT
}
int __cdecl w95_wsprintfA(LPSTR out, LPCSTR fmt, ...) { va_list a; va_start(a, fmt); int n = fmt32(out, 0, fmt, 0, a); va_end(a); return n; }
int __cdecl w95_wsprintfW(LPWSTR out, LPCWSTR fmt, ...) { va_list a; va_start(a, fmt); int n = fmt32(out, 1, fmt, 1, a); va_end(a); return n; }
/* wvsprintfA/W sind unter Windows WINAPI (stdcall, Aufgerufener raeumt 12 Byte ab) - anders als wsprintf (cdecl) */
int WINAPI w95_wvsprintfA(LPSTR out, LPCSTR fmt, va_list a) { return fmt32(out, 0, fmt, 0, a); }
int WINAPI w95_wvsprintfW(LPWSTR out, LPCWSTR fmt, va_list a) { return fmt32(out, 1, fmt, 1, a); }
#else
int __cdecl w95_wsprintfA(LPSTR out, LPCSTR fmt, ...) { va_list a; va_start(a, fmt); int n = vsnprintf(out, 1024, fmt, a); va_end(a); return n; }
int __cdecl w95_wsprintfW(LPWSTR out, LPCWSTR fmt, ...) { va_list a; va_start(a, fmt); int n = vswprintf(out, 1024, fmt, a); va_end(a); return n; }
int __cdecl w95_wvsprintfA(LPSTR out, LPCSTR fmt, va_list a) { return vsnprintf(out, 1024, fmt, a); }
int WINAPI w95_wvsprintfW(LPWSTR out, LPCWSTR fmt, va_list a) { return vswprintf(out, 1024, fmt, a); }   /* fehlte in x64 (wnsprintfW, kompat3.c) */
#endif
int __cdecl w95__ismbblead(unsigned int c) { (void)c; return 0; }
