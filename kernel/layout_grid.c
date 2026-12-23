/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "layoutint.h"
#include "cssint.h"
#include "heap.h"
#include "string.h"

/* CSS Grid: explizite Spuren (px, %, fr, auto, minmax, repeat inkl. auto-fill/-fit), benannte Bereiche,
 * automatische Platzierung (zeilen- oder spaltenweise), Spurgroessen aus Inhalten, Ausrichtung in den Zellen. */

enum { T_PX = 1, T_FR, T_AUTO, T_MINC, T_MAXC };
#define SPUR_MAX 200
#define AREA_MAX 40

struct trk { uint8_t mink, maxk; int minv, maxv; int base, limit, size; };
struct area { char name[24]; int r0, c0, r1, c1; };       /* Linien, 1-basiert, Ende exklusiv */
struct gitem {
    struct dom_node* n;
    struct boxm m;
    int r0, c0, rs, cs;          /* Platzierung, 0-basiert; r0/c0 = -1: automatisch */
    int rdef, cdef;
    int w, h;                    /* natuerliche Masse (Rahmenbox) */
    int minw, maxw;
};

static int sncmp(const char* a, const char* b, size_t n) { for (size_t i = 0; i < n; i++) { if (a[i] != b[i]) return (unsigned char)a[i] - (unsigned char)b[i]; if (!a[i]) return 0; } return 0; }

static int ws(char c) { return c == ' ' || c == '\t' || c == '\n'; }

static int tok_next(const char** ps, const char** ts, int* tl) {
    const char* p = *ps;
    while (*p && ws(*p)) p++;
    if (!*p) { *ps = p; return 0; }
    const char* s = p;
    if (*p == '[') { while (*p && *p != ']') p++; if (*p) p++; }
    else { int d = 0; while (*p && (d > 0 || !ws(*p))) { if (*p == '(') d++; else if (*p == ')') d--; p++; } }
    *ts = s; *tl = (int)(p - s); *ps = p;
    return 1;
}

static int praefix(const char* s, int l, const char* w) {
    int n = (int)strlen(w);
    return l >= n && css_ci_gleich(s, n, w);
}

static void groesse_lesen(const char* s, int l, int avail, const struct style* st, uint8_t* k, int* v) {
    *k = T_AUTO; *v = 0;
    if (l >= 2 && (s[l - 1] == 'r' || s[l - 1] == 'R') && (s[l - 2] == 'f' || s[l - 2] == 'F')) {
        int x = 0;
        if (css_zahl1000(s, s + l - 2, &x) > 0) { *k = T_FR; *v = x; return; }
    }
    if (l == 4 && css_ci_gleich(s, 4, "auto")) return;
    if (l == 11 && css_ci_gleich(s, 11, "min-content")) { *k = T_MINC; return; }
    if (l == 11 && css_ci_gleich(s, 11, "max-content")) { *k = T_MAXC; return; }
    struct vctx cx; memset(&cx, 0, sizeof cx);
    cx.font_px = st->font_px > 0 ? st->font_px : 16; cx.root_px = 16; cx.vw = lay_vw; cx.vh = lay_vh;
    struct len len;
    if (css_laenge(s, s + l, &cx, &len) > 0 && len.k == LEN_PX) {
        if (len.pct && avail < 0) { *k = T_AUTO; return; }
        *k = T_PX; *v = lay_len(&len, avail < 0 ? 0 : avail);
        if (*v < 0) *v = 0;
    }
}

static void spur_aus_text(struct trk* t, const char* s, int l, int avail, const struct style* st) {
    memset(t, 0, sizeof *t);
    if (praefix(s, l, "minmax(")) {
        const char* p = s + 7; int d = 0; const char* c = 0;
        for (; p < s + l; p++) { if (*p == '(') d++; else if (*p == ')') { if (d == 0) break; d--; } else if (*p == ',' && d == 0 && !c) c = p; }
        if (c) {
            const char* a = s + 7; int al = (int)(c - a);
            while (al > 0 && ws(a[al - 1])) al--;
            while (al > 0 && ws(*a)) { a++; al--; }
            const char* b = c + 1; int bl = (int)(p - b);
            while (bl > 0 && ws(*b)) { b++; bl--; }
            while (bl > 0 && ws(b[bl - 1])) bl--;
            groesse_lesen(a, al, avail, st, &t->mink, &t->minv);
            groesse_lesen(b, bl, avail, st, &t->maxk, &t->maxv);
            if (t->mink == T_FR) t->mink = T_AUTO;
            return;
        }
    }
    if (praefix(s, l, "fit-content(")) {
        t->mink = T_AUTO;
        groesse_lesen(s + 12, l - 13, avail, st, &t->maxk, &t->maxv);
        if (t->maxk != T_PX) t->maxk = T_MAXC;
        return;
    }
    uint8_t k; int v;
    groesse_lesen(s, l, avail, st, &k, &v);
    if (k == T_FR) { t->mink = T_AUTO; t->maxk = T_FR; t->maxv = v; }
    else if (k == T_PX) { t->mink = t->maxk = T_PX; t->minv = t->maxv = v; }
    else { t->mink = t->maxk = k; }
}

