/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* w95crt.dll, Steuerelemente: BUTTON, STATIC, EDIT und MessageBox (Win95-Aussehen, Schrift 8x16). */
#include <windows.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#ifndef ST_SELECTION
#define ST_SELECTION 2
#endif

#define CW 8
#define CH 16
#define FACE RGB(192,192,192)
#define GRAY RGB(128,128,128)
#define WHITE RGB(255,255,255)
#define BLACK RGB(0,0,0)

/* ───── Zustandstabelle ───── */
struct ctl { HWND h; int kind; int check, pressed, over, def;
    char* buf; int len, cap, limit, a, c, sx, top; int ro, pw, multi, num;
    HANDLE il; HANDLE bild; int bildtyp; };   /* Knopf: Bildliste (BCM_SETIMAGELIST) bzw. Bild (BM_SETIMAGE: 0 Bitmap, 1 Symbol) */
static struct ctl* tab[512];
static struct ctl* ctl_hol(HWND h) { for (int i = 0; i < 512; i++) if (tab[i] && tab[i]->h == h) return tab[i]; return 0; }
static struct ctl* ctl_neu(HWND h, int kind) {
    for (int i = 0; i < 512; i++) if (!tab[i]) { struct ctl* c = calloc(1, sizeof *c); if (!c) return 0; c->h = h; c->kind = kind; tab[i] = c; return c; }
    return 0;
}
static void ctl_weg(HWND h) { for (int i = 0; i < 512; i++) if (tab[i] && tab[i]->h == h) { free(tab[i]->buf); free(tab[i]); tab[i] = 0; } }

/* ───── Zeichenhilfen ───── */
#define DURCHSICHTIG 0xFFFFFFFFu   /* Hintergrund des Elternfensters behalten (NULL_BRUSH aus WM_CTLCOLOR*) */
static void fill(HDC dc, int l, int t, int r, int b, COLORREF c) { if (r <= l || b <= t || c == DURCHSICHTIG) return; RECT rc = { l, t, r, b }; SetBkColor(dc, c); ExtTextOutA(dc, 0, 0, ETO_OPAQUE, &rc, "", 0, NULL); }
static void edge2(HDC dc, int l, int t, int r, int b, COLORREF tl, COLORREF br) { fill(dc, l, t, r - 1, t + 1, tl); fill(dc, l, t, l + 1, b - 1, tl); fill(dc, l, b - 1, r, b, br); fill(dc, r - 1, t, r, b - 1, br); }
static void raised(HDC dc, int l, int t, int r, int b) { edge2(dc, l, t, r, b, WHITE, BLACK); edge2(dc, l + 1, t + 1, r - 1, b - 1, FACE, GRAY); }
static void sunken(HDC dc, int l, int t, int r, int b) { edge2(dc, l, t, r, b, GRAY, WHITE); edge2(dc, l + 1, t + 1, r - 1, b - 1, BLACK, FACE); }
static void text(HDC dc, int x, int y, const char* s, int n, COLORREF fg) { SetBkMode(dc, TRANSPARENT); SetTextColor(dc, fg); TextOutA(dc, x, y, s, n); }
static int strip(const char* s, char* o, int max) { int n = 0, ul = -1; for (; *s && n < max - 1; s++) { if (*s == '&') { if (s[1] == '&') { o[n++] = '&'; s++; } continue; } o[n++] = *s; } o[n] = 0; (void)ul; return n; }
static LONG_PTR gid(HWND h) { return GetWindowLongPtrA(h, GWLP_ID); }
static void notify(HWND h, int code) { HWND p = GetParent(h); if (p) SendMessageA(p, WM_COMMAND, MAKEWPARAM(gid(h) & 0xFFFF, code), (LPARAM)h); }
static void gettext(HWND h, char* o, int max) { o[0] = 0; SendMessageA(h, WM_GETTEXT, max, (LPARAM)o); }

/* Hintergrund fuer Beschriftungen u.ae.: fragt das Elternfenster (WM_CTLCOLOR*) */
static COLORREF hintergrund(HWND h, HDC dc, UINT msg, COLORREF* fg, int* opak) {
    COLORREF bg = FACE; SetBkColor(dc, FACE); SetTextColor(dc, BLACK); SetBkMode(dc, OPAQUE);
    HWND p = GetParent(h);
    if (p) {
        LRESULT br = SendMessageA(p, msg, (WPARAM)dc, (LPARAM)h);
        if (br) { LOGBRUSH lb; if (GetObjectA((HGDIOBJ)br, sizeof lb, &lb) >= (int)sizeof lb) bg = lb.lbStyle == BS_NULL ? DURCHSICHTIG : lb.lbColor; }   /* NULL_BRUSH: durchsichtig (vorher schwarz: Steam-Fenster) */
        *fg = GetTextColor(dc); *opak = GetBkMode(dc) == OPAQUE; if (*opak && !br) bg = GetBkColor(dc);
    } else { *fg = BLACK; *opak = 1; }
    return bg;
}

