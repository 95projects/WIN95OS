/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef PDF_RASTER_H
#define PDF_RASTER_H
/*
 * pdf_raster.h — Vektor-Rasterizer fuer den PDF-Betrachter (Header-only, ohne libc).
 *
 *  - Pfade (Bezier) -> Polygonzuege -> Scanline-Fuellung mit Kantenglaettung
 *    (waagerecht exakter Flaechenanteil, senkrecht 4..16 Teilzeilen), nonzero / even-odd
 *  - Linienzug-Umrandung (Breite, Enden, Ecken, Strichelung) als Vereinigung von Teilpolygonen
 *  - Zeichenflaeche ARGB (nicht vormultipliziert), Beschneidung (Rechteck + Maske),
 *    weiche Masken, Mischmodi, Farbquellen (einfarbig oder per Funktion)
 *  - Bandweises Arbeiten, wenn der Arbeitsspeicher fuer alle Kanten nicht reicht
 */
#include <stdint.h>
#include <stddef.h>
#include "pdf_math.h"

/* ───────── Matrix (PDF-Konvention: x' = a x + c y + e, y' = b x + d y + f) ───────── */
typedef struct { double a, b, c, d, e, f; } pm_t;
static inline pm_t pm_ident(void) { pm_t m = { 1, 0, 0, 1, 0, 0 }; return m; }
static inline pm_t pm_make(double a, double b, double c, double d, double e, double f) { pm_t m = { a, b, c, d, e, f }; return m; }
/* erst m, dann n */
static inline pm_t pm_mul(pm_t m, pm_t n) {
    pm_t r;
    r.a = m.a * n.a + m.b * n.c; r.b = m.a * n.b + m.b * n.d;
    r.c = m.c * n.a + m.d * n.c; r.d = m.c * n.b + m.d * n.d;
    r.e = m.e * n.a + m.f * n.c + n.e; r.f = m.e * n.b + m.f * n.d + n.f;
    return r;
}
static inline void pm_pt(const pm_t* m, double x, double y, double* ox, double* oy) {
    *ox = m->a * x + m->c * y + m->e; *oy = m->b * x + m->d * y + m->f;
}
static inline double pm_det(const pm_t* m) { return m->a * m->d - m->b * m->c; }
static inline int pm_inv(const pm_t* m, pm_t* o) {
    double det = pm_det(m);
    if (det > -1e-14 && det < 1e-14) return 0;
    double id = 1.0 / det;
    o->a = m->d * id; o->b = -m->b * id; o->c = -m->c * id; o->d = m->a * id;
    o->e = -(m->e * o->a + m->f * o->c); o->f = -(m->e * o->b + m->f * o->d);
    return 1;
}
static inline double pm_scale(const pm_t* m) { double d = pm_abs(pm_det(m)); return d > 0 ? pm_sqrt(d) : 0; }

/* ───────── Arbeitsspeicher (Stapel) ───────── */
typedef struct { uint8_t* base; size_t cap, pos; } rscratch;
static inline void* rs_alloc(rscratch* S, size_t n) {
    size_t p = (S->pos + 15) & ~(size_t)15;
    if (n > S->cap || p > S->cap - n) return 0;
    S->pos = p + n; return S->base + p;
}

/* ───────── Pfad (Benutzerraum, Doppelte Genauigkeit) ───────── */
enum { RP_M = 0, RP_L, RP_C, RP_Z };
typedef struct {
    uint8_t* op; double* pt; int nop, cop, npt, cpt;
    double sx, sy, cx, cy; int hat_punkt; int voll;
} rpath;
static inline void rp_init(rpath* p, uint8_t* op, int cop, double* pt, int cpt) {
    p->op = op; p->pt = pt; p->nop = 0; p->cop = cop; p->npt = 0; p->cpt = cpt;
    p->sx = p->sy = p->cx = p->cy = 0; p->hat_punkt = 0; p->voll = 0;
}
static inline void rp_clear(rpath* p) { p->nop = 0; p->npt = 0; p->hat_punkt = 0; p->voll = 0; }
static inline int rp_op(rpath* p, int op, int np) {
    if (p->nop >= p->cop || p->npt + np > p->cpt) { p->voll = 1; return 0; }
    p->op[p->nop++] = (uint8_t)op; return 1;
}
static inline void rp_move(rpath* p, double x, double y) {
    if (p->nop > 0 && p->op[p->nop - 1] == RP_M) { p->pt[2 * (p->npt - 1)] = x; p->pt[2 * (p->npt - 1) + 1] = y; }
    else { if (!rp_op(p, RP_M, 1)) return; p->pt[2 * p->npt] = x; p->pt[2 * p->npt + 1] = y; p->npt++; }
    p->sx = p->cx = x; p->sy = p->cy = y; p->hat_punkt = 1;
}
static inline void rp_line(rpath* p, double x, double y) {
    if (!p->hat_punkt) { rp_move(p, x, y); return; }
    if (p->nop > 0 && p->op[p->nop - 1] == RP_Z) rp_move(p, p->sx, p->sy);
    if (!rp_op(p, RP_L, 1)) return;
    p->pt[2 * p->npt] = x; p->pt[2 * p->npt + 1] = y; p->npt++; p->cx = x; p->cy = y;
}
static inline void rp_curve(rpath* p, double x1, double y1, double x2, double y2, double x3, double y3) {
    if (!p->hat_punkt) rp_move(p, x1, y1);
    if (p->nop > 0 && p->op[p->nop - 1] == RP_Z) rp_move(p, p->sx, p->sy);
    if (!rp_op(p, RP_C, 3)) return;
    double* q = p->pt + 2 * p->npt;
    q[0] = x1; q[1] = y1; q[2] = x2; q[3] = y2; q[4] = x3; q[5] = y3; p->npt += 3; p->cx = x3; p->cy = y3;
}
static inline void rp_quad(rpath* p, double x1, double y1, double x2, double y2) {
    double x0 = p->cx, y0 = p->cy;
    rp_curve(p, x0 + 2.0 / 3 * (x1 - x0), y0 + 2.0 / 3 * (y1 - y0), x2 + 2.0 / 3 * (x1 - x2), y2 + 2.0 / 3 * (y1 - y2), x2, y2);
}
static inline void rp_close(rpath* p) {
    if (!p->hat_punkt) return;
    if (p->nop > 0 && p->op[p->nop - 1] == RP_Z) return;
    if (!rp_op(p, RP_Z, 0)) return;
    p->cx = p->sx; p->cy = p->sy;
}
static inline void rp_rect(rpath* p, double x, double y, double w, double h) {
    rp_move(p, x, y); rp_line(p, x + w, y); rp_line(p, x + w, y + h); rp_line(p, x, y + h); rp_close(p);
}

