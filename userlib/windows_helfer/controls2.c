/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* w95crt.dll, Steuerelemente Teil 2: SCROLLBAR, LISTBOX, COMBOBOX (+ Bildlauf-Funktionen). */
#include <windows.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>

#define CH 16
#define FACE RGB(192,192,192)
#define GRAY RGB(128,128,128)
#define WHITE RGB(255,255,255)
#define BLACK RGB(0,0,0)
#define NAVY RGB(0,0,128)

static void fill(HDC dc, int l, int t, int r, int b, COLORREF c) { if (r <= l || b <= t) return; RECT rc = { l, t, r, b }; SetBkColor(dc, c); ExtTextOutA(dc, 0, 0, ETO_OPAQUE, &rc, "", 0, NULL); }
static void edge2(HDC dc, int l, int t, int r, int b, COLORREF tl, COLORREF br) { fill(dc, l, t, r - 1, t + 1, tl); fill(dc, l, t, l + 1, b - 1, tl); fill(dc, l, b - 1, r, b, br); fill(dc, r - 1, t, r, b - 1, br); }
static void raised(HDC dc, int l, int t, int r, int b) { edge2(dc, l, t, r, b, WHITE, BLACK); edge2(dc, l + 1, t + 1, r - 1, b - 1, FACE, GRAY); }
static void sunken(HDC dc, int l, int t, int r, int b) { edge2(dc, l, t, r, b, GRAY, WHITE); edge2(dc, l + 1, t + 1, r - 1, b - 1, BLACK, FACE); }
static LONG_PTR gid(HWND h) { return GetWindowLongPtrA(h, GWLP_ID); }
static void notify(HWND h, int code) { HWND p = GetParent(h); if (p) SendMessageA(p, WM_COMMAND, MAKEWPARAM(gid(h) & 0xFFFF, code), (LPARAM)h); }
static int ieq_n(const char* a, const char* b, int n) { for (int i = 0; i < n; i++) { char x = a[i], y = b[i]; if (x >= 'A' && x <= 'Z') x += 32; if (y >= 'A' && y <= 'Z') y += 32; if (x != y) return 0; if (!x) break; } return 1; }
static int icmp(const char* a, const char* b) { for (;; a++, b++) { char x = *a, y = *b; if (x >= 'A' && x <= 'Z') x += 32; if (y >= 'A' && y <= 'Z') y += 32; if (x != y) return x < y ? -1 : 1; if (!x) return 0; } }

/* ───── Bildlaufleisten-Zeichnung/-Geometrie (gemeinsam) ───── */
struct sbi { int min, max, page, pos; };
static void sb_geo(int len, const struct sbi* s, int* tp, int* ts) {
    int track = len - 32; if (track < 0) track = 0; int rng = s->max - s->min + 1; int ths = 16;
    if (s->page > 0 && rng > 0) { ths = (int)((long)track * s->page / rng); if (ths < 16) ths = 16; } if (ths > track) ths = track;
    int span = rng - (s->page > 0 ? s->page : 0); int pos = 16; if (span > 0) pos = 16 + (int)((long)(s->pos - s->min) * (track - ths) / span); *tp = pos; *ts = ths;
}
static void pfeil(HDC dc, int x, int y, int w, int h, int dir, int en) {   /* Dreieck im Knopf (x,y,w,h) */
    COLORREF k = en ? BLACK : GRAY; int cx = x + w / 2, cy = y + h / 2;
    for (int i = 0; i < 4; i++) { int len = 1 + 2 * i;
        if (dir == 0) fill(dc, cx - i, cy - 2 + i, cx - i + len, cy - 1 + i, k); if (dir == 1) fill(dc, cx - i, cy + 1 - i, cx - i + len, cy + 2 - i, k);
        if (dir == 2) fill(dc, cx - 2 + i, cy - i, cx - 1 + i, cy - i + len, k); if (dir == 3) fill(dc, cx + 1 - i, cy - i, cx + 2 - i, cy - i + len, k); }
}
static void sb_zeichnen(HDC dc, int x, int y, int w, int h, int vert, const struct sbi* s, int en, int pressed) {
    int len = vert ? h : w; int tp, ts; sb_geo(len, s, &tp, &ts);
    fill(dc, x, y, x + w, y + h, RGB(224, 224, 224));
    if (vert) {
        if (pressed == 1) edge2(dc, x, y, x + w, y + 16, GRAY, GRAY); else raised(dc, x, y, x + w, y + 16); pfeil(dc, x, y, w, 16, 0, en);
        if (pressed == 5) edge2(dc, x, y + h - 16, x + w, y + h, GRAY, GRAY); else raised(dc, x, y + h - 16, x + w, y + h); pfeil(dc, x, y + h - 16, w, 16, 1, en);
        if (en && h > 34) { fill(dc, x, y + tp, x + w, y + tp + ts, FACE); raised(dc, x, y + tp, x + w, y + tp + ts); }
    } else {
        if (pressed == 1) edge2(dc, x, y, x + 16, y + h, GRAY, GRAY); else raised(dc, x, y, x + 16, y + h); pfeil(dc, x, y, 16, h, 2, en);
        if (pressed == 5) edge2(dc, x + w - 16, y, x + w, y + h, GRAY, GRAY); else raised(dc, x + w - 16, y, x + w, y + h); pfeil(dc, x + w - 16, y, 16, h, 3, en);
        if (en && w > 34) { fill(dc, x + tp, y, x + tp + ts, y + h, FACE); raised(dc, x + tp, y, x + tp + ts, y + h); }
    }
}
static int sb_teil(int len, const struct sbi* s, int p) {   /* 1 Pfeil1, 2 Seite davor, 3 Daumen, 4 Seite danach, 5 Pfeil2 */
    int tp, ts; sb_geo(len, s, &tp, &ts); if (p < 16) return 1; if (p >= len - 16) return 5; if (p < tp) return 2; if (p >= tp + ts) return 4; return 3;
}
static int sb_pos_von(int len, const struct sbi* s, int p, int grab) {
    int tp, ts; sb_geo(len, s, &tp, &ts); int track = len - 32 - ts; int span = s->max - s->min + 1 - (s->page > 0 ? s->page : 0); if (track <= 0 || span <= 0) return s->pos;
    int v = s->min + (int)((long)(p - grab - 16) * span / track); if (v < s->min) v = s->min; if (v > s->min + span) v = s->min + span; return v;
}

