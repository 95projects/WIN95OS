/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Windows-Laufzeit, Stufe 3: gdi32 — Zeichnen auf Fensterflaechen und Speicher-Bitmaps (eigene Software-Rasterung, Schrift 8x16). */
#include "windows_gui.h"
#include "task.h"
#include "timer.h"
#include "string.h"
#include "serial.h"
#include "smp_lock.h"
#include "heap.h"
#include "wm.h"
#include "framebuffer.h"
#include "font.h"

#define A(n) { #n, f_##n, 0 }
#define AL(n, fn) { #n, fn, 0 }
#define P9  (*(uint64_t*)(f->rsp + 0x48))
#define P10 (*(uint64_t*)(f->rsp + 0x50))
#define P11 (*(uint64_t*)(f->rsp + 0x58))
#define P12 (*(uint64_t*)(f->rsp + 0x60))
static int wl(struct w_proz* w, uint64_t p, uint64_t n) { return w_uok(w, p, n); }

static const uint32_t syscol[32] = {
    0xC0C0C0, 0x008080, 0x000080, 0x808080, 0xC0C0C0, 0xFFFFFF, 0x000000, 0x000000, 0x000000, 0xFFFFFF, 0xC0C0C0, 0xC0C0C0, 0x808080, 0x000080, 0xFFFFFF, 0xC0C0C0,
    0x808080, 0x808080, 0x000000, 0xC0C0C0, 0xFFFFFF, 0x000000, 0xC0C0C0, 0x000000, 0xFFFFE1, 0xC0C0C0, 0x0000FF, 0x000080, 0x1084D0, 0x000080, 0xC0C0C0, 0xC0C0C0 };
uint32_t gdi_syscolor(int i) { return i >= 0 && i < 32 ? syscol[i] : 0; }
uint32_t gdi_rgb(uint32_t c) { return ((c & 0xFF) << 16) | (c & 0xFF00) | ((c >> 16) & 0xFF); }
static uint32_t colorref(uint32_t rgb) { return gdi_rgb(rgb); }
static uint32_t raw(uint32_t rgb) { if (!fb_get_swap_rb()) return rgb & 0xFFFFFF; return ((rgb & 0xFF) << 16) | (rgb & 0xFF00) | ((rgb >> 16) & 0xFF); }
static uint64_t hobj(int i) { return GW_HOBJ0 + (uint64_t)i * 8; }
static struct gobj* obj_von(struct w_gui* g, uint64_t h) { if (h < GW_HOBJ0 || (h - GW_HOBJ0) % 8) return 0; uint64_t i = (h - GW_HOBJ0) / 8; if (i >= GW_MAXOBJ || g->obj[i].kind == GO_FREI) return 0; return &g->obj[i]; }
static int obj_neu(struct w_gui* g, int kind) { for (int i = 40; i < GW_MAXOBJ; i++) if (g->obj[i].kind == GO_FREI) { memset(&g->obj[i], 0, sizeof g->obj[i]); g->obj[i].kind = kind; return i; } return -1; }
extern int linux_seriell_spiegeln;
static __attribute__((noinline)) struct gdc* dc_von(struct w_gui* g, uint64_t h) { if (!g || h < GW_HDC0 || (h - GW_HDC0) % 8) return 0; uint64_t i = (h - GW_HDC0) / 8; if (i >= GW_MAXDC || !g->dc[i].used) return 0;
    return &g->dc[i]; }

void gdi_init(struct w_gui* g) {
    static const uint32_t bc[5] = { 0xFFFFFF, 0xC0C0C0, 0x808080, 0x404040, 0x000000 };
    for (int i = 0; i < 5; i++) { g->obj[i].kind = GO_BRUSH; g->obj[i].stock = 1; g->obj[i].color = bc[i]; }
    g->obj[5].kind = GO_BRUSH; g->obj[5].stock = 1; g->obj[5].null_ = 1;
    g->obj[6].kind = GO_PEN; g->obj[6].stock = 1; g->obj[6].color = 0xFFFFFF; g->obj[6].width = 1;
    g->obj[7].kind = GO_PEN; g->obj[7].stock = 1; g->obj[7].color = 0; g->obj[7].width = 1;
    g->obj[8].kind = GO_PEN; g->obj[8].stock = 1; g->obj[8].null_ = 1;
    for (int i = 10; i <= 17; i++) { g->obj[i].kind = GO_FONT; g->obj[i].stock = 1; g->obj[i].fh = 16; g->obj[i].fscale = 1; g->obj[i].fixed = (i == 10 || i == 11 || i == 16); }
    g->obj[18].kind = GO_BRUSH; g->obj[18].stock = 1; g->obj[18].color = 0xFFFFFF;
    g->obj[19].kind = GO_PEN; g->obj[19].stock = 1; g->obj[19].color = 0; g->obj[19].width = 1;
    g->obj[20].kind = GO_BITMAP; g->obj[20].stock = 1; g->obj[20].bw = 1; g->obj[20].bh = 1; g->obj[20].bpp = 32; g->obj[20].stride = 4; g->obj[20].bits = 0;
    g->stock_ok = 1;
}

/* ───── Zeichenflaeche eines DCs ───── */
int gdi_dc_fenster(struct w_proz* w, struct w_gui* g, int wnd, int paint) {
    (void)w; int d = -1; for (int i = 0; i < GW_MAXDC; i++) if (!g->dc[i].used) { d = i; break; }
    if (d < 0) return -1;
    struct gdc* c = &g->dc[d]; memset(c, 0, sizeof *c);
    c->used = 1; c->win = wnd; c->pen = 7; c->brush = 0; c->font = 13; c->bmp = wnd < 0 ? 20 : -1; c->textc = 0; c->bkc = 0xFFFFFF; c->bkmode = 2; c->rop2 = 13; c->mapmode = 1; c->paint = paint; c->stretch = 1;
    if (wnd >= 0) {
        int cur = wnd, ox = 0, oy = 0; while (g->wnd[cur].parent >= 0) { ox += g->wnd[cur].x; oy += g->wnd[cur].y; cur = g->wnd[cur].parent; }
        if (g->wnd[wnd].style & 0x02000000u) for (int k = 0; k < GW_MAXWND && c->nex < 16; k++) {   /* WS_CLIPCHILDREN: Kindfenster aussparen */
            struct gwnd* ch = &g->wnd[k]; if (!ch->used || ch->parent != wnd || !ch->visible || ch->w <= 0 || ch->h <= 0) continue;
            int* e = c->ex[c->nex++]; e[0] = ox + ch->x; e[1] = oy + ch->y; e[2] = ox + ch->x + ch->w; e[3] = oy + ch->y + ch->h; }
        c->offx = ox; c->offy = oy; c->hasclip = 1; c->cl = ox; c->ct = oy; c->cr = ox + g->wnd[wnd].cw; c->cb = oy + g->wnd[wnd].ch;
    }
    return d;
}
/* DC auf ein Fenster eines anderen Prozesses (GetDC mit fremdem Fenster-Handle): gezeichnet wird in dessen Fensterbild.
 * Chromium zeichnet bei Software-Darstellung im GPU-Prozess direkt in das Fenster des Hauptprozesses. */
int gdi_dc_fremd(struct w_gui* g, int wm, int ox, int oy, int cw, int ch) {
    int d = gdi_dc_fenster(0, g, -1, 0); if (d < 0) return -1;
    struct gdc* c = &g->dc[d]; c->win = -2; c->bmp = -1; c->fwm1 = wm + 1;
    c->offx = ox; c->offy = oy; c->hasclip = 1; c->cl = ox; c->ct = oy; c->cr = ox + cw; c->cb = oy + ch;
    return d;
}
void gdi_dc_frei(struct w_gui* g, int dc) { g->dc[dc].used = 0; }
int gdi_surf(struct w_proz* w, struct w_gui* g, int dci, struct gsurf* s) {
    (void)w; struct gdc* c = &g->dc[dci]; memset(s, 0, sizeof *s);
    if (c->bmp >= 0) {
        struct gobj* b = &g->obj[c->bmp]; if (!b->bits) return 0;
        s->bytes = (uint8_t*)b->bits; s->bpp = b->bpp; s->stride = b->stride; s->topdown = b->topdown; s->w = b->bw; s->h = b->bh; return 1;
    }
    if (c->fwm1) { uint32_t pw, ph; uint32_t* p = gui_w_puffer(c->fwm1 - 1, &pw, &ph); if (!p) return 0; s->px = p; s->w = (int)pw; s->h = (int)ph; s->stride_px = (int)pw; s->win_raw = 1; s->bpp = 32; return 1; }
    if (c->win < 0 || c->win >= GW_MAXWND || !gui_kette_sichtbar(g, c->win)) return 0;
    int top = c->win; while (g->wnd[top].parent >= 0) top = g->wnd[top].parent;
    if (g->wnd[top].wm < 0) return 0;
    uint32_t pw, ph; uint32_t* p = gui_w_puffer(g->wnd[top].wm, &pw, &ph); if (!p) return 0;
    s->px = p; s->w = (int)pw; s->h = (int)ph; s->stride_px = (int)pw; s->win_raw = 1; s->bpp = 32; return 1;
}
int gui_kette_sichtbar(struct w_gui* g, int i) {
    int n = 0; while (i >= 0 && i < GW_MAXWND && n++ <= GW_MAXWND) { if (!g->wnd[i].used || !g->wnd[i].visible) return 0; i = g->wnd[i].parent; }
    return i < 0;
}
void gdi_fertig(struct w_proz* w, struct w_gui* g, int dci) {
    (void)w; if (dci < 0 || dci >= GW_MAXDC) return; struct gdc* c = &g->dc[dci];
    if (c->fwm1) { gui_w_fertig(c->fwm1 - 1); return; }
    if (c->win < 0 || c->bmp >= 0) return;
    int top = c->win; int n = 0;
    if (top >= GW_MAXWND) return;
    while (g->wnd[top].parent >= 0 && g->wnd[top].parent < GW_MAXWND && n++ < GW_MAXWND) top = g->wnd[top].parent;
    if (g->wnd[top].wm >= 0) gui_w_fertig(g->wnd[top].wm);
}
static uint32_t* rowp(struct gsurf* s, int y) { int ry = (!s->win_raw && !s->topdown) ? s->h - 1 - y : y; return (uint32_t*)(s->win_raw ? (uint8_t*)(s->px + (size_t)ry * s->stride_px) : s->bytes + (size_t)ry * s->stride); }
static uint32_t get(struct gsurf* s, int x, int y) {
    if (x < 0 || y < 0 || x >= s->w || y >= s->h) return 0;
    if (s->win_raw) { uint32_t v = rowp(s, y)[x]; return fb_get_swap_rb() ? raw(v) : (v & 0xFFFFFF); }
    uint8_t* r = (uint8_t*)rowp(s, y);
    if (s->bpp == 32) return ((uint32_t*)r)[x] & 0xFFFFFF;
    if (s->bpp == 24) return r[x * 3] | (r[x * 3 + 1] << 8) | (r[x * 3 + 2] << 16);
    return 0;
}
static void put(struct gsurf* s, int x, int y, uint32_t rgb) {
    if (x < 0 || y < 0 || x >= s->w || y >= s->h) return;
    if (s->win_raw) { rowp(s, y)[x] = raw(rgb); return; }
    uint8_t* r = (uint8_t*)rowp(s, y);
    if (s->bpp == 32) ((uint32_t*)r)[x] = rgb & 0xFFFFFF;
    else if (s->bpp == 24) { r[x * 3] = (uint8_t)rgb; r[x * 3 + 1] = (uint8_t)(rgb >> 8); r[x * 3 + 2] = (uint8_t)(rgb >> 16); }
}
struct ctx { struct w_proz* w; struct w_gui* g; struct gdc* c; int dci; struct gsurf s; int ok; };
static int ctx_neu(struct w_proz* w, uint64_t hdc, struct ctx* x) {
    x->w = w; x->g = w->gui; x->c = dc_von(x->g, hdc); x->ok = 0; if (!x->c) { w_fehler(w, 6); return 0; }
    x->dci = (int)(x->c - x->g->dc); x->ok = gdi_surf(w, x->g, x->dci, &x->s); return 1;
}
/* Geraetekoordinaten (nach Ursprung) mit Beschneidung */
static void pset(struct ctx* x, int dx, int dy, uint32_t rgb) {
    struct gdc* c = x->c; if (c->hasclip && (dx < c->cl || dy < c->ct || dx >= c->cr || dy >= c->cb)) return;
    for (int k = 0; k < c->nex; k++) if (dx >= c->ex[k][0] && dy >= c->ex[k][1] && dx < c->ex[k][2] && dy < c->ex[k][3]) return;
    put(&x->s, dx, dy, rgb);
}
static void frect1(struct ctx* x, int l, int t, int r, int b, uint32_t rgb) {
    struct gdc* c = x->c; if (c->hasclip) { if (l < c->cl) l = c->cl; if (t < c->ct) t = c->ct; if (r > c->cr) r = c->cr; if (b > c->cb) b = c->cb; }
    if (l < 0) l = 0; if (t < 0) t = 0; if (r > x->s.w) r = x->s.w; if (b > x->s.h) b = x->s.h; if (l >= r || t >= b) return;
    uint32_t rw = x->s.win_raw ? raw(rgb) : (rgb & 0xFFFFFF);
    for (int y = t; y < b; y++) {
        if (x->s.win_raw || x->s.bpp == 32) { uint32_t* rp = rowp(&x->s, y); for (int i = l; i < r; i++) rp[i] = rw; }
        else for (int i = l; i < r; i++) put(&x->s, i, y, rgb);
    }
}
static void frect_ex(struct ctx* x, int l, int t, int r, int b, uint32_t rgb, int k) {
    struct gdc* c = x->c; if (l >= r || t >= b) return;
    for (; k < c->nex; k++) { int* e = c->ex[k]; if (e[0] >= r || e[2] <= l || e[1] >= b || e[3] <= t) continue;
        if (t < e[1]) frect_ex(x, l, t, r, e[1], rgb, k + 1); if (b > e[3]) frect_ex(x, l, e[3], r, b, rgb, k + 1);
        int ct = t < e[1] ? e[1] : t, cb = b > e[3] ? e[3] : b;
        if (l < e[0]) frect_ex(x, l, ct, e[0], cb, rgb, k + 1); if (r > e[2]) frect_ex(x, e[2], ct, r, cb, rgb, k + 1);
        return; }
    frect1(x, l, t, r, b, rgb);
}
static void frect(struct ctx* x, int l, int t, int r, int b, uint32_t rgb) {   /* Geraetekoordinaten, [l,r) x [t,b) */
    if (x->c->nex) frect_ex(x, l, t, r, b, rgb, 0); else frect1(x, l, t, r, b, rgb);
}
static void ptd(struct ctx* x, int *px, int *py) { *px += x->c->orgx + x->c->offx; *py += x->c->orgy + x->c->offy; }
static uint32_t brush_rgb(struct ctx* x, int* none) { struct gobj* b = &x->g->obj[x->c->brush]; *none = b->null_; return b->color; }
static uint32_t pen_rgb(struct ctx* x, int* none, int* wd) { struct gobj* p = &x->g->obj[x->c->pen]; *none = p->null_ || p->style == 5; *wd = p->width ? (int)p->width : 1; return p->color; }