/* ───────── Polygonzug (Float) ───────── */
typedef struct { float x, y; } rpt;
typedef struct {
    rpt* p; int n, cap;
    int* sub; uint8_t* closed; int nsub, capsub;
    uint8_t* smooth;                 /* optional: 1 = innerer Punkt einer Kurve */
    int voll;
} rpoly;
static int rpoly_init(rpoly* P, rscratch* S, int cap, int capsub, int mit_smooth) {
    P->p = (rpt*)rs_alloc(S, sizeof(rpt) * (size_t)cap);
    P->sub = (int*)rs_alloc(S, sizeof(int) * (size_t)capsub);
    P->closed = (uint8_t*)rs_alloc(S, (size_t)capsub);
    P->smooth = mit_smooth ? (uint8_t*)rs_alloc(S, (size_t)cap) : 0;
    P->n = 0; P->cap = cap; P->nsub = 0; P->capsub = capsub; P->voll = 0;
    return P->p && P->sub && P->closed && (!mit_smooth || P->smooth);
}
static inline void rpoly_neu(rpoly* P) {
    if (P->nsub >= P->capsub) { P->voll = 1; return; }
    P->sub[P->nsub] = P->n; P->closed[P->nsub] = 0; P->nsub++;
}
static inline void rpoly_pkt(rpoly* P, double x, double y, int smooth) {
    if (P->n >= P->cap) { P->voll = 1; return; }
    P->p[P->n].x = (float)x; P->p[P->n].y = (float)y;
    if (P->smooth) P->smooth[P->n] = (uint8_t)smooth;
    P->n++;
}

/* Pfad (Benutzerraum) mit Matrix M in Polygonzuege umsetzen; tol = erlaubte Abweichung (Zielraum) */
static void rp_flatten(const rpath* p, const pm_t* M, double tol, rpoly* out) {
    int pi = 0; double cx = 0, cy = 0, sx = 0, sy = 0; int offen = 0;
    for (int i = 0; i < p->nop; i++) {
        switch (p->op[i]) {
        case RP_M: {
            double x, y; pm_pt(M, p->pt[2 * pi], p->pt[2 * pi + 1], &x, &y); pi++;
            rpoly_neu(out); rpoly_pkt(out, x, y, 0); cx = sx = x; cy = sy = y; offen = 1; break; }
        case RP_L: {
            double x, y; pm_pt(M, p->pt[2 * pi], p->pt[2 * pi + 1], &x, &y); pi++;
            if (!offen) { rpoly_neu(out); rpoly_pkt(out, cx, cy, 0); offen = 1; }
            rpoly_pkt(out, x, y, 0); cx = x; cy = y; break; }
        case RP_C: {
            double x1, y1, x2, y2, x3, y3;
            pm_pt(M, p->pt[2 * pi], p->pt[2 * pi + 1], &x1, &y1);
            pm_pt(M, p->pt[2 * pi + 2], p->pt[2 * pi + 3], &x2, &y2);
            pm_pt(M, p->pt[2 * pi + 4], p->pt[2 * pi + 5], &x3, &y3); pi += 3;
            if (!offen) { rpoly_neu(out); rpoly_pkt(out, cx, cy, 0); offen = 1; }
            double ddx1 = cx - 2 * x1 + x2, ddy1 = cy - 2 * y1 + y2, ddx2 = x1 - 2 * x2 + x3, ddy2 = y1 - 2 * y2 + y3;
            double m1 = ddx1 * ddx1 + ddy1 * ddy1, m2 = ddx2 * ddx2 + ddy2 * ddy2; if (m2 > m1) m1 = m2;
            double mm = pm_sqrt(m1);
            int n = (int)pm_ceil(pm_sqrt(0.75 * mm / tol)); if (n < 1) n = 1; if (n > 200) n = 200;
            for (int k = 1; k <= n; k++) {
                double t = (double)k / n, u = 1 - t;
                double b0 = u * u * u, b1 = 3 * u * u * t, b2 = 3 * u * t * t, b3 = t * t * t;
                if (k == n) rpoly_pkt(out, x3, y3, 0);
                else rpoly_pkt(out, b0 * cx + b1 * x1 + b2 * x2 + b3 * x3, b0 * cy + b1 * y1 + b2 * y2 + b3 * y3, 1);
            }
            cx = x3; cy = y3; break; }
        case RP_Z:
            if (out->nsub > 0 && offen) out->closed[out->nsub - 1] = 1;
            cx = sx; cy = sy; offen = 0; break;
        }
    }
}

