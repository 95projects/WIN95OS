/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* w95crt.dll: TrueType-Leser und Rasterung (Grundlage fuer DirectWrite, dwrite.c).
 *
 * Liest sfnt-Dateien (auch Sammlungen .ttc): cmap (Format 4, 12, 0, 6), glyf/loca (einfache und zusammengesetzte Glyphen,
 * Quadratkurven), hmtx/hhea, head, maxp, OS/2, name, post. CFF-Umrisse (.otf mit "CFF ") werden nicht gelesen - die
 * mitgelieferten Schriften sind TrueType.
 * Rasterung: Flaechenabdeckung je Pixel (Akkumulationspuffer mit vorzeichenbehafteter Flaeche, zeilenweise aufsummiert),
 * Kurven werden in Strecken zerlegt. Kein Hinting.
 */
#include <windows.h>
#include <stdint.h>
#include <string.h>
#include <math.h>
#include "ttf.h"

static unsigned be16(const uint8_t* p) { return ((unsigned)p[0] << 8) | p[1]; }
static int bi16(const uint8_t* p) { return (int16_t)be16(p); }
static uint32_t be32(const uint8_t* p) { return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]; }

int ttf_tabelle(const struct ttf* f, uint32_t tag, uint32_t* off, uint32_t* len) {
    const uint8_t* d = f->d; uint32_t b = f->basis;
    if (b + 12 > f->n) return 0;
    unsigned nt = be16(d + b + 4);
    if (b + 12 + nt * 16u > f->n) return 0;
    for (unsigned i = 0; i < nt; i++) {
        const uint8_t* e = d + b + 12 + i * 16;
        if (be32(e) == tag) {
            uint32_t o = be32(e + 8), l = be32(e + 12);
            if (o > f->n || l > f->n - o) return 0;
            *off = o; *len = l; return 1;
        }
    }
    return 0;
}
#define TAG(a, b, c, d) (((uint32_t)(a) << 24) | ((uint32_t)(b) << 16) | ((uint32_t)(c) << 8) | (uint32_t)(d))

int ttf_anzahl(const uint8_t* d, uint32_t n) {   /* Schriften in der Datei (1 oder Zahl der .ttc-Eintraege) */
    if (n >= 12 && be32(d) == TAG('t', 't', 'c', 'f')) return (int)be32(d + 8);
    return n >= 12 ? 1 : 0;
}

static void cmap_waehlen(struct ttf* f) {
    uint32_t cm, cml; f->cmap = 0;
    if (!ttf_tabelle(f, TAG('c', 'm', 'a', 'p'), &cm, &cml) || cml < 4) return;
    const uint8_t* d = f->d;
    unsigned nt = be16(d + cm + 2); int bestp = -1;
    for (unsigned i = 0; i < nt && 4 + (i + 1) * 8 <= cml; i++) {
        const uint8_t* r = d + cm + 4 + i * 8;
        unsigned pl = be16(r), en = be16(r + 2); uint32_t o = be32(r + 4);
        if (o + 4 > cml) continue;
        unsigned fm = be16(d + cm + o);
        int p = -1;
        if (pl == 3 && en == 10 && fm == 12) p = 5;
        else if (pl == 0 && fm == 12) p = 4;
        else if (pl == 3 && en == 1 && fm == 4) p = 3;
        else if (pl == 0 && fm == 4) p = 2;
        else if (pl == 3 && en == 0 && fm == 4) { p = 1; f->symbol = 1; }
        else if (fm == 0 || fm == 6) p = 0;
        if (p > bestp) { bestp = p; f->cmap = cm + o; f->cmap_len = cml - o; }
    }
}