/* ───── Linien ───── */
static void linie(struct ctx* x, int x0, int y0, int x1, int y1, uint32_t rgb, int wd) {
    int dx = x1 > x0 ? x1 - x0 : x0 - x1, dy = y1 > y0 ? y1 - y0 : y0 - y1, sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1, e = dx - dy;
    for (int g = 0; g < 20000; g++) {
        if (wd <= 1) pset(x, x0, y0, rgb); else frect(x, x0 - wd / 2, y0 - wd / 2, x0 - wd / 2 + wd, y0 - wd / 2 + wd, rgb);
        if (x0 == x1 && y0 == y1) break; int e2 = 2 * e; if (e2 > -dy) { e -= dy; x0 += sx; } if (e2 < dx) { e += dx; y0 += sy; }
    }
}
static uint64_t f_MoveToEx(struct w_proz* w, struct interrupt_frame* f) { struct ctx x; if (!ctx_neu(w, P1, &x)) return 0; if (P4 && wl(w, P4, 8)) { ((int32_t*)P4)[0] = x.c->cx; ((int32_t*)P4)[1] = x.c->cy; } x.c->cx = (int)P2; x.c->cy = (int)P3; return 1; }
static uint64_t f_LineTo(struct w_proz* w, struct interrupt_frame* f) {
    struct ctx x; if (!ctx_neu(w, P1, &x) || !x.ok) return 0; int no, wd; uint32_t c = pen_rgb(&x, &no, &wd);
    if (!no) { int ax = x.c->cx, ay = x.c->cy, bx = (int)P2, by = (int)P3; ptd(&x, &ax, &ay); ptd(&x, &bx, &by); linie(&x, ax, ay, bx, by, c, wd); }
    x.c->cx = (int)P2; x.c->cy = (int)P3; return 1;
}
static uint64_t f_Polyline(struct w_proz* w, struct interrupt_frame* f) {
    struct ctx x; if (!ctx_neu(w, P1, &x) || !x.ok || !wl(w, P2, P3 * 8)) return 0; int no, wd; uint32_t c = pen_rgb(&x, &no, &wd); if (no) return 1;
    int32_t* p = (int32_t*)P2; for (int i = 1; i < (int)P3; i++) { int ax = p[(i - 1) * 2], ay = p[(i - 1) * 2 + 1], bx = p[i * 2], by = p[i * 2 + 1]; ptd(&x, &ax, &ay); ptd(&x, &bx, &by); linie(&x, ax, ay, bx, by, c, wd); } return 1;
}
static void rahmen(struct ctx* x, int l, int t, int r, int b, uint32_t rgb, int wd) {
    for (int k = 0; k < wd; k++) { frect(x, l + k, t + k, r - k, t + k + 1, rgb); frect(x, l + k, b - 1 - k, r - k, b - k, rgb); frect(x, l + k, t + k, l + k + 1, b - k, rgb); frect(x, r - 1 - k, t + k, r - k, b - k, rgb); }
}
static uint64_t f_Rectangle(struct w_proz* w, struct interrupt_frame* f) {
    struct ctx x; if (!ctx_neu(w, P1, &x) || !x.ok) return 0; int l = (int)P2, t = (int)P3, r = (int)P4, b = (int)P5; int l2 = l, t2 = t, r2 = r, b2 = b; ptd(&x, &l, &t); ptd(&x, &r, &b); (void)l2; (void)t2; (void)r2; (void)b2;
    int nb, np, wd; uint32_t bc = brush_rgb(&x, &nb), pc = pen_rgb(&x, &np, &wd);
    if (!nb) frect(&x, l, t, r, b, bc); if (!np) rahmen(&x, l, t, r, b, pc, wd); return 1;
}
static uint64_t f_RoundRect(struct w_proz* w, struct interrupt_frame* f) { return f_Rectangle(w, f); }
static unsigned isqrt_(unsigned long v) { unsigned long r = 0, b = 1UL << 30; while (b > v) b >>= 2; while (b) { if (v >= r + b) { v -= r + b; r = (r >> 1) + b; } else r >>= 1; b >>= 2; } return (unsigned)r; }
static uint64_t f_Ellipse(struct w_proz* w, struct interrupt_frame* f) {
    struct ctx x; if (!ctx_neu(w, P1, &x) || !x.ok) return 0; int l = (int)P2, t = (int)P3, r = (int)P4, b = (int)P5; ptd(&x, &l, &t); ptd(&x, &r, &b);
    int nb, np, wd; uint32_t bc = brush_rgb(&x, &nb), pc = pen_rgb(&x, &np, &wd);
    long a = (r - l), hh = (b - t); if (a <= 0 || hh <= 0) return 1; long cx2 = l + r, cy2 = t + b;   /* doppelte Mitte */
    int py = -1000000, pxl = 0, pxr = 0;
    for (int y = t; y < b; y++) {
        long dy2 = 2 * y + 1 - cy2; long num = (long)hh * hh - dy2 * dy2; if (num < 0) num = 0;
        long half = (long)isqrt_((unsigned long)(num)) * a / (hh ? hh : 1);   /* Halbbreite*2 */
        int xl = (int)((cx2 - half) / 2), xr = (int)((cx2 + half + 1) / 2);
        if (!nb) frect(&x, xl, y, xr, y + 1, bc);
        if (!np) { frect(&x, xl, y, xl + wd, y + 1, pc); frect(&x, xr - wd, y, xr, y + 1, pc); if (y == t || y == b - 1) frect(&x, xl, y, xr, y + 1, pc); else if (py >= 0) { int a1 = xl < pxl ? xl : pxl, a2 = xl < pxl ? pxl : xl; frect(&x, a1, y, a2 + 1, y + 1, pc); a1 = xr < pxr ? xr : pxr; a2 = xr < pxr ? pxr : xr; frect(&x, a1 - 1, y, a2, y + 1, pc); } }
        py = y; pxl = xl; pxr = xr;
    }
    return 1;
}
static uint64_t f_Polygon(struct w_proz* w, struct interrupt_frame* f) {
    struct ctx x; if (!ctx_neu(w, P1, &x) || !x.ok || (int)P3 < 2 || !wl(w, P2, P3 * 8)) return 0; int n = (int)P3; if (n > 256) n = 256;
    int32_t* p = (int32_t*)P2; int px[256], py[256]; int ymin = 1 << 30, ymax = -(1 << 30);
    for (int i = 0; i < n; i++) { px[i] = p[i * 2]; py[i] = p[i * 2 + 1]; ptd(&x, &px[i], &py[i]); if (py[i] < ymin) ymin = py[i]; if (py[i] > ymax) ymax = py[i]; }
    int nb, np, wd; uint32_t bc = brush_rgb(&x, &nb), pc = pen_rgb(&x, &np, &wd);
    if (!nb) for (int y = ymin; y <= ymax; y++) {
        int xs[64], k = 0;
        for (int i = 0; i < n && k < 64; i++) { int j = (i + 1) % n; int y0 = py[i], y1 = py[j]; if (y0 == y1) continue; if ((y >= y0 && y < y1) || (y >= y1 && y < y0)) xs[k++] = px[i] + (int)((long)(y - y0) * (px[j] - px[i]) / (y1 - y0)); }
        for (int a = 1; a < k; a++) { int v = xs[a], b = a - 1; while (b >= 0 && xs[b] > v) { xs[b + 1] = xs[b]; b--; } xs[b + 1] = v; }
        for (int a = 0; a + 1 < k; a += 2) frect(&x, xs[a], y, xs[a + 1], y + 1, bc);
    }
    if (!np) for (int i = 0; i < n; i++) { int j = (i + 1) % n; linie(&x, px[i], py[i], px[j], py[j], pc, wd); }
    return 1;
}