/* ───────── Scanline-Fuellung ───────── */
typedef void (*rrow_fn)(void* ud, int y, int x0, int x1, const uint8_t* cov);
typedef struct { float y0, y1, x0, dxdy; int dir; int pad; } r_edge;
typedef struct { float x; int dir; } r_cross;

static int r_fill_band(rscratch* S, const rpoly* P, int evenodd, int r0, int r1, int bx0, int bx1, int SS, rrow_fn fn, void* ud) {
    size_t mark = S->pos;
    int rows = r1 - r0, w = bx1 - bx0;
    /* Kanten zaehlen */
    int ne = 0;
    for (int s = 0; s < P->nsub; s++) {
        int a = P->sub[s], b = (s + 1 < P->nsub) ? P->sub[s + 1] : P->n;
        if (b - a < 2) continue;
        for (int i = a; i < b; i++) {
            const rpt* p = &P->p[i]; const rpt* q = &P->p[(i + 1 < b) ? i + 1 : a];
            if (p->y == q->y) continue;
            float y0 = p->y < q->y ? p->y : q->y, y1 = p->y < q->y ? q->y : p->y;
            if (y1 <= (float)r0 || y0 >= (float)r1) continue;
            ne++;
        }
    }
    if (ne == 0) return 0;
    r_edge* E = (r_edge*)rs_alloc(S, sizeof(r_edge) * (size_t)ne);
    int* nxt = (int*)rs_alloc(S, sizeof(int) * (size_t)ne);
    int* head = (int*)rs_alloc(S, sizeof(int) * (size_t)rows);
    int* act = (int*)rs_alloc(S, sizeof(int) * (size_t)ne);
    r_cross* X = (r_cross*)rs_alloc(S, sizeof(r_cross) * (size_t)ne);
    float* acc = (float*)rs_alloc(S, sizeof(float) * (size_t)(w + 2));
    float* dif = (float*)rs_alloc(S, sizeof(float) * (size_t)(w + 2));
    uint8_t* cov = (uint8_t*)rs_alloc(S, (size_t)(w + 2));
    if (!E || !nxt || !head || !act || !X || !acc || !dif || !cov) { S->pos = mark; return -1; }
    for (int i = 0; i < rows; i++) head[i] = -1;
    for (int i = 0; i < w + 2; i++) { acc[i] = 0; dif[i] = 0; }
    int k = 0;
    for (int s = 0; s < P->nsub; s++) {
        int a = P->sub[s], b = (s + 1 < P->nsub) ? P->sub[s + 1] : P->n;
        if (b - a < 2) continue;
        for (int i = a; i < b; i++) {
            const rpt* p = &P->p[i]; const rpt* q = &P->p[(i + 1 < b) ? i + 1 : a];
            if (p->y == q->y) continue;
            const rpt *lo = p, *hi = q; int dir = 1;
            if (p->y > q->y) { lo = q; hi = p; dir = -1; }
            if (hi->y <= (float)r0 || lo->y >= (float)r1) continue;
            E[k].y0 = lo->y; E[k].y1 = hi->y; E[k].x0 = lo->x; E[k].dir = dir;
            E[k].dxdy = (hi->x - lo->x) / (hi->y - lo->y);
            int row = (int)(lo->y < (float)r0 ? 0.0f : lo->y - (float)r0);
            if (row >= rows) row = rows - 1;
            nxt[k] = head[row]; head[row] = k; k++;
        }
    }
    int nact = 0;
    float W = 1.0f;
    float scale = 255.0f / (float)SS;
    for (int r = 0; r < rows; r++) {
        for (int e = head[r]; e >= 0; e = nxt[e]) act[nact++] = e;
        if (nact == 0) continue;
        int xmin = w + 1, xmax = -1;
        for (int sub = 0; sub < SS; sub++) {
            float ys = (float)(r0 + r) + ((float)sub + 0.5f) / (float)SS;
            int nc = 0;
            for (int i = 0; i < nact; i++) {
                const r_edge* e = &E[act[i]];
                if (ys < e->y0 || ys >= e->y1) continue;
                float x = e->x0 + (ys - e->y0) * e->dxdy;
                int j = nc++;
                while (j > 0 && X[j - 1].x > x) { X[j] = X[j - 1]; j--; }
                X[j].x = x; X[j].dir = e->dir;
            }
            int wind = 0;
            for (int i = 0; i + 1 < nc; i++) {
                if (evenodd) wind ^= 1; else wind += X[i].dir;
                if (wind == 0) continue;
                float xa = X[i].x, xb = X[i + 1].x;
                if (xa < (float)bx0) xa = (float)bx0;
                if (xb > (float)bx1) xb = (float)bx1;
                if (xb <= xa) continue;
                xa -= (float)bx0; xb -= (float)bx0;
                int ia = (int)xa, ib = (int)xb;
                if (ia < xmin) xmin = ia;
                if (ib > xmax) xmax = ib;
                if (ia == ib) acc[ia] += (xb - xa) * W;
                else {
                    acc[ia] += ((float)(ia + 1) - xa) * W;
                    dif[ia + 1] += W; dif[ib] -= W;
                    acc[ib] += (xb - (float)ib) * W;
                }
            }
        }
        if (xmax >= 0) {
            if (xmax > w - 1) xmax = w - 1;
            float run = 0;
            for (int x = 0; x < xmin; x++) { cov[x] = 0; }
            for (int x = xmin; x <= xmax; x++) {
                run += dif[x];
                float v = (acc[x] + run) * scale + 0.5f;
                if (v > 255.0f) v = 255.0f;
                cov[x] = (uint8_t)(v < 0 ? 0 : v);
                acc[x] = 0; dif[x] = 0;
            }
            acc[w] = acc[w + 1] = 0; dif[w] = dif[w + 1] = 0; dif[xmax + 1] = 0;
            fn(ud, r0 + r, bx0 + xmin, bx0 + xmax + 1, cov + 0 - 0);
        }
        /* abgelaufene Kanten entfernen */
        int m = 0;
        for (int i = 0; i < nact; i++) if (E[act[i]].y1 > (float)(r0 + r + 1)) act[m++] = act[i];
        nact = m;
    }
    S->pos = mark;
    return 0;
}