/* Spurenliste lesen; Rueckgabe: Anzahl. auto_rep: Eintrag eines auto-fill/-fit (Anzahl wird nach Platz bestimmt) */
static int spuren_lesen(const char* s, struct trk* out, int cap, int avail, int gap, const struct style* st, int tiefe) {
    int n = 0;
    if (!s) return 0;
    const char* p = s; const char* ts; int tl;
    while (tok_next(&p, &ts, &tl)) {
        if (ts[0] == '[') continue;
        if (praefix(ts, tl, "repeat(") && tiefe < 2) {
            const char* q = ts + 7; const char* e = ts + tl - 1;
            const char* c = q; while (c < e && *c != ',') c++;
            char inner[256];
            int il = (int)(e - (c + 1));
            if (c >= e || il <= 0 || il >= (int)sizeof inner) continue;
            memcpy(inner, c + 1, (size_t)il); inner[il] = 0;
            struct trk tmp[40];
            int cnt = spuren_lesen(inner, tmp, 40, avail, gap, st, tiefe + 1);
            int rep = 1;
            while (q < c && ws(*q)) q++;
            if (praefix(q, (int)(c - q), "auto-fill") || praefix(q, (int)(c - q), "auto-fit")) {
                int one = 0;
                for (int i = 0; i < cnt; i++) one += tmp[i].mink == T_PX ? tmp[i].minv : tmp[i].maxk == T_PX ? tmp[i].maxv : 0;
                one += gap * cnt;
                if (avail >= 0 && one > 0) rep = imax(1, (avail + gap) / one);
                else rep = 1;
            } else {
                int x = 0; css_zahl1000(q, c, &x); rep = x / 1000;
            }
            if (rep < 1) rep = 1;
            for (int r = 0; r < rep && n + cnt <= cap; r++) for (int i = 0; i < cnt; i++) out[n++] = tmp[i];
            continue;
        }
        if (n < cap) spur_aus_text(&out[n++], ts, tl, avail, st);
    }
    return n;
}

static int zahl_lesen(const char** pp, int* out) {
    const char* p = *pp;
    while (ws(*p)) p++;
    int neg = 0;
    if (*p == '-') { neg = 1; p++; } else if (*p == '+') p++;
    if (*p < '0' || *p > '9') return 0;
    int x = 0;
    while (*p >= '0' && *p <= '9') { x = x * 10 + (*p - '0'); p++; }
    *out = neg ? -x : x; *pp = p;
    return 1;
}

static int bereich_finden(const struct area* a, int na, const char* s, int l) {
    for (int i = 0; i < na; i++) if ((int)strlen(a[i].name) == l && !sncmp(a[i].name, s, (size_t)l)) return i;
    return -1;
}

