/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#pragma GCC optimize("O2")
#include "cff.h"
#include <stddef.h>

/*
 * CFF-Umrisse (OpenType "CFF " mit Type-2-Charstrings), Nov 2026. Liest Name-/Top-DICT-/String-/Global-Subr-INDEX, Top-DICT (CharStrings,
 * Private, FDArray, FDSelect), lokale Unterprogramme je Font-DICT (CID-Schriften) und fuehrt die Charstrings aus. Die kubischen Kurven
 * werden in je vier quadratische zerlegt, damit der TrueType-Rasterisierer (wfont.c) sie ohne Aenderung zeichnen kann.
 * Nicht: CFF2 (variable CFF), seac-artiges endchar (veraltet), Zufalls-/Arithmetikoperatoren.
 */

static inline unsigned be16(const uint8_t* p) { return ((unsigned)p[0] << 8) | p[1]; }

/* INDEX ab Offset o: Anzahl, Eintrag i (Zeiger, Laenge), Ende des INDEX; 0 = Fehler */
static int idx_kopf(const uint8_t* d, uint32_t n, uint32_t o, unsigned* cnt, unsigned* osz, uint32_t* offs, uint32_t* ende) {
    if (o + 2 > n) return 0;
    *cnt = be16(d + o);
    if (*cnt == 0) { *osz = 0; *offs = o + 2; *ende = o + 2; return 1; }
    if (o + 3 > n) return 0;
    *osz = d[o + 2];
    if (*osz < 1 || *osz > 4) return 0;
    *offs = o + 3;
    uint32_t tab = (*cnt + 1) * *osz;
    if (*offs + tab > n) return 0;
    uint32_t v = 0;
    for (unsigned k = 0; k < *osz; k++) v = (v << 8) | d[*offs + *cnt * *osz + k];
    if (v < 1) return 0;
    *ende = *offs + tab + v - 1;
    if (*ende > n) return 0;
    return 1;
}
static int idx_get(const uint8_t* d, uint32_t n, uint32_t o, unsigned i, const uint8_t** p, uint32_t* l) {
    unsigned cnt, osz; uint32_t offs, ende;
    if (!idx_kopf(d, n, o, &cnt, &osz, &offs, &ende) || i >= cnt) return 0;
    uint32_t a = 0, b = 0;
    for (unsigned k = 0; k < osz; k++) { a = (a << 8) | d[offs + i * osz + k]; b = (b << 8) | d[offs + (i + 1) * osz + k]; }
    uint32_t base = offs + (cnt + 1) * osz - 1;
    if (b < a || base + b > n || a < 1) return 0;
    *p = d + base + a; *l = b - a;
    return 1;
}
static unsigned idx_anzahl(const uint8_t* d, uint32_t n, uint32_t o) {
    unsigned cnt, osz; uint32_t offs, ende;
    return idx_kopf(d, n, o, &cnt, &osz, &offs, &ende) ? cnt : 0;
}

/* DICT lesen: liefert die Operanden des gesuchten Operators (key, bei Escape 0x0C00 | b1). Operanden als 16.16 */
static int dict_suchen(const uint8_t* p, uint32_t l, unsigned key, int32_t* ops, int maxops) {
    int32_t st[48]; int ns = 0; uint32_t i = 0;
    while (i < l) {
        unsigned b = p[i++];
        if (b <= 21) {
            unsigned op = b;
            if (b == 12) { if (i >= l) return -1; op = 0x0C00 | p[i++]; }
            if (op == key) { int c = ns < maxops ? ns : maxops; for (int k = 0; k < c; k++) ops[k] = st[k]; return ns; }
            ns = 0;
        } else if (b == 28) { if (i + 2 > l) return -1; if (ns < 48) st[ns++] = (int32_t)(int16_t)be16(p + i); i += 2; }
        else if (b == 29) { if (i + 4 > l) return -1; if (ns < 48) st[ns++] = (int32_t)(((uint32_t)p[i] << 24) | ((uint32_t)p[i + 1] << 16) | ((uint32_t)p[i + 2] << 8) | p[i + 3]); i += 4; }
        else if (b == 30) { while (i < l) { unsigned v = p[i++]; if ((v & 15) == 15 || (v >> 4) == 15) break; } if (ns < 48) st[ns++] = 0; }
        else if (b >= 32 && b <= 246) { if (ns < 48) st[ns++] = ((int32_t)b - 139); }
        else if (b >= 247 && b <= 250) { if (i >= l) return -1; if (ns < 48) st[ns++] = (((int32_t)(b - 247) * 256 + p[i] + 108)); i++; }
        else if (b >= 251 && b <= 254) { if (i >= l) return -1; if (ns < 48) st[ns++] = (-((int32_t)(b - 251) * 256) - p[i] - 108); i++; }
        else return -1;
    }
    return -1;
}


