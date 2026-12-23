/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* w95crt.dll, Gemeinsame Steuerelemente (comctl32): Statusleiste, Registerkarten, Symbolleiste, Rebar, Fortschrittsbalken,
 * Quick-Info (unsichtbar), Platzhalter fuer Trackbar/Up-Down/Listen-/Baumansicht. Win95-Aussehen. Alle Texte als UTF-16 gespeichert. */
#include <windows.h>
#include <commctrl.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <wchar.h>
/* WM_PRINTCLIENT (Zeichnen in einen fremden DC, z.B. Zwischenspeicher von Notepad++): wie WM_PAINT, aber in diesen DC */
static HDC pdc;
#define BEGINP(h, ps) (pdc ? pdc : BeginPaint(h, ps))
#define ENDP(h, ps) do { if (!pdc) EndPaint(h, ps); } while (0)
#define DRUCKEN(self) if (m == WM_PRINTCLIENT || m == 0x317) { HDC o_ = pdc; pdc = (HDC)wp; LRESULT r_ = self(h, WM_PAINT, 0, 0); pdc = o_; return r_; }


#undef ImageList_Draw
#undef ImageList_GetIconSize
BOOL WINAPI w95_ImageList_Draw(HIMAGELIST, int, HDC, int, int, UINT);
BOOL WINAPI w95_ImageList_GetIconSize(HIMAGELIST, int*, int*);
HANDLE WINAPI w95_ImageList_Create(int, int, UINT, int, int);
int WINAPI w95_ImageList_GetImageCount(HANDLE);
#define ImageList_GetImageCount w95_ImageList_GetImageCount
#define ImageList_Draw w95_ImageList_Draw
int WINAPI w95_ImageList_AddMasked(HANDLE, HBITMAP, COLORREF);
#define ImageList_GetIconSize w95_ImageList_GetIconSize
#define FACE RGB(192,192,192)
#define GRAY RGB(128,128,128)
#define WHITE RGB(255,255,255)
#define BLACK RGB(0,0,0)
#define MAXC 256

static void fl(HDC dc, int l, int t, int r, int b, COLORREF c) { if (r <= l || b <= t) return; RECT rc = { l, t, r, b }; SetBkColor(dc, c); ExtTextOutA(dc, 0, 0, ETO_OPAQUE, &rc, "", 0, NULL); }
static void kante(HDC dc, int l, int t, int r, int b, COLORREF a, COLORREF c) { fl(dc, l, t, r - 1, t + 1, a); fl(dc, l, t, l + 1, b - 1, a); fl(dc, l, b - 1, r, b, c); fl(dc, r - 1, t, r, b, c); }
static void erhaben(HDC dc, int l, int t, int r, int b) { kante(dc, l, t, r, b, WHITE, BLACK); kante(dc, l + 1, t + 1, r - 1, b - 1, FACE, GRAY); }
static void versenkt(HDC dc, int l, int t, int r, int b) { kante(dc, l, t, r, b, GRAY, WHITE); }
static void txt(HDC dc, int x, int y, const wchar_t* s, int n, COLORREF fg) { SetBkMode(dc, TRANSPARENT); SetTextColor(dc, fg); TextOutW(dc, x, y, s, n); }
static wchar_t* wdup(const void* p, int wide) { if (!p) return calloc(1, 2); if (wide) { size_t n = wcslen((const wchar_t*)p) + 1; wchar_t* w = malloc(n * 2); memcpy(w, p, n * 2); return w; } int n = MultiByteToWideChar(CP_ACP, 0, (const char*)p, -1, 0, 0); wchar_t* w = malloc(n * 2 + 2); MultiByteToWideChar(CP_ACP, 0, (const char*)p, -1, w, n); w[n] = 0; return w; }
static int zu_ansi(const wchar_t* w, char* o, int max) { return WideCharToMultiByte(CP_ACP, 0, w, -1, o, max, 0, 0); }
static void melden(HWND h, int code) { HWND p = GetParent(h); if (!p) return; NMHDR n; n.hwndFrom = h; n.idFrom = (UINT_PTR)GetWindowLongPtrA(h, GWLP_ID); n.code = code; SendMessageA(p, WM_NOTIFY, n.idFrom, (LPARAM)&n); }

/* Zustand je Fenster */
struct cc { HWND h; int art; void* d; };
static struct cc cct[MAXC];
static struct cc* cc_hol(HWND h) { for (int i = 0; i < MAXC; i++) if (cct[i].h == h) return &cct[i]; return 0; }
static struct cc* cc_neu(HWND h, int art, size_t sz) { for (int i = 0; i < MAXC; i++) if (!cct[i].h) { cct[i].h = h; cct[i].art = art; cct[i].d = calloc(1, sz); return &cct[i]; } return 0; }
static void cc_weg(HWND h) { struct cc* c = cc_hol(h); if (c) { free(c->d); c->d = 0; c->h = 0; } }