/* Fuellt den Polygonzug; fn bekommt je Zeile [x0,x1) und Abdeckung (cov[] ist ab Index 0 = Spalte bx0!). */
typedef struct { int bx0; rrow_fn fn; void* ud; } r_wrap;
static void r_wrapfn(void* ud, int y, int x0, int x1, const uint8_t* cov) {
    r_wrap* w = (r_wrap*)ud; w->fn(w->ud, y, x0, x1, cov - w->bx0);
}
static void r_fill_poly(rscratch* S, const rpoly* P, int evenodd, int cx0, int cy0, int cx1, int cy1, rrow_fn fn, void* ud) {
    if (P->n < 2 || cx1 <= cx0 || cy1 <= cy0) return;
    float minx = 1e30f, maxx = -1e30f, miny = 1e30f, maxy = -1e30f;
    for (int i = 0; i < P->n; i++) {
        float x = P->p[i].x, y = P->p[i].y;
        if (x < minx) minx = x; if (x > maxx) maxx = x; if (y < miny) miny = y; if (y > maxy) maxy = y;
    }
    if (!(minx == minx) || !(maxy == maxy)) return;
    int bx0 = cx0, bx1 = cx1, by0 = cy0, by1 = cy1;
    if (minx > (float)bx0) bx0 = (int)pm_floor(minx);
    if (maxx < (float)bx1) bx1 = (int)pm_ceil(maxx) + 1;
    if (miny > (float)by0) by0 = (int)pm_floor(miny);
    if (maxy < (float)by1) by1 = (int)pm_ceil(maxy) + 1;
    if (bx0 < cx0) bx0 = cx0; if (bx1 > cx1) bx1 = cx1; if (by0 < cy0) by0 = cy0; if (by1 > cy1) by1 = cy1;
    if (bx1 <= bx0 || by1 <= by0) return;
    int bh = by1 - by0;
    int SS = bh <= 24 ? 16 : bh <= 96 ? 8 : 4;
    r_wrap wr; wr.bx0 = bx0; wr.fn = fn; wr.ud = ud;
    int band = bh;
    for (int r = by0; r < by1;) {
        int rr = r + band; if (rr > by1) rr = by1;
        int res = r_fill_band(S, P, evenodd, r, rr, bx0, bx1, SS, r_wrapfn, &wr);
        if (res < 0) { if (band <= 1) return; band = (band + 1) / 2; continue; }
        r = rr;
    }
}

/* ───────── Zeichenflaeche ───────── */
typedef struct { uint32_t* px; int w, h; int ox, oy; } rcanvas;   /* deckt Zielpixel [ox,ox+w) x [oy,oy+h) */

enum { BM_NORMAL = 0, BM_MULTIPLY, BM_SCREEN, BM_OVERLAY, BM_DARKEN, BM_LIGHTEN, BM_COLORDODGE, BM_COLORBURN,
       BM_HARDLIGHT, BM_SOFTLIGHT, BM_DIFFERENCE, BM_EXCLUSION };

