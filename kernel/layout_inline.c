/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "layoutint.h"
#include "heap.h"
#include "wfont.h"
#include "string.h"
#include "utf8.h"
#include "bidi.h"

/*
 * Inline-Layout: Zeilen aufbauen, umbrechen, ausrichten.
 *
 * Inhalte eines Blocks werden als Folge von "Elementen" (litem) gesammelt: Wortstuecke, Leerzeichen, unteilbare
 * Boxen (Bilder, inline-block), Anfang/Ende von Inline-Elementen. Passt ein Element nicht mehr auf die Zeile,
 * wird an der letzten Umbruchstelle abgeschnitten; der Rest beginnt die naechste Zeile. Beim Abschluss einer
 * Zeile werden Hoehen (Zeilenabstand, vertical-align), Ausrichtung und die endgueltigen Positionen bestimmt und
 * Textfragmente / ibox-Rechtecke erzeugt.
 */

static inline int ist_ws(unsigned char c) { return c == ' ' || c == '\n' || c == '\t' || c == '\r' || c == '\f'; }

int inl_zeilen_hoehe(const struct style* st) { return lay_zh(st); }

/* Textbreite in Einheiten (1/64 px): Vorschuebe in 1/16 px, ungerundet */
int lay_tb(const char* s, int start, int len, const struct style* st) {
    return (int)(txt_breite16(s, start, len, st->font_px < 1 ? 1 : st->font_px, st->mono, TXT_STIL(st), st->letter_spacing, st->text_transform) * (LU / 16));
}
void inl_init(struct bctx* B) { (void)B; }

static struct dom_node* g_ft_node;
static struct text_fragment* g_ft_tail;
void inl_neu_beginnen(void) { g_ft_node = 0; g_ft_tail = 0; }

/* Ausdehnung ueber und unter der Grundlinie fuer Text im Stil st (mit halber Zeilenfuehrung) */
static void metrik(const struct style* st, int* a, int* d) {
    int A = LTA(st), D = LTD(st);
    int L = lay_zh(st);
    int top = (((L - (A + D)) / 2) >> 6) * LU;     /* halber Durchschuss, auf ganze Pixel abgerundet (wie Chromium) */
    *a = A + top; *d = L - *a;
}

static struct litem g_blind;

static struct litem* neues_item(struct bctx* B) {
    if (B->nit >= B->capit) {
        int nc = B->capit ? B->capit * 2 : 64;
        struct litem* ni = (struct litem*)kmalloc(sizeof(struct litem) * (size_t)nc);
        if (!ni) return &g_blind;
        if (B->it) { memcpy(ni, B->it, sizeof(struct litem) * (size_t)B->nit); kfree(B->it); }
        B->it = ni; B->capit = nc;
    }
    return &B->it[B->nit++];
}

static void roh_hinzu(struct bctx* B, const struct litem* x) {
    struct litem* it = neues_item(B);
    *it = *x;
    B->pen += x->w;
    switch (x->kind) {
    case LI_TEXT:
        B->begonnen = 1; B->ws_skip = 0;
        if (x->flags & LI_F_BRK) { B->brk_n = B->nit; B->brk_skip = 0; }
        break;
    case LI_SPACE:
        B->ws_skip = 1;
        if (x->flags & LI_F_BRK) { B->brk_n = B->nit - 1; B->brk_skip = 1; }
        break;
    case LI_ATOM:
        B->begonnen = 1; B->ws_skip = 0;
        B->brk_n = B->nit; B->brk_skip = 0;
        break;
    default: break;
    }
}

static int off_shift(const struct bctx* B) { return B->noff ? B->off[B->noff - 1].shift : 0; }
static int off_dx(const struct bctx* B) { return B->noff ? B->off[B->noff - 1].dx : 0; }
static int off_dy(const struct bctx* B) { return B->noff ? B->off[B->noff - 1].dy : 0; }
static int off_va(const struct bctx* B) { return B->noff ? B->off[B->noff - 1].va : -1; }

static const struct offen* off_finden(const struct bctx* B, const struct dom_node* n) {
    for (int i = B->noff - 1; i >= 0; i--) if (B->off[i].n == n) return &B->off[i];
    return 0;
}

static void open_item_fuellen(struct bctx* B, struct litem* x, struct dom_node* e, int echt, const struct offen* o) {
    memset(x, 0, sizeof *x);
    x->kind = LI_OPEN; x->n = e; x->va = o ? o->va : -1;
    x->shift = o ? o->shift : 0; x->dx = o ? o->dx : 0; x->dy = o ? o->dy : 0;
    if (echt) {
        struct boxm m; lay_boxm(&e->stil, B->cw, &m);
        x->flags = LI_F_ECHT;
        x->w = m.ml + m.bl + m.pl;
    }
    metrik(&e->stil, &x->a, &x->d);
}

static void zeile_oeffnen(struct bctx* B) {
    if (B->zeile_offen) return;
    lay_flush_ausstehend(B);
    B->skip_top = 0; B->hat_inhalt = 1;
    int h = inl_zeilen_hoehe(B->st);
    int y = B->y, l = B->cx, r = B->cx + B->cw;
    for (int i = 0; i < 300; i++) {
        int nxt = lay_bfc_band(B->bfc, y, h, B->cx, B->cw, &l, &r);
        if (nxt < 0 || r - l >= 1) break;
        y = nxt;
    }
    B->zeile_y = y; B->links = l; B->rechts = r;
    B->nit = 0; B->pen = 0; B->pen0 = 0;
    B->begonnen = 0; B->ws_skip = 1; B->brk_n = -1; B->brk_skip = 0;
    if (B->indent_offen) {
        B->pen0 = lay_len(&B->st->text_indent, B->cw);
        B->pen = B->pen0;
        B->indent_offen = 0;
    }
    B->zeile_offen = 1;
    for (int i = 0; i < B->ncont; i++) {
        struct litem x;
        open_item_fuellen(B, &x, B->cont[i], 0, off_finden(B, B->cont[i]));
        roh_hinzu(B, &x);
    }
    B->ncont = 0;
}

