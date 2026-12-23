/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "layoutint.h"
#include "heap.h"
#include "string.h"

/* Tabellen (automatisches Layout): Zeilen/Zellen einsammeln, colspan/rowspan, Spaltenbreiten aus Mindest-/
 * Hoechstbreiten und Prozentangaben, Zeilenhoehen, vertikale Ausrichtung, border-spacing bzw. border-collapse
 * (angenaehert: benachbarte Rahmen ueberlappen), caption. */

#define MAXCELLS 6000
#define MAXCOLS 200
#define MAXROWS 3000

struct tcell {
    struct dom_node* n;
    int r, c, rs, cs;
    int minw, maxw, pct;
    int h;
};
struct trow { struct dom_node* tr; struct dom_node* grp; int ncells; int first; int h, y; };

struct tctx {
    struct tcell* cells; int ncells, capcells;
    struct trow* rows; int nrows, caprows;
    struct dom_node* caps[4]; int ncaps;
    int ncols;
    int cmin[MAXCOLS], cmax[MAXCOLS], cpct[MAXCOLS], w[MAXCOLS];
    struct len colw[MAXCOLS]; int ncolw;     /* Breiten aus <col>/<colgroup> (LEN_AUTO = keine) */
    int sp, collapse;
    int* rh;
};

static int tag_is(const struct dom_node* n, const char* t) { return !strcmp(n->tag, t); }
static int atoi_einfach(const char* s) { int v = 0; while (*s == ' ') s++; while (*s >= '0' && *s <= '9') v = v * 10 + (*s++ - '0'); return v > 1000 ? 1000 : v; }

static int ist_gruppe(const struct dom_node* c) {
    return c->typ == DOM_ELEMENT && (c->stil.display == STYLE_DISPLAY_TABLE_ROWGROUP || tag_is(c, "thead") || tag_is(c, "tbody") || tag_is(c, "tfoot"));
}
static int ist_zeile(const struct dom_node* c) {
    return c->typ == DOM_ELEMENT && (c->stil.display == STYLE_DISPLAY_TABLE_ROW || tag_is(c, "tr"));
}
static int ist_beschriftung(const struct dom_node* c) { return c->typ == DOM_ELEMENT && (c->stil.tab_art == 1 || tag_is(c, "caption")); }
static int ist_zelle(const struct dom_node* c) { return c->typ == DOM_ELEMENT && (c->stil.display == STYLE_DISPLAY_TABLE_CELL || tag_is(c, "td") || tag_is(c, "th")); }

static int zelle_neu(struct tctx* T, struct dom_node* n) {
    if (T->ncells >= MAXCELLS) return 0;
    if (T->ncells >= T->capcells) {
        int nc = T->capcells ? T->capcells * 2 : 64;
        if (nc > MAXCELLS) nc = MAXCELLS;
        struct tcell* na = (struct tcell*)kmalloc(sizeof(struct tcell) * (size_t)nc);
        if (!na) return 0;
        if (T->cells) { memcpy(na, T->cells, sizeof(struct tcell) * (size_t)T->ncells); kfree(T->cells); }
        T->cells = na; T->capcells = nc;
    }
    struct tcell* c = &T->cells[T->ncells++];
    memset(c, 0, sizeof *c);
    c->n = n; c->rs = n->stil.row_span < 1 ? 1 : n->stil.row_span; c->cs = n->stil.col_span < 1 ? 1 : n->stil.col_span;
    return 1;
}

static int zeile_neu(struct tctx* T, struct dom_node* tr, struct dom_node* grp) {
    if (T->nrows >= MAXROWS) return 0;
    if (T->nrows >= T->caprows) {
        int nc = T->caprows ? T->caprows * 2 : 32;
        if (nc > MAXROWS) nc = MAXROWS;
        struct trow* na = (struct trow*)kmalloc(sizeof(struct trow) * (size_t)nc);
        if (!na) return 0;
        if (T->rows) { memcpy(na, T->rows, sizeof(struct trow) * (size_t)T->nrows); kfree(T->rows); }
        T->rows = na; T->caprows = nc;
    }
    struct trow* r = &T->rows[T->nrows++];
    memset(r, 0, sizeof *r);
    r->tr = tr; r->grp = grp; r->first = T->ncells;
    return 1;
}