static inline int r_bm_kanal(int mode, int cb, int cs) {   /* 0..255 */
    switch (mode) {
    case BM_MULTIPLY: return cb * cs / 255;
    case BM_SCREEN: return cb + cs - cb * cs / 255;
    case BM_OVERLAY: return (cb <= 127) ? 2 * cb * cs / 255 : 255 - 2 * (255 - cb) * (255 - cs) / 255;
    case BM_DARKEN: return cb < cs ? cb : cs;
    case BM_LIGHTEN: return cb > cs ? cb : cs;
    case BM_COLORDODGE: if (cb == 0) return 0; if (cs >= 255) return 255; { int v = cb * 255 / (255 - cs); return v > 255 ? 255 : v; }
    case BM_COLORBURN: if (cb >= 255) return 255; if (cs == 0) return 0; { int v = 255 - (255 - cb) * 255 / cs; return v < 0 ? 0 : v; }
    case BM_HARDLIGHT: return (cs <= 127) ? 2 * cb * cs / 255 : 255 - 2 * (255 - cb) * (255 - cs) / 255;
    case BM_SOFTLIGHT: {
        double b = cb / 255.0, s = cs / 255.0, r;
        if (s <= 0.5) r = b - (1 - 2 * s) * b * (1 - b);
        else { double d = (b <= 0.25) ? ((16 * b - 12) * b + 4) * b : pm_sqrt(b); r = b + (2 * s - 1) * (d - b); }
        int v = (int)(r * 255 + 0.5); return v < 0 ? 0 : v > 255 ? 255 : v; }
    case BM_DIFFERENCE: return cb > cs ? cb - cs : cs - cb;
    case BM_EXCLUSION: return cb + cs - 2 * cb * cs / 255;
    default: return cs;
    }
}

/* ein Pixel: d = Ziel (ARGB), s = Quellfarbe (RGB, Alpha ignoriert), a = Quell-Alpha 0..255 */
static inline uint32_t r_mische(uint32_t d, uint32_t s, int a, int mode) {
    if (a <= 0) return d;
    int da = (int)(d >> 24);
    int dr = (int)((d >> 16) & 255), dg = (int)((d >> 8) & 255), db = (int)(d & 255);
    int sr = (int)((s >> 16) & 255), sg = (int)((s >> 8) & 255), sb = (int)(s & 255);
    if (mode == BM_NORMAL && da == 255) {
        if (a >= 255) return 0xFF000000u | (s & 0xFFFFFFu);
        dr += ((sr - dr) * a + 127) / 255; dg += ((sg - dg) * a + 127) / 255; db += ((sb - db) * a + 127) / 255;
        return 0xFF000000u | ((uint32_t)dr << 16) | ((uint32_t)dg << 8) | (uint32_t)db;
    }
    if (da == 0) return ((uint32_t)a << 24) | (s & 0xFFFFFFu);
    if (mode != BM_NORMAL) {
        int br = r_bm_kanal(mode, dr, sr), bg = r_bm_kanal(mode, dg, sg), bb = r_bm_kanal(mode, db, sb);
        sr = (sr * (255 - da) + br * da) / 255; sg = (sg * (255 - da) + bg * da) / 255; sb = (sb * (255 - da) + bb * da) / 255;
    }
    int ao = a + da * (255 - a) / 255;
    if (ao <= 0) return 0;
    /* co = (1 - a/ao) cb + (a/ao) cs */
    int ra = a * 256 / ao;
    int rr = (dr * (256 - ra) + sr * ra) >> 8, rg = (dg * (256 - ra) + sg * ra) >> 8, rb = (db * (256 - ra) + sb * ra) >> 8;
    return ((uint32_t)ao << 24) | ((uint32_t)rr << 16) | ((uint32_t)rg << 8) | (uint32_t)rb;
}

/* Beschneidung: Rechteck (+ Maske ueber dem Rechteck, Zeilenbreite x1-x0) */
typedef struct { int x0, y0, x1, y1; const uint8_t* mask; int mx0, my0, mw; } rclip;   /* mask: Zeilenbreite mw, links oben = (mx0,my0) */
/* weiche Maske (Soft Mask): Bereich [x0,x0+w) x [y0,y0+h), ausserhalb gilt aussen */
typedef struct { const uint8_t* m; int x0, y0, w, h; uint8_t aussen; } rsoft;

typedef uint32_t (*rsrc_fn)(void* ud, int x, int y);   /* liefert ARGB */
typedef struct {
    rcanvas* cv; const rclip* clip; const rsoft* soft;
    uint32_t farbe;           /* 0x00RRGGBB, wenn fn == 0 */
    rsrc_fn fn; void* fud;
    int alpha;                /* 0..255 */
    int mode;
} rpaint;