/* Zeile oeffnen und Anfaenge der Inline-Elemente nachtragen, die noch kein Element haben */
static void ausstehende_oeffnen(struct bctx* B) {
    zeile_oeffnen(B);
    for (int i = 0; i < B->noff; i++) {
        if (B->off[i].emitted) continue;
        B->off[i].emitted = 1;
        struct litem x;
        open_item_fuellen(B, &x, B->off[i].n, 1, &B->off[i]);
        roh_hinzu(B, &x);
    }
}

/* ─── Zeile abschliessen ─── */

static void bbox_v(struct dom_node* n, int x0, int y0, int x1, int y1) {
    if (!(n->lflags & LF_FLIESSEND)) {
        n->lflags |= LF_FLIESSEND;
        n->x = x0; n->y = y0; n->w = x1 - x0; n->h = y1 - y0;
        return;
    }
    int nx0 = imin(n->x, x0), ny0 = imin(n->y, y0);
    int nx1 = imax(n->x + n->w, x1), ny1 = imax(n->y + n->h, y1);
    n->x = nx0; n->y = ny0; n->w = nx1 - nx0; n->h = ny1 - ny0;
}

static int dekoriert(const struct style* st) {
    return (st->bg >> 24) != 0 || st->bg_image || st->border_w[0] || st->border_w[1] || st->border_w[2] || st->border_w[3] || (st->outline_w && st->outline_style);
}

static void ibox_neu(struct dom_node* n, int x, int y, int w, int h, int erste, int letzte) {
    struct ibox* b = (struct ibox*)kmalloc(sizeof *b);
    if (!b) return;
    b->x = x; b->y = y; b->w = w; b->h = h; b->erste = (uint8_t)erste; b->letzte = (uint8_t)letzte; b->naechstes = 0;
    if (!n->ibox) n->ibox = b;
    else { struct ibox* t = n->ibox; while (t->naechstes) t = t->naechstes; t->naechstes = b; }
}

static struct text_fragment* frag_neu(struct dom_node* t, int start, int len, int x, int y, int w) {
    struct text_fragment* f = (struct text_fragment*)kmalloc(sizeof *f);
    if (!f) return 0;
    f->start = start; f->len = len; f->x = x; f->y = y; f->w = w; f->naechstes = 0; f->ell_rand = 0; f->rtl = 0;
    if (!t->fragmente) t->fragmente = f;
    else {
        struct text_fragment* tail = (g_ft_node == t) ? g_ft_tail : 0;
        if (!tail) { tail = t->fragmente; while (tail->naechstes) tail = tail->naechstes; }
        tail->naechstes = f;
    }
    g_ft_node = t; g_ft_tail = f;
    return f;
}

static void platzieren_spaeter(struct bctx* B);

struct oe { struct dom_node* n; int x0; int ib; uint8_t echt; };

/* ─── Bidi (bidi.c): Ebenen je Zeilenelement und Umordnung (UAX #9, vereinfacht: ein Wort = eine Einheit) ─── */
static int bidi_noetig(const struct bctx* B, int n) {
    if (B->st->rtl) return 1;
    for (int i = 0; i < n; i++) { const struct litem* t = &B->it[i]; if (t->kind == LI_TEXT && t->n && t->n->text && bidi_hat_rtl(t->n->text, t->start, t->len)) return 1; }
    return 0;
}
/* Ebenen setzen; Rueckgabe: hoechste Ebene.
 * Richtung je Element: L, R (auch AL), EN (nur Ziffern) oder neutral. W7: Ziffern nach L (oder am Anfang eines LTR-Absatzes)
 * gelten als L. I1/I2: L/R/EN bekommen ihre Ebene. N1/N2: Neutrale zwischen gleicher Richtung (EN zaehlt als R) erhalten
 * diese, sonst die Absatzebene. */