/* ───── Statusleiste ───── */
#define SBN 16
struct sbar { int n, rechts[SBN]; wchar_t* t[SBN]; int stil[SBN]; };
static LRESULT CALLBACK sb_proc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    DRUCKEN(sb_proc)
    struct cc* c = cc_hol(h); struct sbar* s = c ? (struct sbar*)c->d : 0;
    switch (m) {
    case WM_NCCREATE: c = cc_neu(h, 1, sizeof(struct sbar)); if (c) { s = c->d; s->n = 1; s->rechts[0] = -1; } return c != 0;
    case WM_NCDESTROY: if (s) for (int i = 0; i < SBN; i++) free(s->t[i]); cc_weg(h); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_SIZE: { HWND p = GetParent(h); RECT r; if (p && GetClientRect(p, &r)) SetWindowPos(h, 0, 0, r.bottom - 22, r.right, 22, SWP_NOZORDER | SWP_NOACTIVATE); InvalidateRect(h, 0, TRUE); return 0; }
    case WM_PAINT: { PAINTSTRUCT ps; HDC dc = BEGINP(h, &ps); RECT r; GetClientRect(h, &r); fl(dc, 0, 0, r.right, r.bottom, FACE);
        if (s) { int rr[SBN], links = 0; for (int i = 0; i < s->n; i++) rr[i] = s->rechts[i] < 0 || s->rechts[i] > r.right ? r.right : s->rechts[i]; rr[s->n - 1] = r.right;
            for (int i = s->n - 1; i >= 1; i--) { int need = s->t[i] ? (int)wcslen(s->t[i]) * 8 + 10 : 0; if (rr[i] - rr[i - 1] < need) rr[i - 1] = rr[i] - need; if (rr[i - 1] < 0) rr[i - 1] = 0; }
            for (int i = 0; i < s->n; i++) { int re = rr[i]; versenkt(dc, links + 1, 2, re - 1, r.bottom - 1); if (s->t[i]) { int fit = (re - links - 8) / 8; int n = (int)wcslen(s->t[i]); if (fit < n) n = fit; if (n > 0) txt(dc, links + 5, 4, s->t[i], n, BLACK); } links = re; } }
        ENDP(h, &ps); return 0; }
    case SB_SETPARTS: if (s) { int n = (int)wp > SBN ? SBN : (int)wp; s->n = n; for (int i = 0; i < n; i++) s->rechts[i] = ((int*)lp)[i]; InvalidateRect(h, 0, TRUE); } return TRUE;
    case SB_GETPARTS: if (s) { if (lp) for (int i = 0; i < (int)wp && i < s->n; i++) ((int*)lp)[i] = s->rechts[i]; return s->n; } return 0;
    case SB_SETTEXTA: case SB_SETTEXTW: if (s) { int i = (int)(wp & 0xFF); if (i >= SBN) return FALSE; free(s->t[i]); s->t[i] = wdup((const void*)lp, m == SB_SETTEXTW); if (i >= s->n) s->n = i + 1; InvalidateRect(h, 0, TRUE); } return TRUE;
    case SB_GETTEXTLENGTHA: case SB_GETTEXTLENGTHW: if (s && (int)(wp & 0xFF) < SBN && s->t[wp & 0xFF]) return (LRESULT)wcslen(s->t[wp & 0xFF]); return 0;
    case SB_GETTEXTA: case SB_GETTEXTW: if (s && (int)(wp & 0xFF) < SBN && s->t[wp & 0xFF] && lp) { const wchar_t* w = s->t[wp & 0xFF]; if (m == SB_GETTEXTW) wcscpy((wchar_t*)lp, w); else zu_ansi(w, (char*)lp, 512); return (LRESULT)wcslen(w); } return 0;
    case SB_GETRECT: if (s && lp && (int)wp < s->n) { RECT r; GetClientRect(h, &r); RECT* o = (RECT*)lp; o->left = wp ? s->rechts[wp - 1] : 0; o->right = s->rechts[wp] < 0 ? r.right : s->rechts[wp]; o->top = 2; o->bottom = r.bottom; return TRUE; } return FALSE;
    case SB_SIMPLE: case SB_SETMINHEIGHT: case SB_SETICON: case SB_SETTIPTEXTA: case SB_SETTIPTEXTW: case SB_SETBKCOLOR: return TRUE;
    case SB_GETBORDERS: if (lp) { ((int*)lp)[0] = 0; ((int*)lp)[1] = 2; ((int*)lp)[2] = 2; } return TRUE;
    case WM_GETTEXTLENGTH: return 0;
    }
    return DefWindowProcW(h, m, wp, lp);
}