/* ───── Bildlaufleisten-Steuerelement ───── */
struct sbc { HWND h; struct sbi s; int vert, drag, grab, press; };
static struct sbc* sbt[128];
static struct sbc* sb_hol(HWND h) { for (int i = 0; i < 128; i++) if (sbt[i] && sbt[i]->h == h) return sbt[i]; return 0; }
static void sb_senden(struct sbc* c, int code, int pos) { HWND p = GetParent(c->h); if (p) SendMessageA(p, c->vert ? WM_VSCROLL : WM_HSCROLL, MAKEWPARAM(code, pos), (LPARAM)c->h); }
static LRESULT CALLBACK sb_proc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    struct sbc* c = sb_hol(h);
    switch (m) {
    case WM_NCCREATE: return 1;
    case WM_CREATE: for (int i = 0; i < 128; i++) if (!sbt[i]) { c = calloc(1, sizeof *c); if (!c) return -1; c->h = h; c->s.max = 100; c->vert = (GetWindowLongPtrA(h, GWL_STYLE) & SBS_VERT) != 0; sbt[i] = c; return 0; } return -1;
    case WM_NCDESTROY: for (int i = 0; i < 128; i++) if (sbt[i] && sbt[i]->h == h) { free(sbt[i]); sbt[i] = 0; } return 0;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: { PAINTSTRUCT ps; HDC dc = BeginPaint(h, &ps); RECT rc; GetClientRect(h, &rc); if (c) sb_zeichnen(dc, 0, 0, rc.right, rc.bottom, c->vert, &c->s, IsWindowEnabled(h), c->press); EndPaint(h, &ps); return 0; }
    case WM_LBUTTONDOWN: if (c && IsWindowEnabled(h)) {
        RECT rc; GetClientRect(h, &rc); int len = c->vert ? rc.bottom : rc.right; int p = c->vert ? (short)HIWORD(lp) : (short)LOWORD(lp); int t = sb_teil(len, &c->s, p);
        SetCapture(h); c->press = t == 1 || t == 5 ? t : 0;
        if (t == 1) sb_senden(c, SB_LINEUP, 0); else if (t == 5) sb_senden(c, SB_LINEDOWN, 0); else if (t == 2) sb_senden(c, SB_PAGEUP, 0); else if (t == 4) sb_senden(c, SB_PAGEDOWN, 0);
        else if (t == 3) { int tp, ts; sb_geo(len, &c->s, &tp, &ts); c->drag = 1; c->grab = p - tp; }
        InvalidateRect(h, 0, FALSE); } return 0;
    case WM_MOUSEMOVE: if (c && c->drag && GetCapture() == h) { RECT rc; GetClientRect(h, &rc); int len = c->vert ? rc.bottom : rc.right; int p = c->vert ? (short)HIWORD(lp) : (short)LOWORD(lp); c->s.pos = sb_pos_von(len, &c->s, p, c->grab); sb_senden(c, SB_THUMBTRACK, c->s.pos); InvalidateRect(h, 0, FALSE); } return 0;
    case WM_LBUTTONUP: if (c) { if (c->drag) sb_senden(c, SB_THUMBPOSITION, c->s.pos); c->drag = 0; c->press = 0; if (GetCapture() == h) ReleaseCapture(); sb_senden(c, SB_ENDSCROLL, 0); InvalidateRect(h, 0, FALSE); } return 0;
    case SBM_SETPOS: if (c) { int a = c->s.pos; c->s.pos = (int)wp; if (c->s.pos < c->s.min) c->s.pos = c->s.min; if (c->s.pos > c->s.max) c->s.pos = c->s.max; if (lp) InvalidateRect(h, 0, FALSE); return a; } return 0;
    case SBM_GETPOS: return c ? c->s.pos : 0;
    case SBM_SETRANGE: case SBM_SETRANGEREDRAW: if (c) { c->s.min = (int)wp; c->s.max = (int)lp; if (c->s.pos < c->s.min) c->s.pos = c->s.min; if (c->s.pos > c->s.max) c->s.pos = c->s.max; InvalidateRect(h, 0, FALSE); } return 0;
    case SBM_GETRANGE: if (c) { if (wp) *(int*)wp = c->s.min; if (lp) *(int*)lp = c->s.max; } return 0;
    case SBM_SETSCROLLINFO: if (c && lp) { SCROLLINFO* si = (SCROLLINFO*)lp; if (si->fMask & SIF_RANGE) { c->s.min = si->nMin; c->s.max = si->nMax; } if (si->fMask & SIF_PAGE) c->s.page = (int)si->nPage; if (si->fMask & SIF_POS) c->s.pos = si->nPos; if (c->s.pos < c->s.min) c->s.pos = c->s.min; if (c->s.pos > c->s.max) c->s.pos = c->s.max; if (wp) InvalidateRect(h, 0, FALSE); return c->s.pos; } return 0;
    case SBM_GETSCROLLINFO: if (c && lp) { SCROLLINFO* si = (SCROLLINFO*)lp; if (si->fMask & SIF_RANGE) { si->nMin = c->s.min; si->nMax = c->s.max; } if (si->fMask & SIF_PAGE) si->nPage = c->s.page; if (si->fMask & SIF_POS) si->nPos = c->s.pos; if (si->fMask & SIF_TRACKPOS) si->nTrackPos = c->s.pos; return 1; } return 0;
    }
    return DefWindowProcA(h, m, wp, lp);
}

/* Bildlauf-Funktionen fuer Fenster ohne eigene Leiste: Werte merken, damit Programme sie wieder lesen koennen */
struct wsb { HWND h; struct sbi v[2]; };
static struct wsb* wsbt[128];
static struct sbi* wsb_hol(HWND h, int bar) { struct wsb* f = 0; for (int i = 0; i < 128; i++) if (wsbt[i] && wsbt[i]->h == h) f = wsbt[i];
    if (!f) for (int i = 0; i < 128; i++) if (!wsbt[i]) { f = calloc(1, sizeof *f); if (!f) return 0; f->h = h; f->v[0].max = f->v[1].max = 100; wsbt[i] = f; break; } return f ? &f->v[bar == SB_VERT] : 0; }
