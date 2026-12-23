/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "layout.h"
#include "layoutint.h"
#include "heap.h"
#include "netdev.h"
#include "string.h"
#include "utf8.h"
#include "browserbild.h"
#include "formular.h"
#include "cssint.h"
#include "cssanim.h"
#include "hoeflich.h"

/*
 * Layout-Kern: Stilpass (inkl. ::before/::after), Block-Layout mit Seitenabstaenden und Floats, ersetzte
 * Elemente, absolute/fixe/relative Positionierung, Mindest-/Hoechstbreiten ("intrinsic sizes") und der Treiber.
 * Zeilenumbruch steht in layout_inline.c, Flex/Gitter/Tabellen in layout_flex.c / layout_grid.c / layout_table.c.
 */

int lay_vw = 800, lay_vh = 600;
int lay_tiefe;
static int g_vh_vorgabe = 600;
static int g_maxx, g_maxy;
#define TIEFE_MAX 400

/* ─── Zugriff auf Laengen ─── */

static int zeilen_klemmen(struct dom_node* n, int cy, int ch, int max, int rechts);
/* Laenge in Einheiten (1/64 px); basis ebenfalls in Einheiten. Prozent wie Chromium abgeschnitten (nicht gerundet). */
int lay_len(const struct len* l, int basis) {
    long x = (long)l->px * LU + l->pad;
    long p = (l->pct || l->pfr) ? (long)basis * ((long)l->pct * 64 + l->pfr) / 64000 : 0;
    switch (l->k) {
    case LEN_PX: return (int)(x + p);
    case LEN_MIN: return (int)(x < p ? x : p);
    case LEN_MAX: return (int)(x > p ? x : p);
    default: return 0;
    }
}

/* Zeilenhoehe in Einheiten: Zahl/Prozent genau (Chromium: ComputedLineHeightAsFixed), normal wie style_zeilenhoehe */
int lay_zh(const struct style* s) {
    int px = s->font_px > 0 ? s->font_px : 16;
    long h;
    if (s->lh_kind == 1) h = (long)px * LU * s->lh_val / 100;
    else if (s->lh_kind == 2) h = (long)s->lh_val * LU + s->lh_fr;
    else h = (long)style_zeilenhoehe(s) * LU;
    return h < LU ? LU : (int)h;
}

int lay_definit(const struct len* l, int basis) {
    if (l->k == LEN_PX) return l->pct == 0 || basis >= 0;
    if (l->k == LEN_MIN || l->k == LEN_MAX) return basis >= 0;
    return 0;
}

void lay_boxm(const struct style* st, int cbw, struct boxm* m) {
    int b = cbw < 0 ? 0 : cbw;
    int* mm[4] = { &m->mt, &m->mr, &m->mb, &m->ml };
    int* pp[4] = { &m->pt, &m->pr, &m->pb, &m->pl };
    int* bb[4] = { &m->bt, &m->br, &m->bb, &m->bl };
    for (int i = 0; i < 4; i++) {
        *mm[i] = st->margin[i].k == LEN_AUTO ? 0 : lay_len(&st->margin[i], b);
        int p = lay_len(&st->padding[i], b); *pp[i] = p < 0 ? 0 : p;
        *bb[i] = LBW(st, i);
    }
    m->auto_t = st->margin[0].k == LEN_AUTO; m->auto_r = st->margin[1].k == LEN_AUTO;
    m->auto_b = st->margin[2].k == LEN_AUTO; m->auto_l = st->margin[3].k == LEN_AUTO;
}

int lay_wert_zu_bb(const struct style* st, const struct boxm* m, int v, int horiz) {
    int ex = horiz ? m->pl + m->pr + m->bl + m->br : m->pt + m->pb + m->bt + m->bb;
    if (v < 0) v = 0;
    return st->box_sizing == BX_BORDER ? imax(v, ex) : v + ex;
}

int lay_bb_zu_inhalt(const struct style* st, const struct boxm* m, int v, int horiz) {
    (void)st;
    int ex = horiz ? m->pl + m->pr + m->bl + m->br : m->pt + m->pb + m->bt + m->bb;
    return imax(0, v - ex);
}

/* Angabe in Inhaltsmass (fuer min-/max-height): -1 wenn nicht bestimmbar */
static int hoehe_inhalt(const struct style* st, const struct boxm* m, const struct len* l, int cbh) {
    if (!lay_definit(l, cbh)) return -1;
    int v = lay_len(l, cbh);
    if (v < 0) v = 0;
    if (st->box_sizing == BX_BORDER) v = imax(0, v - (m->pt + m->pb + m->bt + m->bb));
    return v;
}

/* ─── Baum durchlaufen (mit ::before/::after) ─── */

/* Kinder im "flachen" Baum (Shadow DOM): ein Host zeigt die Kinder seiner Schattenwurzel; ein Slot mit zugewiesenen Knoten zeigt diese, sonst seine eigenen
 * Kinder (Ersatzinhalt); zugewiesene Knoten und die Kinder einer Schattenwurzel sind ueber fnext/fparent verkettet. Pseudo-Elemente kommen dazu. */
struct dom_node* lay_flat_erstes(struct dom_node* p) {
    if (p->sflag & SF_HOST) return p->shadow ? p->shadow->erstes_kind : 0;
    if (p->sflag & SF_SLOTA) return p->ffirst;
    return p->erstes_kind;
}
struct dom_node* lay_flat_naechstes(struct dom_node* c) { return (c->sflag & SF_FLAT) ? c->fnext : c->naechstes_geschwister; }
struct dom_node* lay_flat_eltern(struct dom_node* c) {
    if (c->sflag & SF_FLAT) return c->fparent;
    if (c->eltern && (c->eltern->sflag & SF_ROOT)) return c->eltern->shadow;
    return c->eltern;
}

struct dom_node* lay_kind_erstes(struct dom_node* p) {
    if (p->senk) return p->senk;                       /* senkrechter Fluss: der gedrehte Innenblock enthaelt die Kinder */
    if (p->pseudo == 3) p = p->eltern;
    if (p->before) return p->before;
    struct dom_node* f = lay_flat_erstes(p);
    if (f) return f;
    return p->after;
}

struct dom_node* lay_kind_naechstes(struct dom_node* c) {
    if (c->pseudo == 1) {
        struct dom_node* p = c->eltern;
        struct dom_node* f = lay_flat_erstes(p);
        return f ? f : p->after;
    }
    if (c->pseudo == 2 || c->pseudo == 3) return 0;
    struct dom_node* nx = lay_flat_naechstes(c);
    if (nx) return nx;
    struct dom_node* par = lay_flat_eltern(c);
    return par ? par->after : 0;
}

/* ─── Verschieben ─── */

void lay_verschieben(struct dom_node* n, int dx, int dy) {
    if (!dx && !dy) return;
    n->x += dx; n->y += dy;
    for (struct text_fragment* f = n->fragmente; f; f = f->naechstes) { f->x += dx; f->y += dy; }
    for (struct ibox* b = n->ibox; b; b = b->naechstes) { b->x += dx; b->y += dy; }
    for (struct dom_node* c = lay_kind_erstes(n); c; c = lay_kind_naechstes(c)) lay_verschieben(c, dx, dy);
}

/* ─── Bloecke und Floats: Hilfsfunktionen ─── */

int lay_bfc_band(struct bfc* b, int y, int h, int cx, int cw, int* l, int* r) {
    int L = cx, R = cx + cw, nxt = -1;
    if (h < 1) h = 1;
    for (int i = 0; i < b->n; i++) {
        const struct fl* f = &b->f[i];
        if (f->y1 <= y || f->y0 >= y + h) continue;
        if (f->seite == FLT_LEFT) L = imax(L, f->x1); else R = imin(R, f->x0);
        if (nxt < 0 || f->y1 < nxt) nxt = f->y1;
    }
    *l = L; *r = R;
    return nxt;
}

int lay_float_unten(struct bfc* b, int clear) {
    int r = -BIG;
    for (int i = 0; i < b->n; i++) if ((b->f[i].seite & clear) && b->f[i].y1 > r) r = b->f[i].y1;
    return r;
}

void lay_float_ein(struct bfc* b, int x0, int x1, int y0, int y1, int seite) {
    if (b->n >= b->cap) {
        int nc = b->cap ? b->cap * 2 : 8;
        struct fl* nf = (struct fl*)kmalloc(sizeof(struct fl) * (size_t)nc);
        if (!nf) return;
        if (b->f) { memcpy(nf, b->f, sizeof(struct fl) * (size_t)b->n); kfree(b->f); }
        b->f = nf; b->cap = nc;
    }
    struct fl* f = &b->f[b->n++];
    f->x0 = x0; f->x1 = x1; f->y0 = y0; f->y1 = y1; f->seite = (uint8_t)seite;
    if (y1 > b->unten) b->unten = y1;
    if (y0 > b->min_y) b->min_y = y0;
}

static void bfc_frei(struct bfc* b) { if (b->f) kfree(b->f); b->f = 0; b->n = b->cap = 0; }

void lay_flush_ausstehend(struct bctx* B) {
    B->y += B->mpos - B->mneg;
    B->mpos = B->mneg = 0;
}

/* ─── bctx-Vorrat (je Verschachtelungstiefe einer, damit nichts auf dem Stapel liegt) ─── */

static struct bctx* g_pool[TIEFE_MAX + 4];

struct bctx* lay_bctx_neu(void) {
    int d = lay_tiefe;
    if (d > TIEFE_MAX + 3) d = TIEFE_MAX + 3;
    struct bctx* B = g_pool[d];
    if (!B) {
        B = (struct bctx*)kmalloc(sizeof *B);
        if (!B) return 0;
        memset(B, 0, sizeof *B);
        g_pool[d] = B;
    }
    struct litem* it = B->it; int cap = B->capit;
    struct dom_node** sp = B->spaeter; int csp = B->capspaeter;
    memset(B, 0, sizeof *B);
    B->it = it; B->capit = cap; B->spaeter = sp; B->capspaeter = csp;
    B->bl_erste = B->bl_letzte = -1;
    B->cbh = -1;
    B->brk_n = -1;
    return B;
}

void lay_bctx_frei(void) { }

/* ─── Ersetzte Elemente ─── */

static int attr_zahl(struct dom_node* n, const char* name) {
    const char* v = dom_attribut_holen(n, name);
    if (!v) return 0;
    int x = 0, ok = 0;
    while (*v == ' ') v++;
    while (*v >= '0' && *v <= '9' && x < 100000) { x = x * 10 + (*v - '0'); v++; ok = 1; }
    if (*v == '%') return 0;
    return ok ? x : 0;
}

int lay_ist_ersatz(const struct dom_node* n) { return (n->lflags & LF_ERSATZ) != 0; }

static int ist_ersatz_tag(struct dom_node* n) {
    const char* t = n->tag;
    if (!strcmp(t, "img") || !strcmp(t, "video") || !strcmp(t, "canvas") || (!strcmp(t, "iframe") && !(n->sflag & SF_HOST)) || !strcmp(t, "embed") ||
        !strcmp(t, "object") || !strcmp(t, "svg") || !strcmp(t, "audio") || !strcmp(t, "math"))
        return 1;
    if (!strcmp(t, "button")) return 0;
    if ((t[0] == 'i' || t[0] == 't' || t[0] == 's') && form_ist_steuerelement(n)) return 1;
    return 0;
}

void lay_ersatz_groesse(struct dom_node* n, int cbw, int cbh, int* pw, int* ph) {
    const struct style* st = &n->stil;
    int nw = 0, nh = 0;
    const char* t = n->tag;
    if (!strcmp(t, "img")) {
        if (n->bild) { nw = n->bild->w; nh = n->bild->h; }
        else if (n->bild_status == 2) { nw = nh = 16; }
    } else if (!strcmp(t, "video") || !strcmp(t, "iframe") || !strcmp(t, "embed") || !strcmp(t, "object")) {
        nw = 300; nh = 150;
    } else if (!strcmp(t, "audio")) {
        nw = 300; nh = 54;
    } else if (!strcmp(t, "canvas")) {
        nw = attr_zahl(n, "width"); nh = attr_zahl(n, "height");
        if (!nw) nw = 300;
        if (!nh) nh = 150;
    } else if (!strcmp(t, "svg") || !strcmp(t, "math")) {
        nw = attr_zahl(n, "width"); nh = attr_zahl(n, "height");
        const char* vb = dom_attribut_holen(n, "viewBox");
        if (vb && (!nw || !nh)) {
            int v[4] = { 0, 0, 0, 0 }, k = 0;
            const char* p = vb;
            while (*p && k < 4) {
                while (*p == ' ' || *p == ',') p++;
                int neg = 0; if (*p == '-') { neg = 1; p++; }
                int x = 0, ok = 0;
                while (*p >= '0' && *p <= '9') { x = x * 10 + (*p - '0'); p++; ok = 1; }
                if (*p == '.') { p++; while (*p >= '0' && *p <= '9') p++; }
                if (!ok && *p && *p != ' ' && *p != ',') break;
                v[k++] = neg ? -x : x;
            }
            if (k == 4 && v[2] > 0 && v[3] > 0) {
                if (nw && !nh) nh = (int)((long)nw * v[3] / v[2]);
                else if (nh && !nw) nw = (int)((long)nh * v[2] / v[3]);
                else if (!nw && !nh) { nw = v[2]; nh = v[3]; }
            }
        }
        if (!nw && !nh) { nw = 300; nh = 150; }
        else if (!nw) nw = 300; else if (!nh) nh = 150;
    } else {
        form_groesse(n, cbw > 0 ? cbw / LU : 400, &nw, &nh);   /* Steuerelemente: aus der (schon gezoomten) Schrift */
        nw *= LU; nh *= LU;
        goto natuerlich_fertig;
    }
    nw = CSS_Z(nw); nh = CSS_Z(nh);   /* Seitenzoom: natuerliche Groesse in CSS-Pixeln */
    nw *= LU; nh *= LU;     /* natuerliche Groesse: Pixel -> Einheiten */
natuerlich_fertig:;
    struct boxm m; lay_boxm(st, cbw, &m);
    int rw = nw, rh = nh;
    int ratio_gesetzt = 0;
    if (st->aspect_w > 0 && st->aspect_h > 0) { rw = st->aspect_w; rh = st->aspect_h; ratio_gesetzt = 1; }
    int w = -1, h = -1;
    if (lay_definit(&st->width, cbw)) { w = lay_len(&st->width, cbw); if (st->box_sizing == BX_BORDER) w = imax(0, w - (m.pl + m.pr + m.bl + m.br)); }
    if (lay_definit(&st->height, cbh)) { h = lay_len(&st->height, cbh); if (st->box_sizing == BX_BORDER) h = imax(0, h - (m.pt + m.pb + m.bt + m.bb)); }
    int wauto = w < 0, hauto = h < 0;
    if (wauto && hauto) {
        if (ratio_gesetzt && nw == 0 && cbw > 0) { w = imax(0, cbw - (m.ml + m.mr + m.pl + m.pr + m.bl + m.br)); h = rw > 0 ? (int)((long)w * rh / rw) : 0; }
        else { w = nw; h = nh; if (ratio_gesetzt && rw > 0) h = (int)((long)w * rh / rw); }
    } else if (wauto) { w = rh > 0 ? (int)(((long)h * rw + rh / 2) / rh) : nw; }
    else if (hauto) { h = rw > 0 ? (int)(((long)w * rh + rw / 2) / rw) : nh; }
    int hx = m.pl + m.pr + m.bl + m.br, vx = m.pt + m.pb + m.bt + m.bb;
    int maxw = BIG, minw = 0, maxh = BIG, minh = 0;
    if (st->max_w.k != LEN_NONE && lay_definit(&st->max_w, cbw)) { maxw = lay_len(&st->max_w, cbw); if (st->box_sizing == BX_BORDER) maxw = imax(0, maxw - hx); }
    if (lay_definit(&st->min_w, cbw)) { minw = lay_len(&st->min_w, cbw); if (st->box_sizing == BX_BORDER) minw = imax(0, minw - hx); }
    if (st->max_h.k != LEN_NONE && lay_definit(&st->max_h, cbh)) { maxh = lay_len(&st->max_h, cbh); if (st->box_sizing == BX_BORDER) maxh = imax(0, maxh - vx); }
    if (lay_definit(&st->min_h, cbh)) { minh = lay_len(&st->min_h, cbh); if (st->box_sizing == BX_BORDER) minh = imax(0, minh - vx); }
    if (w > maxw) { w = maxw; if (hauto && rw > 0) h = (int)((long)w * rh / rw); }
    if (w < minw) { w = minw; if (hauto && rw > 0) h = (int)((long)w * rh / rw); }
    if (h > maxh) { h = maxh; if (wauto && rh > 0) w = (int)((long)h * rw / rh); }
    if (h < minh) { h = minh; if (wauto && rh > 0) w = (int)((long)h * rw / rh); }
    *pw = imax(w, 0); *ph = imax(h, 0);
}