/* Ganzzahl-Operand */
static inline int32_t gz(int32_t v) { return v; }

int cff_init(struct cff* c, const uint8_t* d, uint32_t n) {
    if (n < 4 || d[0] != 1) return 0;                    /* Hauptversion 1 (CFF2 hat 2) */
    c->d = d; c->n = n;
    uint32_t o = d[2];                                   /* hdrSize */
    unsigned cnt, osz; uint32_t offs, ende;
    if (!idx_kopf(d, n, o, &cnt, &osz, &offs, &ende)) return 0;      /* Name INDEX */
    o = ende;
    const uint8_t* top; uint32_t topl;
    if (!idx_get(d, n, o, 0, &top, &topl)) return 0;                 /* Top DICT INDEX, 1 Eintrag */
    if (!idx_kopf(d, n, o, &cnt, &osz, &offs, &ende)) return 0;
    o = ende;
    if (!idx_kopf(d, n, o, &cnt, &osz, &offs, &ende)) return 0;      /* String INDEX */
    c->gsubr = ende;                                                 /* Global Subr INDEX */
    int32_t v[4];
    if (dict_suchen(top, topl, 0x0C06, v, 1) > 0 && gz(v[0]) != 2) return 0;       /* CharstringType */
    if (dict_suchen(top, topl, 17, v, 1) < 1) return 0;
    c->cs = (uint32_t)gz(v[0]);
    c->ncs = (int)idx_anzahl(d, n, c->cs);
    if (c->ncs < 1) return 0;
    for (int i = 0; i < CFF_FD_MAX; i++) c->subr[i] = 0;
    c->nfd = 1; c->fdsel = 0; c->cid = 0;
    if (dict_suchen(top, topl, 0x0C24, v, 1) > 0) {                  /* FDArray: CID-Schrift */
        uint32_t fda = (uint32_t)gz(v[0]);
        unsigned nf = idx_anzahl(d, n, fda);
        if (nf < 1) return 0;
        if (nf > CFF_FD_MAX) nf = CFF_FD_MAX;
        c->nfd = (int)nf; c->cid = 1;
        for (unsigned k = 0; k < nf; k++) {
            const uint8_t* fp; uint32_t fl; int32_t pv[2];
            if (!idx_get(d, n, fda, k, &fp, &fl)) continue;
            if (dict_suchen(fp, fl, 18, pv, 2) == 2) {
                uint32_t psz = (uint32_t)gz(pv[0]), po = (uint32_t)gz(pv[1]);
                if (po + psz <= n) { int32_t sv[1]; if (dict_suchen(d + po, psz, 19, sv, 1) > 0) c->subr[k] = po + (uint32_t)gz(sv[0]); }
            }
        }
        if (dict_suchen(top, topl, 0x0C25, v, 1) > 0) c->fdsel = (uint32_t)gz(v[0]);
    } else {
        int32_t pv[2];
        if (dict_suchen(top, topl, 18, pv, 2) == 2) {
            uint32_t psz = (uint32_t)gz(pv[0]), po = (uint32_t)gz(pv[1]);
            if (po + psz <= n) { int32_t sv[1]; if (dict_suchen(d + po, psz, 19, sv, 1) > 0) c->subr[0] = po + (uint32_t)gz(sv[0]); }
        }
    }
    return 1;
}