/* ───── Flaechen ───── */
static uint32_t pinsel_farbe(struct w_gui* g, uint64_t hbr, int* ok_) {
    *ok_ = 1; if (hbr <= 32) return hbr ? syscol[hbr - 1] : 0;
    struct gobj* b = obj_von(g, hbr); if (!b || b->kind != GO_BRUSH || b->null_) { *ok_ = 0; return 0; } return b->color;
}
void gdi_fill_syscolor_brush(struct w_proz* w, struct w_gui* g, int dc, uint64_t hbr, int l, int t, int r, int b) {
    int ok_; uint32_t c = pinsel_farbe(g, hbr, &ok_); if (!ok_) return;
    struct ctx x; x.w = w; x.g = g; x.c = &g->dc[dc]; x.dci = dc; x.ok = gdi_surf(w, g, dc, &x.s); if (!x.ok) return;
    ptd(&x, &l, &t); ptd(&x, &r, &b); frect(&x, l, t, r, b, c);
}
static uint64_t f_FillRect(struct w_proz* w, struct interrupt_frame* f) {   /* (hdc, rect*, hbrush) */
    struct ctx x; if (!ctx_neu(w, P1, &x) || !x.ok || !wl(w, P2, 16)) return 0; int ok_; uint32_t c = pinsel_farbe(x.g, P3, &ok_); if (!ok_) return 1;
    int32_t* r = (int32_t*)P2; int l = r[0], t = r[1], rr = r[2], b = r[3]; ptd(&x, &l, &t); ptd(&x, &rr, &b); frect(&x, l, t, rr, b, c); return 1;
}
static uint64_t f_FrameRect(struct w_proz* w, struct interrupt_frame* f) {
    struct ctx x; if (!ctx_neu(w, P1, &x) || !x.ok || !wl(w, P2, 16)) return 0; int ok_; uint32_t c = pinsel_farbe(x.g, P3, &ok_); if (!ok_) return 1;
    int32_t* r = (int32_t*)P2; int l = r[0], t = r[1], rr = r[2], b = r[3]; ptd(&x, &l, &t); ptd(&x, &rr, &b); rahmen(&x, l, t, rr, b, c, 1); return 1;
}
static uint64_t f_InvertRect(struct w_proz* w, struct interrupt_frame* f) {
    struct ctx x; if (!ctx_neu(w, P1, &x) || !x.ok || !wl(w, P2, 16)) return 0; int32_t* r = (int32_t*)P2; int l = r[0], t = r[1], rr = r[2], b = r[3]; ptd(&x, &l, &t); ptd(&x, &rr, &b);
    for (int y = t; y < b; y++) for (int i = l; i < rr; i++) { struct gdc* c = x.c; if (c->hasclip && (i < c->cl || y < c->ct || i >= c->cr || y >= c->cb)) continue; put(&x.s, i, y, get(&x.s, i, y) ^ 0xFFFFFF); } return 1;
}
static uint64_t f_PatBlt(struct w_proz* w, struct interrupt_frame* f) {   /* (hdc, x, y, w, h, rop) */
    struct ctx x; if (!ctx_neu(w, P1, &x) || !x.ok) return 0; int l = (int)P2, t = (int)P3, r = l + (int)P4, b = t + (int)P5; ptd(&x, &l, &t); ptd(&x, &r, &b); uint32_t rop = (uint32_t)P6; int nb; uint32_t bc = brush_rgb(&x, &nb);
    if (rop == 0x00F00021) { if (!nb) frect(&x, l, t, r, b, bc); }
    else if (rop == 0x00000042) frect(&x, l, t, r, b, 0); else if (rop == 0x00FF0062) frect(&x, l, t, r, b, 0xFFFFFF);
    else if (rop == 0x00550009) { for (int y = t; y < b; y++) for (int i = l; i < r; i++) pset(&x, i, y, get(&x.s, i, y) ^ 0xFFFFFF); }
    return 1;
}
static void kante(struct ctx* x, int l, int t, int r, int b, int oben_links_hell, int innen) {
    uint32_t hi = 0xFFFFFF, lo = 0x808080, dk = 0x000000, fc = 0xC0C0C0; (void)fc;
    uint32_t a = oben_links_hell ? (innen ? hi : hi) : (innen ? dk : lo), c = oben_links_hell ? (innen ? lo : dk) : (innen ? hi : hi);
    if (!oben_links_hell) { a = innen ? dk : lo; c = innen ? fc : hi; } else { a = innen ? hi : fc; c = innen ? lo : dk; }
    (void)a; (void)c;
    uint32_t tl = oben_links_hell ? (innen ? hi : fc) : (innen ? dk : lo), br = oben_links_hell ? (innen ? lo : dk) : (innen ? fc : hi);
    frect(x, l, t, r - 1, t + 1, tl); frect(x, l, t, l + 1, b - 1, tl); frect(x, l, b - 1, r, b, br); frect(x, r - 1, t, r, b, br);
}
static uint64_t f_DrawEdge(struct w_proz* w, struct interrupt_frame* f) {   /* (hdc, rect*, edge, flags) */
    struct ctx x; if (!ctx_neu(w, P1, &x) || !x.ok || !wl(w, P2, 16)) return 0; int32_t* r = (int32_t*)P2; int l = r[0], t = r[1], rr = r[2], b = r[3]; ptd(&x, &l, &t); ptd(&x, &rr, &b);
    uint32_t e = (uint32_t)P3; int raised = (e & 5) != 0 && !(e & 0xA), ausen = e & 3, innen = e & 12;
    if (ausen) kante(&x, l, t, rr, b, raised || (e & 1), 0); if (innen) kante(&x, l + 1, t + 1, rr - 1, b - 1, raised || (e & 4), 1);
    if (!(P4 & 0x800)) { }   /* BF_MIDDLE: Fuellung dem Aufrufer ueberlassen */
    return 1;
}
static uint64_t f_DrawFrameControl(struct w_proz* w, struct interrupt_frame* f) {   /* (hdc, rect*, type, state) */
    struct ctx x; if (!ctx_neu(w, P1, &x) || !x.ok || !wl(w, P2, 16)) return 0; int32_t* r = (int32_t*)P2; int l = r[0], t = r[1], rr = r[2], b = r[3]; ptd(&x, &l, &t); ptd(&x, &rr, &b);
    frect(&x, l, t, rr, b, 0xC0C0C0); int pressed = (P4 & 0x200) != 0; kante(&x, l, t, rr, b, !pressed, 0); kante(&x, l + 1, t + 1, rr - 1, b - 1, !pressed, 1); return 1;
}
static uint64_t f_DrawFocusRect(struct w_proz* w, struct interrupt_frame* f) {
    struct ctx x; if (!ctx_neu(w, P1, &x) || !x.ok || !wl(w, P2, 16)) return 0; int32_t* r = (int32_t*)P2; int l = r[0], t = r[1], rr = r[2], b = r[3]; ptd(&x, &l, &t); ptd(&x, &rr, &b);
    for (int i = l; i < rr; i += 2) { pset(&x, i, t, 0); pset(&x, i, b - 1, 0); } for (int y = t; y < b; y += 2) { pset(&x, l, y, 0); pset(&x, rr - 1, y, 0); } return 1;
}
static uint64_t f_SetPixel(struct w_proz* w, struct interrupt_frame* f) { struct ctx x; if (!ctx_neu(w, P1, &x) || !x.ok) return (uint64_t)-1; int a = (int)P2, b = (int)P3; ptd(&x, &a, &b); pset(&x, a, b, gdi_rgb((uint32_t)P4)); return P4; }
static uint64_t f_GetPixel(struct w_proz* w, struct interrupt_frame* f) { struct ctx x; if (!ctx_neu(w, P1, &x) || !x.ok) return 0xFFFFFFFFu; int a = (int)P2, b = (int)P3; ptd(&x, &a, &b); return colorref(get(&x.s, a, b)); }

/* w95k_BlitARGB(hdc, x, y, dw, dh, px, sw | sh<<20 | flags<<40): BGRA-Bild (oben nach unten) mit Alpha in den DC zeichnen, skaliert; flags&1: Alpha nur als Maske (>=128 deckend) */
static uint64_t f_w95k_BlitARGB(struct w_proz* w, struct interrupt_frame* f) {
    struct ctx x; if (!ctx_neu(w, P1, &x) || !x.ok) return 0;
    int dx0 = (int)P2, dy0 = (int)P3, dw = (int)P4, dh = (int)P5; uint32_t sw = (uint32_t)(P7 & 0xFFFFF), sh = (uint32_t)((P7 >> 20) & 0xFFFFF); int flags = (int)(P7 >> 40);
    if (dw <= 0 || dh <= 0 || dw > 4096 || dh > 4096 || sw == 0 || sh == 0 || sw > 4096 || sh > 4096 || !wl(w, P6, (uint64_t)sw * sh * 4)) return 0;
    const uint32_t* src = (const uint32_t*)P6; struct gdc* c = x.c;
    for (int j = 0; j < dh; j++) for (int i = 0; i < dw; i++) {
        uint32_t v = src[(uint32_t)((uint64_t)j * sh / (uint64_t)dh) * sw + (uint32_t)((uint64_t)i * sw / (uint64_t)dw)]; uint32_t a = v >> 24; if (!a) continue;
        int px = dx0 + i, py = dy0 + j; ptd(&x, &px, &py);
        if (c->hasclip && (px < c->cl || py < c->ct || px >= c->cr || py >= c->cb)) continue;
        int ex = 0; for (int k = 0; k < c->nex; k++) if (px >= c->ex[k][0] && py >= c->ex[k][1] && px < c->ex[k][2] && py < c->ex[k][3]) { ex = 1; break; }
        if (ex) continue;
        uint32_t r = (v >> 16) & 255, gg = (v >> 8) & 255, b = v & 255;
        if (flags & 1) { if (a < 128) continue; }
        else if (a < 255) { uint32_t d = colorref(get(&x.s, px, py)); uint32_t dr = d & 255, dg = (d >> 8) & 255, db = (d >> 16) & 255; r = (r * a + dr * (255 - a)) / 255; gg = (gg * a + dg * (255 - a)) / 255; b = (b * a + db * (255 - a)) / 255; }
        pset(&x, px, py, gdi_rgb(r | (gg << 8) | (b << 16)));
    }
    return 1;
}