/* ─── Mindest- und Hoechstbreiten ─── */

static void intr_rein(struct dom_node* n, int* mn, int* mx);
static int senk_blockgroesse(struct dom_node* n, int cbh);
static void stil_drehen(struct style* st, int wm);

/* Rahmenbox-Breiten von n unter Beruecksichtigung von width/min-width/max-width (ohne Seitenabstaende) */
void lay_intrinsic(struct dom_node* n, int* minbb, int* maxbb) {
    const struct style* st = &n->stil;
    intr_rein(n, minbb, maxbb);
    struct boxm m; lay_boxm(st, 0, &m);
    int ex = m.pl + m.pr + m.bl + m.br;
    if (lay_ist_ersatz(n)) {
        if (st->width.pct || st->max_w.pct) *minbb = ex;
        if (st->width.pct && st->width.k == LEN_PX) { /* Prozentbreite: natuerliche Groesse, Mindestbreite 0 */ }
    }
    if (st->width.k == LEN_PX && st->width.pct == 0) {
        int w = lay_wert_zu_bb(st, &m, lu_len_px(&st->width), 1);
        *minbb = *maxbb = w;
    }
    if (st->max_w.k == LEN_PX && st->max_w.pct == 0) {
        int w = lay_wert_zu_bb(st, &m, lu_len_px(&st->max_w), 1);
        if (*minbb > w) *minbb = w;
        if (*maxbb > w) *maxbb = w;
    }
    if (st->min_w.k == LEN_PX && st->min_w.pct == 0) {
        int w = lay_wert_zu_bb(st, &m, lu_len_px(&st->min_w), 1);
        if (*minbb < w) *minbb = w;
        if (*maxbb < w) *maxbb = w;
    }
}

int lay_fit_breite(struct dom_node* n, int avail_bb) {
    int a, b;
    lay_intrinsic(n, &a, &b);
    return imin(imax(a, avail_bb), b);
}

static void intr_rein(struct dom_node* n, int* mn, int* mx) {
    if (n->minc >= 0) { *mn = n->minc; *mx = n->maxc; return; }
    const struct style* st = &n->stil;
    struct boxm m; lay_boxm(st, 0, &m);
    int ex = m.pl + m.pr + m.bl + m.br;
    int cmin = 0, cmax = 0;
    if (lay_tiefe > TIEFE_MAX) { n->minc = n->maxc = ex; *mn = *mx = ex; return; }
    lay_tiefe++;
    if (lay_ist_ersatz(n)) {
        int w, h;
        lay_ersatz_groesse(n, -1, -1, &w, &h);
        cmin = cmax = w;
    } else if (n->senk) {
        cmin = cmax = senk_blockgroesse(n, -1);
    } else {
        switch (st->display) {
        case STYLE_DISPLAY_TABLE: case STYLE_DISPLAY_INLINE_TABLE: table_intrinsic(n, &cmin, &cmax); break;
        case STYLE_DISPLAY_FLEX: case STYLE_DISPLAY_INLINE_FLEX: flex_intrinsic(n, &cmin, &cmax); break;
        case STYLE_DISPLAY_GRID: case STYLE_DISPLAY_INLINE_GRID: grid_intrinsic(n, &cmin, &cmax); break;
        default: inl_intrinsic(n, &cmin, &cmax); break;
        }
    }
    lay_tiefe--;
    n->minc = cmin + ex; n->maxc = cmax + ex;
    *mn = n->minc; *mx = n->maxc;
}

/* ─── Breite und Hoehe bestimmen ─── */

/* Breite aus einer Laengenangabe (Rahmenbox) oder -1 */
static int breite_angabe(struct dom_node* n, const struct style* st, const struct boxm* m, const struct len* l, int cbw, int avail_bb) {
    switch (l->k) {
    case LEN_PX: case LEN_MIN: case LEN_MAX:
        if (!lay_definit(l, cbw)) return -1;
        return lay_wert_zu_bb(st, m, lay_len(l, cbw), 1);
    case LEN_MINC: { int a, b; intr_rein(n, &a, &b); return a; }
    case LEN_MAXC: { int a, b; intr_rein(n, &a, &b); return b; }
    case LEN_FIT: { int a, b; intr_rein(n, &a, &b); return imin(imax(a, avail_bb), b); }
    }
    return -1;
}

static int tabellenartig(const struct style* st) {
    return st->display == STYLE_DISPLAY_TABLE || st->display == STYLE_DISPLAY_INLINE_TABLE;
}

/* Rahmenbreite einer Box. fit: automatische Breite = shrink-to-fit, sonst fuellen. */
static int breite_bestimmen(struct dom_node* n, const struct boxm* m, int cbw, int cbh, int avail_bb, int fit) {
    const struct style* st = &n->stil;
    int hx = m->pl + m->pr + m->bl + m->br;
    int bw;
    if (lay_ist_ersatz(n)) {
        int w, h;
        lay_ersatz_groesse(n, cbw, cbh, &w, &h);
        return w + hx;
    }
    bw = breite_angabe(n, st, m, &st->width, cbw, avail_bb);
    if (bw < 0 && n->senk && !(n->eltern && n->eltern->typ == DOM_DOKUMENT)) bw = senk_blockgroesse(n, cbh) + hx;     /* senkrechter Fluss: Breite = Blockgroesse des Inhalts */
    if (bw < 0) {
        if (fit || tabellenartig(st)) {
            int a, b;
            intr_rein(n, &a, &b);
            bw = imin(imax(a, avail_bb), b);
        } else bw = avail_bb;
    }
    if (st->max_w.k != LEN_NONE) { int mx = breite_angabe(n, st, m, &st->max_w, cbw, avail_bb); if (mx >= 0 && bw > mx) bw = mx; }
    int mn = breite_angabe(n, st, m, &st->min_w, cbw, avail_bb);
    if (mn >= 0 && bw < mn) bw = mn;
    return imax(bw, hx);
}

/* Rahmenhoehe, wenn sie sich aus Angaben ergibt, sonst -1 */
static int hoehe_bestimmen(struct dom_node* n, const struct boxm* m, int bw, int cbw, int cbh) {
    const struct style* st = &n->stil;
    int vx = m->pt + m->pb + m->bt + m->bb;
    if (lay_ist_ersatz(n)) {
        int w, h;
        lay_ersatz_groesse(n, cbw, cbh, &w, &h);
        return h + vx;
    }
    if (lay_definit(&st->height, cbh)) return lay_wert_zu_bb(st, m, lay_len(&st->height, cbh), 0);
    if (st->aspect_w > 0 && st->aspect_h > 0) {
        int cw = bw - (m->pl + m->pr + m->bl + m->br);
        return (int)((long)cw * st->aspect_h / st->aspect_w) + vx;
    }
    return -1;
}

/* ─── Absolut positionierte Elemente ─── */

static struct dom_node** g_abs; static int g_nabs, g_capabs;

void lay_abs_vormerken(struct dom_node* n, int sx, int sy) {
    n->x = sx; n->y = sy; n->w = 0; n->h = 0;
    if (g_nabs >= g_capabs) {
        int nc = g_capabs ? g_capabs * 2 : 64;
        struct dom_node** na = (struct dom_node**)kmalloc(sizeof(void*) * (size_t)nc);
        if (!na) return;
        if (g_abs) { memcpy(na, g_abs, sizeof(void*) * (size_t)g_nabs); kfree(g_abs); }
        g_abs = na; g_capabs = nc;
    }
    g_abs[g_nabs++] = n;
}

void lay_relativ(struct dom_node* n, int cbw, int cbh) {
    const struct style* st = &n->stil;
    if (st->position != POS_RELATIVE) return;
    int dx = 0, dy = 0;
    if (lay_definit(&st->inset[3], cbw)) dx = lay_len(&st->inset[3], cbw);
    else if (lay_definit(&st->inset[1], cbw)) dx = -lay_len(&st->inset[1], cbw);
    if (lay_definit(&st->inset[0], cbh)) dy = lay_len(&st->inset[0], cbh);
    else if (lay_definit(&st->inset[2], cbh)) dy = -lay_len(&st->inset[2], cbh);
    n->sx = n->x; n->sy = n->y;
    lay_verschieben(n, dx, dy);
}

static void abs_ausfuehren(struct dom_node* n, int cbx, int cby, int cbw, int cbh) {
    const struct style* st = &n->stil;
    struct boxm m; lay_boxm(st, cbw, &m);
    int sx = n->x, sy = n->y;
    int hl = lay_definit(&st->inset[3], cbw), hr = lay_definit(&st->inset[1], cbw);
    int ht = lay_definit(&st->inset[0], cbh), hb = lay_definit(&st->inset[2], cbh);
    int l = hl ? lay_len(&st->inset[3], cbw) : 0, r = hr ? lay_len(&st->inset[1], cbw) : 0;
    int t = ht ? lay_len(&st->inset[0], cbh) : 0, b = hb ? lay_len(&st->inset[2], cbh) : 0;
    int hx = m.pl + m.pr + m.bl + m.br, vx = m.pt + m.pb + m.bt + m.bb;
    int ersatz = lay_ist_ersatz(n);
    int bw, bh = -1;
    int w_spec = ersatz ? 0 : breite_angabe(n, st, &m, &st->width, cbw, cbw);
    if (ersatz) bw = breite_bestimmen(n, &m, cbw, cbh, cbw, 1);
    else if (w_spec >= 0) bw = w_spec;
    else if (hl && hr) bw = imax(hx, cbw - l - r - m.ml - m.mr);
    else {
        int av = cbw - (hl ? l : 0) - (hr ? r : 0) - m.ml - m.mr;
        bw = lay_fit_breite(n, imax(av, 0));
    }
    if (!ersatz) {
        if (st->max_w.k != LEN_NONE) { int mx = breite_angabe(n, st, &m, &st->max_w, cbw, cbw); if (mx >= 0 && bw > mx) bw = mx; }
        int mn = breite_angabe(n, st, &m, &st->min_w, cbw, cbw);
        if (mn >= 0 && bw < mn) bw = mn;
        bw = imax(bw, hx);
    }
    bh = hoehe_bestimmen(n, &m, bw, cbw, cbh);
    if (bh < 0 && ht && hb) bh = imax(vx, cbh - t - b - m.mt - m.mb);
    int ml = m.ml, mr = m.mr;
    if (hl && hr && (w_spec >= 0 || ersatz)) {
        int fr = cbw - l - r - bw - ml - mr;
        if (m.auto_l && m.auto_r) { ml = fr > 0 ? fr / 2 : 0; mr = fr - ml; }
        else if (m.auto_l) ml += fr;
        else if (m.auto_r) mr += fr;
    }
    int bp, bn;
    lay_box_inhalt(n, &m, 0, 0, bw, bh, cbh, 0, 0, &bp, &bn);
    int x, y;
    if (hl) x = cbx + l + ml; else if (hr) x = cbx + cbw - r - mr - bw; else x = sx + ml;
    if (ht) y = cby + t + m.mt; else if (hb) y = cby + cbh - b - m.mb - n->h; else y = sy + m.mt;
    lay_verschieben(n, x - n->x, y - n->y);
}

static void abs_abarbeiten(int mark, int cbx, int cby, int cbw, int cbh, int wurzel) {
    int end = g_nabs, keep = mark;
    for (int i = mark; i < end; i++) {
        struct dom_node* n = g_abs[i];
        if (n->stil.position == POS_FIXED) {
            if (!wurzel) { g_abs[keep++] = n; continue; }
            abs_ausfuehren(n, 0, 0, lay_vw * LU, lay_vh * LU);
        } else abs_ausfuehren(n, cbx, cby, cbw, cbh);
    }
    g_nabs = keep;
}

/* Ergebnisse eines frueheren Layouts im Teilbaum verwerfen (Textfragmente, ibox, Rechtecke der Inline-Elemente) */
static void frag_frei(struct dom_node* n);
static void ibox_leeren(struct dom_node* n);
static void unterbaum_reset(struct dom_node* n) {
    for (struct dom_node* c = lay_kind_erstes(n); c; c = lay_kind_naechstes(c)) {
        if (c->typ == DOM_TEXT) { frag_frei(c); continue; }
        if (c->typ != DOM_ELEMENT) continue;
        ibox_leeren(c);
        if (c->lflags & LF_FLIESSEND) { c->lflags &= (uint8_t)~LF_FLIESSEND; c->x = c->y = c->w = c->h = 0; }
        c->gelegt = 0;
        unterbaum_reset(c);
    }
}

/* ─── Block-Layout ─── */

int lay_ist_bfc_wurzel(const struct dom_node* n) {
    const struct style* st = &n->stil;
    if (n->eltern && n->eltern->typ == DOM_DOKUMENT) return 1;
    if (st->floating || st->position == POS_ABSOLUTE || st->position == POS_FIXED) return 1;
    switch (st->display) {
    case STYLE_DISPLAY_INLINE_BLOCK: case STYLE_DISPLAY_FLEX: case STYLE_DISPLAY_INLINE_FLEX: case STYLE_DISPLAY_GRID:
    case STYLE_DISPLAY_INLINE_GRID: case STYLE_DISPLAY_TABLE: case STYLE_DISPLAY_INLINE_TABLE: case STYLE_DISPLAY_TABLE_CELL:
        return 1;
    default: break;
    }
    if (n->lflags & (LF_BESCHNITT | LF_ERSATZ)) return 1;
    if (n->senk || n->pseudo == 3) return 1;
    if (st->collapse & 2) return 1;
    if (st->col_count || st->col_width.k != LEN_AUTO) { int a, b, c2; if (spalten_param(st, 100000 * LU, &a, &b, &c2) || st->col_count > 1) return 1; }
    return 0;
}

static int fluss_block(const struct style* st) {
    return st->display == STYLE_DISPLAY_BLOCK || st->display == STYLE_DISPLAY_LIST_ITEM ||
           st->display == STYLE_DISPLAY_TABLE_ROW || st->display == STYLE_DISPLAY_TABLE_ROWGROUP;
}

/* Lassen die Seitenabstaende von n und seinem ersten Kind zusammenfallen? */
static int kette_durchlaessig(struct dom_node* n, int cbw) {
    const struct style* st = &n->stil;
    if (!fluss_block(st) || lay_ist_bfc_wurzel(n)) return 0;
    if (st->border_w[0] != 0) return 0;
    if (lay_len(&st->padding[0], cbw < 0 ? 0 : cbw) != 0) return 0;
    return 1;
}

int lay_kind(struct dom_node* c);
#define kind_von lay_kind
int lay_kind(struct dom_node* c) {
    if (c->typ == DOM_TEXT) {
        if (c->eltern && c->eltern->typ == DOM_ELEMENT && !strcmp(c->eltern->tag, "details") && !dom_attribut_holen(c->eltern, "open")) return K_NICHTS;
        return c->text && c->text[0] ? K_TEXT : K_NICHTS;
    }
    if (c->typ != DOM_ELEMENT) return K_NICHTS;
    const struct style* st = &c->stil;
    if (st->display == STYLE_DISPLAY_NONE) return K_NICHTS;
    if (st->position == POS_ABSOLUTE || st->position == POS_FIXED) return K_ABS;
    if (st->floating) return K_FLOAT;
    if (st->display == STYLE_DISPLAY_CONTENTS) return K_INHALT;
    if (c->lflags & LF_BR) return K_BR;
    switch (st->display) {
    case STYLE_DISPLAY_INLINE: return lay_ist_ersatz(c) ? K_ATOM : K_INLINE;
    case STYLE_DISPLAY_INLINE_BLOCK: case STYLE_DISPLAY_INLINE_FLEX: case STYLE_DISPLAY_INLINE_GRID: case STYLE_DISPLAY_INLINE_TABLE:
        return K_ATOM;
    default: return K_BLOCK;
    }
}