static int fd_von(const struct cff* c, int g) {
    if (!c->cid || !c->fdsel) return 0;
    const uint8_t* d = c->d; uint32_t o = c->fdsel;
    if (o + 1 > c->n) return 0;
    if (d[o] == 0) { if (o + 1 + (uint32_t)g >= c->n) return 0; int f = d[o + 1 + g]; return f < c->nfd ? f : 0; }
    if (d[o] == 3) {
        if (o + 3 > c->n) return 0;
        unsigned nr = be16(d + o + 1);
        if (o + 3 + nr * 3 + 2 > c->n) return 0;
        for (unsigned k = 0; k < nr; k++) {
            unsigned first = be16(d + o + 3 + k * 3), next = be16(d + o + 3 + (k + 1) * 3);
            if ((unsigned)g >= first && (unsigned)g < next) { int f = d[o + 3 + k * 3 + 2]; return f < c->nfd ? f : 0; }
        }
    }
    return 0;
}

/* ── Ausfuehrung ── */
struct lauf {
    const struct cff* c; struct cff_out* o;
    int32_t st[CFF_STACK]; int ns;
    int32_t x, y;               /* 16.16 */
    int nh;                     /* Anzahl Hints */
    int offen;                  /* Kontur offen */
    int fehler;
    int32_t startx, starty;
    uint32_t lsubr;
};

static inline int32_t rund(int32_t v) { return (v + 32768) >> 16; }
static void punkt(struct lauf* L, int32_t x, int32_t y, int an) {
    struct cff_out* o = L->o;
    if (o->np >= o->maxpt) { L->fehler = 1; return; }
    o->x[o->np] = rund(x); o->y[o->np] = rund(y); o->an[o->np] = (uint8_t)an; o->np++;
}
static void schliessen(struct lauf* L) {
    if (L->offen) {
        struct cff_out* o = L->o;
        if (o->nc >= o->maxct) { L->fehler = 1; return; }
        o->ende[o->nc++] = o->np - 1;
        L->offen = 0;
    }
}
static void nach(struct lauf* L, int32_t dx, int32_t dy) {
    schliessen(L);
    L->x += dx; L->y += dy;
    L->startx = L->x; L->starty = L->y;
    punkt(L, L->x, L->y, 1); L->offen = 1;
}
static void linie(struct lauf* L, int32_t dx, int32_t dy) {
    if (!L->offen) { punkt(L, L->x, L->y, 1); L->offen = 1; }
    L->x += dx; L->y += dy; punkt(L, L->x, L->y, 1);
}
/* Kubik (p0 = aktueller Punkt) in 4 Quadratiken */
static void kubik_quad(struct lauf* L, int64_t x0, int64_t y0, int64_t x1, int64_t y1, int64_t x2, int64_t y2, int64_t x3, int64_t y3, int tiefe) {
    if (tiefe < 2) {
        int64_t ax = (x0 + x1) / 2, ay = (y0 + y1) / 2, bx = (x1 + x2) / 2, by = (y1 + y2) / 2, cx = (x2 + x3) / 2, cy = (y2 + y3) / 2;
        int64_t dx = (ax + bx) / 2, dy = (ay + by) / 2, ex = (bx + cx) / 2, ey = (by + cy) / 2, fx = (dx + ex) / 2, fy = (dy + ey) / 2;
        kubik_quad(L, x0, y0, ax, ay, dx, dy, fx, fy, tiefe + 1);
        kubik_quad(L, fx, fy, ex, ey, cx, cy, x3, y3, tiefe + 1);
        return;
    }
    int64_t qx = (3 * (x1 + x2) - (x0 + x3)) / 4, qy = (3 * (y1 + y2) - (y0 + y3)) / 4;
    punkt(L, (int32_t)qx, (int32_t)qy, 0);
    punkt(L, (int32_t)x3, (int32_t)y3, 1);
}
static void kurve(struct lauf* L, int32_t dx1, int32_t dy1, int32_t dx2, int32_t dy2, int32_t dx3, int32_t dy3) {
    if (!L->offen) { punkt(L, L->x, L->y, 1); L->offen = 1; }
    int64_t x0 = L->x, y0 = L->y, x1 = x0 + dx1, y1 = y0 + dy1, x2 = x1 + dx2, y2 = y1 + dy2, x3 = x2 + dx3, y3 = y2 + dy3;
    kubik_quad(L, x0, y0, x1, y1, x2, y2, x3, y3, 0);
    L->x = (int32_t)x3; L->y = (int32_t)y3;
}