static int bidi_ebenen(struct bctx* B, int n, int base) {
    struct litem* it = B->it;
    enum { R_L = 1, R_R = 2, R_EN = 3 };
    int sos = (base & 1) ? R_R : R_L, vor = sos, maxl = base;
    for (int i = 0; i < n; i++) {
        struct litem* t = &it[i];
        int k = 0;
        if (t->kind == LI_TEXT && t->n && t->n->text) {
            int b = bidi_stark(t->n->text, t->start, t->len, 0);
            k = b == BIDI_L ? R_L : b == BIDI_R ? R_R : b == BIDI_EN ? R_EN : 0;
        }
        if (k == R_EN && vor == R_L) k = R_L;                /* W7 */
        if (k == R_L || k == R_R) vor = k;
        t->lvl = (int8_t)(k == R_L ? ((base & 1) ? base + 1 : base) : k == R_R ? ((base & 1) ? base : base + 1) : k == R_EN ? ((base & 1) ? base + 1 : base + 2) : -1);
        if (k) t->flags = (uint8_t)((t->flags & 0x3F) | (k << 6));   /* Richtung in den oberen 2 Bits merken */
        else t->flags &= 0x3F;
    }
    for (int i = 0; i < n; i++) {
        if (it[i].lvl >= 0) continue;
        int j = i; while (j < n && it[j].lvl < 0) j++;
        int kl = i > 0 ? (it[i - 1].flags >> 6) : sos, kr = j < n ? (it[j].flags >> 6) : sos;
        if (kl == R_EN) kl = R_R; if (kr == R_EN) kr = R_R;
        int lv = kl == kr ? (kl == R_L ? ((base & 1) ? base + 1 : base) : ((base & 1) ? base : base + 1)) : base;
        for (int k = i; k < j; k++) it[k].lvl = (int8_t)lv;
        i = j - 1;
    }
    for (int i = 0; i < n; i++) { if (it[i].lvl > maxl) maxl = it[i].lvl; it[i].flags &= 0x3F; }
    return maxl;
}
/* Nach dem Setzen der Zeile (logische x): Elemente in sichtbarer Reihenfolge neu legen, RTL-Fragmente markieren */
static void bidi_umordnen(struct bctx* B, int n, int base, int ende_x) {
    struct litem* it = B->it;
    if (n <= 0) return;
    int maxl = bidi_ebenen(B, n, base);
    int ord_buf[64]; int* ord = n <= 64 ? ord_buf : (int*)kmalloc(sizeof(int) * (size_t)n);
    if (!ord) return;
    for (int i = 0; i < n; i++) ord[i] = i;
    int minodd = (base & 1) ? base : base + 1;
    for (int l = maxl; l >= minodd; l--) {               /* L2: Folgen ab Ebene l umkehren, von der hoechsten an */
        for (int i = 0; i < n; ) {
            if (it[ord[i]].lvl < l) { i++; continue; }
            int j = i; while (j < n && it[ord[j]].lvl >= l) j++;
            for (int a = i, b = j - 1; a < b; a++, b--) { int t = ord[a]; ord[a] = ord[b]; ord[b] = t; }
            i = j;
        }
    }
    int x = it[0].x;
    for (int v = 0; v < n; v++) {
        int i = ord[v];
        struct litem* t = &it[i];
        int w = (i + 1 < n ? it[i + 1].x : ende_x) - t->x;      /* gesetzte Breite (mit Blocksatz-Zuschlag) */
        int d = x - t->x;
        if (t->kind == LI_TEXT && t->frag) { t->frag->x += d; t->frag->rtl = (uint8_t)(t->lvl & 1); }
        else if (t->kind == LI_ATOM && t->n && d) lay_verschieben(t->n, d, 0);
        x += w;
    }
    if (ord != ord_buf) kfree(ord);
}

/* Die ersten n Elemente der Zeile fertigstellen; skip: dahinterliegendes Leerzeichen entfaellt; letzte: letzte Zeile
 * des Blocks (kein Blocksatz). Der Rest wird auf eine neue Zeile uebernommen. */