/* ───── Schrift ───── */
static int fscale(struct ctx* x) { return x->g->obj[x->c->font].fscale ? x->g->obj[x->c->font].fscale : 1; }
static void glyph(struct ctx* x, int px, int py, unsigned char ch, uint32_t rgb, int sc) {
    const uint8_t* gl = font_get_glyph((char)ch);
    for (int gy = 0; gy < FONT_HEIGHT; gy++) { uint8_t ln = gl[gy]; for (int gx = 0; gx < FONT_WIDTH; gx++) if (ln & (0x80 >> gx)) { if (sc == 1) pset(x, px + gx, py + gy, rgb); else frect(x, px + gx * sc, py + gy * sc, px + gx * sc + sc, py + gy * sc + sc, rgb); } }
}
static void text_aus(struct ctx* x, int lx, int ly, const char* s, int n) {
    int sc = fscale(x), w_ = n * FONT_WIDTH * sc, h_ = FONT_HEIGHT * sc; int al = x->c->align;
    if ((al & 6) == 6) lx -= w_ / 2; else if (al & 2) lx -= w_; if (al & 8) ly -= h_;
    int dx = lx, dy = ly; ptd(x, &dx, &dy);
    if (x->c->bkmode == 2) frect(x, dx, dy, dx + w_, dy + h_, x->c->bkc);
    for (int i = 0; i < n; i++) glyph(x, dx + i * FONT_WIDTH * sc, dy, (unsigned char)s[i], x->c->textc, sc);
}
static int text_lesen(struct w_proz* w, uint64_t p, int n, int wide, char* out, int max) {
    if (n == 0) { out[0] = 0; return 0; }   /* leerer Text, Zeiger darf NULL sein (ExtTextOut mit ETO_OPAQUE fuellt nur das Rechteck: Tk) */
    if (n < 0) { int k = wide ? w_wstr(w, p, out, max) : w_str(w, p, out, max); return k; }
    if (n > max - 1) n = max - 1; if (!wl(w, p, (uint64_t)n * (wide ? 2 : 1))) return -1;
    if (wide) return w_w2a((const uint16_t*)p, n, out, max);   /* Ersetzungen koennen laenger sein ("...") */
    memcpy(out, (void*)p, (size_t)n); out[n] = 0; return n;
}
static uint64_t textout(struct w_proz* w, struct interrupt_frame* f, int wide) {   /* (hdc, x, y, str, n) */
    struct ctx x; if (!ctx_neu(w, P1, &x) || !x.ok) return 0; char t[512]; int n = text_lesen(w, P4, (int)P5, wide, t, sizeof t); if (n < 0) return 0;
    text_aus(&x, (int)P2, (int)P3, t, n); return 1;
}
static uint64_t f_TextOutA(struct w_proz* w, struct interrupt_frame* f) { return textout(w, f, 0); }
static uint64_t f_TextOutW(struct w_proz* w, struct interrupt_frame* f) { return textout(w, f, 1); }
static uint64_t exttext(struct w_proz* w, struct interrupt_frame* f, int wide) {   /* (hdc, x, y, opts, rect*, str, n, dx*) */
    struct ctx x; if (!ctx_neu(w, P1, &x) || !x.ok) return 0; char t[512]; int n = text_lesen(w, P6, (int)P7, wide, t, sizeof t); if (n < 0) return 0;
    if ((P4 & 2) && P5 && wl(w, P5, 16)) { int32_t* r = (int32_t*)P5; int l = r[0], tt = r[1], rr = r[2], b = r[3]; ptd(&x, &l, &tt); ptd(&x, &rr, &b); frect(&x, l, tt, rr, b, x.c->bkc); }
    int alt = x.c->bkmode; if (P4 & 2) x.c->bkmode = 1; text_aus(&x, (int)P2, (int)P3, t, n); x.c->bkmode = alt; return 1;
}
static uint64_t f_ExtTextOutA(struct w_proz* w, struct interrupt_frame* f) { return exttext(w, f, 0); }
static uint64_t f_ExtTextOutW(struct w_proz* w, struct interrupt_frame* f) { return exttext(w, f, 1); }
static uint64_t extent(struct w_proz* w, struct interrupt_frame* f, int wide) {   /* (hdc, str, n, SIZE*) */
    struct ctx x; if (!ctx_neu(w, P1, &x) || !wl(w, P4, 8)) return 0; int n = (int)P3; if (n < 0) n = 0; int sc = fscale(&x); ((int32_t*)P4)[0] = n * FONT_WIDTH * sc; ((int32_t*)P4)[1] = FONT_HEIGHT * sc; (void)wide; return 1;
}
static uint64_t f_GetTextExtentPoint32A(struct w_proz* w, struct interrupt_frame* f) { return extent(w, f, 0); }
static uint64_t f_GetTextExtentPoint32W(struct w_proz* w, struct interrupt_frame* f) { return extent(w, f, 1); }
static uint64_t f_GetCharWidth32W(struct w_proz* w, struct interrupt_frame* f) { struct ctx x; if (!ctx_neu(w, P1, &x)) return 0; int n = (int)P3 - (int)P2 + 1; if (!wl(w, P4, (uint64_t)n * 4)) return 0; for (int i = 0; i < n; i++) ((int32_t*)P4)[i] = FONT_WIDTH * fscale(&x); return 1; }
static uint64_t tmetrics(struct w_proz* w, struct interrupt_frame* f, int wide) {
    struct ctx x; if (!ctx_neu(w, P1, &x) || !wl(w, P2, 60)) return 0; int sc = fscale(&x); uint8_t* d = (uint8_t*)P2; memset(d, 0, 60);
    *(int32_t*)(d + 0) = FONT_HEIGHT * sc; *(int32_t*)(d + 4) = 12 * sc; *(int32_t*)(d + 8) = 4 * sc; *(int32_t*)(d + 20) = FONT_WIDTH * sc; *(int32_t*)(d + 24) = FONT_WIDTH * sc; *(int32_t*)(d + 28) = 400; *(int32_t*)(d + 36) = 96; *(int32_t*)(d + 40) = 96;
    if (wide) { *(uint16_t*)(d + 44) = 32; *(uint16_t*)(d + 46) = 255; *(uint16_t*)(d + 48) = '?'; *(uint16_t*)(d + 50) = ' '; d[55] = x.g->obj[x.c->font].fixed ? 1 : 0; }
    else { d[44] = 32; d[45] = 255; d[46] = '?'; d[47] = ' '; d[51] = x.g->obj[x.c->font].fixed ? 1 : 0; }
    return 1;
}
static uint64_t f_GetTextMetricsW(struct w_proz* w, struct interrupt_frame* f) { return tmetrics(w, f, 1); }
static uint64_t f_GetTextMetricsA(struct w_proz* w, struct interrupt_frame* f) { return tmetrics(w, f, 0); }
static uint64_t drawtext(struct w_proz* w, struct interrupt_frame* f, int wide) {   /* (hdc, str, n, rect*, flags) */
    struct ctx x; if (!ctx_neu(w, P1, &x) || !wl(w, P4, 16)) return 0; char t[1024]; int n = text_lesen(w, P2, (int)P3, wide, t, sizeof t); if (n < 0) return 0;
    int32_t* r = (int32_t*)P4; uint32_t fl = (uint32_t)P5; int sc = fscale(&x), cw = FONT_WIDTH * sc, ch = FONT_HEIGHT * sc, breite = r[2] - r[0];
    int zl[64], zs[64], nz = 0, pos = 0;
    while (pos <= n && nz < 64) {
        int maxc = (fl & 0x10) && !(fl & 0x20) ? (breite / cw > 0 ? breite / cw : 1) : 100000; int e = pos, lastsp = -1;
        while (e < n && t[e] != '\n' && e - pos < maxc) { if (t[e] == ' ') lastsp = e; e++; }
        int zende = e; int next = e;
        if (e < n && t[e] != '\n' && (fl & 0x10) && lastsp > pos) { zende = lastsp; next = lastsp + 1; } else if (e < n && t[e] == '\n') next = e + 1; else if (e >= n) next = n + 1;
        if (fl & 0x20) { zende = n; next = n + 1; for (int k = 0; k < n; k++) if (t[k] == '\n' || t[k] == '\r') { zende = k; break; } pos = pos; }
        zs[nz] = pos; zl[nz++] = zende - pos; pos = next; if (fl & 0x20) break;
    }
    int hh = nz * ch, maxw = 0; for (int i = 0; i < nz; i++) if (zl[i] * cw > maxw) maxw = zl[i] * cw;
    if (fl & 0x400) { r[2] = r[0] + maxw; r[3] = r[1] + hh; return (uint64_t)hh; }
    int y0 = r[1]; if (fl & 4) y0 = r[1] + ((r[3] - r[1]) - hh) / 2; else if (fl & 8) y0 = r[3] - hh;
    for (int i = 0; i < nz; i++) {
        int lw = zl[i] * cw, x0 = r[0]; if (fl & 1) x0 = r[0] + (breite - lw) / 2; else if (fl & 2) x0 = r[2] - lw;
        int dx = x0, dy = y0 + i * ch; ptd(&x, &dx, &dy); if (x.c->bkmode == 2) frect(&x, dx, dy, dx + lw, dy + ch, x.c->bkc);
        int sv = x.c->hasclip, scl = x.c->cl, sct = x.c->ct, scr = x.c->cr, scb = x.c->cb;
        if (!(fl & 0x100)) { int a = r[0], b = r[1], cc = r[2], d = r[3]; ptd(&x, &a, &b); ptd(&x, &cc, &d); if (!x.c->hasclip || a > x.c->cl) x.c->cl = a; if (!x.c->hasclip || b > x.c->ct) x.c->ct = b; if (!x.c->hasclip || cc < x.c->cr) x.c->cr = cc; if (!x.c->hasclip || d < x.c->cb) x.c->cb = d; x.c->hasclip = 1; }
        for (int k = 0; k < zl[i]; k++) { char c = t[zs[i] + k]; if (c == '&' && !(fl & 0x800)) continue; glyph(&x, dx + k * cw, dy, (unsigned char)c, x.c->textc, sc); }
        x.c->hasclip = sv; x.c->cl = scl; x.c->ct = sct; x.c->cr = scr; x.c->cb = scb;
    }
    return (uint64_t)hh;
}
static uint64_t f_DrawTextA(struct w_proz* w, struct interrupt_frame* f) { return drawtext(w, f, 0); }
static uint64_t f_DrawTextW(struct w_proz* w, struct interrupt_frame* f) { return drawtext(w, f, 1); }