/* "start / ende": liefert Linie (0 = auto) und Spannweite. horiz: 1 = Spalten */
static void linie_lesen(const char* s, int ncount, const struct area* ar, int na, int horiz, int* start, int* span) {
    *start = 0; *span = 1;
    if (!s) return;
    const char* sl = strchr(s, '/');
    int e1 = sl ? (int)(sl - s) : (int)strlen(s);
    int a_line = 0, a_span = 0, b_line = 0, b_span = 0, a_name = -1, b_name = -1;
    const char* parts[2] = { s, sl ? sl + 1 : 0 };
    int lens[2] = { e1, sl ? (int)strlen(sl + 1) : 0 };
    for (int k = 0; k < 2; k++) {
        if (!parts[k]) continue;
        const char* p = parts[k]; const char* e = p + lens[k];
        int line = 0, spn = 0, name = -1;
        while (p < e) {
            while (p < e && ws(*p)) p++;
            if (p >= e) break;
            if (praefix(p, (int)(e - p), "span")) {
                p += 4; int x = 1; const char* q = p; if (zahl_lesen(&q, &x)) p = q; else { /* span name */ while (p < e && !ws(*p)) p++; }
                spn = x < 1 ? 1 : x;
            } else if ((*p >= '0' && *p <= '9') || *p == '-') {
                int x = 0; const char* q = p; if (zahl_lesen(&q, &x)) { line = x; p = q; } else p++;
            } else if (praefix(p, (int)(e - p), "auto")) { p += 4; }
            else {
                const char* q = p; while (q < e && !ws(*q)) q++;
                name = bereich_finden(ar, na, p, (int)(q - p));
                p = q;
            }
        }
        if (k == 0) { a_line = line; a_span = spn; a_name = name; } else { b_line = line; b_span = spn; b_name = name; }
    }
    if (a_name >= 0 && !a_line) a_line = horiz ? ar[a_name].c0 : ar[a_name].r0;
    if (b_name >= 0 && !b_line) b_line = horiz ? ar[b_name].c1 : ar[b_name].r1;
    else if (a_name >= 0 && !sl) b_line = horiz ? ar[a_name].c1 : ar[a_name].r1;
    if (a_line < 0) a_line = ncount + 2 + a_line;
    if (b_line < 0) b_line = ncount + 2 + b_line;
    if (a_line && b_line) { if (b_line < a_line) { int t = a_line; a_line = b_line; b_line = t; } *start = a_line; *span = imax(1, b_line - a_line); }
    else if (a_line) { *start = a_line; *span = b_span ? b_span : a_span ? a_span : 1; }
    else if (b_line) { int sp = a_span ? a_span : b_span ? b_span : 1; *start = imax(1, b_line - sp); *span = sp; }
    else { *start = 0; *span = a_span ? a_span : b_span ? b_span : 1; }
}

static int bereiche_lesen(const char* s, struct area* out) {
    int na = 0;
    if (!s) return 0;
    int row = 0;
    const char* p = s;
    while (*p) {
        const char* e = strchr(p, '|');
        if (!e) e = p + strlen(p);
        int col = 0;
        const char* q = p;
        while (q < e) {
            while (q < e && ws(*q)) q++;
            if (q >= e) break;
            const char* t = q;
            while (q < e && !ws(*q)) q++;
            int l = (int)(q - t);
            if (!(l == 1 && *t == '.')) {
                int idx = -1;
                for (int i = 0; i < na; i++) if ((int)strlen(out[i].name) == l && !sncmp(out[i].name, t, (size_t)l)) { idx = i; break; }
                if (idx < 0 && na < AREA_MAX && l < 24) {
                    idx = na++;
                    memcpy(out[idx].name, t, (size_t)l); out[idx].name[l] = 0;
                    out[idx].r0 = row + 1; out[idx].c0 = col + 1; out[idx].r1 = row + 2; out[idx].c1 = col + 2;
                } else if (idx >= 0) {
                    out[idx].r1 = row + 2; out[idx].c1 = imax(out[idx].c1, col + 2);
                }
            }
            col++;
        }
        row++;
        p = *e ? e + 1 : e;
    }
    return na;
}

/* ─── Spurgroessen ─── */

static void spuren_vorbereiten(struct trk* t, int n) {
    for (int i = 0; i < n; i++) {
        t[i].base = t[i].mink == T_PX ? t[i].minv : 0;
        t[i].limit = t[i].maxk == T_PX ? t[i].maxv : (t[i].maxk == T_FR ? 0 : 0);
        if (t[i].mink == T_PX && t[i].maxk == T_PX) t[i].limit = t[i].maxv;
        if (t[i].maxk == T_PX && t[i].limit < t[i].base) t[i].limit = t[i].base;
        t[i].size = 0;
    }
}

static void beitrag(struct trk* t, int a, int span, int gap, int mn, int mx) {
    if (span == 1) {
        struct trk* k = &t[a];
        if (k->mink == T_AUTO || k->mink == T_MINC) k->base = imax(k->base, mn);
        else if (k->mink == T_MAXC) k->base = imax(k->base, mx);
        if (k->maxk == T_AUTO || k->maxk == T_MAXC) k->limit = imax(k->limit, mx);
        else if (k->maxk == T_MINC) k->limit = imax(k->limit, mn);
        else if (k->maxk == T_FR) k->limit = imax(k->limit, mx);
        return;
    }
    int flex = 0;
    long sumb = 0, suml = 0;
    for (int i = a; i < a + span; i++) { if (t[i].mink != T_PX) flex++; sumb += t[i].base; suml += t[i].limit; }
    sumb += (long)gap * (span - 1); suml += (long)gap * (span - 1);
    if (!flex) return;
    long needb = mn - sumb, needl = mx - suml;
    for (int i = a; i < a + span; i++) {
        if (t[i].mink == T_PX) continue;
        if (needb > 0) t[i].base += (int)(needb / flex);
        if (needl > 0 && t[i].maxk != T_PX) t[i].limit += (int)(needl / flex);
    }
}