static void zeile_beenden(struct bctx* B, int n, int skip, int letzte) {
    struct litem* it = B->it;
    /* Leerraum am Zeilenende entfernen */
    for (int i = n - 1; i >= 0; i--) {
        if (it[i].kind == LI_SPACE) { it[i].w = 0; it[i].kind = 0; }
        else if (it[i].kind == LI_CLOSE || it[i].kind == LI_OPEN || it[i].kind == 0) continue;
        else break;
    }
    int sa, sd;
    metrik(B->st, &sa, &sd);
    int a = sa, d = sd, tb = 0, wsum = 0, nspace = 0;
    for (int i = 0; i < n; i++) {
        struct litem* x = &it[i];
        wsum += x->w;
        if (x->kind == LI_SPACE && x->w > 0) nspace++;
        if (x->kind == LI_TEXT || x->kind == LI_ATOM || x->kind == LI_OPEN) {
            if (x->va == VA_TOP || x->va == VA_BOTTOM) { tb = imax(tb, x->a + x->d); }
            else { a = imax(a, x->a + x->shift); d = imax(d, x->d - x->shift); }
        }
    }
    int H = a + d;
    if (tb > H) { d += tb - H; H = tb; }
    int base = B->zeile_y + a;

    int avail = B->rechts - B->links;
    int frei = avail - B->pen0 - wsum;
    int x = B->links + B->pen0;
    int extra_je = 0, extra_rest = 0;
    int ta = B->st->text_align;
    if (B->st->rtl && B->st->ta_logisch) ta = B->st->ta_logisch == 1 ? STYLE_AUSRICHTUNG_RECHTS : STYLE_AUSRICHTUNG_LINKS;   /* direction: rtl */
    int last_ok = (B->st->justify_all || (!letzte && !B->erzwungen)) && B->st->white_space != WS_PRE && B->st->white_space != WS_NOWRAP;
    if (ta == STYLE_AUSRICHTUNG_BLOCK && !last_ok && B->st->rtl) ta = STYLE_AUSRICHTUNG_RECHTS;   /* letzte Zeile bei rtl: rechts */
    if (frei > 0) {
        if (ta == STYLE_AUSRICHTUNG_MITTE) x += frei / 2;
        else if (ta == STYLE_AUSRICHTUNG_RECHTS) x = B->rechts - wsum;
        else if (ta == STYLE_AUSRICHTUNG_BLOCK && last_ok && nspace > 0) { extra_je = frei / nspace; extra_rest = frei % nspace; }
    } else if (ta == STYLE_AUSRICHTUNG_RECHTS && frei < 0) {
        x = B->rechts - wsum;
    }
    int justify = extra_je || extra_rest;

    struct oe stk[OFFEN_MAX + 8]; int sp = 0;
    struct dom_node* mn = 0; struct text_fragment* mf = 0; int mend = 0;
    int zeilen_ende_x = x;
    int bidi = bidi_noetig(B, n);           /* RTL-Text oder RTL-Absatz: Woerter einzeln setzen, danach umordnen */
    for (int i = 0; i < n; i++) {
        struct litem* t = &it[i];
        int ib;
        if (t->va == VA_TOP) ib = B->zeile_y + t->a;
        else if (t->va == VA_BOTTOM) ib = B->zeile_y + H - t->d;
        else ib = base - t->shift;
        t->x = x;
        switch (t->kind) {
        case LI_OPEN:
            if (sp < OFFEN_MAX + 8) { stk[sp].n = t->n; stk[sp].x0 = x; stk[sp].ib = ib; stk[sp].echt = (t->flags & LI_F_ECHT) != 0; sp++; }
            x += t->w; mn = 0;
            break;
        case LI_CLOSE: {
            int k = sp - 1;
            while (k >= 0 && stk[k].n != t->n) k--;
            x += t->w;
            if (k >= 0) {
                struct dom_node* e = t->n;
                struct boxm m; lay_boxm(&e->stil, B->cw, &m);
                int left = stk[k].x0 + (stk[k].echt ? m.ml : 0);
                int right = x - ((t->flags & LI_F_ECHT) ? m.mr : 0);
                int A = LTA(&e->stil), D = LTD(&e->stil);
                int ty = stk[k].ib - A - m.pt - m.bt + t->dy, hh = A + D + m.pt + m.pb + m.bt + m.bb;
                if (right < left) right = left;
                if (dekoriert(&e->stil)) ibox_neu(e, left + t->dx, ty, right - left, hh, stk[k].echt, (t->flags & LI_F_ECHT) != 0);
                bbox_v(e, left + t->dx, ty, right + t->dx, ty + hh);
                for (int j = k; j < sp - 1; j++) stk[j] = stk[j + 1];
                sp = k;
            }
            mn = 0;
            break;
        }
        case LI_SPACE: {
            int w = t->w;
            if (w > 0 && justify) { w += extra_je + (extra_rest > 0 ? 1 : 0); if (extra_rest > 0) extra_rest--; }
            if (mn == t->n && !justify && !dom_stil(t->n)->word_spacing && !dom_stil(t->n)->ws_pct) mend = x + w; else mn = 0;   /* mit word-spacing: jedes Wort ein eigenes Stueck */
            x += w;
            break;
        }
        case LI_TEXT: {
            const struct style* st = dom_stil(t->n);
            int px = st->font_px < 1 ? 1 : st->font_px;
            int fy = ib - LTA(st) + t->dy, fx = x + t->dx; (void)px;
            if (!bidi && mn == t->n && mf && x == mend) {
                mf->len = t->start + t->len - mf->start;
                mf->w = fx + t->w - mf->x;
            } else {
                mf = frag_neu(t->n, t->start, t->len, fx, fy, t->w);
                mn = t->n;
            }
            t->frag = mf;
            mend = x + t->w;
            x += t->w;
            break;
        }
        case LI_ATOM: {
            struct dom_node* e = t->n;
            struct boxm m; lay_boxm(&e->stil, B->cw, &m);
            int nx = x + m.ml + t->dx, ny = ib - t->a + m.mt + t->dy;
            lay_verschieben(e, nx - e->x, ny - e->y);
            lay_relativ(e, B->cw, B->cbh);
            x += t->w; mn = 0;
            break;
        }
        default: break;
        }
        if (x > zeilen_ende_x) zeilen_ende_x = x;
    }
    if (bidi) bidi_umordnen(B, n, B->st->rtl ? 1 : 0, x);       /* sichtbare Reihenfolge (RTL) */
    /* noch offene Elemente: Teilstueck bis zum Zeilenende */
    B->ncont = 0;
    for (int k = 0; k < sp; k++) {
        struct dom_node* e = stk[k].n;
        struct boxm m; lay_boxm(&e->stil, B->cw, &m);
        int left = stk[k].x0 + (stk[k].echt ? m.ml : 0);
        int A = LTA(&e->stil), D = LTD(&e->stil);
        int ty = stk[k].ib - A - m.pt - m.bt, hh = A + D + m.pt + m.pb + m.bt + m.bb;
        int right = imax(left, x);
        if (dekoriert(&e->stil)) ibox_neu(e, left, ty, right - left, hh, stk[k].echt, 0);
        bbox_v(e, left, ty, right, ty + hh);
        if (B->ncont < OFFEN_MAX) B->cont[B->ncont++] = e;
    }

    int bl_abs = base;
    if (B->bl_erste < 0) B->bl_erste = bl_abs;
    B->bl_letzte = bl_abs;
    B->y = B->zeile_y + H;
    B->hat_inhalt = 1;

    /* Rest uebernehmen */
    int rest0 = n + skip, rest = B->nit - rest0;
    struct litem tmpbuf[16]; struct litem* tmp = 0;
    if (rest > 0) {
        tmp = rest <= 16 ? tmpbuf : (struct litem*)kmalloc(sizeof(struct litem) * (size_t)rest);
        if (tmp) memcpy(tmp, &B->it[rest0], sizeof(struct litem) * (size_t)rest); else rest = 0;
    }
    B->zeile_offen = 0; B->nit = 0; B->pen = 0; B->begonnen = 0; B->brk_n = -1;
    B->erzwungen = 0;
    platzieren_spaeter(B);
    if (rest > 0) {
        zeile_oeffnen(B);
        for (int i = 0; i < rest; i++) roh_hinzu(B, &tmp[i]);
        if (tmp != tmpbuf) kfree(tmp);
    }
}

static void zeile_umbrechen(struct bctx* B) {
    zeile_beenden(B, B->brk_n, B->brk_skip, 0);
}

static void umbruch_pruefen(struct bctx* B, int w, int vor_atom) {
    for (int g = 0; g < 4000; g++) {
        if (!B->begonnen) return;
        if (B->pen + w <= B->rechts - B->links) return;
        if (vor_atom) { B->brk_n = B->nit; B->brk_skip = 0; }
        if (B->brk_n < 0) return;
        zeile_umbrechen(B);
        ausstehende_oeffnen(B);      /* die neue Zeile gleich oeffnen: sonst geht das Wort verloren, das gleich eingefuegt wird */
    }
}