static void r_malen(void* ud, int y, int x0, int x1, const uint8_t* cov) {
    const rpaint* P = (const rpaint*)ud;
    const rcanvas* cv = P->cv;
    int ly = y - cv->oy;
    if (ly < 0 || ly >= cv->h) return;
    if (x0 < cv->ox) x0 = cv->ox; if (x1 > cv->ox + cv->w) x1 = cv->ox + cv->w;
    uint32_t* row = cv->px + (size_t)ly * (size_t)cv->w - cv->ox;
    const rclip* cl = P->clip;
    if (cl) {
        if (y < cl->y0 || y >= cl->y1) return;
        if (x0 < cl->x0) x0 = cl->x0; if (x1 > cl->x1) x1 = cl->x1;
    }
    const uint8_t* mrow = (cl && cl->mask) ? cl->mask + (size_t)(y - cl->my0) * (size_t)cl->mw - cl->mx0 : 0;
    const rsoft* sm = P->soft;
    for (int x = x0; x < x1; x++) {
        int a = cov[x];
        if (!a) continue;
        if (mrow) { a = a * mrow[x] / 255; if (!a) continue; }
        if (sm) {
            int v = sm->aussen;
            int sx = x - sm->x0, sy = y - sm->y0;
            if (sx >= 0 && sy >= 0 && sx < sm->w && sy < sm->h) v = sm->m[(size_t)sy * (size_t)sm->w + (size_t)sx];
            a = a * v / 255; if (!a) continue;
        }
        if (P->alpha < 255) a = a * P->alpha / 255;
        uint32_t c = P->farbe;
        if (P->fn) {
            c = P->fn(P->fud, x, y);
            int ca = (int)(c >> 24);
            if (ca == 0) continue;
            if (ca < 255) a = a * ca / 255;
        }
        row[x] = r_mische(row[x], c, a, P->mode);
    }
}

/* Maske aufbauen: coverage in eine Byte-Zeile des Rechtecks schreiben (nur schreiben, nicht mischen) */
typedef struct { uint8_t* m; int x0, y0, x1, y1; const rclip* alt; } rmaskb;
static void r_maskzeile(void* ud, int y, int x0, int x1, const uint8_t* cov) {
    rmaskb* B = (rmaskb*)ud;
    if (y < B->y0 || y >= B->y1) return;
    if (x0 < B->x0) x0 = B->x0; if (x1 > B->x1) x1 = B->x1;
    uint8_t* row = B->m + (size_t)(y - B->y0) * (size_t)(B->x1 - B->x0) - B->x0;
    for (int x = x0; x < x1; x++) row[x] = cov[x];
}

/* ───────── Umrandung (Stroke) ───────── */
typedef struct {
    double breite; int cap;      /* 0 butt, 1 round, 2 square */
    int join;                    /* 0 miter, 1 round, 2 bevel */
    double miter;
    const double* dash; int ndash; double phase;
    double min_dev;              /* kleinste Breite im Zielraum */
} rstroke;

typedef struct {
    rpoly* out; const pm_t* M; rrow_fn fn; void* ud; rscratch* S;
    int cx0, cy0, cx1, cy1; int evenodd;
    double scale;
} r_st;

static void r_st_flush(r_st* s) {
    if (s->out->n > 0) {
        size_t m = s->S->pos;
        r_fill_poly(s->S, s->out, 0, s->cx0, s->cy0, s->cx1, s->cy1, s->fn, s->ud);
        s->S->pos = m;
    }
    s->out->n = 0; s->out->nsub = 0; s->out->voll = 0;
}
/* Teilpolygon (Benutzerraum) -> Zielraum, Orientierung positiv machen, anhaengen */
static void r_st_poly(r_st* s, const double* xy, int n) {
    rpoly* o = s->out;
    if (n < 3) return;
    if (o->n + n > o->cap - 4 || o->nsub + 1 >= o->capsub) r_st_flush(s);
    if (o->n + n > o->cap || o->nsub + 1 > o->capsub) return;
    double area = 0, px = 0, py = 0, fx = 0, fy = 0;
    int base = o->n;
    rpoly_neu(o);
    for (int i = 0; i < n; i++) {
        double x, y; pm_pt(s->M, xy[2 * i], xy[2 * i + 1], &x, &y);
        rpoly_pkt(o, x, y, 0);
        if (i == 0) { fx = x; fy = y; } else area += px * y - x * py;
        px = x; py = y;
    }
    area += px * fy - fx * py;
    if (area < 0) {   /* umkehren */
        for (int i = 0, j = n - 1; i < j; i++, j--) { rpt t = o->p[base + i]; o->p[base + i] = o->p[base + j]; o->p[base + j] = t; }
    }
    o->closed[o->nsub - 1] = 1;
}
static void r_st_scheibe(r_st* s, double cx, double cy, double hw) {
    double r_dev = hw * s->scale;
    int n = 8 + (int)(r_dev * 1.2); if (n > 48) n = 48;
    double pts[2 * 56];
    for (int i = 0; i < n; i++) {
        double a = 6.283185307179586 * i / n;
        pts[2 * i] = cx + hw * pm_cos(a); pts[2 * i + 1] = cy + hw * pm_sin(a);
    }
    r_st_poly(s, pts, n);
}
/* Verbindung am Punkt v zwischen Richtung d1 (ein) und d2 (aus), jeweils Einheitsvektoren */
static void r_st_ecke(r_st* s, double vx, double vy, double d1x, double d1y, double d2x, double d2y, double hw, int join, double miter, int glatt) {
    double cr = d1x * d2y - d1y * d2x, dt = d1x * d2x + d1y * d2y;
    if (pm_abs(cr) < 1e-9 && dt > 0) return;   /* gerade */
    double sgn = cr > 0 ? -1.0 : 1.0;          /* aussen liegt die Seite gegenueber der Drehrichtung */
    double n1x = -d1y * sgn, n1y = d1x * sgn, n2x = -d2y * sgn, n2y = d2x * sgn;
    double ax = vx + n1x * hw, ay = vy + n1y * hw, bx = vx + n2x * hw, by = vy + n2y * hw;
    if (join == 1 && !glatt) { r_st_scheibe(s, vx, vy, hw); return; }
    if (join == 0 || glatt) {
        /* Gehrung: Laenge/Breite = 1/sin(phi/2), cos(phi) = -dt  (phi = Innenwinkel) */
        double sinh2 = pm_sqrt((1 + dt) / 2);   /* cos(theta/2) mit theta = Ablenkwinkel */
        double lim = glatt ? 1e30 : miter;
        if (sinh2 > 1e-6 && 1.0 / sinh2 <= lim && dt > -0.9999) {
            double mx = n1x + n2x, my = n1y + n2y, ml = pm_sqrt(mx * mx + my * my);
            if (ml > 1e-9) {
                double len = hw / sinh2; mx /= ml; my /= ml;
                double q[10] = { vx, vy, ax, ay, vx + mx * len, vy + my * len, bx, by, vx, vy };
                r_st_poly(s, q, 4);
                return;
            }
        }
    }
    double q[6] = { vx, vy, ax, ay, bx, by };
    r_st_poly(s, q, 3);
}
static void r_st_strecke(r_st* s, double x0, double y0, double x1, double y1, double hw, double ext0, double ext1) {
    double dx = x1 - x0, dy = y1 - y0, l = pm_sqrt(dx * dx + dy * dy);
    if (l < 1e-12) return;
    dx /= l; dy /= l;
    double nx = -dy * hw, ny = dx * hw;
    x0 -= dx * ext0; y0 -= dy * ext0; x1 += dx * ext1; y1 += dy * ext1;
    double q[8] = { x0 + nx, y0 + ny, x1 + nx, y1 + ny, x1 - nx, y1 - ny, x0 - nx, y0 - ny };
    r_st_poly(s, q, 4);
}

