/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#pragma GCC optimize("O2")
#include "cssclip.h"
#include "cssint.h"
#include "string.h"
#include "vg.h"
#include "heap.h"

#define CP_MAX 512
struct clipform {
    int typ;                      /* 1 inset, 2 circle, 3 ellipse, 4 polygon/path */
    int evenodd;
    int32_t x0, y0, x1, y1;       /* inset: Rechteck; sonst Bezugsbox */
    int32_t cx, cy, rx, ry;       /* circle (rx = r) / ellipse */
    int32_t rad;                  /* inset: Eckenradius */
    int npt; int32_t px[CP_MAX], py[CP_MAX]; uint8_t nb[CP_MAX];     /* nb: Beginn eines Teilpfades (path(); bei polygon nur Punkt 0) */
};
int clipform_groesse(void) { return (int)sizeof(struct clipform); }

static int ws(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }
static char lc(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }
static const char* skip(const char* p, const char* e) { while (p < e && ws(*p)) p++; return p; }
static int praef(const char* p, const char* e, const char* w) { while (*w) { if (p >= e || lc(*p) != *w) return 0; p++; w++; } return 1; }
static int wortende(char c) { return !((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '%' || c == '.' || c == '+'); }

struct pz { int fontpx, vw, vh; };

/* Zahl mit Einheit; ref = Bezugsgroesse fuer % (16.16 px) */
static const char* zahl(const char* p, const char* e, int32_t* out, int32_t ref, const struct pz* z) {
    p = skip(p, e);
    int neg = 0; if (p < e && (*p == '-' || *p == '+')) { neg = *p == '-'; p++; }
    if (p >= e || !((*p >= '0' && *p <= '9') || *p == '.')) return 0;
    int64_t v = 0; while (p < e && *p >= '0' && *p <= '9') { v = v * 10 + (*p - '0'); p++; }
    v <<= 16;
    if (p < e && *p == '.') { p++; int64_t sc = 65536; while (p < e && *p >= '0' && *p <= '9') { sc /= 10; v += (*p - '0') * sc; p++; } }
    int64_t r;
    if (p < e && *p == '%') { p++; r = v * ref / (100LL * 65536); }
    else if (praef(p, e, "px")) { p += 2; r = v * g_css_zoom_pm / 1000; }   /* Seitenzoom */
    else if (praef(p, e, "rem")) { p += 3; r = v * CSS_Z(16); }
    else if (praef(p, e, "em")) { p += 2; r = v * z->fontpx; }
    else if (praef(p, e, "vw")) { p += 2; r = v * z->vw / 100; }
    else if (praef(p, e, "vh")) { p += 2; r = v * z->vh / 100; }
    else if (praef(p, e, "pt")) { p += 2; r = v * 4 / 3; }
    else if (praef(p, e, "cm")) { p += 2; r = v * 378 / 10; }
    else if (praef(p, e, "mm")) { p += 2; r = v * 378 / 100; }
    else if (praef(p, e, "in")) { p += 2; r = v * 96; }
    else r = v;
    *out = (int32_t)(neg ? -r : r);
    return p;
}

static int64_t wurzel64(int64_t v) { if (v <= 0) return 0; int64_t x = v, y = (x + 1) / 2; while (y < x) { x = y; y = (x + v / x) / 2; } return x; }

/* Position (at x y): Schluesselwoerter oder Laengen; 1-2 Werte */
static const char* position(const char* p, const char* e, int32_t* ox, int32_t* oy, int32_t w, int32_t h, const struct pz* z) {
    int32_t v[2] = { w / 2, h / 2 }; int n = 0; int gesetzt[2] = { 0, 0 };
    int vert = 0;
    for (; n < 2; n++) {
        p = skip(p, e);
        if (p >= e || *p == ')') break;
        int idx = n, wert = -1;
        if (praef(p, e, "left")) { p += 4; idx = 0; wert = 0; }
        else if (praef(p, e, "right")) { p += 5; idx = 0; wert = w; }
        else if (praef(p, e, "top")) { p += 3; idx = 1; wert = 0; vert = 1; }
        else if (praef(p, e, "bottom")) { p += 6; idx = 1; wert = h; vert = 1; }
        else if (praef(p, e, "center")) { p += 6; idx = (n == 1 && !gesetzt[0]) ? 0 : (gesetzt[0] ? 1 : (vert ? 0 : n)); wert = idx ? h / 2 : w / 2; }
        else {
            int32_t l; const char* q = zahl(p, e, &l, n == 0 ? w : h, z);
            if (!q) break;
            p = q; idx = n == 0 ? 0 : 1; if (n == 1 && gesetzt[1] && !gesetzt[0]) idx = 0; wert = l;
        }
        if (idx > 1) idx = 1;
        v[idx] = wert; gesetzt[idx] = 1;
    }
    *ox = v[0]; *oy = v[1];
    return p;
}

int clip_lesen(struct clipform* f, const char* s, int w, int h, const int* bd, int fontpx, int vw, int vh) {
    if (!s) return 0;
    const char* e = s + strlen(s); const char* p = skip(s, e);
    struct pz z = { fontpx < 1 ? 16 : fontpx, vw, vh };
    memset(f, 0, sizeof *f);
    int32_t bx0 = 0, by0 = 0, bx1 = w << 16, by1 = h << 16;
    /* Bezugsbox am Ende: padding-box */
    for (const char* q = p; q + 11 <= e; q++) if (q[-0] == 'p' && praef(q, e, "padding-box")) { bx0 = bd[3] << 16; by0 = bd[0] << 16; bx1 = (w - bd[1]) << 16; by1 = (h - bd[2]) << 16; }
    int32_t bw = bx1 - bx0, bh = by1 - by0;
    if (bw <= 0 || bh <= 0) return 0;
    f->x0 = bx0; f->y0 = by0; f->x1 = bx1; f->y1 = by1;
    if (praef(p, e, "inset(")) {
        p += 6; f->typ = 1;
        int32_t v[4]; int n = 0;
        while (n < 4) { int32_t l; const char* q = zahl(p, e, &l, (n & 1) ? bw : bh, &z); if (!q) break; v[n++] = l; p = q; }
        if (!n) return 0;
        /* Reihenfolge der Kurzform: 1 = alle, 2 = oben/unten rechts/links, 3 = oben, rechts/links, unten */
        int32_t t = v[0], r = n > 1 ? v[1] : v[0], b = n > 2 ? v[2] : v[0], l2 = n > 3 ? v[3] : (n > 1 ? v[1] : v[0]);
        if (n == 2) { b = v[0]; }
        /* Prozentwerte: oben/unten vs. Hoehe, links/rechts vs. Breite wurden oben nach Index geschaetzt; hier genau nachrechnen ist unnoetig */
        p = skip(p, e);
        if (praef(p, e, "round")) { p += 5; int32_t rr; const char* q = zahl(p, e, &rr, bw, &z); if (q) f->rad = rr; }
        f->x0 = bx0 + l2; f->y0 = by0 + t; f->x1 = bx1 - r; f->y1 = by1 - b;
        return 1;
    }
    if (praef(p, e, "circle(")) {
        p += 7; f->typ = 2;
        int32_t ref = (int32_t)wurzel64(((int64_t)bw * bw + (int64_t)bh * bh) / 2);
        int32_t cx = bw / 2, cy = bh / 2, r = -1; int modus = 0;      /* 0 closest, 1 farthest */
        for (int g = 0; g < 8; g++) {
            p = skip(p, e);
            if (p >= e || *p == ')') break;
            if (praef(p, e, "at") && wortende(p[2])) { p = position(p + 2, e, &cx, &cy, bw, bh, &z); continue; }
            if (praef(p, e, "closest-side")) { p += 12; modus = 0; continue; }
            if (praef(p, e, "farthest-side")) { p += 13; modus = 1; continue; }
            int32_t l; const char* q = zahl(p, e, &l, ref, &z);
            if (!q) return 0;
            r = l; p = q;
        }
        if (r < 0) {
            int32_t dl = cx, dr = bw - cx, dt = cy, db = bh - cy;
            if (dl < 0) dl = -dl; if (dr < 0) dr = -dr; if (dt < 0) dt = -dt; if (db < 0) db = -db;
            int32_t mn = dl, mx = dl;
            int32_t arr[4] = { dr, dt, db, dl };
            for (int i = 0; i < 4; i++) { if (arr[i] < mn) mn = arr[i]; if (arr[i] > mx) mx = arr[i]; }
            r = modus ? mx : mn;
        }
        f->cx = bx0 + cx; f->cy = by0 + cy; f->rx = r;
        return 1;
    }
    if (praef(p, e, "ellipse(")) {
        p += 8; f->typ = 3;
        int32_t cx = bw / 2, cy = bh / 2, rx = -1, ry = -1; int n = 0; int modus = 0;
        for (int g = 0; g < 8; g++) {
            p = skip(p, e);
            if (p >= e || *p == ')') break;
            if (praef(p, e, "at") && wortende(p[2])) { p = position(p + 2, e, &cx, &cy, bw, bh, &z); continue; }
            if (praef(p, e, "closest-side")) { p += 12; modus = 0; n++; continue; }
            if (praef(p, e, "farthest-side")) { p += 13; modus = 1; n++; continue; }
            int32_t l; const char* q = zahl(p, e, &l, n == 0 ? bw : bh, &z);
            if (!q) return 0;
            if (n == 0) rx = l; else ry = l;
            n++; p = q;
        }
        {
            int32_t dl = cx < 0 ? -cx : cx, dr = bw - cx; if (dr < 0) dr = -dr;
            int32_t dt = cy < 0 ? -cy : cy, db = bh - cy; if (db < 0) db = -db;
            if (rx < 0) rx = modus ? (dl > dr ? dl : dr) : (dl < dr ? dl : dr);
            if (ry < 0) ry = modus ? (dt > db ? dt : db) : (dt < db ? dt : db);
        }
        if (rx <= 0 || ry <= 0) return 0;
        f->cx = bx0 + cx; f->cy = by0 + cy; f->rx = rx; f->ry = ry;
        return 1;
    }
    if (praef(p, e, "path(")) {
        p += 5; f->typ = 4; p = skip(p, e);
        if (praef(p, e, "evenodd")) { f->evenodd = 1; p += 7; p = skip(p, e); if (p < e && *p == ',') p++; }
        else if (praef(p, e, "nonzero")) { p += 7; p = skip(p, e); if (p < e && *p == ',') p++; }
        p = skip(p, e);
        if (p >= e || (*p != '"' && *p != '\'')) return 0;
        char qt = *p++; const char* d0 = p; while (p < e && *p != qt) p++;
        if (p >= e) return 0;
        int dl = (int)(p - d0); if (dl > 4000) return 0;
        char* d = (char*)kmalloc((size_t)dl + 1); if (!d) return 0;
        memcpy(d, d0, (size_t)dl); d[dl] = 0;
        struct vg_pfad* vp = vg_pfad_neu(); int ok = 0;
        if (vp) {
            if (vg_pfad_svg(vp, d, 0)) {
                static vgf tmp[CP_MAX * 2]; static uint8_t nb[CP_MAX];
                int n = vg_pfad_polygone(vp, tmp, nb, CP_MAX);
                if (n >= 3) { for (int i = 0; i < n; i++) { f->px[i] = bx0 + (int32_t)tmp[i * 2]; f->py[i] = by0 + (int32_t)tmp[i * 2 + 1]; f->nb[i] = nb[i]; } f->npt = n; ok = 1; }
            }
            vg_pfad_frei(vp);
        }
        kfree(d);
        return ok;
    }
    if (praef(p, e, "polygon(")) {
        p += 8; f->typ = 4;
        p = skip(p, e);
        if (praef(p, e, "evenodd")) { f->evenodd = 1; p += 7; p = skip(p, e); if (p < e && *p == ',') p++; }
        else if (praef(p, e, "nonzero")) { p += 7; p = skip(p, e); if (p < e && *p == ',') p++; }
        while (f->npt < CP_MAX) {
            int32_t x, y; const char* q = zahl(p, e, &x, bw, &z);
            if (!q) break;
            const char* q2 = zahl(q, e, &y, bh, &z);
            if (!q2) return 0;
            if (f->npt >= 64) return 0;
            f->px[f->npt] = bx0 + x; f->py[f->npt] = by0 + y; f->nb[f->npt] = f->npt == 0; f->npt++;
            p = skip(q2, e); if (p < e && *p == ',') p++; else break;
        }
        return f->npt >= 3;
    }
    return 0;
}

static int innen(const struct clipform* f, int32_t x, int32_t y) {
    switch (f->typ) {
    case 1: {
        if (x < f->x0 || x >= f->x1 || y < f->y0 || y >= f->y1) return 0;
        int32_t r = f->rad; if (r <= 0) return 1;
        int32_t hw = (f->x1 - f->x0) / 2, hh = (f->y1 - f->y0) / 2; if (r > hw) r = hw; if (r > hh) r = hh;
        int32_t cx = x < f->x0 + r ? f->x0 + r : x >= f->x1 - r ? f->x1 - r : x;
        int32_t cy = y < f->y0 + r ? f->y0 + r : y >= f->y1 - r ? f->y1 - r : y;
        int64_t dx = x - cx, dy = y - cy;
        return dx * dx + dy * dy <= (int64_t)r * r;
    }
    case 2: { int64_t dx = x - f->cx, dy = y - f->cy; return dx * dx + dy * dy <= (int64_t)f->rx * f->rx; }
    case 3: {
        int64_t u = ((int64_t)(x - f->cx) << 16) / f->rx, v = ((int64_t)(y - f->cy) << 16) / f->ry;
        return u * u + v * v <= (1LL << 32);
    }
    default: {
        int wn = 0, kreuz = 0;
        for (int i = 0, j = f->npt - 1; i < f->npt; j = i++) {
            if (f->nb[i]) { j = i; for (int q = i + 1; q < f->npt && !f->nb[q]; q++) j = q; }   /* Beginn eines Teilpfades: Vorgaenger ist dessen letzter Punkt (schliesst ihn) */
            int32_t xi = f->px[i], yi = f->py[i], xj = f->px[j], yj = f->py[j];
            if ((yi > y) != (yj > y)) {
                int64_t xs = xi + (int64_t)(xj - xi) * (y - yi) / (yj - yi);
                if (x < xs) { kreuz ^= 1; wn += (yj > yi) ? 1 : -1; }
            }
        }
        return f->evenodd ? kreuz : wn != 0;
    }
    }
}

void clip_maske(const struct clipform* f, uint32_t* px, int sw, int sh, int ox, int oy) {
    for (int y = 0; y < sh; y++) {
        for (int x = 0; x < sw; x++) {
            uint32_t p = px[(long)y * sw + x];
            if (!(p >> 24)) continue;
            int32_t bx = (int32_t)(x - ox) << 16, by = (int32_t)(y - oy) << 16;
            int c = innen(f, bx, by) + innen(f, bx + 65535, by) + innen(f, bx, by + 65535) + innen(f, bx + 65535, by + 65535) + innen(f, bx + 32768, by + 32768);
            int cov;
            if (c == 5) continue;
            if (c == 0) cov = 0;
            else {
                int n = 0;
                for (int j = 0; j < 4; j++) for (int i = 0; i < 4; i++) n += innen(f, bx + (2 * i + 1) * 8192, by + (2 * j + 1) * 8192);
                cov = n * 255 / 16;
            }
            uint32_t a = ((p >> 24) * (uint32_t)cov + 127) / 255, r = (((p >> 16) & 255) * (uint32_t)cov + 127) / 255,
                     g = (((p >> 8) & 255) * (uint32_t)cov + 127) / 255, b = ((p & 255) * (uint32_t)cov + 127) / 255;
            px[(long)y * sw + x] = (a << 24) | (r << 16) | (g << 8) | b;
        }
    }
}

/* ─── mix-blend-mode ─── */
int blend_modus(const char* v, int n) {
    static const struct { const char* n; int m; } T[] = {
        {"multiply", BL_MULTIPLY}, {"screen", BL_SCREEN}, {"overlay", BL_OVERLAY}, {"darken", BL_DARKEN}, {"lighten", BL_LIGHTEN},
        {"color-dodge", BL_DODGE}, {"color-burn", BL_BURN}, {"hard-light", BL_HARD}, {"soft-light", BL_SOFT}, {"difference", BL_DIFF},
        {"exclusion", BL_EXCL}, {"hue", BL_HUE}, {"saturation", BL_SAT}, {"color", BL_COLOR}, {"luminosity", BL_LUM}, {"plus-lighter", BL_PLUS}, {0, 0} };
    for (int i = 0; T[i].n; i++) {
        int l = (int)strlen(T[i].n); if (l != n) continue;
        int ok = 1; for (int k = 0; k < l; k++) if (lc(v[k]) != T[i].n[k]) { ok = 0; break; }
        if (ok) return T[i].m;
    }
    return 0;
}

static int sep(int m, int cb, int cs) {
    switch (m) {
    case BL_MULTIPLY: return cb * cs / 255;
    case BL_SCREEN: return cb + cs - cb * cs / 255;
    case BL_DARKEN: return cb < cs ? cb : cs;
    case BL_LIGHTEN: return cb > cs ? cb : cs;
    case BL_DODGE: if (cb == 0) return 0; if (cs >= 255) return 255; { int v = cb * 255 / (255 - cs); return v > 255 ? 255 : v; }
    case BL_BURN: if (cb >= 255) return 255; if (cs == 0) return 0; { int v = (255 - cb) * 255 / cs; return 255 - (v > 255 ? 255 : v); }
    case BL_HARD: return cs <= 127 ? cb * (2 * cs) / 255 : (cb + (2 * cs - 255) - cb * (2 * cs - 255) / 255);
    case BL_OVERLAY: return cb <= 127 ? cs * (2 * cb) / 255 : (cs + (2 * cb - 255) - cs * (2 * cb - 255) / 255);
    case BL_SOFT: {
        int s2 = 2 * cs;
        if (cs <= 127) return cb - (255 - s2) * cb / 255 * (255 - cb) / 255;
        int d;
        if (cb <= 64) { int c = cb; d = (((16 * c - 12 * 255) * c / 255 + 4 * 255) * c) / 255; if (d < 0) d = 0; }
        else { long q = (long)cb * 255; long r = 0; while ((r + 1) * (r + 1) <= q) r++; d = (int)r; }
        int v = cb + (s2 - 255) * (d - cb) / 255; return v < 0 ? 0 : v > 255 ? 255 : v;
    }
    case BL_DIFF: return cb > cs ? cb - cs : cs - cb;
    case BL_EXCL: return cb + cs - 2 * cb * cs / 255;
    case BL_PLUS: { int v = cb + cs; return v > 255 ? 255 : v; }
    default: return cs;
    }
}

static int lum(int r, int g, int b) { return (r * 77 + g * 151 + b * 28) >> 8; }
static void klemmen(int* r, int* g, int* b) {
    int l = lum(*r, *g, *b), n = *r < *g ? (*r < *b ? *r : *b) : (*g < *b ? *g : *b), x = *r > *g ? (*r > *b ? *r : *b) : (*g > *b ? *g : *b);
    if (n < 0 && l != n) { *r = l + (*r - l) * l / (l - n); *g = l + (*g - l) * l / (l - n); *b = l + (*b - l) * l / (l - n); }
    if (x > 255 && x != l) { *r = l + (*r - l) * (255 - l) / (x - l); *g = l + (*g - l) * (255 - l) / (x - l); *b = l + (*b - l) * (255 - l) / (x - l); }
}
static void setlum(int* r, int* g, int* b, int l) { int d = l - lum(*r, *g, *b); *r += d; *g += d; *b += d; klemmen(r, g, b); }
static int sat(int r, int g, int b) { int n = r < g ? (r < b ? r : b) : (g < b ? g : b), x = r > g ? (r > b ? r : b) : (g > b ? g : b); return x - n; }
static void setsat(int* r, int* g, int* b, int s) {
    int* c[3] = { r, g, b };
    for (int i = 0; i < 2; i++) for (int j = 0; j < 2 - i; j++) if (*c[j] > *c[j + 1]) { int* t = c[j]; c[j] = c[j + 1]; c[j + 1] = t; }
    int mx = *c[2], mn = *c[0];
    if (mx > mn) { *c[1] = (*c[1] - mn) * s / (mx - mn); *c[2] = s; } else { *c[1] = 0; *c[2] = 0; }
    *c[0] = 0;
}

uint32_t blend_misch(int m, uint32_t hinten, uint32_t pa, uint32_t pr, uint32_t pg, uint32_t pb) {
    int br = (hinten >> 16) & 255, bg = (hinten >> 8) & 255, bb = hinten & 255;
    int sr = pa ? (int)(pr * 255 / pa) : 0, sg = pa ? (int)(pg * 255 / pa) : 0, sb = pa ? (int)(pb * 255 / pa) : 0;
    if (sr > 255) sr = 255; if (sg > 255) sg = 255; if (sb > 255) sb = 255;
    int rr, rg, rb;
    if (m >= BL_HUE && m <= BL_LUM) {
        int r = 0, g = 0, b = 0;
        switch (m) {
        case BL_HUE: r = sr; g = sg; b = sb; setsat(&r, &g, &b, sat(br, bg, bb)); setlum(&r, &g, &b, lum(br, bg, bb)); break;
        case BL_SAT: r = br; g = bg; b = bb; setsat(&r, &g, &b, sat(sr, sg, sb)); setlum(&r, &g, &b, lum(br, bg, bb)); break;
        case BL_COLOR: r = sr; g = sg; b = sb; setlum(&r, &g, &b, lum(br, bg, bb)); break;
        default: r = br; g = bg; b = bb; setlum(&r, &g, &b, lum(sr, sg, sb)); break;
        }
        rr = r; rg = g; rb = b;
    } else { rr = sep(m, br, sr); rg = sep(m, bg, sg); rb = sep(m, bb, sb); }
    if (rr < 0) rr = 0; if (rr > 255) rr = 255; if (rg < 0) rg = 0; if (rg > 255) rg = 255; if (rb < 0) rb = 0; if (rb > 255) rb = 255;
    int a = (int)pa, ia = 255 - a;
    int orr = (br * ia + rr * a + 127) / 255, og = (bg * ia + rg * a + 127) / 255, ob = (bb * ia + rb * a + 127) / 255;
    return ((uint32_t)orr << 16) | ((uint32_t)og << 8) | (uint32_t)ob;
}