void inl_flush(struct bctx* B) {
    if (B->zeile_offen) {
        if (B->begonnen) zeile_beenden(B, B->nit, 0, 1);
        else {
            struct dom_node* stk[OFFEN_MAX + 8]; int sp = 0;
            for (int i = 0; i < B->nit; i++) {
                if (B->it[i].kind == LI_OPEN && sp < OFFEN_MAX + 8) stk[sp++] = B->it[i].n;
                else if (B->it[i].kind == LI_CLOSE) { for (int k = sp - 1; k >= 0; k--) if (stk[k] == B->it[i].n) { for (int j = k; j < sp - 1; j++) stk[j] = stk[j + 1]; sp--; break; } }
            }
            B->ncont = 0;
            for (int k = 0; k < sp && B->ncont < OFFEN_MAX; k++) B->cont[B->ncont++] = stk[k];
            B->nit = 0; B->zeile_offen = 0; B->pen = 0;
        }
    }
    platzieren_spaeter(B);
}

/* ─── Text ─── */

/* CJK: zwischen Ideogrammen/Kana/Hangul darf umbrochen werden (word-break: normal, wie Chromium) */
static int ist_cjk(uint32_t c) {
    return (c >= 0x2E80 && c <= 0x2FDF) || (c >= 0x3000 && c <= 0x30FF) || (c >= 0x3100 && c <= 0x31FF) || (c >= 0x3200 && c <= 0x4DBF) ||
           (c >= 0x4E00 && c <= 0x9FFF) || (c >= 0xA000 && c <= 0xA4CF) || (c >= 0xAC00 && c <= 0xD7AF) || (c >= 0xF900 && c <= 0xFAFF) ||
           (c >= 0xFE30 && c <= 0xFE4F) || (c >= 0xFF00 && c <= 0xFFEF) || (c >= 0x20000 && c <= 0x3134F);
}
/* Kinsoku: diese Zeichen duerfen keine Zeile beginnen ... */
static int nicht_am_anfang(uint32_t c) {
    static const uint16_t L[] = { 0x3001, 0x3002, 0xFF0C, 0xFF0E, 0x30FB, 0xFF1A, 0xFF1B, 0xFF1F, 0xFF01, 0x30FC, 0xFF09, 0x300D, 0x300F, 0x3011, 0x3015,
        0x3009, 0x300B, 0x3017, 0x3019, 0x301B, 0xFF5D, 0x309D, 0x309E, 0x3041, 0x3043, 0x3045, 0x3047, 0x3049, 0x3063, 0x3083, 0x3085, 0x3087, 0x308E,
        0x30A1, 0x30A3, 0x30A5, 0x30A7, 0x30A9, 0x30C3, 0x30E3, 0x30E5, 0x30E7, 0x30EE, 0x30F5, 0x30F6, 0x3005, 0x303B, 0x2010, 0x30A0, 0x301C, 0xFF5E,
        0x2019, 0x201D, ')', ']', '}', ',', '.', ':', ';', '?', '!', 0 };
    for (int i = 0; L[i]; i++) if (L[i] == c) return 1;
    return 0;
}
/* ... und diese keine beenden */
static int nicht_am_ende(uint32_t c) {
    static const uint16_t L[] = { 0xFF08, 0x300C, 0x300E, 0x3010, 0x3014, 0x3008, 0x300A, 0x3016, 0x3018, 0x301A, 0xFF5B, 0x2018, 0x201C, '(', '[', '{', 0 };
    for (int i = 0; L[i]; i++) if (L[i] == c) return 1;
    return 0;
}
static inline int ist_buchst(unsigned char p) { return (p >= '0' && p <= '9') || (p >= 'A' && p <= 'Z') || (p >= 'a' && p <= 'z') || p >= 0x80; }
/* Ende des Stuecks, das ab i beginnt (hoechstens j): nach einem Bindestrich zwischen Buchstaben/Ziffern, und vor/nach
 * CJK-Zeichen (mit den Kinsoku-Regeln). Arbeitet zeichenweise (UTF-8). */
static int stueck_ende(const char* s, int i, int j) {
    uint32_t vor = 0;
    for (int k = i; k < j; ) {
        uint32_t c; int l = utf8_lesen(s, k, j, &c);
        if (k > i) {
            if (s[k] == '-' && k + 1 < j && ist_buchst((unsigned char)s[k - 1]) && ist_buchst((unsigned char)s[k + 1])) return k + 1;
            if ((ist_cjk(c) || ist_cjk(vor)) && !nicht_am_anfang(c) && !nicht_am_ende(vor)) return k;
        }
        vor = c; k += l;
    }
    return j;
}

static int va_versatz(const struct style* st, const struct style* ps, int a, int d) {
    int p0 = ps ? ps->font_px : 16, ppx = p0 * LU;
    switch (st->valign) {
    case VA_SUB: return -(ppx / 5 + LU);
    case VA_SUPER: return ppx / 3 + LU;
    case VA_MIDDLE: return ppx / 4 - (a - d) / 2;
    case VA_TEXT_TOP: return (ps ? LTA(ps) : txt_aufstieg(p0) * LU) - a;
    case VA_TEXT_BOTTOM: return d - (ps ? LTD(ps) : ppx - txt_aufstieg(p0) * LU);
    default: return 0;
    }
}

static void text_einfuegen(struct bctx* B, struct dom_node* t, const struct style* st, int start, int len, int w, int flags) {
    struct litem x;
    memset(&x, 0, sizeof x);
    x.kind = LI_TEXT; x.n = t; x.start = start; x.len = len; x.w = w; x.flags = (uint8_t)flags;
    metrik(st, &x.a, &x.d);
    x.shift = off_shift(B); x.dx = off_dx(B); x.dy = off_dy(B); x.va = (int8_t)off_va(B);
    roh_hinzu(B, &x);
}