/* ───── Objekte ───── */
static uint64_t f_CreateSolidBrush(struct w_proz* w, struct interrupt_frame* f) { struct w_gui* g = w_gui_hol(w, 1); int i = obj_neu(g, GO_BRUSH); if (i < 0) return 0; g->obj[i].color = gdi_rgb((uint32_t)P1); return hobj(i); }
static uint64_t f_CreateHatchBrush(struct w_proz* w, struct interrupt_frame* f) { struct w_gui* g = w_gui_hol(w, 1); int i = obj_neu(g, GO_BRUSH); if (i < 0) return 0; g->obj[i].color = gdi_rgb((uint32_t)P2); return hobj(i); }
static uint64_t f_CreatePatternBrush(struct w_proz* w, struct interrupt_frame* f) { struct w_gui* g = w_gui_hol(w, 1); int i = obj_neu(g, GO_BRUSH); if (i < 0) return 0; g->obj[i].color = 0x808080; (void)f; return hobj(i); }
static uint64_t f_CreateBrushIndirect(struct w_proz* w, struct interrupt_frame* f) { struct w_gui* g = w_gui_hol(w, 1); if (!wl(w, P1, 16)) return 0; int i = obj_neu(g, GO_BRUSH); if (i < 0) return 0; g->obj[i].color = gdi_rgb(*(uint32_t*)(P1 + 4)); g->obj[i].null_ = *(uint32_t*)P1 == 1; return hobj(i); }
static uint64_t f_CreatePen(struct w_proz* w, struct interrupt_frame* f) { struct w_gui* g = w_gui_hol(w, 1); int i = obj_neu(g, GO_PEN); if (i < 0) return 0; g->obj[i].style = (uint32_t)P1 & 0xF; g->obj[i].width = (uint32_t)P2 ? (uint32_t)P2 : 1; g->obj[i].color = gdi_rgb((uint32_t)P3); return hobj(i); }
static uint64_t f_ExtCreatePen(struct w_proz* w, struct interrupt_frame* f) { struct w_gui* g = w_gui_hol(w, 1); if (!wl(w, P3, 8)) return 0;   /* LOGBRUSH (vorher wurde faelschlich die Anzahl P4 als Zeiger geprueft: Tk-Linien schwarz) */ int i = obj_neu(g, GO_PEN); if (i < 0) return 0; g->obj[i].style = (uint32_t)P1 & 0xF; g->obj[i].width = (uint32_t)P2 ? (uint32_t)P2 : 1; g->obj[i].color = gdi_rgb(*(uint32_t*)(P3 + 4)); return hobj(i); }
static uint64_t f_CreatePenIndirect(struct w_proz* w, struct interrupt_frame* f) { struct w_gui* g = w_gui_hol(w, 1); if (!wl(w, P1, 16)) return 0; int i = obj_neu(g, GO_PEN); if (i < 0) return 0; g->obj[i].style = *(uint32_t*)P1 & 0xF; g->obj[i].width = *(uint32_t*)(P1 + 4) ? *(uint32_t*)(P1 + 4) : 1; g->obj[i].color = gdi_rgb(*(uint32_t*)(P1 + 12)); return hobj(i); }
static uint64_t fontnew(struct w_proz* w, int hoehe) {
    struct w_gui* g = w_gui_hol(w, 1); int i = obj_neu(g, GO_FONT); if (i < 0) return 0; int h = hoehe < 0 ? -hoehe : hoehe; if (!h) h = 16;
    g->obj[i].fh = h; g->obj[i].fscale = h <= 22 ? 1 : h <= 40 ? 2 : 3; return hobj(i);
}
static uint64_t f_CreateFontIndirectW(struct w_proz* w, struct interrupt_frame* f) { if (!wl(w, P1, 28)) return 0; return fontnew(w, *(int32_t*)P1); }
static uint64_t f_CreateFontW(struct w_proz* w, struct interrupt_frame* f) { return fontnew(w, (int)P1); }
/* Paletten: Win95OS zeichnet in Echtfarben; CreatePalette gibt die Standardpalette (Bestandsobjekt 15) zurueck */
static uint64_t f_CreatePalette(struct w_proz* w, struct interrupt_frame* f) { (void)f; w_gui_hol(w, 1); return hobj(15); }
static uint64_t f_GetStockObject(struct w_proz* w, struct interrupt_frame* f) { struct w_gui* g = w_gui_hol(w, 1); (void)g; int n = (int)P1; if (n < 0 || n > 19) return 0; return hobj(n); }
static uint64_t f_DeleteObject(struct w_proz* w, struct interrupt_frame* f) {
    struct w_gui* g = w_gui_hol(w, 0); struct gobj* o = obj_von(g, P1); if (!o) return 0; if (o->stock) return 1;
    if (o->kind == GO_BITMAP && o->eigen && o->bits) w_frei(w, o->bits); if (o->pal) kfree(o->pal);
    memset(o, 0, sizeof *o); return 1;
}
static uint64_t f_SelectObject(struct w_proz* w, struct interrupt_frame* f) {
    struct w_gui* g = w_gui_hol(w, 0); struct gdc* c = dc_von(g, P1); struct gobj* o = g ? obj_von(g, P2) : 0; if (!c || !o) return 0;
    int i = (int)(o - g->obj); int alt;
    switch (o->kind) {
    case GO_PEN: alt = c->pen; c->pen = i; return hobj(alt);
    case GO_BRUSH: alt = c->brush; c->brush = i; return hobj(alt);
    case GO_FONT: alt = c->font; c->font = i; return hobj(alt);
    case GO_BITMAP: if (c->win >= 0 || c->fwm1) return 0; alt = c->bmp; c->bmp = i; return hobj(alt >= 0 ? alt : 20);
    case GO_REGION: c->hasclip = 1; c->cl = c->offx + o->rl; c->ct = c->offy + o->rt; c->cr = c->offx + o->rr; c->cb = c->offy + o->rb; return 2;
    }
    return 0;
}
static uint64_t f_GetCurrentObject(struct w_proz* w, struct interrupt_frame* f) { struct w_gui* g = w_gui_hol(w, 0); struct gdc* c = dc_von(g, P1); if (!c) return 0; switch ((int)P2) { case 1: return hobj(c->pen); case 2: return hobj(c->brush); case 6: return hobj(c->font); case 7: return hobj(c->bmp >= 0 ? c->bmp : 20); } return 0; }
static uint64_t f_GetObjectW(struct w_proz* w, struct interrupt_frame* f) {   /* (h, cb, buf) */
    struct w_gui* g = w_gui_hol(w, 0); struct gobj* o = g ? obj_von(g, P1) : 0; if (!o) return 0;
    if (o->kind == GO_BITMAP) { if (!P3) return 32; if (!wl(w, P3, 32) || P2 < 32) return 0; uint8_t* d = (uint8_t*)P3; memset(d, 0, 32); *(int32_t*)(d + 4) = o->bw; *(int32_t*)(d + 8) = o->bh; *(int32_t*)(d + 12) = o->stride; *(uint16_t*)(d + 16) = 1; *(uint16_t*)(d + 18) = (uint16_t)o->bpp; *(uint64_t*)(d + 24) = o->bits; return 32; }
    if (o->kind == GO_BRUSH) { if (!wl(w, P3, 16)) return 0; *(uint32_t*)P3 = o->null_ ? 1 : 0; *(uint32_t*)(P3 + 4) = gdi_rgb(o->color); *(uint64_t*)(P3 + 8) = 0; return 16; }
    if (o->kind == GO_FONT) { if (!wl(w, P3, 28) || P2 < 28) return 0; memset((void*)P3, 0, P2 < 92 ? P2 : 92); *(int32_t*)P3 = -o->fh; *(int32_t*)(P3 + 16) = 400; return P2 < 92 ? P2 : 92; }
    return 0;
}
static uint64_t f_CreateRectRgn(struct w_proz* w, struct interrupt_frame* f) { struct w_gui* g = w_gui_hol(w, 1); int i = obj_neu(g, GO_REGION); if (i < 0) return 0; g->obj[i].rl = (int)P1; g->obj[i].rt = (int)P2; g->obj[i].rr = (int)P3; g->obj[i].rb = (int)P4; return hobj(i); }
static uint64_t f_CreateRectRgnIndirect(struct w_proz* w, struct interrupt_frame* f) { if (!wl(w, P1, 16)) return 0; struct interrupt_frame t = *f; t.rcx = ((int32_t*)P1)[0]; t.rdx = ((int32_t*)P1)[1]; t.r8 = ((int32_t*)P1)[2]; t.r9 = ((int32_t*)P1)[3]; return f_CreateRectRgn(w, &t); }
static uint64_t f_SetRectRgn(struct w_proz* w, struct interrupt_frame* f) { struct w_gui* g = w_gui_hol(w, 0); struct gobj* o = g ? obj_von(g, P1) : 0; if (!o) return 0; o->rl = (int)P2; o->rt = (int)P3; o->rr = (int)P4; o->rb = (int)P5; return 1; }
static uint64_t f_CombineRgn(struct w_proz* w, struct interrupt_frame* f) { struct w_gui* g = w_gui_hol(w, 0); struct gobj *d = g ? obj_von(g, P1) : 0, *a = g ? obj_von(g, P2) : 0, *b = g ? obj_von(g, P3) : 0; if (!d || !a) return 0; *d = *a; d->kind = GO_REGION; if (b && (int)P4 == 1) { if (b->rl > d->rl) d->rl = b->rl; if (b->rt > d->rt) d->rt = b->rt; if (b->rr < d->rr) d->rr = b->rr; if (b->rb < d->rb) d->rb = b->rb; } return 2; }
static uint64_t f_SelectClipRgn(struct w_proz* w, struct interrupt_frame* f) {
    struct w_gui* g = w_gui_hol(w, 0); struct gdc* c = dc_von(g, P1); if (!c) return 0; struct gobj* o = P2 ? obj_von(g, P2) : 0;
    if (!o) { if (c->win >= 0) { c->hasclip = 1; c->cl = c->offx; c->ct = c->offy; c->cr = c->offx + g->wnd[c->win].cw; c->cb = c->offy + g->wnd[c->win].ch; } else c->hasclip = 0; return 2; }
    c->hasclip = 1; c->cl = c->offx + o->rl; c->ct = c->offy + o->rt; c->cr = c->offx + o->rr; c->cb = c->offy + o->rb; return 2;
}
static uint64_t f_IntersectClipRect(struct w_proz* w, struct interrupt_frame* f) {
    struct w_gui* g = w_gui_hol(w, 0); struct gdc* c = dc_von(g, P1); if (!c) return 0; int l = (int)P2 + c->offx + c->orgx, t = (int)P3 + c->offy + c->orgy, r = (int)P4 + c->offx + c->orgx, b = (int)P5 + c->offy + c->orgy;
    if (!c->hasclip) { c->hasclip = 1; c->cl = l; c->ct = t; c->cr = r; c->cb = b; } else { if (l > c->cl) c->cl = l; if (t > c->ct) c->ct = t; if (r < c->cr) c->cr = r; if (b < c->cb) c->cb = b; }
    return c->cl >= c->cr || c->ct >= c->cb ? 1 : 2;
}
static uint64_t f_GetClipBox(struct w_proz* w, struct interrupt_frame* f) { struct w_gui* g = w_gui_hol(w, 0); struct gdc* c = dc_von(g, P1); if (!c || !wl(w, P2, 16)) return 0; int32_t* r = (int32_t*)P2; if (c->hasclip) { r[0] = c->cl - c->offx - c->orgx; r[1] = c->ct - c->offy - c->orgy; r[2] = c->cr - c->offx - c->orgx; r[3] = c->cb - c->offy - c->orgy; } else { r[0] = r[1] = 0; r[2] = 4096; r[3] = 4096; } return 2; }
/* Regionen sind hier Rechtecke: GetRgnBox liefert es (SIMPLEREGION 2, NULLREGION 1), RectInRegion schneidet */
static uint64_t f_GetRgnBox(struct w_proz* w, struct interrupt_frame* f) {
    struct w_gui* g = w_gui_hol(w, 0); struct gobj* o = g ? obj_von(g, P1) : 0; if (!o || !wl(w, P2, 16)) return 0;
    int32_t* r = (int32_t*)P2; r[0] = o->rl; r[1] = o->rt; r[2] = o->rr; r[3] = o->rb; return (o->rr <= o->rl || o->rb <= o->rt) ? 1 : 2;
}
static uint64_t f_RectInRegion(struct w_proz* w, struct interrupt_frame* f) {
    struct w_gui* g = w_gui_hol(w, 0); struct gobj* o = g ? obj_von(g, P1) : 0; if (!o || !wl(w, P2, 16)) return 0;
    const int32_t* r = (const int32_t*)P2; return r[0] < o->rr && r[2] > o->rl && r[1] < o->rb && r[3] > o->rt;
}
static uint64_t f_PtInRegion(struct w_proz* w, struct interrupt_frame* f) { struct w_gui* g = w_gui_hol(w, 0); struct gobj* o = g ? obj_von(g, P1) : 0; if (!o) return 0; return (int)P2 >= o->rl && (int)P2 < o->rr && (int)P3 >= o->rt && (int)P3 < o->rb; }