/* Erstes Kind im Fluss, dessen oberer Abstand mit dem des Elternteils zusammenfaellt */
static struct dom_node* erstes_flusskind(struct dom_node* n) {
    for (struct dom_node* c = lay_kind_erstes(n); c; c = lay_kind_naechstes(c)) {
        if (c->typ == DOM_TEXT) {
            const char* t = c->text;
            if (!t) continue;
            for (; *t; t++) if (*t != ' ' && *t != '\n' && *t != '\t' && *t != '\r' && *t != '\f') return 0;
            continue;
        }
        int k = kind_von(c);
        if (k == K_NICHTS || k == K_FLOAT || k == K_ABS) continue;
        if (k == K_BLOCK) return c->stil.clear ? 0 : c;
        return 0;
    }
    return 0;
}

static void top_kette(struct dom_node* n, int cbw, int* mp, int* mn) {
    for (int guard = 0; guard < 64; guard++) {
        if (!kette_durchlaessig(n, cbw)) return;
        struct dom_node* f = erstes_flusskind(n);
        if (!f) return;
        struct boxm mf; lay_boxm(&f->stil, cbw, &mf);
        if (f->stil.margin[0].k == LEN_AUTO) mf.mt = 0;
        *mp = imax(*mp, imax(mf.mt, 0)); *mn = imax(*mn, imax(-mf.mt, 0));
        n = f;
    }
}

/* ─── <foreignObject> in einem Inline-<svg> ───
 * Der HTML-Inhalt wird als eigenstaendige Box gelegt (lay_box_frei) und an die Stelle des Rechtecks gesetzt. Die viewBox-Abbildung wirkt auf Lage und Groesse
 * des Rechtecks (Verschiebung + gleichmaessiger Massstab), nicht auf den Inhalt (CSS-Pixel, nicht skaliert); Transformationen der umgebenden <g> werden nicht beruecksichtigt. */
static long fo_tausendstel(const char* v, long vor) {
    if (!v) return vor;
    while (*v == ' ') v++;
    int neg = 0; if (*v == '-') { neg = 1; v++; } else if (*v == '+') v++;
    if (!((*v >= '0' && *v <= '9') || *v == '.')) return vor;
    long ip = 0, fr = 0, sc = 1;
    while (*v >= '0' && *v <= '9') { if (ip < 100000) ip = ip * 10 + (*v - '0'); v++; }
    if (*v == '.') { v++; while (*v >= '0' && *v <= '9') { if (sc < 1000) { fr = fr * 10 + (*v - '0'); sc *= 10; } v++; } }
    long r = ip * 1000 + fr * 1000 / sc; return neg ? -r : r;
}
#define FO_MAX 64
static void fo_suchen(struct dom_node* p, struct dom_node** out, int* n, int tiefe) {
    for (struct dom_node* c = p->erstes_kind; c; c = c->naechstes_geschwister) {
        if (c->typ != DOM_ELEMENT) continue;
        if (!strcmp(c->tag, "foreignobject")) { if (*n < FO_MAX) out[(*n)++] = c; continue; }
        if (tiefe < 8 && c->erstes_kind) fo_suchen(c, out, n, tiefe + 1);
    }
}
int lay_svg_fremdobjekte(struct dom_node* sv, struct dom_node** out, int max) {
    struct dom_node* f[FO_MAX]; int n = 0; fo_suchen(sv, f, &n, 0);
    if (n > max) n = max;
    for (int i = 0; i < n; i++) out[i] = f[i];
    return n;
}
/* transform-Attribut (nur translate/scale/matrix ohne Drehung): p' = k*p + t, Zehntel-Promille-frei: k in Tausendstel, t in Tausendstel Nutzereinheiten */
struct fo_aff { long long kx, ky, tx, ty; };
static void fo_aff_anwenden(struct fo_aff* M, const char* t) {   /* M = T(M): T ist das Attribut t (von rechts nach links auf den Punkt), M der Innenteil */
    long long Tkx = 1000, Tky = 1000, Ttx = 0, Tty = 0;
    for (const char* p = t; p && *p; ) {
        while (*p == ' ' || *p == ',' || *p == '\t' || *p == '\n') p++;
        char nm[12]; int ni = 0; while (*p && *p != '(' && *p != ' ' && ni < 11) nm[ni++] = *p++; nm[ni] = 0;
        while (*p == ' ') p++; if (*p != '(') break; p++;
        long v[6]; int k = 0;
        while (k < 6) { while (*p == ' ' || *p == ',' || *p == '\t' || *p == '\n') p++; if (!*p || *p == ')') break; v[k++] = fo_tausendstel(p, 0); while (*p && *p != ' ' && *p != ',' && *p != ')' && *p != '\t' && *p != '\n') p++; }
        while (*p && *p != ')') p++; if (*p == ')') p++;
        long long fkx = 1000, fky = 1000, ftx = 0, fty = 0;
        if (!strcmp(nm, "translate") && k >= 1) { ftx = v[0]; fty = k > 1 ? v[1] : 0; }
        else if (!strcmp(nm, "scale") && k >= 1) { fkx = v[0]; fky = k > 1 ? v[1] : v[0]; }
        else if (!strcmp(nm, "matrix") && k == 6) { fkx = v[0]; fky = v[3]; ftx = v[4]; fty = v[5]; }
        /* T = T o F: p -> T(F(p)) */
        Ttx += Tkx * ftx / 1000; Tty += Tky * fty / 1000; Tkx = Tkx * fkx / 1000; Tky = Tky * fky / 1000;
    }
    M->tx = Tkx * M->tx / 1000 + Ttx; M->ty = Tky * M->ty / 1000 + Tty; M->kx = Tkx * M->kx / 1000; M->ky = Tky * M->ky / 1000;
}
static void svg_fremdobjekte(struct dom_node* sv, int cx, int cy, int cw, int ch) {
    struct dom_node* fo[FO_MAX]; int nf = 0; fo_suchen(sv, fo, &nf, 0);
    if (!nf || cw <= 0 || ch <= 0) return;
    long vbx = 0, vby = 0, vbw = 0, vbh = 0; int hat_vb = 0;
    const char* vb = dom_attribut_holen(sv, "viewBox");
    if (vb) {
        long v[4]; int k = 0; const char* p = vb;
        while (k < 4) { while (*p == ' ' || *p == ',' || *p == '\t' || *p == '\n') p++; if (!*p) break; v[k++] = fo_tausendstel(p, 0); while (*p && *p != ' ' && *p != ',' && *p != '\t' && *p != '\n') p++; }
        if (k == 4 && v[2] > 0 && v[3] > 0) { vbx = v[0]; vby = v[1]; vbw = v[2]; vbh = v[3]; hat_vb = 1; }
    }
    long long s1000 = 1000 * LU, tx = 0, ty = 0;   /* ohne viewBox: 1 Nutzereinheit = 1 px */      /* Massstab (tausendstel) und Verschiebung (tausendstel Pixel) */
    if (hat_vb) {
        long long sx = (long long)cw * 1000000 / vbw, sy = (long long)ch * 1000000 / vbh;
        s1000 = sx < sy ? sx : sy;
        tx = ((long long)cw * 1000 - vbw * s1000 / 1000) / 2 - vbx * s1000 / 1000;
        ty = ((long long)ch * 1000 - vbh * s1000 / 1000) / 2 - vby * s1000 / 1000;
    }
    for (int i = 0; i < nf; i++) {
        struct dom_node* f = fo[i];
        long x = fo_tausendstel(dom_attribut_holen(f, "x"), 0), y = fo_tausendstel(dom_attribut_holen(f, "y"), 0);
        long w = fo_tausendstel(dom_attribut_holen(f, "width"), 0), h = fo_tausendstel(dom_attribut_holen(f, "height"), 0);
        if (w <= 0 || h <= 0) continue;
        /* umgebende <g transform>, eigenes transform: nur Verschiebung und Skalierung (Drehung/Scherung entfallen) */
        struct fo_aff M = { 1000, 1000, 0, 0 };
        for (struct dom_node* q = f; q && q != sv; q = q->eltern) { const char* tr = dom_attribut_holen(q, "transform"); if (tr) fo_aff_anwenden(&M, tr); }
        long long X = M.kx * x / 1000 + M.tx, Y = M.ky * y / 1000 + M.ty; long long W = M.kx * w / 1000, H = M.ky * h / 1000;
        if (W < 0) { X += W; W = -W; } if (H < 0) { Y += H; H = -H; }
        int wpx = (int)(W * s1000 / 1000000), hpx = (int)(H * s1000 / 1000000);
        int px = cx + (int)((tx + X * s1000 / 1000) / 1000), py = cy + (int)((ty + Y * s1000 / 1000) / 1000);
        if (wpx < 1 || hpx < 1) continue;
        f->stil.display = STYLE_DISPLAY_BLOCK; f->stil.position = POS_STATIC; f->stil.floating = FLT_NONE;
        lay_box_frei(f, wpx, hpx, wpx, wpx, hpx);
        lay_verschieben(f, px - f->x, py - f->y);
    }
}

/* ─── writing-mode: senkrechter Fluss ───
 * Ein Element mit senkrechtem writing-mode in waagerechter Umgebung (Wurzel des senkrechten Flusses) behaelt seine eigene Box (physisch);
 * sein Inhalt liegt in einem anonymen Innenblock (n->senk), der waagerecht mit vertauschten Achsen gesetzt wird (Breite = physische
 * Inhaltshoehe, Hoehe = physische Inhaltsbreite) und beim Zeichnen gedreht wird (transform, siehe stil_baum/einrasten):
 * vertical-rl/sideways-rl um 90 Grad im Uhrzeigersinn, sideways-lr gegen den Uhrzeigersinn, vertical-lr wie rl mit gespiegelter
 * Zeilenfolge. Kasten-Eigenschaften der Nachfahren werden beim Stilpass logisch umgestellt (stil_drehen). */
static int senk_inline(struct dom_node* n, int chf, int cbh) {
    if (chf >= 0) return chf;
    const struct style* st = &n->stil;
    struct boxm m; lay_boxm(st, lay_vw * LU, &m);
    int av = (cbh >= 0 ? cbh : (n->stil.wm ? lay_vh : lay_vw) * LU) - (m.mt + m.mb + m.pt + m.pb + m.bt + m.bb);   /* verfuegbare Inlinegroesse: Hoehe des Anfangsblocks (wie Chromium) */
    if (lay_definit(&st->height, -1)) av = lay_bb_zu_inhalt(st, &m, lay_wert_zu_bb(st, &m, lay_len(&st->height, -1), 0), 0);
    if (st->max_h.k != LEN_NONE && lay_definit(&st->max_h, -1)) av = imin(av, lay_len(&st->max_h, -1));
    if (av < 0) av = 0;
    int a, b; intr_rein(n->senk, &a, &b);
    return imin(imax(a, av), b);
}
static void senk_spiegeln(struct dom_node* p, int s2, int tiefe) {    /* y -> s2 - y - h (s2 = oben + unten) */
    if (tiefe > 400) return;
    for (struct dom_node* c = lay_kind_erstes(p); c; c = lay_kind_naechstes(c)) {
        if (c->typ == DOM_TEXT) {
            const struct style* st = dom_stil(c); int fh = LTA(st) + LTD(st);
            for (struct text_fragment* f = c->fragmente; f; f = f->naechstes) f->y = s2 - f->y - fh;
            continue;
        }
        if (c->typ != DOM_ELEMENT || c->stil.display == STYLE_DISPLAY_NONE) continue;
        if (c->senk) {      /* eingebetteter Fluss mit eigener Drehung: als Ganzes verschieben, nicht spiegeln */
            int ny = s2 - c->y - c->h; lay_verschieben(c, 0, ny - c->y); continue;
        }
        c->y = s2 - c->y - c->h; c->sy = s2 - c->sy - c->h;
        for (struct ibox* b = c->ibox; b; b = b->naechstes) b->y = s2 - b->y - b->h;
        for (int i = 0; i < c->br_n && c->br; i++) c->br[i].y = s2 - c->br[i].y - c->br[i].h;
        senk_spiegeln(c, s2, tiefe + 1);
    }
}
static int senk_layout(struct dom_node* n, int cx, int cy, int cw, int chf, int cbh) {
    struct dom_node* s = n->senk;
    int L = senk_inline(n, chf, cbh);
    lay_box_frei(s, L, cw, L, L, cw);
    if (s->stil.wm == WM_VLR) senk_spiegeln(s, 2 * s->y + s->h, 0);
    lay_verschieben(s, cx - s->x, cy - s->y);
    return L;
}
/* Blockgroesse des Inhalts (= physische Breite) bei automatischer Breite */
static int senk_blockgroesse(struct dom_node* n, int cbh) {
    struct dom_node* s = n->senk;
    int L = senk_inline(n, -1, cbh);
    lay_box_frei(s, L, -1, L, L, -1);
    return s->h;
}

/* Inhalt einer Box mit festem Rahmenbereich anlegen. Rueckgabe: 1, wenn die Box leer ist und ihre Seitenabstaende
 * durch sie hindurch zusammenfallen. */
