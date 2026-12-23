/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "layoutint.h"
#include "heap.h"
#include "string.h"

/*
 * Mehrspaltensatz (column-count / column-width / column-gap / column-rule / column-fill / break-inside).
 * Der Inhalt wird zuerst als EINE hohe Spalte der Spaltenbreite gelegt; danach werden die Teile nach der Hoehe auf Spalten verteilt:
 * Bruchstellen liegen zwischen Zeilen und zwischen unteilbaren Boxen (Inline-Block, ersetzte Elemente, Floats, Tabellen, Flex/Gitter und
 * Boxen mit break-inside:avoid). Ohne feste Hoehe werden die Spalten ausgeglichen (kleinste Hoehe, bei der alles in n Spalten passt).
 * column-span:all: direkte Kinder mit column-span:all werden in voller Breite gelegt; davor und danach wird je Abschnitt eigens auf Spalten verteilt.
 * Bloecke, die ueber einen Spaltenwechsel reichen, bekommen Fortsetzungen (dom_node.br), damit Hintergrund und Rahmen in jeder Spalte erscheinen.
 * break-before/-after: column erzwingt einen Spaltenwechsel (page/always/avoid gelten nicht).
 * Nicht unterstuetzt: Spalten in schrumpfenden Boxen (shrink-to-fit).
 */

int spalten_param(const struct style* st, int cw, int* ncol, int* colw, int* gap) {
    if (!st->col_count && st->col_width.k == LEN_AUTO) return 0;
    switch (st->display) { case STYLE_DISPLAY_BLOCK: case STYLE_DISPLAY_INLINE_BLOCK: case STYLE_DISPLAY_LIST_ITEM: break; default: return 0; }
    int g = st->col_gap.k == LEN_AUTO ? (st->font_px > 0 ? st->font_px : 16) * LU : lay_len(&st->col_gap, cw);
    if (g < 0) g = 0;
    int W = st->col_width.k == LEN_PX ? lay_len(&st->col_width, cw) : 0;
    int n;
    if (st->col_count && !W) n = st->col_count;
    else {
        int m = W > 0 ? (cw + g) / (W + g) : 1; if (m < 1) m = 1;
        n = st->col_count ? (st->col_count < m ? st->col_count : m) : m;
    }
    if (n < 2) return 0;
    int w = (cw - (n - 1) * g) / n; if (w < 1) return 0;
    *ncol = n; *colw = w; *gap = g;
    return 1;
}

struct unit { int y0, y1; int force; };      /* force: beginnt eine neue Spalte (break-before/-after: column) */
struct ulist { struct unit* u; int n, cap; int pend; int pend_y; };     /* pend_y: Oberkante der Box mit break-before (die Einheit beginnt dort) */

static void u_add(struct ulist* L, int y0, int y1) {
    if (L->pend && L->pend_y < y0) y0 = L->pend_y;
    if (y1 <= y0) y1 = y0 + 1;
    if (L->n == L->cap) {
        int nc = L->cap ? L->cap * 2 : 256;
        struct unit* nu = (struct unit*)kmalloc(sizeof(struct unit) * (size_t)nc);
        if (!nu) return;
        if (L->u) { memcpy(nu, L->u, sizeof(struct unit) * (size_t)L->n); kfree(L->u); }
        L->u = nu; L->cap = nc;
    }
    L->u[L->n].y0 = y0; L->u[L->n].y1 = y1; L->u[L->n].force = L->pend; L->pend = 0; L->n++;
}

static int unteilbar(const struct dom_node* c) {
    const struct style* st = &c->stil;
    if (st->floating != FLT_NONE || st->break_avoid) return 1;
    if (c->lflags & (LF_ATOM | LF_ERSATZ)) return 1;
    switch (st->display) {
    case STYLE_DISPLAY_INLINE_BLOCK: case STYLE_DISPLAY_INLINE_FLEX: case STYLE_DISPLAY_INLINE_GRID: case STYLE_DISPLAY_INLINE_TABLE:
    case STYLE_DISPLAY_FLEX: case STYLE_DISPLAY_GRID: case STYLE_DISPLAY_TABLE: return 1;
    default: return 0;
    }
}

