/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* w95crt.dll, Listen- und Baumansicht (SysListView32, SysTreeView32, SysHeader32) im Win95-Aussehen.
 * Alle Texte als UTF-16; A-Nachrichten werden umgewandelt. Eigene Bildlaufleisten. */
#include <windows.h>
#include <commctrl.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <wchar.h>

#undef ImageList_Draw
#undef ImageList_GetIconSize
BOOL WINAPI w95_ImageList_Draw(HIMAGELIST, int, HDC, int, int, UINT);
BOOL WINAPI w95_ImageList_GetIconSize(HIMAGELIST, int*, int*);
#define ImageList_Draw w95_ImageList_Draw
#define ImageList_GetIconSize w95_ImageList_GetIconSize

static HDC pdc;
#define BEGINP(h, ps) (pdc ? pdc : BeginPaint(h, ps))
#define ENDP(h, ps) do { if (!pdc) EndPaint(h, ps); } while (0)
#define DRUCKEN(self) if (m == WM_PRINTCLIENT || m == 0x317) { HDC o_ = pdc; pdc = (HDC)wp; LRESULT r_ = self(h, WM_PAINT, 0, 0); pdc = o_; return r_; }
#define FACE RGB(192,192,192)
#define GRAY RGB(128,128,128)
#define WHITE RGB(255,255,255)
#define BLACK RGB(0,0,0)
#define NAVY RGB(0,0,128)
#define MAXC 128

static void fl(HDC dc, int l, int t, int r, int b, COLORREF c) { if (r <= l || b <= t) return; RECT rc = { l, t, r, b }; SetBkColor(dc, c); ExtTextOutA(dc, 0, 0, ETO_OPAQUE, &rc, "", 0, NULL); }
static void kante(HDC dc, int l, int t, int r, int b, COLORREF a, COLORREF c) { fl(dc, l, t, r - 1, t + 1, a); fl(dc, l, t, l + 1, b - 1, a); fl(dc, l, b - 1, r, b, c); fl(dc, r - 1, t, r, b, c); }
static void erhaben(HDC dc, int l, int t, int r, int b) { kante(dc, l, t, r, b, WHITE, BLACK); kante(dc, l + 1, t + 1, r - 1, b - 1, FACE, GRAY); }
static void versenkt(HDC dc, int l, int t, int r, int b) { kante(dc, l, t, r, b, GRAY, WHITE); kante(dc, l + 1, t + 1, r - 1, b - 1, BLACK, FACE); }
static wchar_t wlow(wchar_t c) { return (c >= L'A' && c <= L'Z') ? (wchar_t)(c + 32) : c; }
static int wicmp(const wchar_t* a, const wchar_t* b, size_t n) { for (; n && (*a || *b); a++, b++, n--) { wchar_t x = wlow(*a), y = wlow(*b); if (x != y) return x < y ? -1 : 1; } return 0; }
static int cbreite(HDC dc) { SIZE s; if (GetTextExtentPoint32W(dc, L"M", 1, &s) && s.cx > 0) return s.cx; return 8; }
static void txt(HDC dc, int x, int y, const wchar_t* s, int maxw, COLORREF fg) {
    if (!s || maxw <= 0) return; int n = (int)wcslen(s), fit = maxw / cbreite(dc); if (fit <= 0) return; if (n > fit) n = fit; SetBkMode(dc, TRANSPARENT); SetTextColor(dc, fg); TextOutW(dc, x, y, s, n);
}
static wchar_t* wdup(const void* p, int wide) {
    if (!p) return calloc(1, 2); if (wide) { size_t n = wcslen((const wchar_t*)p) + 1; wchar_t* w = malloc(n * 2); memcpy(w, p, n * 2); return w; }
    int n = MultiByteToWideChar(CP_ACP, 0, (const char*)p, -1, 0, 0); wchar_t* w = malloc((size_t)(n > 0 ? n : 1) * 2); if (n > 0) MultiByteToWideChar(CP_ACP, 0, (const char*)p, -1, w, n); else w[0] = 0; return w;
}
static void ausgeben(const wchar_t* w, int wide, void* o, int max) { if (!o || max <= 0) return; if (!w) w = L""; if (wide) { wcsncpy((wchar_t*)o, w, (size_t)max - 1); ((wchar_t*)o)[max - 1] = 0; } else { WideCharToMultiByte(CP_ACP, 0, w, -1, (char*)o, max, 0, 0); ((char*)o)[max - 1] = 0; } }
static LRESULT melden(HWND h, int code, void* nm) {
    HWND p = GetParent(h); if (!p) return 0; NMHDR* n = (NMHDR*)nm; n->hwndFrom = h; n->idFrom = (UINT_PTR)GetWindowLongPtrA(h, GWLP_ID); n->code = code; return SendMessageA(p, WM_NOTIFY, n->idFrom, (LPARAM)nm);
}

#ifndef LVN_BEGINLABELEDITW
#define LVN_BEGINLABELEDITW (-175)
#endif
#ifndef LVN_ENDLABELEDITW
#define LVN_ENDLABELEDITW (-176)
#endif
#ifndef TVN_BEGINLABELEDITW
#define TVN_BEGINLABELEDITW (-459)
#endif
#ifndef TVN_ENDLABELEDITW
#define TVN_ENDLABELEDITW (-460)
#endif
#ifndef TVN_BEGINDRAGW
#define TVN_BEGINDRAGW (-456)
#endif
#ifndef TVN_BEGINRDRAGW
#define TVN_BEGINRDRAGW (-457)
#endif

/* ───── Beschriftung bearbeiten (gemeinsam): ein Eingabefeld ueber dem Eintrag ───── */
static HWND g_edit, g_eown; static WNDPROC g_old; static int g_eitem, g_etree;
static void edit_ende(int ok) {
    HWND e = g_edit; if (!e) return; g_edit = 0; HWND o = g_eown; int item = g_eitem, tree = g_etree; wchar_t buf[260]; buf[0] = 0; GetWindowTextW(e, buf, 260);
    SetWindowLongPtrW(e, GWLP_WNDPROC, (LONG_PTR)g_old); DestroyWindow(e);
    if (tree) { NMTVDISPINFOW di; memset(&di, 0, sizeof di); di.item.mask = TVIF_TEXT | TVIF_HANDLE; di.item.hItem = (HTREEITEM)(uintptr_t)(item + 1); di.item.pszText = ok ? buf : 0; di.item.cchTextMax = 260;
        if (melden(o, TVN_ENDLABELEDITW, &di) && ok) { TVITEMW t; memset(&t, 0, sizeof t); t.mask = TVIF_TEXT; t.hItem = di.item.hItem; t.pszText = buf; SendMessageW(o, TVM_SETITEMW, 0, (LPARAM)&t); } }
    else { NMLVDISPINFOW di; memset(&di, 0, sizeof di); di.item.mask = LVIF_TEXT; di.item.iItem = item; di.item.pszText = ok ? buf : 0; di.item.cchTextMax = 260;
        if (melden(o, LVN_ENDLABELEDITW, &di) && ok) { LVITEMW t; memset(&t, 0, sizeof t); t.iSubItem = 0; t.pszText = buf; SendMessageW(o, LVM_SETITEMTEXTW, (WPARAM)item, (LPARAM)&t); } }
    InvalidateRect(o, 0, FALSE); SetFocus(o);
}
static LRESULT CALLBACK edit_proc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    if (m == WM_GETDLGCODE) return DLGC_WANTALLKEYS | DLGC_WANTCHARS;
    if ((m == WM_KEYDOWN || m == WM_CHAR) && (wp == VK_RETURN || wp == VK_ESCAPE)) { if (m == WM_KEYDOWN) edit_ende(wp == VK_RETURN); return 0; }
    if (m == WM_KILLFOCUS) { LRESULT r = CallWindowProcW(g_old, h, m, wp, lp); if (g_edit == h) edit_ende(1); return r; }
    return CallWindowProcW(g_old, h, m, wp, lp);
}
static HWND edit_start(HWND h, int item, int tree, int x, int y, int w, int hh, const wchar_t* text) {
    if (g_edit) edit_ende(1);
    if (tree) { NMTVDISPINFOW di; memset(&di, 0, sizeof di); di.item.mask = TVIF_HANDLE; di.item.hItem = (HTREEITEM)(uintptr_t)(item + 1); if (melden(h, TVN_BEGINLABELEDITW, &di)) return 0; }
    else { NMLVDISPINFOW di; memset(&di, 0, sizeof di); di.item.mask = LVIF_TEXT; di.item.iItem = item; if (melden(h, LVN_BEGINLABELEDITW, &di)) return 0; }
    if (w < 60) w = 60;
    HWND e = CreateWindowExW(0, L"EDIT", text, WS_CHILD | WS_VISIBLE | WS_BORDER | ES_AUTOHSCROLL, x, y, w, hh, h, (HMENU)1, GetModuleHandleW(0), 0); if (!e) return 0;
    g_edit = e; g_eown = h; g_eitem = item; g_etree = tree; g_old = (WNDPROC)SetWindowLongPtrW(e, GWLP_WNDPROC, (LONG_PTR)edit_proc); SetFocus(e); SendMessageW(e, EM_SETSEL, 0, -1); return e;
}

/* Zustand je Fenster */
struct cc { HWND h; void* d; };
static struct cc cct[MAXC];
static struct cc* cc_hol(HWND h) { for (int i = 0; i < MAXC; i++) if (cct[i].h == h) return &cct[i]; return 0; }
static struct cc* cc_neu(HWND h, size_t sz) { for (int i = 0; i < MAXC; i++) if (!cct[i].h) { cct[i].h = h; cct[i].d = calloc(1, sz); return &cct[i]; } return 0; }
static void cc_weg(HWND h) { struct cc* c = cc_hol(h); if (c) { free(c->d); c->d = 0; c->h = 0; } }

/* ───── Bildlaufleisten (selbst gezeichnet) ───── */
#define SBW 16
struct scr { int ox, oy; int cw, ch; int vw, vh; int vsb, hsb; int drag; int dragoff; };   /* Inhaltsgroesse cw/ch, sichtbarer Bereich vw/vh (ohne Leisten) */
static void scr_anpassen(struct scr* s, int cw, int ch, int aw, int ah) {
    s->cw = cw; s->ch = ch; s->vsb = ch > ah; s->hsb = cw > aw - (s->vsb ? SBW : 0); if (s->hsb && ch > ah - SBW) s->vsb = 1;
    s->vw = aw - (s->vsb ? SBW : 0); s->vh = ah - (s->hsb ? SBW : 0); if (s->vw < 1) s->vw = 1; if (s->vh < 1) s->vh = 1;
    int mx = cw - s->vw, my = ch - s->vh; if (mx < 0) mx = 0; if (my < 0) my = 0; if (s->ox > mx) s->ox = mx; if (s->oy > my) s->oy = my; if (s->ox < 0) s->ox = 0; if (s->oy < 0) s->oy = 0;
}
static void pfeil(HDC dc, int x, int y, int r) {   /* r: 0 hoch 1 runter 2 links 3 rechts */
    for (int k = 0; k < 4; k++) { switch (r) { case 0: fl(dc, x - k, y + k, x + k + 1, y + k + 1, BLACK); break; case 1: fl(dc, x - k, y - k, x + k + 1, y - k + 1, BLACK); break;
        case 2: fl(dc, x + k, y - k, x + k + 1, y + k + 1, BLACK); break; default: fl(dc, x - k, y - k, x - k + 1, y + k + 1, BLACK); } }
}
static void knopf(HDC dc, int l, int t, int r, int b) { fl(dc, l, t, r, b, FACE); erhaben(dc, l, t, r, b); }
/* Lage des Daumens: Rueckgabe Start und Laenge im Spurbereich */
static void daumen(int track, int vis, int total, int pos, int* st, int* len) { int l = total > 0 ? (int)((long long)track * vis / total) : track; if (l < 8) l = 8; if (l > track) l = track; int mx = total - vis; *len = l; *st = mx > 0 ? (int)((long long)(track - l) * pos / mx) : 0; }
static void scr_zeichnen(HDC dc, struct scr* s, int ax, int ay, int aw, int ah) {
    if (s->vsb) { int x = ax + aw - SBW, h = ah - (s->hsb ? SBW : 0); fl(dc, x, ay, x + SBW, ay + h, RGB(224, 224, 224)); knopf(dc, x, ay, x + SBW, ay + SBW); pfeil(dc, x + 8, ay + 6, 0);
        knopf(dc, x, ay + h - SBW, x + SBW, ay + h); pfeil(dc, x + 8, ay + h - 10, 1); int tr = h - 2 * SBW, st, len; if (tr > 0) { daumen(tr, s->vh, s->ch, s->oy, &st, &len); knopf(dc, x, ay + SBW + st, x + SBW, ay + SBW + st + len); } }
    if (s->hsb) { int y = ay + ah - SBW, w = aw - (s->vsb ? SBW : 0); fl(dc, ax, y, ax + w, y + SBW, RGB(224, 224, 224)); knopf(dc, ax, y, ax + SBW, y + SBW); pfeil(dc, ax + 6, y + 8, 2);
        knopf(dc, ax + w - SBW, y, ax + w, y + SBW); pfeil(dc, ax + w - 10, y + 8, 3); int tr = w - 2 * SBW, st, len; if (tr > 0) { daumen(tr, s->vw, s->cw, s->ox, &st, &len); knopf(dc, ax + SBW + st, y, ax + SBW + st + len, y + SBW); }
        if (s->vsb) fl(dc, ax + aw - SBW, y, ax + aw, y + SBW, FACE); }
}
/* Klick/Ziehen: Rueckgabe 1 wenn die Leiste getroffen wurde. y/x relativ zum Bereich (ax,ay,aw,ah). zeile = Schrittweite */
static int scr_maus(struct scr* s, int ax, int ay, int aw, int ah, int mx, int my, int down, int zeile) {
    int h = ah - (s->hsb ? SBW : 0), w = aw - (s->vsb ? SBW : 0);
    if (s->drag) { if (!down) { s->drag = 0; return 1; }
        if (s->drag == 1) { int tr = h - 2 * SBW, st, len; daumen(tr, s->vh, s->ch, s->oy, &st, &len); int rest = tr - len, mxo = s->ch - s->vh; if (rest > 0 && mxo > 0) { int np = my - ay - SBW - s->dragoff; if (np < 0) np = 0; if (np > rest) np = rest; s->oy = (int)((long long)np * mxo / rest); } }
        else { int tr = w - 2 * SBW, st, len; daumen(tr, s->vw, s->cw, s->ox, &st, &len); int rest = tr - len, mxo = s->cw - s->vw; if (rest > 0 && mxo > 0) { int np = mx - ax - SBW - s->dragoff; if (np < 0) np = 0; if (np > rest) np = rest; s->ox = (int)((long long)np * mxo / rest); } }
        return 1; }
    if (!down) return 0;
    if (s->vsb && mx >= ax + aw - SBW && my >= ay && my < ay + h) {
        int rel = my - ay; if (rel < SBW) s->oy -= zeile; else if (rel >= h - SBW) s->oy += zeile; else { int tr = h - 2 * SBW, st, len; daumen(tr, s->vh, s->ch, s->oy, &st, &len); int p = rel - SBW;
            if (p < st) s->oy -= s->vh; else if (p >= st + len) s->oy += s->vh; else { s->drag = 1; s->dragoff = p - st; } }
        return 1; }
    if (s->hsb && my >= ay + ah - SBW && mx >= ax && mx < ax + w) {
        int rel = mx - ax; if (rel < SBW) s->ox -= zeile; else if (rel >= w - SBW) s->ox += zeile; else { int tr = w - 2 * SBW, st, len; daumen(tr, s->vw, s->cw, s->ox, &st, &len); int p = rel - SBW;
            if (p < st) s->ox -= s->vw; else if (p >= st + len) s->ox += s->vw; else { s->drag = 2; s->dragoff = p - st; } }
        return 1; }
    return 0;
}