static int bias(unsigned n) { return n < 1240 ? 107 : n < 33900 ? 1131 : 32768; }

static int ausfuehren(struct lauf* L, const uint8_t* p, uint32_t l, int tiefe, int* ende) {
    if (tiefe > 10) { L->fehler = 1; return 0; }
    uint32_t i = 0;
    while (i < l && !L->fehler && !*ende) {
        unsigned b = p[i++];
        if (b >= 32 || b == 28) {
            int32_t v;
            if (b == 28) { if (i + 2 > l) { L->fehler = 1; return 0; } v = (int32_t)(int16_t)be16(p + i) << 16; i += 2; }
            else if (b <= 246) v = ((int32_t)b - 139) << 16;
            else if (b <= 250) { if (i >= l) { L->fehler = 1; return 0; } v = ((int32_t)(b - 247) * 256 + p[i++] + 108) << 16; }
            else if (b <= 254) { if (i >= l) { L->fehler = 1; return 0; } v = (-((int32_t)(b - 251) * 256) - p[i++] - 108) << 16; }
            else { if (i + 4 > l) { L->fehler = 1; return 0; } v = (int32_t)(((uint32_t)p[i] << 24) | ((uint32_t)p[i + 1] << 16) | ((uint32_t)p[i + 2] << 8) | p[i + 3]); i += 4; }
            if (L->ns >= CFF_STACK) { L->fehler = 1; return 0; }
            L->st[L->ns++] = v;
            continue;
        }
        int32_t* a = L->st; int n = L->ns;
        switch (b) {
        case 1: case 3: case 18: case 23: L->nh += n / 2; L->ns = 0; break;
        case 19: case 20: L->nh += n / 2; L->ns = 0; i += (uint32_t)(L->nh + 7) / 8; break;
        case 21: if (n >= 2) nach(L, a[n - 2], a[n - 1]); L->ns = 0; break;
        case 22: if (n >= 1) nach(L, a[n - 1], 0); L->ns = 0; break;
        case 4:  if (n >= 1) nach(L, 0, a[n - 1]); L->ns = 0; break;
        case 5:  for (int k = 0; k + 2 <= n; k += 2) linie(L, a[k], a[k + 1]); L->ns = 0; break;
        case 6: case 7: {
            int h = (b == 6);
            for (int k = 0; k < n; k++) { if (h) linie(L, a[k], 0); else linie(L, 0, a[k]); h = !h; }
            L->ns = 0; break; }
        case 8:  for (int k = 0; k + 6 <= n; k += 6) kurve(L, a[k], a[k + 1], a[k + 2], a[k + 3], a[k + 4], a[k + 5]); L->ns = 0; break;
        case 24: { int k = 0; for (; k + 8 <= n; k += 6) kurve(L, a[k], a[k + 1], a[k + 2], a[k + 3], a[k + 4], a[k + 5]); if (k + 2 <= n) linie(L, a[k], a[k + 1]); L->ns = 0; break; }
        case 25: { int k = 0; for (; k + 8 <= n; k += 2) linie(L, a[k], a[k + 1]); if (k + 6 <= n) kurve(L, a[k], a[k + 1], a[k + 2], a[k + 3], a[k + 4], a[k + 5]); L->ns = 0; break; }
        case 26: { int k = 0; int32_t dx1 = 0; if (n & 1) dx1 = a[k++];
            for (; k + 4 <= n; k += 4) { kurve(L, dx1, a[k], a[k + 1], a[k + 2], 0, a[k + 3]); dx1 = 0; } L->ns = 0; break; }
        case 27: { int k = 0; int32_t dy1 = 0; if (n & 1) dy1 = a[k++];
            for (; k + 4 <= n; k += 4) { kurve(L, a[k], dy1, a[k + 1], a[k + 2], a[k + 3], 0); dy1 = 0; } L->ns = 0; break; }
        case 30: case 31: {
            int h = (b == 31);
            for (int k = 0; k + 4 <= n; k += 4) {
                int last = (n - k == 5);
                int32_t ex = last ? a[k + 4] : 0;
                if (h) kurve(L, a[k], 0, a[k + 1], a[k + 2], ex, a[k + 3]);
                else   kurve(L, 0, a[k], a[k + 1], a[k + 2], a[k + 3], ex);
                h = !h;
                if (last) break;
            }
            L->ns = 0; break; }
        case 10: case 29: {
            if (n < 1) { L->fehler = 1; return 0; }
            uint32_t sidx = L->lsubr; if (b == 29) sidx = L->c->gsubr;
            if (!sidx) { L->fehler = 1; return 0; }
            unsigned cnt = idx_anzahl(L->c->d, L->c->n, sidx);
            int k = (a[n - 1] >> 16) + bias(cnt); L->ns = n - 1;
            const uint8_t* sp; uint32_t sl;
            if (k < 0 || !idx_get(L->c->d, L->c->n, sidx, (unsigned)k, &sp, &sl)) { L->fehler = 1; return 0; }
            if (!ausfuehren(L, sp, sl, tiefe + 1, ende)) return 0;
            break; }
        case 11: return 1;
        case 14: schliessen(L); *ende = 1; L->ns = 0; return 1;
        case 12: {
            if (i >= l) { L->fehler = 1; return 0; }
            unsigned e = p[i++];
            if (e == 35 && n >= 12) { kurve(L, a[0], a[1], a[2], a[3], a[4], a[5]); kurve(L, a[6], a[7], a[8], a[9], a[10], a[11]); }
            else if (e == 34 && n >= 7) { kurve(L, a[0], 0, a[1], a[2], a[3], 0); kurve(L, a[4], 0, a[5], -a[2], a[6], 0); }
            else if (e == 36 && n >= 9) { kurve(L, a[0], a[1], a[2], a[3], a[4], 0); kurve(L, a[5], 0, a[6], a[7], a[8], -(a[1] + a[3] + a[7])); }
            else if (e == 37 && n >= 11) {
                int32_t dx = a[0] + a[2] + a[4] + a[6] + a[8], dy = a[1] + a[3] + a[5] + a[7] + a[9], dx6, dy6;
                if ((dx < 0 ? -dx : dx) > (dy < 0 ? -dy : dy)) { dx6 = a[10]; dy6 = -dy; } else { dx6 = -dx; dy6 = a[10]; }
                kurve(L, a[0], a[1], a[2], a[3], a[4], a[5]); kurve(L, a[6], a[7], a[8], a[9], dx6, dy6);
            }
            L->ns = 0; break; }
        default: L->ns = 0; break;     /* unbekannt/Arithmetik: Stapel verwerfen */
        }
    }
    return !L->fehler;
}

int cff_umriss(const struct cff* c, int g, struct cff_out* o) {
    if (g < 0 || g >= c->ncs) return 0;
    const uint8_t* p; uint32_t l;
    if (!idx_get(c->d, c->n, c->cs, (unsigned)g, &p, &l)) return 1;      /* leer */
    struct lauf L;
    L.c = c; L.o = o; L.ns = 0; L.x = L.y = 0; L.nh = 0; L.offen = 0; L.fehler = 0; L.startx = L.starty = 0;
    L.lsubr = c->subr[fd_von(c, g)];
    int ende = 0;
    int np0 = o->np, nc0 = o->nc;
    ausfuehren(&L, p, l, 0, &ende);
    schliessen(&L);
    if (L.fehler) { o->np = np0; o->nc = nc0; return 0; }
    return 1;
}