static int ist_spanner(const struct dom_node* c) {
    return c->typ == DOM_ELEMENT && c->stil.col_span_all && c->stil.display != STYLE_DISPLAY_NONE && c->stil.floating == FLT_NONE &&
           c->stil.position != POS_ABSOLUTE && c->stil.position != POS_FIXED && c->h > 0;
}

static void einheiten(struct dom_node* n, struct ulist* L, int tiefe) {
    if (tiefe > 200) return;
    for (struct dom_node* c = lay_kind_erstes(n); c; c = lay_kind_naechstes(c)) {
        if (tiefe == 0 && ist_spanner(c)) continue;
        if (c->typ == DOM_TEXT) {
            const struct style* st = dom_stil(c);
            int lh = lay_zh(st); int px = (st->font_px > 0 ? st->font_px : 16) * LU; if (lh < px) lh = px;
            for (struct text_fragment* f = c->fragmente; f; f = f->naechstes) u_add(L, f->y, f->y + lh);
            continue;
        }
        if (c->typ != DOM_ELEMENT) continue;
        const struct style* st = &c->stil;
        if (st->display == STYLE_DISPLAY_NONE) continue;
        if (st->position == POS_ABSOLUTE || st->position == POS_FIXED) continue;
        if (st->break_before_col && st->floating == FLT_NONE && L->n > 0) { L->pend = 1; L->pend_y = c->y; }
        if (st->display == STYLE_DISPLAY_CONTENTS) { einheiten(c, L, tiefe + 1); }
        else if (unteilbar(c)) u_add(L, c->y, c->y + c->h);
        else if (!(c->lflags & LF_FLIESSEND) && !c->erstes_kind && c->h > 0) u_add(L, c->y, c->y + c->h);
        else einheiten(c, L, tiefe + 1);
        if (st->break_after_col && st->floating == FLT_NONE) { L->pend = 1; L->pend_y = 0x3FFFFFFF; }
    }
}

#define SP_MAX 64
/* Spaltenanfaenge fuer Spaltenhoehe h; Rueckgabe Anzahl benoetigter Spalten */
static int simulieren(const struct ulist* L, int top, int h, int* starts) {
    int k = 0, start = top; starts[0] = top;
    for (int i = 0; i < L->n; i++) {
        const struct unit* u = &L->u[i];
        if ((u->force && u->y0 > start) || (u->y1 > start + h && u->y0 > start)) {
            if (k + 1 >= SP_MAX) return SP_MAX + 1;
            k++; start = u->y0; starts[k] = start;
        }
    }
    return k + 1;
}

static void sortieren(struct ulist* L) {
    for (int gap = L->n / 2; gap > 0; gap /= 2)
        for (int i = gap; i < L->n; i++) { struct unit t = L->u[i]; int j = i; while (j >= gap && L->u[j - gap].y0 > t.y0) { L->u[j] = L->u[j - gap]; j -= gap; } L->u[j] = t; }
}

/* Abschnitt des hohen Satzes: normal (auf Spalten verteilt) oder ein Spanner (volle Breite, nur verschoben) */
struct seg { int lo, hi, top, span; int nstart; int starts[SP_MAX + 1]; };
#define SEG_MAX 24
struct abb { int top, cx, colw, gap, nseg; struct seg s[SEG_MAX]; int ende_max; };

static struct seg* seg_von(struct abb* A, int y, int* k) {
    struct seg* r = &A->s[0];
    for (int i = 0; i < A->nseg; i++) if (A->s[i].lo <= y) r = &A->s[i]; else break;
    *k = 0;
    if (!r->span) for (int i = 1; i < r->nstart; i++) if (r->starts[i] <= y) *k = i; else break;
    return r;
}
static void ablage(struct abb* A, int y, int* dx, int* dy, int* kk) {
    int k; struct seg* s = seg_von(A, y, &k);
    if (s->span) { *dx = 0; *dy = s->top - s->lo; }
    else { *dx = k * (A->colw + A->gap); *dy = s->top - s->starts[k]; }
    if (kk) *kk = k;
}