/* ───── Registerkarten ───── */
#define TBN 128
struct tabi { wchar_t* t; int bild; LPARAM p; };
struct tabc { int n, sel, bw, bh, hot; struct tabi i[TBN]; HIMAGELIST il; DWORD stil; };
static int tab_breite(struct tabc* t, int i, HDC dc) { if (t->bw > 0) return t->bw; SIZE z = { 0, 0 }; if (t->i[i].t) GetTextExtentPoint32W(dc, t->i[i].t, (int)wcslen(t->i[i].t), &z); return z.cx + 20 + (t->il ? 18 : 0); }
static int tab_hoehe(struct tabc* t) { return t->bh > 0 ? t->bh : 22; }
static void tab_rect(HWND h, struct tabc* t, int i, RECT* r) { HDC dc = GetDC(h); int x = 2; for (int k = 0; k < i; k++) x += tab_breite(t, k, dc); r->left = x; r->right = x + tab_breite(t, i, dc); ReleaseDC(h, dc); RECT cr; GetClientRect(h, &cr); int hh = tab_hoehe(t); if (t->stil & TCS_BOTTOM) { r->bottom = cr.bottom - 2; r->top = r->bottom - hh; } else { r->top = 2; r->bottom = 2 + hh; } }
static LRESULT CALLBACK tab_proc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    DRUCKEN(tab_proc)
    struct cc* c = cc_hol(h); struct tabc* t = c ? (struct tabc*)c->d : 0;
    switch (m) {
    case WM_NCCREATE: c = cc_neu(h, 2, sizeof(struct tabc)); if (c) { t = c->d; t->sel = -1; t->stil = ((CREATESTRUCTW*)lp)->style; } return c != 0;
    case WM_NCDESTROY: if (t) for (int i = 0; i < t->n; i++) free(t->i[i].t); cc_weg(h); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: { PAINTSTRUCT ps; HDC dc = BEGINP(h, &ps); RECT r; GetClientRect(h, &r);
        { int hh0 = t ? tab_hoehe(t) : 20; if (t && (t->stil & TCS_BOTTOM)) fl(dc, 0, r.bottom - hh0 - 2, r.right, r.bottom, FACE); else fl(dc, 0, 0, r.right, hh0 + 2, FACE); }   /* Anzeigebereich nicht fuellen (gehoert dem Elternfenster) */
        if (t) { int hh = tab_hoehe(t); int unten = (t->stil & TCS_BOTTOM) != 0;
            if (!(t->stil & TCS_BUTTONS)) { if (unten) erhaben(dc, 0, 0, r.right, r.bottom - hh - 1); else erhaben(dc, 0, hh + 1, r.right, r.bottom); }
            for (int i = 0; i < t->n; i++) { RECT q; tab_rect(h, t, i, &q); int s = i == t->sel; if (s) { q.left -= 2; q.right += 2; if (unten) q.top -= 2; else q.top = 0; }
                if (0 && (t->stil & 0x2000)) {   /* TCS_OWNERDRAWFIXED (abgeschaltet: Notepad++ zeichnet eigene Breite): Elternfenster zeichnet das Register */
                    DRAWITEMSTRUCT di; memset(&di, 0, sizeof di); di.CtlType = 101; di.CtlID = (UINT)GetWindowLongPtrW(h, GWLP_ID); di.itemID = (UINT)i; di.itemAction = 1; di.itemState = s ? 1 : 0; di.hwndItem = h; di.hDC = dc; di.rcItem = q; di.itemData = (ULONG_PTR)t->i[i].p;
                    HWND par = GetParent(h); if (par && SendMessageW(par, WM_DRAWITEM, di.CtlID, (LPARAM)&di)) continue; }
                if (s) fl(dc, q.left + 1, q.top + 1, q.right - 1, q.bottom, FACE);
                kante(dc, q.left, q.top, q.right, q.bottom + (s ? 0 : -0), WHITE, BLACK); fl(dc, q.left + 1, q.top + 1, q.right - 2, q.bottom - 1, FACE);
                if (s) fl(dc, q.left + 1, unten ? q.top - 1 : q.bottom - 1, q.right - 1, unten ? q.top + 1 : q.bottom + 1, FACE);
                int tx = q.left + 8; if (t->il && t->i[i].bild >= 0) { ImageList_Draw(t->il, t->i[i].bild, dc, q.left + 4, q.top + 3, 0); tx += 18; }
                if (t->i[i].t) txt(dc, tx, q.top + 4, t->i[i].t, (int)wcslen(t->i[i].t), BLACK); } }
        ENDP(h, &ps); return 0; }
    case WM_LBUTTONDOWN: if (t) { POINT p = { (short)LOWORD(lp), (short)HIWORD(lp) }; for (int i = 0; i < t->n; i++) { RECT q; tab_rect(h, t, i, &q); if (PtInRect(&q, p)) { if (i != t->sel) { melden(h, TCN_SELCHANGING); t->sel = i; melden(h, TCN_SELCHANGE); InvalidateRect(h, 0, TRUE); } break; } } } return 0;
    case TCM_GETITEMCOUNT: return t ? t->n : 0;
    case TCM_GETCURSEL: return t ? t->sel : -1;
    case TCM_SETCURSEL: if (t) { int o = t->sel; t->sel = (int)wp < t->n ? (int)wp : -1; InvalidateRect(h, 0, TRUE); return o; } return -1;
    case TCM_INSERTITEMA: case TCM_INSERTITEMW: if (t && t->n < TBN) { int at = (int)wp > t->n ? t->n : (int)wp; TCITEMW* it = (TCITEMW*)lp; for (int k = t->n; k > at; k--) t->i[k] = t->i[k - 1];
            t->i[at].t = (it->mask & TCIF_TEXT) ? wdup(it->pszText, m == TCM_INSERTITEMW) : calloc(1, 2); t->i[at].bild = (it->mask & TCIF_IMAGE) ? it->iImage : -1; t->i[at].p = (it->mask & TCIF_PARAM) ? it->lParam : 0; t->n++; if (t->sel >= at && t->sel >= 0) t->sel++; if (t->sel < 0) t->sel = 0; InvalidateRect(h, 0, TRUE); return at; } return -1;
    case TCM_DELETEITEM: if (t && (int)wp < t->n) { free(t->i[wp].t); for (int k = (int)wp; k + 1 < t->n; k++) t->i[k] = t->i[k + 1]; t->n--; if (t->sel >= t->n) t->sel = t->n - 1; InvalidateRect(h, 0, TRUE); return TRUE; } return FALSE;
    case TCM_DELETEALLITEMS: if (t) { for (int i = 0; i < t->n; i++) free(t->i[i].t); t->n = 0; t->sel = -1; InvalidateRect(h, 0, TRUE); } return TRUE;
    case TCM_GETITEMA: case TCM_GETITEMW: if (t && (int)wp < t->n) { TCITEMW* it = (TCITEMW*)lp; struct tabi* x = &t->i[wp]; if (it->mask & TCIF_PARAM) it->lParam = x->p; if (it->mask & TCIF_IMAGE) it->iImage = x->bild; if ((it->mask & TCIF_TEXT) && it->pszText) { if (m == TCM_GETITEMW) { wcsncpy(it->pszText, x->t, it->cchTextMax - 1); it->pszText[it->cchTextMax - 1] = 0; } else { zu_ansi(x->t, (char*)it->pszText, it->cchTextMax); } } return TRUE; } return FALSE;
    case TCM_SETITEMA: case TCM_SETITEMW: if (t && (int)wp < t->n) { TCITEMW* it = (TCITEMW*)lp; struct tabi* x = &t->i[wp]; if (it->mask & TCIF_PARAM) x->p = it->lParam; if (it->mask & TCIF_IMAGE) x->bild = it->iImage; if (it->mask & TCIF_TEXT) { free(x->t); x->t = wdup(it->pszText, m == TCM_SETITEMW); } InvalidateRect(h, 0, TRUE); return TRUE; } return FALSE;
    case TCM_SETIMAGELIST: if (t) { HIMAGELIST o = t->il; t->il = (HIMAGELIST)lp; InvalidateRect(h, 0, TRUE); return (LRESULT)o; } return 0;
    case TCM_GETIMAGELIST: return t ? (LRESULT)t->il : 0;
    case TCM_SETITEMSIZE: if (t) { int o = MAKELONG(t->bw, t->bh); t->bw = LOWORD(lp); t->bh = HIWORD(lp); InvalidateRect(h, 0, TRUE); return o; } return 0;
    case TCM_SETPADDING: case TCM_SETMINTABWIDTH: case TCM_SETEXTENDEDSTYLE: case TCM_SETTOOLTIPS: case TCM_HIGHLIGHTITEM: return 0;
    case TCM_GETTOOLTIPS: return 0; case TCM_GETROWCOUNT: return 1; case TCM_GETEXTENDEDSTYLE: return 0;
    case TCM_GETITEMRECT: if (t && (int)wp < t->n && lp) { tab_rect(h, t, (int)wp, (RECT*)lp); return TRUE; } return FALSE;
    case TCM_ADJUSTRECT: if (t && lp) { RECT* r = (RECT*)lp; int hh = tab_hoehe(t); if (wp) { r->left -= 2; r->right += 2; if (t->stil & TCS_BOTTOM) r->bottom += hh + 2; else r->top -= hh + 2; r->bottom += 2; } else { r->left += 2; r->right -= 2; r->top += (t->stil & TCS_BOTTOM) ? 2 : hh + 3; r->bottom -= (t->stil & TCS_BOTTOM) ? hh + 3 : 2; } } return 0;
    case TCM_HITTEST: if (t && lp) { TCHITTESTINFO* ht = (TCHITTESTINFO*)lp; for (int i = 0; i < t->n; i++) { RECT q; tab_rect(h, t, i, &q); if (PtInRect(&q, ht->pt)) { ht->flags = TCHT_ONITEM; return i; } } ht->flags = TCHT_NOWHERE; } return -1;
    case TCM_SETCURFOCUS: case TCM_REMOVEIMAGE: case TCM_DESELECTALL: return 0;
    case WM_GETDLGCODE: return DLGC_WANTARROWS;
    }
    return DefWindowProcW(h, m, wp, lp);
}