int lay_box_inhalt(struct dom_node* n, const struct boxm* m, int x, int y, int bw, int bh, int cbh,
                   struct bfc* shared, int skip_top, int* bpos, int* bneg) {
    const struct style* st = &n->stil;
    *bpos = *bneg = 0;
    netdev_poll_zwischendurch();   /* grosse Seiten: Layout dauert in der Hauptschleife bis ueber 1 s; Karten zwischendurch leeren (alle 10 ms) */
    n->x = x; n->y = y; n->w = bw;
    n->cox = m->bl + m->pl; n->coy = m->bt + m->pt;
    int hx = m->bl + m->br + m->pl + m->pr, vx = m->bt + m->bb + m->pt + m->pb;
    int cw = imax(0, bw - hx);
    n->cw = cw;
    int cx = x + n->cox, cy = y + n->coy;
    int chf = bh >= 0 ? imax(0, bh - vx) : -1;
    int minh = hoehe_inhalt(st, m, &st->min_h, cbh);
    if (minh < 0) minh = 0;
    int maxh = BIG;
    if (st->max_h.k != LEN_NONE) { int v = hoehe_inhalt(st, m, &st->max_h, cbh); if (v >= 0) maxh = v; }
    if (chf >= 0 && !lay_ist_ersatz(n)) chf = imin(imax(chf, minh), maxh);

    if (n->gelegt) { unterbaum_reset(n); inl_neu_beginnen(); }
    n->gelegt = 1;
    int mark = g_nabs;
    int ch = 0, bl = -1, bl2 = -1, leer = 0, through = 0;
    if (lay_tiefe > TIEFE_MAX || lay_ist_ersatz(n)) {
        ch = chf >= 0 ? chf : 0;
        if (lay_tiefe <= TIEFE_MAX && !strcmp(n->tag, "svg")) svg_fremdobjekte(n, cx, cy, cw, ch);
    } else {
        lay_tiefe++;
        int d = st->display;
        if (n->senk) {
            ch = senk_layout(n, cx, cy, cw, chf, cbh);
        } else if (d == STYLE_DISPLAY_TABLE || d == STYLE_DISPLAY_INLINE_TABLE) {
            ch = table_layout(n, cx, cy, cw, chf, &bl); bl2 = bl;
        } else if (d == STYLE_DISPLAY_FLEX || d == STYLE_DISPLAY_INLINE_FLEX) {
            g_flex_minc = minh; g_flex_maxc = maxh; ch = flex_layout(n, cx, cy, cw, chf, &bl); bl2 = bl;
        } else if (d == STYLE_DISPLAY_GRID || d == STYLE_DISPLAY_INLINE_GRID) {
            ch = grid_layout(n, cx, cy, cw, chf, &bl); bl2 = bl;
        } else {
            struct bctx* C = lay_bctx_neu();
            if (C) {
                struct bfc own; memset(&own, 0, sizeof own);
                own.unten = cy; own.min_y = cy;
                int mc_n = 0, mc_w = 0, mc_g = 0;
                int mc = spalten_param(st, cw, &mc_n, &mc_w, &mc_g);
                if (mc) shared = 0;
                C->bfc = shared ? shared : &own;
                C->box = n; C->st = st;
                C->cx = cx; C->cw = mc ? mc_w : cw; C->y = cy; C->mc_voll = mc ? cw : 0;
                C->cbh = mc ? -1 : chf;
                C->skip_top = skip_top;
                C->indent_offen = 1;
                lay_children(C, n);
                inl_flush(C);
                if (!shared) {
                    C->y += C->mpos - C->mneg; C->mpos = C->mneg = 0;
                    if (own.unten > C->y) C->y = own.unten;
                } else {
                    through = chf < 0 && m->bb == 0 && m->pb == 0 && minh == 0;
                    if (through) { *bpos = C->mpos; *bneg = C->mneg; }
                    else C->y += C->mpos - C->mneg;
                }
                ch = imax(0, C->y - cy);
                if (mc) ch = spalten_verteilen(n, cx, cy, mc_n, mc_w, mc_g, ch, chf);
                if (st->line_clamp) ch = zeilen_klemmen(n, cy, ch, st->line_clamp, cx + cw);
                bl = C->bl_erste; bl2 = C->bl_letzte;
                leer = !C->hat_inhalt;
                if (!shared) bfc_frei(&own);
            }
        }
        lay_tiefe--;
    }
    int hc = chf >= 0 ? chf : imin(imax(ch, minh), maxh);
    n->ch = hc; n->h = hc + vx;
    /* <button>: der Inhalt steht in der Hoehe zentriert (wie Chromium), wenn height/min-height groesser als der Inhalt ist */
    if (hc > ch + LU && n->typ == DOM_ELEMENT && n->pseudo == 0 && !strcmp(n->tag, "button") && !lay_ist_ersatz(n) && lay_tiefe <= TIEFE_MAX &&
        st->display != STYLE_DISPLAY_TABLE && st->display != STYLE_DISPLAY_INLINE_TABLE && st->display != STYLE_DISPLAY_FLEX && st->display != STYLE_DISPLAY_INLINE_FLEX &&
        st->display != STYLE_DISPLAY_GRID && st->display != STYLE_DISPLAY_INLINE_GRID) {
        int dy = (hc - ch) / 2;
        for (struct text_fragment* f = n->fragmente; f; f = f->naechstes) f->y += dy;
        for (struct ibox* b = n->ibox; b; b = b->naechstes) b->y += dy;
        for (struct dom_node* c = lay_kind_erstes(n); c; c = lay_kind_naechstes(c)) lay_verschieben(c, 0, dy);
        if (bl >= 0) bl += dy;
        if (bl2 >= 0) bl2 += dy;
    }
    n->bl = bl >= 0 ? bl - y : -1; n->bl2 = bl2 >= 0 ? bl2 - y : -1;
    if (st->position != POS_STATIC && g_nabs > mark)
        abs_abarbeiten(mark, x + m->bl, y + m->bt, bw - m->bl - m->br, n->h - m->bt - m->bb, n->pseudo == 3);   /* senkrechter Innenblock: auch fixe Elemente (gedrehter Rahmen) */
    return leer && through && hc == 0 && vx == 0 && chf < 0;
}

/* Eigenstaendige Box (Atom, Float, Flex-/Gitter-Element) bei (0,0). avail_bb: verfuegbare Rahmenbreite
 * (fuer shrink-to-fit); bw_forced/bh_forced (Rahmenmasse) >= 0 erzwingen die Groesse. */
void lay_box_frei(struct dom_node* n, int cbw, int cbh, int avail_bb, int bw_forced, int bh_forced) {
    struct boxm m; lay_boxm(&n->stil, cbw, &m);
    int bw = bw_forced >= 0 ? bw_forced : breite_bestimmen(n, &m, cbw, cbh, avail_bb, 1);
    int bh = bh_forced >= 0 ? bh_forced : hoehe_bestimmen(n, &m, bw, cbw, cbh);
    int bp, bn;
    lay_box_inhalt(n, &m, 0, 0, bw, bh, cbh, 0, 0, &bp, &bn);
}

static void block_kind(struct bctx* B, struct dom_node* n) {
    const struct style* st = &n->stil;
    struct boxm m; lay_boxm(st, B->cw, &m);
    int ersatz = lay_ist_ersatz(n);
    int bfcroot = lay_ist_bfc_wurzel(n);
    int mp = 0, mn = 0;
    int skip = B->skip_top && !st->clear;
    if (!skip) {
        mp = imax(m.mt, 0); mn = imax(-m.mt, 0);
        top_kette(n, B->cw, &mp, &mn);
    }
    int pos = imax(B->mpos, mp), neg = imax(B->mneg, mn);
    int y = B->y + pos - neg;
    if (st->clear) {
        int fb = lay_float_unten(B->bfc, st->clear);
        if (fb > y) y = fb;
    }
    /* Breite: neben Floats suchen (nur Boxen, die keine Floats umfliessen koennen) */
    int ax = B->cx, aw = B->cw;
    int w_spec = (ersatz || st->width.k != LEN_AUTO) ? breite_bestimmen(n, &m, B->cw, B->cbh, B->cw - m.ml - m.mr, 0) : -1;
    if (bfcroot && B->bfc->n) {
        for (int i = 0; i < 100; i++) {
            int l, r;
            int nxt = lay_bfc_band(B->bfc, y, 1, B->cx, B->cw, &l, &r);
            if (nxt < 0) break;
            if (w_spec >= 0 && w_spec + m.ml + m.mr > r - l) { y = nxt; continue; }
            if (w_spec < 0 && r - l - m.ml - m.mr < 20 * LU && i < 99) { y = nxt; continue; }
            ax = l; aw = r - l;
            break;
        }
    }
    int avail = aw - m.ml - m.mr;
    int bw = w_spec >= 0 ? w_spec : breite_bestimmen(n, &m, B->cw, B->cbh, avail, 0);
    int ml = m.ml, mr = m.mr;
    int fr = aw - bw - ml - mr;
    if (m.auto_l && m.auto_r) { ml = fr > 0 ? fr / 2 : 0; }
    else if (m.auto_l) { ml = fr > 0 ? m.ml + fr : m.ml; }
    (void)mr;
    int x = ax + ml;
    int bh = hoehe_bestimmen(n, &m, bw, B->cw, B->cbh);
    int bp = 0, bn = 0;
    int leer = lay_box_inhalt(n, &m, x, y, bw, bh, B->cbh, bfcroot ? 0 : B->bfc, kette_durchlaessig(n, B->cw), &bp, &bn);
    if (B->bl_erste < 0 && n->bl >= 0) B->bl_erste = n->y + n->bl;
    if (n->bl2 >= 0) B->bl_letzte = n->y + n->bl2;
    int mb = m.mb;
    if (leer) {
        /* leerer Block: oberer und unterer Abstand fallen zusammen, die Box selbst nimmt keinen Platz ein */
        int ypos = imax(pos, imax(mb, 0)), yneg = imax(neg, imax(-mb, 0));
        /* Lage wie CSS 2.1 8.3.1 / Chromium: Oberkante dort, wo sie mit einem unteren Rahmen laege (nach den vorangehenden Abstaenden) */
        B->mpos = imax(ypos, bp); B->mneg = imax(yneg, bn);
    } else {
        int through = !bfcroot && bh < 0 && m.bb == 0 && m.pb == 0 && fluss_block(st) && !ersatz;
        if (through) { B->mpos = imax(bp, imax(mb, 0)); B->mneg = imax(bn, imax(-mb, 0)); }
        else { B->mpos = imax(mb, 0); B->mneg = imax(-mb, 0); }
        B->y = n->y + n->h;
        B->hat_inhalt = 1;
    }
    B->skip_top = 0;
    lay_relativ(n, B->cw, B->cbh);
}

void lay_children(struct bctx* B, struct dom_node* parent) {
    for (struct dom_node* c = lay_kind_erstes(parent); c; c = lay_kind_naechstes(c)) {
        bg_hoeflich();
        switch (kind_von(c)) {
        case K_TEXT: inl_text(B, c); break;
        case K_INLINE:
            inl_element_oeffnen(B, c);
            if (lay_tiefe < TIEFE_MAX) { lay_tiefe++; lay_children(B, c); lay_tiefe--; }
            inl_element_schliessen(B, c);
            break;
        case K_INHALT:
            if (lay_tiefe < TIEFE_MAX) { lay_tiefe++; lay_children(B, c); lay_tiefe--; }
            break;
        case K_ATOM: inl_atom(B, c); break;
        case K_BR: inl_br(B, c); break;
        case K_FLOAT: inl_float(B, c); break;
        case K_ABS: { int sx, sy; inl_statische_position(B, &sx, &sy); lay_abs_vormerken(c, sx, sy); break; }
        case K_BLOCK:
            inl_flush(B);
            if (B->mc_voll && c->stil.col_span_all) { int sw = B->cw; B->cw = B->mc_voll; block_kind(B, c); B->cw = sw; }
            else block_kind(B, c);
            break;
        default: break;
        }
    }
}


/* ─── Kinder von Flex-/Gitter-Containern ─── */

void lay_intr_inhalt(struct dom_node* n, int* mn, int* mx) { intr_rein(n, mn, mx); }

static struct dom_node* anon_neu(struct dom_node* c) {
    struct dom_node* a = (struct dom_node*)kmalloc(sizeof *a);
    if (!a) return 0;
    memset(a, 0, sizeof *a);
    a->typ = DOM_ELEMENT; a->eltern = c;
    css_stil_grundwerte(&a->stil);
    css_stil_erben(&a->stil, &c->stil);
    a->stil.display = STYLE_DISPLAY_BLOCK;
    a->bl = a->bl2 = -1; a->minc = a->maxc = -1;
    return a;
}

static int sammeln_rek(struct dom_node* p, struct dom_node* c, struct kitem** arr, int* n, int* cap, int sx, int sy, int reg, int tiefe) {
    for (struct dom_node* ch = lay_kind_erstes(p); ch; ch = lay_kind_naechstes(ch)) {
        struct dom_node* item = 0; struct dom_node* text = 0;
        if (ch->typ == DOM_TEXT) {
            const char* t = ch->text; int nb = 0;
            if (t) for (; *t; t++) if (*t != ' ' && *t != '\n' && *t != '\t' && *t != '\r' && *t != '\f') { nb = 1; break; }
            if (!nb) continue;
            item = anon_neu(c); text = ch;
            if (!item) continue;
        } else {
            int k = lay_kind(ch);
            if (k == K_NICHTS || k == K_BR) continue;
            if (k == K_ABS) { if (reg) lay_abs_vormerken(ch, sx, sy); continue; }
            if (k == K_INHALT) { if (tiefe < 50) sammeln_rek(ch, c, arr, n, cap, sx, sy, reg, tiefe + 1); continue; }
            item = ch;
        }
        if (*n >= *cap) {
            int nc = *cap ? *cap * 2 : 16;
            struct kitem* na = (struct kitem*)kmalloc(sizeof(struct kitem) * (size_t)nc);
            if (!na) return 0;
            if (*arr) { memcpy(na, *arr, sizeof(struct kitem) * (size_t)*n); kfree(*arr); }
            *arr = na; *cap = nc;
        }
        struct kitem* k = &(*arr)[(*n)++];
        k->n = item; k->text = text; k->snext = 0; k->order = item->stil.order; k->idx = *n - 1;
        if (*n > 3000) return 0;
    }
    return 1;
}

int lay_kinder_sammeln(struct dom_node* c, int sx, int sy, int reg, struct kitem** out) {
    struct kitem* arr = 0; int n = 0, cap = 0;
    sammeln_rek(c, c, &arr, &n, &cap, sx, sy, reg, 0);
    /* stabil nach order sortieren */
    for (int i = 1; i < n; i++) {
        struct kitem t = arr[i]; int j = i - 1;
        while (j >= 0 && arr[j].order > t.order) { arr[j + 1] = arr[j]; j--; }
        arr[j + 1] = t;
    }
    *out = arr;
    return n;
}

void lay_kitem_an(struct kitem* k) {
    if (!k->text) return;
    k->snext = k->text->naechstes_geschwister;
    k->text->naechstes_geschwister = 0;
    k->text->eltern = k->n;
    k->n->erstes_kind = k->n->letztes_kind = k->text;
}

void lay_kitem_ab(struct kitem* k) {
    if (!k->text) return;
    k->text->eltern = k->n->eltern;
    k->text->naechstes_geschwister = k->snext;
}

void lay_kinder_frei(struct kitem* k, int n) {
    if (!k) return;
    for (int i = 0; i < n; i++) if (k[i].text && k[i].n) kfree(k[i].n);
    kfree(k);
}

int lay_ausrichtung(const struct style* c, const struct style* it) {
    int a = it->align_self != AL_AUTO ? it->align_self : c->align_items;
    if (a == AL_NORMAL || a == AL_AUTO) a = AL_STRETCH;
    return a;
}

/* line-clamp / -webkit-line-clamp: nach N Zeilen endet der Block; die N-te Zeile bekommt "...", spaetere Textstuecke werden nicht gezeichnet */
struct lk_zust { int n, max, unten, cut; struct text_fragment* letzte_f; int fertig; };
static void lk_lauf(struct dom_node* p, struct lk_zust* z, int tiefe) {
    if (tiefe > 100) return;
    for (struct dom_node* c = lay_flat_erstes(p); c; c = lay_flat_naechstes(c)) {
        if (c->typ == DOM_TEXT) {
            const struct style* st = dom_stil(c);
            int L = lay_zh(st), A = LTA(st), D = LTD(st);
            int unten_rel = L - (L - (A + D)) / 2;     /* Unterkante der Zeilenbox relativ zur Schriftoberkante */
            for (struct text_fragment* f = c->fragmente; f; f = f->naechstes) {
                if (z->fertig) { f->len = 0; f->w = 0; continue; }
                if (z->n == 0 || f->y >= z->unten) {
                    if (z->n == z->max) { z->fertig = 1; if (z->letzte_f) z->letzte_f->ell_rand = z->cut; f->len = 0; f->w = 0; continue; }
                    z->n++; z->unten = f->y + unten_rel;
                }
                if (f->y + unten_rel > z->unten) z->unten = f->y + unten_rel;
                z->letzte_f = f;
            }
        } else if (c->typ == DOM_ELEMENT && c->stil.display != STYLE_DISPLAY_NONE && !(c->stil.position == POS_ABSOLUTE || c->stil.position == POS_FIXED)) {
            lk_lauf(c, z, tiefe + 1);
        }
    }
}
static int zeilen_klemmen(struct dom_node* n, int cy, int ch, int max, int rechts) {
    struct lk_zust z; memset(&z, 0, sizeof z); z.max = max; z.cut = rechts;
    lk_lauf(n, &z, 0);
    if (!z.fertig) return ch;
    int h = z.unten - cy;
    return h < ch ? (h > 0 ? h : 0) : ch;
}