static void anwenden(struct abb* A, struct dom_node* n, int tiefe) {
    if (tiefe > 200) return;
    for (struct dom_node* c = lay_kind_erstes(n); c; c = lay_kind_naechstes(c)) {
        if (c->typ == DOM_TEXT) {
            const struct style* st = dom_stil(c);
            int lh = lay_zh(st); int px = (st->font_px > 0 ? st->font_px : 16) * LU; if (lh < px) lh = px;
            for (struct text_fragment* f = c->fragmente; f; f = f->naechstes) {
                int dx, dy; ablage(A, f->y, &dx, &dy, 0);
                f->x += dx; f->y += dy; if (f->y + lh > A->ende_max) A->ende_max = f->y + lh;
            }
            continue;
        }
        if (c->typ != DOM_ELEMENT) continue;
        const struct style* st = &c->stil;
        if (st->display == STYLE_DISPLAY_NONE) continue;
        if (st->position == POS_ABSOLUTE || st->position == POS_FIXED) continue;
        if (tiefe == 0 && ist_spanner(c)) {
            int dx, dy; ablage(A, c->y, &dx, &dy, 0);
            lay_verschieben(c, dx, dy);
            if (c->y + c->h > A->ende_max) A->ende_max = c->y + c->h;
            continue;
        }
        if (st->display == STYLE_DISPLAY_CONTENTS) { anwenden(A, c, tiefe + 1); continue; }
        if (unteilbar(c) || (!(c->lflags & LF_FLIESSEND) && !c->erstes_kind && c->h > 0)) {
            int dx, dy; ablage(A, c->y, &dx, &dy, 0);
            lay_verschieben(c, dx, dy);
            if (c->y + c->h > A->ende_max) A->ende_max = c->y + c->h;
            continue;
        }
        int y0 = c->y, h0 = c->h, x0 = c->x;
        int dx, dy, k; ablage(A, y0, &dx, &dy, &k);
        struct seg* sg = seg_von(A, y0, &k);
        /* Teilstuecke der Inline-Box je Zeile */
        for (struct ibox* b = c->ibox; b; b = b->naechstes) { int bx, by; ablage(A, b->y, &bx, &by, 0); b->x += bx; b->y += by; }
        if (!(c->lflags & LF_FLIESSEND)) {
            /* Block: beginnt in Spalte k; reicht er ueber das Spaltenende hinaus, bekommt er je weitere Spalte eine Fortsetzung */
            if (!sg->span && k + 1 < sg->nstart && y0 + h0 > sg->starts[k + 1]) {
                int nf = 0;
                for (int kk = k + 1; kk < sg->nstart && sg->starts[kk] < y0 + h0; kk++) nf++;
                if (nf > 60) nf = 60;
                struct bruch* br = (struct bruch*)kmalloc(sizeof(struct bruch) * (size_t)nf);
                if (br) {
                    for (int i = 0; i < nf; i++) {
                        int kk = k + 1 + i;
                        int end = (kk + 1 < sg->nstart && sg->starts[kk + 1] < y0 + h0) ? sg->starts[kk + 1] : y0 + h0;
                        br[i].x = x0 + kk * (A->colw + A->gap); br[i].y = sg->top; br[i].w = c->w; br[i].h = end - sg->starts[kk];
                    }
                    if (c->br) kfree(c->br);
                    c->br = br; c->br_n = (uint8_t)nf;
                }
                c->h = sg->starts[k + 1] - y0;
            }
            c->x += dx; c->y += dy;
        } else { c->x += dx; c->y += dy; }
        anwenden(A, c, tiefe + 1);
    }
}