int ttf_laden(struct ttf* f, const uint8_t* d, uint32_t n, int index) {
    memset(f, 0, sizeof *f);
    f->d = d; f->n = n;
    if (n < 12) return 0;
    if (be32(d) == TAG('t', 't', 'c', 'f')) {
        uint32_t cnt = be32(d + 8); if ((uint32_t)index >= cnt || 12 + (uint32_t)index * 4 + 4 > n) return 0;
        f->basis = be32(d + 12 + index * 4); if (f->basis + 12 > n) return 0;
    } else if (index) return 0;
    uint32_t o, l;
    if (!ttf_tabelle(f, TAG('h', 'e', 'a', 'd'), &o, &l) || l < 54) return 0;
    f->upem = (int)be16(d + o + 18); f->locfmt = bi16(d + o + 50);
    f->xmin = bi16(d + o + 36); f->ymin = bi16(d + o + 38); f->xmax = bi16(d + o + 40); f->ymax = bi16(d + o + 42);
    f->mac_stil = (int)be16(d + o + 44);
    if (f->upem < 16) return 0;
    if (!ttf_tabelle(f, TAG('m', 'a', 'x', 'p'), &o, &l) || l < 6) return 0;
    f->nglyph = (int)be16(d + o + 4);
    if (ttf_tabelle(f, TAG('h', 'h', 'e', 'a'), &o, &l) && l >= 36) {
        f->asc = bi16(d + o + 4); f->desc = -bi16(d + o + 6); f->gap = bi16(d + o + 8); f->nhm = (int)be16(d + o + 34);
    }
    ttf_tabelle(f, TAG('h', 'm', 't', 'x'), &f->hmtx, &f->hmtx_len);
    ttf_tabelle(f, TAG('l', 'o', 'c', 'a'), &f->loca, &f->loca_len);
    ttf_tabelle(f, TAG('g', 'l', 'y', 'f'), &f->glyf, &f->glyf_len);
    f->gewicht = 400; f->breite = 5;
    if (ttf_tabelle(f, TAG('O', 'S', '/', '2'), &o, &l) && l >= 78) {
        f->gewicht = (int)be16(d + o + 4); f->breite = (int)be16(d + o + 6);
        f->fs_sel = (int)be16(d + o + 62);
        f->typo_asc = bi16(d + o + 68); f->typo_desc = -bi16(d + o + 70); f->typo_gap = bi16(d + o + 72);
        f->win_asc = (int)be16(d + o + 74); f->win_desc = (int)be16(d + o + 76);
        f->strike_size = bi16(d + o + 26); f->strike_pos = bi16(d + o + 28);
        if (l >= 90) { f->x_hoehe = bi16(d + o + 86); f->cap_hoehe = bi16(d + o + 88); }
    }
    if (!f->win_asc) { f->win_asc = f->asc; f->win_desc = f->desc; }
    if (ttf_tabelle(f, TAG('p', 'o', 's', 't'), &o, &l) && l >= 16) { f->ul_pos = bi16(d + o + 8); f->ul_dicke = bi16(d + o + 10); }
    if (!f->ul_dicke) { f->ul_dicke = f->upem / 14; f->ul_pos = -f->upem / 10; }
    if (!f->strike_size) { f->strike_size = f->ul_dicke; f->strike_pos = f->upem * 3 / 10; }
    if (!f->x_hoehe) f->x_hoehe = f->upem / 2;
    if (!f->cap_hoehe) f->cap_hoehe = f->upem * 7 / 10;
    cmap_waehlen(f);
    return f->glyf && f->loca;   /* nur TrueType-Umrisse */
}