/* ═════════════════ Listenansicht ═════════════════ */
#define LVSUB 16
#define LVCOLS 32
struct lvi { wchar_t* t[LVSUB]; int bild; int indent; LPARAM lp; int grp; };
struct lvgrp { int id; wchar_t* t; UINT state; };
#define LVGH 22
struct lvcol { wchar_t* t; int w, fmt, bild; };
struct lvc {
    struct lvi* it; uint8_t* st; int n, cap; struct lvcol col[LVCOLS]; int ncol; DWORD stil, ex; HIMAGELIST il[3]; struct scr s; int fokus, anker, zeigen; COLORREF bk, tx, tbk;
    int hot_col, col_drag, col_drag_x0, col_w0, view; int sortcol;
    struct lvgrp grp[64]; int ngrp, gview; int* gy; int gcap; int gh[64]; int pend, dit, dax, day, dsent, drb;
};
#define LV_RH 18
static int lv_hdr(struct lvc* l) { return ((l->stil & LVS_TYPEMASK) == LVS_REPORT && !(l->stil & LVS_NOCOLUMNHEADER)) ? 18 : 0; }
static int lv_ansicht(struct lvc* l) { return l->view >= 0 ? l->view : (int)(l->stil & LVS_TYPEMASK); }
static int lv_spalten_breite(struct lvc* l) { int w = 0; for (int i = 0; i < l->ncol; i++) w += l->col[i].w; return w; }
static int lv_platz(struct lvc* l, int need) {
    if (need <= l->cap) return 1; int nc = l->cap ? l->cap : 16; while (nc < need) nc *= 2;
    struct lvi* ni = realloc(l->it, (size_t)nc * sizeof *ni); if (!ni) return 0; memset(ni + l->cap, 0, (size_t)(nc - l->cap) * sizeof *ni); l->it = ni;
    int* ng = realloc(l->gy, (size_t)nc * sizeof(int)); if (!ng) return 0; l->gy = ng; uint8_t* ns = realloc(l->st, (size_t)nc); if (!ns) return 0; memset(ns + l->cap, 0, (size_t)(nc - l->cap)); l->st = ns; l->cap = nc; return 1;
}
static void lv_item_frei(struct lvi* x) { for (int k = 0; k < LVSUB; k++) { if (x->t[k] && x->t[k] != (wchar_t*)-1) free(x->t[k]); x->t[k] = 0; } }
#define OWNER(l) (((l)->stil & LVS_OWNERDATA) != 0)
/* Text/Bild einer Zelle, ggf. ueber Rueckruf */
static const wchar_t* lv_text(HWND h, struct lvc* l, int i, int sub, wchar_t* buf, int* bild) {
    int cb = OWNER(l) || (!OWNER(l) && l->it[i].t[sub < LVSUB ? sub : 0] == (wchar_t*)-1);
    if (bild) *bild = OWNER(l) ? -1 : l->it[i].bild;
    if (!cb) { const wchar_t* t = sub < LVSUB ? l->it[i].t[sub] : 0; return t ? t : L""; }
    NMLVDISPINFOW di; memset(&di, 0, sizeof di); di.item.mask = LVIF_TEXT | (sub == 0 ? LVIF_IMAGE : 0); di.item.iItem = i; di.item.iSubItem = sub; di.item.pszText = buf; di.item.cchTextMax = 256; buf[0] = 0;
    if (!OWNER(l)) di.item.lParam = l->it[i].lp;
    melden(h, LVN_GETDISPINFOW, &di); if (bild && sub == 0 && (di.item.mask & LVIF_IMAGE)) *bild = di.item.iImage; return di.item.pszText ? di.item.pszText : L"";
}
static int lv_gruppiert(struct lvc* l) { return l->gview && l->ngrp > 0 && lv_ansicht(l) == LVS_REPORT && !OWNER(l); }
static int lv_gruppen_layout(struct lvc* l) {   /* setzt gy[] und gh[]; Rueckgabe: Inhaltshoehe */
    int y = 0; for (int i = 0; i < l->n; i++) l->gy[i] = -1;
    for (int g = 0; g < l->ngrp && g < 64; g++) { l->gh[g] = y; y += LVGH; if (l->grp[g].state & LVGS_COLLAPSED) continue; for (int i = 0; i < l->n; i++) if (l->it[i].grp == l->grp[g].id) { l->gy[i] = y; y += LV_RH; } }
    return y;
}
static void lv_zelle(struct lvc* l, int i, int* x, int* y, int* w, int* hh, int cw, int ah) {   /* Inhaltskoordinaten */
    int v = lv_ansicht(l);
    if (lv_gruppiert(l)) { *x = 0; *w = lv_spalten_breite(l); if (l->gy[i] < 0) { *y = -100000; *hh = 0; } else { *y = l->gy[i]; *hh = LV_RH; } return; }
    if (v == LVS_REPORT) { *x = 0; *y = i * LV_RH; *w = lv_spalten_breite(l); *hh = LV_RH; return; }
    if (v == LVS_ICON) { int zw = 80, zh = 64, per = cw / zw; if (per < 1) per = 1; *x = (i % per) * zw; *y = (i / per) * zh; *w = zw; *hh = zh; return; }
    if (v == LVS_SMALLICON) { int zw = 140, per = cw / zw; if (per < 1) per = 1; *x = (i % per) * zw; *y = (i / per) * LV_RH; *w = zw; *hh = LV_RH; return; }
    { int rows = ah / LV_RH; if (rows < 1) rows = 1; *x = (i / rows) * 150; *y = (i % rows) * LV_RH; *w = 150; *hh = LV_RH; }   /* LVS_LIST */
}
static void lv_gross(HWND h, struct lvc* l, RECT* cr, int* aw, int* ah) { GetClientRect(h, cr); *aw = cr->right; *ah = cr->bottom - lv_hdr(l); }
static void lv_inhalt(HWND h, struct lvc* l) {
    RECT cr; int aw, ah; lv_gross(h, l, &cr, &aw, &ah); int v = lv_ansicht(l), cw = 0, ch = 0;
    if (v == LVS_REPORT) { cw = lv_spalten_breite(l); ch = lv_gruppiert(l) ? lv_gruppen_layout(l) : l->n * LV_RH; }
    else if (v == LVS_LIST) { int rows = ah / LV_RH; if (rows < 1) rows = 1; cw = ((l->n + rows - 1) / rows) * 150; ch = 0; }
    else { int zw = v == LVS_ICON ? 80 : 140, zh = v == LVS_ICON ? 64 : LV_RH, per = aw / zw; if (per < 1) per = 1; cw = 0; ch = ((l->n + per - 1) / per) * zh; }
    scr_anpassen(&l->s, cw, ch, aw, ah);
}
static void lv_sichtbar(HWND h, struct lvc* l, int i) {
    if (i < 0 || i >= l->n) return; RECT cr; int aw, ah; lv_gross(h, l, &cr, &aw, &ah); lv_inhalt(h, l); int x, y, w, hh; lv_zelle(l, i, &x, &y, &w, &hh, l->s.vw, l->s.vh);
    if (y < l->s.oy) l->s.oy = y; else if (y + hh > l->s.oy + l->s.vh) l->s.oy = y + hh - l->s.vh; if (lv_ansicht(l) == LVS_LIST) { if (x < l->s.ox) l->s.ox = x; else if (x + w > l->s.ox + l->s.vw) l->s.ox = x + w - l->s.vw; }
    lv_inhalt(h, l);
}
static int lv_treffer(HWND h, struct lvc* l, int mx, int my, int* sub) {
    RECT cr; int aw, ah; lv_gross(h, l, &cr, &aw, &ah); int hd = lv_hdr(l); if (sub) *sub = 0; if (my < hd || mx >= l->s.vw || my >= hd + l->s.vh) return -1;
    lv_inhalt(h, l); int cx = mx + l->s.ox, cy = my - hd + l->s.oy; int v = lv_ansicht(l);
    for (int i = 0; i < l->n; i++) { int x, y, w, hh; lv_zelle(l, i, &x, &y, &w, &hh, l->s.vw, l->s.vh); if (cx < x || cx >= x + w || cy < y || cy >= y + hh) continue;
        if (v == LVS_REPORT && sub) { int a = 0; for (int k = 0; k < l->ncol; k++) { if (cx < a + l->col[k].w) { *sub = k; break; } a += l->col[k].w; } }
        return i; }
    return -1;
}
static void lv_zustand_melden(HWND h, int i, int alt, int neu) { NMLISTVIEW n; memset(&n, 0, sizeof n); n.iItem = i; n.uOldState = (UINT)alt; n.uNewState = (UINT)neu; n.uChanged = LVIF_STATE; melden(h, LVN_ITEMCHANGED, &n); }
static void lv_setzen(HWND h, struct lvc* l, int i, uint8_t neu) {   /* Auswahl-/Fokusbits (1 = Fokus, 2 = gewaehlt) eines Eintrags aendern */
    if (i < 0 || i >= l->n) return; uint8_t alt = l->st[i]; if (alt == neu) return; l->st[i] = neu; lv_zustand_melden(h, i, alt, neu);
}
static void lv_nur(HWND h, struct lvc* l, int i) { for (int k = 0; k < l->n; k++) { uint8_t s = l->st[k]; uint8_t ns = (uint8_t)(k == i ? 3 : 0); if (s != ns) lv_setzen(h, l, k, ns); } l->fokus = i; l->anker = i; }
static void lv_ctrlklick(HWND h, struct lvc* l, int i) { lv_setzen(h, l, i, (uint8_t)(l->st[i] ^ 2)); l->fokus = i; l->anker = i; }
static void lv_bereich(HWND h, struct lvc* l, int i) { int a = l->anker < 0 ? i : l->anker, lo = a < i ? a : i, hi = a < i ? i : a; for (int k = 0; k < l->n; k++) { uint8_t ns = (uint8_t)((k >= lo && k <= hi) ? 2 : 0); if (k == i) ns |= 1; if (l->st[k] != ns) lv_setzen(h, l, k, ns); } l->fokus = i; }
static COLORREF lv_farbe(COLORREF c, COLORREF std) { return c == CLR_NONE || c == 0xFFFFFFFF ? std : c; }
static LRESULT CALLBACK lv_proc(HWND h, UINT m, WPARAM wp, LPARAM lp);
static void lv_zeichnen(HWND h, struct lvc* l, HDC dc) {
    RECT cr; int aw, ah; lv_gross(h, l, &cr, &aw, &ah); lv_inhalt(h, l); int hd = lv_hdr(l), v = lv_ansicht(l); int fokus = GetFocus() == h;
    COLORREF bk = lv_farbe(l->bk, WHITE), tx = lv_farbe(l->tx, BLACK); fl(dc, 0, hd, l->s.vw, hd + l->s.vh, bk);
    int ia = 0, ib = 0; if (l->il[0]) ImageList_GetIconSize(l->il[0], &ia, &ib); int sz = 0; if (l->il[1]) { int a2, b2; ImageList_GetIconSize(l->il[1], &a2, &b2); sz = a2; }
    for (int i = 0; i < l->n; i++) {
        int x, y, w, hh; lv_zelle(l, i, &x, &y, &w, &hh, l->s.vw, l->s.vh); int sx = x - l->s.ox, sy = y - l->s.oy + hd; if (sy + hh <= hd || sy >= hd + l->s.vh || sx + w <= 0 || sx >= l->s.vw) continue;
        int sel = (l->st[i] & 2) != 0, foc = (l->st[i] & 1) != 0; wchar_t buf[260]; int bild; const wchar_t* t = lv_text(h, l, i, 0, buf, &bild);
        COLORREF sbk = fokus ? NAVY : RGB(192, 192, 192), stx = fokus ? WHITE : BLACK; COLORREF fg = sel ? stx : tx;
        int tw = 0; if (v == LVS_REPORT) {
            int ax = sx; for (int k = 0; k < l->ncol; k++) { int cw = l->col[k].w; int sub_x = ax + 3; int zb; wchar_t sb[260]; const wchar_t* ct = k == 0 ? t : lv_text(h, l, i, k, sb, 0);
                if (k == 0 && sel) { int e = ((l->ex & 0x20) ? l->s.vw : ax + cw); if (!(l->ex & 0x20)) { int tl = (int)wcslen(t) * cbreite(dc) + (l->il[1] && bild >= 0 ? sz + 4 : 2) + 2; if (ax + tl < e) e = ax + tl; } fl(dc, ax, sy, e, sy + hh, sbk); }
                if (k == 0 && l->il[1] && bild >= 0) { ImageList_Draw(l->il[1], bild, dc, sub_x, sy + (hh - ib) / 2 + 0, 0); sub_x += sz + 4; }
                zb = ax + cw - sub_x; if (k == 0 && (l->ex & 4)) { int bx = sub_x - 1; kante(dc, bx, sy + 2, bx + 13, sy + 15, GRAY, WHITE); fl(dc, bx + 1, sy + 3, bx + 12, sy + 14, WHITE); sub_x += 16; zb -= 16; }
                if ((l->ex & 0x20) && sel && k > 0) fl(dc, ax, sy, ax + cw, sy + hh, sbk);
                if (zb > 0) txt(dc, sub_x, sy + 1, ct, zb - 2, fg); if (l->ex & 1) { fl(dc, ax + cw - 1, sy, ax + cw, sy + hh, FACE); } ax += cw; (void)tw; }
            if (l->ex & 1) fl(dc, 0, sy + hh - 1, l->s.vw, sy + hh, FACE);
        } else if (v == LVS_ICON) {
            if (l->il[0] && bild >= 0) ImageList_Draw(l->il[0], bild, dc, sx + (w - ia) / 2, sy + 4, 0); int tl = (int)wcslen(t) * cbreite(dc); int tx0 = sx + (w - tl) / 2; if (tx0 < sx) tx0 = sx;
            if (sel) fl(dc, tx0 - 1, sy + 40, tx0 + tl + 1, sy + 56, sbk); txt(dc, tx0, sy + 40, t, w, fg);
        } else {
            int off = 2; if (l->il[1] && bild >= 0) { ImageList_Draw(l->il[1], bild, dc, sx + 2, sy + (hh - ib) / 2, 0); off += sz + 4; }
            if (sel) { int tl = (int)wcslen(t) * cbreite(dc) + 2; fl(dc, sx + off - 1, sy, sx + off + tl, sy + hh, sbk); } txt(dc, sx + off, sy + 1, t, w - off, fg);
        }
        if (foc && fokus && !sel) kante(dc, sx, sy, v == LVS_REPORT ? (l->ex & 0x20 ? l->s.vw : lv_spalten_breite(l) - l->s.ox) : sx + w, sy + hh, BLACK, BLACK);
    }
    if (lv_gruppiert(l)) for (int g = 0; g < l->ngrp && g < 64; g++) { int sy = l->gh[g] - l->s.oy + hd; if (sy + LVGH <= hd || sy >= hd + l->s.vh) continue;
        fl(dc, 0, sy, l->s.vw, sy + LVGH, bk); fl(dc, 0, sy + LVGH - 3, l->s.vw, sy + LVGH - 2, NAVY); wchar_t gb[80]; swprintf(gb, 80, L"%ls%ls", (l->grp[g].state & LVGS_COLLAPSED) ? L"+ " : (l->grp[g].state & LVGS_COLLAPSIBLE) ? L"- " : L"", l->grp[g].t ? l->grp[g].t : L"");
        txt(dc, 4 - l->s.ox, sy + 3, gb, l->s.vw, NAVY); }
    if (hd) { int ax = -l->s.ox; for (int k = 0; k < l->ncol; k++) { int cw = l->col[k].w; int a = ax < 0 ? 0 : ax; int e = ax + cw; if (e > aw) e = aw; if (e > a) { knopf(dc, ax, 0, ax + cw, hd); wchar_t* t = l->col[k].t; int tx0 = ax + 6; if (l->col[k].fmt == LVCFMT_RIGHT && t) tx0 = ax + cw - 6 - (int)wcslen(t) * cbreite(dc); else if (l->col[k].fmt == LVCFMT_CENTER && t) tx0 = ax + (cw - (int)wcslen(t) * cbreite(dc)) / 2;
                int bw0 = 0; if (l->il[1] && l->col[k].bild >= 0 && (l->col[k].fmt & LVCFMT_COL_HAS_IMAGES)) bw0 = 0; (void)bw0; txt(dc, tx0, 1, t, cw - 8, BLACK); } ax += cw; }
        if (ax < aw) knopf(dc, ax, 0, aw, hd); }
    scr_zeichnen(dc, &l->s, 0, hd, aw, ah);
}
static void lv_ende_loeschen(HWND h, struct lvc* l) { (void)h; for (int i = 0; i < l->n; i++) if (!OWNER(l)) lv_item_frei(&l->it[i]); l->n = 0; l->fokus = l->anker = -1; l->s.ox = l->s.oy = 0; }
static int lv_eintrag(struct lvc* l, int i, const LVITEMW* x, int wide) {
    if (!OWNER(l)) { if (i < 0 || i > l->n) i = l->n; if (!lv_platz(l, l->n + 1)) return -1; memmove(&l->it[i + 1], &l->it[i], (size_t)(l->n - i) * sizeof l->it[0]); memmove(&l->st[i + 1], &l->st[i], (size_t)(l->n - i)); memset(&l->it[i], 0, sizeof l->it[0]); l->st[i] = 0; l->n++; l->it[i].bild = -1; }
    if (x->mask & LVIF_TEXT) { if (x->pszText == LPSTR_TEXTCALLBACKW) l->it[i].t[0] = (wchar_t*)-1; else l->it[i].t[0] = wdup(x->pszText, wide); }
    if (x->mask & LVIF_IMAGE) l->it[i].bild = x->iImage; if (x->mask & LVIF_PARAM) l->it[i].lp = x->lParam; if (x->mask & LVIF_INDENT) l->it[i].indent = x->iIndent;
    if (x->mask & LVIF_GROUPID) l->it[i].grp = x->iGroupId;
    if (x->mask & LVIF_STATE) l->st[i] = (uint8_t)(((x->state & x->stateMask & LVIS_SELECTED) ? 2 : 0) | ((x->state & x->stateMask & LVIS_FOCUSED) ? 1 : 0)); return i;
}
/* LVITEMA hat die gleiche Lage wie LVITEMW ausser dem Textzeiger; wide==0: Text wird als ANSI gelesen/geschrieben */
static LRESULT lv_item_holen(struct lvc* l, HWND h, LVITEMW* x, int wide) {
    int i = x->iItem; if (i < 0 || i >= l->n) return FALSE; wchar_t buf[260]; int bild;
    if (x->mask & LVIF_TEXT) { const wchar_t* t = lv_text(h, l, i, x->iSubItem, buf, &bild); ausgeben(t, wide, x->pszText, x->cchTextMax); }
    if (x->mask & LVIF_IMAGE) x->iImage = OWNER(l) ? -1 : l->it[i].bild; if (x->mask & LVIF_PARAM) x->lParam = OWNER(l) ? 0 : l->it[i].lp; if (x->mask & LVIF_INDENT) x->iIndent = OWNER(l) ? 0 : l->it[i].indent; if (x->mask & LVIF_GROUPID) x->iGroupId = OWNER(l) ? 0 : l->it[i].grp;
    if (x->mask & LVIF_STATE) x->state = (UINT)(((l->st[i] & 2) ? LVIS_SELECTED : 0) | ((l->st[i] & 1) ? LVIS_FOCUSED : 0)) & x->stateMask; return TRUE;
}
static LRESULT CALLBACK lv_proc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    DRUCKEN(lv_proc)
    struct cc* c = cc_hol(h); struct lvc* l = c ? (struct lvc*)c->d : 0;
    switch (m) {
    case WM_NCCREATE: c = cc_neu(h, sizeof(struct lvc)); if (c) { l = c->d; l->stil = ((CREATESTRUCTW*)lp)->style; l->fokus = l->anker = -1; l->bk = l->tx = l->tbk = CLR_NONE; l->view = -1; l->dit = -1; } return c != 0;
    case WM_NCDESTROY: if (l) { if (g_edit && g_eown == h) { HWND e = g_edit; g_edit = 0; SetWindowLongPtrW(e, GWLP_WNDPROC, (LONG_PTR)g_old); } for (int k = 0; k < l->ngrp; k++) free(l->grp[k].t); free(l->gy); lv_ende_loeschen(h, l); free(l->it); free(l->st); for (int i = 0; i < l->ncol; i++) free(l->col[i].t); } cc_weg(h); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_GETDLGCODE: return DLGC_WANTARROWS | DLGC_WANTCHARS;
    case WM_SETFOCUS: case WM_KILLFOCUS: InvalidateRect(h, 0, FALSE); return 0;
    case WM_SIZE: if (l) lv_inhalt(h, l); InvalidateRect(h, 0, FALSE); return 0;
    case WM_STYLECHANGED: if (l) { l->stil = ((STYLESTRUCT*)lp)->styleNew; InvalidateRect(h, 0, TRUE); } return 0;
    case WM_PAINT: { PAINTSTRUCT ps; HDC dc = BEGINP(h, &ps); if (l) lv_zeichnen(h, l, dc); else { RECT r; GetClientRect(h, &r); fl(dc, 0, 0, r.right, r.bottom, WHITE); } ENDP(h, &ps); return 0; }
    case WM_MOUSEWHEEL: if (l) { int d = (short)HIWORD(wp); l->s.oy -= d / 120 * 3 * LV_RH; lv_inhalt(h, l); InvalidateRect(h, 0, FALSE); } return 0;
    case WM_LBUTTONDOWN: case WM_RBUTTONDOWN: case WM_LBUTTONDBLCLK: if (l) {
            int mx = (short)LOWORD(lp), my = (short)HIWORD(lp); SetFocus(h); RECT cr; int aw, ah; lv_gross(h, l, &cr, &aw, &ah); int hd = lv_hdr(l);
            if (m == WM_LBUTTONDOWN && scr_maus(&l->s, 0, hd, aw, ah, mx, my, 1, LV_RH)) { SetCapture(h); lv_inhalt(h, l); InvalidateRect(h, 0, FALSE); return 0; }
            if (hd && my < hd && m == WM_LBUTTONDOWN) { int ax = -l->s.ox; for (int k = 0; k < l->ncol; k++) { int e = ax + l->col[k].w;
                    if (mx >= e - 3 && mx <= e + 3) { l->col_drag = k + 1; l->col_drag_x0 = mx; l->col_w0 = l->col[k].w; SetCapture(h); return 0; }
                    if (mx >= ax && mx < e) { NMLISTVIEW n; memset(&n, 0, sizeof n); n.iSubItem = k; melden(h, LVN_COLUMNCLICK, &n); return 0; } ax = e; } return 0; }
            if (lv_gruppiert(l) && m == WM_LBUTTONDOWN && my >= hd) { lv_inhalt(h, l); for (int g = 0; g < l->ngrp && g < 64; g++) { int sy = l->gh[g] - l->s.oy + hd; if (my >= sy && my < sy + LVGH) { if (l->grp[g].state & LVGS_COLLAPSIBLE) { l->grp[g].state ^= LVGS_COLLAPSED; lv_inhalt(h, l); InvalidateRect(h, 0, FALSE); } return 0; } } }
            int sub = 0, i = lv_treffer(h, l, mx, my, &sub); int vorher = i >= 0 && l->st[i] == 3; int ctrl = GetKeyState(VK_CONTROL) < 0, shift = GetKeyState(VK_SHIFT) < 0; int single = (l->stil & LVS_SINGLESEL) != 0;
            if (i >= 0) { if (m == WM_RBUTTONDOWN && (l->st[i] & 2)) { l->fokus = i; } else if (single || (!ctrl && !shift)) lv_nur(h, l, i); else if (shift) lv_bereich(h, l, i); else lv_ctrlklick(h, l, i); }
            else if (!ctrl && m == WM_LBUTTONDOWN) { for (int k = 0; k < l->n; k++) if (l->st[k]) lv_setzen(h, l, k, 0); }
            { NMITEMACTIVATE na; memset(&na, 0, sizeof na); na.iItem = i; na.iSubItem = sub; na.ptAction.x = mx; na.ptAction.y = my; melden(h, m == WM_RBUTTONDOWN ? NM_RCLICK : m == WM_LBUTTONDBLCLK ? NM_DBLCLK : NM_CLICK, &na); }
            l->pend = (m == WM_LBUTTONDOWN && vorher && !ctrl && !(GetKeyState(VK_SHIFT) < 0) && (l->stil & LVS_EDITLABELS)); l->dit = i; l->dax = mx; l->day = my; l->dsent = 0; l->drb = m == WM_RBUTTONDOWN; if (i >= 0) SetCapture(h);
            lv_sichtbar(h, l, i); InvalidateRect(h, 0, FALSE); } return 0;
    case WM_MOUSEMOVE: if (l) {
            if (l->dit >= 0 && !l->dsent && (wp & (MK_LBUTTON | MK_RBUTTON)) && (abs((short)LOWORD(lp) - l->dax) > 3 || abs((short)HIWORD(lp) - l->day) > 3)) { l->dsent = 1; l->pend = 0; NMLISTVIEW n; memset(&n, 0, sizeof n); n.iItem = l->dit; n.ptAction.x = l->dax; n.ptAction.y = l->day; melden(h, l->drb ? LVN_BEGINRDRAG : LVN_BEGINDRAG, &n); } int mx = (short)LOWORD(lp), my = (short)HIWORD(lp); RECT cr; int aw, ah; lv_gross(h, l, &cr, &aw, &ah);
            if (l->col_drag) { int k = l->col_drag - 1; int w = l->col_w0 + mx - l->col_drag_x0; if (w < 8) w = 8; l->col[k].w = w; lv_inhalt(h, l); InvalidateRect(h, 0, FALSE); }
            else if (l->s.drag) { scr_maus(&l->s, 0, lv_hdr(l), aw, ah, mx, my, 1, LV_RH); lv_inhalt(h, l); InvalidateRect(h, 0, FALSE); } } return 0;
    case WM_LBUTTONUP: if (l) { int sp = l->col_drag || l->s.drag || l->dit >= 0; l->col_drag = 0; l->s.drag = 0; if (sp) ReleaseCapture();
            if (l->pend && l->dit >= 0 && !l->dsent) { int sub; int i = lv_treffer(h, l, (short)LOWORD(lp), (short)HIWORD(lp), &sub); if (i == l->dit) { l->pend = 0; SendMessageW(h, LVM_EDITLABELW, (WPARAM)i, 0); } }
            l->dit = -1; l->pend = 0; InvalidateRect(h, 0, FALSE); } return 0;
    case WM_KEYDOWN: if (l && l->n) {
            int i = l->fokus < 0 ? 0 : l->fokus, ni = i, v = lv_ansicht(l); int rows = l->s.vh / LV_RH; if (rows < 1) rows = 1; int shift = GetKeyState(VK_SHIFT) < 0;
            NMLVKEYDOWN kd; memset(&kd, 0, sizeof kd); kd.wVKey = (WORD)wp; melden(h, LVN_KEYDOWN, &kd);
            switch (wp) { case VK_DOWN: ni = i + (v == LVS_ICON || v == LVS_SMALLICON ? 1 : 1); break; case VK_UP: ni = i - 1; break; case VK_NEXT: ni = i + rows; break; case VK_PRIOR: ni = i - rows; break; case VK_HOME: ni = 0; break; case VK_END: ni = l->n - 1;
                break; case VK_LEFT: if (v != LVS_REPORT) ni = i - 1; else l->s.ox -= 16; break; case VK_RIGHT: if (v != LVS_REPORT) ni = i + 1; else l->s.ox += 16; break;
                case VK_F2: if (l->stil & LVS_EDITLABELS) SendMessageW(h, LVM_EDITLABELW, (WPARAM)i, 0); return 0;
                case VK_RETURN: { NMITEMACTIVATE na; memset(&na, 0, sizeof na); na.iItem = i; melden(h, LVN_ITEMACTIVATE, &na); return 0; }
                case 'A': if (GetKeyState(VK_CONTROL) < 0 && !(l->stil & LVS_SINGLESEL)) { for (int k = 0; k < l->n; k++) lv_setzen(h, l, k, (uint8_t)(l->st[k] | 2)); InvalidateRect(h, 0, FALSE); } return 0;
                default: return 0; }
            if (ni < 0) ni = 0; if (ni >= l->n) ni = l->n - 1; if (ni != i || l->fokus < 0) { if (shift && !(l->stil & LVS_SINGLESEL)) lv_bereich(h, l, ni); else lv_nur(h, l, ni); lv_sichtbar(h, l, ni); }
            lv_inhalt(h, l); InvalidateRect(h, 0, FALSE); } return 0;
    case LVM_GETITEMCOUNT: return l ? l->n : 0;
    case LVM_SETITEMCOUNT: if (l) { if (OWNER(l)) { int n = (int)wp; if (n < 0) n = 0; if (n > l->cap && !lv_platz(l, n)) return 0; l->n = n; if (l->fokus >= n) l->fokus = -1; memset(l->st, 0, (size_t)n); lv_inhalt(h, l); InvalidateRect(h, 0, FALSE); } } return TRUE;
    case LVM_INSERTITEMA: case LVM_INSERTITEMW: if (l) { LVITEMW* x = (LVITEMW*)lp; int i = lv_eintrag(l, x->iItem, x, m == LVM_INSERTITEMW); lv_inhalt(h, l); InvalidateRect(h, 0, FALSE); return i; } return -1;
    case LVM_SETITEMA: case LVM_SETITEMW: if (l) { LVITEMW* x = (LVITEMW*)lp; int i = x->iItem; if (i < 0 || i >= l->n) return FALSE; int wide = m == LVM_SETITEMW;
            if (x->mask & LVIF_TEXT) { if (OWNER(l)) return TRUE; int sb = x->iSubItem; if (sb < 0 || sb >= LVSUB) return FALSE; if (l->it[i].t[sb] && l->it[i].t[sb] != (wchar_t*)-1) free(l->it[i].t[sb]); l->it[i].t[sb] = x->pszText == LPSTR_TEXTCALLBACKW ? (wchar_t*)-1 : wdup(x->pszText, wide); }
            if (!OWNER(l)) { if (x->mask & LVIF_IMAGE) l->it[i].bild = x->iImage; if (x->mask & LVIF_PARAM) l->it[i].lp = x->lParam; if (x->mask & LVIF_GROUPID) l->it[i].grp = x->iGroupId; }
            if (x->mask & LVIF_STATE) { uint8_t ns = l->st[i]; if (x->stateMask & LVIS_SELECTED) ns = (uint8_t)((ns & ~2) | ((x->state & LVIS_SELECTED) ? 2 : 0)); if (x->stateMask & LVIS_FOCUSED) ns = (uint8_t)((ns & ~1) | ((x->state & LVIS_FOCUSED) ? 1 : 0)); lv_setzen(h, l, i, ns); if (ns & 1) l->fokus = i; }
            InvalidateRect(h, 0, FALSE); return TRUE; } return FALSE;
    case LVM_GETITEMA: case LVM_GETITEMW: if (l && lp) return lv_item_holen(l, h, (LVITEMW*)lp, m == LVM_GETITEMW); return FALSE;
    case LVM_SETITEMTEXTA: case LVM_SETITEMTEXTW: if (l && lp) { LVITEMW* x = (LVITEMW*)lp; if ((int)wp < 0 || (int)wp >= l->n || OWNER(l) || x->iSubItem < 0 || x->iSubItem >= LVSUB) return FALSE; struct lvi* it = &l->it[wp];
            if (it->t[x->iSubItem] && it->t[x->iSubItem] != (wchar_t*)-1) free(it->t[x->iSubItem]); it->t[x->iSubItem] = x->pszText == LPSTR_TEXTCALLBACKW ? (wchar_t*)-1 : wdup(x->pszText, m == LVM_SETITEMTEXTW); InvalidateRect(h, 0, FALSE); return TRUE; } return FALSE;
    case LVM_GETITEMTEXTA: case LVM_GETITEMTEXTW: if (l && lp) { LVITEMW* x = (LVITEMW*)lp; if ((int)wp < 0 || (int)wp >= l->n) return 0; wchar_t buf[260]; const wchar_t* t = lv_text(h, l, (int)wp, x->iSubItem, buf, 0);
            ausgeben(t, m == LVM_GETITEMTEXTW, x->pszText, x->cchTextMax); return (LRESULT)wcslen(t); } return 0;
    case LVM_DELETEITEM: if (l && (int)wp >= 0 && (int)wp < l->n) { int i = (int)wp; if (!OWNER(l)) { lv_item_frei(&l->it[i]); memmove(&l->it[i], &l->it[i + 1], (size_t)(l->n - i - 1) * sizeof l->it[0]); memmove(&l->st[i], &l->st[i + 1], (size_t)(l->n - i - 1)); }
            l->n--; if (l->fokus >= l->n) l->fokus = l->n - 1; lv_inhalt(h, l); InvalidateRect(h, 0, FALSE); return TRUE; } return FALSE;
    case LVM_DELETEALLITEMS: if (l) { lv_ende_loeschen(h, l); lv_inhalt(h, l); InvalidateRect(h, 0, FALSE); } return TRUE;
    case LVM_INSERTCOLUMNA: case LVM_INSERTCOLUMNW: if (l && lp) { LVCOLUMNW* x = (LVCOLUMNW*)lp; int i = (int)wp; if (i < 0 || i > l->ncol) i = l->ncol; if (l->ncol >= LVCOLS) return -1;
            memmove(&l->col[i + 1], &l->col[i], (size_t)(l->ncol - i) * sizeof l->col[0]); memset(&l->col[i], 0, sizeof l->col[0]); l->col[i].w = (x->mask & LVCF_WIDTH) ? x->cx : 80; l->col[i].fmt = (x->mask & LVCF_FMT) ? x->fmt : 0; l->col[i].bild = (x->mask & LVCF_IMAGE) ? x->iImage : -1;
            if (x->mask & LVCF_TEXT) l->col[i].t = wdup(x->pszText, m == LVM_INSERTCOLUMNW); l->ncol++; lv_inhalt(h, l); InvalidateRect(h, 0, FALSE); return i; } return -1;
    case LVM_SETCOLUMNA: case LVM_SETCOLUMNW: if (l && lp && (int)wp >= 0 && (int)wp < l->ncol) { LVCOLUMNW* x = (LVCOLUMNW*)lp; struct lvcol* cc = &l->col[wp]; if (x->mask & LVCF_WIDTH) cc->w = x->cx; if (x->mask & LVCF_FMT) cc->fmt = x->fmt; if (x->mask & LVCF_IMAGE) cc->bild = x->iImage;
            if (x->mask & LVCF_TEXT) { free(cc->t); cc->t = wdup(x->pszText, m == LVM_SETCOLUMNW); } lv_inhalt(h, l); InvalidateRect(h, 0, FALSE); return TRUE; } return FALSE;
    case LVM_GETCOLUMNA: case LVM_GETCOLUMNW: if (l && lp && (int)wp >= 0 && (int)wp < l->ncol) { LVCOLUMNW* x = (LVCOLUMNW*)lp; struct lvcol* cc = &l->col[wp]; if (x->mask & LVCF_WIDTH) x->cx = cc->w; if (x->mask & LVCF_FMT) x->fmt = cc->fmt; if (x->mask & LVCF_IMAGE) x->iImage = cc->bild;
            if (x->mask & LVCF_TEXT) ausgeben(cc->t, m == LVM_GETCOLUMNW, x->pszText, x->cchTextMax); return TRUE; } return FALSE;
    case LVM_DELETECOLUMN: if (l && (int)wp >= 0 && (int)wp < l->ncol) { free(l->col[wp].t); memmove(&l->col[wp], &l->col[wp + 1], (size_t)(l->ncol - wp - 1) * sizeof l->col[0]); l->ncol--; lv_inhalt(h, l); InvalidateRect(h, 0, FALSE); return TRUE; } return FALSE;
    case LVM_SETCOLUMNWIDTH: if (l && (int)wp >= 0 && (int)wp < l->ncol) { int w = (short)LOWORD(lp); if (w < 0) { int mx = 8; for (int i = 0; i < l->n && i < 2000; i++) { wchar_t b[260]; int n = (int)wcslen(lv_text(h, l, i, (int)wp, b, 0)); if (n * 8 + 14 > mx) mx = n * 8 + 14; } if (l->col[wp].t && (int)wcslen(l->col[wp].t) * 8 + 14 > mx && w == LVSCW_AUTOSIZE_USEHEADER) mx = (int)wcslen(l->col[wp].t) * 8 + 14; w = mx; }
            l->col[wp].w = w; lv_inhalt(h, l); InvalidateRect(h, 0, FALSE); return TRUE; } return FALSE;
    case LVM_GETCOLUMNWIDTH: return l && (int)wp >= 0 && (int)wp < l->ncol ? l->col[wp].w : 0;
    case LVM_GETHEADER: return 0;
    case LVM_SETIMAGELIST: if (l && wp < 3) { HIMAGELIST o = l->il[wp == 0 ? 0 : 1]; if (wp == 0) l->il[0] = (HIMAGELIST)lp; else if (wp == 1) l->il[1] = (HIMAGELIST)lp; else l->il[2] = (HIMAGELIST)lp; InvalidateRect(h, 0, TRUE); return (LRESULT)o; } return 0;
    case LVM_GETIMAGELIST: return l && wp < 3 ? (LRESULT)l->il[wp] : 0;
    case LVM_SETEXTENDEDLISTVIEWSTYLE: if (l) { DWORD o = l->ex; DWORD mk = (DWORD)wp ? (DWORD)wp : 0xFFFFFFFF; l->ex = (o & ~mk) | ((DWORD)lp & mk); InvalidateRect(h, 0, TRUE); return o; } return 0;
    case LVM_GETEXTENDEDLISTVIEWSTYLE: return l ? l->ex : 0;
    case LVM_SETBKCOLOR: if (l) { l->bk = (COLORREF)lp; InvalidateRect(h, 0, FALSE); } return TRUE;
    case LVM_GETBKCOLOR: return l ? (LRESULT)lv_farbe(l->bk, WHITE) : 0;
    case LVM_SETTEXTCOLOR: if (l) { l->tx = (COLORREF)lp; InvalidateRect(h, 0, FALSE); } return TRUE;
    case LVM_GETTEXTCOLOR: return l ? (LRESULT)lv_farbe(l->tx, BLACK) : 0;
    case LVM_SETTEXTBKCOLOR: if (l) l->tbk = (COLORREF)lp; return TRUE;
    case LVM_GETTEXTBKCOLOR: return l ? (LRESULT)l->tbk : 0;
    case LVM_GETSELECTEDCOUNT: { int n = 0; if (l) for (int i = 0; i < l->n; i++) if (l->st[i] & 2) n++; return n; }
    case LVM_GETNEXTITEM: if (l) { int i = (int)wp + 1; UINT fl2 = (UINT)lp; if ((int)wp < -1) i = 0; for (; i < l->n; i++) { if ((fl2 & LVNI_SELECTED) && !(l->st[i] & 2)) continue; if ((fl2 & LVNI_FOCUSED) && !(l->st[i] & 1)) continue; return i; } } return -1;
    case LVM_GETTOPINDEX: return l && lv_ansicht(l) == LVS_REPORT ? l->s.oy / LV_RH : 0;
    case LVM_GETCOUNTPERPAGE: return l ? l->s.vh / LV_RH : 0;
    case LVM_ENSUREVISIBLE: if (l) { lv_sichtbar(h, l, (int)wp); InvalidateRect(h, 0, FALSE); } return TRUE;
    case LVM_SETSELECTIONMARK: if (l) { int o = l->anker; l->anker = (int)lp; return o; } return -1;
    case LVM_GETSELECTIONMARK: return l ? l->anker : -1;
    case LVM_SETITEMSTATE: if (l && lp) { LVITEMW* x = (LVITEMW*)lp; int a = (int)wp, b = (int)wp + 1; if (a < 0) { a = 0; b = l->n; } for (int i = a; i < b && i < l->n; i++) { uint8_t ns = l->st[i]; if (x->stateMask & LVIS_SELECTED) ns = (uint8_t)((ns & ~2) | ((x->state & LVIS_SELECTED) ? 2 : 0)); if (x->stateMask & LVIS_FOCUSED) { ns = (uint8_t)((ns & ~1) | ((x->state & LVIS_FOCUSED) ? 1 : 0)); if (ns & 1) l->fokus = i; } lv_setzen(h, l, i, ns); } InvalidateRect(h, 0, FALSE); } return TRUE;
    case LVM_GETITEMSTATE: if (l && (int)wp >= 0 && (int)wp < l->n) return (LRESULT)((((l->st[wp] & 2) ? LVIS_SELECTED : 0) | ((l->st[wp] & 1) ? LVIS_FOCUSED : 0)) & (UINT)lp); return 0;
    case LVM_GETITEMRECT: if (l && lp && (int)wp >= 0 && (int)wp < l->n) { RECT* r = (RECT*)lp; int x, y, w, hh; lv_zelle(l, (int)wp, &x, &y, &w, &hh, l->s.vw, l->s.vh); r->left = x - l->s.ox; r->top = y - l->s.oy + lv_hdr(l); r->right = r->left + w; r->bottom = r->top + hh; return TRUE; } return FALSE;
    case LVM_GETSUBITEMRECT: if (l && lp && (int)wp >= 0 && (int)wp < l->n) { RECT* r = (RECT*)lp; int x, y, w, hh; lv_zelle(l, (int)wp, &x, &y, &w, &hh, l->s.vw, l->s.vh); int sb = r->top, a = 0; for (int k = 0; k < sb && k < l->ncol; k++) a += l->col[k].w; r->left = a - l->s.ox; r->right = r->left + (sb < l->ncol ? l->col[sb].w : w); r->top = y - l->s.oy + lv_hdr(l); r->bottom = r->top + hh; return TRUE; } return FALSE;
    case LVM_HITTEST: case LVM_SUBITEMHITTEST: if (l && lp) { LVHITTESTINFO* ht = (LVHITTESTINFO*)lp; int sub = 0, i = lv_treffer(h, l, ht->pt.x, ht->pt.y, &sub); ht->iItem = i; ht->iSubItem = sub; ht->flags = i >= 0 ? LVHT_ONITEMLABEL : LVHT_NOWHERE; return i; } return -1;
    case LVM_SETVIEW: if (l) { l->view = (int)wp == 0 ? LVS_ICON : (int)wp == 1 ? LVS_REPORT : (int)wp == 2 ? LVS_SMALLICON : (int)wp == 3 ? LVS_LIST : LVS_ICON; lv_inhalt(h, l); InvalidateRect(h, 0, TRUE); } return 1;
    case LVM_GETVIEW: return l ? (lv_ansicht(l) == LVS_REPORT ? 1 : lv_ansicht(l) == LVS_SMALLICON ? 2 : lv_ansicht(l) == LVS_LIST ? 3 : 0) : 0;
    case LVM_SCROLL: if (l) { l->s.ox += (int)wp; l->s.oy += (int)lp; lv_inhalt(h, l); InvalidateRect(h, 0, FALSE); } return TRUE;
    case LVM_REDRAWITEMS: case LVM_UPDATE: InvalidateRect(h, 0, FALSE); return TRUE;
    case LVM_FINDITEMA: case LVM_FINDITEMW: if (l && lp) { LVFINDINFOW* f = (LVFINDINFOW*)lp; for (int k = 0; k < l->n; k++) { int i = ((int)wp + 1 + k) % l->n; wchar_t b[260]; if ((f->flags & LVFI_PARAM) && !OWNER(l) && l->it[i].lp == f->lParam) return i;
                if (f->flags & (LVFI_STRING | LVFI_PARTIAL)) { wchar_t* s = wdup(f->psz, m == LVM_FINDITEMW); const wchar_t* t = lv_text(h, l, i, 0, b, 0); int ok = (f->flags & LVFI_PARTIAL) ? wicmp(t, s, wcslen(s)) == 0 : wicmp(t, s, (size_t)-1) == 0; free(s); if (ok) return i; } } } return -1;
    case LVM_SORTITEMS: case LVM_SORTITEMSEX: if (l && lp && !OWNER(l)) { PFNLVCOMPARE cmp = (PFNLVCOMPARE)lp; LPARAM user = (LPARAM)wp; int n = l->n;   /* Einfuegesortierung, stabil; Auswahl wandert mit */
            for (int i = 1; i < n; i++) { struct lvi t = l->it[i]; uint8_t st = l->st[i]; int j = i - 1; while (j >= 0 && cmp(l->it[j].lp, t.lp, user) > 0) { l->it[j + 1] = l->it[j]; l->st[j + 1] = l->st[j]; j--; } l->it[j + 1] = t; l->st[j + 1] = st; }
            InvalidateRect(h, 0, FALSE); return TRUE; } return FALSE;
    case LVM_SETCOLUMNORDERARRAY: case LVM_SETHOTITEM: case LVM_SETICONSPACING: case LVM_SETITEMPOSITION: case LVM_SETHOVERTIME: case LVM_SETBKIMAGEA: case LVM_SETBKIMAGEW: case LVM_SETCALLBACKMASK: case LVM_SETTOOLTIPS: case LVM_ARRANGE: case LVM_SETITEMCOUNT + 0x1000: return TRUE;
    case LVM_GETCOLUMNORDERARRAY: if (l && lp) { for (int i = 0; i < (int)wp; i++) ((int*)lp)[i] = i; return TRUE; } return FALSE;
    case LVM_GETCALLBACKMASK: case LVM_GETHOTITEM: return 0;
    case LVM_GETVIEWRECT: if (l && lp) { RECT* r = (RECT*)lp; r->left = 0; r->top = 0; r->right = l->s.cw; r->bottom = l->s.ch; return TRUE; } return FALSE;
    case LVM_GETORIGIN: if (lp) { POINT* p = (POINT*)lp; p->x = l ? l->s.ox : 0; p->y = l ? l->s.oy : 0; return TRUE; } return FALSE;
    case LVM_GETSTRINGWIDTHA: case LVM_GETSTRINGWIDTHW: { const void* p = (const void*)lp; return p ? (m == LVM_GETSTRINGWIDTHW ? (int)wcslen(p) : (int)strlen(p)) * 8 + 12 : 0; }
    case LVM_EDITLABELA: case LVM_EDITLABELW: if (l && (int)wp >= 0 && (int)wp < l->n) { int x, y, w, hh; lv_sichtbar(h, l, (int)wp); lv_zelle(l, (int)wp, &x, &y, &w, &hh, l->s.vw, l->s.vh); wchar_t b[260]; int bild; const wchar_t* t = lv_text(h, l, (int)wp, 0, b, &bild);
            int sx = x - l->s.ox, sy = y - l->s.oy + lv_hdr(l), off = (lv_ansicht(l) == LVS_REPORT && l->il[1] && bild >= 0) ? 22 : 0; int ww = lv_ansicht(l) == LVS_REPORT && l->ncol ? l->col[0].w - off : w; return (LRESULT)edit_start(h, (int)wp, 0, sx + off, sy, ww, hh, t); } return 0;
    case LVM_CANCELEDITLABEL: edit_ende(0); return 0;
    case LVM_INSERTGROUP: if (l && lp && l->ngrp < 64) { LVGROUP* g = (LVGROUP*)lp; int at = (int)wp; if (at < 0 || at > l->ngrp) at = l->ngrp; memmove(&l->grp[at + 1], &l->grp[at], (size_t)(l->ngrp - at) * sizeof l->grp[0]);
            l->grp[at].id = (g->mask & LVGF_GROUPID) ? g->iGroupId : at; l->grp[at].t = (g->mask & LVGF_HEADER) ? wdup(g->pszHeader, 1) : wdup(0, 1); l->grp[at].state = (g->mask & LVGF_STATE) ? (g->state & g->stateMask) : 0; l->ngrp++; lv_inhalt(h, l); InvalidateRect(h, 0, FALSE); return l->grp[at].id; } return -1;
    case LVM_SETGROUPINFO: if (l && lp) { LVGROUP* g = (LVGROUP*)lp; for (int k = 0; k < l->ngrp; k++) if (l->grp[k].id == (int)wp) { if (g->mask & LVGF_HEADER) { free(l->grp[k].t); l->grp[k].t = wdup(g->pszHeader, 1); } if (g->mask & LVGF_STATE) l->grp[k].state = (l->grp[k].state & ~g->stateMask) | (g->state & g->stateMask); lv_inhalt(h, l); InvalidateRect(h, 0, FALSE); return wp; } } return -1;
    case LVM_GETGROUPINFO: if (l && lp) { LVGROUP* g = (LVGROUP*)lp; for (int k = 0; k < l->ngrp; k++) if (l->grp[k].id == (int)wp) { if (g->mask & LVGF_HEADER) ausgeben(l->grp[k].t, 1, g->pszHeader, g->cchHeader); if (g->mask & LVGF_STATE) g->state = l->grp[k].state & g->stateMask; if (g->mask & LVGF_GROUPID) g->iGroupId = l->grp[k].id; return wp; } } return -1;
    case LVM_REMOVEGROUP: if (l) { for (int k = 0; k < l->ngrp; k++) if (l->grp[k].id == (int)wp) { free(l->grp[k].t); memmove(&l->grp[k], &l->grp[k + 1], (size_t)(l->ngrp - k - 1) * sizeof l->grp[0]); l->ngrp--; lv_inhalt(h, l); InvalidateRect(h, 0, FALSE); return wp; } } return -1;
    case LVM_REMOVEALLGROUPS: if (l) { for (int k = 0; k < l->ngrp; k++) free(l->grp[k].t); l->ngrp = 0; lv_inhalt(h, l); InvalidateRect(h, 0, FALSE); } return 0;
    case LVM_ENABLEGROUPVIEW: if (l) { int o = l->gview; l->gview = (int)wp != 0; lv_inhalt(h, l); InvalidateRect(h, 0, TRUE); return o != l->gview; } return -1;
    case LVM_ISGROUPVIEWENABLED: return l ? l->gview : 0;
    case LVM_GETGROUPCOUNT: return l ? l->ngrp : 0;
    case LVM_HASGROUP: if (l) for (int k = 0; k < l->ngrp; k++) if (l->grp[k].id == (int)wp) return TRUE; return FALSE;
    case LVM_MOVEITEMTOGROUP: if (l && (int)wp >= 0 && (int)wp < l->n && !OWNER(l)) { l->it[wp].grp = (int)lp; lv_inhalt(h, l); InvalidateRect(h, 0, FALSE); } return 0;
    case WM_GETFONT: case WM_SETFONT: return DefWindowProcA(h, m, wp, lp);   /* Schrift merkt sich der Kern (DefWindowProc) */
    case WM_SETREDRAW: return 0;
    case WM_NOTIFYFORMAT: return NFR_UNICODE;
    }
    if (m >= WM_USER) return 0;
    return DefWindowProcW(h, m, wp, lp);
}