/* Ein offener oder geschlossener Linienzug (Benutzerraum, double) */
static void r_st_zug(r_st* s, const double* P, const uint8_t* gl, int n, int closed, const rstroke* st, double hw) {
    /* doppelte Punkte entfernen */
    if (n < 1) return;
    /* Arbeit direkt auf P, Duplikate uebersprungen */
    int cnt = n;
    if (cnt == 1) {
        if (st->cap == 1) r_st_scheibe(s, P[0], P[1], hw);
        else if (st->cap == 2) { double q[8] = { P[0] - hw, P[1] - hw, P[0] + hw, P[1] - hw, P[0] + hw, P[1] + hw, P[0] - hw, P[1] + hw }; r_st_poly(s, q, 4); }
        return;
    }
    int segs = closed ? cnt : cnt - 1;
    for (int i = 0; i < segs; i++) {
        int j = (i + 1) % cnt;
        double ext0 = 0, ext1 = 0;
        if (!closed && st->cap == 2) { if (i == 0) ext0 = hw; if (i == segs - 1) ext1 = hw; }
        r_st_strecke(s, P[2 * i], P[2 * i + 1], P[2 * j], P[2 * j + 1], hw, ext0, ext1);
    }
    /* Ecken */
    int von = closed ? 0 : 1, bis = closed ? cnt : cnt - 1;
    for (int i = von; i < bis; i++) {
        int a = (i + cnt - 1) % cnt, b = (i + 1) % cnt;
        double d1x = P[2 * i] - P[2 * a], d1y = P[2 * i + 1] - P[2 * a + 1];
        double d2x = P[2 * b] - P[2 * i], d2y = P[2 * b + 1] - P[2 * i + 1];
        double l1 = pm_sqrt(d1x * d1x + d1y * d1y), l2 = pm_sqrt(d2x * d2x + d2y * d2y);
        if (l1 < 1e-12 || l2 < 1e-12) continue;
        r_st_ecke(s, P[2 * i], P[2 * i + 1], d1x / l1, d1y / l1, d2x / l2, d2y / l2, hw, st->join, st->miter, gl ? gl[i] : 0);
    }
    if (!closed && st->cap == 1) {
        r_st_scheibe(s, P[0], P[1], hw);
        r_st_scheibe(s, P[2 * (cnt - 1)], P[2 * (cnt - 1) + 1], hw);
    }
}