int ttf_glyphe(const struct ttf* f, uint32_t c) {
    if (!f->cmap) return 0;
    const uint8_t* t = f->d + f->cmap; uint32_t tl = f->cmap_len;
    unsigned fm = be16(t);
    if (f->symbol && c < 0x100) c |= 0xF000;   /* Symbolschriften: Zeichen liegen bei U+F0xx */
    if (fm == 0) { if (tl < 262 || c > 255) return 0; return t[6 + c]; }
    if (fm == 6) { if (tl < 10) return 0; unsigned first = be16(t + 6), cnt = be16(t + 8); if (c < first || c >= first + cnt || 10 + (c - first) * 2 + 2 > tl) return 0; return (int)be16(t + 10 + (c - first) * 2); }
    if (fm == 12) {
        if (tl < 16) return 0;
        uint32_t ng = be32(t + 12), lo = 0, hi = ng;
        while (lo < hi) {   /* Gruppen sind sortiert */
            uint32_t m = (lo + hi) / 2; if (16 + (m + 1) * 12 > tl) return 0;
            const uint8_t* g = t + 16 + m * 12; uint32_t s = be32(g), e = be32(g + 4);
            if (c < s) hi = m; else if (c > e) lo = m + 1; else return (int)(be32(g + 8) + (c - s));
        }
        return 0;
    }
    if (fm == 4) {
        if (tl < 16 || c > 0xFFFF) return 0;
        unsigned sc = be16(t + 6) / 2;
        if (16u + sc * 8u > tl) return 0;
        const uint8_t* endc = t + 14; const uint8_t* startc = t + 16 + sc * 2; const uint8_t* delta = t + 16 + sc * 4; const uint8_t* ro = t + 16 + sc * 6;
        unsigned lo = 0, hi = sc;
        while (lo < hi) { unsigned m = (lo + hi) / 2; if (be16(endc + m * 2) < c) lo = m + 1; else hi = m; }
        if (lo >= sc) return 0;
        unsigned i = lo, s = be16(startc + i * 2);
        if (c < s) return 0;
        unsigned r = be16(ro + i * 2); int dl = bi16(delta + i * 2);
        if (r == 0) return (int)((c + (unsigned)dl) & 0xFFFF);
        uint32_t po = (uint32_t)(ro + i * 2 - t) + r + (c - s) * 2;
        if (po + 2 > tl) return 0;
        unsigned g = be16(t + po);
        return g ? (int)((g + (unsigned)dl) & 0xFFFF) : 0;
    }
    return 0;
}

int ttf_vorschub(const struct ttf* f, int g, int* lsb) {
    if (lsb) *lsb = 0;
    if (!f->hmtx || f->nhm <= 0) return f->upem / 2;
    const uint8_t* h = f->d + f->hmtx;
    int idx = g < f->nhm ? g : f->nhm - 1;
    if ((uint32_t)(idx * 4 + 4) > f->hmtx_len) return f->upem / 2;
    int adv = (int)be16(h + idx * 4);
    if (lsb) {
        if (g < f->nhm) *lsb = bi16(h + g * 4 + 2);
        else { uint32_t o = (uint32_t)f->nhm * 4 + (uint32_t)(g - f->nhm) * 2; if (o + 2 <= f->hmtx_len) *lsb = bi16(h + o); }
    }
    return adv;
}

static int glyf_bereich(const struct ttf* f, int g, uint32_t* o, uint32_t* l) {
    if (g < 0 || g >= f->nglyph) return 0;
    const uint8_t* lc = f->d + f->loca; uint32_t a, b;
    if (f->locfmt == 0) { if ((uint32_t)(g + 2) * 2 > f->loca_len) return 0; a = be16(lc + g * 2) * 2u; b = be16(lc + g * 2 + 2) * 2u; }
    else { if ((uint32_t)(g + 2) * 4 > f->loca_len) return 0; a = be32(lc + g * 4); b = be32(lc + g * 4 + 4); }
    if (b < a || b > f->glyf_len) return 0;
    *o = f->glyf + a; *l = b - a; return 1;
}

int ttf_box(const struct ttf* f, int g, int* x0, int* y0, int* x1, int* y1) {
    uint32_t o, l; *x0 = *y0 = *x1 = *y1 = 0;
    if (!glyf_bereich(f, g, &o, &l) || l < 10) return 0;
    const uint8_t* p = f->d + o;
    *x0 = bi16(p + 2); *y0 = bi16(p + 4); *x1 = bi16(p + 6); *y1 = bi16(p + 8); return 1;
}