/* ───── BUTTON ───── */
BOOL WINAPI w95_ImageList_Draw(HANDLE, int, HDC, int, int, UINT);
BOOL WINAPI w95_ImageList_GetIconSize(HANDLE, int*, int*);
BOOL WINAPI w95_DrawIconEx(HDC, int, int, HICON, int, int, UINT, HBRUSH, UINT);
static void knopf_zeichnen(HWND h, HDC dc, struct ctl* c) {
    RECT rc; GetClientRect(h, &rc); int w = rc.right, hh = rc.bottom; DWORD st = (DWORD)GetWindowLongPtrA(h, GWL_STYLE); int typ = st & 0xF; int en = IsWindowEnabled(h);
    char raw[1024], t[1024]; gettext(h, raw, sizeof raw); int n = strip(raw, t, sizeof t);
    COLORREF fg; int opak; COLORREF bg = hintergrund(h, dc, WM_CTLCOLORBTN, &fg, &opak);
    if (typ == 0 || typ == 1 || (st & 0x1000)) {
        int def = (typ == 1) || c->def; int pr = c->pressed || (c->check && (st & 0x1000)); fill(dc, 0, 0, w, hh, FACE);
        int l = 0, tp = 0, r = w, b = hh; if (def) { edge2(dc, 0, 0, w, hh, BLACK, BLACK); l = 1; tp = 1; r = w - 1; b = hh - 1; }
        if (pr) { edge2(dc, l, tp, r, b, GRAY, GRAY); } else raised(dc, l, tp, r, b);
        int tx = (w - n * CW) / 2 + (pr ? 1 : 0), ty = (hh - CH) / 2 + (pr ? 1 : 0);
        if (c->il || c->bild) {   /* Bild links vom Text bzw. mittig ohne Text (Rufus: Symbolknoepfe) */
            int bw = 16, bh = 16;
            if (c->il) w95_ImageList_GetIconSize(c->il, &bw, &bh);
            else if (c->bildtyp == 0) { BITMAP bm; if (GetObjectA(c->bild, sizeof bm, &bm)) { bw = bm.bmWidth; bh = abs(bm.bmHeight); } }
            int gesamt = bw + (n ? 4 + n * CW : 0), bx = (w - gesamt) / 2 + (pr ? 1 : 0), by = (hh - bh) / 2 + (pr ? 1 : 0);
            if (c->il) w95_ImageList_Draw(c->il, 0, dc, bx, by, 0);
            else if (c->bildtyp == 1) w95_DrawIconEx(dc, bx, by, (HICON)c->bild, bw, bh, 0, 0, 3);
            else { HDC m = CreateCompatibleDC(dc); HGDIOBJ o = SelectObject(m, c->bild); BitBlt(dc, bx, by, bw, bh, m, 0, 0, SRCCOPY); SelectObject(m, o); DeleteDC(m); }
            tx = bx + bw + 4;
        }
        if (!en) { text(dc, tx + 1, ty + 1, t, n, WHITE); text(dc, tx, ty, t, n, GRAY); } else text(dc, tx, ty, t, n, BLACK);
        if (GetFocus() == h) { RECT fr = { 4, 4, w - 4, hh - 4 }; DrawFocusRect(dc, &fr); }
    } else if (typ == 7) {
        int y0 = CH / 2; edge2(dc, 0, y0, w, hh, GRAY, WHITE);   /* Inneres bleibt: es gehoert den Fenstern im Rahmen */ edge2(dc, 1, y0 + 1, w - 1, hh - 1, WHITE, GRAY);
        if (n) { fill(dc, 6, 0, 6 + (n + 1) * CW, CH, opak ? bg : FACE); text(dc, 6 + CW / 2, 0, t, n, en ? fg : GRAY); }
    } else {   /* Kontrollkaestchen / Optionsfeld */
        int radio = typ == 4 || typ == 9; fill(dc, 0, 0, w, hh, opak ? bg : FACE); int by = (hh - 13) / 2;
        if (!radio) {
            fill(dc, 0, by, 13, by + 13, c->pressed ? FACE : (en ? WHITE : FACE)); sunken(dc, 0, by, 13, by + 13);
            if (c->check == 1 || c->check == 2) { COLORREF k = (c->check == 2 || !en) ? GRAY : BLACK; for (int i = 0; i < 3; i++) { fill(dc, 3 + i, by + 5 + i, 4 + i, by + 8 + i, k); } for (int i = 0; i < 4; i++) fill(dc, 6 + i, by + 7 - i, 7 + i, by + 10 - i, k); }
        } else {
            HBRUSH wb = CreateSolidBrush(en ? WHITE : FACE), ob; HPEN gp = CreatePen(PS_SOLID, 1, GRAY); HGDIOBJ op = SelectObject(dc, gp); ob = SelectObject(dc, wb); Ellipse(dc, 0, by, 13, by + 13);
            SelectObject(dc, op); SelectObject(dc, ob); DeleteObject(gp); DeleteObject(wb);
            if (c->check) fill(dc, 4, by + 4, 9, by + 9, en ? BLACK : GRAY);
        }
        int tx = 19; if (!en) { text(dc, tx + 1, (hh - CH) / 2 + 1, t, n, WHITE); text(dc, tx, (hh - CH) / 2, t, n, GRAY); } else text(dc, tx, (hh - CH) / 2, t, n, fg);
        if (GetFocus() == h && n) { RECT fr = { tx - 2, (hh - CH) / 2, tx + n * CW + 2, (hh - CH) / 2 + CH }; DrawFocusRect(dc, &fr); }
    }
}
static void knopf_klick(HWND h, struct ctl* c) {
    DWORD st = (DWORD)GetWindowLongPtrA(h, GWL_STYLE); int typ = st & 0xF;
    if (typ == 3) c->check = !c->check; else if (typ == 6) c->check = (c->check + 1) % 3;
    else if (typ == 9) {   /* Gruppe: bis zu WS_GROUP in beide Richtungen */
        c->check = 1; HWND x = h;
        for (;;) { if (GetWindowLongPtrA(x, GWL_STYLE) & WS_GROUP) break; x = GetWindow(x, 3); if (!x) break; struct ctl* o = ctl_hol(x); if (o && (GetWindowLongPtrA(x, GWL_STYLE) & 0xF) == 9) { o->check = 0; InvalidateRect(x, 0, FALSE); } }
        x = h; for (;;) { x = GetWindow(x, 2); if (!x || (GetWindowLongPtrA(x, GWL_STYLE) & WS_GROUP)) break; struct ctl* o = ctl_hol(x); if (o && (GetWindowLongPtrA(x, GWL_STYLE) & 0xF) == 9) { o->check = 0; InvalidateRect(x, 0, FALSE); } }
    }
    InvalidateRect(h, 0, FALSE); notify(h, BN_CLICKED);
}
static int innen(HWND h, LPARAM lp) { RECT rc; GetClientRect(h, &rc); int x = (short)LOWORD(lp), y = (short)HIWORD(lp); return x >= 0 && y >= 0 && x < rc.right && y < rc.bottom; }
static HWND g_msgwnd;
static LRESULT CALLBACK knopf_proc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    struct ctl* c = ctl_hol(h);
    switch (m) {
    case WM_NCCREATE: return 1;
    case WM_CREATE: c = ctl_neu(h, 1); return c ? 0 : -1;
    case WM_NCDESTROY: ctl_weg(h); return 0;
    case WM_PAINT: { PAINTSTRUCT ps; HDC dc = BeginPaint(h, &ps); if (c) knopf_zeichnen(h, dc, c); EndPaint(h, &ps); return 0; }
    case WM_ERASEBKGND: return 1;
    case WM_SETTEXT: DefWindowProcA(h, m, wp, lp); InvalidateRect(h, 0, FALSE); return 1;
    case WM_ENABLE: case WM_SETFOCUS: case WM_KILLFOCUS: InvalidateRect(h, 0, FALSE); return 0;
    case WM_LBUTTONDOWN: if (c && IsWindowEnabled(h)) { SetCapture(h); SetFocus(h); c->pressed = 1; InvalidateRect(h, 0, FALSE); } return 0;
    case WM_MOUSEMOVE: if (c && c->pressed && GetCapture() == h) { int i = innen(h, lp); if (i != c->over) { c->over = i; } } return 0;
    case WM_LBUTTONUP: if (c && c->pressed) { int ok = innen(h, lp); c->pressed = 0; ReleaseCapture(); InvalidateRect(h, 0, FALSE); if (ok) knopf_klick(h, c); } return 0;
    case WM_KEYDOWN: if (wp == VK_SPACE && c) { c->pressed = 1; InvalidateRect(h, 0, FALSE); } else if ((wp == VK_RETURN || wp == VK_ESCAPE) && GetParent(h) == g_msgwnd) SendMessageA(g_msgwnd, WM_KEYDOWN, wp, lp); return 0;
    case WM_KEYUP: if (wp == VK_SPACE && c && c->pressed) { c->pressed = 0; InvalidateRect(h, 0, FALSE); knopf_klick(h, c); } return 0;
    case BM_GETCHECK: return c ? c->check : 0;
    case BM_SETCHECK: if (c) { c->check = (int)wp; InvalidateRect(h, 0, FALSE); } return 0;
    case BM_GETSTATE: return c ? (c->check | (c->pressed ? 4 : 0) | (GetFocus() == h ? 8 : 0)) : 0;
    case BM_SETSTATE: if (c) { c->pressed = wp != 0; InvalidateRect(h, 0, FALSE); } return 0;
    case BM_CLICK: if (c && IsWindowEnabled(h)) knopf_klick(h, c); return 0;
    case 0x1602: if (c && lp) { c->il = *(HANDLE*)lp; InvalidateRect(h, 0, FALSE); return TRUE; } return FALSE;   /* BCM_SETIMAGELIST (BUTTON_IMAGELIST: himl, Rand, Ausrichtung) */
    case 0x1603: if (c && lp) { memset((void*)lp, 0, sizeof(HANDLE) + 20); *(HANDLE*)lp = c->il; return TRUE; } return FALSE;   /* BCM_GETIMAGELIST */
    case BM_SETIMAGE: if (c) { HANDLE alt = c->bild; c->bild = (HANDLE)lp; c->bildtyp = (int)wp; InvalidateRect(h, 0, FALSE); return (LRESULT)alt; } return 0;
    case BM_GETIMAGE: return c ? (LRESULT)c->bild : 0;
    case BM_SETSTYLE: if (c) { c->def = (wp & 0xF) == 1; SetWindowLongPtrA(h, GWL_STYLE, (GetWindowLongPtrA(h, GWL_STYLE) & ~0xFUL) | (wp & 0xF)); InvalidateRect(h, 0, FALSE); } return 0;
    case WM_GETDLGCODE: return 0x2000;
    }
    return DefWindowProcA(h, m, wp, lp);
}