static int ist_sbc(HWND h, int bar) { return bar == SB_CTL; }
int WINAPI w95_SetScrollInfo(HWND h, int bar, LPCSCROLLINFO si, BOOL red) { if (ist_sbc(h, bar)) return (int)SendMessageA(h, SBM_SETSCROLLINFO, red, (LPARAM)si);
    struct sbi* s = wsb_hol(h, bar); if (!s || !si) return 0; if (si->fMask & SIF_RANGE) { s->min = si->nMin; s->max = si->nMax; } if (si->fMask & SIF_PAGE) s->page = (int)si->nPage; if (si->fMask & SIF_POS) s->pos = si->nPos; return s->pos; }
BOOL WINAPI w95_GetScrollInfo(HWND h, int bar, LPSCROLLINFO si) { if (ist_sbc(h, bar)) return (BOOL)SendMessageA(h, SBM_GETSCROLLINFO, 0, (LPARAM)si);
    struct sbi* s = wsb_hol(h, bar); if (!s || !si) return FALSE; if (si->fMask & SIF_RANGE) { si->nMin = s->min; si->nMax = s->max; } if (si->fMask & SIF_PAGE) si->nPage = s->page; if (si->fMask & (SIF_POS | SIF_TRACKPOS)) { if (si->fMask & SIF_POS) si->nPos = s->pos; if (si->fMask & SIF_TRACKPOS) si->nTrackPos = s->pos; } return TRUE; }
int WINAPI w95_SetScrollPos(HWND h, int bar, int pos, BOOL red) { if (ist_sbc(h, bar)) return (int)SendMessageA(h, SBM_SETPOS, pos, red); struct sbi* s = wsb_hol(h, bar); if (!s) return 0; int a = s->pos; s->pos = pos; return a; }
int WINAPI w95_GetScrollPos(HWND h, int bar) { if (ist_sbc(h, bar)) return (int)SendMessageA(h, SBM_GETPOS, 0, 0); struct sbi* s = wsb_hol(h, bar); return s ? s->pos : 0; }
BOOL WINAPI w95_SetScrollRange(HWND h, int bar, int a, int b, BOOL red) { if (ist_sbc(h, bar)) { SendMessageA(h, SBM_SETRANGE, a, b); return TRUE; } struct sbi* s = wsb_hol(h, bar); if (!s) return FALSE; s->min = a; s->max = b; return TRUE; }
BOOL WINAPI w95_GetScrollRange(HWND h, int bar, LPINT a, LPINT b) { if (ist_sbc(h, bar)) { SendMessageA(h, SBM_GETRANGE, (WPARAM)a, (LPARAM)b); return TRUE; } struct sbi* s = wsb_hol(h, bar); if (!s) return FALSE; *a = s->min; *b = s->max; return TRUE; }
BOOL WINAPI w95_ShowScrollBar(HWND h, int bar, BOOL on) { (void)h; (void)bar; (void)on; return TRUE; }
BOOL WINAPI w95_EnableScrollBar(HWND h, UINT bar, UINT arrows) { (void)h; (void)bar; (void)arrows; return TRUE; }

static char* dup_(const char* t) { size_t n = strlen(t) + 1; char* c = malloc(n); if (c) memcpy(c, t, n); return c; }
/* ───── Listen-Kern ───── */
struct lst { char** s; DWORD_PTR* d; char* sel; int n, cap; };
static int lst_einf(struct lst* l, int idx, const char* t, int sorted) {
    if (l->n >= l->cap) { int nc = l->cap ? l->cap * 2 : 16; char** ns = realloc(l->s, nc * sizeof *ns); DWORD_PTR* nd = realloc(l->d, nc * sizeof *nd); char* nl = realloc(l->sel, nc); if (!ns || !nd || !nl) return -1; l->s = ns; l->d = nd; l->sel = nl; l->cap = nc; }
    if (sorted) { idx = 0; while (idx < l->n && icmp(l->s[idx], t) <= 0) idx++; } if (idx < 0 || idx > l->n) idx = l->n;
    char* c = dup_(t ? t : ""); if (!c) return -1;
    memmove(l->s + idx + 1, l->s + idx, (l->n - idx) * sizeof *l->s); memmove(l->d + idx + 1, l->d + idx, (l->n - idx) * sizeof *l->d); memmove(l->sel + idx + 1, l->sel + idx, l->n - idx);
    l->s[idx] = c; l->d[idx] = 0; l->sel[idx] = 0; l->n++; return idx;
}
static void lst_weg(struct lst* l, int i) { if (i < 0 || i >= l->n) return; free(l->s[i]); memmove(l->s + i, l->s + i + 1, (l->n - i - 1) * sizeof *l->s); memmove(l->d + i, l->d + i + 1, (l->n - i - 1) * sizeof *l->d); memmove(l->sel + i, l->sel + i + 1, l->n - i - 1); l->n--; }
static void lst_leer(struct lst* l) { for (int i = 0; i < l->n; i++) free(l->s[i]); l->n = 0; }
static int lst_finde(struct lst* l, int von, const char* t, int exakt) { int n = (int)strlen(t); for (int k = 0; k < l->n; k++) { int i = (von + 1 + k) % l->n; if (exakt ? !icmp(l->s[i], t) : ieq_n(l->s[i], t, n) && (int)strlen(l->s[i]) >= n) return i; } return -1; }
static int ltext(struct lst* l, int i, char* o) { if (i < 0 || i >= l->n) return -1; int n = (int)strlen(l->s[i]); if (o) memcpy(o, l->s[i], n + 1); return n; }