/* ─── Shadow DOM: Komposition (flacher Baum, Slots, Stylesheets der Schattenwurzeln) ─── */
static void sk_reset(struct dom_node* n, int t) {
    n->sflag &= (uint8_t)~(SF_FLAT | SF_SLOTA); n->ffirst = n->fnext = n->fparent = 0;
    if (t > 600 || (n->typ != DOM_ELEMENT && n->typ != DOM_DOKUMENT)) return;
    for (struct dom_node* c = n->erstes_kind; c; c = c->naechstes_geschwister) sk_reset(c, t + 1);
    if ((n->sflag & SF_HOST) && n->shadow) sk_reset(n->shadow, t + 1);
}
static int hat_shadow_irgendwo(struct dom_node* n, int t) {
    if (t > 600) return 0;
    if (n->sflag & SF_HOST) return 1;
    if (n->typ != DOM_ELEMENT && n->typ != DOM_DOKUMENT) return 0;
    for (struct dom_node* c = n->erstes_kind; c; c = c->naechstes_geschwister) if (hat_shadow_irgendwo(c, t + 1)) return 1;
    return 0;
}
#define SK_SLOTS 64
struct sk_slot { struct dom_node* s; const char* name; };
static const char* slot_name(struct dom_node* s) { const char* v = dom_attribut_holen(s, "name"); return v ? v : ""; }
static void sk_slots_suchen(struct dom_node* n, struct sk_slot* L, int* cnt, int t) {
    if (t > 600 || *cnt >= SK_SLOTS) return;
    for (struct dom_node* c = n->erstes_kind; c; c = c->naechstes_geschwister) {
        if (c->typ != DOM_ELEMENT) continue;
        if (!strcmp(c->tag, "slot")) { L[*cnt].s = c; L[*cnt].name = slot_name(c); (*cnt)++; if (*cnt >= SK_SLOTS) return; }
        sk_slots_suchen(c, L, cnt, t + 1);      /* Ersatzinhalt und verschachtelte Elemente; Schattenwurzeln anderer Hosts werden nicht betreten */
    }
}
static void sk_text_sammeln(struct dom_node* n, char** buf, size_t* len, size_t* cap, int t) {
    if (t > 200) return;
    for (struct dom_node* c = n->erstes_kind; c; c = c->naechstes_geschwister) {
        if (c->typ != DOM_ELEMENT) continue;
        if (!strcmp(c->tag, "style")) {
            for (struct dom_node* x = c->erstes_kind; x; x = x->naechstes_geschwister) if (x->typ == DOM_TEXT && x->text) {
                size_t l = strlen(x->text);
                if (*len + l + 2 > *cap) { size_t nc = (*cap ? *cap * 2 : 1024); while (nc < *len + l + 2) nc *= 2; char* nb = (char*)kmalloc(nc); if (!nb) return; if (*buf) { memcpy(nb, *buf, *len); kfree(*buf); } *buf = nb; *cap = nc; }
                memcpy(*buf + *len, x->text, l); *len += l; (*buf)[(*len)++] = '\n';
            }
        } else sk_text_sammeln(c, buf, len, cap, t + 1);
    }
}
static void sk_stylesheet(struct dom_node* r) {
    char* buf = 0; size_t len = 0, cap = 0;
    sk_text_sammeln(r, &buf, &len, &cap, 0);
    if (r->sadopt) { size_t l = strlen(r->sadopt); if (len + l + 2 > cap) { char* nb = (char*)kmalloc(len + l + 2); if (nb) { if (buf) { memcpy(nb, buf, len); kfree(buf); } buf = nb; cap = len + l + 2; } } if (buf && len + l + 2 <= cap) { memcpy(buf + len, r->sadopt, l); len += l; buf[len++] = '\n'; } }
    uint32_t h = 2166136261u; for (size_t i = 0; i < len; i++) { h ^= (unsigned char)buf[i]; h *= 16777619u; }
    h ^= (uint32_t)len;
    if (buf) buf[len] = 0;
    if (h != r->shash || (!r->ssheet && len)) { css_schatten_sheet(r, len ? buf : 0); r->shash = h; }
    if (buf) kfree(buf);
}
static void sk_komp(struct dom_node* n, int t);
static void sk_host(struct dom_node* h, int t) {
    struct dom_node* r = h->shadow; if (!r) return;
    sk_stylesheet(r);
    struct sk_slot L[SK_SLOTS]; int cnt = 0;
    sk_slots_suchen(r, L, &cnt, 0);
    for (int i = 0; i < cnt; i++) {
        int erster = 1; for (int j = 0; j < i; j++) if (!strcmp(L[j].name, L[i].name)) { erster = 0; break; }
        if (!erster) continue;
        struct dom_node* first = 0; struct dom_node* last = 0;
        for (struct dom_node* c = h->erstes_kind; c; c = c->naechstes_geschwister) {
            int passt = 0;
            if (c->typ == DOM_ELEMENT) { const char* sa = dom_attribut_holen(c, "slot"); passt = !strcmp(sa ? sa : "", L[i].name); }
            else if (c->typ == DOM_TEXT) passt = L[i].name[0] == 0;
            if (!passt) continue;
            c->sflag |= SF_FLAT; c->fparent = L[i].s; c->fnext = 0;
            if (last) last->fnext = c; else first = c;
            last = c;
        }
        if (first) { L[i].s->sflag |= SF_SLOTA; L[i].s->ffirst = first; }
    }
    for (struct dom_node* c = r->erstes_kind; c; c = c->naechstes_geschwister) { c->sflag |= SF_FLAT; c->fparent = h; c->fnext = c->naechstes_geschwister; sk_komp(c, t + 1); }
}
static void sk_komp(struct dom_node* n, int t) {
    if (t > 600 || (n->typ != DOM_ELEMENT && n->typ != DOM_DOKUMENT)) return;
    if (n->sflag & SF_HOST) { sk_host(n, t); return; }
    if (n->sflag & SF_SLOTA) { for (struct dom_node* c = n->ffirst; c; c = c->fnext) sk_komp(c, t + 1); return; }
    for (struct dom_node* c = n->erstes_kind; c; c = c->naechstes_geschwister) sk_komp(c, t + 1);
}
void lay_komposition(struct dom_node* w) {
    static int war_aktiv;
    int aktiv = hat_shadow_irgendwo(w, 0);
    if (!aktiv && !war_aktiv) return;
    sk_reset(w, 0);
    if (aktiv) sk_komp(w, 0);
    war_aktiv = aktiv;
}

/* ─── Stilpass ─── */

static void frag_frei(struct dom_node* n) {
    struct text_fragment* f = n->fragmente;
    while (f) { struct text_fragment* nx = f->naechstes; kfree(f); f = nx; }
    n->fragmente = 0;
}

static void ibox_leeren(struct dom_node* n) {
    struct ibox* b = n->ibox;
    while (b) { struct ibox* nx = b->naechstes; kfree(b); b = nx; }
    n->ibox = 0;
}

/* content-Text (CSS-Maskierungen \XXXX) nach Latin-1 */
/* ─── Erzeugter Inhalt (content), Zaehler (counter-reset/-increment/-set) und Anfuehrungszeichen ───
 * Zaehler gelten wie in CSS: eine Instanz, die ein Element anlegt, sieht das Element, seine Nachfahren und seine folgenden
 * Geschwister (samt Nachfahren). Verwaltet als Stapel waehrend des Stildurchlaufs (stil_baum, Dokumentreihenfolge). */
#define ZAEHLER_MAX 64
struct zaehler { char name[24]; int wert; struct dom_node* bereich; };
static struct zaehler g_zl[ZAEHLER_MAX];
static int g_zn, g_quote_tiefe;

static int zl_name(const char* s, const char* e, char* out) {
    int n = 0; while (s < e && (*s == ' ' || *s == '\t' || *s == '\n')) s++;
    while (s < e && n < 23 && *s != ' ' && *s != ',' && *s != ')' && *s != '\t' && *s != '\n') out[n++] = *s++;
    out[n] = 0; return n;
}
static struct zaehler* zl_suchen(const char* name) {
    for (int i = g_zn - 1; i >= 0; i--) if (!strcmp(g_zl[i].name, name)) return &g_zl[i];
    return 0;
}
static struct zaehler* zl_neu(const char* name, int wert, struct dom_node* bereich) {
    if (g_zn >= ZAEHLER_MAX) return 0;
    struct zaehler* z = &g_zl[g_zn++];
    int i = 0; for (; name[i] && i < 23; i++) z->name[i] = name[i]; z->name[i] = 0;
    z->wert = wert; z->bereich = bereich; return z;
}
/* "name [zahl] name [zahl] ..." -> fn(name, zahl oder vorgabe) */
static void zl_liste(const char* s, int vorgabe, int art, struct dom_node* n) {
    if (!s) return;
    const char* e = s + strlen(s);
    while (s < e) {
        while (s < e && (*s == ' ' || *s == '\t' || *s == '\n')) s++;
        if (s >= e) break;
        char name[24]; const char* a = s; while (s < e && *s != ' ' && *s != '\t' && *s != '\n') s++;
        int nl = (int)(s - a); if (nl > 23) nl = 23; memcpy(name, a, (size_t)nl); name[nl] = 0;
        while (s < e && (*s == ' ' || *s == '\t' || *s == '\n')) s++;
        int wert = vorgabe;
        if (s < e && ((*s >= '0' && *s <= '9') || *s == '-' || *s == '+')) {
            int neg = *s == '-'; if (*s == '-' || *s == '+') s++;
            wert = 0; while (s < e && *s >= '0' && *s <= '9') wert = wert * 10 + (*s++ - '0');
            if (neg) wert = -wert;
        }
        if (!strcmp(name, "none")) continue;
        if (art == 0) zl_neu(name, wert, n->eltern);                                   /* reset */
        else {
            struct zaehler* z = zl_suchen(name);
            if (!z) z = zl_neu(name, 0, n->eltern);
            if (z) { if (art == 1) z->wert += wert; else z->wert = wert; }          /* increment / set */
        }
    }
}
/* vor den Kindern eines Elements */
static void zaehler_element(struct dom_node* n) {
    const struct style* st = &n->stil;
    if (st->counter_reset) zl_liste(st->counter_reset, 0, 0, n);
    if (st->display == STYLE_DISPLAY_LIST_ITEM && !n->pseudo) {   /* eingebauter Zaehler list-item */
        struct zaehler* z = zl_suchen("list-item"); if (!z) z = zl_neu("list-item", 0, n->eltern); if (z) z->wert++;
    }
    if (st->counter_inc) zl_liste(st->counter_inc, 1, 1, n);
    if (st->counter_set) zl_liste(st->counter_set, 0, 2, n);
}
/* nach den Kindern: Instanzen, die die Kinder angelegt haben, enden */
static void zaehler_bereich_ende(struct dom_node* n) { while (g_zn > 0 && g_zl[g_zn - 1].bereich == n) g_zn--; }

static int zl_format(char* o, int max, int v, const char* stil, int sl) {
    char t[40]; int k = 0;
    #define IST(w) (sl == (int)sizeof(w) - 1 && !memcmp(stil, w, sizeof(w) - 1))
    if (sl && (IST("lower-alpha") || IST("lower-latin") || IST("upper-alpha") || IST("upper-latin")) && v > 0) {
        char b[16]; int bn = 0; int x = v; while (x > 0 && bn < 15) { x--; b[bn++] = (char)((stil[0] == 'u' ? 'A' : 'a') + x % 26); x /= 26; }
        while (bn) t[k++] = b[--bn];
    } else if (sl && (IST("lower-roman") || IST("upper-roman")) && v > 0 && v < 4000) {
        static const int W[] = { 1000, 900, 500, 400, 100, 90, 50, 40, 10, 9, 5, 4, 1 };
        static const char* const R[] = { "m", "cm", "d", "cd", "c", "xc", "l", "xl", "x", "ix", "v", "iv", "i" };
        int x = v; for (int i = 0; i < 13; i++) while (x >= W[i]) { for (const char* r = R[i]; *r; r++) t[k++] = stil[0] == 'u' ? (char)(*r - 32) : *r; x -= W[i]; }
    } else if (sl && (IST("disc") || IST("circle") || IST("square"))) {
        k += utf8_schreiben(IST("square") ? 0x25AA : IST("circle") ? 0x25E6 : 0x2022, t + k);   /* wie Chromium: ▪ ◦ • */
    } else if (sl && IST("none")) {
    } else {
        int x = v < 0 ? -v : v; char b[16]; int bn = 0;
        do { b[bn++] = (char)('0' + x % 10); x /= 10; } while (x && bn < 15);
        if (sl && IST("decimal-leading-zero") && v >= 0 && v < 10) b[bn++] = '0';
        if (v < 0) t[k++] = '-';
        while (bn) t[k++] = b[--bn];
    }
    #undef IST
    int i = 0; for (; i < k && i < max; i++) o[i] = t[i];
    return i;
}

/* Zeichenkette '...' / "..." mit CSS-Escapes ab s (zeigt auf das Anfuehrungszeichen) nach o; Rueckgabe: Ende */
static const char* inh_zitat(const char* s, const char* e, char* o, int* k, int max) {
    char q = *s++;
    while (s < e && *s != q) {
        unsigned char c = (unsigned char)*s;
        if (c != '\\') { if (*k < max) o[(*k)++] = (char)c; s++; continue; }
        s++; if (s >= e) break;
        int hex = 0; unsigned long cp = 0;
        while (s < e && hex < 6) {
            unsigned char h = (unsigned char)*s;
            int v = h >= '0' && h <= '9' ? h - '0' : h >= 'a' && h <= 'f' ? h - 'a' + 10 : h >= 'A' && h <= 'F' ? h - 'A' + 10 : -1;
            if (v < 0) break;
            cp = cp * 16 + (unsigned long)v; hex++; s++;
        }
        if (hex) {
            if (s < e && *s == ' ') s++;
            if (cp == 0xA) { if (*k < max) o[(*k)++] = '\n'; }
            else if (*k + 4 <= max) *k += utf8_schreiben((uint32_t)cp, o + *k);
        } else if (*s == '\n') s++;
        else { if (*k < max) o[(*k)++] = *s; s++; }
    }
    return s < e ? s + 1 : e;
}