static void spuren_loesen(struct trk* t, int n, int avail, int gap, int stretch_auto) {
    long gaps = (long)gap * (n > 0 ? n - 1 : 0);
    for (int i = 0; i < n; i++) {
        if (t[i].maxk != T_FR && t[i].limit < t[i].base) t[i].limit = t[i].base;
        t[i].size = t[i].base;
    }
    if (avail < 0) {
        for (int i = 0; i < n; i++) {
            if (t[i].maxk == T_FR) t[i].size = imax(t[i].base, t[i].limit);
            else t[i].size = imax(t[i].base, t[i].maxk == T_PX ? t[i].maxv : t[i].limit);
        }
        return;
    }
    long sum = gaps;
    for (int i = 0; i < n; i++) sum += t[i].size;
    long freesp = avail - sum;
    int has_fr = 0;
    for (int i = 0; i < n; i++) if (t[i].maxk == T_FR) has_fr = 1;
    /* Spuren bis zu ihrem Wachstumslimit vergroessern */
    if (freesp > 0 && !has_fr) {
        for (int iter = 0; iter < 8 && freesp > 0; iter++) {
            int cnt = 0;
            for (int i = 0; i < n; i++) if (t[i].maxk != T_FR && t[i].size < t[i].limit) cnt++;
            if (!cnt) break;
            long each = freesp / cnt; if (each < 1) each = 1;
            for (int i = 0; i < n && freesp > 0; i++) {
                if (t[i].maxk == T_FR || t[i].size >= t[i].limit) continue;
                long add = imin((int)each, t[i].limit - t[i].size);
                if (add > freesp) add = freesp;
                t[i].size += (int)add; freesp -= add;
            }
        }
    }
    if (has_fr) {
        int fixed[SPUR_MAX]; for (int i = 0; i < n; i++) fixed[i] = t[i].maxk != T_FR;
        long hyp1000 = 0;
        for (int iter = 0; iter < n + 1; iter++) {
            long left = avail - gaps, fsum = 0;
            for (int i = 0; i < n; i++) { if (fixed[i]) left -= t[i].size; else fsum += t[i].maxv; }
            if (fsum <= 0) break;
            if (fsum < 1000) fsum = 1000;
            hyp1000 = left > 0 ? left * 1000 / fsum : 0;
            int changed = 0;
            for (int i = 0; i < n; i++) {
                if (fixed[i]) continue;
                long want = hyp1000 * t[i].maxv / 1000;
                if (want < t[i].base) { fixed[i] = 1; t[i].size = t[i].base; changed = 1; }
            }
            if (!changed) break;
        }
        for (int i = 0; i < n; i++) if (!fixed[i]) t[i].size = (int)(hyp1000 * t[i].maxv / 1000);
    } else if (freesp > 0 && stretch_auto) {
        int cnt = 0;
        for (int i = 0; i < n; i++) if (t[i].maxk == T_AUTO) cnt++;
        if (cnt) { int each = (int)(freesp / cnt); for (int i = 0; i < n; i++) if (t[i].maxk == T_AUTO) t[i].size += each; }
    }
}

/* ─── Vorbereitung ─── */

struct gctx {
    struct trk cols[SPUR_MAX], rows[SPUR_MAX];
    int ncols, nrows, ncols_expl, nrows_expl;
    struct area areas[AREA_MAX]; int nareas;
    struct kitem* ks; int cnt;
    struct gitem* gi;
    uint8_t* occ; int occ_rows;
    int gc, gr;
};

static int belegt(struct gctx* g, int r, int c, int rs, int cs) {
    for (int i = r; i < r + rs; i++) for (int j = c; j < c + cs; j++) {
        if (i >= g->occ_rows) return 0;
        if (g->occ[i * g->ncols + j]) return 1;
    }
    return 0;
}
static void belegen(struct gctx* g, int r, int c, int rs, int cs) {
    for (int i = r; i < r + rs && i < g->occ_rows; i++) for (int j = c; j < c + cs; j++) g->occ[i * g->ncols + j] = 1;
}

static void grid_frei(struct gctx* g) {
    if (g->ks) { for (int i = 0; i < g->cnt; i++) lay_kitem_ab(&g->ks[i]); lay_kinder_frei(g->ks, g->cnt); }
    if (g->gi) kfree(g->gi);
    if (g->occ) kfree(g->occ);
    kfree(g);
}