/* ───── Symbolleiste ───── */
#define TBB 128
struct tbb { int bild, id; BYTE zustand, stil; DWORD_PTR d; wchar_t* t; };
struct tbc { int n, bw, bh, bildB, bildH, pressed; struct tbb b[TBB]; HIMAGELIST il, ilh, ild; DWORD stil; int ileigen; int padx, pady; };
/* Breite eines Knopfs: Trenner 8; BTNS_AUTOSIZE nach Inhalt (Bild und/oder Text + Rand, leer = nur Rand - Rufus nutzt das
 * als Abstand); sonst die feste Knopfbreite */
static int tb_textb(const wchar_t* s) { if (!s || !*s) return 0; HDC dc = GetDC(0); SIZE z = { 0, 0 }; GetTextExtentPoint32W(dc, s, (int)wcslen(s), &z); ReleaseDC(0, dc); return z.cx; }
static int tb_breite(struct tbc* t, int k) {
    struct tbb* b = &t->b[k];
    if (b->stil & BTNS_SEP) return 8;
    int bild = t->il && b->bild >= 0, tw = tb_textb(b->t);
    if (b->stil & BTNS_AUTOSIZE) { int w = (bild ? t->bildB : 0) + (bild && tw ? 4 : 0) + tw + t->padx; return w < 4 ? 4 : w; }
    if (tw && (t->stil & TBSTYLE_LIST)) { int w = (bild ? t->bildB + 4 : 0) + tw + t->padx; return w > t->bw ? w : t->bw; }
    return t->bw;
}
static void tb_rect(struct tbc* t, int i, RECT* r) { int x = 2; for (int k = 0; k < i; k++) x += tb_breite(t, k); r->left = x; r->right = x + tb_breite(t, i); r->top = 2; r->bottom = 2 + t->bh; }
static LRESULT CALLBACK tb_proc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    DRUCKEN(tb_proc)
    struct cc* c = cc_hol(h); struct tbc* t = c ? (struct tbc*)c->d : 0;
    switch (m) {
    case WM_NCCREATE: c = cc_neu(h, 3, sizeof(struct tbc)); if (c) { t = c->d; t->bw = 23; t->bh = 22; t->bildB = t->bildH = 16; t->pressed = -1; t->padx = 7; t->pady = 6; t->stil = ((CREATESTRUCTW*)lp)->style; } return c != 0;
    case WM_NCDESTROY: if (t) for (int i = 0; i < t->n; i++) free(t->b[i].t); cc_weg(h); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_SIZE: { if (!(t->stil & CCS_NOPARENTALIGN) && !(t->stil & CCS_NORESIZE)) { HWND p = GetParent(h); RECT r; if (p && GetClientRect(p, &r)) SetWindowPos(h, 0, 0, 0, r.right, t->bh + 4, SWP_NOZORDER | SWP_NOMOVE | SWP_NOACTIVATE); } InvalidateRect(h, 0, TRUE); return 0; }
    case WM_PAINT: { PAINTSTRUCT ps; HDC dc = BEGINP(h, &ps); RECT r; GetClientRect(h, &r); fl(dc, 0, 0, r.right, r.bottom, FACE);
        if (t) for (int i = 0; i < t->n; i++) { RECT q; tb_rect(t, i, &q); struct tbb* b = &t->b[i];
            if (b->stil & BTNS_SEP) { fl(dc, q.left + 3, q.top + 1, q.left + 4, q.bottom - 1, GRAY); fl(dc, q.left + 4, q.top + 1, q.left + 5, q.bottom - 1, WHITE); continue; }
            int dn = (i == t->pressed) || (b->zustand & TBSTATE_CHECKED); int an = !(b->zustand & TBSTATE_ENABLED);
            if (dn) versenkt(dc, q.left, q.top, q.right, q.bottom); else if (t->stil & TBSTYLE_FLAT) { } else erhaben(dc, q.left, q.top, q.right, q.bottom);
            int ix = q.left + (t->bw - t->bildB) / 2 + dn, iy = q.top + (t->bh - t->bildH) / 2 + dn; HIMAGELIST il = (an && t->ild) ? t->ild : t->il;
            int mittig = !(b->t && *b->t && ((t->stil & TBSTYLE_LIST) || (b->stil & BTNS_AUTOSIZE)));   /* nur Bild: mittig, sonst Bild links und Text daneben */
            if (!mittig) { ix = q.left + t->padx / 2 + dn; }
            if (il && b->bild >= 0) ImageList_Draw(il, b->bild, dc, ix, iy, 0);
            if (b->t && *b->t && (!(il && b->bild >= 0) || !mittig)) { int tx = (il && b->bild >= 0) ? ix + t->bildB + 4 : q.left + t->padx / 2 + dn; txt(dc, tx, q.top + (t->bh - 16) / 2 + 1 + dn, b->t, (int)wcslen(b->t), an ? GRAY : BLACK); } }
        ENDP(h, &ps); return 0; }
    case WM_LBUTTONDOWN: if (t) { POINT p = { (short)LOWORD(lp), (short)HIWORD(lp) }; for (int i = 0; i < t->n; i++) { RECT q; tb_rect(t, i, &q); if (!(t->b[i].stil & BTNS_SEP) && (t->b[i].zustand & TBSTATE_ENABLED) && PtInRect(&q, p)) { t->pressed = i; SetCapture(h); InvalidateRect(h, 0, TRUE); break; } } } return 0;
    case WM_LBUTTONUP: if (t && t->pressed >= 0) { int i = t->pressed; t->pressed = -1; ReleaseCapture(); POINT p = { (short)LOWORD(lp), (short)HIWORD(lp) }; RECT q; tb_rect(t, i, &q); InvalidateRect(h, 0, TRUE);
            if (PtInRect(&q, p)) { struct tbb* b = &t->b[i]; if (b->stil & BTNS_CHECK) b->zustand ^= TBSTATE_CHECKED; HWND pa = GetParent(h); if (pa) SendMessageA(pa, WM_COMMAND, MAKEWPARAM(b->id, 0), (LPARAM)h); } } return 0;
    case TB_BUTTONSTRUCTSIZE: case TB_SETBITMAPSIZE: if (t && m == TB_SETBITMAPSIZE) { t->bildB = LOWORD(lp); t->bildH = HIWORD(lp); } return 0;
    case TB_SETBUTTONSIZE: if (t) { t->bw = LOWORD(lp); t->bh = HIWORD(lp); if (t->bw < t->bildB + 7) t->bw = t->bildB + 7; if (t->bh < t->bildH + 6) t->bh = t->bildH + 6; } return TRUE;
    case TB_GETBUTTONSIZE: return t ? MAKELONG(t->bw, t->bh) : 0;
    case TB_BUTTONCOUNT: return t ? t->n : 0;
    case TB_ADDBUTTONSA: case TB_ADDBUTTONSW: case TB_INSERTBUTTONA: case TB_INSERTBUTTONW: if (t && lp) {
            int ein = (m == TB_INSERTBUTTONA || m == TB_INSERTBUTTONW); int cnt = ein ? 1 : (int)wp; int at = ein ? ((int)wp < 0 || (int)wp > t->n ? t->n : (int)wp) : t->n; const TBBUTTON* src = (const TBBUTTON*)lp;
            for (int k = 0; k < cnt && t->n < TBB; k++) { for (int q = t->n; q > at; q--) t->b[q] = t->b[q - 1]; struct tbb* b = &t->b[at]; memset(b, 0, sizeof *b); b->bild = src[k].iBitmap; b->id = src[k].idCommand; b->zustand = src[k].fsState; b->stil = src[k].fsStyle; b->d = src[k].dwData; if (src[k].iString >= 0x10000) { if (m == TB_ADDBUTTONSW || m == TB_INSERTBUTTONW) { const wchar_t* s = (const wchar_t*)src[k].iString; size_t l = wcslen(s); b->t = (wchar_t*)calloc(l + 1, 2); if (b->t) memcpy(b->t, s, l * 2); } else { int nn = MultiByteToWideChar(CP_ACP, 0, (const char*)src[k].iString, -1, 0, 0); b->t = (wchar_t*)calloc((size_t)nn + 1, 2); if (b->t) MultiByteToWideChar(CP_ACP, 0, (const char*)src[k].iString, -1, b->t, nn); } } if (b->stil == TBSTYLE_SEP) b->stil = BTNS_SEP; t->n++; at++; }
            InvalidateRect(h, 0, TRUE); return TRUE; } return FALSE;
    case TB_DELETEBUTTON: if (t && (int)wp < t->n) { free(t->b[wp].t); for (int k = (int)wp; k + 1 < t->n; k++) t->b[k] = t->b[k + 1]; t->n--; InvalidateRect(h, 0, TRUE); return TRUE; } return FALSE;
    case TB_ADDBITMAP: if (t && lp) { TBADDBITMAP* ab = (TBADDBITMAP*)lp; if ((uintptr_t)ab->hInst == (uintptr_t)-1 || !ab->nID) return 0;
            if (!t->il) { t->il = (HIMAGELIST)w95_ImageList_Create(t->bildB, t->bildH, 0, 16, 16); t->ileigen = 1; }
            int a = 16, b2 = 16; ImageList_GetIconSize(t->il, &a, &b2); (void)b2; BITMAP bm; if (!GetObject((HBITMAP)ab->nID, sizeof bm, &bm)) return -1;
            int r = w95_ImageList_AddMasked(t->il, (HBITMAP)ab->nID, RGB(255, 0, 255)); return r; } return -1;
    case TB_SETIMAGELIST: if (t) { HIMAGELIST o = t->il; t->il = (HIMAGELIST)lp; int a, b2; if (t->il && ImageList_GetIconSize(t->il, &a, &b2)) { t->bildB = a; t->bildH = b2; if (t->bw < a + 7) t->bw = a + 7; if (t->bh < b2 + 6) t->bh = b2 + 6; } InvalidateRect(h, 0, TRUE); return (LRESULT)o; } return 0;
    case TB_GETIMAGELIST: return t ? (LRESULT)t->il : 0;
    case TB_SETHOTIMAGELIST: if (t) { HIMAGELIST o = t->ilh; t->ilh = (HIMAGELIST)lp; return (LRESULT)o; } return 0;
    case TB_SETDISABLEDIMAGELIST: if (t) { HIMAGELIST o = t->ild; t->ild = (HIMAGELIST)lp; return (LRESULT)o; } return 0;
    case TB_GETITEMRECT: if (t && (int)wp < t->n && lp) { tb_rect(t, (int)wp, (RECT*)lp); return TRUE; } return FALSE;
    case TB_COMMANDTOINDEX: if (t) for (int i = 0; i < t->n; i++) if (t->b[i].id == (int)wp) return i; return -1;
    case TB_ENABLEBUTTON: case TB_CHECKBUTTON: case TB_HIDEBUTTON: case TB_PRESSBUTTON: case TB_INDETERMINATE: if (t) for (int i = 0; i < t->n; i++) if (t->b[i].id == (int)wp) { BYTE bit = m == TB_ENABLEBUTTON ? TBSTATE_ENABLED : m == TB_CHECKBUTTON ? TBSTATE_CHECKED : m == TB_HIDEBUTTON ? TBSTATE_HIDDEN : m == TB_PRESSBUTTON ? TBSTATE_PRESSED : TBSTATE_INDETERMINATE; if (LOWORD(lp)) t->b[i].zustand |= bit; else t->b[i].zustand &= ~bit; InvalidateRect(h, 0, TRUE); return TRUE; } return FALSE;
    case TB_ISBUTTONENABLED: case TB_ISBUTTONCHECKED: if (t) for (int i = 0; i < t->n; i++) if (t->b[i].id == (int)wp) return (t->b[i].zustand & (m == TB_ISBUTTONENABLED ? TBSTATE_ENABLED : TBSTATE_CHECKED)) != 0; return 0;
    case TB_GETSTATE: if (t) for (int i = 0; i < t->n; i++) if (t->b[i].id == (int)wp) return t->b[i].zustand; return -1;
    case TB_SETSTATE: if (t) for (int i = 0; i < t->n; i++) if (t->b[i].id == (int)wp) { t->b[i].zustand = (BYTE)LOWORD(lp); InvalidateRect(h, 0, TRUE); return TRUE; } return FALSE;
    case TB_AUTOSIZE: if (t) SendMessageA(h, WM_SIZE, 0, 0); return 0;
    case TB_GETBUTTON: if (t && (int)wp < t->n && lp) { TBBUTTON* o = (TBBUTTON*)lp; memset(o, 0, sizeof *o); o->iBitmap = t->b[wp].bild; o->idCommand = t->b[wp].id; o->fsState = t->b[wp].zustand; o->fsStyle = t->b[wp].stil; o->dwData = t->b[wp].d; return TRUE; } return FALSE;
    case TB_GETROWS: return 1;
    case TB_SETPADDING: if (t) { LRESULT o = MAKELONG(t->padx, t->pady); if (LOWORD(lp) != 0xFFFF) t->padx = LOWORD(lp); if (HIWORD(lp) != 0xFFFF) t->pady = HIWORD(lp); InvalidateRect(h, 0, TRUE); return o; } return 0;
    case TB_SETEXTENDEDSTYLE: case TB_GETEXTENDEDSTYLE: case TB_SETINDENT: case TB_SETMAXTEXTROWS: case TB_SETBUTTONWIDTH: case TB_SETTOOLTIPS: case TB_SETPARENT: case TB_GETBITMAP: case TB_LOADIMAGES: case TB_SETDRAWTEXTFLAGS: case TB_SETPRESSEDIMAGELIST: return 0;
    case TB_GETTOOLTIPS: return 0;
    case TB_GETIDEALSIZE: if (t && lp) { SIZE* z = (SIZE*)lp; if (!wp) { RECT q = { 0, 0, 0, 0 }; if (t->n) tb_rect(t, t->n - 1, &q); z->cx = q.right + 2; } else z->cy = t->bh + 4; return TRUE; } return FALSE;
    case TB_GETRECT: if (t && lp) for (int i = 0; i < t->n; i++) if (t->b[i].id == (int)wp) { tb_rect(t, i, (RECT*)lp); return TRUE; } return FALSE;
    case TB_GETPADDING: return t ? MAKELONG(t->padx, t->pady) : 0;
    case TB_GETMAXSIZE: if (t && lp) { SIZE* z = (SIZE*)lp; RECT q = { 0, 0, 0, 0 }; if (t->n) tb_rect(t, t->n - 1, &q); z->cx = q.right + 2; z->cy = t->bh + 4; return TRUE; } return FALSE;
    case WM_GETFONT: case WM_SETFONT: return DefWindowProcA(h, m, wp, lp);   /* Schrift merkt sich der Kern (DefWindowProc) */
    }
    return DefWindowProcW(h, m, wp, lp);
}