/* ═════════════════ Baumansicht ═════════════════ */
struct tvn { wchar_t* t; int eltern, kind, naechst, vor; int bild, selbild, state, cch; int zeig; LPARAM lp; int benutzt; };
struct tvc { int pend, dit, dax, day, dsent, drb; struct tvn* n; int cap, cnt; int wurzel, letzte_wurzel; int sel; DWORD stil; struct scr s; HIMAGELIST il[2]; int einzug; COLORREF bk, tx; int top; };
#define TV_RH 18
#define TVN_NONE (-1)
static int tv_neu(struct tvc* t) {
    for (int i = 0; i < t->cap; i++) if (!t->n[i].benutzt) { memset(&t->n[i], 0, sizeof t->n[i]); t->n[i].benutzt = 1; t->n[i].eltern = t->n[i].kind = t->n[i].naechst = t->n[i].vor = TVN_NONE; t->cnt++; return i; }
    int nc = t->cap ? t->cap * 2 : 32; struct tvn* nn = realloc(t->n, (size_t)nc * sizeof *nn); if (!nn) return -1; t->n = nn; memset(nn + t->cap, 0, (size_t)(nc - t->cap) * sizeof *nn); int i = t->cap; t->cap = nc; return tv_neu(t) >= 0 ? i : -1;
}
static int tv_ok(struct tvc* t, int i) { return t && i >= 0 && i < t->cap && t->n[i].benutzt; }
static int tv_ebene(struct tvc* t, int i) { int e = 0; while (t->n[i].eltern >= 0) { i = t->n[i].eltern; e++; } return e; }
/* sichtbare Reihenfolge (aufgeklappte Aeste) */
static int tv_naechster_sichtbar(struct tvc* t, int i) { if (t->n[i].kind >= 0 && (t->n[i].state & TVIS_EXPANDED)) return t->n[i].kind; while (i >= 0) { if (t->n[i].naechst >= 0) return t->n[i].naechst; i = t->n[i].eltern; } return -1; }
static int tv_vorheriger_sichtbar(struct tvc* t, int i) {
    if (t->n[i].vor >= 0) { int k = t->n[i].vor; while (t->n[k].kind >= 0 && (t->n[k].state & TVIS_EXPANDED)) { k = t->n[k].kind; while (t->n[k].naechst >= 0) k = t->n[k].naechst; } return k; } return t->n[i].eltern;
}
static int tv_zaehle_sichtbar(struct tvc* t) { int z = 0; for (int i = t->wurzel; i >= 0; i = tv_naechster_sichtbar(t, i)) z++; return z; }
static int tv_verkettung_ende(struct tvc* t, int p) { int k = p < 0 ? t->wurzel : t->n[p].kind; if (k < 0) return -1; while (t->n[k].naechst >= 0) k = t->n[k].naechst; return k; }
static void tv_einhaengen(struct tvc* t, int i, int p, int nach) {   /* nach: Index, TVI_FIRST(-0xFFFF)=-1 als Marke, sonst letzter */
    t->n[i].eltern = p; int* kopf = p < 0 ? &t->wurzel : &t->n[p].kind; int last = tv_verkettung_ende(t, p);
    if (nach == -2) { t->n[i].naechst = *kopf; t->n[i].vor = -1; if (*kopf >= 0) t->n[*kopf].vor = i; *kopf = i; }   /* TVI_FIRST */
    else if (nach >= 0 && tv_ok(t, nach) && t->n[nach].eltern == p) { t->n[i].vor = nach; t->n[i].naechst = t->n[nach].naechst; if (t->n[nach].naechst >= 0) t->n[t->n[nach].naechst].vor = i; t->n[nach].naechst = i; }
    else { t->n[i].vor = last; t->n[i].naechst = -1; if (last >= 0) t->n[last].naechst = i; else *kopf = i; }
}
static void tv_loesche(HWND h, struct tvc* t, int i) {
    (void)h; while (t->n[i].kind >= 0) tv_loesche(h, t, t->n[i].kind);
    int p = t->n[i].eltern; if (t->n[i].vor >= 0) t->n[t->n[i].vor].naechst = t->n[i].naechst; else if (p >= 0) t->n[p].kind = t->n[i].naechst; else t->wurzel = t->n[i].naechst;
    if (t->n[i].naechst >= 0) t->n[t->n[i].naechst].vor = t->n[i].vor; if (t->sel == i) t->sel = p >= 0 ? p : t->n[i].naechst; if (t->n[i].t && t->n[i].t != (wchar_t*)-1) free(t->n[i].t); t->n[i].benutzt = 0; t->cnt--;
}
static void tv_inhalt(HWND h, struct tvc* t) { RECT cr; GetClientRect(h, &cr); int maxx = 0; for (int i = t->wurzel; i >= 0; i = tv_naechster_sichtbar(t, i)) { int w = (tv_ebene(t, i) + 1) * (t->einzug ? t->einzug : 19) + 40 + (t->n[i].t && t->n[i].t != (wchar_t*)-1 ? (int)wcslen(t->n[i].t) * 8 : 40); if (w > maxx) maxx = w; } scr_anpassen(&t->s, maxx, tv_zaehle_sichtbar(t) * TV_RH, cr.right, cr.bottom); }
static const wchar_t* tv_text(HWND h, struct tvc* t, int i, wchar_t* buf) {
    if (t->n[i].t != (wchar_t*)-1) return t->n[i].t ? t->n[i].t : L""; NMTVDISPINFOW di; memset(&di, 0, sizeof di); di.item.mask = TVIF_TEXT; di.item.hItem = (HTREEITEM)(uintptr_t)(i + 1); di.item.lParam = t->n[i].lp; di.item.pszText = buf; di.item.cchTextMax = 256; buf[0] = 0; melden(h, TVN_GETDISPINFOW, &di); return di.item.pszText ? di.item.pszText : L"";
}
#define HI(i) ((HTREEITEM)(uintptr_t)((i) + 1))
#define IX(hi) ((int)((uintptr_t)(hi)) - 1)
static void tv_sichtbar(HWND h, struct tvc* t, int i) { if (!tv_ok(t, i)) return; int z = 0; for (int k = t->wurzel; k >= 0 && k != i; k = tv_naechster_sichtbar(t, k)) z++; tv_inhalt(h, t); int y = z * TV_RH; if (y < t->s.oy) t->s.oy = y; else if (y + TV_RH > t->s.oy + t->s.vh) t->s.oy = y + TV_RH - t->s.vh; tv_inhalt(h, t); }
static void tv_aufklappen(HWND h, struct tvc* t, int i, int ein) {
    if (!tv_ok(t, i) || t->n[i].kind < 0) { if (tv_ok(t, i) && ein && t->n[i].kind < 0) { NMTREEVIEWW nm; memset(&nm, 0, sizeof nm); nm.action = TVE_EXPAND; nm.itemNew.hItem = HI(i); nm.itemNew.lParam = t->n[i].lp; nm.itemNew.mask = TVIF_HANDLE | TVIF_PARAM; melden(h, TVN_ITEMEXPANDINGW, &nm); } if (!tv_ok(t, i) || t->n[i].kind < 0) return; }
    int ist = (t->n[i].state & TVIS_EXPANDED) != 0; if (ist == ein) return; NMTREEVIEWW nm; memset(&nm, 0, sizeof nm); nm.action = ein ? TVE_EXPAND : TVE_COLLAPSE; nm.itemNew.hItem = HI(i); nm.itemNew.lParam = t->n[i].lp; nm.itemNew.mask = TVIF_HANDLE | TVIF_PARAM;
    melden(h, TVN_ITEMEXPANDINGW, &nm); if (ein) t->n[i].state |= TVIS_EXPANDED; else { t->n[i].state &= ~TVIS_EXPANDED; int k = t->sel; while (k >= 0 && k != i) k = t->n[k].eltern; if (k == i && t->sel != i) t->sel = i; }
    melden(h, TVN_ITEMEXPANDEDW, &nm); tv_inhalt(h, t); InvalidateRect(h, 0, FALSE);
}
static void tv_waehlen(HWND h, struct tvc* t, int i) {
    if (!tv_ok(t, i) || t->sel == i) return; NMTREEVIEWW nm; memset(&nm, 0, sizeof nm); nm.action = TVC_UNKNOWN; if (tv_ok(t, t->sel)) { nm.itemOld.hItem = HI(t->sel); nm.itemOld.lParam = t->n[t->sel].lp; nm.itemOld.mask = TVIF_HANDLE | TVIF_PARAM; }
    nm.itemNew.hItem = HI(i); nm.itemNew.lParam = t->n[i].lp; nm.itemNew.mask = TVIF_HANDLE | TVIF_PARAM; if (melden(h, TVN_SELCHANGINGW, &nm)) return;
    if (tv_ok(t, t->sel)) t->n[t->sel].state &= ~TVIS_SELECTED; t->sel = i; t->n[i].state |= TVIS_SELECTED; melden(h, TVN_SELCHANGEDW, &nm);
}
static int tv_treffer(HWND h, struct tvc* t, int mx, int my, UINT* flags) {
    RECT cr; GetClientRect(h, &cr); if (flags) *flags = TVHT_NOWHERE; if (mx >= t->s.vw || my >= t->s.vh || my < 0) return -1; int z = (my + t->s.oy) / TV_RH, k = t->wurzel;
    while (k >= 0 && z > 0) { k = tv_naechster_sichtbar(t, k); z--; } if (k < 0) return -1; int eb = tv_ebene(t, k), ez = t->einzug ? t->einzug : 19, bx = eb * ez - t->s.ox;
    if (flags) { if (mx < bx) *flags = TVHT_ONITEMINDENT; else if (mx < bx + ez && t->n[k].kind >= 0 && (t->stil & TVS_HASBUTTONS)) *flags = TVHT_ONITEMBUTTON; else if (mx < bx + ez + 20) *flags = TVHT_ONITEMICON; else *flags = TVHT_ONITEMLABEL; } return k;
}
static void tv_zeichnen(HWND h, struct tvc* t, HDC dc) {
    RECT cr; GetClientRect(h, &cr); tv_inhalt(h, t); int fokus = GetFocus() == h; COLORREF bk = t->bk == CLR_NONE || t->bk == 0xFFFFFFFF || !t->bk ? WHITE : t->bk, tx = t->tx == CLR_NONE || t->tx == 0xFFFFFFFF ? BLACK : t->tx; fl(dc, 0, 0, t->s.vw, t->s.vh, bk);
    int ez = t->einzug ? t->einzug : 19, ia = 16, ib = 16; if (t->il[0]) ImageList_GetIconSize(t->il[0], &ia, &ib); int z = 0;
    for (int i = t->wurzel; i >= 0; i = tv_naechster_sichtbar(t, i), z++) {
        int y = z * TV_RH - t->s.oy; if (y + TV_RH <= 0) continue; if (y >= t->s.vh) break; int eb = tv_ebene(t, i), x0 = eb * ez - t->s.ox;
        if (t->stil & TVS_HASLINES) { int lx = x0 + ez / 2 - 1 + (((t->stil & TVS_LINESATROOT) == 0) ? -ez / 2 : 0); (void)lx;
            int px = x0 + ez / 2; for (int k = y + TV_RH / 2; k < y + TV_RH / 2 + 1; k++) { for (int xx = px; xx < x0 + ez; xx += 2) fl(dc, xx, k, xx + 1, k + 1, GRAY); }
            for (int yy = y; yy < y + TV_RH / 2; yy += 2) fl(dc, px, yy, px + 1, yy + 1, GRAY); if (t->n[i].naechst >= 0) for (int yy = y + TV_RH / 2; yy < y + TV_RH; yy += 2) fl(dc, px, yy, px + 1, yy + 1, GRAY);
            for (int p = t->n[i].eltern, e = eb - 1; p >= 0; p = t->n[p].eltern, e--) if (t->n[p].naechst >= 0) { int vx = e * ez + ez / 2 - t->s.ox; for (int yy = y; yy < y + TV_RH; yy += 2) fl(dc, vx, yy, vx + 1, yy + 1, GRAY); } }
        if ((t->stil & TVS_HASBUTTONS) && t->n[i].kind >= 0) { int bx = x0 + ez / 2 - 4, by = y + TV_RH / 2 - 4; fl(dc, bx, by, bx + 9, by + 9, WHITE); kante(dc, bx, by, bx + 9, by + 9, GRAY, GRAY); fl(dc, bx + 2, by + 4, bx + 7, by + 5, BLACK); if (!(t->n[i].state & TVIS_EXPANDED)) fl(dc, bx + 4, by + 2, bx + 5, by + 7, BLACK); }
        int tx0 = x0 + ez + 1; int sel = t->sel == i;
        if (t->il[0]) { int b = sel && t->n[i].selbild >= 0 ? t->n[i].selbild : t->n[i].bild; if (b >= 0) { ImageList_Draw(t->il[0], b, dc, tx0, y + (TV_RH - ib) / 2, 0); } tx0 += ia + 3; }
        wchar_t buf[260]; const wchar_t* s = tv_text(h, t, i, buf); int tl = (int)wcslen(s) * cbreite(dc) + 4;
        if (sel) { fl(dc, tx0 - 1, y, (t->stil & TVS_FULLROWSELECT) ? t->s.vw : tx0 + tl, y + TV_RH, fokus ? NAVY : RGB(192, 192, 192)); }
        txt(dc, tx0 + 1, y + 1, s, t->s.vw - tx0, sel && fokus ? WHITE : tx); if (sel && fokus) kante(dc, tx0 - 1, y, tx0 + tl, y + TV_RH, RGB(255, 255, 0), RGB(255, 255, 0)), fl(dc, tx0, y + 1, tx0 + tl - 1, y + TV_RH - 1, NAVY), txt(dc, tx0 + 1, y + 1, s, t->s.vw - tx0, WHITE);
    }
    scr_zeichnen(dc, &t->s, 0, 0, cr.right, cr.bottom);
}
static LRESULT tv_item_setzen(HWND h, struct tvc* t, TVITEMW* x, int wide) {
    int i = IX(x->hItem); if (!tv_ok(t, i)) return FALSE; struct tvn* n = &t->n[i];
    if (x->mask & TVIF_TEXT) { if (n->t && n->t != (wchar_t*)-1) free(n->t); n->t = x->pszText == LPSTR_TEXTCALLBACKW ? (wchar_t*)-1 : wdup(x->pszText, wide); }
    if (x->mask & TVIF_IMAGE) n->bild = x->iImage; if (x->mask & TVIF_SELECTEDIMAGE) n->selbild = x->iSelectedImage; if (x->mask & TVIF_PARAM) n->lp = x->lParam;
    if (x->mask & TVIF_STATE) { n->state = (n->state & ~x->stateMask) | (x->state & x->stateMask); if (x->stateMask & TVIS_EXPANDED) { int e = (x->state & TVIS_EXPANDED) != 0; n->state &= ~TVIS_EXPANDED; tv_aufklappen(h, t, i, e); } }
    if ((x->mask & TVIF_CHILDREN) && x->cChildren && n->kind < 0) n->cch = 1; InvalidateRect(h, 0, FALSE); return TRUE;
}
static LRESULT tv_item_holen(HWND h, struct tvc* t, TVITEMW* x, int wide) {
    int i = IX(x->hItem); if (!tv_ok(t, i)) return FALSE; struct tvn* n = &t->n[i]; wchar_t b[260];
    if (x->mask & TVIF_TEXT) ausgeben(tv_text(h, t, i, b), wide, x->pszText, x->cchTextMax); if (x->mask & TVIF_IMAGE) x->iImage = n->bild; if (x->mask & TVIF_SELECTEDIMAGE) x->iSelectedImage = n->selbild; if (x->mask & TVIF_PARAM) x->lParam = n->lp;
    if (x->mask & TVIF_STATE) x->state = (UINT)n->state & x->stateMask; if (x->mask & TVIF_CHILDREN) x->cChildren = n->kind >= 0 || n->cch ? 1 : 0; return TRUE;
}
static int tv_zeile_rect(struct tvc* t, int i, RECT* r) { int z = 0, k = t->wurzel; while (k >= 0 && k != i) { k = tv_naechster_sichtbar(t, k); z++; } if (k < 0) return 0; int ez = t->einzug ? t->einzug : 19; wchar_t* s = t->n[i].t != (wchar_t*)-1 ? t->n[i].t : 0; r->left = (tv_ebene(t, i) + 1) * ez - t->s.ox; r->top = z * TV_RH - t->s.oy; r->right = r->left + 24 + (s ? (int)wcslen(s) * 8 : 40); r->bottom = r->top + TV_RH; return 1; }
static int tv_sortiere(HWND h, struct tvc* t, int p, PFNTVCOMPARE cmp, LPARAM sp) {   /* Einfuegesortierung der Kinder von p */
    (void)h; int* kopf = p < 0 ? &t->wurzel : &t->n[p].kind; int k = *kopf; int arr[1024], n = 0; for (; k >= 0 && n < 1024; k = t->n[k].naechst) arr[n++] = k;
    for (int i = 1; i < n; i++) { int v = arr[i], j = i - 1; while (j >= 0) { int c; if (cmp) { c = cmp(t->n[arr[j]].lp, t->n[v].lp, sp); } else { wchar_t b1[260], b2[260]; c = wicmp(tv_text(h, t, arr[j], b1), tv_text(h, t, v, b2), (size_t)-1); } if (c <= 0) break; arr[j + 1] = arr[j]; j--; } arr[j + 1] = v; }
    for (int i = 0; i < n; i++) { t->n[arr[i]].vor = i ? arr[i - 1] : -1; t->n[arr[i]].naechst = i + 1 < n ? arr[i + 1] : -1; } if (n) *kopf = arr[0]; return n;
}
static LRESULT CALLBACK tv_proc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    DRUCKEN(tv_proc)
    struct cc* c = cc_hol(h); struct tvc* t = c ? (struct tvc*)c->d : 0;
    switch (m) {
    case WM_NCCREATE: c = cc_neu(h, sizeof(struct tvc)); if (c) { t = c->d; t->stil = ((CREATESTRUCTW*)lp)->style; t->wurzel = -1; t->sel = -1; t->einzug = 19; t->bk = t->tx = CLR_NONE; t->dit = -1; } return c != 0;
    case WM_NCDESTROY: if (t) { for (int i = 0; i < t->cap; i++) if (t->n[i].benutzt && t->n[i].t && t->n[i].t != (wchar_t*)-1) free(t->n[i].t); free(t->n); } cc_weg(h); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_GETDLGCODE: return DLGC_WANTARROWS | DLGC_WANTCHARS;
    case WM_SETFOCUS: case WM_KILLFOCUS: InvalidateRect(h, 0, FALSE); return 0;
    case WM_SIZE: if (t) tv_inhalt(h, t); InvalidateRect(h, 0, FALSE); return 0;
    case WM_STYLECHANGED: if (t) { t->stil = ((STYLESTRUCT*)lp)->styleNew; InvalidateRect(h, 0, TRUE); } return 0;
    case WM_PAINT: { PAINTSTRUCT ps; HDC dc = BEGINP(h, &ps); if (t) tv_zeichnen(h, t, dc); else { RECT r; GetClientRect(h, &r); fl(dc, 0, 0, r.right, r.bottom, WHITE); } ENDP(h, &ps); return 0; }
    case WM_MOUSEWHEEL: if (t) { int d = (short)HIWORD(wp); t->s.oy -= d / 120 * 3 * TV_RH; tv_inhalt(h, t); InvalidateRect(h, 0, FALSE); } return 0;
    case WM_LBUTTONDOWN: case WM_RBUTTONDOWN: case WM_LBUTTONDBLCLK: if (t) {
            int mx = (short)LOWORD(lp), my = (short)HIWORD(lp); RECT cr; GetClientRect(h, &cr); SetFocus(h);
            if (m == WM_LBUTTONDOWN && scr_maus(&t->s, 0, 0, cr.right, cr.bottom, mx, my, 1, TV_RH)) { SetCapture(h); tv_inhalt(h, t); InvalidateRect(h, 0, FALSE); return 0; }
            UINT fl2; int i = tv_treffer(h, t, mx, my, &fl2); NMHDR nh; memset(&nh, 0, sizeof nh);
            int vorher = i >= 0 && i == t->sel; t->pend = 0; t->dit = -1;
            if (i >= 0) { if (m == WM_LBUTTONDOWN && fl2 == TVHT_ONITEMBUTTON) tv_aufklappen(h, t, i, !(t->n[i].state & TVIS_EXPANDED)); else { tv_waehlen(h, t, i); if (m == WM_LBUTTONDBLCLK && t->n[i].kind >= 0) tv_aufklappen(h, t, i, !(t->n[i].state & TVIS_EXPANDED)); } }
            { int r = (int)melden(h, m == WM_RBUTTONDOWN ? NM_RCLICK : m == WM_LBUTTONDBLCLK ? NM_DBLCLK : NM_CLICK, &nh); (void)r; } if (i >= 0) { tv_sichtbar(h, t, i); if (fl2 != TVHT_ONITEMBUTTON) { t->dit = i; t->dax = mx; t->day = my; t->dsent = 0; t->drb = m == WM_RBUTTONDOWN; SetCapture(h); t->pend = m == WM_LBUTTONDOWN && vorher && (t->stil & TVS_EDITLABELS) && fl2 == TVHT_ONITEMLABEL; } } InvalidateRect(h, 0, FALSE); } return 0;
    case WM_MOUSEMOVE: if (t && t->dit >= 0 && !t->dsent && (wp & (MK_LBUTTON | MK_RBUTTON)) && (abs((short)LOWORD(lp) - t->dax) > 3 || abs((short)HIWORD(lp) - t->day) > 3)) { t->dsent = 1; t->pend = 0; NMTREEVIEWW nm; memset(&nm, 0, sizeof nm); nm.itemNew.hItem = HI(t->dit); nm.itemNew.lParam = t->n[t->dit].lp; nm.itemNew.mask = TVIF_HANDLE | TVIF_PARAM; nm.ptDrag.x = t->dax; nm.ptDrag.y = t->day; melden(h, t->drb ? TVN_BEGINRDRAGW : TVN_BEGINDRAGW, &nm); return 0; }
        if (t && t->s.drag) { RECT cr; GetClientRect(h, &cr); scr_maus(&t->s, 0, 0, cr.right, cr.bottom, (short)LOWORD(lp), (short)HIWORD(lp), 1, TV_RH); tv_inhalt(h, t); InvalidateRect(h, 0, FALSE); } return 0;
    case WM_LBUTTONUP: if (t) { int sp = t->s.drag || t->dit >= 0; t->s.drag = 0; if (sp) ReleaseCapture();
            if (t->pend && t->dit >= 0 && !t->dsent) { UINT f2; int i = tv_treffer(h, t, (short)LOWORD(lp), (short)HIWORD(lp), &f2); if (i == t->dit) { t->pend = 0; SendMessageW(h, TVM_EDITLABELW, (WPARAM)HI(i), 0); } }
            t->dit = -1; t->pend = 0; InvalidateRect(h, 0, FALSE); } return 0;
    case WM_KEYDOWN: if (t && t->wurzel >= 0) {
            int i = tv_ok(t, t->sel) ? t->sel : t->wurzel, ni = i; int rows = t->s.vh / TV_RH; if (rows < 1) rows = 1; NMTVKEYDOWN kd; memset(&kd, 0, sizeof kd); kd.wVKey = (WORD)wp; melden(h, TVN_KEYDOWN, &kd);
            switch (wp) { case VK_DOWN: { int k = tv_naechster_sichtbar(t, i); if (k >= 0) ni = k; break; } case VK_UP: { int k = tv_vorheriger_sichtbar(t, i); if (k >= 0) ni = k; break; }
                case VK_NEXT: for (int k = 0; k < rows; k++) { int q = tv_naechster_sichtbar(t, ni); if (q < 0) break; ni = q; } break; case VK_PRIOR: for (int k = 0; k < rows; k++) { int q = tv_vorheriger_sichtbar(t, ni); if (q < 0) break; ni = q; } break;
                case VK_HOME: ni = t->wurzel; break; case VK_END: { int q = t->wurzel; for (int k; (k = tv_naechster_sichtbar(t, q)) >= 0;) q = k; ni = q; break; }
                case VK_RIGHT: if (t->n[i].kind >= 0) { if (!(t->n[i].state & TVIS_EXPANDED)) tv_aufklappen(h, t, i, 1); else ni = t->n[i].kind; } break;
                case VK_LEFT: if (t->n[i].kind >= 0 && (t->n[i].state & TVIS_EXPANDED)) tv_aufklappen(h, t, i, 0); else if (t->n[i].eltern >= 0) ni = t->n[i].eltern; break;
                case VK_F2: if (t->stil & TVS_EDITLABELS) SendMessageW(h, TVM_EDITLABELW, (WPARAM)HI(i), 0); return 0;
                case VK_RETURN: case VK_SPACE: if (t->n[i].kind >= 0) tv_aufklappen(h, t, i, !(t->n[i].state & TVIS_EXPANDED)); break; default: return 0; }
            if (ni != t->sel) tv_waehlen(h, t, ni); tv_sichtbar(h, t, ni); InvalidateRect(h, 0, FALSE); } return 0;
    case TVM_INSERTITEMA: case TVM_INSERTITEMW: if (t && lp) { TVINSERTSTRUCTW* is = (TVINSERTSTRUCTW*)lp; int p = IX(is->hParent), nach = -3; if (is->hParent == TVI_ROOT || !is->hParent) p = -1; if (p >= 0 && !tv_ok(t, p)) return 0;
            if (is->hInsertAfter == TVI_FIRST) nach = -2; else if (is->hInsertAfter == TVI_LAST || is->hInsertAfter == TVI_SORT || !is->hInsertAfter) nach = -3; else nach = IX(is->hInsertAfter);
            int i = tv_neu(t); if (i < 0) return 0; t->n[i].bild = t->n[i].selbild = -1; TVITEMW* x = &is->item; if (x->mask & TVIF_TEXT) t->n[i].t = x->pszText == LPSTR_TEXTCALLBACKW ? (wchar_t*)-1 : wdup(x->pszText, m == TVM_INSERTITEMW);
            if (x->mask & TVIF_IMAGE) t->n[i].bild = x->iImage; if (x->mask & TVIF_SELECTEDIMAGE) t->n[i].selbild = x->iSelectedImage; else if (x->mask & TVIF_IMAGE) t->n[i].selbild = x->iImage; if (x->mask & TVIF_PARAM) t->n[i].lp = x->lParam;
            if (x->mask & TVIF_STATE) t->n[i].state = (int)(x->state & x->stateMask); if ((x->mask & TVIF_CHILDREN) && x->cChildren) t->n[i].cch = 1; tv_einhaengen(t, i, p, nach);
            if (is->hInsertAfter == TVI_SORT) tv_sortiere(h, t, p, 0, 0); tv_inhalt(h, t); InvalidateRect(h, 0, FALSE); return (LRESULT)HI(i); } return 0;
    case TVM_DELETEITEM: if (t) { if (lp == (LPARAM)TVI_ROOT) { while (t->wurzel >= 0) tv_loesche(h, t, t->wurzel); } else { int i = IX(lp); if (!tv_ok(t, i)) return FALSE; NMTREEVIEWW nm; memset(&nm, 0, sizeof nm); nm.itemOld.hItem = HI(i); nm.itemOld.lParam = t->n[i].lp; nm.itemOld.mask = TVIF_HANDLE | TVIF_PARAM; melden(h, TVN_DELETEITEMW, &nm); tv_loesche(h, t, i); }
            tv_inhalt(h, t); InvalidateRect(h, 0, FALSE); return TRUE; } return FALSE;
    case TVM_EXPAND: if (t) { int i = IX(lp); if (!tv_ok(t, i)) return FALSE; int e = (wp & 0xF) == TVE_EXPAND ? 1 : (wp & 0xF) == TVE_COLLAPSE ? 0 : !(t->n[i].state & TVIS_EXPANDED); tv_aufklappen(h, t, i, e); return TRUE; } return FALSE;
    case TVM_GETCOUNT: return t ? t->cnt : 0;
    case TVM_GETVISIBLECOUNT: return t ? t->s.vh / TV_RH : 0;
    case TVM_SETINDENT: if (t) { t->einzug = (int)wp < 5 ? 5 : (int)wp; InvalidateRect(h, 0, TRUE); } return 0;
    case TVM_GETINDENT: return t ? t->einzug : 19;
    case TVM_SETIMAGELIST: if (t && (wp == TVSIL_NORMAL || wp == TVSIL_STATE)) { HIMAGELIST o = t->il[wp == TVSIL_NORMAL ? 0 : 1]; t->il[wp == TVSIL_NORMAL ? 0 : 1] = (HIMAGELIST)lp; InvalidateRect(h, 0, TRUE); return (LRESULT)o; } return 0;
    case TVM_GETIMAGELIST: return t && (wp == TVSIL_NORMAL || wp == TVSIL_STATE) ? (LRESULT)t->il[wp == TVSIL_NORMAL ? 0 : 1] : 0;
    case TVM_GETNEXTITEM: if (t) { int i = IX(lp); switch (wp) {
                case TVGN_ROOT: return t->wurzel >= 0 ? (LRESULT)HI(t->wurzel) : 0; case TVGN_CARET: return tv_ok(t, t->sel) ? (LRESULT)HI(t->sel) : 0;
                case TVGN_NEXT: return tv_ok(t, i) && t->n[i].naechst >= 0 ? (LRESULT)HI(t->n[i].naechst) : 0; case TVGN_PREVIOUS: return tv_ok(t, i) && t->n[i].vor >= 0 ? (LRESULT)HI(t->n[i].vor) : 0;
                case TVGN_PARENT: return tv_ok(t, i) && t->n[i].eltern >= 0 ? (LRESULT)HI(t->n[i].eltern) : 0; case TVGN_CHILD: if (lp == 0 || (HTREEITEM)lp == TVI_ROOT) return t->wurzel >= 0 ? (LRESULT)HI(t->wurzel) : 0; return tv_ok(t, i) && t->n[i].kind >= 0 ? (LRESULT)HI(t->n[i].kind) : 0;
                case TVGN_FIRSTVISIBLE: return t->wurzel >= 0 ? (LRESULT)HI(t->wurzel) : 0; case TVGN_NEXTVISIBLE: { int k = tv_ok(t, i) ? tv_naechster_sichtbar(t, i) : -1; return k >= 0 ? (LRESULT)HI(k) : 0; }
                case TVGN_PREVIOUSVISIBLE: { int k = tv_ok(t, i) ? tv_vorheriger_sichtbar(t, i) : -1; return k >= 0 ? (LRESULT)HI(k) : 0; } case TVGN_LASTVISIBLE: { int q = t->wurzel; if (q < 0) return 0; for (int k; (k = tv_naechster_sichtbar(t, q)) >= 0;) q = k; return (LRESULT)HI(q); }
                default: return 0; } } return 0;
    case TVM_SELECTITEM: if (t) { int i = IX(lp); if ((wp & 0xF) == TVGN_CARET) { if (lp == 0) { if (tv_ok(t, t->sel)) t->n[t->sel].state &= ~TVIS_SELECTED; t->sel = -1; } else if (tv_ok(t, i)) { int p = t->n[i].eltern; while (p >= 0) { t->n[p].state |= TVIS_EXPANDED; p = t->n[p].eltern; } tv_waehlen(h, t, i); tv_sichtbar(h, t, i); } } else if ((wp & 0xF) == TVGN_FIRSTVISIBLE && tv_ok(t, i)) { tv_sichtbar(h, t, i); } InvalidateRect(h, 0, FALSE); return TRUE; } return FALSE;
    case TVM_ENSUREVISIBLE: if (t) { int i = IX(lp); if (tv_ok(t, i)) { int p = t->n[i].eltern; while (p >= 0) { t->n[p].state |= TVIS_EXPANDED; p = t->n[p].eltern; } tv_sichtbar(h, t, i); InvalidateRect(h, 0, FALSE); } } return 0;
    case TVM_GETITEMA: case TVM_GETITEMW: if (t && lp) return tv_item_holen(h, t, (TVITEMW*)lp, m == TVM_GETITEMW); return FALSE;
    case TVM_SETITEMA: case TVM_SETITEMW: if (t && lp) return tv_item_setzen(h, t, (TVITEMW*)lp, m == TVM_SETITEMW); return FALSE;
    case TVM_GETITEMRECT: if (t && lp) { HTREEITEM* hp = (HTREEITEM*)lp; int i = IX(*hp); if (tv_ok(t, i) && tv_zeile_rect(t, i, (RECT*)lp)) return TRUE; } return FALSE;
    case TVM_GETITEMSTATE: { int i = IX(wp); return tv_ok(t, i) ? (LRESULT)((UINT)t->n[i].state & (UINT)lp) : 0; }
    case TVM_SETITEMHEIGHT: case TVM_SETINSERTMARK: case TVM_SETSCROLLTIME: case TVM_SETTOOLTIPS: case TVM_SETBKCOLOR + 0x1000: return 0;
    case TVM_HITTEST: if (t && lp) { TVHITTESTINFO* ht = (TVHITTESTINFO*)lp; UINT f2; int i = tv_treffer(h, t, ht->pt.x, ht->pt.y, &f2); ht->flags = f2; ht->hItem = i >= 0 ? HI(i) : 0; return (LRESULT)ht->hItem; } return 0;
    case TVM_SORTCHILDREN: if (t) { int i = IX(lp); tv_sortiere(h, t, tv_ok(t, i) ? i : -1, 0, 0); InvalidateRect(h, 0, FALSE); return TRUE; } return FALSE;
    case TVM_SORTCHILDRENCB: if (t && lp) { TVSORTCB* s = (TVSORTCB*)lp; int i = IX(s->hParent); tv_sortiere(h, t, tv_ok(t, i) ? i : -1, s->lpfnCompare, s->lParam); InvalidateRect(h, 0, FALSE); return TRUE; } return FALSE;
    case TVM_SETBKCOLOR: if (t) { COLORREF o = t->bk; t->bk = (COLORREF)lp; InvalidateRect(h, 0, FALSE); return (LRESULT)o; } return 0;
    case TVM_SETTEXTCOLOR: if (t) { COLORREF o = t->tx; t->tx = (COLORREF)lp; InvalidateRect(h, 0, FALSE); return (LRESULT)o; } return 0;
    case TVM_GETBKCOLOR: return t ? (LRESULT)t->bk : 0; case TVM_GETTEXTCOLOR: return t ? (LRESULT)t->tx : 0;
    case TVM_EDITLABELA: case TVM_EDITLABELW: if (t) { int i = IX(lp); if (!tv_ok(t, i)) i = IX(wp); if (!tv_ok(t, i)) return 0; tv_sichtbar(h, t, i); RECT r; if (!tv_zeile_rect(t, i, &r)) return 0; wchar_t b[260]; const wchar_t* tx = tv_text(h, t, i, b); int ia = 0, ib; if (t->il[0]) ImageList_GetIconSize(t->il[0], &ia, &ib);
            return (LRESULT)edit_start(h, i, 1, r.left + (ia ? ia + 3 : 0) - 1, r.top, (int)wcslen(tx) * 8 + 24, TV_RH, tx); } return 0;
    case TVM_ENDEDITLABELNOW: edit_ende(wp == 0); return TRUE;
    case TVM_GETEDITCONTROL: return (LRESULT)g_edit;
    case TVM_MAPACCIDTOHTREEITEM: case TVM_MAPHTREEITEMTOACCID: return 0;
    case WM_GETFONT: case WM_SETFONT: return DefWindowProcA(h, m, wp, lp);   /* Schrift merkt sich der Kern (DefWindowProc) */
    case WM_NOTIFYFORMAT: return NFR_UNICODE;
    }
    if (m >= WM_USER) return 0;
    return DefWindowProcW(h, m, wp, lp);
}

/* ═════════════════ Kopfleiste (eigenstaendig) ═════════════════ */
static LRESULT CALLBACK hd_proc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    DRUCKEN(hd_proc)
    switch (m) {
    case WM_NCCREATE: return 1;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: { PAINTSTRUCT ps; HDC dc = BEGINP(h, &ps); RECT r; GetClientRect(h, &r); knopf(dc, 0, 0, r.right, r.bottom); ENDP(h, &ps); return 0; }
    case HDM_GETITEMCOUNT: return 0;
    case HDM_LAYOUT: return TRUE;
    }
    if (m >= WM_USER) return 0;
    return DefWindowProcW(h, m, wp, lp);
}

static int gl4(const char* a, const char* b) { for (; *a && *b; a++, b++) { char x = *a, y = *b; if (x >= 'A' && x <= 'Z') x += 32; if (y >= 'A' && y <= 'Z') y += 32; if (x != y) return 0; } return !*a && !*b; }
WNDPROC w95k_klasse4(const char* name) {
    if (gl4(name, "SysListView32")) return lv_proc; if (gl4(name, "SysTreeView32")) return tv_proc; if (gl4(name, "SysHeader32")) return hd_proc; return 0;
}
