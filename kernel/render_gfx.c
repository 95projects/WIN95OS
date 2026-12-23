/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "renderint.h"
#include "pixsimd.h"
#include "cssint.h"
#include "string.h"

/* Zeichenwerkzeuge des Painters: Fuellungen, abgerundete Ecken, Rahmen, Schatten, Farbverlaeufe.
 * Alles in ganzen Zahlen (der Kernel hat keine Gleitkomma-Einheit). */

static inline int imin_(int a, int b) { return a < b ? a : b; }
static inline int imax_(int a, int b) { return a > b ? a : b; }
static inline int klemme_(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

long gx_isqrt(long v) {
    if (v <= 0) return 0;
    long x = v, y = (x + 1) / 2;
    while (y < x) { x = y; y = (x + v / x) / 2; }
    return x;
}

uint32_t gx_dunkler(uint32_t c, int pct) {
    uint32_t r = ((c >> 16) & 255) * (uint32_t)pct / 100, g = ((c >> 8) & 255) * (uint32_t)pct / 100, b = (c & 255) * (uint32_t)pct / 100;
    if (r > 255) r = 255;
    if (g > 255) g = 255;
    if (b > 255) b = 255;
    return (c & 0xFF000000u) | (r << 16) | (g << 8) | b;
}

/* ─── Fuellungen ─── */

void gx_span(struct canvas* cv, int y, int x0, int x1, uint32_t c, int a) {
    if (y < cv->cy0 || y >= cv->cy1) return;
    if (x0 < cv->cx0) x0 = cv->cx0;
    if (x1 > cv->cx1) x1 = cv->cx1;
    if (x0 >= x1) return;
    a = a * (int)(c >> 24) / 255;
    if (a <= 0) return;
    uint32_t* d = cv->px + (long)y * cv->w + x0;
    int n = x1 - x0;
    if (a >= 255) { uint32_t v = c & 0xFFFFFF; while (n--) *d++ = v; return; }
    px_blend_span(d, n, c, a);
}

void gx_rect(struct canvas* cv, int x0, int y0, int x1, int y1, uint32_t c) {
    if ((c >> 24) == 0) return;
    if (y0 < cv->cy0) y0 = cv->cy0;
    if (y1 > cv->cy1) y1 = cv->cy1;
    for (int y = y0; y < y1; y++) gx_span(cv, y, x0, x1, c, 255);
}

/* ─── Ecken ─── */

int gx_radien(const struct style* st, int w, int h, int r[4]) {
    int any = 0;
    for (int i = 0; i < 4; i++) {
        int v = st->radius[i];
        r[i] = v >= 0 ? v : (int)((long)(-v) * imin_(w, h) / 100);
        if (r[i] < 0) r[i] = 0;
        if (r[i]) any = 1;
    }
    if (!any) return 0;
    /* zu grosse Radien verkleinern (CSS: alle gleichmaessig) */
    int sum[4] = { r[0] + r[1], r[1] + r[2], r[3] + r[2], r[0] + r[3] };
    int len[4] = { w, h, w, h };
    int num = 1, den = 1;
    for (int i = 0; i < 4; i++)
        if (sum[i] > len[i] && sum[i] > 0 && (long)len[i] * den < (long)num * sum[i]) { num = len[i]; den = sum[i]; }
    if (num < den) for (int i = 0; i < 4; i++) r[i] = (int)((long)r[i] * num / den);
    return 1;
}

/* Abdeckung des Viertelkreises (Radius r) im Pixel (dx,dy), gemessen von der Aussenecke */
static int ecke_cov(int r, int dx, int dy) {
    long ax = 2L * r - 2L * dx - 1, ay = 2L * r - 2L * dy - 1;
    long D = ax * ax + ay * ay;
    long R2 = 2L * r;
    if (R2 > 3) { long lo = R2 - 3; if (D <= lo * lo) return 255; }
    long hi = R2 + 3;
    if (D >= hi * hi) return 0;
    int cnt = 0;
    long R8 = 8L * r;
    for (int sy = 0; sy < 4; sy++)
        for (int sx = 0; sx < 4; sx++) {
            long ex = R8 - (8L * dx + 2 * sx + 1), ey = R8 - (8L * dy + 2 * sy + 1);
            if (ex * ex + ey * ey <= R8 * R8) cnt++;
        }
    return cnt * 255 / 16;
}

int gx_cov(int w, int h, const int* r, int px, int py) {
    if (px < 0 || py < 0 || px >= w || py >= h) return 0;
    if (px < r[0] && py < r[0]) return ecke_cov(r[0], px, py);
    if (px >= w - r[1] && py < r[1]) return ecke_cov(r[1], w - 1 - px, py);
    if (px >= w - r[2] && py >= h - r[2]) return ecke_cov(r[2], w - 1 - px, h - 1 - py);
    if (px < r[3] && py >= h - r[3]) return ecke_cov(r[3], px, h - 1 - py);
    return 255;
}

void gx_rrect(struct canvas* cv, int x, int y, int w, int h, const int* r, uint32_t c) {
    if ((c >> 24) == 0 || w <= 0 || h <= 0) return;
    int a = (int)(c >> 24);
    int j0 = imax_(0, cv->cy0 - y), j1 = imin_(h, cv->cy1 - y);
    for (int j = j0; j < j1; j++) {
        int lr = 0, rr = 0, dyl = 0, dyr = 0;
        if (j < r[0]) { lr = r[0]; dyl = j; } else if (j >= h - r[3]) { lr = r[3]; dyl = h - 1 - j; }
        if (j < r[1]) { rr = r[1]; dyr = j; } else if (j >= h - r[2]) { rr = r[2]; dyr = h - 1 - j; }
        for (int i = 0; i < lr; i++) {
            int cov = ecke_cov(lr, i, dyl);
            if (cov) cv_misch(cv, x + i, y + j, c, a * cov / 255);
        }
        for (int i = 0; i < rr; i++) {
            int cov = ecke_cov(rr, i, dyr);
            if (cov) cv_misch(cv, x + w - 1 - i, y + j, c, a * cov / 255);
        }
        gx_span(cv, y + j, x + lr, x + w - rr, c, 255);
    }
}

/* ─── Rahmen ─── */

static int seite_waehlen(const int* bw, int w, int h, int px, int py, long* dd) {
    long d[4] = { 2L * py + 1, 2L * (w - 1 - px) + 1, 2L * (h - 1 - py) + 1, 2L * px + 1 };
    int s = -1; long best = 0;
    for (int i = 0; i < 4; i++) {
        if (bw[i] <= 0) continue;
        long q = d[i] * 1024 / bw[i];
        if (s < 0 || q < best) { best = q; s = i; }
    }
    if (s >= 0) *dd = d[s] / 2;
    return s;
}

/* Farbe/Deckkraft des Rahmenpixels der Seite s, oder 0 (Luecke) */
static int seite_farbe(const struct style* st, int s, int bwid, long dd, int pos, uint32_t* out) {
    uint32_t c = st->border_color[s];
    if (c == COL_CURRENT) c = st->color;
    int art = st->border_style[s];
    if (pos < 0) pos = -pos;
    switch (art) {
    case BS_DASHED: { int per = 6 * bwid; if (per < 6) per = 6; if ((pos % per) >= per / 2) return 0; break; }
    case BS_DOTTED: { int per = 2 * bwid; if (per < 2) per = 2; if ((pos % per) >= bwid) return 0; break; }
    case BS_DOUBLE: if (bwid >= 3) { int dr = bwid / 3; if (dd >= dr && dd < bwid - dr) return 0; } break;
    case BS_INSET: if (s == 0 || s == 3) c = gx_dunkler(c, 55); break;
    case BS_OUTSET: if (s == 1 || s == 2) c = gx_dunkler(c, 55); break;
    case BS_GROOVE: case BS_RIDGE: {
        int aussen = dd < (bwid + 1) / 2;
        int hell_aussen = (art == BS_GROOVE) ? (s == 1 || s == 2) : (s == 0 || s == 3);
        if (aussen == hell_aussen) { /* hell: unveraendert */ } else c = gx_dunkler(c, 55);
        break;
    }
    default: break;
    }
    *out = c;
    return (c >> 24) != 0;
}

void gx_rahmen(struct canvas* cv, const struct style* st, int x, int y, int w, int h, const int* r, const int* bw) {
    if (w <= 0 || h <= 0) return;
    if (!bw[0] && !bw[1] && !bw[2] && !bw[3]) return;
    int rund = r[0] || r[1] || r[2] || r[3];
    int einfach = !rund && bw[3] + bw[1] <= w && bw[0] + bw[2] <= h;
    for (int i = 0; i < 4 && einfach; i++) if (bw[i] && st->border_style[i] != BS_SOLID) einfach = 0;
    if (einfach) {
        uint32_t c[4];
        for (int i = 0; i < 4; i++) { c[i] = st->border_color[i]; if (c[i] == COL_CURRENT) c[i] = st->color; }
        if (bw[0]) gx_rect(cv, x + bw[3], y, x + w - bw[1], y + bw[0], c[0]);
        if (bw[2]) gx_rect(cv, x + bw[3], y + h - bw[2], x + w - bw[1], y + h, c[2]);
        if (bw[3]) gx_rect(cv, x, y + bw[0], x + bw[3], y + h - bw[2], c[3]);
        if (bw[1]) gx_rect(cv, x + w - bw[1], y + bw[0], x + w, y + h - bw[2], c[1]);
        /* Ecken: Schraegen zwischen den beiden Seiten */
        for (int q = 0; q < 4; q++) {
            int ex = (q == 0 || q == 3) ? 0 : w - bw[1];
            int ew = (q == 0 || q == 3) ? bw[3] : bw[1];
            int ey = (q == 0 || q == 1) ? 0 : h - bw[2];
            int eh = (q == 0 || q == 1) ? bw[0] : bw[2];
            for (int j = 0; j < eh; j++) {
                if (y + ey + j < cv->cy0 || y + ey + j >= cv->cy1) continue;
                for (int i = 0; i < ew; i++) {
                    long dd; int s = seite_waehlen(bw, w, h, ex + i, ey + j, &dd);
                    if (s < 0) continue;
                    cv_misch(cv, x + ex + i, y + ey + j, c[s], (int)(c[s] >> 24));
                }
            }
        }
        return;
    }
    int ri[4];
    ri[0] = imax_(0, r[0] - imax_(bw[3], bw[0]));
    ri[1] = imax_(0, r[1] - imax_(bw[1], bw[0]));
    ri[2] = imax_(0, r[2] - imax_(bw[1], bw[2]));
    ri[3] = imax_(0, r[3] - imax_(bw[3], bw[2]));
    int iw = w - bw[3] - bw[1], ih = h - bw[0] - bw[2];
    int ytop = imax_(bw[0], imax_(r[0], r[1])), ybot = imax_(bw[2], imax_(r[2], r[3]));
    int j0 = imax_(0, cv->cy0 - y), j1 = imin_(h, cv->cy1 - y);
    for (int j = j0; j < j1; j++) {
        int voll = j < ytop || j >= h - ybot;
        int xa[2], xb[2], nb;
        if (voll) { xa[0] = 0; xb[0] = w; nb = 1; }
        else { xa[0] = 0; xb[0] = imin_(w, imax_(bw[3], 0)); xa[1] = imax_(0, w - bw[1]); xb[1] = w; nb = 2; if (xa[1] < xb[0]) xa[1] = xb[0]; }
        for (int b = 0; b < nb; b++) {
            int i0 = imax_(xa[b], cv->cx0 - x), i1 = imin_(xb[b], cv->cx1 - x);
            for (int i = i0; i < i1; i++) {
                int co = gx_cov(w, h, r, i, j);
                if (!co) continue;
                int ci = (iw > 0 && ih > 0) ? gx_cov(iw, ih, ri, i - bw[3], j - bw[0]) : 0;
                if (ci >= 255) continue;
                long dd = 0; int s = seite_waehlen(bw, w, h, i, j, &dd);
                if (s < 0) continue;
                uint32_t col;
                int pos = (s == 0 || s == 2) ? i : j;
                if (!seite_farbe(st, s, bw[s], dd, pos, &col)) continue;
                int a = (int)(col >> 24) * co / 255 * (255 - ci) / 255;
                if (a) cv_misch(cv, x + i, y + j, col, a);
            }
        }
    }
}

/* ─── Kreise (Aufzaehlungszeichen) ─── */

void gx_kreis(struct canvas* cv, int cx4, int cy4, int rad4, int ring4, uint32_t c) {
    int x0 = (cx4 - rad4) / 4 - 1, x1 = (cx4 + rad4) / 4 + 2, y0 = (cy4 - rad4) / 4 - 1, y1 = (cy4 + rad4) / 4 + 2;
    for (int y = y0; y < y1; y++)
        for (int x = x0; x < x1; x++) {
            long dx = 4L * x + 2 - cx4, dy = 4L * y + 2 - cy4;
            int d4 = (int)gx_isqrt(dx * dx + dy * dy);
            int co = klemme_(rad4 - d4 + 2, 0, 4);
            if (ring4 > 0) { int ci = klemme_(rad4 - ring4 - d4 + 2, 0, 4); co = co - ci; if (co < 0) co = 0; }
            if (co) cv_misch(cv, x, y, c, (int)(c >> 24) * co * 255 / 4 / 255);
        }
}

/* ─── Schatten ─── */

struct schatten { int ox, oy, blur, spread, inset; uint32_t col; };

static int laenge_lesen(const char* s, const char* e, int font_px, int* out) {
    int sign = 1; const char* p = s;
    if (p < e && (*p == '-' || *p == '+')) { if (*p == '-') sign = -1; p++; }
    int ip = 0, fp = 0, fd = 0, any = 0;
    while (p < e && *p >= '0' && *p <= '9') { ip = ip * 10 + (*p - '0'); p++; any = 1; }
    if (p < e && *p == '.') { p++; while (p < e && *p >= '0' && *p <= '9') { if (fd < 3) { fp = fp * 10 + (*p - '0'); fd++; } p++; any = 1; } }
    if (!any) return 0;
    while (fd < 3) { fp *= 10; fd++; }
    long v1000 = (long)ip * 1000 + fp;
    int mul = 1;
    if (e - p >= 3 && css_ci_praefix(p, (int)(e - p), "rem")) { mul = CSS_Z(16); p += 3; }
    else if (e - p >= 2 && css_ci_praefix(p, (int)(e - p), "em")) { mul = font_px > 0 ? font_px : CSS_Z(16); p += 2; }
    else if (e - p >= 2 && css_ci_praefix(p, (int)(e - p), "px")) { p += 2; v1000 = v1000 * g_css_zoom_pm / 1000; }   /* Seitenzoom */
    else if (e - p >= 2 && css_ci_praefix(p, (int)(e - p), "pt")) { mul = 4; p += 2; v1000 = v1000 * mul / 3 * g_css_zoom_pm / 1000; mul = 1; }
    *out = (int)(sign * (v1000 * mul + 500) / 1000);
    return (int)(p - s);
}

static int schatten_lesen(const char* s, const struct style* st, struct schatten* out, int max) {
    int n = 0;
    const char* e = s + strlen(s);
    while (s < e && n < max) {
        struct schatten sh; memset(&sh, 0, sizeof sh);
        sh.col = st->color;
        int nl = 0, farbe_da = 0;
        while (s < e && *s != ',') {
            s = css_ws(s, e);
            if (s >= e || *s == ',') break;
            const char* te = css_token_ende(s, e);
            if (te <= s) te = s + 1;
            int l;
            if ((*s >= '0' && *s <= '9') || *s == '.' || *s == '-' || *s == '+') {
                if (laenge_lesen(s, te, st->font_px, &l)) {
                    int v = l;
                    if (nl == 0) sh.ox = v; else if (nl == 1) sh.oy = v; else if (nl == 2) sh.blur = v; else if (nl == 3) sh.spread = v;
                    nl++;
                }
            } else if (css_ci_gleich(s, (int)(te - s), "inset")) sh.inset = 1;
            else { uint32_t c; if (css_farbe(s, te, &c)) { sh.col = c == COL_CURRENT ? st->color : c; farbe_da = 1; } }
            s = te;
        }
        (void)farbe_da;
        if (s < e && *s == ',') s++;
        if (nl >= 2) { if (sh.blur < 0) sh.blur = 0; out[n++] = sh; }
    }
    return n;
}

static int glatt(int t) {   /* t 0..256 -> 0..256 */
    long tt = t;
    return (int)((tt * tt * (768 - 2 * tt)) >> 16);
}

/* Abdeckung (0..255) einer unscharfen abgerundeten Box (Rechteck bx,by,bw,bh in Pixeln) am Pixelmittelpunkt (px,py) */
/* Tabelle der weichen Kante: Abdeckung ueber dem (doppelten) Abstand zum Rand, index = dist + 2*blur (0..4*blur) */
static void weich_tab(uint8_t* tab, int blur) {
    for (int k = 0; k <= 4 * blur; k++) {
        long t = (long)k * 256 / (4L * blur);
        tab[k] = (uint8_t)(t <= 0 ? 255 : t >= 256 ? 0 : 255 - glatt((int)t) * 255 / 256);
    }
}
static inline int weich_cov(const uint8_t* tab, int bx, int by, int bw, int bh, int rad, int blur, int px, int py) {
    long Px = 2L * px + 1, Py = 2L * py + 1;
    long Cx = 2L * bx + bw, Cy = 2L * by + bh;
    long qx = (Px > Cx ? Px - Cx : Cx - Px) - (bw - 2L * rad);
    long qy = (Py > Cy ? Py - Cy : Cy - Py) - (bh - 2L * rad);
    long dist;
    if (qx > 0 && qy > 0) dist = gx_isqrt(qx * qx + qy * qy) - 2L * rad;
    else dist = (qx > qy ? qx : qy) - 2L * rad;
    if (blur <= 0) { long c = 128 * (1 - dist); return (int)(c < 0 ? 0 : c > 255 ? 255 : c); }
    long k = dist + 2L * blur;
    if (k <= 0) return 255;
    if (k >= 4L * blur) return 0;
    return tab[k];
}

void gx_schatten_aussen(struct canvas* cv, const struct style* st, int x, int y, int w, int h, const int* r) {
    if (!st->box_shadow || w <= 0 || h <= 0) return;
    struct schatten sh[4];
    int n = schatten_lesen(st->box_shadow, st, sh, 4);
    int rb = imax_(imax_(r[0], r[1]), imax_(r[2], r[3]));
    uint8_t tab[4 * 120 + 1];
    for (int k = n - 1; k >= 0; k--) {
        if (sh[k].inset) continue;
        int a0 = (int)(sh[k].col >> 24);
        if (!a0) continue;
        int blur = imin_(sh[k].blur, 120);
        int sx = x + sh[k].ox - sh[k].spread, sy = y + sh[k].oy - sh[k].spread;
        int sw = w + 2 * sh[k].spread, shh = h + 2 * sh[k].spread;
        if (sw <= 0 || shh <= 0) continue;
        int rad = imin_(imax_(rb + sh[k].spread, 0), imin_(sw, shh) / 2);
        if (blur > 0) weich_tab(tab, blur);
        int rx0 = sx - blur, ry0 = sy - blur, rx1 = sx + sw + blur, ry1 = sy + shh + blur;
        int ya = imax_(ry0, cv->cy0), yb = imin_(ry1, cv->cy1);
        int xa = imax_(rx0, cv->cx0), xb = imin_(rx1, cv->cx1);
        for (int py = ya; py < yb; py++) {
            for (int px = xa; px < xb; px++) {
                int bi = px - x, bj = py - y;
                int boxcov = 0;
                if (bi >= 0 && bj >= 0 && bi < w && bj < h) {
                    boxcov = gx_cov(w, h, r, bi, bj);
                    if (boxcov >= 255) { int ziel = (bj < rb || bj >= h - rb) ? x + w - rb - 1 : x + w - 1; if (ziel > px) px = ziel; continue; }   /* Innenraum der Box ueberspringen */
                }
                int cov = weich_cov(tab, sx, sy, sw, shh, rad, blur, px, py);
                if (!cov) continue;
                int a = a0 * cov / 255 * (255 - boxcov) / 255;
                if (a) px_blend1(cv->px + (long)py * cv->w + px, sh[k].col, a);
            }
        }
    }
}

void gx_schatten_innen(struct canvas* cv, const struct style* st, int x, int y, int w, int h, const int* r) {
    if (!st->box_shadow || w <= 0 || h <= 0) return;
    struct schatten sh[4];
    int n = schatten_lesen(st->box_shadow, st, sh, 4);
    int rb = imax_(imax_(r[0], r[1]), imax_(r[2], r[3]));
    uint8_t tab[4 * 120 + 1];
    for (int k = n - 1; k >= 0; k--) {
        if (!sh[k].inset) continue;
        int a0 = (int)(sh[k].col >> 24);
        if (!a0) continue;
        int blur = imin_(sh[k].blur, 120);
        int hx = x + sh[k].ox + sh[k].spread, hy = y + sh[k].oy + sh[k].spread;
        int hw = w - 2 * sh[k].spread, hh = h - 2 * sh[k].spread;
        int rad = imin_(imax_(rb - sh[k].spread, 0), imin_(imax_(hw, 0), imax_(hh, 0)) / 2);
        if (blur > 0) weich_tab(tab, blur);
        int ya = imax_(y, cv->cy0), yb = imin_(y + h, cv->cy1);
        int xa = imax_(x, cv->cx0), xb = imin_(x + w, cv->cx1);
        for (int py = ya; py < yb; py++)
            for (int px = xa; px < xb; px++) {
                int cov = hw > 0 && hh > 0 ? weich_cov(tab, hx, hy, hw, hh, rad, blur, px, py) : 0;
                if (cov >= 255) continue;
                int boxcov = gx_cov(w, h, r, px - x, py - y);
                int a = a0 * (255 - cov) / 255 * boxcov / 255;
                if (a) cv_misch(cv, px, py, sh[k].col, a);
            }
    }
}

/* ─── Farbverlaeufe ─── */

#define GN 256
#define STOPS_MAX 24
struct stopp { uint32_t c; int pos; int kind; };   /* pos: Zehntelprozent (kind 0) oder Pixel (kind 1); kind 2 = offen */

static int sin1024(int d) {
    d %= 360; if (d < 0) d += 360;
    int s = 1; if (d > 180) { d -= 180; s = -1; }
    long p = (long)d * (180 - d);
    return (int)(s * (4 * p * 1024 / (40500 - p)));
}

/* Gradwert (mit Einheit) -> ganze Grad; 0 bei Fehler (*ok = 0) */
static int winkel_lesen(const char* s, const char* e, int* grad) {
    int v;
    int l = css_zahl1000(s, e, &v);
    if (!l) return 0;
    const char* u = s + l;
    int n = (int)(e - u);
    if (css_ci_praefix(u, n, "turn")) { *grad = (int)((long)v * 360 / 1000); return l + 4; }
    if (css_ci_praefix(u, n, "grad")) { *grad = (int)((long)v * 9 / 10000); return l + 4; }
    if (css_ci_praefix(u, n, "rad")) { *grad = (int)((long)v * 57296 / 1000000); return l + 3; }
    if (css_ci_praefix(u, n, "deg")) { *grad = (v + (v >= 0 ? 500 : -500)) / 1000; return l + 3; }
    if (v == 0) { *grad = 0; return l; }
    return 0;
}

static int teile_args(const char* s, const char* e, const char** a, const char** b, int max) {
    int n = 0, tiefe = 0;
    const char* st = s;
    for (const char* p = s; p <= e; p++) {
        if (p == e || (*p == ',' && tiefe == 0)) {
            if (n < max) { a[n] = st; b[n] = p; n++; }
            st = p + 1;
        } else if (*p == '(') tiefe++;
        else if (*p == ')') tiefe--;
    }
    return n;
}

static int position_lesen(const char* s, const char* e, int* kind, int* pos) {
    int v; int l = css_zahl1000(s, e, &v);
    if (!l) return 0;
    if (s + l < e && s[l] == '%') { *kind = 0; *pos = v / 100; return l + 1; }
    *kind = 1; *pos = v / 1000;
    int n = (int)(e - (s + l));
    *pos = CSS_Z(*pos);   /* Seitenzoom (auch ohne Einheit: px) */
    if (css_ci_praefix(s + l, n, "px")) return l + 2;
    if (css_ci_praefix(s + l, n, "em")) { *pos = v * CSS_Z(16) / 1000; return l + 2; }
    return l;
}

int gx_verlauf(struct canvas* cv, const struct style* st, int x, int y, int w, int h, const int* r) {
    const char* bi = st->bg_image;
    if (!bi || w <= 0 || h <= 0) return 0;
    const char* g = 0; int radial = 0, rep = 0;
    for (const char* p = bi; *p; p++) {
        if (css_ci_praefix(p, (int)strlen(p), "repeating-linear-gradient(")) { g = p + 26; rep = 1; break; }
        if (css_ci_praefix(p, (int)strlen(p), "linear-gradient(")) { g = p + 16; break; }
        if (css_ci_praefix(p, (int)strlen(p), "repeating-radial-gradient(")) { g = p + 26; rep = 1; radial = 1; break; }
        if (css_ci_praefix(p, (int)strlen(p), "radial-gradient(")) { g = p + 16; radial = 1; break; }
        if (css_ci_praefix(p, (int)strlen(p), "url(")) { /* Bild-Hintergrund: nicht unterstuetzt, weiter nach einem Verlauf suchen */ }
    }
    if (!g) return 0;
    const char* e = g; int tiefe = 1;
    while (*e && tiefe) { if (*e == '(') tiefe++; else if (*e == ')') { tiefe--; if (!tiefe) break; } e++; }
    const char* as[STOPS_MAX + 2]; const char* ae[STOPS_MAX + 2];
    int na = teile_args(g, e, as, ae, STOPS_MAX + 2);
    if (na < 2) return 0;

    int dx = 0, dy = 1024;
    int cxp = 500, cyp = 500, kreis = 0;
    int first = 0;
    const char* f0 = css_ws(as[0], ae[0]);
    if (!radial) {
        int fn = (int)(ae[0] - f0);
        if (fn >= 3 && css_ci_praefix(f0, fn, "to ")) {
            int sx = 0, sy = 0;
            const char* p = f0 + 3;
            while (p < ae[0]) {
                p = css_ws(p, ae[0]); if (p >= ae[0]) break;
                int pn = (int)(ae[0] - p);
                if (css_ci_praefix(p, pn, "top")) { sy = -1; p += 3; }
                else if (css_ci_praefix(p, pn, "bottom")) { sy = 1; p += 6; }
                else if (css_ci_praefix(p, pn, "left")) { sx = -1; p += 4; }
                else if (css_ci_praefix(p, pn, "right")) { sx = 1; p += 5; }
                else break;
            }
            if (sx && sy) {
                long nx = (long)sx * h, ny = (long)sy * w;
                long nn = gx_isqrt(nx * nx + ny * ny); if (nn < 1) nn = 1;
                dx = (int)(nx * 1024 / nn); dy = (int)(ny * 1024 / nn);
            } else { dx = sx * 1024; dy = sy * 1024; if (!sx && !sy) dy = 1024; }
            first = 1;
        } else if ((*f0 >= '0' && *f0 <= '9') || *f0 == '.' || *f0 == '-' || *f0 == '+') {
            int grad;
            if (winkel_lesen(f0, ae[0], &grad)) { dx = sin1024(grad); dy = -sin1024(grad + 90); first = 1; }
        }
    } else {
        uint32_t tmp;
        if (!css_farbe(f0, ae[0], &tmp)) {
            first = 1;
            int fn = (int)(ae[0] - f0);
            for (const char* p = f0; p < ae[0]; p++) if (css_ci_praefix(p, (int)(ae[0] - p), "circle")) { kreis = 1; break; }
            (void)fn;
            for (const char* p = f0; p + 2 < ae[0]; p++)
                if (p[0] == 'a' && p[1] == 't' && p[2] == ' ') {
                    const char* q = p + 3; int vals[2] = { 500, 500 }; int k = 0; int seen_vert = 0;
                    while (q < ae[0] && k < 2) {
                        q = css_ws(q, ae[0]); if (q >= ae[0]) break;
                        int qn = (int)(ae[0] - q);
                        int kind, pos;
                        if (css_ci_praefix(q, qn, "left")) { vals[0] = 0; q += 4; k++; }
                        else if (css_ci_praefix(q, qn, "right")) { vals[0] = 1000; q += 5; k++; }
                        else if (css_ci_praefix(q, qn, "top")) { vals[1] = 0; q += 3; seen_vert = 1; k++; }
                        else if (css_ci_praefix(q, qn, "bottom")) { vals[1] = 1000; q += 6; seen_vert = 1; k++; }
                        else if (css_ci_praefix(q, qn, "center")) { q += 6; k++; }
                        else { int l = position_lesen(q, ae[0], &kind, &pos); if (!l) break; if (kind == 0) vals[k] = pos; q += l; k++; }
                    }
                    (void)seen_vert;
                    cxp = vals[0]; cyp = vals[1];
                    break;
                }
        }
    }

    struct stopp stops[STOPS_MAX]; int ns = 0;
    for (int i = first; i < na && ns < STOPS_MAX; i++) {
        const char* p = css_ws(as[i], ae[i]);
        uint32_t c; int l = css_farbe(p, ae[i], &c);
        if (!l) continue;   /* Farbuebergangspunkt o.ae. */
        if (c == COL_CURRENT) c = st->color;
        p += l;
        int np = 0;
        for (;;) {
            p = css_ws(p, ae[i]); if (p >= ae[i]) break;
            int kind, pos;
            int pl = position_lesen(p, ae[i], &kind, &pos);
            if (!pl) break;
            if (ns < STOPS_MAX) { stops[ns].c = c; stops[ns].pos = pos; stops[ns].kind = kind; ns++; }
            p += pl; np++;
            if (np == 2) break;
        }
        if (!np) { stops[ns].c = c; stops[ns].pos = 0; stops[ns].kind = 2; ns++; }
    }
    if (ns < 1) return 0;

    /* Laenge der Verlaufslinie in Pixeln (fuer px-Stopps) */
    long Lq, rxh = 1, ryh = 1, mx = 0, my = 0;
    if (!radial) {
        Lq = (long)(w * (dx < 0 ? -dx : dx)) + (long)(h * (dy < 0 ? -dy : dy));
        if (Lq < 1) Lq = 1;
    } else {
        long cxh = (long)w * cxp / 1000 * 2, cyh = (long)h * cyp / 1000 * 2;   /* Mitte in halben Pixeln */
        mx = cxh; my = cyh;
        long fx = imax_((int)cxh, (int)(2L * w - cxh)), fy = imax_((int)cyh, (int)(2L * h - cyh));
        if (kreis) { rxh = ryh = gx_isqrt(fx * fx + fy * fy); }
        else { rxh = fx * 1414 / 1000; ryh = fy * 1414 / 1000; }
        if (rxh < 1) rxh = 1;
        if (ryh < 1) ryh = 1;
        Lq = rxh * 1024 / 2;
    }
    long Lpx = Lq / 1024; if (Lpx < 1) Lpx = 1;

    for (int i = 0; i < ns; i++) if (stops[i].kind == 1) { stops[i].pos = (int)((long)stops[i].pos * 1000 / Lpx); stops[i].kind = 0; }
    if (stops[0].kind == 2) { stops[0].pos = 0; stops[0].kind = 0; }
    if (stops[ns - 1].kind == 2) { stops[ns - 1].pos = 1000; stops[ns - 1].kind = 0; }
    for (int i = 1; i < ns - 1; i++) {
        if (stops[i].kind != 2) continue;
        int j = i; while (stops[j].kind == 2) j++;
        int a = stops[i - 1].pos, b = stops[j].pos;
        for (int k = i; k < j; k++) { stops[k].pos = a + (b - a) * (k - i + 1) / (j - i + 1); stops[k].kind = 0; }
        i = j;
    }
    for (int i = 1; i < ns; i++) if (stops[i].pos < stops[i - 1].pos) stops[i].pos = stops[i - 1].pos;

    int p0 = stops[0].pos, p1 = stops[ns - 1].pos;
    int span = p1 - p0;
    if (rep && span <= 0) rep = 0;
    uint32_t lut[GN];
    for (int i = 0; i < GN; i++) {
        long t = rep ? p0 + (long)span * i / (GN - 1) : (long)i * 1000 / (GN - 1);
        int s = 0;
        if (t <= stops[0].pos) { lut[i] = stops[0].c; continue; }
        if (t >= stops[ns - 1].pos) { lut[i] = stops[ns - 1].c; continue; }
        while (s + 1 < ns - 1 && t >= stops[s + 1].pos) s++;
        int a = stops[s].pos, b = stops[s + 1].pos;
        long f = b > a ? (t - a) * 256 / (b - a) : 256;
        uint32_t c0 = stops[s].c, c1 = stops[s + 1].c;
        long a0 = c0 >> 24, a1 = c1 >> 24;
        long al = (a0 * (256 - f) + a1 * f) / 256;
        long pr[3];
        for (int k = 0; k < 3; k++) {
            long v0 = ((c0 >> (16 - 8 * k)) & 255) * a0, v1 = ((c1 >> (16 - 8 * k)) & 255) * a1;
            long v = (v0 * (256 - f) + v1 * f) / 256;
            pr[k] = al > 0 ? v / al : 0;
            if (pr[k] > 255) pr[k] = 255;
        }
        lut[i] = ((uint32_t)al << 24) | ((uint32_t)pr[0] << 16) | ((uint32_t)pr[1] << 8) | (uint32_t)pr[2];
    }

    int rund = r[0] || r[1] || r[2] || r[3];
    long K = (256L << 30) / (2 * Lq);
    int j0 = imax_(0, cv->cy0 - y), j1 = imin_(h, cv->cy1 - y);
    int i0 = imax_(0, cv->cx0 - x), i1 = imin_(w, cv->cx1 - x);
    for (int j = j0; j < j1; j++) {
        long v = 2L * j + 1 - h;
        /* Bereich ohne Eckenrundung: nur dort darf ohne Abdeckungsrechnung gezeichnet werden */
        int ia = i0, ib = i1;
        if (rund) {
            int lr = imax_(j < r[0] ? r[0] : 0, j >= h - r[3] ? r[3] : 0), rr = imax_(j < r[1] ? r[1] : 0, j >= h - r[2] ? r[2] : 0);
            ia = imax_(i0, lr); ib = imin_(i1, w - rr);
            if (ia > ib) ia = ib = imin_(imax_(ia, i0), i1);
        }
        uint32_t* row = cv->px + (long)(y + j) * cv->w + x;
        for (int i = i0; i < i1; i++) {
            if (i == ia && ia < ib) {                       /* Innenstueck: kein cov, linear inkrementell */
                if (!radial) {
                    long u = 2L * i + 1 - w; long P = (u * dx + v * dy) * K, dP = 2L * dx * K;
                    for (; i < ib; i++, P += dP) {
                        long idx = (P >> 30) + 128;
                        if (rep) { idx %= 256; if (idx < 0) idx += 256; }
                        if (idx < 0) idx = 0;
                        if (idx > GN - 1) idx = GN - 1;
                        uint32_t c = lut[idx]; int a = (int)(c >> 24);
                        if (a >= 255) row[i] = c & 0xFFFFFF; else if (a) px_blend1(&row[i], c, a);
                    }
                    i--; continue;
                }
            }
            long u = 2L * i + 1 - w;
            long idx;
            if (!radial) idx = ((u * dx + v * dy) * K >> 30) + 128;
            else {
                long ux = (u + w - mx) * 256 / rxh, vy = (v + h - my) * 256 / ryh;
                idx = gx_isqrt(ux * ux + vy * vy);
            }
            if (rep) { idx %= 256; if (idx < 0) idx += 256; }
            if (idx < 0) idx = 0;
            if (idx > GN - 1) idx = GN - 1;
            uint32_t c = lut[idx];
            int a = (int)(c >> 24);
            if (rund && (i < ia || i >= ib)) a = a * gx_cov(w, h, r, i, j) / 255;
            if (a) px_blend1(&row[i], c, a);
        }
    }
    return 1;
}

/* ─── AVX2-Fassungen der Mischschleifen (pixsimd.h), gleiche Rechnung wie die SSE2-Schleifen, nur 8 Pixel je Schritt ─── */
#include <immintrin.h>
__attribute__((target("avx2"))) int px_blend_span_avx2(uint32_t* d, int n, uint32_t c, int a) {
    const __m256i m = _mm256_set1_epi32(0x00FF00FF), k127 = _mm256_set1_epi16(127), k1 = _mm256_set1_epi16(1), m8 = _mm256_set1_epi32(0xFF);
    const __m256i viA = _mm256_set1_epi16((short)(255 - a));
    const __m256i cRB = _mm256_mullo_epi16(_mm256_set1_epi32((int)(c & 0x00FF00FF)), _mm256_set1_epi16((short)a));
    const __m256i cG = _mm256_mullo_epi16(_mm256_set1_epi32((int)((c >> 8) & 0xFF)), _mm256_set1_epi16((short)a));
    int k = 0;
    for (; n - k >= 8; k += 8) {
        __m256i o = _mm256_loadu_si256((const __m256i*)(d + k));
        __m256i rb = _mm256_and_si256(o, m), g = _mm256_and_si256(_mm256_srli_epi32(o, 8), m8);
        rb = _mm256_add_epi16(_mm256_add_epi16(_mm256_mullo_epi16(rb, viA), cRB), k127);
        g = _mm256_add_epi16(_mm256_add_epi16(_mm256_mullo_epi16(g, viA), cG), k127);
        rb = _mm256_srli_epi16(_mm256_add_epi16(_mm256_add_epi16(rb, k1), _mm256_srli_epi16(rb, 8)), 8);
        g = _mm256_srli_epi16(_mm256_add_epi16(_mm256_add_epi16(g, k1), _mm256_srli_epi16(g, 8)), 8);
        _mm256_storeu_si256((__m256i*)(d + k), _mm256_or_si256(rb, _mm256_slli_epi32(g, 8)));
    }
    return k;
}
__attribute__((target("avx2"))) int px_mische_puffer_avx2(uint32_t* d, const uint32_t* s, int n, int ws) {
    const __m256i m = _mm256_set1_epi32(0x00FF00FF), k127 = _mm256_set1_epi16(127), k1 = _mm256_set1_epi16(1), m8 = _mm256_set1_epi32(0xFF);
    const __m256i vws = _mm256_set1_epi16((short)ws), vwd = _mm256_set1_epi16((short)(255 - ws));
    int k = 0;
    for (; n - k >= 8; k += 8) {
        __m256i o = _mm256_loadu_si256((const __m256i*)(s + k)), v = _mm256_loadu_si256((const __m256i*)(d + k));
        __m256i rb = _mm256_add_epi16(_mm256_add_epi16(_mm256_mullo_epi16(_mm256_and_si256(o, m), vws), _mm256_mullo_epi16(_mm256_and_si256(v, m), vwd)), k127);
        __m256i g = _mm256_add_epi16(_mm256_add_epi16(_mm256_mullo_epi16(_mm256_and_si256(_mm256_srli_epi32(o, 8), m8), vws), _mm256_mullo_epi16(_mm256_and_si256(_mm256_srli_epi32(v, 8), m8), vwd)), k127);
        rb = _mm256_srli_epi16(_mm256_add_epi16(_mm256_add_epi16(rb, k1), _mm256_srli_epi16(rb, 8)), 8);
        g = _mm256_srli_epi16(_mm256_add_epi16(_mm256_add_epi16(g, k1), _mm256_srli_epi16(g, 8)), 8);
        _mm256_storeu_si256((__m256i*)(d + k), _mm256_or_si256(rb, _mm256_slli_epi32(g, 8)));
    }
    return k;
}