static void zeile_lesen(struct tctx* T, struct dom_node* tr, struct dom_node* grp) {
    if (!zeile_neu(T, tr, grp)) return;
    for (struct dom_node* c = lay_kind_erstes(tr); c; c = lay_kind_naechstes(c)) {
        if (c->typ != DOM_ELEMENT || c->stil.display == STYLE_DISPLAY_NONE) continue;
        if (c->stil.position == POS_ABSOLUTE || c->stil.position == POS_FIXED) continue;
        if (zelle_neu(T, c)) T->rows[T->nrows - 1].ncells++;
    }
}

/* Zelle ohne Zeile (direkt in Tabelle oder Zeilengruppe): anonyme Zeile wie in CSS 2.1 17.2.1; aufeinanderfolgende Zellen teilen sie */
static void anonyme_zelle(struct tctx* T, struct dom_node* c, struct dom_node* grp, int* offen) {
    if (!*offen) { if (!zeile_neu(T, 0, grp)) return; *offen = 1; }
    if (zelle_neu(T, c)) T->rows[T->nrows - 1].ncells++;
}
static void gruppe_lesen(struct tctx* T, struct dom_node* grp) {
    int offen = 0;
    for (struct dom_node* c = lay_kind_erstes(grp); c; c = lay_kind_naechstes(c)) {
        if (c->typ != DOM_ELEMENT || c->stil.display == STYLE_DISPLAY_NONE) continue;
        if (ist_zeile(c)) { zeile_lesen(T, c, grp); offen = 0; }
        else if (ist_zelle(c)) anonyme_zelle(T, c, grp, &offen);
    }
}

/* <col>/<colgroup>: Spaltenbreiten (Element bleibt display:none, der Stil ist trotzdem berechnet) */
static void spalten_elemente(struct dom_node* n, struct tctx* T) {
    T->ncolw = 0;
    for (struct dom_node* g = n->erstes_kind; g && T->ncolw < MAXCOLS; g = g->naechstes_geschwister) {
        if (g->typ != DOM_ELEMENT) continue;
        int ist_col = tag_is(g, "col"), ist_grp = tag_is(g, "colgroup");
        if (!ist_col && !ist_grp) continue;
        int hat_cols = 0;
        if (ist_grp) for (struct dom_node* c = g->erstes_kind; c; c = c->naechstes_geschwister) {
            if (c->typ != DOM_ELEMENT || !tag_is(c, "col")) continue;
            hat_cols = 1;
            const char* sp = dom_attribut_holen(c, "span"); int span = sp ? atoi_einfach(sp) : 1; if (span < 1) span = 1;
            struct len w = c->stil.width; if (w.k != LEN_PX) w = g->stil.width;
            for (int k = 0; k < span && T->ncolw < MAXCOLS; k++) T->colw[T->ncolw++] = w;
        }
        if (!hat_cols) {
            const char* sp = dom_attribut_holen(g, "span"); int span = sp ? atoi_einfach(sp) : 1; if (span < 1) span = 1;
            for (int k = 0; k < span && T->ncolw < MAXCOLS; k++) T->colw[T->ncolw++] = g->stil.width;
        }
    }
}

static void tabelle_einsammeln(struct dom_node* n, struct tctx* T) {
    spalten_elemente(n, T);
    /* Kopf, Rumpf, Fuss in dieser Reihenfolge (thead/tfoot bzw. display: table-header-/-footer-group) */
    for (int pass = 0; pass < 3; pass++) {
        int offen = 0;
        for (struct dom_node* c = lay_kind_erstes(n); c; c = lay_kind_naechstes(c)) {
            if (c->typ != DOM_ELEMENT || c->stil.display == STYLE_DISPLAY_NONE) continue;
            if (c->stil.position == POS_ABSOLUTE || c->stil.position == POS_FIXED) continue;
            if (ist_beschriftung(c)) { if (pass == 0 && T->ncaps < 4) T->caps[T->ncaps++] = c; continue; }
            int kopf = tag_is(c, "thead") || c->stil.tab_art == 2, fuss = tag_is(c, "tfoot") || c->stil.tab_art == 3;
            int rang = kopf ? 0 : fuss ? 2 : 1;
            if (rang != pass) continue;
            if (ist_gruppe(c)) { gruppe_lesen(T, c); offen = 0; }
            else if (ist_zeile(c)) { zeile_lesen(T, c, 0); offen = 0; }
            else if (ist_zelle(c)) anonyme_zelle(T, c, 0, &offen);
        }
    }
}