/* Umriss: Rueckrufe in Schrifteinheiten (y nach oben). Matrix fuer zusammengesetzte Glyphen. */
static int umriss_rek(const struct ttf* f, int g, const float m[6], const struct ttf_pfad* cb, void* u, int tiefe) {
    uint32_t o, l;
    if (tiefe > 8 || !glyf_bereich(f, g, &o, &l)) return 0;
    if (l < 10) return 1;   /* leere Glyphe (Leerzeichen) */
    const uint8_t* p = f->d + o; const uint8_t* ende = p + l;
    int nc = bi16(p);
    if (nc >= 0) {
        const uint8_t* ep = p + 10;
        if (ep + nc * 2 + 2 > ende) return 0;
        int npt = nc ? (int)be16(ep + (nc - 1) * 2) + 1 : 0;
        unsigned il = be16(ep + nc * 2);
        const uint8_t* q = ep + nc * 2 + 2 + il;
        if (q > ende || npt > 65535) return 0;
        uint8_t* fl = HeapAlloc(GetProcessHeap(), 0, (size_t)npt * 9 + 16); if (!fl) return 0;
        int32_t* xs = (int32_t*)(fl + ((npt + 7) & ~7)); int32_t* ys = xs + npt;
        for (int i = 0; i < npt; ) {
            if (q >= ende) { HeapFree(GetProcessHeap(), 0, fl); return 0; }
            uint8_t b = *q++; fl[i++] = b;
            if (b & 8) { if (q >= ende) { HeapFree(GetProcessHeap(), 0, fl); return 0; } int r = *q++; while (r-- > 0 && i < npt) fl[i++] = b; }
        }
        int v = 0;
        for (int i = 0; i < npt; i++) {
            uint8_t b = fl[i];
            if (b & 2) { if (q >= ende) break; int d = *q++; v += (b & 16) ? d : -d; }
            else if (!(b & 16)) { if (q + 2 > ende) break; v += bi16(q); q += 2; }
            xs[i] = v;
        }
        v = 0;
        for (int i = 0; i < npt; i++) {
            uint8_t b = fl[i];
            if (b & 4) { if (q >= ende) break; int d = *q++; v += (b & 32) ? d : -d; }
            else if (!(b & 32)) { if (q + 2 > ende) break; v += bi16(q); q += 2; }
            ys[i] = v;
        }
        int s = 0;
        for (int c = 0; c < nc; c++) {
            int e = (int)be16(ep + c * 2); if (e < s || e >= npt) break;
            int n = e - s + 1;
            #define PX(i) (m[0] * xs[s + (i)] + m[2] * ys[s + (i)] + m[4])
            #define PY(i) (m[1] * xs[s + (i)] + m[3] * ys[s + (i)] + m[5])
            #define AN(i) (fl[s + (i)] & 1)
            /* Startpunkt: ein Punkt auf der Kurve, sonst Mitte zwischen den ersten beiden */
            int st = -1; for (int i = 0; i < n; i++) if (AN(i)) { st = i; break; }
            float sx, sy;
            if (st < 0) { sx = (PX(0) + PX(1 % n)) * 0.5f; sy = (PY(0) + PY(1 % n)) * 0.5f; st = 0; }
            else { sx = PX(st); sy = PY(st); }
            cb->anfang(u, sx, sy);
            float kx = 0, ky = 0; int hat_k = 0;
            for (int k = 1; k <= n; k++) {
                int i = (st + k) % n;
                float x = PX(i), y = PY(i);
                if (AN(i)) {
                    if (hat_k) cb->kurve(u, kx, ky, x, y); else cb->linie(u, x, y);
                    hat_k = 0;
                } else {
                    if (hat_k) { float mx = (kx + x) * 0.5f, my = (ky + y) * 0.5f; cb->kurve(u, kx, ky, mx, my); }
                    kx = x; ky = y; hat_k = 1;
                }
            }
            if (hat_k) cb->kurve(u, kx, ky, sx, sy);
            cb->schluss(u);
            #undef PX
            #undef PY
            #undef AN
            s = e + 1;
        }
        HeapFree(GetProcessHeap(), 0, fl);
        return 1;
    }
    /* zusammengesetzt */
    const uint8_t* q = p + 10;
    for (;;) {
        if (q + 4 > ende) return 0;
        unsigned flags = be16(q), gi = be16(q + 2); q += 4;
        float dx, dy;
        if (flags & 1) { if (q + 4 > ende) return 0; dx = (float)bi16(q); dy = (float)bi16(q + 2); q += 4; }
        else { if (q + 2 > ende) return 0; dx = (float)(int8_t)q[0]; dy = (float)(int8_t)q[1]; q += 2; }
        float a = 1, b = 0, c = 0, d = 1;
        if (flags & 8) { a = d = bi16(q) / 16384.0f; q += 2; }
        else if (flags & 0x40) { a = bi16(q) / 16384.0f; d = bi16(q + 2) / 16384.0f; q += 4; }
        else if (flags & 0x80) { a = bi16(q) / 16384.0f; b = bi16(q + 2) / 16384.0f; c = bi16(q + 4) / 16384.0f; d = bi16(q + 6) / 16384.0f; q += 8; }
        if (!(flags & 2)) dx = dy = 0;   /* Punktzuordnung statt Versatz: nicht umgesetzt */
        float n[6] = { m[0] * a + m[2] * b, m[1] * a + m[3] * b, m[0] * c + m[2] * d, m[1] * c + m[3] * d,
                       m[0] * dx + m[2] * dy + m[4], m[1] * dx + m[3] * dy + m[5] };
        umriss_rek(f, (int)gi, n, cb, u, tiefe + 1);
        if (!(flags & 0x20)) break;
    }
    return 1;
}
int ttf_umriss(const struct ttf* f, int g, const struct ttf_pfad* cb, void* u) {
    static const float ein[6] = { 1, 0, 0, 1, 0, 0 };
    return umriss_rek(f, g, ein, cb, u, 0);
}