/* ───── Rebar: Baender, die jeweils ein Kindfenster tragen ───── */
#define RBN 16
struct rband { HWND kind; int cx, cymin, cyidealer; UINT stil; LPARAM p; };
struct rbc { int n; struct rband b[RBN]; };
static int rb_bh(struct rband* b) { int bh = b->cymin > 0 ? b->cymin : 24; if (b->kind) { char cn[40]; if (GetClassNameA(b->kind, cn, sizeof cn) && !lstrcmpiA(cn, "ToolbarWindow32")) { int p = HIWORD(SendMessageA(b->kind, TB_GETBUTTONSIZE, 0, 0)) + 4; if (p > bh) bh = p; } } return bh; }
static void rb_layout(HWND h, struct rbc* r) { RECT cr; GetClientRect(h, &cr); int y = 0, x = 0, zeile = 0;
    for (int i = 0; i < r->n; i++) { struct rband* b = &r->b[i]; int bh = rb_bh(b); if (b->stil & RBBS_BREAK && i) { y += zeile; x = 0; zeile = 0; } int w = b->cx > 0 ? b->cx : cr.right - x; if (i == r->n - 1 || (r->b[i + 1].stil & RBBS_BREAK)) w = cr.right - x; if (w < 10) w = 10;
        if (b->kind) SetWindowPos(b->kind, 0, x + 1, y + 1, w - 2, bh, SWP_NOZORDER | SWP_NOACTIVATE); if (b->kind) InvalidateRect(b->kind, 0, TRUE); x += w; if (bh + 2 > zeile) zeile = bh + 2; }
    (void)zeile; }