/* ───── LISTBOX ───── */
struct lbc { HWND h; struct lst l; int sel, top, ih, multi, ext, notify, sort, anchor, drag, lastidx; DWORD lastzeit; int sbdrag, sbgrab; };
static struct lbc* lbt[128];
static struct lbc* lb_hol(HWND h) { for (int i = 0; i < 128; i++) if (lbt[i] && lbt[i]->h == h) return lbt[i]; return 0; }
static void lb_mass(HWND h, struct lbc* c, int* ins, int* vis, int* sb, int* w) {
    RECT rc; GetClientRect(h, &rc); DWORD ex = (DWORD)GetWindowLongPtrA(h, GWL_EXSTYLE), st = (DWORD)GetWindowLongPtrA(h, GWL_STYLE); int in = (ex & WS_EX_CLIENTEDGE) ? 2 : (st & WS_BORDER) ? 1 : 0;
    int v = (rc.bottom - 2 * in) / c->ih; if (v < 1) v = 1; *ins = in; *vis = v; *sb = c->l.n > v; *w = rc.right;
}
static void lb_sicht(HWND h, struct lbc* c) { int in, v, sb, w; lb_mass(h, c, &in, &v, &sb, &w); if (c->sel >= 0) { if (c->sel < c->top) c->top = c->sel; if (c->sel >= c->top + v) c->top = c->sel - v + 1; } int mx = c->l.n - v; if (mx < 0) mx = 0; if (c->top > mx) c->top = mx; if (c->top < 0) c->top = 0; }
static void lb_zeichnen(HWND h, HDC dc, struct lbc* c) {
    RECT rc; GetClientRect(h, &rc); int in, v, sb, w; lb_mass(h, c, &in, &v, &sb, &w); int en = IsWindowEnabled(h); fill(dc, 0, 0, rc.right, rc.bottom, en ? WHITE : FACE);
    DWORD ex = (DWORD)GetWindowLongPtrA(h, GWL_EXSTYLE), st = (DWORD)GetWindowLongPtrA(h, GWL_STYLE); if (ex & WS_EX_CLIENTEDGE) sunken(dc, 0, 0, rc.right, rc.bottom); else if (st & WS_BORDER) edge2(dc, 0, 0, rc.right, rc.bottom, BLACK, BLACK);
    int rw = w - 2 * in - (sb ? 16 : 0); IntersectClipRect(dc, in, in, in + rw, rc.bottom - in); SetBkMode(dc, OPAQUE);
    for (int r = 0; r < v + 1; r++) { int i = c->top + r; if (i >= c->l.n) break; int y = in + r * c->ih; int s = c->multi || c->ext ? c->l.sel[i] : i == c->sel;
        SetBkColor(dc, s ? NAVY : (en ? WHITE : FACE)); SetTextColor(dc, s ? WHITE : (en ? BLACK : GRAY)); RECT lr = { in, y, in + rw, y + c->ih }; ExtTextOutA(dc, in + 2, y + (c->ih - CH) / 2, ETO_OPAQUE | ETO_CLIPPED, &lr, c->l.s[i], (int)strlen(c->l.s[i]), NULL); }
    SelectClipRgn(dc, NULL);
    if (sb) { struct sbi s = { 0, c->l.n - 1, v, c->top }; sb_zeichnen(dc, w - in - 16, in, 16, rc.bottom - 2 * in, 1, &s, en, 0); }
}
static int lb_item_y(HWND h, struct lbc* c, int y) { int in, v, sb, w; lb_mass(h, c, &in, &v, &sb, &w); int i = c->top + (y - in) / c->ih; if (y < in) i = c->top - 1; return i; }
static void lb_auswahl(HWND h, struct lbc* c, int i, int ctrl, int shift) {
    if (i < 0) i = 0; if (i >= c->l.n) i = c->l.n - 1; if (i < 0) return;
    if (c->multi && !c->ext) { c->l.sel[i] = !c->l.sel[i]; c->sel = i; }
    else if (c->ext) { if (shift) { int a = c->anchor < 0 ? i : c->anchor, lo = a < i ? a : i, hi = a < i ? i : a; for (int k = 0; k < c->l.n; k++) c->l.sel[k] = k >= lo && k <= hi; } else if (ctrl) { c->l.sel[i] = !c->l.sel[i]; c->anchor = i; } else { for (int k = 0; k < c->l.n; k++) c->l.sel[k] = k == i; c->anchor = i; } c->sel = i; }
    else c->sel = i;
    lb_sicht(h, c); InvalidateRect(h, 0, FALSE);
}
static LRESULT CALLBACK lb_proc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    struct lbc* c = lb_hol(h);
    switch (m) {
    case WM_NCCREATE: return 1;
    case WM_CREATE: for (int i = 0; i < 128; i++) if (!lbt[i]) { c = calloc(1, sizeof *c); if (!c) return -1; c->h = h; c->sel = -1; c->anchor = -1; c->ih = CH; c->lastidx = -1; DWORD st = (DWORD)GetWindowLongPtrA(h, GWL_STYLE); c->multi = (st & (LBS_MULTIPLESEL | LBS_EXTENDEDSEL)) != 0; c->ext = (st & LBS_EXTENDEDSEL) != 0; c->notify = (st & LBS_NOTIFY) != 0; c->sort = (st & LBS_SORT) != 0; lbt[i] = c; return 0; } return -1;
    case WM_NCDESTROY: for (int i = 0; i < 128; i++) if (lbt[i] && lbt[i]->h == h) { lst_leer(&lbt[i]->l); free(lbt[i]->l.s); free(lbt[i]->l.d); free(lbt[i]->l.sel); free(lbt[i]); lbt[i] = 0; } return 0;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: { PAINTSTRUCT ps; HDC dc = BeginPaint(h, &ps); if (c) lb_zeichnen(h, dc, c); EndPaint(h, &ps); return 0; }
    case WM_SETFOCUS: case WM_KILLFOCUS: case WM_ENABLE: InvalidateRect(h, 0, FALSE); return 0;
    case WM_LBUTTONDOWN: if (c && IsWindowEnabled(h)) {
        SetFocus(h); int in, v, sb, w; lb_mass(h, c, &in, &v, &sb, &w); int x = (short)LOWORD(lp), y = (short)HIWORD(lp);
        if (sb && x >= w - in - 16) { struct sbi s = { 0, c->l.n - 1, v, c->top }; RECT rc; GetClientRect(h, &rc); int len = rc.bottom - 2 * in; int t = sb_teil(len, &s, y - in);
            if (t == 1) c->top--; else if (t == 5) c->top++; else if (t == 2) c->top -= v; else if (t == 4) c->top += v; else if (t == 3) { int tp, ts; sb_geo(len, &s, &tp, &ts); c->sbdrag = 1; c->sbgrab = y - in - tp; SetCapture(h); }
            lb_sicht(h, c); InvalidateRect(h, 0, FALSE); return 0; }
        int i = lb_item_y(h, c, y); if (i < 0 || i >= c->l.n) return 0; DWORD t = GetTickCount();
        lb_auswahl(h, c, i, (GetKeyState(VK_CONTROL) & 0x8000) != 0, (GetKeyState(VK_SHIFT) & 0x8000) != 0); c->drag = 1; SetCapture(h);
        if (c->notify) { notify(h, LBN_SELCHANGE); if (c->lastidx == i && t - c->lastzeit < 500) { notify(h, LBN_DBLCLK); c->lastidx = -1; } else { c->lastidx = i; c->lastzeit = t; } } } return 0;
    case WM_MOUSEMOVE: if (c && (wp & MK_LBUTTON) && GetCapture() == h) {
        int in, v, sb, w; lb_mass(h, c, &in, &v, &sb, &w);
        if (c->sbdrag) { struct sbi s = { 0, c->l.n - 1, v, c->top }; RECT rc; GetClientRect(h, &rc); c->top = sb_pos_von(rc.bottom - 2 * in, &s, (short)HIWORD(lp) - in, c->sbgrab); lb_sicht(h, c); InvalidateRect(h, 0, FALSE); }
        else if (c->drag && !c->multi) { int i = lb_item_y(h, c, (short)HIWORD(lp)); if (i >= c->l.n) i = c->l.n - 1; if (i < 0) i = 0; if (i != c->sel && c->l.n) { c->sel = i; lb_sicht(h, c); InvalidateRect(h, 0, FALSE); if (c->notify) notify(h, LBN_SELCHANGE); } } } return 0;
    case WM_LBUTTONUP: if (c) { c->drag = 0; c->sbdrag = 0; if (GetCapture() == h) ReleaseCapture(); } return 0;
    case WM_MOUSEWHEEL: if (c) { c->top -= (short)HIWORD(wp) / 120 * 3; lb_sicht(h, c); InvalidateRect(h, 0, FALSE); } return 0;
    case WM_KEYDOWN: if (c && c->l.n) { int sh = (GetKeyState(VK_SHIFT) & 0x8000) != 0, in, v, sb, w, i = c->sel < 0 ? 0 : c->sel, ch = 1; lb_mass(h, c, &in, &v, &sb, &w);
        switch (wp) { case VK_UP: i--; break; case VK_DOWN: i++; break; case VK_PRIOR: i -= v; break; case VK_NEXT: i += v; break; case VK_HOME: i = 0; break; case VK_END: i = c->l.n - 1; break; default: ch = 0; }
        if (ch) { if (i < 0) i = 0; if (i >= c->l.n) i = c->l.n - 1; if (c->multi && !c->ext) { c->sel = i; lb_sicht(h, c); InvalidateRect(h, 0, FALSE); } else { lb_auswahl(h, c, i, 0, sh); if (c->notify) notify(h, LBN_SELCHANGE); } }
        else if (wp == VK_SPACE && c->multi) { lb_auswahl(h, c, c->sel < 0 ? 0 : c->sel, !c->ext, 0); if (c->notify) notify(h, LBN_SELCHANGE); } } return 0;
    case WM_CHAR: if (c && c->l.n && wp >= 32 && wp < 127) { char t[2] = { (char)wp, 0 }; int i = lst_finde(&c->l, c->sel, t, 0); if (i >= 0) { lb_auswahl(h, c, i, 0, 0); if (c->notify) notify(h, LBN_SELCHANGE); } } return 0;
    case WM_GETDLGCODE: return 0x80 | 1;
    case LB_ADDSTRING: case LB_INSERTSTRING: if (c) { int i = lst_einf(&c->l, m == LB_ADDSTRING ? -1 : (int)wp, (const char*)lp, c->sort && m == LB_ADDSTRING); if (i < 0) return LB_ERRSPACE; if (c->sel >= i && c->sel >= 0 && m != LB_ADDSTRING) c->sel++; InvalidateRect(h, 0, FALSE); return i; } return LB_ERR;
    case LB_DELETESTRING: if (c && (int)wp >= 0 && (int)wp < c->l.n) { lst_weg(&c->l, (int)wp); if (c->sel == (int)wp) c->sel = -1; else if (c->sel > (int)wp) c->sel--; lb_sicht(h, c); InvalidateRect(h, 0, FALSE); return c->l.n; } return LB_ERR;
    case LB_RESETCONTENT: if (c) { lst_leer(&c->l); c->sel = -1; c->top = 0; InvalidateRect(h, 0, FALSE); } return 0;
    case LB_GETCOUNT: return c ? c->l.n : LB_ERR;
    case LB_GETCURSEL: return c && !c->multi ? c->sel : (c ? c->sel : LB_ERR);
    case LB_SETCURSEL: if (c) { if ((int)wp < 0 || (int)wp >= c->l.n) { c->sel = -1; if (c->multi) memset(c->l.sel, 0, c->l.n); InvalidateRect(h, 0, FALSE); return (wp == (WPARAM)-1 ? 0 : LB_ERR); } c->sel = (int)wp; if (c->multi) { memset(c->l.sel, 0, c->l.n); c->l.sel[c->sel] = 1; } lb_sicht(h, c); InvalidateRect(h, 0, FALSE); return c->sel; } return LB_ERR;
    case LB_GETTEXT: return c ? ltext(&c->l, (int)wp, (char*)lp) : LB_ERR;
    case LB_GETTEXTLEN: return c ? ltext(&c->l, (int)wp, 0) : LB_ERR;
    case LB_GETITEMDATA: return c && (int)wp >= 0 && (int)wp < c->l.n ? (LRESULT)c->l.d[wp] : LB_ERR;
    case LB_SETITEMDATA: if (c && (int)wp >= 0 && (int)wp < c->l.n) { c->l.d[wp] = (DWORD_PTR)lp; return 0; } return LB_ERR;
    case LB_GETSEL: return c && (int)wp >= 0 && (int)wp < c->l.n ? ((c->multi) ? c->l.sel[wp] : (int)wp == c->sel) : LB_ERR;
    case LB_SETSEL: if (c) { if ((int)lp == -1) memset(c->l.sel, wp ? 1 : 0, c->l.n); else if ((int)lp >= 0 && (int)lp < c->l.n) c->l.sel[lp] = wp != 0; InvalidateRect(h, 0, FALSE); return 0; } return LB_ERR;
    case LB_SELITEMRANGE: if (c) { for (int i = LOWORD(lp); i <= (int)HIWORD(lp) && i < c->l.n; i++) c->l.sel[i] = wp != 0; InvalidateRect(h, 0, FALSE); return 0; } return LB_ERR;
    case LB_GETSELCOUNT: { int n = 0; if (!c) return LB_ERR; for (int i = 0; i < c->l.n; i++) n += c->l.sel[i] != 0; return n; }
    case LB_GETSELITEMS: { int n = 0; if (!c) return LB_ERR; for (int i = 0; i < c->l.n && n < (int)wp; i++) if (c->l.sel[i]) ((int*)lp)[n++] = i; return n; }
    case LB_GETTOPINDEX: return c ? c->top : 0;
    case LB_SETTOPINDEX: if (c) { c->top = (int)wp; lb_sicht(h, c); InvalidateRect(h, 0, FALSE); } return 0;
    case LB_FINDSTRING: case LB_FINDSTRINGEXACT: return c && c->l.n ? lst_finde(&c->l, (int)wp, (const char*)lp, m == LB_FINDSTRINGEXACT) : LB_ERR;
    case LB_SELECTSTRING: { int i = c && c->l.n ? lst_finde(&c->l, (int)wp, (const char*)lp, 0) : -1; if (i >= 0) { c->sel = i; lb_sicht(h, c); InvalidateRect(h, 0, FALSE); } return i < 0 ? LB_ERR : i; }
    case LB_SETITEMHEIGHT: if (c && LOWORD(lp) > 0) { c->ih = LOWORD(lp); InvalidateRect(h, 0, FALSE); } return 0;
    case LB_GETITEMHEIGHT: return c ? c->ih : CH;
    case LB_GETITEMRECT: if (c && lp) { RECT* r = (RECT*)lp; int in, v, sb, w; lb_mass(h, c, &in, &v, &sb, &w); r->left = in; r->right = w - in; r->top = in + ((int)wp - c->top) * c->ih; r->bottom = r->top + c->ih; return 0; } return LB_ERR;
    case LB_ITEMFROMPOINT: if (c) { int i = lb_item_y(h, c, (short)HIWORD(lp)); return i >= 0 && i < c->l.n ? i : MAKELONG(i < 0 ? 0 : c->l.n - 1, 1); } return 0;
    case LB_GETCARETINDEX: return c ? c->sel : 0; case LB_SETCARETINDEX: if (c) { c->sel = (int)wp; lb_sicht(h, c); InvalidateRect(h, 0, FALSE); } return 0;
    case LB_SETHORIZONTALEXTENT: case LB_SETTABSTOPS: case LB_SETCOLUMNWIDTH: case LB_SETLOCALE: return 1;
    case LB_INITSTORAGE: return 0;
    }
    return DefWindowProcA(h, m, wp, lp);
}