/* ───── Rasterung ───── */
struct raster { float* a; int w, h; float sk, ox, oy, fett; float lx, ly, sx, sy; float m[4]; };
static void r_strecke(struct raster* r, float x0, float y0, float x1, float y1) {
    if (fabsf(y0 - y1) < 1e-6f) return;
    float dir = 1;
    if (y0 > y1) { float t = x0; x0 = x1; x1 = t; t = y0; y0 = y1; y1 = t; dir = -1; }
    float dxdy = (x1 - x0) / (y1 - y0);
    float x = x0;
    int ys = (int)floorf(y0); if (ys < 0) { x -= y0 * dxdy; ys = 0; } else if (y0 < 0) x -= y0 * dxdy;
    int ye = (int)ceilf(y1); if (ye > r->h) ye = r->h;
    if (y0 > 0) x = x0 + ((float)ys < y0 ? 0 : 0);
    for (int y = ys; y < ye; y++) {
        float top = (float)y > y0 ? (float)y : y0, bot = (float)(y + 1) < y1 ? (float)(y + 1) : y1;
        float dy = bot - top; if (dy <= 0) continue;
        float xa = x0 + (top - y0) * dxdy, xb = x0 + (bot - y0) * dxdy;
        float d = dy * dir;
        float* zeile = r->a + (size_t)y * (size_t)(r->w + 2);
        float xl = xa < xb ? xa : xb, xr = xa < xb ? xb : xa;
        if (xl < 0) xl = 0; if (xr < 0) xr = 0;
        if (xl > (float)r->w) xl = (float)r->w; if (xr > (float)r->w) xr = (float)r->w;
        int il = (int)floorf(xl), ir = (int)ceilf(xr);
        if (ir <= il + 1) {
            float xm = 0.5f * (xl + xr) - (float)il;
            zeile[il] += d - d * xm; zeile[il + 1] += d * xm;
        } else {
            float s = 1.0f / (xr - xl);
            float x0f = xl - (float)il;
            float a0 = 0.5f * s * (1 - x0f) * (1 - x0f);
            float x1f = xr - (float)ir + 1;
            float am = 0.5f * s * x1f * x1f;
            zeile[il] += d * a0;
            if (ir == il + 2) zeile[il + 1] += d * (1 - a0 - am);
            else {
                float a1 = s * (1.5f - x0f);
                zeile[il + 1] += d * (a1 - a0);
                for (int xi = il + 2; xi < ir - 1; xi++) zeile[xi] += d * s;
                float a2 = a1 + (float)(ir - il - 3) * s;
                zeile[ir - 1] += d * (1 - a2 - am);
            }
            zeile[ir] += d * am;
        }
    }
    (void)x;
}
/* Schrifteinheiten -> Pixel (y nach unten) */
static void r_tr(struct raster* r, float x, float y, float* px, float* py) {
    float X = x * r->sk, Y = y * r->sk;
    *px = r->m[0] * X + r->m[2] * Y + r->ox; *py = r->oy - (r->m[1] * X + r->m[3] * Y);
}
static void r_anfang(void* u, float x, float y) { struct raster* r = u; r_tr(r, x, y, &r->lx, &r->ly); r->sx = r->lx; r->sy = r->ly; }
static void r_linie(void* u, float x, float y) { struct raster* r = u; float px, py; r_tr(r, x, y, &px, &py); r_strecke(r, r->lx, r->ly, px, py); r->lx = px; r->ly = py; }
static void r_kurve(void* u, float cx, float cy, float x, float y) {
    struct raster* r = u; float qx, qy, px, py; r_tr(r, cx, cy, &qx, &qy); r_tr(r, x, y, &px, &py);
    float dd = fabsf(r->lx - 2 * qx + px) + fabsf(r->ly - 2 * qy + py);
    int n = 1 + (int)sqrtf(dd * 3); if (n > 32) n = 32;
    float ax = r->lx, ay = r->ly;
    for (int i = 1; i <= n; i++) {
        float t = (float)i / (float)n, mt = 1 - t;
        float bx = mt * mt * r->lx + 2 * mt * t * qx + t * t * px, by = mt * mt * r->ly + 2 * mt * t * qy + t * t * py;
        r_strecke(r, ax, ay, bx, by); ax = bx; ay = by;
    }
    r->lx = px; r->ly = py;
}
static void r_schluss(void* u) { struct raster* r = u; r_strecke(r, r->lx, r->ly, r->sx, r->sy); r->lx = r->sx; r->ly = r->sy; }