static int tb(const char* s, int start, int len, const struct style* st) { return lay_tb(s, start, len, st); }

/* Wort (oder Wortstueck) einfuegen; flags LI_F_BRK = dahinter darf umgebrochen werden */
static void wort_einfuegen(struct bctx* B, struct dom_node* t, const struct style* st, int start, int len, int brk, int wrap) {
    const char* s = t->text;
    int w = tb(s, start, len, st);
    ausstehende_oeffnen(B);
    int breakall = st->word_break == 1;
    if (!breakall) umbruch_pruefen(B, w, 0);
    int avail = B->rechts - B->links;
    if (B->pen + w > avail && wrap && (breakall || st->overflow_wrap || st->word_break == 2) && len > 1) {
        /* Wort zeichenweise trennen */
        int px = st->font_px < 1 ? 1 : st->font_px;
        int sf = txt_schrift(st->mono);
        int extra = (st->weight >= 600 && !(sf >= 2 && wf_schnitt_fett(sf, TXT_STIL(st))) ? (px < 16 ? 1 : px / 16) : 0) + st->letter_spacing;
        while (len > 0) {
            avail = B->rechts - B->links - B->pen;
            long sum = 0; int k = 0;
            while (k < len) {                         /* zeichenweise (UTF-8): nie mitten in einem Zeichen trennen */
                int l; uint32_t c = txt_zeichen_l(s, start + k, st->text_transform, &l);
                if (k + l > len) l = len - k;
                long a16 = c ? txt_adv16_fett(c, px, st->mono, TXT_STIL(st)) + (long)extra * 16 : 0;
                if ((sum + a16) * (LU / 16) > avail) break;
                sum += a16; k += l;
            }
            if (k == 0) {
                if (B->begonnen) { zeile_beenden(B, B->nit, 0, 0); ausstehende_oeffnen(B); continue; }
                k = utf8_weiter(s, start, start + len) - start; if (k < 1) k = 1;
            }
            int wk = tb(s, start, k, st);
            text_einfuegen(B, t, st, start, k, wk, k < len ? 0 : (brk ? LI_F_BRK : 0));
            start += k; len -= k;
            if (len > 0) { zeile_beenden(B, B->nit, 0, 0); ausstehende_oeffnen(B); }
        }
        return;
    }
    text_einfuegen(B, t, st, start, len, w, brk ? LI_F_BRK : 0);
}

static void leerzeichen_einfuegen(struct bctx* B, struct dom_node* t, const struct style* st, int wrap) {
    if (!B->zeile_offen || B->ws_skip) return;
    struct litem x;
    memset(&x, 0, sizeof x);
    x.kind = LI_SPACE; x.n = t;
    x.w = lay_tb(" ", 0, 1, st) + st->word_spacing * LU + (int)((long)st->font_px * LU * st->ws_pct / 1000);
    x.flags = wrap ? LI_F_BRK : 0;
    x.va = -1;
    roh_hinzu(B, &x);
}

void inl_text(struct bctx* B, struct dom_node* t) {
    const struct style* st = dom_stil(t);
    const char* s = t->text;
    if (!s) return;
    int n = (int)strlen(s);
    int ws = st->white_space;
    int collapse = ws == WS_NORMAL || ws == WS_NOWRAP || ws == WS_PRE_LINE;
    int nl = ws == WS_PRE || ws == WS_PRE_WRAP || ws == WS_PRE_LINE;
    int wrap = ws == WS_NORMAL || ws == WS_PRE_WRAP || ws == WS_PRE_LINE;
    int i = 0;
    while (i < n) {
        unsigned char c = (unsigned char)s[i];
        if (c == '\n' && nl) {
            ausstehende_oeffnen(B);
            B->begonnen = 1;
            B->erzwungen = 1;
            zeile_beenden(B, B->nit, 0, 0);
            i++;
            continue;
        }
        if (ist_ws(c)) {
            if (collapse) {
                int j = i;
                while (j < n && ist_ws((unsigned char)s[j]) && !(nl && s[j] == '\n')) j++;
                if (B->zeile_offen && !B->ws_skip) leerzeichen_einfuegen(B, t, st, wrap);
                else if (!B->zeile_offen) { /* Zeilenanfang: faellt weg */ }
                i = j;
            } else {
                int j = i;
                while (j < n && ist_ws((unsigned char)s[j]) && s[j] != '\n') j++;
                ausstehende_oeffnen(B);
                int w = tb(s, i, j - i, st);
                struct litem x;
                memset(&x, 0, sizeof x);
                x.kind = LI_TEXT; x.n = t; x.start = i; x.len = j - i; x.w = w;
                x.flags = (uint8_t)(wrap ? (LI_F_BRK | LI_F_HANG) : 0);
                metrik(st, &x.a, &x.d);
                x.shift = off_shift(B); x.dx = off_dx(B); x.dy = off_dy(B); x.va = (int8_t)off_va(B);
                roh_hinzu(B, &x);
                i = j;
            }
            continue;
        }
        int j = i;
        while (j < n && !ist_ws((unsigned char)s[j])) j++;
        while (i < j) {
            int e = wrap ? stueck_ende(s, i, j) : j;
            wort_einfuegen(B, t, st, i, e - i, wrap && e < j ? 1 : 0, wrap);
            i = e;
        }
    }
}

/* ─── Inline-Elemente, Atome, Umbruch ─── */