/* ───── STATIC ───── */
static LRESULT CALLBACK stat_proc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_NCCREATE: return 1;
    case WM_CREATE: return 0;
    case WM_ERASEBKGND: return 1;
    case WM_SETTEXT: DefWindowProcA(h, m, wp, lp); InvalidateRect(h, 0, FALSE); return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps; HDC dc = BeginPaint(h, &ps); RECT rc; GetClientRect(h, &rc); DWORD st = (DWORD)GetWindowLongPtrA(h, GWL_STYLE); int typ = st & 0x1F; int w = rc.right, hh = rc.bottom;
        COLORREF fg; int opak; COLORREF bg = hintergrund(h, dc, WM_CTLCOLORSTATIC, &fg, &opak);
        if (typ <= 2 || typ == 0xB || typ == 0xC) {
            char t[512]; gettext(h, t, sizeof t); fill(dc, 0, 0, w, hh, bg); UINT fl = (typ == 1 ? DT_CENTER : typ == 2 ? DT_RIGHT : DT_LEFT); if (typ != 0xB && typ != 0xC && !(st & 0x20)) fl |= DT_WORDBREAK; else fl |= DT_SINGLELINE;
            if (st & SS_NOPREFIX) fl |= DT_NOPREFIX; if (st & 0x80) fl |= DT_NOPREFIX; SetBkMode(dc, TRANSPARENT); SetTextColor(dc, IsWindowEnabled(h) ? fg : GRAY);
            { HFONT hf = (HFONT)SendMessageA(h, WM_GETFONT, 0, 0); HGDIOBJ alt = hf ? SelectObject(dc, hf) : 0; DrawTextA(dc, t, -1, &rc, fl); if (alt) SelectObject(dc, alt); }   /* Schrift aus WM_SETFONT (Rufus: Abschnittsueberschriften) */
        } else if (typ == 4) fill(dc, 0, 0, w, hh, BLACK); else if (typ == 5) fill(dc, 0, 0, w, hh, GRAY); else if (typ == 6) fill(dc, 0, 0, w, hh, WHITE);
        else if (typ >= 7 && typ <= 9) { COLORREF k = typ == 7 ? BLACK : typ == 8 ? GRAY : WHITE; edge2(dc, 0, 0, w, hh, k, k); }   /* Rahmen: Inneres bleibt (Fenster darin) */
        else if (typ == 0x10) { fill(dc, 0, hh / 2, w, hh / 2 + 1, GRAY); fill(dc, 0, hh / 2 + 1, w, hh / 2 + 2, WHITE); }
        else if (typ == 0x11) { fill(dc, w / 2, 0, w / 2 + 1, hh, GRAY); fill(dc, w / 2 + 1, 0, w / 2 + 2, hh, WHITE); }
        else if (typ == 0x12) { edge2(dc, 0, 0, w, hh, GRAY, WHITE); edge2(dc, 1, 1, w - 1, hh - 1, WHITE, GRAY); }
        else fill(dc, 0, 0, w, hh, bg);
        EndPaint(h, &ps); return 0; }
    case WM_LBUTTONDOWN: if (GetWindowLongPtrA(h, GWL_STYLE) & SS_NOTIFY) notify(h, STN_CLICKED); return 0;
    case WM_NCHITTEST: return (GetWindowLongPtrA(h, GWL_STYLE) & SS_NOTIFY) ? HTCLIENT : HTTRANSPARENT;
    }
    return DefWindowProcA(h, m, wp, lp);
}