/* Glyphe als Alphamaske. px = Groesse in Pixeln (em), m = 2x2-Matrix (1,0,0,1 normal; Schraeg: 1,0,0.2,1),
 * subx = Bruchteil-Verschiebung in x. Ergebnis: b->w x b->h Bytes, Ursprung links=b->links, oben=b->oben relativ zum
 * Grundlinienpunkt (Pixel, y nach unten). 1 = ok (auch leer). */
int ttf_rastern(const struct ttf* f, int g, float px, const float m[4], float subx, float suby, struct ttf_bild* b) {
    memset(b, 0, sizeof *b);
    int x0, y0, x1, y1;
    if (!ttf_box(f, g, &x0, &y0, &x1, &y1) || x1 <= x0 || y1 <= y0) return 1;
    float sk = px / (float)f->upem;
    /* Ecken transformieren fuer die Begrenzung */
    float ex[4] = { (float)x0, (float)x1, (float)x0, (float)x1 }, ey[4] = { (float)y0, (float)y0, (float)y1, (float)y1 };
    float mnx = 1e9f, mxx = -1e9f, mny = 1e9f, mxy = -1e9f;
    for (int i = 0; i < 4; i++) {
        float X = ex[i] * sk, Y = ey[i] * sk;
        float tx = m[0] * X + m[2] * Y + subx, ty = -(m[1] * X + m[3] * Y) + suby;
        if (tx < mnx) mnx = tx; if (tx > mxx) mxx = tx; if (ty < mny) mny = ty; if (ty > mxy) mxy = ty;
    }
    int l = (int)floorf(mnx) - 1, t = (int)floorf(mny) - 1, w = (int)ceilf(mxx) - l + 2, h = (int)ceilf(mxy) - t + 2;
    if (w <= 0 || h <= 0 || w > 4096 || h > 4096) return 1;
    struct raster r; memset(&r, 0, sizeof r);
    r.w = w; r.h = h; r.sk = sk; r.ox = subx - (float)l; r.oy = suby - (float)t;
    r.m[0] = m[0]; r.m[1] = m[1]; r.m[2] = m[2]; r.m[3] = m[3];
    r.a = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(float) * (size_t)(w + 2) * (size_t)(h + 1)); if (!r.a) return 0;
    struct ttf_pfad cb = { r_anfang, r_linie, r_kurve, r_schluss };
    ttf_umriss(f, g, &cb, &r);
    b->px = HeapAlloc(GetProcessHeap(), 0, (size_t)w * (size_t)h); if (!b->px) { HeapFree(GetProcessHeap(), 0, r.a); return 0; }
    for (int y = 0; y < h; y++) {
        float acc = 0; float* z = r.a + (size_t)y * (size_t)(w + 2);
        for (int x = 0; x < w; x++) { acc += z[x]; float v = fabsf(acc); if (v > 1) v = 1; b->px[y * w + x] = (uint8_t)(v * 255.0f + 0.5f); }
    }
    HeapFree(GetProcessHeap(), 0, r.a);
    b->w = w; b->h = h; b->links = l; b->oben = t;
    return 1;
}
void ttf_bild_frei(struct ttf_bild* b) { if (b->px) HeapFree(GetProcessHeap(), 0, b->px); b->px = 0; }