void inl_element_oeffnen(struct bctx* B, struct dom_node* e) {
    if (B->noff >= OFFEN_MAX) return;
    const struct style* st = &e->stil;
    const struct style* ps = dom_stil(e->eltern ? e->eltern : e);
    struct offen* o = &B->off[B->noff++];
    o->n = e; o->emitted = 0;
    int a, d; metrik(st, &a, &d);
    o->shift = off_shift(B) + 0;
    o->dx = o->dy = 0; o->va = -1;
    if (B->noff > 1) { o->dx = B->off[B->noff - 2].dx; o->dy = B->off[B->noff - 2].dy; o->va = B->off[B->noff - 2].va; o->shift = B->off[B->noff - 2].shift; }
    if (st->valign == VA_TOP || st->valign == VA_BOTTOM) o->va = (int8_t)st->valign;
    else o->shift += va_versatz(st, ps, a, d);
    if (st->position == POS_RELATIVE) {
        int dx = 0, dy = 0;
        if (lay_definit(&st->inset[3], B->cw)) dx = lay_len(&st->inset[3], B->cw); else if (lay_definit(&st->inset[1], B->cw)) dx = -lay_len(&st->inset[1], B->cw);
        if (lay_definit(&st->inset[0], B->cbh)) dy = lay_len(&st->inset[0], B->cbh); else if (lay_definit(&st->inset[2], B->cbh)) dy = -lay_len(&st->inset[2], B->cbh);
        o->dx += dx; o->dy += dy;
    }
}

void inl_element_schliessen(struct bctx* B, struct dom_node* e) {
    if (!B->noff || B->off[B->noff - 1].n != e) return;
    struct offen o = B->off[--B->noff];
    if (!o.emitted || !B->zeile_offen) return;
    struct litem x;
    memset(&x, 0, sizeof x);
    x.kind = LI_CLOSE; x.n = e; x.flags = LI_F_ECHT; x.va = -1;
    x.dx = o.dx; x.dy = o.dy;
    struct boxm m; lay_boxm(&e->stil, B->cw, &m);
    x.w = m.mr + m.br + m.pr;
    roh_hinzu(B, &x);
}

static int ctl_baseline(struct dom_node* e, const struct boxm* m, int* ok) {
    const char* t = e->tag;
    *ok = 0;
    if (strcmp(t, "input") && strcmp(t, "select")) return 0;
    const char* ty = dom_attribut_holen(e, "type");
    if (ty && (!strcmp(ty, "checkbox") || !strcmp(ty, "radio") || !strcmp(ty, "image"))) return 0;
    int px = e->stil.font_px < 1 ? 1 : e->stil.font_px;
    int A = txt_aufstieg(px) * LU, D = px * LU - A;
    *ok = 1;
    return m->mt + e->coy + (e->ch - (A + D)) / 2 + A;
}

void inl_atom(struct bctx* B, struct dom_node* e) {
    const struct style* st = &e->stil;
    struct boxm m; lay_boxm(st, B->cw, &m);
    lay_box_frei(e, B->cw, B->cbh, imax(0, B->cw - m.ml - m.mr), -1, -1);
    int w = m.ml + e->w + m.mr;
    int a, d, ok = 0;
    if (lay_ist_ersatz(e)) {
        a = ctl_baseline(e, &m, &ok);
        if (!ok) a = m.mt + e->h;
    } else if (e->bl2 >= 0 && !(e->lflags & LF_BESCHNITT)) a = m.mt + e->bl2;
    else a = m.mt + e->h;
    d = m.mt + e->h + m.mb - a;
    struct litem x;
    memset(&x, 0, sizeof x);
    x.kind = LI_ATOM; x.n = e; x.w = w; x.a = a; x.d = d;
    x.shift = off_shift(B); x.dx = off_dx(B); x.dy = off_dy(B); x.va = (int8_t)off_va(B);
    if (st->valign == VA_TOP || st->valign == VA_BOTTOM) x.va = (int8_t)st->valign;
    else x.shift += va_versatz(st, dom_stil(e->eltern ? e->eltern : e), a, d);
    ausstehende_oeffnen(B);
    umbruch_pruefen(B, w, 1);
    ausstehende_oeffnen(B);     /* nach dem Umbruch ohne Rest (kein Leerraum dazwischen) ist die Zeile geschlossen: neu oeffnen, sonst geht das Element verloren */
    roh_hinzu(B, &x);
}

void inl_br(struct bctx* B, struct dom_node* e) {
    (void)e;
    ausstehende_oeffnen(B);
    B->begonnen = 1;
    B->erzwungen = 1;
    zeile_beenden(B, B->nit, 0, 0);
}

/* ─── Floats ─── */

static void float_setzen(struct bctx* B, struct dom_node* c, const struct boxm* m) {
    const struct style* st = &c->stil;
    int mw = m->ml + c->w + m->mr, mh = m->mt + c->h + m->mb;
    int y0 = B->zeile_offen ? B->zeile_y : B->y + B->mpos - B->mneg;
    if (y0 < B->bfc->min_y) y0 = B->bfc->min_y;
    if (st->clear) { int fb = lay_float_unten(B->bfc, st->clear); if (fb > y0) y0 = fb; }
    int y = y0, l = B->cx, r = B->cx + B->cw;
    for (int i = 0; i < 400; i++) {
        int nxt = lay_bfc_band(B->bfc, y, mh, B->cx, B->cw, &l, &r);
        if (nxt < 0 || r - l >= mw) break;
        y = nxt;
    }
    int x = st->floating == FLT_LEFT ? l : imax(l, r - mw);
    lay_float_ein(B->bfc, x, x + mw, y, y + mh, st->floating);
    lay_verschieben(c, x + m->ml - c->x, y + m->mt - c->y);
    lay_relativ(c, B->cw, B->cbh);
    if (B->zeile_offen) {
        int l2, r2;
        lay_bfc_band(B->bfc, B->zeile_y, inl_zeilen_hoehe(B->st), B->cx, B->cw, &l2, &r2);
        B->links = l2; B->rechts = r2;
    }
}