static struct gctx* grid_vorbereiten(struct dom_node* n, int cx, int cy, int cw, int chf, int reg, int avail_c, int avail_r) {
    const struct style* st = &n->stil;
    struct gctx* g = (struct gctx*)kmalloc(sizeof *g);
    if (!g) return 0;
    memset(g, 0, sizeof *g);
    g->gc = imax(0, lay_len(&st->gap_c, cw));
    g->gr = imax(0, lay_len(&st->gap_r, chf >= 0 ? chf : 0));
    g->ncols_expl = spuren_lesen(st->grid_cols, g->cols, SPUR_MAX, avail_c, g->gc, st, 0);
    g->nrows_expl = spuren_lesen(st->grid_rows, g->rows, SPUR_MAX, avail_r, g->gr, st, 0);
    g->nareas = bereiche_lesen(st->grid_areas, g->areas);
    for (int i = 0; i < g->nareas; i++) {
        g->ncols_expl = imax(g->ncols_expl, g->areas[i].c1 - 1);
        g->nrows_expl = imax(g->nrows_expl, g->areas[i].r1 - 1);
    }
    /* Spuren nach Bereichsnamen auffuellen */
    for (int i = 0; i < g->ncols_expl; i++) if (!g->cols[i].mink && !g->cols[i].maxk) { g->cols[i].mink = g->cols[i].maxk = T_AUTO; }
    for (int i = 0; i < g->nrows_expl; i++) if (!g->rows[i].mink && !g->rows[i].maxk) { g->rows[i].mink = g->rows[i].maxk = T_AUTO; }
    g->cnt = lay_kinder_sammeln(n, cx, cy, reg, &g->ks);
    g->gi = (struct gitem*)kmalloc(sizeof(struct gitem) * (size_t)(g->cnt + 1));
    if (!g->gi) { g->cnt = 0; }
    int flow_col = st->grid_flow_col;
    /* Positionen lesen */
    int maxc = imax(1, g->ncols_expl), maxr = imax(1, g->nrows_expl);
    for (int i = 0; i < g->cnt; i++) {
        struct gitem* it = &g->gi[i];
        memset(it, 0, sizeof *it);
        lay_kitem_an(&g->ks[i]);
        it->n = g->ks[i].n;
        const struct style* si = &it->n->stil;
        lay_boxm(si, cw, &it->m);
        int cs0, csp, rs0, rsp;
        const char* gcs = si->grid_col; const char* grs = si->grid_row;
        if (si->grid_area && !strchr(si->grid_area, '/')) {
            const char* a = si->grid_area; while (ws(*a)) a++;
            int l = (int)strlen(a); while (l > 0 && ws(a[l - 1])) l--;
            int ai = bereich_finden(g->areas, g->nareas, a, l);
            if (ai >= 0) { cs0 = g->areas[ai].c0; csp = g->areas[ai].c1 - g->areas[ai].c0; rs0 = g->areas[ai].r0; rsp = g->areas[ai].r1 - g->areas[ai].r0; goto platz; }
        } else if (si->grid_area) {
            /* r1 / c1 / r2 / c2 */
            const char* p = si->grid_area; int v[4] = { 0, 0, 0, 0 }, k = 0;
            while (*p && k < 4) {
                while (ws(*p)) p++;
                int x = 0; const char* q = p;
                if (zahl_lesen(&q, &x)) { v[k++] = x; p = q; } else { while (*p && *p != '/') p++; k++; }
                while (ws(*p)) p++;
                if (*p == '/') p++;
            }
            rs0 = v[0]; cs0 = v[1]; rsp = v[2] > v[0] ? v[2] - v[0] : 1; csp = v[3] > v[1] ? v[3] - v[1] : 1;
            goto platz;
        }
        linie_lesen(gcs, imax(g->ncols_expl, 1), g->areas, g->nareas, 1, &cs0, &csp);
        linie_lesen(grs, imax(g->nrows_expl, 1), g->areas, g->nareas, 0, &rs0, &rsp);
    platz:
        it->c0 = cs0 > 0 ? cs0 - 1 : -1; it->cs = imax(1, csp);
        it->r0 = rs0 > 0 ? rs0 - 1 : -1; it->rs = imax(1, rsp);
        if (it->cs > 60) it->cs = 60;
        if (it->rs > 100) it->rs = 100;
        if (it->c0 >= 0) maxc = imax(maxc, it->c0 + it->cs);
        if (it->r0 >= 0) maxr = imax(maxr, it->r0 + it->rs);
        if (!flow_col && it->c0 < 0) maxc = imax(maxc, it->cs);
        if (flow_col && it->r0 < 0) maxr = imax(maxr, it->rs);
    }
    if (maxc > 64) maxc = 64;
    g->ncols = maxc;
    int rows_cap = imax(maxr, 1) + g->cnt * 2 + 4;
    if (rows_cap > 600) rows_cap = 600;
    g->occ_rows = rows_cap;
    g->occ = (uint8_t*)kmalloc((size_t)rows_cap * (size_t)g->ncols);
    if (!g->occ) { g->cnt = 0; return g; }
    memset(g->occ, 0, (size_t)rows_cap * (size_t)g->ncols);
    /* Platzieren */
    for (int i = 0; i < g->cnt; i++) {
        struct gitem* it = &g->gi[i];
        it->cdef = it->c0 >= 0; it->rdef = it->r0 >= 0;
        if (it->c0 >= 0 && it->c0 + it->cs > g->ncols) it->cs = imax(1, g->ncols - it->c0);
        if (it->cdef && it->rdef) { belegen(g, it->r0, it->c0, it->rs, it->cs); }
    }
    int cur_r = 0, cur_c = 0;
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < g->cnt; i++) {
            struct gitem* it = &g->gi[i];
            if (it->cdef && it->rdef) continue;
            if (it->r0 >= 0 && it->c0 >= 0) continue;
            int placed_def = (!flow_col ? it->rdef : it->cdef);
            if (pass == 0 && !placed_def) continue;
            if (pass == 1 && placed_def) continue;
            if (!flow_col) {
                if (it->rdef) {
                    int c = 0; while (c + it->cs <= g->ncols && belegt(g, it->r0, c, it->rs, it->cs)) c++;
                    if (c + it->cs > g->ncols) c = 0;
                    it->c0 = c;
                } else if (it->cdef) {
                    int r = cur_r; while (r < g->occ_rows - it->rs && belegt(g, r, it->c0, it->rs, it->cs)) r++;
                    it->r0 = r;
                } else {
                    int r = cur_r, c = cur_c;
                    for (;;) {
                        if (c + it->cs > g->ncols) { c = 0; r++; }
                        if (r >= g->occ_rows - it->rs) break;
                        if (!belegt(g, r, c, it->rs, it->cs)) break;
                        c++;
                    }
                    it->r0 = r; it->c0 = c; cur_r = r; cur_c = c + it->cs;
                }
            } else {
                int nr = imax(maxr, g->nrows_expl);
                if (it->cdef) {
                    int r = 0; while (r + it->rs <= g->occ_rows && belegt(g, r, it->c0, it->rs, it->cs) && r < g->occ_rows - it->rs) r++;
                    it->r0 = r;
                } else if (it->rdef) {
                    int c = cur_c; while (c < g->ncols - it->cs && belegt(g, it->r0, c, it->rs, it->cs)) c++;
                    it->c0 = c;
                } else {
                    int r = cur_r, c = cur_c;
                    for (;;) {
                        if (r + it->rs > nr) { r = 0; c++; }
                        if (c >= g->ncols - it->cs + 1) { c = g->ncols - it->cs; if (c < 0) c = 0; break; }
                        if (!belegt(g, r, c, it->rs, it->cs)) break;
                        r++;
                    }
                    it->r0 = r; it->c0 = c; cur_r = r + it->rs; cur_c = c;
                }
            }
            if (it->c0 + it->cs > g->ncols) it->c0 = imax(0, g->ncols - it->cs);
            belegen(g, it->r0, it->c0, it->rs, it->cs);
        }
    }
    int nrows = g->nrows_expl;
    for (int i = 0; i < g->cnt; i++) {
        struct gitem* it = &g->gi[i];
        if (it->r0 < 0) it->r0 = 0;
        if (it->c0 < 0) it->c0 = 0;
        nrows = imax(nrows, it->r0 + it->rs);
    }
    if (nrows > SPUR_MAX) nrows = SPUR_MAX;
    g->nrows = nrows;
    /* implizite Spuren */
    struct trk ac[8], ar[8];
    int nac = spuren_lesen(st->grid_auto_c, ac, 8, avail_c, g->gc, st, 0);
    int nar = spuren_lesen(st->grid_auto_r, ar, 8, avail_r, g->gr, st, 0);
    for (int i = g->ncols_expl; i < g->ncols; i++) {
        if (nac) g->cols[i] = ac[(i - g->ncols_expl) % nac]; else { memset(&g->cols[i], 0, sizeof(struct trk)); g->cols[i].mink = g->cols[i].maxk = T_AUTO; }
    }
    for (int i = g->nrows_expl; i < g->nrows; i++) {
        if (nar) g->rows[i] = ar[(i - g->nrows_expl) % nar]; else { memset(&g->rows[i], 0, sizeof(struct trk)); g->rows[i].mink = g->rows[i].maxk = T_AUTO; }
    }
    return g;
}