static void tabelle_frei(struct tctx* T) {
    if (T->cells) kfree(T->cells);
    if (T->rows) kfree(T->rows);
    if (T->rh) kfree(T->rh);
}

/* Spaltennummern vergeben, Mindest-/Hoechstbreiten der Spalten bestimmen */
static void spalten_bestimmen(struct dom_node* n, struct tctx* T) {
    const struct style* st = &n->stil;
    T->collapse = st->collapse & 1;
    T->sp = st->tab_spacing * LU;
    int blocked[MAXCOLS + 64];
    memset(blocked, 0, sizeof blocked);
    int ncols = 0, maxb = 0;
    for (int r = 0; r < T->nrows; r++) {
        int col = 0;
        struct trow* row = &T->rows[r];
        for (int k = 0; k < row->ncells; k++) {
            struct tcell* c = &T->cells[row->first + k];
            while (col < MAXCOLS && blocked[col] > 0) col++;
            if (col >= MAXCOLS) { c->c = MAXCOLS - 1; c->cs = 1; continue; }
            if (col + c->cs > MAXCOLS) c->cs = MAXCOLS - col;
            c->r = r; c->c = col;
            if (c->rs > T->nrows - r) c->rs = T->nrows - r;
            for (int j = 0; j < c->cs; j++) blocked[col + j] = c->rs;
            col += c->cs;
            if (T->collapse) for (int s = 0; s < 4; s++) maxb = imax(maxb, LBW(&c->n->stil, s));
        }
        if (col > ncols) ncols = col;
        for (int i = 0; i < MAXCOLS; i++) if (blocked[i] > 0) { blocked[i]--; if (i + 1 > ncols) ncols = i + 1; }
    }
    T->ncols = ncols;
    if (T->collapse) T->sp = -imin(maxb, 8 * LU);
    for (int i = 0; i < ncols; i++) { T->cmin[i] = T->cmax[i] = T->cpct[i] = 0; }
    for (int pass = 1; pass <= 2; pass++) {
        for (int i = 0; i < T->ncells; i++) {
            struct tcell* c = &T->cells[i];
            if ((pass == 1) != (c->cs == 1)) continue;
            if (c->c + c->cs > ncols) continue;
            if (pass == 1 || c->minw == 0) {
                int a, b;
                lay_intr_inhalt(c->n, &a, &b);
                struct boxm m; lay_boxm(&c->n->stil, 0, &m);
                const struct style* cs = &c->n->stil;
                if (cs->width.k == LEN_PX && cs->width.pct == 0 && lu_len_px(&cs->width) > 0) {
                    int w = lay_wert_zu_bb(cs, &m, lu_len_px(&cs->width), 1);
                    b = imax(a, w); a = b;    /* feste Breite: Mindestbreite = max(Inhalt, Breite) (CSS 2.1 17.5.2.2) */
                } else if (cs->width.k == LEN_PX && cs->width.pct > 0 && lu_len_px(&cs->width) == 0) {
                    c->pct = cs->width.pct;
                }
                c->minw = a; c->maxw = imax(a, b);
            }
            if (c->cs == 1) {
                int k = c->c;
                T->cmin[k] = imax(T->cmin[k], c->minw);
                T->cmax[k] = imax(T->cmax[k], c->maxw);
                if (c->pct) T->cpct[k] = imax(T->cpct[k], c->pct);
            } else {
                long smin = 0, smax = 0;
                for (int k = c->c; k < c->c + c->cs; k++) { smin += T->cmin[k]; smax += T->cmax[k]; }
                long gaps = (long)T->sp * (c->cs - 1);
                long needmin = c->minw - gaps - smin, needmax = c->maxw - gaps - smax;
                for (int k = c->c; k < c->c + c->cs; k++) {
                    if (needmin > 0) T->cmin[k] += (int)(needmin / c->cs);
                    if (needmax > 0) T->cmax[k] += (int)(needmax / c->cs);
                    if (T->cmax[k] < T->cmin[k]) T->cmax[k] = T->cmin[k];
                }
            }
        }
    }
    for (int i = 0; i < ncols && i < T->ncolw; i++) {
        const struct len* w = &T->colw[i];
        if (w->k == LEN_PX && !w->pct && lu_len_px(w) > 0) { T->cmin[i] = imax(T->cmin[i], lu_len_px(w)); T->cmax[i] = imax(T->cmax[i], lu_len_px(w)); }
        else if (w->k == LEN_PX && w->pct > 0 && !lu_len_px(w)) T->cpct[i] = imax(T->cpct[i], w->pct);
    }
    for (int i = 0; i < ncols; i++) if (T->cmax[i] < T->cmin[i]) T->cmax[i] = T->cmin[i];
}

