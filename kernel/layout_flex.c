/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "layoutint.h"
#include "heap.h"
#include "string.h"

/* Flexbox (CSS Flexible Box Layout): Zeilen/Spalten, Umbruch, flex-grow/-shrink mit Festlegungsschleife,
 * justify-content, align-items/-self/-content, gap, order, automatische Seitenabstaende, Grundlinie. */

struct fi {
    struct dom_node* n;
    struct boxm m;
    int grow, shrink;
    int basis, hyp, minm, maxm, mainsz;
    int cross;
    int ms, me, cs, ce;             /* Seitenabstaende: Hauptachse Anfang/Ende, Querachse Anfang/Ende */
    int a_ms, a_me, a_cs, a_ce;     /* automatisch */
    int line, frozen;
    int pos_m, pos_c;
    int bl;
    int align;
};

/* Ausrichtungswerte auf flex-start/flex-end der Haupt- bzw. Querachse umrechnen (start/end folgen der Schreibrichtung,
   left/right sind physisch; bei *-reverse bzw. wrap-reverse liegen flex-start und start auf verschiedenen Seiten) */
/* rev: Hauptachse laeuft physisch rueckwaerts (row-reverse, column-reverse, row bei direction: rtl);
   lrev: dasselbe relativ zur Schreibrichtung (nur *-reverse) - start/end folgen der Schreibrichtung */
static int flex_haupt(int a, int row, int lrev, int rev) {
    if (a == AL_LEFT || a == AL_RIGHT) { if (!row) a = AL_SSTART; else return (a == AL_LEFT) == !rev ? AL_START : AL_END; }
    if (a == AL_SSTART) return lrev ? AL_END : AL_START;
    if (a == AL_SEND) return lrev ? AL_START : AL_END;
    return a;
}
/* Querachse; crtl: Spalten-Container mit direction: rtl (Querbeginn rechts) */
static int flex_quer(int a, int row, int wrev, int crtl) {
    int sw = wrev ^ crtl;
    if (a == AL_START) return sw ? AL_END : AL_START;
    if (a == AL_END) return sw ? AL_START : AL_END;
    if (a == AL_SSTART) return crtl ? AL_END : AL_START;
    if (a == AL_SEND) return crtl ? AL_START : AL_END;
    if (row && (a == AL_LEFT || a == AL_RIGHT)) return AL_START;
    if (a == AL_LEFT) return AL_START;
    if (a == AL_RIGHT) return AL_END;
    return a;
}

static int ist_container(const struct dom_node* n) {
    int d = n->stil.display;
    return d == STYLE_DISPLAY_FLEX || d == STYLE_DISPLAY_INLINE_FLEX || d == STYLE_DISPLAY_GRID || d == STYLE_DISPLAY_INLINE_GRID ||
           d == STYLE_DISPLAY_TABLE_CELL;
}

void flex_intrinsic(struct dom_node* n, int* minw, int* maxw) {
    const struct style* st = &n->stil;
    int row = st->flex_dir == FD_ROW || st->flex_dir == FD_ROW_REV;
    int wrap = st->flex_wrap != FW_NOWRAP;
    struct kitem* ks = 0;
    int cnt = lay_kinder_sammeln(n, 0, 0, 0, &ks);
    int gap = row ? lay_len(&st->gap_c, 0) : 0;
    if (gap < 0) gap = 0;
    int mn = 0, mx = 0, sm = 0, sx = 0;
    for (int i = 0; i < cnt; i++) {
        lay_kitem_an(&ks[i]);
        int a, b; struct boxm m;
        lay_intrinsic(ks[i].n, &a, &b);
        lay_boxm(&ks[i].n->stil, 0, &m);
        int mm = m.ml + m.mr;
        a += mm; b += mm;
        sm += a + (i ? gap : 0); sx += b + (i ? gap : 0);
        mn = imax(mn, a); mx = imax(mx, b);
        lay_kitem_ab(&ks[i]);
    }
    lay_kinder_frei(ks, cnt);
    if (row) { *maxw = sx; *minw = wrap ? mn : sm; }
    else { *maxw = mx; *minw = mn; }
}