static int rb_hoehe(struct rbc* r) { int y = 0, zeile = 0; for (int i = 0; i < r->n; i++) { int bh = rb_bh(&r->b[i]) + 2; if ((r->b[i].stil & RBBS_BREAK) && i) { y += zeile; zeile = 0; } if (bh > zeile) zeile = bh; } return y + zeile; }
static LRESULT CALLBACK rb_proc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    DRUCKEN(rb_proc)
    struct cc* c = cc_hol(h); struct rbc* r = c ? (struct rbc*)c->d : 0;
    switch (m) {
    case WM_NCCREATE: c = cc_neu(h, 4, sizeof(struct rbc)); if (c) SetWindowLongPtrW(h, GWL_STYLE, GetWindowLongPtrW(h, GWL_STYLE) | WS_CLIPCHILDREN); return c != 0;
    case WM_NCDESTROY: cc_weg(h); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_SIZE: { HWND p = GetParent(h); RECT pr; if (p && r && GetClientRect(p, &pr)) SetWindowPos(h, 0, 0, 0, pr.right, rb_hoehe(r), SWP_NOZORDER | SWP_NOMOVE | SWP_NOACTIVATE); if (r) rb_layout(h, r); InvalidateRect(h, 0, TRUE); return 0; }
    case WM_PAINT: { PAINTSTRUCT ps; HDC dc = BEGINP(h, &ps); RECT q; GetClientRect(h, &q); fl(dc, 0, 0, q.right, q.bottom, FACE); ENDP(h, &ps); if (r && !pdc) for (int k = 0; k < r->n; k++) if (r->b[k].kind) InvalidateRect(r->b[k].kind, 0, TRUE); return 0; }
    case RB_INSERTBANDA: case RB_INSERTBANDW: if (r && lp && r->n < RBN) { REBARBANDINFOW* i = (REBARBANDINFOW*)lp; int at = (int)wp < 0 || (int)wp > r->n ? r->n : (int)wp; for (int k = r->n; k > at; k--) r->b[k] = r->b[k - 1];
            struct rband* b = &r->b[at]; memset(b, 0, sizeof *b); if (i->fMask & RBBIM_CHILD) b->kind = i->hwndChild; if (i->fMask & RBBIM_SIZE) b->cx = i->cx; if (i->fMask & RBBIM_CHILDSIZE) { b->cymin = i->cyMinChild; b->cyidealer = i->cyIntegral; } if (i->fMask & RBBIM_STYLE) b->stil = i->fStyle; if (i->fMask & RBBIM_LPARAM) b->p = i->lParam; r->n++;
            rb_layout(h, r); SendMessageA(h, WM_SIZE, 0, 0); return TRUE; } return FALSE;
    case RB_DELETEBAND: if (r && (int)wp < r->n) { for (int k = (int)wp; k + 1 < r->n; k++) r->b[k] = r->b[k + 1]; r->n--; return TRUE; } return FALSE;
    case RB_GETBANDCOUNT: return r ? r->n : 0;
    case RB_GETBARHEIGHT: return r ? rb_hoehe(r) : 0;
    case RB_GETROWCOUNT: return 1;
    case RB_SETBANDINFOA: case RB_SETBANDINFOW: if (r && (int)wp < r->n && lp) { REBARBANDINFOW* i = (REBARBANDINFOW*)lp; struct rband* b = &r->b[wp]; if (i->fMask & RBBIM_CHILD) b->kind = i->hwndChild; if (i->fMask & RBBIM_SIZE) b->cx = i->cx; if (i->fMask & RBBIM_CHILDSIZE) b->cymin = i->cyMinChild; if (i->fMask & RBBIM_STYLE) b->stil = i->fStyle; rb_layout(h, r); return TRUE; } return FALSE;
    case RB_GETBANDINFOA: case RB_GETBANDINFOW: if (r && (int)wp < r->n && lp) { REBARBANDINFOW* i = (REBARBANDINFOW*)lp; struct rband* b = &r->b[wp]; i->hwndChild = b->kind; i->cx = b->cx; i->cyMinChild = b->cymin; i->fStyle = b->stil; i->lParam = b->p; return TRUE; } return FALSE;
    case RB_GETRECT: if (r && (int)wp < r->n && lp) { GetClientRect(h, (RECT*)lp); return TRUE; } return FALSE;
    case RB_SETBARINFO: case RB_SETPARENT: case RB_SETTOOLTIPS: case RB_SETBKCOLOR: case RB_SETTEXTCOLOR: case RB_SHOWBAND: case RB_MINIMIZEBAND: case RB_MAXIMIZEBAND: case RB_SETWINDOWTHEME: return TRUE;
    case RB_IDTOINDEX: return -1; case RB_HITTEST: return -1;
    case RB_GETBARINFO: return TRUE;
    }
    return DefWindowProcW(h, m, wp, lp);
}