/* Wert von content fuer ein ::before/::after von host auswerten (kmalloc; 0 = leer) */
static char* content_text_fuer(const char* s, struct dom_node* host, const struct style* ps) {
    if (!s) return 0;
    const char* e = s + strlen(s);
    int max = 2048; char* o = (char*)kmalloc((size_t)max + 1); if (!o) return 0;
    int k = 0;
    while (s < e) {
        char c = *s;
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == ',') { s++; continue; }
        if (c == '/') break;                                   /* "/ Alternativtext" */
        if (c == '"' || c == '\'') { s = inh_zitat(s, e, o, &k, max); continue; }
        const char* a = s; while (s < e && *s != '(' && *s != ' ' && *s != '\t' && *s != '\n' && *s != '"' && *s != '\'') s++;
        int wl = (int)(s - a);
        #define WORT(w) (wl == (int)sizeof(w) - 1 && !memcmp(a, w, sizeof(w) - 1))
        if (s < e && *s == '(') {
            const char* ia = s + 1; int t = 1; s++;
            while (s < e && t) { if (*s == '(') t++; else if (*s == ')') t--; else if (*s == '"' || *s == '\'') { char q = *s++; while (s < e && *s != q) s++; } s++; }
            const char* ie = s - 1; if (ie < ia) ie = ia;
            if (WORT("attr")) {
                char nm[48]; int n = zl_name(ia, ie, nm); (void)n;
                for (int i = 0; nm[i]; i++) if (nm[i] >= 'A' && nm[i] <= 'Z') nm[i] = (char)(nm[i] + 32);
                const char* v = host ? dom_attribut_holen(host, nm) : 0;
                if (v) for (; *v && k < max; v++) o[k++] = *v;
            } else if (WORT("counter") || WORT("counters")) {
                char nm[24]; zl_name(ia, ie, nm);
                const char* p = ia; while (p < ie && *p != ',') p++;
                char sep[32]; int sepn = 0; const char* stil = ""; int sl = 0;
                if (WORT("counters") && p < ie) {          /* counters(name, "sep" [, stil]) */
                    p++; while (p < ie && (*p == ' ' || *p == '\t')) p++;
                    if (p < ie && (*p == '"' || *p == '\'')) p = inh_zitat(p, ie, sep, &sepn, 31);
                    while (p < ie && *p != ',') p++;
                }
                if (p < ie && *p == ',') { p++; while (p < ie && (*p == ' ' || *p == '\t')) p++; stil = p; while (p < ie && *p != ' ' && *p != ',' && *p != ')') p++; sl = (int)(p - stil); }
                if (sl == 0 && ps) { static const char* const LS[] = { "disc", "circle", "square", "decimal", "lower-alpha", "upper-alpha", "lower-roman", "upper-roman", "none", "decimal-leading-zero" }; (void)LS; }
                if (WORT("counters")) {
                    int erst = 1;
                    for (int i = 0; i < g_zn; i++) if (!strcmp(g_zl[i].name, nm)) {
                        if (!erst) for (int j = 0; j < sepn && k < max; j++) o[k++] = sep[j];
                        k += zl_format(o + k, max - k, g_zl[i].wert, stil, sl); erst = 0;
                    }
                    if (erst) k += zl_format(o + k, max - k, 0, stil, sl);
                } else {
                    struct zaehler* z = zl_suchen(nm);
                    k += zl_format(o + k, max - k, z ? z->wert : 0, stil, sl);
                }
            }
            /* url(), image-set(), linear-gradient() usw.: kein Text */
            continue;
        }
        if (WORT("open-quote") || WORT("close-quote")) {
            int auf = a[0] == 'o';
            if (!auf && g_quote_tiefe > 0) g_quote_tiefe--;
            int ebene = g_quote_tiefe;
            if (auf) g_quote_tiefe++;
            const char* qs = ps ? ps->quotes : 0;
            if (qs && !qs[0]) continue;                       /* quotes: none */
            if (!qs) { if (k < max) o[k++] = (ebene & 1) ? '\'' : '"'; continue; }
            /* quotes: "a" "b" "c" "d": Paar je Ebene, tiefer -> letztes Paar */
            const char* p = qs; const char* qe = qs + strlen(qs); int idx = 0, ziel = 0;
            int paare = 0; for (const char* x = qs; x < qe; x++) if (*x == '"' || *x == '\'') { char qq = *x++; while (x < qe && *x != qq) { if (*x == '\\') x++; x++; } paare++; }
            paare /= 2; if (paare <= 0) continue;
            if (ebene >= paare) ebene = paare - 1;
            ziel = ebene * 2 + (auf ? 0 : 1);
            while (p < qe) {
                while (p < qe && *p != '"' && *p != '\'') p++;
                if (p >= qe) break;
                if (idx == ziel) { p = inh_zitat(p, qe, o, &k, max); break; }
                char qq = *p++; while (p < qe && *p != qq) { if (*p == '\\') p++; p++; } p++; idx++;
            }
            continue;
        }
        if (WORT("no-open-quote")) { g_quote_tiefe++; continue; }
        if (WORT("no-close-quote")) { if (g_quote_tiefe > 0) g_quote_tiefe--; continue; }
        #undef WORT
        if (wl == 0) s++;
    }
    o[k] = 0;
    return o;
}

static void flags_setzen(struct dom_node* n) {
    const struct style* st = &n->stil;
    uint8_t f = 0;
    if (n->typ == DOM_ELEMENT) {
        if (n->pseudo == 0 && ist_ersatz_tag(n)) f |= LF_ERSATZ;
        if (!strcmp(n->tag, "br")) f |= LF_BR;
        if (st->overflow_x != OVF_VISIBLE || st->overflow_y != OVF_VISIBLE) f |= LF_BESCHNITT;
        if (st->position == POS_FIXED) f |= LF_FIXED;
        if (st->position != POS_STATIC || st->opacity < 255 || st->transform || st->filter || st->clip_path || st->blend || st->tr_translate || st->tr_rotate || st->tr_scale || st->isolate) f |= LF_STAPEL;
        if (!st->visibility) f |= LF_VERSTECKT;
        /* overflow von html/body gilt fuer das Fenster, nicht fuer die Box */
        if ((f & LF_BESCHNITT) && n->eltern) {
            if (n->eltern->typ == DOM_DOKUMENT) f &= (uint8_t)~LF_BESCHNITT;
            else if (!strcmp(n->tag, "body") && n->eltern->typ == DOM_ELEMENT && !(n->eltern->lflags & LF_BESCHNITT) &&
                     n->eltern->stil.overflow_x == OVF_VISIBLE && n->eltern->stil.overflow_y == OVF_VISIBLE)
                f &= (uint8_t)~LF_BESCHNITT;
        }
    }
    n->lflags = f;
    n->scr_flags = 0;
    if ((f & LF_BESCHNITT) && n->typ == DOM_ELEMENT && !(f & LF_ERSATZ)) {
        if (st->overflow_y == OVF_SCROLL || st->overflow_y == OVF_AUTO) n->scr_flags |= 1;
        if (st->overflow_x == OVF_SCROLL || st->overflow_x == OVF_AUTO) n->scr_flags |= 2;
    }
}

static void layout_felder_zuruecksetzen(struct dom_node* n) {
    n->x = n->y = n->w = n->h = 0;
    n->bl = n->bl2 = -1;
    n->cw = n->ch = 0; n->cox = n->coy = 0;
    n->minc = n->maxc = -1;
    n->sx = n->sy = 0; n->sp_n = 0; n->sp_w = n->sp_g = 0;
    n->gelegt = 0;
    if (n->br) { kfree(n->br); n->br = 0; }
    n->br_n = 0;
    n->scr_flags &= (uint8_t)~4;
}

static void pseudo_frei(struct dom_node** slot) {
    if (*slot) { (*slot)->eltern = 0; html_baum_freigeben(*slot); *slot = 0; }
}

static void pseudo_erzeugen(struct dom_node* n, int welche) {
    struct dom_node** slot = welche == 1 ? &n->before : &n->after;
    pseudo_frei(slot);
    if (n->typ != DOM_ELEMENT || n->stil.display == STYLE_DISPLAY_NONE || n->pseudo) return;
    if (ist_ersatz_tag(n)) return;
    struct dom_node* p = (struct dom_node*)kmalloc(sizeof *p);
    if (!p) return;
    memset(p, 0, sizeof *p);
    if (!css_stil_berechnen(n, &n->stil, &p->stil, welche) || p->stil.display == STYLE_DISPLAY_NONE) { kfree(p); return; }
    p->stil.wm_innen = 0;
    if (n->stil.wm_innen) { stil_drehen(&p->stil, n->stil.wm_innen); p->stil.wm_innen = n->stil.wm_innen; }
    p->typ = DOM_ELEMENT;
    strcpy(p->tag, welche == 1 ? "::before" : "::after");
    p->eltern = n; p->pseudo = (uint8_t)welche;
    layout_felder_zuruecksetzen(p);
    if (p->stil.display == STYLE_DISPLAY_INLINE && (p->stil.floating || p->stil.position == POS_ABSOLUTE || p->stil.position == POS_FIXED)) { /* wird blockifiziert */ }
    flags_setzen(p);
    zaehler_element(p);   /* counter-increment des Pseudoelements gilt schon fuer seinen eigenen Inhalt */
    char* txt = content_text_fuer(p->stil.content, n, &p->stil);
    if (txt && txt[0]) {
        struct dom_node* t = (struct dom_node*)kmalloc(DOM_KNOTEN_KURZ);
        if (t) {
            memset(t, 0, DOM_KNOTEN_KURZ);
            t->typ = DOM_TEXT; t->text = txt; t->eltern = p;
            p->erstes_kind = p->letztes_kind = t;
        } else kfree(txt);
    } else if (txt) kfree(txt);
    *slot = p;
}

/* Kasten-Eigenschaften eines Elements im senkrechten Fluss von physisch auf die logische (waagerecht gesetzte, danach gedrehte) Lage
 * umstellen: Seite i der logischen Box = Seite p[i] der physischen (0 oben, 1 rechts, 2 unten, 3 links). Rahmen und Ecken folgen der
 * Drehung (so werden sie gezeichnet), Abstaende bei vertical-lr zusaetzlich der Spiegelung der Zeilenfolge. */
static void stil_drehen(struct style* st, int wm) {
    static const uint8_t P_RL[4] = { 1, 2, 3, 0 }, P_LR[4] = { 3, 2, 1, 0 }, P_SLR[4] = { 3, 0, 1, 2 };
    const uint8_t* pr = wm == WM_SLR ? P_SLR : P_RL;                  /* Drehung */
    const uint8_t* pa = wm == WM_VLR ? P_LR : pr;                     /* Abstaende */
    struct style o = *st;
    uint32_t lg = o.logisch;
    struct len z; z.k = LEN_PX; z.px = 0; z.pct = 0; z.pad = 0; z.pfr = 0;
    struct len au = z; au.k = LEN_AUTO;
    struct len no = z; no.k = LEN_NONE;
    /* Seite i: logisch angegeben -> bleibt; sonst die physische Seite pa[i], sofern dort nicht selbst eine logische Angabe liegt */
    #define SEITE(feld, bit, leer) (lg & bit(i) ? o.feld[i] : (lg & bit(pa[i]) ? (leer) : o.feld[pa[i]]))
    for (int i = 0; i < 4; i++) {
        st->margin[i] = SEITE(margin, LG_M, z); st->padding[i] = SEITE(padding, LG_P, z); st->inset[i] = SEITE(inset, LG_I, au);
        st->border_w[i] = o.border_w[pr[i]]; st->border_style[i] = o.border_style[pr[i]]; st->border_color[i] = o.border_color[pr[i]];
        st->radius[i] = o.radius[pr[i]];
    }
    #undef SEITE
    /* Breite (logisch = inline) / Hoehe (logisch = block): inline-size und block-size bleiben, width/height tauschen */
    st->width = (lg & LG_W) ? o.width : (lg & LG_H) ? au : o.height;
    st->height = (lg & LG_H) ? o.height : (lg & LG_W) ? au : o.width;
    st->min_w = (lg & LG_MINW) ? o.min_w : o.min_h; st->min_h = (lg & LG_MINW) ? au : o.min_w;
    st->max_w = (lg & LG_MAXW) ? o.max_w : o.max_h; st->max_h = (lg & LG_MAXW) ? no : o.max_w;
    st->overflow_x = o.overflow_y; st->overflow_y = o.overflow_x; st->aspect_w = o.aspect_h; st->aspect_h = o.aspect_w;
}

/* Senkrechtes Element ausserhalb eines gedrehten Bereichs (Wurzel des Flusses): seine logischen Angaben auf die physischen Seiten legen
 * (inline-size = Hoehe, margin-block-start = rechts bei vertical-rl ...). */
static void stil_logisch_physisch(struct style* st) {
    static const uint8_t P_RL[4] = { 1, 2, 3, 0 }, P_LR[4] = { 3, 2, 1, 0 }, P_SLR[4] = { 3, 0, 1, 2 };
    const uint8_t* pa = st->wm == WM_SLR ? P_SLR : st->wm == WM_VLR ? P_LR : P_RL;
    struct style o = *st; uint32_t lg = o.logisch;
    for (int i = 0; i < 4; i++) {
        if (lg & LG_M(i)) st->margin[pa[i]] = o.margin[i];
        if (lg & LG_P(i)) st->padding[pa[i]] = o.padding[i];
        if (lg & LG_I(i)) st->inset[pa[i]] = o.inset[i];
    }
    struct len au; au.k = LEN_AUTO; au.px = 0; au.pct = 0; au.pad = 0; au.pfr = 0;
    struct len no = au; no.k = LEN_NONE;
    if (lg & LG_W) { st->height = o.width; if (!(lg & LG_H)) st->width = au; }       /* inline-size -> Hoehe; die physische Breite ist ueberschrieben */
    if (lg & LG_H) { st->width = o.height; if (!(lg & LG_W)) st->height = au; }      /* block-size -> Breite */
    if (lg & LG_MINW) { st->min_h = o.min_w; st->min_w = au; }
    if (lg & LG_MAXW) { st->max_h = o.max_w; st->max_w = no; }
    st->logisch = 0;
}

static int senk_tauglich(const struct dom_node* n) {
    switch (n->stil.display) {
    case STYLE_DISPLAY_BLOCK: case STYLE_DISPLAY_INLINE_BLOCK: case STYLE_DISPLAY_LIST_ITEM: case STYLE_DISPLAY_FLEX: case STYLE_DISPLAY_INLINE_FLEX:
    case STYLE_DISPLAY_GRID: case STYLE_DISPLAY_INLINE_GRID: case STYLE_DISPLAY_TABLE_CELL: return 1;
    default: return 0;
    }
}

static void senk_frei(struct dom_node* n) { if (n->senk) { n->senk->eltern = 0; html_baum_freigeben(n->senk); n->senk = 0; } }

/* Innenblock fuer die Wurzel eines senkrechten Flusses: erbt alles, was den Inhalt betrifft (Schrift, Ausrichtung, Flex/Gitter),
 * hat selbst keinen Rahmen, keinen Abstand, keinen Hintergrund; gedreht wird er per transform um die Mitte seiner Hoehe bzw. Breite */
static void senk_erzeugen(struct dom_node* n, int art) {
    struct dom_node* s = (struct dom_node*)kmalloc(sizeof *s);
    if (!s) return;
    memset(s, 0, sizeof *s);
    s->typ = DOM_ELEMENT; strcpy(s->tag, "::senk"); s->eltern = n; s->pseudo = 3;
    s->text = (char*)kmalloc(48);
    if (!s->text) { kfree(s); return; }
    strcpy(s->text, "0px 0px");
    struct style* t = &s->stil;
    *t = n->stil;
    struct len z; z.k = LEN_PX; z.px = 0; z.pct = 0; z.pad = 0; z.pfr = 0;
    struct len au = z; au.k = LEN_AUTO;
    struct len no = z; no.k = LEN_NONE;
    for (int i = 0; i < 4; i++) { t->margin[i] = z; t->padding[i] = z; t->inset[i] = au; t->border_w[i] = 0; t->border_style[i] = 0; t->radius[i] = 0; }
    t->width = au; t->height = au; t->min_w = au; t->min_h = au; t->max_w = no; t->max_h = no;
    int d = t->display;
    t->display = (d == STYLE_DISPLAY_FLEX || d == STYLE_DISPLAY_INLINE_FLEX) ? STYLE_DISPLAY_FLEX :
                 (d == STYLE_DISPLAY_GRID || d == STYLE_DISPLAY_INLINE_GRID) ? STYLE_DISPLAY_GRID : STYLE_DISPLAY_BLOCK;
    t->position = POS_RELATIVE; t->floating = FLT_NONE; t->clear = 0;
    t->bg = 0; t->bg_image = 0; t->box_shadow = 0; t->outline_w = 0; t->outline_style = 0;
    t->opacity = 255; t->filter = 0; t->clip_path = 0; t->blend = 0; t->isolate = 0;
    t->tr_translate = 0; t->tr_rotate = 0; t->tr_scale = 0; t->preserve3d = 0;
    t->wm = (uint8_t)art;      /* Art der Drehung: WM_SLR gegen den Uhrzeigersinn, WM_VLR mit Spiegelung, sonst im Uhrzeigersinn */
    t->transform = art == WM_SLR ? "rotate(-90deg)" : "rotate(90deg)";
    t->transform_origin = s->text;
    t->overflow_x = t->overflow_y = OVF_VISIBLE;
    t->aspect_w = t->aspect_h = 0;
    t->counter_reset = t->counter_inc = t->counter_set = 0; t->content = 0;
    t->z_auto = 1; t->z_index = 0; t->cq_typ = 0; t->line_clamp = n->stil.line_clamp;
    layout_felder_zuruecksetzen(s);
    flags_setzen(s);
    n->senk = s;
}