/* ───── COMBOBOX ───── */
struct cbc { HWND h; struct lst l; int sel, top, kind, drop, hover, fullh, w, x, y, len; char text[256]; int tn, sort, drag; };
static struct cbc* cbt[128];
static struct cbc* cb_hol(HWND h) { for (int i = 0; i < 128; i++) if (cbt[i] && cbt[i]->h == h) return cbt[i]; return 0; }
#define CBH 24
static int cb_listh(struct cbc* c) { int h = c->l.n * CH + 4; int mx = c->fullh - CBH; if (mx < 40) mx = 8 * CH + 4; if (h > mx) h = mx; if (h < 20) h = 20; return h; }
static void cb_text_von(struct cbc* c) { if (c->sel >= 0 && c->sel < c->l.n) { strncpy(c->text, c->l.s[c->sel], 255); c->text[255] = 0; c->tn = (int)strlen(c->text); } }
static void cb_groesse(HWND h, struct cbc* c, int hoehe) { RECT r; GetWindowRect(h, &r); POINT p = { r.left, r.top }; HWND par = GetParent(h); if (par) ScreenToClient(par, &p); MoveWindow(h, p.x, p.y, r.right - r.left, hoehe, FALSE); }
static void cb_oeffnen(HWND h, struct cbc* c, int auf) {
    if (auf == c->drop) return; c->drop = auf; SetFocus(h);
    if (auf) { c->hover = c->sel; c->top = 0; int v = (cb_listh(c) - 4) / CH; if (c->sel >= v) c->top = c->sel - v + 1; cb_groesse(h, c, CBH + cb_listh(c)); notify(h, CBN_DROPDOWN); }
    else { cb_groesse(h, c, CBH); HWND p = GetParent(h); if (p) InvalidateRect(p, 0, TRUE); notify(h, CBN_CLOSEUP); }
    InvalidateRect(h, 0, FALSE);
}
static void cb_waehlen(HWND h, struct cbc* c, int i) { if (i < 0 || i >= c->l.n) return; c->sel = i; cb_text_von(c); InvalidateRect(h, 0, FALSE); }
static void cb_zeichnen(HWND h, HDC dc, struct cbc* c) {
    RECT rc; GetClientRect(h, &rc); int w = rc.right, en = IsWindowEnabled(h); DWORD ex = (DWORD)GetWindowLongPtrA(h, GWL_EXSTYLE);
    fill(dc, 0, 0, w, CBH, c->kind == 3 ? FACE : (en ? WHITE : FACE)); sunken(dc, 0, 0, w, CBH); (void)ex;
    int focus = GetFocus() == h; SetBkMode(dc, OPAQUE);
    if (c->kind == 3 && focus && !c->drop) { fill(dc, 3, 3, w - 20, CBH - 3, NAVY); SetBkColor(dc, NAVY); SetTextColor(dc, WHITE); } else { SetBkColor(dc, c->kind == 3 ? FACE : (en ? WHITE : FACE)); SetTextColor(dc, en ? BLACK : GRAY); }
    RECT tr = { 3, 3, w - 20, CBH - 3 }; ExtTextOutA(dc, 4, (CBH - CH) / 2, ETO_OPAQUE | ETO_CLIPPED, &tr, c->text, c->tn, NULL);
    if (c->kind != 3 && focus) { int cx = 4 + c->tn * 8; if (cx < w - 22) fill(dc, cx, 4, cx + 1, CBH - 4, BLACK); }
    if (c->drop) edge2(dc, w - 18, 2, w - 2, CBH - 2, GRAY, GRAY); else raised(dc, w - 18, 2, w - 2, CBH - 2); pfeil(dc, w - 18, 2, 16, CBH - 4, 1, en);
    if (c->drop) {
        int lh = rc.bottom - CBH; fill(dc, 0, CBH, w, CBH + lh, WHITE); edge2(dc, 0, CBH - 1, w, CBH + lh, BLACK, BLACK); int v = (lh - 4) / CH; int sb = c->l.n > v; int rw = w - 2 - (sb ? 16 : 0);
        IntersectClipRect(dc, 1, CBH, 1 + rw, CBH + lh - 1);
        for (int r = 0; r < v; r++) { int i = c->top + r; if (i >= c->l.n) break; int y = CBH + 2 + r * CH; int s = i == c->hover; SetBkColor(dc, s ? NAVY : WHITE); SetTextColor(dc, s ? WHITE : BLACK); RECT lr = { 1, y, 1 + rw, y + CH }; ExtTextOutA(dc, 3, y, ETO_OPAQUE | ETO_CLIPPED, &lr, c->l.s[i], (int)strlen(c->l.s[i]), NULL); }
        SelectClipRgn(dc, NULL); if (sb) { struct sbi s = { 0, c->l.n - 1, v, c->top }; sb_zeichnen(dc, w - 17, CBH, 16, lh - 1, 1, &s, 1, 0); }
    }
}
static LRESULT CALLBACK cb_proc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    struct cbc* c = cb_hol(h);
    switch (m) {
    case WM_NCCREATE: return 1;
    case WM_CREATE: for (int i = 0; i < 128; i++) if (!cbt[i]) { c = calloc(1, sizeof *c); if (!c) return -1; c->h = h; c->sel = -1; DWORD st = (DWORD)GetWindowLongPtrA(h, GWL_STYLE); c->kind = (int)(st & 3); if (c->kind == 0) c->kind = 2; c->sort = (st & CBS_SORT) != 0; RECT rc; GetClientRect(h, &rc); c->fullh = rc.bottom; cbt[i] = c; if (rc.bottom > CBH) cb_groesse(h, c, CBH); return 0; } return -1;
    case WM_NCDESTROY: for (int i = 0; i < 128; i++) if (cbt[i] && cbt[i]->h == h) { lst_leer(&cbt[i]->l); free(cbt[i]->l.s); free(cbt[i]->l.d); free(cbt[i]->l.sel); free(cbt[i]); cbt[i] = 0; } return 0;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: { PAINTSTRUCT ps; HDC dc = BeginPaint(h, &ps); if (c) cb_zeichnen(h, dc, c); EndPaint(h, &ps); return 0; }
    case WM_SETFOCUS: notify(h, CBN_SETFOCUS); InvalidateRect(h, 0, FALSE); return 0;
    case WM_KILLFOCUS: if (c && c->drop) cb_oeffnen(h, c, 0); notify(h, CBN_KILLFOCUS); InvalidateRect(h, 0, FALSE); return 0;
    case WM_ENABLE: InvalidateRect(h, 0, FALSE); return 0;
    case WM_LBUTTONDOWN: if (c && IsWindowEnabled(h)) { int x = (short)LOWORD(lp), y = (short)HIWORD(lp); RECT rc; GetClientRect(h, &rc);
        if (y < CBH) { SetFocus(h); if (c->kind == 3 || x >= rc.right - 18) cb_oeffnen(h, c, !c->drop); else if (c->drop) cb_oeffnen(h, c, 0); }
        else if (c->drop) { int lh = rc.bottom - CBH, v = (lh - 4) / CH; int sb = c->l.n > v;
            if (sb && x >= rc.right - 17) { struct sbi s = { 0, c->l.n - 1, v, c->top }; int t = sb_teil(lh - 1, &s, y - CBH); if (t == 1) c->top--; else if (t == 5) c->top++; else if (t == 2) c->top -= v; else if (t == 4) c->top += v; int mx = c->l.n - v; if (c->top > mx) c->top = mx; if (c->top < 0) c->top = 0; InvalidateRect(h, 0, FALSE); }
            else { int i = c->top + (y - CBH - 2) / CH; if (i >= 0 && i < c->l.n) { cb_waehlen(h, c, i); cb_oeffnen(h, c, 0); notify(h, CBN_SELCHANGE); notify(h, CBN_SELENDOK); } } } } return 0;
    case WM_MOUSEMOVE: if (c && c->drop) { int y = (short)HIWORD(lp); if (y >= CBH + 2) { int i = c->top + (y - CBH - 2) / CH; if (i >= c->l.n) i = -1; if (i != c->hover) { c->hover = i; InvalidateRect(h, 0, FALSE); } } } return 0;
    case WM_MOUSEWHEEL: if (c && c->drop) { c->top -= (short)HIWORD(wp) / 120 * 3; int v = (cb_listh(c) - 4) / CH, mx = c->l.n - v; if (c->top > mx) c->top = mx; if (c->top < 0) c->top = 0; InvalidateRect(h, 0, FALSE); } return 0;
    case WM_KEYDOWN: if (c) { int i = c->sel;
        if (wp == VK_F4) { cb_oeffnen(h, c, !c->drop); return 0; }
        if (c->drop) { int hv = c->hover < 0 ? 0 : c->hover; if (wp == VK_DOWN && hv < c->l.n - 1) hv++; else if (wp == VK_UP && hv > 0) hv--; else if (wp == VK_RETURN) { cb_waehlen(h, c, hv); cb_oeffnen(h, c, 0); notify(h, CBN_SELCHANGE); notify(h, CBN_SELENDOK); return 0; } else if (wp == VK_ESCAPE) { cb_oeffnen(h, c, 0); return 0; }
            c->hover = hv; int v = (cb_listh(c) - 4) / CH; if (hv < c->top) c->top = hv; if (hv >= c->top + v) c->top = hv - v + 1; InvalidateRect(h, 0, FALSE); return 0; }
        if (wp == VK_DOWN && i < c->l.n - 1) { cb_waehlen(h, c, i + 1); notify(h, CBN_SELCHANGE); } else if (wp == VK_UP && i > 0) { cb_waehlen(h, c, i - 1); notify(h, CBN_SELCHANGE); } } return 0;
    case WM_CHAR: if (c && !c->drop) {
        if (c->kind == 3) { if (wp >= 32 && wp < 127 && c->l.n) { char t[2] = { (char)wp, 0 }; int i = lst_finde(&c->l, c->sel, t, 0); if (i >= 0) { cb_waehlen(h, c, i); notify(h, CBN_SELCHANGE); } } }
        else if (wp == 8) { if (c->tn > 0) { c->text[--c->tn] = 0; c->sel = -1; InvalidateRect(h, 0, FALSE); notify(h, CBN_EDITCHANGE); } }
        else if (wp >= 32 && wp < 127 && c->tn < 254) { c->text[c->tn++] = (char)wp; c->text[c->tn] = 0; c->sel = -1; InvalidateRect(h, 0, FALSE); notify(h, CBN_EDITCHANGE); } } return 0;
    case WM_GETDLGCODE: return 0x80 | 1;
    case WM_SETTEXT: if (c) { strncpy(c->text, (const char*)lp ? (const char*)lp : "", 255); c->text[255] = 0; c->tn = (int)strlen(c->text); InvalidateRect(h, 0, FALSE); } return 1;
    case WM_GETTEXT: if (c && lp && wp) { int n = c->tn; if (n > (int)wp - 1) n = (int)wp - 1; memcpy((char*)lp, c->text, n); ((char*)lp)[n] = 0; return n; } return 0;
    case WM_GETTEXTLENGTH: return c ? c->tn : 0;
    case CB_ADDSTRING: case CB_INSERTSTRING: if (c) { int i = lst_einf(&c->l, m == CB_ADDSTRING ? -1 : (int)wp, (const char*)lp, c->sort && m == CB_ADDSTRING); if (i < 0) return CB_ERRSPACE; if (c->sel >= i && c->sel >= 0 && m != CB_ADDSTRING) c->sel++; return i; } return CB_ERR;
    case CB_DELETESTRING: if (c && (int)wp >= 0 && (int)wp < c->l.n) { lst_weg(&c->l, (int)wp); if (c->sel == (int)wp) { c->sel = -1; } else if (c->sel > (int)wp) c->sel--; InvalidateRect(h, 0, FALSE); return c->l.n; } return CB_ERR;
    case CB_RESETCONTENT: if (c) { lst_leer(&c->l); c->sel = -1; c->tn = 0; c->text[0] = 0; InvalidateRect(h, 0, FALSE); } return 0;
    case CB_GETCOUNT: return c ? c->l.n : CB_ERR;
    case CB_GETCURSEL: return c ? c->sel : CB_ERR;
    case CB_SETCURSEL: if (c) { if ((int)wp < 0 || (int)wp >= c->l.n) { c->sel = -1; if (c->kind == 3) { c->tn = 0; c->text[0] = 0; } InvalidateRect(h, 0, FALSE); return CB_ERR; } cb_waehlen(h, c, (int)wp); return (LRESULT)wp; } return CB_ERR;
    case CB_GETLBTEXT: return c ? ltext(&c->l, (int)wp, (char*)lp) : CB_ERR;
    case CB_GETLBTEXTLEN: return c ? ltext(&c->l, (int)wp, 0) : CB_ERR;
    case CB_GETITEMDATA: return c && (int)wp >= 0 && (int)wp < c->l.n ? (LRESULT)c->l.d[wp] : CB_ERR;
    case CB_SETITEMDATA: if (c && (int)wp >= 0 && (int)wp < c->l.n) { c->l.d[wp] = (DWORD_PTR)lp; return 0; } return CB_ERR;
    case CB_FINDSTRING: case CB_FINDSTRINGEXACT: return c && c->l.n ? lst_finde(&c->l, (int)wp, (const char*)lp, m == CB_FINDSTRINGEXACT) : CB_ERR;
    case CB_SELECTSTRING: { int i = c && c->l.n ? lst_finde(&c->l, (int)wp, (const char*)lp, 0) : -1; if (i >= 0) cb_waehlen(h, c, i); return i < 0 ? CB_ERR : i; }
    case CB_SHOWDROPDOWN: if (c) cb_oeffnen(h, c, wp != 0); return 1;
    case CB_GETDROPPEDSTATE: return c ? c->drop : 0;
    case CB_GETDROPPEDCONTROLRECT: if (c && lp) { GetWindowRect(h, (RECT*)lp); ((RECT*)lp)->bottom = ((RECT*)lp)->top + CBH + cb_listh(c); } return 1;
    case CB_LIMITTEXT: case CB_SETEXTENDEDUI: case CB_SETITEMHEIGHT: case CB_SETHORIZONTALEXTENT: case CB_INITSTORAGE: return 0;
    case CB_GETEDITSEL: if (wp) *(DWORD*)wp = 0; if (lp) *(DWORD*)lp = c ? c->tn : 0; return 0;
    case CB_SETEDITSEL: return 1;
    case CB_GETITEMHEIGHT: return CH;
    case CB_GETTOPINDEX: return c ? c->top : 0; case CB_SETTOPINDEX: if (c) c->top = (int)wp; return 0;
    }
    return DefWindowProcA(h, m, wp, lp);
}

WNDPROC w95k_klasse3(const char* name);
WNDPROC w95k_klasse2(const char* name) {
    if (ieq_n(name, "SCROLLBAR", 10) && !name[9]) return sb_proc; if (ieq_n(name, "LISTBOX", 8) && !name[7]) return lb_proc; if (ieq_n(name, "COMBOBOX", 9) && !name[8]) return cb_proc; return w95k_klasse3(name);
}