int g_flex_minc = 0, g_flex_maxc = BIG;   /* min-/max-height des Containers (Inhaltsbox), vom Aufrufer gesetzt */
int flex_layout(struct dom_node* n, int cx, int cy, int cw, int chf, int* blout) {
    const struct style* st = &n->stil;
    int minc = g_flex_minc, maxc = g_flex_maxc; g_flex_minc = 0; g_flex_maxc = BIG;
    int row = st->flex_dir == FD_ROW || st->flex_dir == FD_ROW_REV;
    int rev = st->flex_dir == FD_ROW_REV || st->flex_dir == FD_COL_REV;
    int lrev = rev, crtl = !row && st->rtl;
    if (row && st->rtl) rev = !rev;   /* direction: rtl - Hauptbeginn rechts */
    int wrap = st->flex_wrap != FW_NOWRAP, wrev = st->flex_wrap == FW_WRAP_REV;
    int gm = row ? lay_len(&st->gap_c, cw) : lay_len(&st->gap_r, chf >= 0 ? chf : 0);
    int gc = row ? lay_len(&st->gap_r, chf >= 0 ? chf : 0) : lay_len(&st->gap_c, cw);
    if (gm < 0) gm = 0;
    if (gc < 0) gc = 0;
    int avail_main = row ? cw : chf;
    int avail_cross = row ? chf : cw;
    *blout = -1;

    struct kitem* ks = 0;
    int cnt = lay_kinder_sammeln(n, cx, cy, 1, &ks);
    if (cnt <= 0) { lay_kinder_frei(ks, cnt); return chf >= 0 ? chf : 0; }
    struct fi* fi = (struct fi*)kmalloc(sizeof(struct fi) * (size_t)cnt);
    int* lstart = (int*)kmalloc(sizeof(int) * (size_t)(cnt + 1));
    int* lcross = (int*)kmalloc(sizeof(int) * (size_t)(cnt + 1));
    int* loff = (int*)kmalloc(sizeof(int) * (size_t)(cnt + 1));
    if (!fi || !lstart || !lcross || !loff) {
        if (fi) kfree(fi);
        if (lstart) kfree(lstart);
        if (lcross) kfree(lcross);
        if (loff) kfree(loff);
        lay_kinder_frei(ks, cnt);
        return chf >= 0 ? chf : 0;
    }
    memset(fi, 0, sizeof(struct fi) * (size_t)cnt);

    /* 1. Eigenschaften und Ausgangsgroessen */
    for (int i = 0; i < cnt; i++) {
        struct fi* f = &fi[i];
        f->n = ks[i].n;
        lay_kitem_an(&ks[i]);
        const struct style* si = &f->n->stil;
        lay_boxm(si, cw, &f->m);
        f->grow = si->flex_grow; f->shrink = si->flex_shrink;
        f->align = lay_ausrichtung(st, si);
        if (row) { f->ms = f->m.ml; f->me = f->m.mr; f->cs = f->m.mt; f->ce = f->m.mb; f->a_ms = f->m.auto_l; f->a_me = f->m.auto_r; f->a_cs = f->m.auto_t; f->a_ce = f->m.auto_b; }
        else { f->ms = f->m.mt; f->me = f->m.mb; f->cs = f->m.ml; f->ce = f->m.mr; f->a_ms = f->m.auto_t; f->a_me = f->m.auto_b; f->a_cs = f->m.auto_l; f->a_ce = f->m.auto_r; }
        int hx = f->m.pl + f->m.pr + f->m.bl + f->m.br, vx = f->m.pt + f->m.pb + f->m.bt + f->m.bb;
        const struct len* bl = si->flex_basis.k != LEN_AUTO ? &si->flex_basis : (row ? &si->width : &si->height);
        int spec = -1;
        if (lay_definit(bl, avail_main)) spec = lay_wert_zu_bb(si, &f->m, lay_len(bl, avail_main), row);
        int clipped = (f->n->lflags & LF_BESCHNITT) != 0;
        if (row) {
            int a, b, ca, cb;
            lay_intrinsic(f->n, &a, &b);
            lay_intr_inhalt(f->n, &ca, &cb);
            f->basis = spec >= 0 ? spec : b;
            const struct len* mnl = &si->min_w;
            int minspec = lay_definit(mnl, cw) ? lay_wert_zu_bb(si, &f->m, lay_len(mnl, cw), 1) : -1;
            if (minspec >= 0) f->minm = minspec;
            else if (clipped) f->minm = hx;
            else {
                int w = lay_definit(&si->width, cw) ? lay_wert_zu_bb(si, &f->m, lay_len(&si->width, cw), 1) : -1;
                f->minm = w >= 0 ? imin(ca, w) : ca;   /* automatische Mindestgroesse: Inhalt, hoechstens die angegebene Breite (nicht flex-basis) */
            }
            f->maxm = BIG;
            if (si->max_w.k != LEN_NONE && lay_definit(&si->max_w, cw)) f->maxm = lay_wert_zu_bb(si, &f->m, lay_len(&si->max_w, cw), 1);
        } else {
            int fw = -1;
            if (!lay_definit(&si->width, cw) && f->align == AL_STRETCH && !f->a_cs && !f->a_ce) fw = imax(0, cw - f->cs - f->ce);
            lay_box_frei(f->n, cw, chf, imax(0, cw - f->cs - f->ce), fw, -1);
            int nat = f->n->h;
            f->basis = spec >= 0 ? spec : nat;
            int minspec = lay_definit(&si->min_h, chf) ? lay_wert_zu_bb(si, &f->m, lay_len(&si->min_h, chf), 0) : -1;
            if (minspec >= 0) f->minm = minspec;
            else if (clipped) f->minm = vx;
            else {
                int hh = lay_definit(&si->height, chf) ? lay_wert_zu_bb(si, &f->m, lay_len(&si->height, chf), 0) : -1;
                f->minm = hh >= 0 ? imin(nat, hh) : nat;
            }
            f->maxm = BIG;
            if (si->max_h.k != LEN_NONE && lay_definit(&si->max_h, chf)) f->maxm = lay_wert_zu_bb(si, &f->m, lay_len(&si->max_h, chf), 0);
        }
        if (f->maxm < f->minm) f->maxm = f->minm;
        f->hyp = imin(imax(f->basis, f->minm), f->maxm);
    }

    /* 2. Zeilen bilden */
    int nlines = 0;
    {
        int sum = 0, in = 0;
        for (int i = 0; i < cnt; i++) {
            int outer = fi[i].hyp + fi[i].ms + fi[i].me;
            if (wrap && avail_main >= 0 && in > 0 && sum + gm + outer > avail_main) { nlines++; sum = 0; in = 0; }
            if (in == 0) lstart[nlines] = i;
            fi[i].line = nlines;
            sum += (in ? gm : 0) + outer; in++;
        }
        nlines++;
        lstart[nlines] = cnt;
    }

    /* 3. biegsame Laengen aufloesen */
    for (int L = 0; L < nlines; L++) {
        int a = lstart[L], b = lstart[L + 1], c = b - a;
        if (avail_main < 0) { for (int i = a; i < b; i++) fi[i].mainsz = fi[i].hyp; continue; }
        long sum_hyp = 0;
        for (int i = a; i < b; i++) sum_hyp += fi[i].hyp + fi[i].ms + fi[i].me;
        sum_hyp += (long)gm * (c - 1);
        int growing = sum_hyp < avail_main;
        for (int i = a; i < b; i++) {
            struct fi* f = &fi[i];
            int factor = growing ? f->grow : f->shrink;
            f->frozen = 0;
            if (factor == 0 || (growing ? f->basis > f->hyp : f->basis < f->hyp)) { f->frozen = 1; f->mainsz = f->hyp; }
        }
        for (int iter = 0; iter <= c; iter++) {
            long used = (long)gm * (c - 1);
            int unfrozen = 0;
            long sumg = 0, sums = 0;
            for (int i = a; i < b; i++) {
                struct fi* f = &fi[i];
                used += f->ms + f->me + (f->frozen ? f->mainsz : f->basis);
                if (!f->frozen) { unfrozen++; sumg += f->grow; sums += (long)f->shrink * f->basis; }
            }
            if (!unfrozen) break;
            long freesp = avail_main - used;
            if (growing && sumg < 100) freesp = freesp * sumg / 100;
            long viol = 0;
            for (int i = a; i < b; i++) {
                struct fi* f = &fi[i];
                if (f->frozen) continue;
                long t = f->basis;
                if (growing) { if (sumg > 0) t += freesp * f->grow / sumg; }
                else if (sums > 0) t += freesp * ((long)f->shrink * f->basis) / sums;
                if (t < 0) t = 0;
                long cl = t < f->minm ? f->minm : t > f->maxm ? f->maxm : t;
                viol += cl - t;
                f->mainsz = (int)cl;
                f->pos_c = (int)(cl - t);        /* Zwischenspeicher: Abweichung */
            }
            for (int i = a; i < b; i++) {
                struct fi* f = &fi[i];
                if (f->frozen) continue;
                if (viol == 0 || (viol > 0 && f->pos_c > 0) || (viol < 0 && f->pos_c < 0)) f->frozen = 1;
                f->pos_c = 0;
            }
            if (viol == 0) break;
        }
        for (int i = a; i < b; i++) fi[i].pos_c = 0;
    }

    /* 4. endgueltige Boxen und Quermasse */
    for (int i = 0; i < cnt; i++) {
        struct fi* f = &fi[i];
        if (row) {
            lay_box_frei(f->n, cw, chf, imax(0, cw - f->ms - f->me), f->mainsz, -1);
            f->cross = f->n->h;
        } else {
            int fw = -1;
            if (!lay_definit(&f->n->stil.width, cw) && f->align == AL_STRETCH && !f->a_cs && !f->a_ce) fw = imax(0, cw - f->cs - f->ce);
            lay_box_frei(f->n, cw, chf, imax(0, cw - f->cs - f->ce), fw, f->mainsz);
            f->cross = f->n->w;
        }
        f->bl = (row && f->n->bl >= 0) ? f->n->bl : -1;
    }

    /* 5. Zeilenhoehen (Quermass) */
    int total_cross = 0;
    for (int L = 0; L < nlines; L++) {
        int a = lstart[L], b = lstart[L + 1];
        int mx = 0, above = 0, below = 0, hasbl = 0;
        for (int i = a; i < b; i++) {
            struct fi* f = &fi[i];
            int outer = f->cross + f->cs + f->ce;
            if (row && f->align == AL_BASELINE) {
                int up = f->cs + (f->bl >= 0 ? f->bl : f->cross);
                above = imax(above, up); below = imax(below, outer - up); hasbl = 1;
            } else mx = imax(mx, outer);
        }
        if (hasbl) mx = imax(mx, above + below);
        lcross[L] = mx;
        total_cross += mx;
        loff[L] = above;
    }
    if (nlines == 1 && avail_cross >= 0 && !wrap) { total_cross = avail_cross; lcross[0] = avail_cross; }
    else if (nlines == 1 && avail_cross >= 0) { lcross[0] = avail_cross; total_cross = avail_cross; }
    else if (nlines == 1 && row && avail_cross < 0) {   /* einzeilig, Hoehe auto: Zeile = Inhalt, begrenzt durch min-/max-height des Containers (Chromium) */
        int c = imin(imax(lcross[0], minc), maxc); if (c != lcross[0]) { lcross[0] = c; total_cross = c; }
    }
    total_cross += gc * (nlines - 1);

    /* align-content bei mehreren Zeilen */
    int cstart = 0, cextra = 0;
    if (nlines > 1 && avail_cross >= 0) {
        int fr = avail_cross - total_cross;
        int ac = flex_quer(st->align_content, row, wrev, crtl);
        if (fr < 0) {   /* zu wenig Platz: end/center ueberlaufen am Anfang bzw. beidseitig (Chromium), between faellt auf start zurueck */
            if (ac == AL_END) cstart = fr; else if (ac == AL_CENTER) cstart = fr / 2;
        }
        if (fr > 0) {
            if (ac == AL_NORMAL || ac == AL_STRETCH || ac == AL_AUTO) { int each = fr / nlines; for (int L = 0; L < nlines; L++) lcross[L] += each; }
            else if (ac == AL_END) cstart = fr;
            else if (ac == AL_CENTER) cstart = fr / 2;
            else if (ac == AL_BETWEEN) cextra = nlines > 1 ? fr / (nlines - 1) : 0;
            else if (ac == AL_AROUND) { cextra = fr / nlines; cstart = cextra / 2; }
            else if (ac == AL_EVENLY) { cextra = fr / (nlines + 1); cstart = cextra; }
        }
    }

    /* 6. Positionen */
    int cross_pos = cstart;
    int main_used_max = 0;
    for (int Lr = 0; Lr < nlines; Lr++) {
        int L = wrev ? nlines - 1 - Lr : Lr;
        int a = lstart[L], b = lstart[L + 1], c = b - a;
        long used = (long)gm * (c - 1);
        int autos = 0;
        for (int i = a; i < b; i++) { used += fi[i].mainsz + fi[i].ms + fi[i].me; autos += fi[i].a_ms + fi[i].a_me; }
        long freesp = avail_main >= 0 ? avail_main - used : 0;
        int off = 0, extra = 0;
        if (autos && freesp > 0) {
            int per = (int)(freesp / autos);
            for (int i = a; i < b; i++) { if (fi[i].a_ms) fi[i].ms += per; if (fi[i].a_me) fi[i].me += per; }
            freesp = 0;
        } else if (freesp > 0) {
            int jc = flex_haupt(st->justify, row, lrev, rev);
            if (jc == AL_END) off = (int)freesp;
            else if (jc == AL_CENTER) off = (int)(freesp / 2);
            else if (jc == AL_BETWEEN) extra = c > 1 ? (int)(freesp / (c - 1)) : 0;
            else if (jc == AL_AROUND) { extra = (int)(freesp / c); off = extra / 2; }
            else if (jc == AL_EVENLY) { extra = (int)(freesp / (c + 1)); off = extra; }
            else if (jc == AL_STRETCH && 0) { }
        } else if (freesp < 0 && !autos) {
            int jc = flex_haupt(st->justify, row, lrev, rev);
            if (jc == AL_END) off = (int)freesp;
            else if (jc == AL_CENTER) off = (int)(freesp / 2);   /* space-around/-evenly: "safe center" -> Anfang */
        }
        int x = off;
        for (int i = a; i < b; i++) {
            struct fi* f = &fi[i];
            int outer = f->mainsz + f->ms + f->me;
            f->pos_m = x;
            x += outer + gm + extra;
        }
        if ((long)(x - gm - extra) > main_used_max) main_used_max = x - gm - extra;
        int lc = lcross[L];
        int loffset = cross_pos;
        /* Quer-Ausrichtung */
        for (int i = a; i < b; i++) {
            struct fi* f = &fi[i];
            const struct style* si = &f->n->stil;
            int outer = f->cross + f->cs + f->ce;
            int free_c = lc - outer;
            int cs_eff = f->cs, off_c = 0;
            int cross_auto = row ? !lay_definit(&si->height, chf) : !lay_definit(&si->width, cw);
            if ((f->a_cs || f->a_ce) && free_c > 0) {
                if (f->a_cs && f->a_ce) { cs_eff += free_c / 2; }
                else if (f->a_cs) cs_eff += free_c;
            } else if (f->align == AL_STRETCH && cross_auto && !(si->aspect_w > 0)) {
                int target = lc - f->cs - f->ce;
                if (row && target > f->cross && !lay_ist_ersatz(f->n)) {
                    if (ist_container(f->n)) lay_box_frei(f->n, cw, chf, imax(0, cw - f->ms - f->me), f->mainsz, target);
                    else { f->n->h = target; f->n->ch += target - f->cross; }
                    f->cross = target;
                }
            } else if (flex_quer(f->align, row, wrev, crtl) == AL_END) off_c = free_c;
            else if (f->align == AL_CENTER) off_c = free_c / 2;
            else if (f->align == AL_BASELINE && row) off_c = loff[L] - (f->cs + (f->bl >= 0 ? f->bl : f->cross));
            f->pos_c = loffset + off_c + cs_eff;
            (void)cs_eff;
        }
        cross_pos += lc + gc + cextra;
    }

    /* 7. an Ort und Stelle schieben */
    int main_total = avail_main >= 0 ? avail_main : main_used_max;
    for (int i = 0; i < cnt; i++) {
        struct fi* f = &fi[i];
        int outer = f->mainsz + f->ms + f->me;
        int pm = rev ? main_total - f->pos_m - outer : f->pos_m;
        int pc = f->pos_c;
        int x, y;
        if (row) { x = cx + pm + f->ms; y = cy + pc; }
        else { x = cx + pc; y = cy + pm + f->ms; }
        lay_verschieben(f->n, x - f->n->x, y - f->n->y);
        lay_relativ(f->n, cw, chf);
    }
    if (nlines > 0 && cnt > 0) {
        struct fi* f0 = &fi[wrev ? lstart[nlines - 1] : 0];
        if (row && f0->n->bl >= 0) *blout = f0->n->y + f0->n->bl;
        else if (!row) *blout = f0->n->bl >= 0 ? f0->n->y + f0->n->bl : -1;
    }

    for (int i = 0; i < cnt; i++) lay_kitem_ab(&ks[i]);
    int result;
    if (row) result = chf >= 0 ? chf : total_cross;
    else result = chf >= 0 ? chf : main_used_max;
    kfree(fi); kfree(lstart); kfree(lcross); kfree(loff);
    lay_kinder_frei(ks, cnt);
    return result;
}