static void stil_baum(struct dom_node* n, const struct style* par, int tiefe) {
    if (n->typ == DOM_TEXT) { frag_frei(n); return; }
    if (n->typ != DOM_ELEMENT && n->typ != DOM_DOKUMENT) return;
    bg_hoeflich();
    ibox_leeren(n);
    senk_frei(n);
    css_stil_berechnen(n, par, &n->stil, 0);
    /* wm_innen = writing-mode des gedrehten Bereichs, in dem die Box liegt (0 = ungedreht); die Kasten-Eigenschaften werden dafuer umgestellt */
    int bereich = (n->typ == DOM_ELEMENT && par) ? par->wm_innen : 0;
    n->stil.wm_innen = 0;
    if (bereich) { stil_drehen(&n->stil, bereich); n->stil.wm_innen = (uint8_t)bereich; }
    else if (n->typ == DOM_ELEMENT && n->stil.wm && n->stil.logisch) stil_logisch_physisch(&n->stil);
    anim_nach_stil(n);
    layout_felder_zuruecksetzen(n);
    flags_setzen(n);
    if (n->typ == DOM_ELEMENT && n->stil.display != STYLE_DISPLAY_NONE && !ist_ersatz_tag(n) && senk_tauglich(n)) {
        if (!bereich && n->stil.wm) { senk_erzeugen(n, n->stil.wm); if (n->senk) n->stil.wm_innen = n->stil.wm; }      /* senkrecht in waagerecht */
        else if (bereich && !n->stil.wm) { senk_erzeugen(n, bereich == WM_SLR ? WM_VRL : WM_SLR); if (n->senk) n->stil.wm_innen = 0; }   /* waagerecht in senkrecht: zurueckdrehen */
    }
    if (n->stil.display == STYLE_DISPLAY_NONE) { pseudo_frei(&n->before); pseudo_frei(&n->after); return; }
    if (tiefe > 700) return;
    if (n->typ == DOM_ELEMENT) zaehler_element(n);
    pseudo_erzeugen(n, 1);
    for (struct dom_node* c = lay_flat_erstes(n); c; c = lay_flat_naechstes(c)) stil_baum(c, &n->stil, tiefe + 1);
    pseudo_erzeugen(n, 2);
    zaehler_bereich_ende(n);
}

/* ─── Einrasten: Einheiten (1/64 px) -> ganze Pixel, wie Chromiums Pixel-Snapping ───
 * Kanten werden gerundet, Breiten/Hoehen ergeben sich aus den gerundeten Kanten (aneinanderstossende Boxen bleiben luecken- und ueberlappungsfrei). */
static void r_box(int32_t* x, int32_t* y, int32_t* w, int32_t* h) {
    int x0 = lu_px(*x), y0 = lu_px(*y), x1 = lu_px(*x + *w), y1 = lu_px(*y + *h);
    *x = x0; *y = y0; *w = x1 - x0; *h = y1 - y0;
}
static void einrasten_knoten(struct dom_node* n) {
    int ax = n->x, ay = n->y;
    int X0 = lu_px(ax), Y0 = lu_px(ay);
    int cx = ax + n->cox, cy = ay + n->coy;
    int CX0 = lu_px(cx), CY0 = lu_px(cy);
    n->cw = lu_px(cx + n->cw) - CX0; n->ch = lu_px(cy + n->ch) - CY0;
    n->cox = CX0 - X0; n->coy = CY0 - Y0;
    if (n->bl >= 0) n->bl = lu_px(ay + n->bl) - Y0;
    if (n->bl2 >= 0) n->bl2 = lu_px(ay + n->bl2) - Y0;
    n->w = lu_px(ax + n->w) - X0; n->h = lu_px(ay + n->h) - Y0;
    n->x = X0; n->y = Y0;
    n->sx = lu_px(n->sx); n->sy = lu_px(n->sy);
    if (n->sp_n) { n->sp_w = lu_px(n->sp_w); n->sp_g = lu_px(n->sp_g); }
    for (int i = 0; i < n->br_n && n->br; i++) r_box(&n->br[i].x, &n->br[i].y, &n->br[i].w, &n->br[i].h);
    for (struct ibox* b = n->ibox; b; b = b->naechstes) r_box(&b->x, &b->y, &b->w, &b->h);
    if (n->pseudo == 3 && n->text) {      /* Drehpunkt des senkrechten Innenblocks: (h/2, h/2) bzw. bei sideways-lr (w/2, w/2) */
        int a2 = n->stil.wm == WM_SLR ? n->w : n->h;
        int g = a2 / 2; const char* hf = (a2 & 1) ? ".5" : "";
        char* o = n->text; int k = 0; char zb[16]; int zn;
        for (int r = 0; r < 2; r++) {
            int v = g; zn = 0; if (v == 0) zb[zn++] = '0'; while (v > 0 && zn < 15) { zb[zn++] = (char)('0' + v % 10); v /= 10; }
            while (zn) o[k++] = zb[--zn];
            for (const char* q = hf; *q; q++) o[k++] = *q;
            o[k++] = 'p'; o[k++] = 'x'; if (r == 0) o[k++] = ' ';
        }
        o[k] = 0;
    }
}
static void einrasten(struct dom_node* n, int tiefe) {
    if (tiefe > 700) return;
    for (struct dom_node* c = lay_kind_erstes(n); c; c = lay_kind_naechstes(c)) {
        if (c->typ == DOM_TEXT) {
            for (struct text_fragment* f = c->fragmente; f; f = f->naechstes) {
                int x0 = lu_px(f->x), x1 = lu_px(f->x + f->w);
                f->x = x0; f->w = x1 - x0; f->y = lu_px(f->y);
                if (f->ell_rand) f->ell_rand = lu_px(f->ell_rand);
            }
        } else if (c->typ == DOM_ELEMENT) {
            if (c->stil.display == STYLE_DISPLAY_NONE) continue;
            einrasten_knoten(c);
            einrasten(c, tiefe + 1);
        }
    }
}

/* ─── Dokumentausdehnung ─── */

static void ausdehnung(struct dom_node* n, int beschnitten) {
    for (struct dom_node* c = lay_kind_erstes(n); c; c = lay_kind_naechstes(c)) {
        if (c->typ == DOM_TEXT) {
            if (beschnitten) continue;
            const struct style* st = dom_stil(c);
            for (struct text_fragment* f = c->fragmente; f; f = f->naechstes) {
                if (f->x + f->w > g_maxx) g_maxx = f->x + f->w;
                if (f->y + st->font_px > g_maxy) g_maxy = f->y + st->font_px;
            }
        } else if (c->typ == DOM_ELEMENT) {
            if (c->stil.display == STYLE_DISPLAY_NONE || (c->lflags & LF_FIXED)) continue;
            if (!beschnitten && c->stil.display != STYLE_DISPLAY_CONTENTS && (c->w || c->h)) {
                if (c->x + c->w > g_maxx) g_maxx = c->x + c->w;
                if (c->y + c->h > g_maxy) g_maxy = c->y + c->h;
            }
            ausdehnung(c, beschnitten || (c->lflags & LF_BESCHNITT));
        }
    }
}

static int g_gen;
int layout_generation(void) { return g_gen; }
int layout_breite(void) { return g_maxx; }
int layout_hoehe(void) { return g_maxy; }

/* ─── Treiber (laeuft auf einem eigenen, grossen Stapel) ─── */

#define STAPEL_BYTES (768 * 1024)
static void* g_stapel;

void* lay_auf_stapel(void* (*fn)(void*), void* arg) {
    if (!g_stapel) { uint64_t seiten; g_stapel = browserbild_puffer(STAPEL_BYTES, &seiten); }
    if (!g_stapel) return fn(arg);
    uintptr_t top = ((uintptr_t)g_stapel + STAPEL_BYTES - 64) & ~(uintptr_t)15;
    void* ret;
    __asm__ volatile(
        "mov %%rsp, %%r12\n\t"
        "mov %2, %%rsp\n\t"
        "call *%1\n\t"
        "mov %%r12, %%rsp\n\t"
        : "=&a"(ret)
        : "r"(fn), "r"(top), "D"(arg)
        : "r12", "rcx", "rdx", "rsi", "r8", "r9", "r10", "r11", "memory", "cc"
#ifdef __SSE__
        , "xmm0", "xmm1", "xmm2", "xmm3", "xmm4", "xmm5", "xmm6", "xmm7"
#endif
    );
    return ret;
}

static int g_zl_zahl;   /* seit dem letzten ganzen Layout einzeln neu gestaltete Elemente (Stil-Speicher waechst) */
struct lauf_args { struct dom_node* w; int breite, hoehe; struct css_stylesheet* sheet; };

static void* lauf_impl(void* p) {
    struct lauf_args* a = (struct lauf_args*)p;
    struct dom_node* w = a->w;
    lay_vw = a->breite > 0 ? a->breite : 800;
    lay_vh = a->hoehe > 0 ? a->hoehe : 600;
    css_viewport_setzen(lay_vw, lay_vh);
    lay_komposition(w);
    css_durchlauf_beginnen(a->sheet);
    g_zl_zahl = 0;
    g_maxx = g_maxy = 0;
    g_nabs = 0;
    inl_neu_beginnen();
    lay_tiefe = 0;
    g_zn = 0; g_quote_tiefe = 0;
    stil_baum(w, 0, 0);
    struct bctx* B = lay_bctx_neu();
    struct bfc wb; memset(&wb, 0, sizeof wb);
    if (B) {
        B->bfc = &wb; B->box = w; B->st = &w->stil;
        B->cx = 0; B->cw = lay_vw * LU; B->y = 0; B->cbh = lay_vh * LU;
        lay_tiefe = 1;
        lay_children(B, w);
        inl_flush(B);
        lay_tiefe = 0;
        w->x = 0; w->y = 0; w->w = lay_vw * LU; w->h = B->y + B->mpos - B->mneg;
    }
    abs_abarbeiten(0, 0, 0, lay_vw * LU, lay_vh * LU, 1);
    bfc_frei(&wb);
    einrasten_knoten(w);
    einrasten(w, 0);
    ausdehnung(w, 0);
    if (w->h > g_maxy) g_maxy = w->h;
    return (void*)(intptr_t)g_maxy;
}

/* @container: Groesse der Container messen; 1, wenn eine Abfrage mit einer anderen Groesse ausgewertet wurde als jetzt gilt */
extern int g_cq_regeln;
static int cq_messen(struct dom_node* n, int tiefe) {
    int mm = 0;
    if (tiefe > 200) return 0;
    if (n->typ == DOM_ELEMENT && n->stil.cq_typ) {
        if (n->cq_used && (n->cq_uw != n->cw || (n->stil.cq_typ == 2 && n->cq_uh != n->ch))) mm = 1;
        n->cq_mw = n->cw; n->cq_mh = n->ch; n->cq_used = 0;
    }
    for (struct dom_node* c = n->erstes_kind; c; c = c->naechstes_geschwister) mm |= cq_messen(c, tiefe + 1);
    if (n->shadow) mm |= cq_messen(n->shadow, tiefe + 1);
    return mm;
}
static void* cq_impl(void* p) { return (void*)(intptr_t)cq_messen((struct dom_node*)p, 0); }

int layout_ausfuehren_vh(struct dom_node* wurzel, int breite, int hoehe, struct css_stylesheet* sheet) {
    struct lauf_args a = { wurzel, breite, hoehe, sheet };
    g_vh_vorgabe = hoehe;
    int r = 0;
    for (int pass = 0; pass < 3; pass++) {
        g_gen++;
        r = (int)(intptr_t)lay_auf_stapel(lauf_impl, &a);
        if (!g_cq_regeln) break;
        if (!(int)(intptr_t)lay_auf_stapel(cq_impl, wurzel)) break;   /* sonst mit den gemessenen Groessen noch einmal */
    }
    return r;
}

int layout_ausfuehren(struct dom_node* wurzel, int start_x, int start_y, int breite, struct css_stylesheet* sheet) {
    (void)start_x; (void)start_y;
    return layout_ausfuehren_vh(wurzel, breite, g_vh_vorgabe, sheet);
}

void layout_viewport_hoehe_setzen(int h) { if (h > 0) g_vh_vorgabe = h; }

/* ─── :hover/:active/:focus ohne Layout der ganzen Seite ─── */
#define ZL_GRENZE 40000
struct zl {
    struct dom_node* wurzel; struct css_stylesheet* sheet;
    struct dom_node* kasten[16]; int nkasten;   /* einzeln neu zu legende Kaesten */
    struct dom_node** offen; int* noffen; int max;
    int erg, zahl;
};

static int zl_im_baum(struct dom_node* w, const struct dom_node* z) {
    for (struct dom_node* n = w; n; ) {
        if (n == z) return 1;
        if (n->erstes_kind) { n = n->erstes_kind; continue; }
        while (n != w && !n->naechstes_geschwister) n = n->eltern;
        if (n == w) break;
        n = n->naechstes_geschwister;
    }
    return 0;
}
static int zl_ausser_fluss(const struct style* s) { return s->display == STYLE_DISPLAY_NONE || s->position == POS_ABSOLUTE || s->position == POS_FIXED; }
static int zl_text_gleich(const char* a, const char* b) { return a == b || (a && b && !strcmp(a, b)); }
static int zl_vars_gleich(const struct css_var* a, const struct css_var* b) {
    for (int i = 0; i < 2000 && a != b; i++) {
        if (!a || !b) return 0;
        if (a->name_len != b->name_len || a->val_len != b->val_len || memcmp(a->name, b->name, (size_t)a->name_len)) return 0;
        if (a->val_len > 0 && memcmp(a->val, b->val, (size_t)a->val_len)) return 0;
        a = a->next; b = b->next;
    }
    return 1;
}
static void zl_nur_zeichnen_leeren(struct style* s) {
    s->color = s->bg = 0; memset(s->border_color, 0, sizeof s->border_color); memset(s->border_style, 0, sizeof s->border_style);
    s->decoration = 0; s->deco_farbe = 0; s->deco_stil = 0; s->deco_eigen = 0; s->deco_dicke = 0; s->underline_off = 0;
    s->opacity = 255; s->visibility = 1; s->z_index = 0; s->z_auto = 0;
    s->outline_color = 0; s->outline_offset = 0; s->outline_w = 0; s->outline_style = 0; s->outline_auto = 0; s->outline_innen = 0;
    s->box_shadow = 0; s->text_shadow = 0; s->filter = 0; s->backdrop_filter = 0; s->clip_path = 0; s->blend = 0; s->bg_blend = 0;
    s->transform = s->transform_origin = s->perspective = s->perspective_origin = 0; s->tr_translate = s->tr_rotate = s->tr_scale = 0;
    s->cursor = 0; s->cursor_url = 0; s->cursor_hx = s->cursor_hy = 0; s->accent = s->caret = 0; s->col_rule_color = 0;
    memset(s->radius, 0, sizeof s->radius); memset(&s->bg_x, 0, sizeof s->bg_x); memset(&s->bg_y, 0, sizeof s->bg_y);
}
/* 0 = gleich, 1 = nur anders zu zeichnen, 2 = Anordnung betroffen */
static int zl_vergleich(const struct style* alt, const struct style* neu) {
    static struct style a, b;
    memcpy(&a, alt, sizeof a); memcpy(&b, neu, sizeof b);
    if (a.display == STYLE_DISPLAY_NONE && b.display == STYLE_DISPLAY_NONE) return 0;
    if (!zl_text_gleich(a.grid_cols, b.grid_cols) || !zl_text_gleich(a.grid_rows, b.grid_rows) || !zl_text_gleich(a.grid_col, b.grid_col) ||
        !zl_text_gleich(a.grid_row, b.grid_row) || !zl_text_gleich(a.grid_auto_r, b.grid_auto_r) || !zl_text_gleich(a.grid_auto_c, b.grid_auto_c) ||
        !zl_text_gleich(a.grid_areas, b.grid_areas) || !zl_text_gleich(a.grid_area, b.grid_area) || !zl_text_gleich(a.content, b.content) ||
        !zl_text_gleich(a.counter_reset, b.counter_reset) || !zl_text_gleich(a.counter_inc, b.counter_inc) ||
        !zl_text_gleich(a.counter_set, b.counter_set) || !zl_text_gleich(a.quotes, b.quotes)) return 2;
    int bild = !zl_text_gleich(a.bg_image, b.bg_image);
    if (bild && b.bg_image && strstr(b.bg_image, "url(")) return 2;   /* neues Bild muss geladen werden */
    int andere = bild || !zl_vars_gleich(a.vars, b.vars);
    struct style* p[2] = { &a, &b };
    for (int i = 0; i < 2; i++) {
        struct style* s = p[i];
        s->grid_cols = s->grid_rows = s->grid_col = s->grid_row = s->grid_auto_r = s->grid_auto_c = s->grid_areas = s->grid_area = 0;
        s->bg_image = s->content = s->counter_reset = s->counter_inc = s->counter_set = s->quotes = 0;
        s->vars = 0; s->anim_d = 0; s->wm_innen = 0;
    }
    if (!andere) {
        static struct style c, d;
        memcpy(&c, &a, sizeof c); memcpy(&d, &b, sizeof d);
        if (zl_text_gleich(c.box_shadow, d.box_shadow)) c.box_shadow = d.box_shadow = 0;
        if (zl_text_gleich(c.text_shadow, d.text_shadow)) c.text_shadow = d.text_shadow = 0;
        if (zl_text_gleich(c.transform, d.transform)) c.transform = d.transform = 0;
        if (zl_text_gleich(c.transform_origin, d.transform_origin)) c.transform_origin = d.transform_origin = 0;
        if (zl_text_gleich(c.perspective, d.perspective)) c.perspective = d.perspective = 0;
        if (zl_text_gleich(c.perspective_origin, d.perspective_origin)) c.perspective_origin = d.perspective_origin = 0;
        if (zl_text_gleich(c.tr_translate, d.tr_translate)) c.tr_translate = d.tr_translate = 0;
        if (zl_text_gleich(c.tr_rotate, d.tr_rotate)) c.tr_rotate = d.tr_rotate = 0;
        if (zl_text_gleich(c.tr_scale, d.tr_scale)) c.tr_scale = d.tr_scale = 0;
        if (zl_text_gleich(c.filter, d.filter)) c.filter = d.filter = 0;
        if (zl_text_gleich(c.backdrop_filter, d.backdrop_filter)) c.backdrop_filter = d.backdrop_filter = 0;
        if (zl_text_gleich(c.clip_path, d.clip_path)) c.clip_path = d.clip_path = 0;
        if (zl_text_gleich(c.cursor_url, d.cursor_url)) c.cursor_url = d.cursor_url = 0;
        if (!memcmp(&c, &d, sizeof c)) return 0;
    }
    zl_nur_zeichnen_leeren(&a); zl_nur_zeichnen_leeren(&b);
    return memcmp(&a, &b, sizeof a) ? 2 : 1;
}