void inl_float(struct bctx* B, struct dom_node* c) {
    struct boxm m; lay_boxm(&c->stil, B->cw, &m);
    lay_box_frei(c, B->cw, B->cbh, imax(0, B->cw - m.ml - m.mr), -1, -1);
    int mw = m.ml + c->w + m.mr;
    if (B->zeile_offen && B->begonnen && B->pen + mw > B->rechts - B->links) {
        if (B->nspaeter >= B->capspaeter) {
            int nc = B->capspaeter ? B->capspaeter * 2 : 8;
            struct dom_node** ns = (struct dom_node**)kmalloc(sizeof(void*) * (size_t)nc);
            if (ns) { if (B->spaeter) { memcpy(ns, B->spaeter, sizeof(void*) * (size_t)B->nspaeter); kfree(B->spaeter); } B->spaeter = ns; B->capspaeter = nc; }
        }
        if (B->nspaeter < B->capspaeter) { B->spaeter[B->nspaeter++] = c; return; }
    }
    float_setzen(B, c, &m);
}

static void platzieren_spaeter(struct bctx* B) {
    if (!B->nspaeter || B->zeile_offen) return;
    int n = B->nspaeter;
    B->nspaeter = 0;
    for (int i = 0; i < n; i++) {
        struct boxm m; lay_boxm(&B->spaeter[i]->stil, B->cw, &m);
        float_setzen(B, B->spaeter[i], &m);
    }
}

void inl_statische_position(struct bctx* B, int* x, int* y) {
    if (B->zeile_offen && B->nit) { *x = B->links + B->pen; *y = B->zeile_y; }
    else { *x = B->cx; *y = B->y + B->mpos - B->mneg; }
}

/* ─── Mindest- und Hoechstbreite des Inhalts ─── */

struct irun { int cur, word, mn, mx, sp; };

static void run_ende(struct irun* R) {
    R->mn = imax(R->mn, R->word);
    R->mx = imax(R->mx, R->cur);
    R->cur = R->word = 0;
    R->sp = 1;
}

static void run_text(struct dom_node* t, struct irun* R) {
    const struct style* st = dom_stil(t);
    const char* s = t->text;
    if (!s) return;
    int n = (int)strlen(s);
    int ws = st->white_space;
    int collapse = ws == WS_NORMAL || ws == WS_NOWRAP || ws == WS_PRE_LINE;
    int nl = ws == WS_PRE || ws == WS_PRE_WRAP || ws == WS_PRE_LINE;
    int wrap = ws == WS_NORMAL || ws == WS_PRE_WRAP || ws == WS_PRE_LINE;
    int i = 0;
    while (i < n) {
        unsigned char c = (unsigned char)s[i];
        if (c == '\n' && nl) { run_ende(R); R->sp = 1; i++; continue; }
        if (ist_ws(c)) {
            int j = i;
            if (collapse) {
                while (j < n && ist_ws((unsigned char)s[j]) && !(nl && s[j] == '\n')) j++;
                if (!R->sp) {
                    int w = lay_tb(" ", 0, 1, st);
                    R->cur += w; R->sp = 1;
                    if (wrap) { R->mn = imax(R->mn, R->word); R->word = 0; } else R->word += w;
                }
            } else {
                while (j < n && ist_ws((unsigned char)s[j]) && s[j] != '\n') j++;
                int w = tb(s, i, j - i, st);
                R->cur += w; R->sp = 0;
                if (wrap) { R->mn = imax(R->mn, R->word); R->word = 0; } else R->word += w;
            }
            i = j;
            continue;
        }
        int j = i;
        while (j < n && !ist_ws((unsigned char)s[j])) j++;
        while (i < j) {
            int e = wrap ? stueck_ende(s, i, j) : j;
            int w = tb(s, i, e - i, st);
            R->cur += w; R->word += w; R->sp = 0;
            if (e < j) { R->mn = imax(R->mn, R->word); R->word = 0; }
            i = e;
        }
    }
}

static void run_kinder(struct dom_node* parent, struct irun* R, int tiefe) {
    if (tiefe > 300) return;
    for (struct dom_node* c = lay_kind_erstes(parent); c; c = lay_kind_naechstes(c)) {
        switch (lay_kind(c)) {
        case K_TEXT: run_text(c, R); break;
        case K_INLINE: {
            struct boxm m; lay_boxm(&c->stil, 0, &m);
            int l = m.ml + m.bl + m.pl, r = m.mr + m.br + m.pr;
            R->cur += l; R->word += l;
            run_kinder(c, R, tiefe + 1);
            R->cur += r; R->word += r;
            break;
        }
        case K_INHALT: run_kinder(c, R, tiefe + 1); break;
        case K_ATOM: {
            int a, b; struct boxm m;
            lay_intrinsic(c, &a, &b);
            lay_boxm(&c->stil, 0, &m);
            int mm = m.ml + m.mr;
            R->mn = imax(R->mn, R->word);
            R->mn = imax(R->mn, a + mm);
            R->cur += b + mm; R->word = 0; R->sp = 0;
            break;
        }
        case K_BR: run_ende(R); break;
        case K_BLOCK: case K_FLOAT: {
            int a, b; struct boxm m;
            run_ende(R);
            lay_intrinsic(c, &a, &b);
            lay_boxm(&c->stil, 0, &m);
            int mm = m.ml + m.mr;
            R->mn = imax(R->mn, a + mm);
            R->mx = imax(R->mx, b + mm);
            break;
        }
        default: break;
        }
    }
}

/* Breiten der Inhaltsbox (ohne eigenen Innenabstand des Blocks) */
void inl_intrinsic(struct dom_node* n, int* mn, int* mx) {
    struct irun R;
    memset(&R, 0, sizeof R);
    R.sp = 1;
    run_kinder(n, &R, 0);
    run_ende(&R);
    *mn = R.mn; *mx = R.mx;
}