/* ───── EDIT ───── */
static int ed_reserve(struct ctl* c, int need) {
    if (need + 1 <= c->cap) return 1; int nc = c->cap ? c->cap : 64; while (nc < need + 1) nc *= 2; char* nb = realloc(c->buf, nc); if (!nb) return 0; c->buf = nb; c->cap = nc; return 1;
}
static void ed_lc(struct ctl* c, int pos, int* line, int* col) { int l = 0, s = 0; for (int i = 0; i < pos && i < c->len; i++) if (c->buf[i] == '\n') { l++; s = i + 1; } *line = l; *col = pos - s; }
static int ed_lstart(struct ctl* c, int line) { int s = 0; for (int i = 0; i < c->len && line > 0; i++) if (c->buf[i] == '\n') { line--; s = i + 1; } return line > 0 ? -1 : s; }
static int ed_llen(struct ctl* c, int start) { int n = 0; while (start + n < c->len && c->buf[start + n] != '\n') n++; return n; }
static int ed_lines(struct ctl* c) { int n = 1; for (int i = 0; i < c->len; i++) if (c->buf[i] == '\n') n++; return n; }
static void ed_sicht(HWND h, struct ctl* c) {
    RECT rc; GetClientRect(h, &rc); int cols = (rc.right - 8) / CW; if (cols < 1) cols = 1; int line, col; ed_lc(c, c->c, &line, &col);
    if (col < c->sx) c->sx = col; if (col >= c->sx + cols) c->sx = col - cols + 1;
    if (c->multi) { int rows = (rc.bottom - 4) / CH; if (rows < 1) rows = 1; if (line < c->top) c->top = line; if (line >= c->top + rows) c->top = line - rows + 1; }
}
static void ed_geaendert(HWND h, struct ctl* c) { ed_sicht(h, c); InvalidateRect(h, 0, FALSE); notify(h, EN_CHANGE); }
static void ed_setzen(struct ctl* c, const char* s) {   /* s: \r\n oder \n; intern nur \n */
    int n = 0; c->len = 0; if (!s) s = ""; int l = (int)strlen(s); if (!ed_reserve(c, l)) return;
    for (int i = 0; i < l; i++) { if (s[i] == '\r') continue; if (!c->multi && s[i] == '\n') continue; c->buf[n++] = s[i]; } c->buf[n] = 0; c->len = n; c->a = c->c = n; c->sx = c->top = 0;
}
static void ed_ersetzen(HWND h, struct ctl* c, const char* s, int n) {
    int a = c->a < c->c ? c->a : c->c, b = c->a < c->c ? c->c : c->a;
    int lim = c->limit ? c->limit : 30000; int ein = 0; char tmp[1024]; if (n > (int)sizeof tmp) n = sizeof tmp;
    for (int i = 0; i < n; i++) { char ch = s[i]; if (ch == '\r') continue; if (ch == '\n' && !c->multi) continue; if (c->num && (ch < '0' || ch > '9')) continue; tmp[ein++] = ch; }
    if (c->len - (b - a) + ein > lim) ein = lim - (c->len - (b - a)); if (ein < 0) ein = 0;
    if (!ed_reserve(c, c->len - (b - a) + ein)) return;
    memmove(c->buf + a + ein, c->buf + b, c->len - b + 1); memcpy(c->buf + a, tmp, ein); c->len = c->len - (b - a) + ein; c->a = c->c = a + ein; ed_geaendert(h, c);
}
static int ed_posvon(HWND h, struct ctl* c, int x, int y) {
    RECT rc; GetClientRect(h, &rc); int line = 0; if (c->multi) { line = c->top + (y - 2) / CH; if (y < 2) line = c->top - 1; if (line < 0) line = 0; int ml = ed_lines(c) - 1; if (line > ml) line = ml; }
    int s = ed_lstart(c, line); if (s < 0) s = 0; int ll = ed_llen(c, s); int col = c->sx + (x - 4 + CW / 2) / CW; if (x < 4) col = c->sx - 1; if (col < 0) col = 0; if (col > ll) col = ll; return s + col;
}
static void ed_zeichnen(HWND h, HDC dc, struct ctl* c) {
    RECT rc; GetClientRect(h, &rc); int w = rc.right, hh = rc.bottom; int en = IsWindowEnabled(h); COLORREF fg, bgc = (en && !c->ro) ? WHITE : FACE; int op;
    if (GetParent(h)) { COLORREF f2; int o2; COLORREF b2 = hintergrund(h, dc, WM_CTLCOLOREDIT, &f2, &o2); (void)b2; fg = en ? f2 : GRAY; op = o2; (void)op; } else fg = BLACK;
    fill(dc, 0, 0, w, hh, bgc); DWORD ex = (DWORD)GetWindowLongPtrA(h, GWL_EXSTYLE), st = (DWORD)GetWindowLongPtrA(h, GWL_STYLE);
    int ins = 0; if (ex & WS_EX_CLIENTEDGE) { sunken(dc, 0, 0, w, hh); ins = 2; } else if (st & WS_BORDER) { edge2(dc, 0, 0, w, hh, BLACK, BLACK); ins = 1; }
    IntersectClipRect(dc, ins + 1, ins + 1, w - ins - 1, hh - ins - 1);
    int sa = c->a < c->c ? c->a : c->c, sb = c->a < c->c ? c->c : c->a; int focus = GetFocus() == h; int rows = c->multi ? (hh - 4) / CH + 1 : 1; int cols = (w - 8) / CW + 2;
    int line0 = c->multi ? c->top : 0; int s = ed_lstart(c, line0); if (s < 0) s = c->len;
    SetBkMode(dc, OPAQUE);
    for (int r = 0; r < rows && s <= c->len; r++) {
        int ll = ed_llen(c, s); int y = c->multi ? 2 + r * CH : (hh - CH) / 2; int x0 = 4;
        char run[200]; int rn = 0, rs = -1, ri = 0;
        for (int i = c->sx; i < ll && i - c->sx < cols; i++) {
            int selv = en ? (s + i >= sa && s + i < sb) : 0; char ch = c->pw ? '*' : c->buf[s + i];
            if (rn && (selv != rs || rn >= (int)sizeof run - 1)) { SetTextColor(dc, rs ? WHITE : fg); SetBkColor(dc, rs ? RGB(0, 0, 128) : bgc); TextOutA(dc, x0 + ri * CW, y, run, rn); ri += rn; rn = 0; }
            if (!rn) rs = selv; run[rn++] = ch;
        }
        if (rn) { SetTextColor(dc, rs ? WHITE : fg); SetBkColor(dc, rs ? RGB(0, 0, 128) : bgc); TextOutA(dc, x0 + ri * CW, y, run, rn); }
        if (focus && c->c >= s && c->c <= s + ll) { int cx = x0 + (c->c - s - c->sx) * CW; fill(dc, cx, y, cx + 1, y + CH, BLACK); }
        if (s + ll >= c->len) break; s += ll + 1;
    }
}
/* RichEdit EM_SETTEXTEX: RTF in reinen Text (Win95OS zeigt RichEdit als mehrzeiliges Eingabefeld ohne Formatierung).
 * Verstanden: Gruppen, \line \par \tab, \'hh, \uN (mit Ersatzzeichen), \\ \{ \}; Kopfgruppen (fonttbl, colortbl,
 * stylesheet, info, pict, \*...) fallen weg, alle anderen Steuerwoerter (\b, \fs20 ...) werden uebergangen.
 * Ergebnis als UTF-16, das Eingabefeld bekommt es ueber den A-Weg wie WM_SETTEXT. */