static void zl_stil_holen(struct dom_node* n, struct style* out) {
    css_stil_berechnen(n, &n->eltern->stil, out, 0);
    out->wm_innen = 0;
    if (out->wm && out->logisch) stil_logisch_physisch(out);
}
/* 0 = unsichtbar (Vorfahr display:none), 1 = normal, 2 = Sonderfall (Schatten-Baum, senkrechte Schrift) */
static int zl_lage(const struct dom_node* n) {
    if (n->stil.wm_innen || n->senk || (n->sflag & (SF_ROOT | SF_FLAT))) return 2;
    for (const struct dom_node* p = n->eltern; p && p->typ == DOM_ELEMENT; p = p->eltern) {
        if (p->stil.display == STYLE_DISPLAY_NONE) return 0;
        if ((p->sflag & (SF_ROOT | SF_FLAT)) || !strcmp(p->tag, "svg")) return 2;
    }
    return n->eltern ? 1 : 2;
}
static void zl_offen(struct zl* z, struct dom_node* n) {
    z->erg |= 2;
    for (int i = 0; i < *z->noffen; i++) if (z->offen[i] == n) return;
    if (*z->noffen < z->max) z->offen[(*z->noffen)++] = n;
}
static void zl_kasten_merken(struct zl* z, struct dom_node* n) {
    for (int i = 0; i < z->nkasten; i++) if (z->kasten[i] == n) return;
    if (z->nkasten < 16) z->kasten[z->nkasten++] = n; else z->erg |= 2;
}
/* n (oder etwas darin) muss neu angeordnet werden: geht das als einzelner Kasten ausserhalb des Flusses? */
static int zl_anordnung(struct zl* z, struct dom_node* n) {
    for (struct dom_node* p = n->eltern; p && p->typ == DOM_ELEMENT; p = p->eltern)
        if (p->stil.position == POS_ABSOLUTE || p->stil.position == POS_FIXED) { zl_kasten_merken(z, p); return 1; }
    return 0;
}
/* Hintergrund/Rahmen an einem Inline-Element, das beim Layout noch keinen hatte: Rechtecke aus den Textteilen bilden */
static void zl_teile(struct dom_node* n, struct ibox* b, int* da, int tiefe) {
    if (tiefe > 20) return;
    for (struct dom_node* c = n->erstes_kind; c; c = c->naechstes_geschwister) {
        if (c->typ == DOM_TEXT) {
            const struct style* st = &n->stil;
            for (struct text_fragment* f = c->fragmente; f; f = f->naechstes) {
                int h = st->font_px + st->font_px / 5;
                int x0 = f->x, y0 = f->y, x1 = f->x + f->w, y1 = f->y + h;
                if (*da) { if (b->x < x0) x0 = b->x; if (b->y < y0) y0 = b->y; if (b->x + b->w > x1) x1 = b->x + b->w; if (b->y + b->h > y1) y1 = b->y + b->h; }
                b->x = x0; b->y = y0; b->w = x1 - x0; b->h = y1 - y0; *da = 1;
            }
        } else if (c->typ == DOM_ELEMENT && c->stil.display == STYLE_DISPLAY_INLINE) zl_teile(c, b, da, tiefe + 1);
    }
}
static void zl_inline_kasten(struct dom_node* n) {
    const struct style* st = &n->stil;
    if (st->display != STYLE_DISPLAY_INLINE || n->ibox || n->w <= 0) return;
    if (!((st->bg >> 24) != 0 || st->bg_image || (st->outline_w && st->outline_style))) return;
    struct ibox r; int da = 0;
    zl_teile(n, &r, &da, 0);
    if (!da) return;
    struct ibox* b = (struct ibox*)kmalloc(sizeof *b);
    if (!b) return;
    *b = r; b->erste = b->letzte = 1; b->naechstes = 0;
    n->ibox = b;
}

static void zl_stil(struct zl* z, struct dom_node* n, int unter, int tiefe) {
    if (n->typ != DOM_ELEMENT || tiefe > 200) return;
    int lage = zl_lage(n);
    if (lage == 0) return;
    if (lage == 2 || ++z->zahl > ZL_GRENZE) { z->erg |= 2; zl_offen(z, n); return; }
    struct style* neu = (struct style*)kmalloc(sizeof *neu);
    if (!neu) return;
    zl_stil_holen(n, neu);
    int k = zl_vergleich(&n->stil, neu);
    if (k == 2) {
        if (zl_ausser_fluss(&n->stil) && zl_ausser_fluss(neu)) zl_kasten_merken(z, n);
        else if (!zl_anordnung(z, n)) zl_offen(z, n);
        kfree(neu);
        return;
    }
    int erben = 0;
    if (k == 1) {
        const struct style* a = &n->stil;
        erben = a->color != neu->color || a->visibility != neu->visibility || a->decoration != neu->decoration || a->cursor != neu->cursor ||
                !zl_text_gleich(a->text_shadow, neu->text_shadow) || a->accent != neu->accent || a->caret != neu->caret ||
                a->deco_farbe != neu->deco_farbe || !zl_vars_gleich(a->vars, neu->vars);
        neu->wm_innen = n->stil.wm_innen;
        n->stil = *neu;
        anim_nach_stil(n);
        uint8_t f = n->lflags & (uint8_t)~(LF_STAPEL | LF_VERSTECKT);
        const struct style* st = &n->stil;
        if (st->position != POS_STATIC || st->opacity < 255 || st->transform || st->filter || st->clip_path || st->blend || st->tr_translate ||
            st->tr_rotate || st->tr_scale || st->isolate) f |= LF_STAPEL;
        if (!st->visibility) f |= LF_VERSTECKT;
        n->lflags = f;
        zl_inline_kasten(n);
        z->erg |= 1;
    }
    /* ::before / ::after */
    for (int w = 1; w <= 2 && n->stil.display != STYLE_DISPLAY_NONE && !ist_ersatz_tag(n); w++) {
        struct dom_node* p = w == 1 ? n->before : n->after;
        int da = css_stil_berechnen(n, &n->stil, neu, w) && neu->display != STYLE_DISPLAY_NONE;
        if (!p && !da) continue;
        neu->wm_innen = 0;
        int kp = (p && da) ? zl_vergleich(&p->stil, neu) : 2;
        if (kp == 1) { p->stil = *neu; z->erg |= 1; }
        else if (kp == 2) {
            if ((!p || zl_ausser_fluss(&p->stil)) && (!da || zl_ausser_fluss(neu))) {
                if (p) unterbaum_reset(p);
                pseudo_erzeugen(n, w);
                struct dom_node* q = w == 1 ? n->before : n->after;
                if (q) zl_kasten_merken(z, q); else z->erg |= 1;
            } else if (!zl_anordnung(z, n)) zl_offen(z, n);
        }
    }
    kfree(neu);
    if (unter || erben)
        for (struct dom_node* c = n->erstes_kind; c; c = c->naechstes_geschwister) zl_stil(z, c, unter, tiefe + 1);
}

/* einen Kasten ausserhalb des Flusses (samt Inhalt) neu gestalten und legen */
static void zl_kasten_legen(struct zl* z, struct dom_node* n) {
    struct dom_node* e = n->eltern;
    if (!e || zl_lage(n) != 1) { zl_offen(z, n); return; }
    int alt_da = n->w > 0 || n->h > 0, ax = n->x, ay = n->y;
    if (!n->pseudo) {
        unterbaum_reset(n); ibox_leeren(n);
        stil_baum(n, &e->stil, 1);
    }
    z->erg |= 1;
    if (n->stil.display == STYLE_DISPLAY_NONE) { n->x = n->y = n->w = n->h = 0; return; }
    if (!zl_ausser_fluss(&n->stil)) { zl_offen(z, n); return; }
    int cbx = 0, cby = 0, cbw = lay_vw, cbh = lay_vh;
    if (n->stil.position == POS_ABSOLUTE) {
        for (struct dom_node* p = e; p && p->typ == DOM_ELEMENT; p = p->eltern) {
            if (p->stil.position == POS_STATIC && !p->stil.transform) continue;
            if (p->w <= 0 && p->ibox) { cbx = p->ibox->x; cby = p->ibox->y; cbw = p->ibox->w; cbh = p->ibox->h; }
            else {
                cbx = p->x + p->stil.border_w[3]; cby = p->y + p->stil.border_w[0];
                cbw = p->w - p->stil.border_w[3] - p->stil.border_w[1]; cbh = p->h - p->stil.border_w[0] - p->stil.border_w[2];
            }
            break;
        }
    }
    /* Ersatz fuer die Lage im Fluss (gilt, wenn keine Abstaende angegeben sind) */
    int sx = e->x + e->cox, sy = e->y + e->coy;
    if (alt_da) { sx = ax; sy = ay; }
    else for (struct dom_node* c = e->erstes_kind; c && c != n; c = c->naechstes_geschwister)
        if (c->typ == DOM_ELEMENT && c->h > 0 && !zl_ausser_fluss(&c->stil)) sy = c->y + c->h;
    n->x = sx * LU; n->y = sy * LU;
    g_nabs = 0;
    inl_neu_beginnen();
    lay_tiefe = 1;
    abs_ausfuehren(n, cbx * LU, cby * LU, cbw * LU, cbh * LU);
    abs_abarbeiten(0, cbx * LU, cby * LU, cbw * LU, cbh * LU, 1);
    lay_tiefe = 0;
    einrasten_knoten(n);
    einrasten(n, 0);
    ausdehnung(n, 0);
    if (n->y + n->h > g_maxy) g_maxy = n->y + n->h;
}

struct zl_auftrag { struct zl* z; struct dom_node* const* alt; struct dom_node* const* neu; };
static void* zl_impl(void* p) {
    struct zl_auftrag* a = (struct zl_auftrag*)p;
    struct zl* z = a->z;
    static struct dom_node* el[96]; static uint8_t bits[96]; int ne = 0;
    for (int i = 0; i < 3; i++) {
        struct dom_node* alt = a->alt[i]; struct dom_node* neu = a->neu[i];
        if (alt == neu) continue;
        if (alt && !zl_im_baum(z->wurzel, alt)) alt = 0;
        for (int seite = 0; seite < 2; seite++) {
            struct dom_node* von = seite ? neu : alt; struct dom_node* andere = seite ? alt : neu;
            for (struct dom_node* e = von; e && e->typ != DOM_DOKUMENT; e = e->eltern) {
                if (e->typ != DOM_ELEMENT) continue;
                int auch = 0; for (struct dom_node* o = andere; o; o = o->eltern) if (o == e) { auch = 1; break; }
                if (auch) break;
                int j = 0; while (j < ne && el[j] != e) j++;
                if (j == ne) { if (ne >= 96) { z->erg |= 2; continue; } el[ne] = e; bits[ne] = 0; ne++; }
                bits[j] |= (uint8_t)(1 << i);      /* ZZ_HOVER, ZZ_ACTIVE, ZZ_FOKUS */
            }
        }
    }
    for (int j = 0; j < ne; j++) {   /* von aussen nach innen waere egal: jedes Element wird aus seinem Elternstil berechnet */
        struct dom_node* e = el[j];
        int art = css_zustand_art(z->sheet, e, bits[j]);
        if (art & ZA_VOLL) zl_offen(z, e);
        if (art & (ZA_SELBST | ZA_UNTER)) zl_stil(z, e, (art & ZA_UNTER) != 0, 0);
        if (art & ZA_GESCHW) for (struct dom_node* s = e->naechstes_geschwister; s; s = s->naechstes_geschwister) zl_stil(z, s, 1, 0);
    }
    for (int i = 0; i < z->nkasten; i++) {
        int in = 0;   /* liegt er in einem anderen gemerkten Kasten? dann wird er dort mit gelegt */
        for (struct dom_node* o = z->kasten[i]->eltern; o && !in; o = o->eltern) for (int k = 0; k < z->nkasten; k++) if (z->kasten[k] == o) in = 1;
        if (!in) zl_kasten_legen(z, z->kasten[i]);
    }
    return 0;
}

int layout_zustand(struct dom_node* wurzel, struct css_stylesheet* sheet, struct dom_node* const alt[3], struct dom_node* const neu[3],
                   struct dom_node** offen, int* noffen, int max) {
    struct zl z; memset(&z, 0, sizeof z);
    z.wurzel = wurzel; z.sheet = sheet; z.offen = offen; z.noffen = noffen; z.max = max;
    if (g_zl_zahl > 4 * ZL_GRENZE) { zl_offen(&z, wurzel); return z.erg; }   /* Stil-Speicher: einmal ganz neu */
    struct zl_auftrag a = { &z, alt, neu };
    lay_auf_stapel(zl_impl, &a);
    g_zl_zahl += z.zahl;
    if (z.erg & 1) g_gen++;
    return z.erg;
}

int layout_zustand_offen(struct dom_node* wurzel, struct dom_node* const* offen, int noffen) {
    for (int i = 0; i < noffen; i++) {
        struct dom_node* n = offen[i];
        if (n == wurzel) return 1;
        if (!zl_im_baum(wurzel, n) || n->typ != DOM_ELEMENT) continue;
        int lage = zl_lage(n);
        if (lage == 0) continue;
        if (lage == 2) return 1;
        static struct style neu;
        zl_stil_holen(n, &neu);
        if (zl_vergleich(&n->stil, &neu) == 2) return 1;
        for (int w = 1; w <= 2; w++) {
            struct dom_node* p = w == 1 ? n->before : n->after;
            int da = css_stil_berechnen(n, &n->stil, &neu, w) && neu.display != STYLE_DISPLAY_NONE;
            neu.wm_innen = 0;
            if (da != (p != 0) || (p && zl_vergleich(&p->stil, &neu) == 2)) return 1;
        }
    }
    return 0;
}