/* ───── DC-Zustand ───── */
static uint64_t f_CreateCompatibleDC(struct w_proz* w, struct interrupt_frame* f) { (void)f; struct w_gui* g = w_gui_hol(w, 1); int d = gdi_dc_fenster(w, g, -1, 0); return d < 0 ? 0 : GW_HDC0 + (uint64_t)d * 8; }
static uint64_t f_DeleteDC(struct w_proz* w, struct interrupt_frame* f) { struct w_gui* g = w_gui_hol(w, 0); struct gdc* c = dc_von(g, P1); if (!c) return 0; c->used = 0; return 1; }
static uint64_t f_SaveDC(struct w_proz* w, struct interrupt_frame* f) { struct w_gui* g = w_gui_hol(w, 0); struct gdc* c = dc_von(g, P1); if (!c || c->sv_n >= 8) return 0; int n = c->sv_n++; c->sv[n].pen = c->pen; c->sv[n].brush = c->brush; c->sv[n].font = c->font; c->sv[n].bmp = c->bmp; c->sv[n].cx = c->cx; c->sv[n].cy = c->cy; c->sv[n].orgx = c->orgx; c->sv[n].orgy = c->orgy; c->sv[n].cl = c->cl; c->sv[n].ct = c->ct; c->sv[n].cr = c->cr; c->sv[n].cb = c->cb; c->sv[n].hasclip = c->hasclip; c->sv[n].textc = c->textc; c->sv[n].bkc = c->bkc; c->sv[n].bkmode = c->bkmode; return (uint64_t)c->sv_n; }
static uint64_t f_RestoreDC(struct w_proz* w, struct interrupt_frame* f) { struct w_gui* g = w_gui_hol(w, 0); struct gdc* c = dc_von(g, P1); if (!c || c->sv_n <= 0) return 0; int n = (int)P2 < 0 ? c->sv_n + (int)P2 : (int)P2 - 1; if (n < 0 || n >= c->sv_n) return 0; c->pen = c->sv[n].pen; c->brush = c->sv[n].brush; c->font = c->sv[n].font; c->bmp = c->sv[n].bmp; c->cx = c->sv[n].cx; c->cy = c->sv[n].cy; c->orgx = c->sv[n].orgx; c->orgy = c->sv[n].orgy; c->cl = c->sv[n].cl; c->ct = c->sv[n].ct; c->cr = c->sv[n].cr; c->cb = c->sv[n].cb; c->hasclip = c->sv[n].hasclip; c->textc = c->sv[n].textc; c->bkc = c->sv[n].bkc; c->bkmode = c->sv[n].bkmode; c->sv_n = n; return 1; }
static uint64_t f_SetTextColor(struct w_proz* w, struct interrupt_frame* f) { struct w_gui* g = w_gui_hol(w, 0); struct gdc* c = dc_von(g, P1); if (!c) return 0xFFFFFFFFu; uint32_t a = colorref(c->textc); c->textc = gdi_rgb((uint32_t)P2); return a; }
static uint64_t f_GetTextColor(struct w_proz* w, struct interrupt_frame* f) { struct w_gui* g = w_gui_hol(w, 0); struct gdc* c = dc_von(g, P1); return c ? colorref(c->textc) : 0; }
static uint64_t f_SetBkColor(struct w_proz* w, struct interrupt_frame* f) { struct w_gui* g = w_gui_hol(w, 0); struct gdc* c = dc_von(g, P1); if (!c) return 0xFFFFFFFFu; uint32_t a = colorref(c->bkc); c->bkc = gdi_rgb((uint32_t)P2); return a; }
static uint64_t f_GetBkColor(struct w_proz* w, struct interrupt_frame* f) { struct w_gui* g = w_gui_hol(w, 0); struct gdc* c = dc_von(g, P1); return c ? colorref(c->bkc) : 0; }
static uint64_t f_SetBkMode(struct w_proz* w, struct interrupt_frame* f) { struct w_gui* g = w_gui_hol(w, 0); struct gdc* c = dc_von(g, P1); if (!c) return 0; int a = c->bkmode; c->bkmode = (int)P2; return (uint64_t)a; }
static uint64_t f_GetBkMode(struct w_proz* w, struct interrupt_frame* f) { struct w_gui* g = w_gui_hol(w, 0); struct gdc* c = dc_von(g, P1); return c ? (uint64_t)c->bkmode : 0; }
static uint64_t f_SetTextAlign(struct w_proz* w, struct interrupt_frame* f) { struct w_gui* g = w_gui_hol(w, 0); struct gdc* c = dc_von(g, P1); if (!c) return 0; int a = c->align; c->align = (int)P2; return (uint64_t)a; }
static uint64_t f_GetTextAlign(struct w_proz* w, struct interrupt_frame* f) { struct w_gui* g = w_gui_hol(w, 0); struct gdc* c = dc_von(g, P1); return c ? (uint64_t)c->align : 0; }
static uint64_t f_SetROP2(struct w_proz* w, struct interrupt_frame* f) { struct w_gui* g = w_gui_hol(w, 0); struct gdc* c = dc_von(g, P1); if (!c) return 0; int a = c->rop2; c->rop2 = (int)P2; return (uint64_t)a; }
static uint64_t f_SetMapMode(struct w_proz* w, struct interrupt_frame* f) { struct w_gui* g = w_gui_hol(w, 0); struct gdc* c = dc_von(g, P1); if (!c) return 0; int a = c->mapmode; c->mapmode = (int)P2; return (uint64_t)a; }
static uint64_t f_SetStretchBltMode(struct w_proz* w, struct interrupt_frame* f) { struct w_gui* g = w_gui_hol(w, 0); struct gdc* c = dc_von(g, P1); if (!c) return 0; int a = c->stretch; c->stretch = (int)P2; return (uint64_t)a; }
static uint64_t f_SetViewportOrgEx(struct w_proz* w, struct interrupt_frame* f) { struct w_gui* g = w_gui_hol(w, 0); struct gdc* c = dc_von(g, P1); if (!c) return 0; if (P4 && wl(w, P4, 8)) { ((int32_t*)P4)[0] = c->orgx; ((int32_t*)P4)[1] = c->orgy; } c->orgx = (int)P2; c->orgy = (int)P3; return 1; }
static uint64_t f_OffsetViewportOrgEx(struct w_proz* w, struct interrupt_frame* f) { struct w_gui* g = w_gui_hol(w, 0); struct gdc* c = dc_von(g, P1); if (!c) return 0; c->orgx += (int)P2; c->orgy += (int)P3; return 1; }
static uint64_t f_SetWindowOrgEx(struct w_proz* w, struct interrupt_frame* f) { struct w_gui* g = w_gui_hol(w, 0); struct gdc* c = dc_von(g, P1); if (!c) return 0; c->orgx = -(int)P2; c->orgy = -(int)P3; return 1; }
static uint64_t f_Eins(struct w_proz* w, struct interrupt_frame* f) { (void)w; (void)f; return 1; }
static uint64_t f_Null(struct w_proz* w, struct interrupt_frame* f) { (void)w; (void)f; return 0; }
static uint64_t f_SetDCBrushColor(struct w_proz* w, struct interrupt_frame* f) { struct w_gui* g = w_gui_hol(w, 0); struct gdc* c = dc_von(g, P1); if (!c) return 0xFFFFFFFFu; uint32_t a = colorref(g->obj[18].color); g->obj[18].color = gdi_rgb((uint32_t)P2); return a; }
static uint64_t f_SetDCPenColor(struct w_proz* w, struct interrupt_frame* f) { struct w_gui* g = w_gui_hol(w, 0); struct gdc* c = dc_von(g, P1); if (!c) return 0xFFFFFFFFu; uint32_t a = colorref(g->obj[19].color); g->obj[19].color = gdi_rgb((uint32_t)P2); return a; }
static uint64_t f_GetDeviceCaps(struct w_proz* w, struct interrupt_frame* f) {
    (void)w; switch ((int)P2) { case 0: return 0x0400; case 2: return 1; case 4: return 340; case 6: return 270; case 8: return fb_get_width(); case 10: return fb_get_height(); case 12: return 32; case 14: return 1; case 24: return (uint64_t)-1; case 38: return 0x7E99; case 40: return 0; case 88: case 90: return 96; case 104: return 0; case 108: return 0; case 110: return fb_get_width(); case 111: return fb_get_height(); case 116: return 60; case 117: return 0; default: return 0; }
}

/* ───── Bitmaps ───── */
static int bitmap_neu(struct w_proz* w, int bw, int bh, int bpp, int topdown, uint64_t* bitsout) {
    struct w_gui* g = w_gui_hol(w, 1); if (bw <= 0 || bh <= 0 || bw > 16384 || bh > 16384) return -1; int i = obj_neu(g, GO_BITMAP); if (i < 0) return -1;
    struct gobj* o = &g->obj[i]; o->bw = bw; o->bh = bh; o->bpp = bpp; o->topdown = topdown; o->stride = ((bw * bpp + 31) / 32) * 4; o->eigen = 1;
    o->bits = w_alloc(w, (uint64_t)o->stride * (uint64_t)bh, 1); if (!o->bits) { memset(o, 0, sizeof *o); return -1; }
    if (bitsout) *bitsout = o->bits; return i;
}
static uint64_t f_CreateCompatibleBitmap(struct w_proz* w, struct interrupt_frame* f) { int i = bitmap_neu(w, (int)P2, (int)P3, 32, 0, 0); if (i < 0) { w_fehler(w, 8); return 0; } struct w_gui* g = w->gui; for (int k = 0; k < g->obj[i].bw * g->obj[i].bh; k++) ((uint32_t*)g->obj[i].bits)[k] = 0; return hobj(i); }
static uint64_t f_CreateBitmap(struct w_proz* w, struct interrupt_frame* f) { int i = bitmap_neu(w, (int)P1, (int)P2, 32, 0, 0); return i < 0 ? 0 : hobj(i); }
static uint64_t f_CreateDIBSection(struct w_proz* w, struct interrupt_frame* f) {   /* (hdc, bmi, usage, **bits, section, offset) */
    if (!wl(w, P2, 40)) { w_fehler(w, 87); return 0; } uint8_t* bi = (uint8_t*)P2; int bw = *(int32_t*)(bi + 4), bh = *(int32_t*)(bi + 8), bpp = *(uint16_t*)(bi + 14); int td = bh < 0; if (td) bh = -bh;
    if (bpp != 32 && bpp != 24) { bpp = 32; } uint64_t bits = 0; int i = bitmap_neu(w, bw, bh, bpp, td, &bits); if (i < 0) { w_fehler(w, 8); return 0; }
    if (P4 && wl(w, P4, w->pe32 ? 4 : 8)) { if (w->pe32) *(uint32_t*)P4 = (uint32_t)bits; else *(uint64_t*)P4 = bits; } return hobj(i);   /* Zeiger: 4 Byte in 32 Bit */
}