static void rtf_w(WCHAR* o, int* n, int max, WCHAR c) { if (*n < max - 1) o[(*n)++] = c; }
static void rtf_bytes(WCHAR* o, int* n, int max, const char* b, int len, UINT cp) {
    if (len <= 0) return; int k = MultiByteToWideChar(cp, 0, b, len, o + *n, max - 1 - *n); if (k > 0) *n += k;
}
static WCHAR* rtf_zu_text(const char* in, UINT cp) {
    int max = (int)strlen(in) + 2; WCHAR* o = (WCHAR*)malloc((size_t)max * sizeof(WCHAR)); if (!o) return 0; int n = 0;
    int tiefe = 0, ueberspringen = -1, uc = 1, ersatz = 0;   /* ueberspringen: Tiefe der weggelassenen Gruppe */
    const char* p = in; const char* lauf = 0;
#define RTF_LAUF_ENDE() do { if (lauf) { if (ueberspringen < 0) rtf_bytes(o, &n, max, lauf, (int)(p - lauf), cp); lauf = 0; } } while (0)
    while (*p) {
        char c = *p;
        if (c == '{') { RTF_LAUF_ENDE(); tiefe++; p++;
            if (ueberspringen < 0 && p[0] == '\\' && p[1] == '*') ueberspringen = tiefe;
            else if (ueberspringen < 0 && p[0] == '\\') { const char* q = p + 1; char w[16]; int k = 0; while (*q >= 'a' && *q <= 'z' && k < 15) w[k++] = *q++; w[k] = 0;
                if (!strcmp(w, "fonttbl") || !strcmp(w, "colortbl") || !strcmp(w, "stylesheet") || !strcmp(w, "info") || !strcmp(w, "pict") || !strcmp(w, "header") || !strcmp(w, "footer")) ueberspringen = tiefe; }
            continue; }
        if (c == '}') { RTF_LAUF_ENDE(); if (ueberspringen == tiefe) ueberspringen = -1; tiefe--; p++; continue; }
        if (c == '\r' || c == '\n') { RTF_LAUF_ENDE(); p++; continue; }
        if (c != '\\') { if (ersatz > 0) { ersatz--; p++; continue; } if (!lauf) lauf = p; p++; continue; }
        RTF_LAUF_ENDE(); p++;
        if (*p == '\\' || *p == '{' || *p == '}') { if (ersatz > 0) ersatz--; else if (ueberspringen < 0) rtf_w(o, &n, max, (WCHAR)*p); p++; continue; }
        if (*p == '\'') { int v = 0; for (int i = 1; i <= 2; i++) { char h = p[i]; v = v * 16 + (h >= '0' && h <= '9' ? h - '0' : h >= 'a' && h <= 'f' ? h - 'a' + 10 : h >= 'A' && h <= 'F' ? h - 'A' + 10 : 0); if (!h) break; }
            p += (p[1] && p[2]) ? 3 : 1; if (ersatz > 0) { ersatz--; continue; } if (ueberspringen < 0) { char b = (char)v; rtf_bytes(o, &n, max, &b, 1, 1252); } continue; }
        if ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z')) {
            char w[24]; int k = 0; while (((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z')) && k < 23) w[k++] = *p++; w[k] = 0;
            int neg = 0, hat = 0; long v = 0; if (*p == '-') { neg = 1; p++; } while (*p >= '0' && *p <= '9') { v = v * 10 + (*p - '0'); p++; hat = 1; } if (neg) v = -v;
            if (*p == ' ') p++;
            if (ueberspringen >= 0) continue;
            if (!strcmp(w, "line") || !strcmp(w, "par")) { rtf_w(o, &n, max, '\r'); rtf_w(o, &n, max, '\n'); }
            else if (!strcmp(w, "tab")) rtf_w(o, &n, max, '\t');
            else if (!strcmp(w, "uc") && hat) uc = (int)v;
            else if (!strcmp(w, "u") && hat) { if (v < 0) v += 65536; rtf_w(o, &n, max, (WCHAR)v); ersatz = uc; }
            else if (!strcmp(w, "emdash")) rtf_w(o, &n, max, 0x2014); else if (!strcmp(w, "endash")) rtf_w(o, &n, max, 0x2013);
            else if (!strcmp(w, "lquote")) rtf_w(o, &n, max, 0x2018); else if (!strcmp(w, "rquote")) rtf_w(o, &n, max, 0x2019);
            else if (!strcmp(w, "ldblquote")) rtf_w(o, &n, max, 0x201C); else if (!strcmp(w, "rdblquote")) rtf_w(o, &n, max, 0x201D);
            else if (!strcmp(w, "bullet")) rtf_w(o, &n, max, 0x2022);
            continue;
        }
        if (*p) p++;   /* sonstiges Steuerzeichen (\~ \- \_ ...) */
    }
    RTF_LAUF_ENDE();
#undef RTF_LAUF_ENDE
    o[n] = 0; return o;
}
static void ed_settextex(HWND h, struct ctl* c, const DWORD* st, const char* text) {
    if (!c || !text) return; UINT cp = st ? st[1] : CP_ACP; if (cp == 1200) { /* UTF-16 */ int l = WideCharToMultiByte(CP_ACP, 0, (LPCWSTR)text, -1, 0, 0, 0, 0); char* a = (char*)malloc(l > 0 ? l : 1); if (!a) return; WideCharToMultiByte(CP_ACP, 0, (LPCWSTR)text, -1, a, l, 0, 0); text = a; cp = CP_ACP;
        int sel = st && (st[0] & ST_SELECTION); if (sel) ed_ersetzen(h, c, a, (int)strlen(a)); else { ed_setzen(c, a); c->a = c->c = 0; ed_geaendert(h, c); } free(a); return; }
    WCHAR* w = 0;
    if (!strncmp(text, "{\\rtf", 5)) w = rtf_zu_text(text, cp ? cp : CP_ACP);
    else { int l = MultiByteToWideChar(cp ? cp : CP_ACP, 0, text, -1, 0, 0); if (l > 0 && (w = (WCHAR*)malloc((size_t)l * sizeof(WCHAR)))) MultiByteToWideChar(cp ? cp : CP_ACP, 0, text, -1, w, l); }
    if (!w) return;
    int l = WideCharToMultiByte(CP_ACP, 0, w, -1, 0, 0, 0, 0); char* a = (char*)malloc(l > 0 ? l : 1); if (!a) { free(w); return; } WideCharToMultiByte(CP_ACP, 0, w, -1, a, l, 0, 0); free(w);
    if (st && (st[0] & ST_SELECTION)) ed_ersetzen(h, c, a, (int)strlen(a)); else { ed_setzen(c, a); c->a = c->c = 0; ed_geaendert(h, c); }
    free(a);
}
static void ed_nachrichtext(struct ctl* c, char* o, int max, int* n) { int k = 0; for (int i = 0; i < c->len && k < max - 2; i++) { if (c->buf[i] == '\n') o[k++] = '\r'; if (k < max - 1) o[k++] = c->buf[i]; } o[k] = 0; *n = k; }
static LRESULT CALLBACK edit_proc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    struct ctl* c = ctl_hol(h);
    switch (m) {
    case WM_NCCREATE: return 1;
    case WM_CREATE: { c = ctl_neu(h, 2); if (!c) return -1; DWORD st = (DWORD)GetWindowLongPtrA(h, GWL_STYLE); c->multi = (st & ES_MULTILINE) != 0; c->pw = (st & ES_PASSWORD) != 0; c->ro = (st & ES_READONLY) != 0; c->num = (st & ES_NUMBER) != 0;
        const CREATESTRUCTA* cs = (const CREATESTRUCTA*)lp; ed_setzen(c, cs && cs->lpszName > (LPCSTR)0x10000 ? cs->lpszName : ""); c->a = c->c = 0; return 0; }
    case WM_NCDESTROY: ctl_weg(h); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: { PAINTSTRUCT ps; HDC dc = BeginPaint(h, &ps); if (c) ed_zeichnen(h, dc, c); EndPaint(h, &ps); return 0; }
    case WM_SETFOCUS: InvalidateRect(h, 0, FALSE); notify(h, EN_SETFOCUS); return 0;
    case WM_KILLFOCUS: InvalidateRect(h, 0, FALSE); notify(h, EN_KILLFOCUS); return 0;
    case WM_ENABLE: InvalidateRect(h, 0, FALSE); return 0;
    case WM_SETTEXT: if (c) { ed_setzen(c, (const char*)lp); c->a = c->c = 0; ed_geaendert(h, c); } return 1;
    case WM_GETTEXT: { if (!c || !wp || !lp) return 0; static char tmp[65536]; int n; ed_nachrichtext(c, tmp, sizeof tmp, &n); if (n > (int)wp - 1) n = (int)wp - 1; memcpy((char*)lp, tmp, n); ((char*)lp)[n] = 0; return n; }
    case WM_GETTEXTLENGTH: { if (!c) return 0; int n = c->len; for (int i = 0; i < c->len; i++) if (c->buf[i] == '\n') n++; return n; }
    case WM_LBUTTONDOWN: if (c) { SetFocus(h); SetCapture(h); int p = ed_posvon(h, c, (short)LOWORD(lp), (short)HIWORD(lp)); c->c = p; if (!(GetKeyState(VK_SHIFT) & 0x8000)) c->a = p; ed_sicht(h, c); InvalidateRect(h, 0, FALSE); } return 0;
    case WM_MOUSEMOVE: if (c && (wp & MK_LBUTTON) && GetCapture() == h) { c->c = ed_posvon(h, c, (short)LOWORD(lp), (short)HIWORD(lp)); ed_sicht(h, c); InvalidateRect(h, 0, FALSE); } return 0;
    case WM_LBUTTONUP: if (GetCapture() == h) ReleaseCapture(); return 0;
    case WM_MOUSEWHEEL: if (c && c->multi) { int d = (short)HIWORD(wp); c->top -= d / 120 * 3; int mx = ed_lines(c) - 1; if (c->top > mx) c->top = mx; if (c->top < 0) c->top = 0; InvalidateRect(h, 0, FALSE); } return 0;
    case WM_KEYDOWN: if (!c) return 0; {
        int sh = (GetKeyState(VK_SHIFT) & 0x8000) != 0, line, col, ch = 0; ed_lc(c, c->c, &line, &col);
        switch (wp) {
        case VK_LEFT: if (c->c > 0) c->c--; ch = 1; break;
        case VK_RIGHT: if (c->c < c->len) c->c++; ch = 1; break;
        case VK_UP: if (c->multi && line > 0) { int s = ed_lstart(c, line - 1), l = ed_llen(c, s); c->c = s + (col < l ? col : l); } ch = 1; break;
        case VK_DOWN: if (c->multi) { int s = ed_lstart(c, line + 1); if (s >= 0) { int l = ed_llen(c, s); c->c = s + (col < l ? col : l); } } ch = 1; break;
        case VK_HOME: c->c -= col; ch = 1; break;
        case VK_END: { int s = c->c - col; c->c = s + ed_llen(c, s); ch = 1; break; }
        case VK_DELETE: if (!c->ro) { if (c->a == c->c) { if (c->c < c->len) { c->a = c->c; c->c++; } else break; } ed_ersetzen(h, c, "", 0); } return 0;
        default: return 0;
        }
        if (ch) { if (!sh) c->a = c->c; ed_sicht(h, c); InvalidateRect(h, 0, FALSE); } return 0; }
    case WM_CHAR: if (!c || c->ro) return 0; {
        if (wp == 1) { c->a = 0; c->c = c->len; InvalidateRect(h, 0, FALSE); return 0; }
        if (wp == 8) { if (c->a == c->c) { if (c->c == 0) return 0; c->a = c->c - 1; } ed_ersetzen(h, c, "", 0); return 0; }
        if (wp == 13) { if (c->multi) ed_ersetzen(h, c, "\n", 1); return 0; }
        if (wp < 32 || wp == 127) return 0; char ch = (char)wp; ed_ersetzen(h, c, &ch, 1); return 0; }
    case EM_GETSEL: { int a = c->a < c->c ? c->a : c->c, b = c->a < c->c ? c->c : c->a; if (wp) *(DWORD*)wp = a; if (lp) *(DWORD*)lp = b; return MAKELONG(a, b); }
    case EM_SETSEL: if (c) { int a = (int)wp, b = (int)lp; if (b < 0 || b > c->len) b = c->len; if (a < 0) a = b; if (a > c->len) a = c->len; c->a = a; c->c = b; ed_sicht(h, c); InvalidateRect(h, 0, FALSE); } return 0;
    case EM_REPLACESEL: if (c) { const char* s = (const char*)lp; ed_ersetzen(h, c, s, (int)strlen(s)); } return 0;
    case WM_USER + 97: /* EM_SETTEXTEX (RichEdit) */ ed_settextex(h, c, (const DWORD*)wp, (const char*)lp); return 1;
    case WM_USER + 91: /* EM_AUTOURLDETECT */ return 0;
    case WM_USER + 69: /* EM_SETEVENTMASK */ return 0;
    case WM_USER + 67: /* EM_SETBKGNDCOLOR */ return 0;
    case WM_USER + 65: /* EM_REQUESTRESIZE */ return 0;
    case EM_SETLIMITTEXT: if (c) c->limit = (int)wp; return 0;
    case EM_GETLINECOUNT: return c ? ed_lines(c) : 0;
    case EM_SETREADONLY: if (c) c->ro = wp != 0; InvalidateRect(h, 0, FALSE); return 1;
    case EM_SETPASSWORDCHAR: if (c) c->pw = wp != 0; InvalidateRect(h, 0, FALSE); return 0;
    case EM_SCROLLCARET: if (c) ed_sicht(h, c); InvalidateRect(h, 0, FALSE); return 0;
    case EM_GETMODIFY: return 0; case EM_SETMODIFY: return 0;
    case EM_LINELENGTH: if (c) { int s = ed_lstart(c, (int)wp); return s < 0 ? 0 : ed_llen(c, s); } return 0;
    case WM_GETDLGCODE: return 0x80 | 0x1;
    }
    return DefWindowProcA(h, m, wp, lp);
}

/* ───── Registrierung beim ersten Erzeugen ───── */
static int gl(const char* a, const char* b) { for (; *a && *b; a++, b++) { char x = *a, y = *b; if (x >= 'A' && x <= 'Z') x += 32; if (y >= 'A' && y <= 'Z') y += 32; if (x != y) return 0; } return !*a && !*b; }
WNDPROC w95k_klasse2(const char* name);
void w95k_integriert(const char* name) {
    WNDPROC p = 0; UINT stil = 0; if (!name || (uintptr_t)name < 0x10000) return;
    if (gl(name, "BUTTON")) p = knopf_proc; else if (gl(name, "STATIC")) p = stat_proc; else if (gl(name, "EDIT")) p = edit_proc;
    /* RichEdit: als mehrzeiliges Eingabefeld (ohne Formatierung; Protokollfenster wie bei Rufus zeigen nur Text) */
    else if (gl(name, "RichEdit20W") || gl(name, "RichEdit20A") || gl(name, "RICHEDIT50W") || gl(name, "RICHEDIT")) p = edit_proc;
    else p = w95k_klasse2(name);
    if (!p) return;
    WNDCLASSA wc; if (GetClassInfoA(NULL, name, &wc)) return;
    memset(&wc, 0, sizeof wc); wc.style = stil; wc.lpfnWndProc = p; wc.lpszClassName = name; wc.hCursor = 0; wc.hbrBackground = 0; RegisterClassA(&wc);
}

/* ───── MessageBox ───── */
struct mb { HWND fenster; int ergebnis, fertig, def, abbr; const char* text; UINT typ; };
static struct mb* g_mb;
static LRESULT CALLBACK mb_proc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_PAINT: {
        PAINTSTRUCT ps; HDC dc = BeginPaint(h, &ps); RECT rc; GetClientRect(h, &rc); fill(dc, 0, 0, rc.right, rc.bottom, FACE);
        if (g_mb) {
            int ik = g_mb->typ & 0xF0; int tx = 16;
            if (ik) {
                COLORREF farbe = ik == MB_ICONHAND ? RGB(200, 0, 0) : ik == MB_ICONQUESTION ? RGB(0, 0, 200) : ik == MB_ICONEXCLAMATION ? RGB(230, 200, 0) : RGB(0, 0, 200); const char* z = ik == MB_ICONHAND ? "X" : ik == MB_ICONQUESTION ? "?" : ik == MB_ICONEXCLAMATION ? "!" : "i";
                HBRUSH b = CreateSolidBrush(farbe), ob; HPEN p = CreatePen(PS_SOLID, 1, BLACK); HGDIOBJ op = SelectObject(dc, p); ob = SelectObject(dc, b); Ellipse(dc, 16, 16, 48, 48); SelectObject(dc, op); SelectObject(dc, ob); DeleteObject(p); DeleteObject(b);
                SetBkMode(dc, TRANSPARENT); SetTextColor(dc, WHITE); TextOutA(dc, 28, 24, z, 1); tx = 60;
            }
            RECT tr = { tx, 16, rc.right - 16, rc.bottom - 56 }; SetBkMode(dc, TRANSPARENT); SetTextColor(dc, BLACK); DrawTextA(dc, g_mb->text, -1, &tr, DT_LEFT | DT_WORDBREAK | DT_NOPREFIX);
        }
        EndPaint(h, &ps); return 0; }
    case WM_ERASEBKGND: return 1;
    case WM_COMMAND: if (g_mb && HIWORD(wp) == BN_CLICKED) { g_mb->ergebnis = LOWORD(wp); g_mb->fertig = 1; } return 0;
    case WM_KEYDOWN: if (g_mb) { if (wp == VK_RETURN) { g_mb->ergebnis = g_mb->def; g_mb->fertig = 1; } else if (wp == VK_ESCAPE && g_mb->abbr) { g_mb->ergebnis = g_mb->abbr; g_mb->fertig = 1; } } return 0;
    case WM_CHAR: if (g_mb && wp == 13) { g_mb->ergebnis = g_mb->def; g_mb->fertig = 1; } else if (g_mb && wp == 27 && g_mb->abbr) { g_mb->ergebnis = g_mb->abbr; g_mb->fertig = 1; } return 0;
    case WM_CLOSE: if (g_mb) { if (g_mb->abbr) { g_mb->ergebnis = g_mb->abbr; g_mb->fertig = 1; } else if ((g_mb->typ & 0xF) == MB_OK) { g_mb->ergebnis = IDOK; g_mb->fertig = 1; } } return 0;
    }
    return DefWindowProcA(h, m, wp, lp);
}
static int mb_zeigen(HWND owner, const char* text, const char* titel, UINT typ) {
    static const char* nam[] = { "OK", "Abbrechen", "Abbrechen", "Wiederholen", "Ignorieren", "Ja", "Nein", "", "", "Wiederholen", "Weiter" };
    int ids[3], n = 0; int art = typ & 0xF;
    switch (art) {
    case MB_OK: ids[n++] = IDOK; break; case MB_OKCANCEL: ids[n++] = IDOK; ids[n++] = IDCANCEL; break;
    case MB_ABORTRETRYIGNORE: ids[n++] = IDABORT; ids[n++] = IDRETRY; ids[n++] = IDIGNORE; break;
    case MB_YESNOCANCEL: ids[n++] = IDYES; ids[n++] = IDNO; ids[n++] = IDCANCEL; break;
    case MB_YESNO: ids[n++] = IDYES; ids[n++] = IDNO; break; case MB_RETRYCANCEL: ids[n++] = IDRETRY; ids[n++] = IDCANCEL; break;
    default: ids[n++] = IDCANCEL; ids[n++] = 10; ids[n++] = 11; break;
    }
    static const char* names_by_id[12] = { "", "OK", "Abbrechen", "Abbrechen", "Wiederholen", "Ignorieren", "Ja", "Nein", "", "", "Wiederholen", "Weiter" }; (void)nam;
    struct mb mb; memset(&mb, 0, sizeof mb); mb.text = text; mb.typ = typ; int dn = (typ >> 8) & 3; if (dn >= n) dn = 0; mb.def = ids[dn];
    for (int i = 0; i < n; i++) if (ids[i] == IDCANCEL) mb.abbr = IDCANCEL; if (!mb.abbr) for (int i = 0; i < n; i++) if (ids[i] == IDNO) mb.abbr = 0;
    /* Zeilen wie DrawText(DT_WORDBREAK) zaehlen: Absaetze ueber 56 Zeichen an Wortgrenzen umbrechen */
    int maxl = 0, zl = 0;
    for (const char* p = text;;) {
        const char* e = p; while (*e && *e != '\n') e++;
        int len = (int)(e - p); if (len > 0 && p[len - 1] == '\r') len--;
        if (len <= 56) { zl++; if (len > maxl) maxl = len; }
        else {   /* wie der Umbruch in DrawText: hoechstens 56 Zeichen, am letzten Leerzeichen davor */
            maxl = 56; int pos = 0;
            while (pos < len) { if (len - pos <= 56) { zl++; break; }
                int sp = -1; for (int k = pos; k < pos + 56; k++) if (p[k] == ' ') sp = k;
                zl++; pos = sp > pos ? sp + 1 : pos + 56; }
        }
        if (!*e) break; p = e + 1;
    }
    if (zl < 1) zl = 1;
    int ik = (typ & 0xF0) != 0; int tw = maxl * CW, bw = n * 84 + 12, cw = (ik ? 60 : 16) + tw + 16; if (cw < bw + 24) cw = bw + 24; if (cw < 160) cw = 160;
    int th = zl * CH; if (ik && th < 32) th = 32; int ch = 16 + th + 20 + 25 + 14;
    WNDCLASSA wc; if (!GetClassInfoA(NULL, "W95MsgBox", &wc)) { memset(&wc, 0, sizeof wc); wc.lpfnWndProc = mb_proc; wc.lpszClassName = "W95MsgBox"; wc.hbrBackground = 0; RegisterClassA(&wc); }
    int sx = GetSystemMetrics(SM_CXSCREEN), sy = GetSystemMetrics(SM_CYSCREEN); int ow = cw + 10, oh = ch + 28;
    g_mb = &mb; HWND w = CreateWindowExA(0, "W95MsgBox", titel ? titel : "", WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE, (sx - ow) / 2, (sy - oh) / 3, ow, oh, 0, 0, 0, 0);
    if (!w) { g_mb = 0; return 0; }
    mb.fenster = w; g_msgwnd = w; int bx = (cw - (n * 84 - 9)) / 2;
    HWND first = 0;
    for (int i = 0; i < n; i++) {
        HWND b = CreateWindowExA(0, "BUTTON", names_by_id[ids[i]], WS_CHILD | WS_VISIBLE | WS_TABSTOP | (ids[i] == mb.def ? BS_DEFPUSHBUTTON : BS_PUSHBUTTON), bx + i * 84, ch - 14 - 25, 75, 25, w, (HMENU)(INT_PTR)ids[i], 0, 0);
        if (ids[i] == mb.def) first = b;
    }
    SetFocus(first ? first : w); InvalidateRect(w, 0, TRUE); UpdateWindow(w);
    MSG msg; while (!mb.fertig && GetMessageA(&msg, 0, 0, 0) > 0) { TranslateMessage(&msg); DispatchMessageA(&msg); }
    if (!mb.fertig) PostQuitMessage((int)msg.wParam);
    DestroyWindow(w); g_mb = 0; g_msgwnd = 0; return mb.ergebnis ? mb.ergebnis : IDOK;
}
int WINAPI w95_MessageBoxA(HWND o, LPCSTR t, LPCSTR c, UINT ty) { return mb_zeigen(o, t ? t : "", c, ty); }
int WINAPI w95_MessageBoxW(HWND o, LPCWSTR t, LPCWSTR c, UINT ty) {
    char a[1024], b[256]; a[0] = b[0] = 0; if (t) { WideCharToMultiByte(CP_ACP, 0, t, -1, a, sizeof a, 0, 0); a[sizeof a - 1] = 0; } if (c) { WideCharToMultiByte(CP_ACP, 0, c, -1, b, sizeof b, 0, 0); b[sizeof b - 1] = 0; }
    return mb_zeigen(o, a, c ? b : 0, ty);
}
int WINAPI w95_MessageBoxExA(HWND o, LPCSTR t, LPCSTR c, UINT ty, WORD l) { (void)l; return w95_MessageBoxA(o, t, c, ty); }
int WINAPI w95_MessageBoxExW(HWND o, LPCWSTR t, LPCWSTR c, UINT ty, WORD l) { (void)l; return w95_MessageBoxW(o, t, c, ty); }