static int spacing_total(const struct tctx* T) {
    if (T->ncols <= 0) return 0;
    return T->collapse ? T->sp * (T->ncols - 1) : T->sp * (T->ncols + 1);
}

void table_intrinsic(struct dom_node* n, int* minw, int* maxw) {
    struct tctx* T = (struct tctx*)kmalloc(sizeof *T);
    if (!T) { *minw = *maxw = 0; return; }
    memset(T, 0, sizeof *T);
    tabelle_einsammeln(n, T);
    spalten_bestimmen(n, T);
    long mn = spacing_total(T), mx = mn;
    for (int i = 0; i < T->ncols; i++) { mn += T->cmin[i]; mx += T->cmax[i]; }
    for (int i = 0; i < T->ncaps; i++) {
        int a, b; lay_intrinsic(T->caps[i], &a, &b);
        mn = imax((int)mn, a); mx = imax((int)mx, a);
    }
    *minw = (int)mn; *maxw = (int)mx;
    tabelle_frei(T);
    kfree(T);
}

int table_layout(struct dom_node* n, int cx, int cy, int cw, int chf, int* blout) {
    *blout = -1;
    struct tctx* T = (struct tctx*)kmalloc(sizeof *T);
    if (!T) return chf >= 0 ? chf : 0;
    memset(T, 0, sizeof *T);
    tabelle_einsammeln(n, T);
    spalten_bestimmen(n, T);

    /* Beschriftungen (caption-side: top; die unteren folgen nach den Zeilen) */
    int cap_h = 0;
    for (int i = 0; i < T->ncaps; i++) {
        struct dom_node* c = T->caps[i];
        if (c->stil.caption_unten) continue;
        struct boxm m; lay_boxm(&c->stil, cw, &m);
        lay_box_frei(c, cw, -1, imax(0, cw - m.ml - m.mr), imax(0, cw - m.ml - m.mr), -1);
        lay_verschieben(c, cx + m.ml - c->x, cy + cap_h + m.mt - c->y);
        cap_h += m.mt + c->h + m.mb;
    }
    int ncols = T->ncols;
    if (ncols <= 0 || T->nrows <= 0) {
        int h = cap_h;
        tabelle_frei(T); kfree(T);
        return chf >= 0 ? imax(chf, h) : h;
    }

    /* Spaltenbreiten */
    int sp = T->sp, edge = T->collapse ? 0 : sp;
    int fest = n->stil.table_fixed && n->stil.width.k == LEN_PX;
    if (fest) {
        /* table-layout: fixed (CSS 2.1 17.5.2.1): Breiten aus <col> und der ersten Zeile; der Rest teilt sich den Platz gleich auf */
        int avail = cw - spacing_total(T); if (avail < 0) avail = 0;
        int gesetzt[MAXCOLS]; memset(gesetzt, 0, sizeof gesetzt);
        for (int i = 0; i < ncols && i < T->ncolw; i++) {
            const struct len* w = &T->colw[i];
            if (w->k == LEN_PX && (w->px > 0 || w->pct > 0)) { T->w[i] = imax(0, lay_len(w, avail)); gesetzt[i] = 1; }
        }
        struct trow* r0 = &T->rows[0];
        for (int k = 0; k < r0->ncells; k++) {
            struct tcell* c = &T->cells[r0->first + k];
            const struct style* cs = &c->n->stil;
            if (cs->width.k != LEN_PX || (cs->width.px <= 0 && cs->width.pct <= 0)) continue;
            struct boxm m; lay_boxm(cs, avail, &m);
            int ges = lay_wert_zu_bb(cs, &m, lay_len(&cs->width, avail), 1) - (c->cs - 1) * sp;
            int frei = 0; for (int j = c->c; j < c->c + c->cs && j < ncols; j++) if (!gesetzt[j]) frei++;
            if (!frei) continue;
            int je = imax(0, ges) / c->cs;
            for (int j = c->c; j < c->c + c->cs && j < ncols; j++) if (!gesetzt[j]) { T->w[j] = je; gesetzt[j] = 1; }
        }
        long summe = 0; int offen = 0;
        for (int i = 0; i < ncols; i++) { if (gesetzt[i]) summe += T->w[i]; else offen++; }
        if (offen) { long rest = avail - summe; int je = rest > 0 ? (int)(rest / offen) : 0, uebrig = rest > 0 ? (int)(rest - (long)je * offen) : 0;
            for (int i = 0; i < ncols; i++) if (!gesetzt[i]) { T->w[i] = je + (uebrig > 0 ? 1 : 0); if (uebrig > 0) uebrig--; } }
        else if (summe < avail && summe > 0) {   /* alle Spalten fest, Tabelle breiter: Ueberschuss anteilig */
            long extra = avail - summe, done = 0;
            for (int i = 0; i < ncols; i++) { long add = extra * T->w[i] / summe; T->w[i] += (int)add; done += add; }
            T->w[ncols - 1] += (int)(extra - done);
        }
    } else {
        int avail = cw - spacing_total(T);
        if (avail < 0) avail = 0;
        long pctsum = 0;
        for (int i = 0; i < ncols; i++) pctsum += T->cpct[i];
        int used_pct = 0;
        int is_pct[MAXCOLS];
        memset(is_pct, 0, sizeof is_pct);
        if (pctsum > 0) {
            for (int i = 0; i < ncols; i++) {
                if (!T->cpct[i]) continue;
                long share = pctsum > 1000 ? (long)T->cpct[i] * 1000 / pctsum : T->cpct[i];
                int w = (int)((long)avail * share / 1000);
                T->w[i] = imax(w, T->cmin[i]);
                is_pct[i] = 1; used_pct += T->w[i];
            }
        }
        long smin = 0, smax = 0; int nauto = 0;
        for (int i = 0; i < ncols; i++) if (!is_pct[i]) { smin += T->cmin[i]; smax += T->cmax[i]; nauto++; }
        long space = avail - used_pct;
        if (nauto) {
            if (space >= smax) {
                long extra = space - smax;
                long done = 0; int last = -1;
                for (int i = 0; i < ncols; i++) {
                    if (is_pct[i]) continue;
                    long add = smax > 0 ? extra * T->cmax[i] / smax : extra / nauto;
                    T->w[i] = T->cmax[i] + (int)add; done += add; last = i;
                }
                if (last >= 0) T->w[last] += (int)(extra - done);
            } else if (space <= smin) {
                for (int i = 0; i < ncols; i++) if (!is_pct[i]) T->w[i] = T->cmin[i];
            } else {
                long range = smax - smin, got = space - smin, done = 0; int last = -1;
                for (int i = 0; i < ncols; i++) {
                    if (is_pct[i]) continue;
                    long add = range > 0 ? (long)(T->cmax[i] - T->cmin[i]) * got / range : 0;
                    T->w[i] = T->cmin[i] + (int)add; done += add; last = i;
                }
                if (last >= 0 && range > 0) T->w[last] += (int)(got - done);
            }
        } else if (used_pct < avail && ncols > 0) {
            T->w[ncols - 1] += avail - used_pct;
        }
    }
    int colx[MAXCOLS + 1];
    { int x = edge; for (int i = 0; i < ncols; i++) { colx[i] = x; x += T->w[i] + sp; } }

    /* Zellen anlegen */
    for (int i = 0; i < T->ncells; i++) {
        struct tcell* c = &T->cells[i];
        int cellw = -((c->cs > 1) ? 0 : 0);
        cellw = (c->cs - 1) * sp;
        for (int k = c->c; k < c->c + c->cs && k < ncols; k++) cellw += T->w[k];
        lay_box_frei(c->n, cw, -1, cellw, cellw, -1);
        c->h = c->n->h;
    }
    /* Zeilenhoehen */
    T->rh = (int*)kmalloc(sizeof(int) * (size_t)(T->nrows + 1) * 2);
    if (!T->rh) { tabelle_frei(T); kfree(T); return chf >= 0 ? chf : cap_h; }
    int* rh = T->rh; int* rowy = T->rh + T->nrows + 1;
    for (int r = 0; r < T->nrows; r++) {
        rh[r] = 0;
        struct dom_node* tr = T->rows[r].tr;
        if (tr && lay_definit(&tr->stil.height, -1) && tr->stil.height.pct == 0) rh[r] = imax(0, lu_len_px(&tr->stil.height));
    }
    for (int pass = 1; pass <= 2; pass++) {
        for (int i = 0; i < T->ncells; i++) {
            struct tcell* c = &T->cells[i];
            if ((pass == 1) != (c->rs == 1)) continue;
            if (c->rs == 1) rh[c->r] = imax(rh[c->r], c->h);
            else {
                long sum = (long)sp * (c->rs - 1);
                for (int r = c->r; r < c->r + c->rs; r++) sum += rh[r];
                long need = c->h - sum;
                if (need > 0) for (int r = c->r; r < c->r + c->rs; r++) rh[r] += (int)(need / c->rs);
            }
        }
    }
    long rows_total = (long)sp * (T->nrows - 1) + 2 * edge;
    if (T->collapse) rows_total = (long)sp * (T->nrows - 1);
    for (int r = 0; r < T->nrows; r++) rows_total += rh[r];
    if (chf >= 0 && rows_total + cap_h < chf) {
        long extra = chf - cap_h - rows_total, base = 0, done = 0;
        for (int r = 0; r < T->nrows; r++) base += rh[r];
        for (int r = 0; r < T->nrows; r++) {
            long add = base > 0 ? extra * rh[r] / base : extra / T->nrows;
            rh[r] += (int)add; done += add;
        }
        rh[T->nrows - 1] += (int)(extra - done);
        rows_total = chf - cap_h;
    }
    { int y = cy + cap_h + edge; for (int r = 0; r < T->nrows; r++) { rowy[r] = y; y += rh[r] + sp; } }

    /* Zellen positionieren */
    for (int i = 0; i < T->ncells; i++) {
        struct tcell* c = &T->cells[i];
        struct dom_node* e = c->n;
        int ch = (c->rs - 1) * sp;
        for (int r = c->r; r < c->r + c->rs; r++) ch += rh[r];
        int x = cx + colx[c->c], y = rowy[c->r];
        int extra = ch - e->h;
        lay_verschieben(e, x - e->x, y - e->y);
        if (extra > 0) {
            int off = 0;
            int va = e->stil.valign;
            if (va == VA_MIDDLE) off = extra / 2; else if (va == VA_BOTTOM) off = extra;
            if (off) for (struct dom_node* k = lay_kind_erstes(e); k; k = lay_kind_naechstes(k)) lay_verschieben(k, 0, off);
            e->ch += extra; e->h = ch;
        }
        if (*blout < 0 && e->bl >= 0 && c->r == 0) *blout = e->y + e->bl;
    }
    /* Zeilen und Gruppen: Rechtecke (fuer Hintergruende) */
    int tw = -sp;
    for (int i = 0; i < ncols; i++) tw += T->w[i] + sp;
    for (int r = 0; r < T->nrows; r++) {
        struct trow* row = &T->rows[r];
        if (row->tr) { row->tr->x = cx + edge; row->tr->y = rowy[r]; row->tr->w = tw; row->tr->h = rh[r]; }
        if (row->grp) {
            struct dom_node* g = row->grp;
            if (r == 0 || T->rows[r - 1].grp != g) { g->x = cx + edge; g->y = rowy[r]; g->w = tw; g->h = rh[r]; }
            else g->h = rowy[r] + rh[r] - g->y;
        }
    }
    int h = cap_h + (int)rows_total;
    for (int i = 0; i < T->ncaps; i++) {   /* caption-side: bottom */
        struct dom_node* c = T->caps[i];
        if (!c->stil.caption_unten) continue;
        struct boxm m; lay_boxm(&c->stil, cw, &m);
        lay_box_frei(c, cw, -1, imax(0, cw - m.ml - m.mr), imax(0, cw - m.ml - m.mr), -1);
        lay_verschieben(c, cx + m.ml - c->x, cy + h + m.mt - c->y);
        h += m.mt + c->h + m.mb;
    }
    tabelle_frei(T); kfree(T);
    return chf >= 0 ? chf : h;
}