/* ───── Fortschrittsbalken ───── */
struct prog { int lo, hi, pos, schritt; COLORREF bk, bar; };
static LRESULT CALLBACK pg_proc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    DRUCKEN(pg_proc)
    struct cc* c = cc_hol(h); struct prog* p = c ? (struct prog*)c->d : 0;
    switch (m) {
    case WM_NCCREATE: c = cc_neu(h, 5, sizeof(struct prog)); if (c) { p = c->d; p->hi = 100; p->schritt = 10; p->bk = CLR_DEFAULT; p->bar = CLR_DEFAULT; } return c != 0;
    case WM_NCDESTROY: cc_weg(h); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: { PAINTSTRUCT ps; HDC dc = BEGINP(h, &ps); RECT r; GetClientRect(h, &r); fl(dc, 0, 0, r.right, r.bottom, p && p->bk != CLR_DEFAULT ? p->bk : FACE); versenkt(dc, 0, 0, r.right, r.bottom);
        if (p && p->hi > p->lo) { int w = (int)((long long)(r.right - 4) * (p->pos - p->lo) / (p->hi - p->lo)); for (int x = 2; x < 2 + w; x += 10) fl(dc, x, 2, x + 8 < 2 + w ? x + 8 : 2 + w, r.bottom - 2, p->bar != CLR_DEFAULT ? p->bar : RGB(0, 0, 128)); }
        ENDP(h, &ps); return 0; }
    case PBM_SETRANGE: if (p) { p->lo = LOWORD(lp); p->hi = HIWORD(lp); InvalidateRect(h, 0, TRUE); } return 0;
    case PBM_SETRANGE32: if (p) { p->lo = (int)wp; p->hi = (int)lp; InvalidateRect(h, 0, TRUE); } return 0;
    case PBM_SETPOS: if (p) { int o = p->pos; p->pos = (int)wp; InvalidateRect(h, 0, TRUE); return o; } return 0;
    case PBM_DELTAPOS: if (p) { int o = p->pos; p->pos += (int)wp; InvalidateRect(h, 0, TRUE); return o; } return 0;
    case PBM_SETSTEP: if (p) { int o = p->schritt; p->schritt = (int)wp; return o; } return 10;
    case PBM_STEPIT: if (p) { int o = p->pos; p->pos += p->schritt; if (p->pos > p->hi) p->pos = p->lo; InvalidateRect(h, 0, TRUE); return o; } return 0;
    case PBM_GETPOS: return p ? p->pos : 0;
    case PBM_SETBARCOLOR: if (p) { p->bar = (COLORREF)lp; InvalidateRect(h, 0, TRUE); } return 0;
    case PBM_SETBKCOLOR: if (p) { p->bk = (COLORREF)lp; InvalidateRect(h, 0, TRUE); } return 0;
    }
    return DefWindowProcW(h, m, wp, lp);
}