/* ───── Fenstertext-Funktionen (laufen ueber WM_SETTEXT/WM_GETTEXT, damit Steuerelemente sie beantworten) ───── */
BOOL WINAPI w95_SetWindowTextA(HWND h, LPCSTR s) { if (!IsWindow(h)) return FALSE; SendMessageA(h, WM_SETTEXT, 0, (LPARAM)(s ? s : "")); return TRUE; }
BOOL WINAPI w95_SetWindowTextW(HWND h, LPCWSTR s) { char a[1024]; a[0] = 0; if (s) { WideCharToMultiByte(CP_ACP, 0, s, -1, a, sizeof a, 0, 0); a[sizeof a - 1] = 0; } return w95_SetWindowTextA(h, a); }
int WINAPI w95_GetWindowTextLengthA(HWND h) { return IsWindow(h) ? (int)SendMessageA(h, WM_GETTEXTLENGTH, 0, 0) : 0; }
int WINAPI w95_GetWindowTextLengthW(HWND h) { return w95_GetWindowTextLengthA(h); }
int WINAPI w95_GetWindowTextA(HWND h, LPSTR o, int max) { if (!IsWindow(h) || max <= 0) return 0; o[0] = 0; return (int)SendMessageA(h, WM_GETTEXT, max, (LPARAM)o); }
int WINAPI w95_GetWindowTextW(HWND h, LPWSTR o, int max) {
    if (!IsWindow(h) || max <= 0) return 0; int n = w95_GetWindowTextLengthA(h); char* t = malloc(n + 2); if (!t) { o[0] = 0; return 0; } t[0] = 0; n = (int)SendMessageA(h, WM_GETTEXT, n + 1, (LPARAM)t);
    if (n > max - 1) n = max - 1; MultiByteToWideChar(CP_ACP, 0, t, n, o, n); o[n] = 0; free(t); return n;
}