static int ausrichtung_zelle(const struct style* c, const struct style* it, int horiz) {
    int a;
    if (horiz) { a = it->justify_self != AL_AUTO ? it->justify_self : c->justify_items; }
    else { a = it->align_self != AL_AUTO ? it->align_self : c->align_items; }
    if (a == AL_NORMAL || a == AL_AUTO) a = AL_STRETCH;
    return a;
}

void grid_intrinsic(struct dom_node* n, int* minw, int* maxw) {
    const struct style* st = &n->stil;
    struct gctx* g = grid_vorbereiten(n, 0, 0, 0, -1, 0, -1, -1);
    if (!g) { *minw = *maxw = 0; return; }
    spuren_vorbereiten(g->cols, g->ncols);
    for (int pass = 1; pass <= 2; pass++) {
        for (int i = 0; i < g->cnt; i++) {
            struct gitem* it = &g->gi[i];
            if ((pass == 1) != (it->cs == 1)) continue;
            int a, b; lay_intrinsic(it->n, &a, &b);
            a += it->m.ml + it->m.mr; b += it->m.ml + it->m.mr;
            beitrag(g->cols, it->c0, it->cs, g->gc, a, b);
        }
    }
    long mn = (long)g->gc * (g->ncols - 1), mx = mn;
    spuren_loesen(g->cols, g->ncols, -1, g->gc, 0);
    for (int i = 0; i < g->ncols; i++) {
        mn += g->cols[i].base;
        mx += g->cols[i].size;
    }
    (void)st;
    *minw = (int)mn; *maxw = (int)mx;
    grid_frei(g);
}