/* Umrandung des Pfads p (Benutzerraum), CTM M. Die Ergebnisse gehen zeilenweise an fn. */
static void r_stroke_path(rscratch* S, const rpath* p, const pm_t* M, const rstroke* st,
                          int cx0, int cy0, int cx1, int cy1, rrow_fn fn, void* ud) {
    double sc = pm_scale(M);
    if (sc <= 0) return;
    size_t mark0 = S->pos;
    double hw = st->breite / 2;
    if (hw * 2 * sc < st->min_dev) hw = st->min_dev / sc / 2;
    /* Polygonzug im Benutzerraum */
    rpoly U;
    pm_t I = pm_ident();
    int capp = 400000, capsub = 40000;
    for (;;) {
        S->pos = mark0;
        if (rpoly_init(&U, S, capp, capsub, 1)) break;
        capp /= 2; capsub /= 2; if (capp < 1000) return;
    }
    rp_flatten(p, &I, 0.12 / sc, &U);
    /* Ausgabepolygone */
    rpoly O;
    int ocap = 300000, osub = 60000;
    size_t m1 = S->pos;
    for (;;) {
        S->pos = m1;
        if (rpoly_init(&O, S, ocap, osub, 0)) break;
        ocap /= 2; osub /= 2; if (ocap < 1000) { S->pos = mark0; return; }
    }
    double* buf = (double*)rs_alloc(S, sizeof(double) * 2 * 4096);
    uint8_t* gbuf = (uint8_t*)rs_alloc(S, 4096);
    if (!buf || !gbuf) { S->pos = mark0; return; }
    r_st s; s.out = &O; s.M = M; s.fn = fn; s.ud = ud; s.S = S;
    s.cx0 = cx0; s.cy0 = cy0; s.cx1 = cx1; s.cy1 = cy1; s.evenodd = 0; s.scale = sc;
    for (int sp = 0; sp < U.nsub; sp++) {
        int a = U.sub[sp], b = (sp + 1 < U.nsub) ? U.sub[sp + 1] : U.n;
        int closed = U.closed[sp];
        int cnt = 0;
        for (int i = a; i < b && cnt < 4096; i++) {
            double x = U.p[i].x, y = U.p[i].y;
            if (cnt > 0 && pm_abs(x - buf[2 * (cnt - 1)]) < 1e-9 && pm_abs(y - buf[2 * (cnt - 1) + 1]) < 1e-9) continue;
            buf[2 * cnt] = x; buf[2 * cnt + 1] = y; gbuf[cnt] = U.smooth[i]; cnt++;
        }
        if (closed && cnt > 1 && pm_abs(buf[0] - buf[2 * (cnt - 1)]) < 1e-9 && pm_abs(buf[1] - buf[2 * (cnt - 1) + 1]) < 1e-9) cnt--;
        if (cnt == 0) continue;
        if (st->ndash > 0 && cnt > 1) {
            /* Strichelung entlang des Zuges */
            double total = 0; for (int i = 0; i < st->ndash; i++) total += st->dash[i];
            if (total > 1e-9) {
                int di = 0; double rest; int on = 1;
                double ph = st->phase; if (ph < 0) ph = 0;
                ph = ph - total * (st->ndash & 1 ? 2 : 1) * pm_floor(ph / (total * (st->ndash & 1 ? 2 : 1)));
                while (ph >= st->dash[di % st->ndash] && (st->dash[di % st->ndash] > 0 || ph > 0)) {
                    ph -= st->dash[di % st->ndash]; di++; on = !on;
                    if (di > 100000) break;
                }
                rest = st->dash[di % st->ndash] - ph;
                double cur[2 * 64]; int cc = 0;
                int segs = closed ? cnt : cnt - 1;
                if (on) { cur[0] = buf[0]; cur[1] = buf[1]; cc = 1; }
                long guard = 0;
                for (int i = 0; i < segs; i++) {
                    int j = (i + 1) % cnt;
                    double x0 = buf[2 * i], y0 = buf[2 * i + 1], x1 = buf[2 * j], y1 = buf[2 * j + 1];
                    double dx = x1 - x0, dy = y1 - y0, L = pm_sqrt(dx * dx + dy * dy), pos = 0;
                    while (L - pos > rest) {
                        pos += rest;
                        double px = x0 + dx * pos / L, py = y0 + dy * pos / L;
                        if (on) {
                            if (cc < 63) { cur[2 * cc] = px; cur[2 * cc + 1] = py; cc++; }
                            r_st_zug(&s, cur, 0, cc, 0, st, hw); cc = 0;
                        } else { cur[0] = px; cur[1] = py; cc = 1; }
                        on = !on; di++;
                        rest = st->dash[di % st->ndash];
                        if (++guard > 2000000) break;
                        if (rest <= 1e-9) rest = 1e-9;
                    }
                    rest -= (L - pos);
                    if (on) { if (cc < 63) { cur[2 * cc] = x1; cur[2 * cc + 1] = y1; cc++; } else { r_st_zug(&s, cur, 0, cc, 0, st, hw); cur[0] = x1; cur[1] = y1; cc = 1; } }
                    if (guard > 2000000) break;
                }
                if (on && cc > 0) r_st_zug(&s, cur, 0, cc, 0, st, hw);
                continue;
            }
        }
        r_st_zug(&s, buf, gbuf, cnt, closed, st, hw);
    }
    r_st_flush(&s);
    S->pos = mark0;
}

/* ───────── Fuellen eines Pfads (Benutzerraum + Matrix) ───────── */
static void r_fill_path(rscratch* S, const rpath* p, const pm_t* M, int evenodd, int cx0, int cy0, int cx1, int cy1, rrow_fn fn, void* ud) {
    size_t mark = S->pos;
    rpoly P; int capp = 600000, capsub = 60000;
    for (;;) {
        S->pos = mark;
        if (rpoly_init(&P, S, capp, capsub, 0)) break;
        capp /= 2; capsub /= 2; if (capp < 1000) { S->pos = mark; return; }
    }
    rp_flatten(p, M, 0.1, &P);
    r_fill_poly(S, &P, evenodd, cx0, cy0, cx1, cy1, fn, ud);
    S->pos = mark;
}

#endif