static uint32_t dib_pixel(const uint8_t* bits, int bpp, int stride, const uint8_t* pal, int x, int y_row) {
    const uint8_t* r = bits + (size_t)y_row * (size_t)stride;
    if (bpp == 32) { uint32_t v = ((const uint32_t*)r)[x]; return v & 0xFFFFFF; }
    if (bpp == 24) return r[x * 3] | (r[x * 3 + 1] << 8) | (r[x * 3 + 2] << 16);
    if (bpp == 16) { uint16_t v = ((const uint16_t*)r)[x]; return ((v & 0x1F) * 255 / 31) | ((((v >> 5) & 0x1F) * 255 / 31) << 8) | ((((v >> 10) & 0x1F) * 255 / 31) << 16); }
    if (bpp == 8) { uint8_t i = r[x]; if (!pal) return i * 0x010101; return pal[i * 4] | (pal[i * 4 + 1] << 8) | (pal[i * 4 + 2] << 16); }
    if (bpp == 4) { uint8_t i = (x & 1) ? r[x / 2] & 15 : r[x / 2] >> 4; if (!pal) return i * 0x111111; return pal[i * 4] | (pal[i * 4 + 1] << 8) | (pal[i * 4 + 2] << 16); }
    if (bpp == 1) { int v = (r[x / 8] >> (7 - (x & 7))) & 1; if (pal) return pal[v * 4] | (pal[v * 4 + 1] << 8) | (pal[v * 4 + 2] << 16); return v ? 0xFFFFFF : 0; }
    return 0;
}
static uint64_t dibblit(struct w_proz* w, struct ctx* x, int dx, int dy, int dw, int dh, int sx, int sy, int sw, int sh, uint64_t bits, uint64_t bmi) {
    if (!wl(w, bmi, 40) || !x->ok || dw == 0 || dh == 0 || sw <= 0 || sh <= 0) return 0;
    uint8_t* bi = (uint8_t*)bmi; int iw = *(int32_t*)(bi + 4), ih = *(int32_t*)(bi + 8), bpp = *(uint16_t*)(bi + 14); uint32_t hs = *(uint32_t*)bi, clr = *(uint32_t*)(bi + 32), comp = *(uint32_t*)(bi + 16);
    int td = ih < 0; if (td) ih = -ih; int stride = ((iw * bpp + 31) / 32) * 4; const uint8_t* pal = bpp <= 8 ? bi + hs : 0; (void)clr;
    if (comp == 3 && (bpp == 16 || bpp == 32)) { }
    uint64_t need = (uint64_t)stride * (uint64_t)ih; if (!wl(w, bits, need)) return 0;
    int ddx = dx, ddy = dy; ptd(x, &ddx, &ddy); int adw = dw < 0 ? -dw : dw, adh = dh < 0 ? -dh : dh;
    for (int j = 0; j < adh; j++) {
        int sj = (int)((long)j * sh / adh); int srow_top = (td ? sy + sj : ih - 1 - (iw >= 0 ? (ih - sy - sh) + sh - 1 - sj + 0 : 0));
        int row_in_file; if (td) row_in_file = sy + sj; else row_in_file = ih - 1 - (ih - (sy + sh) + (sh - 1 - sj));
        (void)srow_top; if (row_in_file < 0 || row_in_file >= ih) continue;
        int ty = ddy + j; if (dh < 0) ty = ddy + adh - 1 - j;
        for (int i = 0; i < adw; i++) { int si = sx + (int)((long)i * sw / adw); if (si < 0 || si >= iw) continue; pset(x, ddx + i, ty, dib_pixel((const uint8_t*)bits, bpp, stride, pal, si, row_in_file)); }
    }
    return (uint64_t)adh;
}
static uint64_t f_StretchDIBits(struct w_proz* w, struct interrupt_frame* f) {   /* (hdc, xd, yd, wd, hd, xs, ys, ws, hs, bits, bmi, usage, rop) */
    struct ctx x; if (!ctx_neu(w, P1, &x)) return 0; return dibblit(w, &x, (int)P2, (int)P3, (int)P4, (int)P5, (int)P6, (int)P7, (int)P8, (int)P9, P10, P11);
}
static uint64_t f_SetDIBitsToDevice(struct w_proz* w, struct interrupt_frame* f) {   /* (hdc, xd, yd, w, h, xs, ys, start, nscans, bits, bmi, usage) */
    struct ctx x; if (!ctx_neu(w, P1, &x)) return 0; return dibblit(w, &x, (int)P2, (int)P3, (int)P4, (int)P5, (int)P6, (int)P7, (int)P4, (int)P5, P10, P11) ? P9 : 0;
}
/* DIB (beliebige Farbtiefe) in eine Bitmap-Objekt schreiben: ganze Bilder, 32 Bit behaelt den Alphakanal */
static int bitmap_aus_dib(struct w_proz* w, struct gobj* o, uint64_t bits, uint64_t bmi) {
    if (!o || o->kind != GO_BITMAP || !wl(w, bmi, 40)) return 0; uint8_t* bi = (uint8_t*)bmi;
    int iw = *(int32_t*)(bi + 4), ih = *(int32_t*)(bi + 8), bpp = *(uint16_t*)(bi + 14); uint32_t hs = *(uint32_t*)bi; int td = ih < 0; if (td) ih = -ih;
    if (iw <= 0 || ih <= 0 || iw > 16384 || ih > 16384 || hs < 40) return 0; uint32_t comp = *(uint32_t*)(bi + 16), clr = *(uint32_t*)(bi + 32); (void)comp;
    int stride = ((iw * bpp + 31) / 32) * 4; if (!wl(w, bits, (uint64_t)stride * (uint64_t)ih)) return 0;
    const uint8_t* pal = bpp <= 8 ? bi + hs : 0; if (pal && !wl(w, (uint64_t)(uintptr_t)pal, (uint64_t)(clr ? clr : (1u << bpp)) * 4)) pal = 0;
    int mw = iw < o->bw ? iw : o->bw, mh = ih < o->bh ? ih : o->bh;
    for (int v = 0; v < mh; v++) {
        int frow = td ? v : ih - 1 - v, srow = o->topdown ? v : o->bh - 1 - v; uint32_t* d = (uint32_t*)((uint8_t*)o->bits + (size_t)srow * (size_t)o->stride);
        for (int x = 0; x < mw; x++) { if (bpp == 32) d[x] = ((const uint32_t*)((const uint8_t*)bits + (size_t)frow * stride))[x]; else d[x] = dib_pixel((const uint8_t*)bits, bpp, stride, pal, x, frow) | 0xFF000000u; }
    }
    return mh;
}
static uint64_t f_CreateDIBitmap(struct w_proz* w, struct interrupt_frame* f) {   /* (hdc, bmih, init, bits, bmi, usage) */
    if (!wl(w, P2, 40)) return 0; int bw = *(int32_t*)(P2 + 4), bh = *(int32_t*)(P2 + 8); if (bh < 0) bh = -bh; int i = bitmap_neu(w, bw, bh, 32, 0, 0); if (i < 0) return 0;
    struct w_gui* g = w->gui; for (int k = 0; k < g->obj[i].bw * g->obj[i].bh; k++) ((uint32_t*)g->obj[i].bits)[k] = 0;
    if ((P3 & 4) && P4 && P5) bitmap_aus_dib(w, &g->obj[i], P4, P5); return hobj(i);
}
static uint64_t f_SetDIBits(struct w_proz* w, struct interrupt_frame* f) {   /* (hdc, hbm, start, lines, bits, bmi, usage) */
    struct w_gui* g = w_gui_hol(w, 0); struct gobj* o = g ? obj_von(g, P2) : 0; return bitmap_aus_dib(w, o, P5, P6);
}
static uint64_t f_GetDIBits(struct w_proz* w, struct interrupt_frame* f) {   /* (hdc, hbm, start, lines, bits, bmi, usage) */
    struct w_gui* g = w_gui_hol(w, 0); struct gobj* o = g ? obj_von(g, P2) : 0; if (!o || o->kind != GO_BITMAP || !wl(w, P6, 40)) return 0; uint8_t* bi = (uint8_t*)P6;
    if (!P5) { *(uint32_t*)bi = 40; *(int32_t*)(bi + 4) = o->bw; *(int32_t*)(bi + 8) = o->bh; *(uint16_t*)(bi + 12) = 1; *(uint16_t*)(bi + 14) = 32; *(uint32_t*)(bi + 16) = 0; *(uint32_t*)(bi + 20) = (uint32_t)(o->bw * o->bh * 4); return (uint64_t)o->bh; }
    int outbpp = *(uint16_t*)(bi + 14); int ostride = ((o->bw * (outbpp == 24 ? 24 : 32) + 31) / 32) * 4; int lines = (int)P4; if (!wl(w, P5, (uint64_t)ostride * (uint64_t)lines)) return 0;
    for (int j = 0; j < lines; j++) for (int i = 0; i < o->bw; i++) {
        int row = (int)P3 + j; if (row >= o->bh) break; int src_row = o->topdown ? row : o->bh - 1 - row; uint32_t c = dib_pixel((const uint8_t*)o->bits, o->bpp, o->stride, 0, i, src_row);
        uint8_t* d = (uint8_t*)P5 + (size_t)j * ostride; if (outbpp == 24) { d[i * 3] = (uint8_t)c; d[i * 3 + 1] = (uint8_t)(c >> 8); d[i * 3 + 2] = (uint8_t)(c >> 16); } else ((uint32_t*)d)[i] = c;
    }
    return (uint64_t)lines;
}
static uint32_t rop_an(uint32_t rop, uint32_t s, uint32_t d, uint32_t pat) {
    switch (rop) {
    case 0x00CC0020: return s; case 0x00EE0086: return s | d; case 0x008800C6: return s & d; case 0x00660046: return s ^ d; case 0x00330008: return ~s & 0xFFFFFF;
    case 0x00BB0226: return (~s | d) & 0xFFFFFF; case 0x00440328: return s & ~d & 0xFFFFFF; case 0x00F00021: return pat; case 0x00000042: return 0; case 0x00FF0062: return 0xFFFFFF; case 0x00550009: return ~d & 0xFFFFFF;
    default: return s;
    }
}
static uint64_t stretch(struct w_proz* w, struct interrupt_frame* f, int mitgroesse) {   /* BitBlt (hdc,x,y,w,h,hsrc,xs,ys,rop) / StretchBlt (hdc,x,y,w,h,hsrc,xs,ys,ws,hs,rop) */
    struct ctx d; if (!ctx_neu(w, P1, &d) || !d.ok) return 0; struct ctx s; int dx = (int)P2, dy = (int)P3, dw = (int)P4, dh = (int)P5, sx = (int)P7, sy = (int)P8, sw = dw, sh = dh; uint32_t rop;
    if (mitgroesse) { sw = (int)P9; sh = (int)P10; rop = (uint32_t)P11; } else rop = (uint32_t)P9;
    int hat_src = !(rop == 0x00F00021 || rop == 0x00000042 || rop == 0x00FF0062 || rop == 0x00550009);
    if (hat_src) { if (!ctx_neu(w, P6, &s) || !s.ok) return 0; }
    if (dw == 0 || dh == 0 || sw == 0 || sh == 0) return 1;
    int adw = dw < 0 ? -dw : dw, adh = dh < 0 ? -dh : dh, asw = sw < 0 ? -sw : sw, ash = sh < 0 ? -sh : sh; int nb; uint32_t pat = brush_rgb(&d, &nb);
    int ddx = dx, ddy = dy; ptd(&d, &ddx, &ddy); int ssx = sx, ssy = sy; if (hat_src) { ptd(&s, &ssx, &ssy); }
    for (int j = 0; j < adh; j++) {
        int sj = (int)((long)j * ash / adh), ty = ddy + j;
        for (int i = 0; i < adw; i++) {
            int si = (int)((long)i * asw / adw), tx = ddx + i; uint32_t sv = 0;
            if (hat_src) { int px = sw < 0 ? ssx + asw - 1 - si : ssx + si, py = sh < 0 ? ssy + ash - 1 - sj : ssy + sj; sv = get(&s.s, px, py); }
            struct gdc* c = d.c; if (c->hasclip && (tx < c->cl || ty < c->ct || tx >= c->cr || ty >= c->cb)) continue;
            if (rop == 0x00CC0020) put(&d.s, tx, ty, sv); else { uint32_t dv = get(&d.s, tx, ty); put(&d.s, tx, ty, rop_an(rop, sv, dv, pat)); }
        }
    }
    return 1;
}
static uint64_t f_BitBlt(struct w_proz* w, struct interrupt_frame* f) { return stretch(w, f, 0); }
static uint64_t f_StretchBlt(struct w_proz* w, struct interrupt_frame* f) { return stretch(w, f, 1); }
static uint64_t f_MaskBlt(struct w_proz* w, struct interrupt_frame* f) { (void)w; (void)f; return 0; }
static uint64_t f_TransparentBlt(struct w_proz* w, struct interrupt_frame* f) {   /* (hdc, xd, yd, wd, hd, hsrc, xs, ys, ws, hs, crTransparent) */
    struct ctx d, s; if (!ctx_neu(w, P1, &d) || !d.ok || !ctx_neu(w, P6, &s) || !s.ok) return 0; int dx = (int)P2, dy = (int)P3, dw = (int)P4, dh = (int)P5, sx = (int)P7, sy = (int)P8, sw = (int)P9, sh = (int)P10; uint32_t key = gdi_rgb((uint32_t)P11);
    if (dw <= 0 || dh <= 0 || sw <= 0 || sh <= 0) return 0; int ddx = dx, ddy = dy; ptd(&d, &ddx, &ddy); int ssx = sx, ssy = sy; ptd(&s, &ssx, &ssy);
    for (int j = 0; j < dh; j++) for (int i = 0; i < dw; i++) { uint32_t v = get(&s.s, ssx + i * sw / dw, ssy + j * sh / dh); if (v != key) pset(&d, ddx + i, ddy + j, v); } return 1;
}
static uint64_t f_AlphaBlend(struct w_proz* w, struct interrupt_frame* f) { return f_TransparentBlt(w, f); }
static uint64_t f_GdiFlush(struct w_proz* w, struct interrupt_frame* f) { (void)w; (void)f; return 1; }
static uint64_t f_FillRgn(struct w_proz* w, struct interrupt_frame* f) { (void)w; (void)f; return 1; }
static uint64_t f_GetSysColorBrush(struct w_proz* w, struct interrupt_frame* f) { struct w_gui* g = w_gui_hol(w, 1); int i = obj_neu(g, GO_BRUSH); if (i < 0) return 0; g->obj[i].color = gdi_syscolor((int)P1); g->obj[i].stock = 1; return hobj(i); }
static uint64_t f_GetNearestColor(struct w_proz* w, struct interrupt_frame* f) { (void)w; return P2; }
static uint64_t f_EnumFontFamiliesExW(struct w_proz* w, struct interrupt_frame* f) { (void)w; (void)f; return 1; }
static uint64_t f_AddFontResourceW(struct w_proz* w, struct interrupt_frame* f) { (void)w; (void)f; return 0; }
static uint64_t f_GetStretchBltMode(struct w_proz* w, struct interrupt_frame* f) { struct w_gui* g = w_gui_hol(w, 0); struct gdc* c = dc_von(g, P1); return c ? (uint64_t)c->stretch : 0; }
static uint64_t f_GetROP2(struct w_proz* w, struct interrupt_frame* f) { struct w_gui* g = w_gui_hol(w, 0); struct gdc* c = dc_von(g, P1); return c ? (uint64_t)c->rop2 : 0; }
static uint64_t f_GetCurrentPositionEx(struct w_proz* w, struct interrupt_frame* f) { struct w_gui* g = w_gui_hol(w, 0); struct gdc* c = dc_von(g, P1); if (!c || !wl(w, P2, 8)) return 0; ((int32_t*)P2)[0] = c->cx; ((int32_t*)P2)[1] = c->cy; return 1; }
static uint64_t f_SetRect(struct w_proz* w, struct interrupt_frame* f) { if (!wl(w, P1, 16)) return 0; int32_t* r = (int32_t*)P1; r[0] = (int)P2; r[1] = (int)P3; r[2] = (int)P4; r[3] = (int)P5; return 1; }
static uint64_t f_OffsetRect(struct w_proz* w, struct interrupt_frame* f) { if (!wl(w, P1, 16)) return 0; int32_t* r = (int32_t*)P1; r[0] += (int)P2; r[2] += (int)P2; r[1] += (int)P3; r[3] += (int)P3; return 1; }
static uint64_t f_InflateRect(struct w_proz* w, struct interrupt_frame* f) { if (!wl(w, P1, 16)) return 0; int32_t* r = (int32_t*)P1; r[0] -= (int)P2; r[2] += (int)P2; r[1] -= (int)P3; r[3] += (int)P3; return 1; }
static uint64_t f_PtInRect(struct w_proz* w, struct interrupt_frame* f) { if (!wl(w, P1, 16)) return 0; int32_t* r = (int32_t*)P1; int px = (int32_t)(P2 & 0xFFFFFFFF), py = (int32_t)(P2 >> 32); return px >= r[0] && px < r[2] && py >= r[1] && py < r[3]; }
static uint64_t f_IsRectEmpty(struct w_proz* w, struct interrupt_frame* f) { if (!wl(w, P1, 16)) return 1; int32_t* r = (int32_t*)P1; return r[0] >= r[2] || r[1] >= r[3]; }
static uint64_t f_CopyRect(struct w_proz* w, struct interrupt_frame* f) { if (!wl(w, P1, 16) || !wl(w, P2, 16)) return 0; memcpy((void*)P1, (void*)P2, 16); return 1; }
static uint64_t f_IntersectRect(struct w_proz* w, struct interrupt_frame* f) {
    if (!wl(w, P1, 16) || !wl(w, P2, 16) || !wl(w, P3, 16)) return 0; int32_t *d = (int32_t*)P1, *a = (int32_t*)P2, *b = (int32_t*)P3;
    int l = a[0] > b[0] ? a[0] : b[0], t = a[1] > b[1] ? a[1] : b[1], r = a[2] < b[2] ? a[2] : b[2], bt = a[3] < b[3] ? a[3] : b[3];
    if (l >= r || t >= bt) { d[0] = d[1] = d[2] = d[3] = 0; return 0; } d[0] = l; d[1] = t; d[2] = r; d[3] = bt; return 1;
}