/* Namen aus der name-Tabelle (UTF-16, Windows-Plattform bevorzugt, Englisch bevorzugt). 1 = gefunden */
int ttf_name(const struct ttf* f, int id, wchar_t* out, int max) {
    uint32_t o, l; out[0] = 0;
    if (!ttf_tabelle(f, TAG('n', 'a', 'm', 'e'), &o, &l) || l < 6) return 0;
    const uint8_t* d = f->d + o;
    unsigned cnt = be16(d + 2), so = be16(d + 4);
    int best = -1, bestp = -1;
    for (unsigned i = 0; i < cnt && 6 + (i + 1) * 12 <= l; i++) {
        const uint8_t* r = d + 6 + i * 12;
        unsigned pl = be16(r), en = be16(r + 2), la = be16(r + 4), ni = be16(r + 6);
        if ((int)ni != id) continue;
        int p = -1;
        if (pl == 3 && (en == 1 || en == 10)) p = la == 0x409 ? 3 : 2;
        else if (pl == 0) p = 1;
        else if (pl == 1 && en == 0) p = 0;
        if (p > bestp) { bestp = p; best = (int)i; }
    }
    if (best < 0) return 0;
    const uint8_t* r = d + 6 + best * 12;
    unsigned pl = be16(r), len = be16(r + 8), off = be16(r + 10);
    if (so + off + len > l) return 0;
    const uint8_t* s = d + so + off; int n = 0;
    if (pl == 1) { for (unsigned i = 0; i < len && n < max - 1; i++) out[n++] = s[i]; }
    else for (unsigned i = 0; i + 1 < len && n < max - 1; i += 2) out[n++] = (wchar_t)be16(s + i);
    out[n] = 0;
    return n > 0;
}