/* ───── Quick-Info (nie sichtbar) und Platzhalter ───── */
static LRESULT CALLBACK tt_proc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    DRUCKEN(tt_proc)
    switch (m) {
    case WM_NCCREATE: return 1;
    case TTM_ADDTOOLA: case TTM_ADDTOOLW: case TTM_SETMAXTIPWIDTH: case TTM_ACTIVATE: case TTM_SETDELAYTIME: case TTM_SETTOOLINFOA: case TTM_SETTOOLINFOW: case TTM_UPDATETIPTEXTA: case TTM_UPDATETIPTEXTW: case TTM_DELTOOLA: case TTM_DELTOOLW: case TTM_NEWTOOLRECTA: case TTM_NEWTOOLRECTW: case TTM_TRACKACTIVATE: case TTM_TRACKPOSITION: case TTM_POP: case TTM_POPUP: return 1;
    case TTM_GETTOOLCOUNT: return 0;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: { PAINTSTRUCT ps; BEGINP(h, &ps); ENDP(h, &ps); return 0; }
    }
    return DefWindowProcW(h, m, wp, lp);
}
static LRESULT CALLBACK stub_proc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    DRUCKEN(stub_proc)
    switch (m) {
    case WM_NCCREATE: return 1;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: { PAINTSTRUCT ps; HDC dc = BEGINP(h, &ps); RECT r; GetClientRect(h, &r); fl(dc, 0, 0, r.right, r.bottom, WHITE); versenkt(dc, 0, 0, r.right, r.bottom); ENDP(h, &ps); return 0; }
    case TVM_GETCOUNT: case LVM_GETITEMCOUNT: case TVM_GETNEXTITEM: case LVM_GETNEXTITEM: return 0;
    case WM_GETDLGCODE: return DLGC_WANTARROWS;
    }
    if (m >= WM_USER) return 0;
    return DefWindowProcW(h, m, wp, lp);
}

static int gl(const char* a, const char* b) { for (; *a && *b; a++, b++) { char x = *a, y = *b; if (x >= 'A' && x <= 'Z') x += 32; if (y >= 'A' && y <= 'Z') y += 32; if (x != y) return 0; } return !*a && !*b; }
WNDPROC w95k_klasse4(const char* name);
WNDPROC w95k_klasse3(const char* name) {
    { WNDPROC p4 = w95k_klasse4(name); if (p4) return p4; }
    if (gl(name, "msctls_statusbar32")) return sb_proc; if (gl(name, "SysTabControl32")) return tab_proc; if (gl(name, "ToolbarWindow32")) return tb_proc;
    if (gl(name, "ReBarWindow32")) return rb_proc; if (gl(name, "msctls_progress32")) return pg_proc; if (gl(name, "tooltips_class32")) return tt_proc;
    if (gl(name, "msctls_trackbar32") || gl(name, "msctls_updown32") || gl(name, "SysListView32") || gl(name, "SysTreeView32") || gl(name, "SysHeader32") || gl(name, "SysAnimate32") || gl(name, "SysDateTimePick32") || gl(name, "SysMonthCal32") || gl(name, "SysLink") || gl(name, "msctls_hotkey32")) return stub_proc;
    return 0;
}