int grid_layout(struct dom_node* n, int cx, int cy, int cw, int chf, int* blout) {
    const struct style* st = &n->stil;
    *blout = -1;
    struct gctx* g = grid_vorbereiten(n, cx, cy, cw, chf, 1, cw, chf);
    if (!g) return chf >= 0 ? chf : 0;
    if (g->cnt == 0) { int h = chf >= 0 ? chf : 0; grid_frei(g); return h; }
    /* Spalten */
    spuren_vorbereiten(g->cols, g->ncols);
    for (int pass = 1; pass <= 2; pass++) {
        for (int i = 0; i < g->cnt; i++) {
            struct gitem* it = &g->gi[i];
            if ((pass == 1) != (it->cs == 1)) continue;
            int a, b; lay_intrinsic(it->n, &a, &b);
            a += it->m.ml + it->m.mr; b += it->m.ml + it->m.mr;
            beitrag(g->cols, it->c0, it->cs, g->gc, a, b);
        }
    }
    int jc = al_einfach(st->justify);
    spuren_loesen(g->cols, g->ncols, cw, g->gc, jc == AL_NORMAL || jc == AL_STRETCH || jc == AL_AUTO);
    int colx[SPUR_MAX + 1];
    long total_w = 0;
    for (int i = 0; i < g->ncols; i++) total_w += g->cols[i].size;
    total_w += (long)g->gc * (g->ncols - 1);
    int off_x = 0, extra_x = 0;
    if (total_w < cw) {
        int fr = cw - (int)total_w;
        if (jc == AL_END) off_x = fr; else if (jc == AL_CENTER) off_x = fr / 2;
        else if (jc == AL_BETWEEN && g->ncols > 1) extra_x = fr / (g->ncols - 1);
        else if (jc == AL_AROUND) { extra_x = fr / g->ncols; off_x = extra_x / 2; }
        else if (jc == AL_EVENLY) { extra_x = fr / (g->ncols + 1); off_x = extra_x; }
    }
    { int x = off_x; for (int i = 0; i < g->ncols; i++) { colx[i] = x; x += g->cols[i].size + g->gc + extra_x; } }

    /* Elemente in ihrer Spaltenbreite anlegen, natuerliche Hoehen messen */
    for (int i = 0; i < g->cnt; i++) {
        struct gitem* it = &g->gi[i];
        const struct style* si = &it->n->stil;
        int cellw = -g->gc;
        for (int c = it->c0; c < it->c0 + it->cs && c < g->ncols; c++) cellw += g->cols[c].size + g->gc;
        int al = ausrichtung_zelle(st, si, 1);
        int avail = imax(0, cellw - it->m.ml - it->m.mr);
        int fw = -1;
        if (al == AL_STRETCH && !lay_definit(&si->width, cw) && si->width.k == LEN_AUTO && !lay_ist_ersatz(it->n)) fw = avail;
        lay_box_frei(it->n, cellw, chf, avail, fw, -1);
        it->w = it->n->w; it->h = it->n->h;
    }
    /* Zeilen */
    spuren_vorbereiten(g->rows, g->nrows);
    for (int pass = 1; pass <= 2; pass++) {
        for (int i = 0; i < g->cnt; i++) {
            struct gitem* it = &g->gi[i];
            if ((pass == 1) != (it->rs == 1)) continue;
            int h = it->h + it->m.mt + it->m.mb;
            beitrag(g->rows, it->r0, it->rs, g->gr, h, h);
        }
    }
    int ac = al_einfach(st->align_content);
    spuren_loesen(g->rows, g->nrows, chf, g->gr, ac == AL_NORMAL || ac == AL_STRETCH || ac == AL_AUTO);
    int rowy[SPUR_MAX + 1];
    long total_h = 0;
    for (int i = 0; i < g->nrows; i++) total_h += g->rows[i].size;
    total_h += (long)g->gr * (g->nrows - 1);
    int off_y = 0, extra_y = 0;
    if (chf >= 0 && total_h < chf) {
        int fr = chf - (int)total_h;
        if (ac == AL_END) off_y = fr; else if (ac == AL_CENTER) off_y = fr / 2;
        else if (ac == AL_BETWEEN && g->nrows > 1) extra_y = fr / (g->nrows - 1);
        else if (ac == AL_AROUND) { extra_y = fr / g->nrows; off_y = extra_y / 2; }
        else if (ac == AL_EVENLY) { extra_y = fr / (g->nrows + 1); off_y = extra_y; }
    }
    { int y = off_y; for (int i = 0; i < g->nrows; i++) { rowy[i] = y; y += g->rows[i].size + g->gr + extra_y; } }

    for (int i = 0; i < g->cnt; i++) {
        struct gitem* it = &g->gi[i];
        struct dom_node* e = it->n;
        const struct style* si = &e->stil;
        int cellw = -g->gc, cellh = -g->gr;
        for (int c = it->c0; c < it->c0 + it->cs && c < g->ncols; c++) cellw += g->cols[c].size + g->gc;
        for (int r = it->r0; r < it->r0 + it->rs && r < g->nrows; r++) cellh += g->rows[r].size + g->gr;
        int ax = al_einfach(ausrichtung_zelle(st, si, 1)), ay = al_einfach(ausrichtung_zelle(st, si, 0));
        int ox = 0, oy = 0;
        int freew = cellw - it->m.ml - it->m.mr - e->w, freeh = cellh - it->m.mt - it->m.mb - e->h;
        if (ax == AL_END) ox = freew; else if (ax == AL_CENTER) ox = freew / 2;
        int auto_h = si->height.k == LEN_AUTO && !lay_ist_ersatz(e) && !(si->aspect_w > 0);
        if (ay == AL_STRETCH && auto_h && freeh > 0) {
            int target = cellh - it->m.mt - it->m.mb;
            if (e->stil.display == STYLE_DISPLAY_FLEX || e->stil.display == STYLE_DISPLAY_GRID || e->stil.display == STYLE_DISPLAY_INLINE_FLEX ||
                e->stil.display == STYLE_DISPLAY_INLINE_GRID)
                lay_box_frei(e, cellw, chf, imax(0, cellw - it->m.ml - it->m.mr), e->w, target);
            else { e->ch += target - e->h; e->h = target; }
        } else if (ay == AL_END) oy = freeh;
        else if (ay == AL_CENTER) oy = freeh / 2;
        int x = cx + colx[it->c0] + it->m.ml + (ox > 0 ? ox : 0);
        int y = cy + rowy[it->r0] + it->m.mt + (oy > 0 ? oy : 0);
        lay_verschieben(e, x - e->x, y - e->y);
        lay_relativ(e, cw, chf);
    }
    int result = chf >= 0 ? chf : (int)total_h;
    if (g->cnt && g->gi[0].n->bl >= 0) *blout = g->gi[0].n->y + g->gi[0].n->bl;
    grid_frei(g);
    return result;
}