const struct w_api w_api_gdi[] = {
    A(MoveToEx), A(LineTo), A(Polyline), A(Rectangle), A(RoundRect), A(Ellipse), A(Polygon), A(FillRect), A(FrameRect), A(InvertRect), A(PatBlt), A(DrawEdge), A(DrawFrameControl), A(DrawFocusRect),
    A(SetPixel), AL(SetPixelV, f_SetPixel), A(GetPixel), A(TextOutA), A(TextOutW), A(ExtTextOutA), A(ExtTextOutW), A(GetTextExtentPoint32A), A(GetTextExtentPoint32W), AL(GetTextExtentPointA, f_GetTextExtentPoint32A), AL(GetTextExtentPointW, f_GetTextExtentPoint32W),
    A(GetCharWidth32W), AL(GetCharWidthW, f_GetCharWidth32W), AL(GetCharWidth32A, f_GetCharWidth32W), A(GetTextMetricsW), A(GetTextMetricsA), A(DrawTextA), A(DrawTextW), AL(DrawTextExA, f_DrawTextA), AL(DrawTextExW, f_DrawTextW),
    A(CreateSolidBrush), A(CreateHatchBrush), A(CreatePatternBrush), AL(CreateDIBPatternBrushPt, f_CreatePatternBrush), A(CreateBrushIndirect), A(CreatePen), A(ExtCreatePen), A(CreatePenIndirect),
    A(CreateFontIndirectW), AL(CreateFontIndirectA, f_CreateFontIndirectW), A(CreateFontW), AL(CreateFontA, f_CreateFontW), A(GetStockObject), A(DeleteObject), A(SelectObject), A(GetCurrentObject), A(GetObjectW), AL(GetObjectA, f_GetObjectW),
    A(CreateRectRgn), A(CreateRectRgnIndirect), A(SetRectRgn), A(CombineRgn), A(SelectClipRgn), A(IntersectClipRect), A(GetClipBox), A(PtInRegion), AL(ExcludeClipRect, f_Eins), AL(OffsetClipRgn, f_Eins),
    A(CreateCompatibleDC), AL(CreateICW, f_CreateCompatibleDC), AL(CreateICA, f_CreateCompatibleDC), AL(CreateDCW, f_CreateCompatibleDC), AL(CreateDCA, f_CreateCompatibleDC), A(GetRgnBox), A(RectInRegion), A(DeleteDC), A(SaveDC), A(RestoreDC), A(SetTextColor), A(GetTextColor), A(SetBkColor), A(GetBkColor), A(SetBkMode), A(GetBkMode), A(SetTextAlign), A(GetTextAlign), A(SetROP2), A(GetROP2), A(SetMapMode), AL(GetMapMode, f_Eins),
    A(SetStretchBltMode), A(GetStretchBltMode), AL(SetBrushOrgEx, f_Eins), AL(SetGraphicsMode, f_Eins), AL(SetLayout, f_Null), AL(SetPolyFillMode, f_Eins), AL(SetWindowExtEx, f_Eins), AL(SetViewportExtEx, f_Eins), AL(SetTextCharacterExtra, f_Null), AL(SetTextJustification, f_Eins),
    A(SetViewportOrgEx), A(OffsetViewportOrgEx), A(SetWindowOrgEx), A(SetDCBrushColor), A(SetDCPenColor), A(GetDeviceCaps), A(GetCurrentPositionEx),
    A(CreateCompatibleBitmap), A(CreateBitmap), A(CreateDIBSection), A(CreateDIBitmap), A(StretchDIBits), A(SetDIBitsToDevice), A(SetDIBits), A(GetDIBits), A(BitBlt), A(StretchBlt), A(MaskBlt), A(TransparentBlt), A(AlphaBlend), A(GdiFlush), A(FillRgn),
    A(GetSysColorBrush), A(GetNearestColor), A(EnumFontFamiliesExW), AL(EnumFontFamiliesExA, f_EnumFontFamiliesExW), A(AddFontResourceW), AL(RealizePalette, f_Null), AL(SelectPalette, f_Null), A(CreatePalette), AL(GdiSetBatchLimit, f_Null),
    A(w95k_BlitARGB), A(SetRect), A(OffsetRect), A(InflateRect), A(PtInRect), A(IsRectEmpty), A(CopyRect), A(IntersectRect),
};
const int w_api_gdi_n = (int)(sizeof w_api_gdi / sizeof w_api_gdi[0]);