static int sp_hoehe(const struct ulist* L, int lo_y, int hoch, int ncol, int chf, int fill_auto, int* starts) {
    int h;
    if (chf >= 0 || fill_auto) { h = chf >= 0 ? chf : hoch; if (h < 1) h = 1; return h; }
    int lo = (hoch + ncol - 1) / ncol, hi = hoch;
    if (lo < 1) lo = 1;
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        if (simulieren(L, lo_y, mid, starts) <= ncol) hi = mid; else lo = mid + 1;
    }
    return lo;
}

/* Verteilt den bereits als eine hohe Spalte gelegten Inhalt von n. Rueckgabe: Inhaltshoehe. chf = feste Inhaltshoehe oder -1. */
int spalten_verteilen(struct dom_node* n, int cx, int cy, int ncol, int colw, int gap, int hoch, int chf) {
    struct ulist L; L.u = 0; L.n = L.cap = 0; L.pend = 0; L.pend_y = 0x3FFFFFFF;
    einheiten(n, &L, 0);
    sortieren(&L);
    struct abb A; memset(&A, 0, sizeof A);
    A.top = cy; A.cx = cx; A.colw = colw; A.gap = gap;
    /* Spanner (direkte Kinder, Reihenfolge = Fluss) */
    int bn = 0; int blo[SEG_MAX / 2], bhi[SEG_MAX / 2];
    for (struct dom_node* c = lay_kind_erstes(n); c && bn < SEG_MAX / 2; c = lay_kind_naechstes(c))
        if (ist_spanner(c)) { blo[bn] = c->y; bhi[bn] = c->y + c->h; bn++; }
    int out = cy, tall_ende = cy + hoch, cur = cy, ui = 0;
    int starts[SP_MAX + 2];
    for (int b = 0; b <= bn; b++) {
        int hi = b < bn ? blo[b] : 0x3FFFFFFF;
        /* normaler Abschnitt [cur, hi) */
        int i0 = ui; while (ui < L.n && L.u[ui].y0 < hi) ui++;
        if (ui > i0 && A.nseg < SEG_MAX) {
            struct ulist sub; sub.u = L.u + i0; sub.n = ui - i0; sub.cap = sub.n;
            int ytop = sub.u[0].y0;
            int seg_hoch = (b < bn ? blo[b] : tall_ende) - ytop; if (seg_hoch < 1) seg_hoch = 1;
            int h = sp_hoehe(&sub, ytop, seg_hoch, ncol, A.nseg == 0 && b == bn ? chf : -1, n->stil.col_fill_auto, starts);
            int k = simulieren(&sub, ytop, h, starts);
            if (k > SP_MAX) k = SP_MAX;
            struct seg* sg = &A.s[A.nseg++];
            sg->lo = cur; sg->hi = hi; sg->top = out; sg->span = 0; sg->nstart = k;
            for (int i = 0; i < k; i++) sg->starts[i] = starts[i];
            out += (chf >= 0 && bn == 0) ? h : h;
        }
        if (b < bn && A.nseg < SEG_MAX) {
            struct seg* sg = &A.s[A.nseg++];
            sg->lo = blo[b]; sg->hi = bhi[b]; sg->top = out; sg->span = 1; sg->nstart = 1; sg->starts[0] = blo[b];
            out += bhi[b] - blo[b];
            cur = bhi[b];
        }
    }
    A.ende_max = cy;
    if (!A.nseg) { A.nseg = 1; A.s[0].lo = cy; A.s[0].hi = 0x3FFFFFFF; A.s[0].top = cy; A.s[0].nstart = 1; A.s[0].starts[0] = cy; }
    anwenden(&A, n, 0);
    if (L.u) kfree(L.u);
    n->sp_n = (uint8_t)ncol; n->sp_w = colw; n->sp_g = gap;
    int ch = A.ende_max - cy;
    if (ch < 0) ch = 0;
    if (chf < 0 && bn == 0 && A.nseg == 1 && ch > out - cy) ch = out - cy > 0 ? ch : 0;
    return ch;
}
