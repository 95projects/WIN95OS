/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#pragma GCC optimize("O2")
#include "cssint.h"
#include "string.h"

/*
 * Win95OS - weitere CSS-Eigenschaften (Chromium-Abgleich, Nov 2026):
 *   outline*, text-shadow, word-spacing, text-decoration-color/-style/-thickness, text-underline-offset,
 *   background-clip/-origin/-attachment, object-position, table-layout, caption-side, empty-cells,
 *   pointer-events, user-select, isolation, (-webkit-)line-clamp, -webkit-box-orient,
 *   counter-reset/-increment/-set, quotes, direction, tab-size, font-variant(-caps), accent-color, caret-color.
 * Nur gelesen (ohne Wirkung, aber gueltig, damit sie nicht als unbekannt gelten): unicode-bidi, list-style-image, will-change,
 *   text-decoration-skip-ink, touch-action, overscroll-behavior, text-rendering, font-smoothing, tap-highlight-color,
 *   text-size-adjust, appearance, resize, contain.
 * Ausgewertet wird beim Layout (layout*.c), Zeichnen (render*.c, text.c) und bei Treffertests (browser.c).
 */

static int kw(const char* v, int n, const char* w) { return css_ci_gleich(v, n, w); }
static const char* roh(const char* v, int vlen, int* l) {
    const char* e = v + vlen; const char* p = css_ws(v, e);
    int n = (int)(e - p); while (n > 0 && (p[n - 1] == ' ' || p[n - 1] == '\n' || p[n - 1] == '\t' || p[n - 1] == '\r' || p[n - 1] == '\f')) n--;
    *l = n; return p;
}
static int wort(const char** pp, const char* e, const char** w) {
    const char* p = css_ws(*pp, e);
    if (p >= e) { *pp = p; return 0; }
    const char* t = css_token_ende(p, e);
    if (t <= p) t = p + 1;
    *w = p; *pp = t; return (int)(t - p);
}
static int px_von(const struct len* l, int basis) { return l->px + (l->pct ? (int)((long)basis * l->pct / 1000) : 0); }
static int ist_ws_c(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f'; }

static int stil_wort(const char* w, int n) {
    if (kw(w, n, "none") || kw(w, n, "hidden")) return BS_NONE;
    if (kw(w, n, "solid")) return BS_SOLID;
    if (kw(w, n, "dashed")) return BS_DASHED;
    if (kw(w, n, "dotted")) return BS_DOTTED;
    if (kw(w, n, "double")) return BS_DOUBLE;
    if (kw(w, n, "groove")) return BS_GROOVE;
    if (kw(w, n, "ridge")) return BS_RIDGE;
    if (kw(w, n, "inset")) return BS_INSET;
    if (kw(w, n, "outset")) return BS_OUTSET;
    if (kw(w, n, "auto")) return 100;          /* outline-style: auto (Fokusring) */
    return -1;
}
static int breite_wort(const char* w, int n, const struct vctx* cx) {
    if (kw(w, n, "thin")) return CSS_Z(1);
    if (kw(w, n, "medium")) return CSS_Z(3);
    if (kw(w, n, "thick")) return CSS_Z(5);
    if (w[0] == '-' && n > 1 && w[1] != '0') return -1;
    struct len l; if (css_laenge(w, w + n, cx, &l) == n && l.k == LEN_PX && !l.pct) return l.px < 0 ? -1 : l.px > 255 ? 255 : l.px;
    return -1;
}
static int deko_stil_wort(const char* w, int n) {
    if (kw(w, n, "solid")) return DS_SOLID;
    if (kw(w, n, "double")) return DS_DOUBLE;
    if (kw(w, n, "dotted")) return DS_DOTTED;
    if (kw(w, n, "dashed")) return DS_DASHED;
    if (kw(w, n, "wavy")) return DS_WAVY;
    return -1;
}
static uint32_t farbe_aufl(uint32_t c, const struct style* st) { return c == COL_CURRENT ? st->color : c; }

/* object-position / Positionswert: 1-2 Angaben (Schluesselwoerter oder Laengen) */
static int position_lesen(const char* v, const char* e, const struct vctx* cx, struct len* x, struct len* y) {
    const char* p = v; const char* w; int n, k = 0; struct len a[2]; int achse[2] = { -1, -1 };
    while ((n = wort(&p, e, &w)) > 0 && k < 2) {
        struct len l; l.px = 0; l.pad = 0; l.pfr = 0; l.k = LEN_PX; l.pct = 0;
        if (kw(w, n, "left")) { l.pct = 0; achse[k] = 0; }
        else if (kw(w, n, "right")) { l.pct = 1000; achse[k] = 0; }
        else if (kw(w, n, "top")) { l.pct = 0; achse[k] = 1; }
        else if (kw(w, n, "bottom")) { l.pct = 1000; achse[k] = 1; }
        else if (kw(w, n, "center")) { l.pct = 500; }
        else if (css_laenge(w, w + n, cx, &l) != n || l.k != LEN_PX) return 0;
        a[k++] = l;
    }
    if (k == 0) return 0;
    if (k == 1) { a[1].px = 0; a[1].pct = 500; a[1].k = LEN_PX; a[1].pad = 0; a[1].pfr = 0; if (achse[0] == 1) { *y = a[0]; *x = a[1]; return 1; } }
    if (achse[0] == 1 || achse[1] == 0) { *x = a[1]; *y = a[0]; } else { *x = a[0]; *y = a[1]; }
    return 1;
}

void css_mehr_grundwerte(struct style* st) {
    st->outline_color = COL_CURRENT; st->outline_w = 3; st->outline_style = BS_NONE;
    st->deco_dicke = -1; st->underline_off = -32768;
    st->tab_size = 8; st->ta_logisch = 1;
    st->obj_x.k = LEN_PX; st->obj_x.pct = 500; st->obj_y.k = LEN_PX; st->obj_y.pct = 500;
}

void css_mehr_erben(struct style* st, const struct style* p) {
    st->word_spacing = p->word_spacing; st->ws_pct = p->ws_pct; st->text_shadow = p->text_shadow; st->rtl = p->rtl; st->tab_size = p->tab_size;
    st->quotes = p->quotes; st->small_caps = p->small_caps; st->pointer_none = p->pointer_none; st->select_none = p->select_none;
    st->ta_logisch = p->ta_logisch; st->justify_all = p->justify_all;
    st->accent = p->accent; st->caret = p->caret; st->caption_unten = p->caption_unten; st->empty_hide = p->empty_hide;
    st->wm = p->wm;
}

int css_mehr_geerbt(int prop) {
    switch (prop) {
    case P_TEXT_SHADOW: case P_WORD_SPACING: case P_DIRECTION: case P_TAB_SIZE: case P_QUOTES: case P_FONT_VARIANT: case P_FONT_VARIANT_CAPS:
    case P_POINTER_EVENTS: case P_ACCENT_COLOR: case P_CARET_COLOR: case P_CAPTION_SIDE: case P_EMPTY_CELLS: case P_WRITING_MODE: case P_TEXT_ORIENTATION: return 1;
    default: return 0;
    }
}

int css_mehr_kopieren(struct style* st, int prop, const struct style* s) {
    switch (prop) {
    case P_OUTLINE: st->outline_w = s->outline_w; st->outline_style = s->outline_style; st->outline_auto = s->outline_auto; st->outline_color = s->outline_color; return 1;
    case P_OUTLINE_WIDTH: st->outline_w = s->outline_w; return 1;
    case P_OUTLINE_STYLE: st->outline_style = s->outline_style; st->outline_auto = s->outline_auto; return 1;
    case P_OUTLINE_COLOR: st->outline_color = s->outline_color; return 1;
    case P_OUTLINE_OFFSET: st->outline_offset = s->outline_offset; st->outline_innen = s->outline_innen; return 1;
    case P_TEXT_SHADOW: st->text_shadow = s->text_shadow; return 1;
    case P_WORD_SPACING: st->word_spacing = s->word_spacing; st->ws_pct = s->ws_pct; return 1;
    case P_TEXT_DECORATION_COLOR: st->deco_farbe = s->deco_farbe; return 1;
    case P_TEXT_DECORATION_STYLE: st->deco_stil = s->deco_stil; return 1;
    case P_TEXT_DECORATION_THICKNESS: st->deco_dicke = s->deco_dicke; return 1;
    case P_TEXT_UNDERLINE_OFFSET: st->underline_off = s->underline_off; return 1;
    case P_BG_CLIP: st->bg_clip = s->bg_clip; return 1;
    case P_BG_ORIGIN: st->bg_origin = s->bg_origin; return 1;
    case P_BG_ATTACHMENT: st->bg_fixed = s->bg_fixed; return 1;
    case P_OBJECT_POSITION: st->obj_x = s->obj_x; st->obj_y = s->obj_y; return 1;
    case P_TABLE_LAYOUT: st->table_fixed = s->table_fixed; return 1;
    case P_CAPTION_SIDE: st->caption_unten = s->caption_unten; return 1;
    case P_EMPTY_CELLS: st->empty_hide = s->empty_hide; return 1;
    case P_POINTER_EVENTS: st->pointer_none = s->pointer_none; return 1;
    case P_USER_SELECT: st->select_none = s->select_none; return 1;
    case P_ISOLATION: st->isolate = s->isolate; return 1;
    case P_LINE_CLAMP: st->line_clamp = s->line_clamp; return 1;
    case P_BOX_ORIENT: st->box_vertikal = s->box_vertikal; return 1;
    case P_COUNTER_RESET: st->counter_reset = s->counter_reset; return 1;
    case P_COUNTER_INCREMENT: st->counter_inc = s->counter_inc; return 1;
    case P_COUNTER_SET: st->counter_set = s->counter_set; return 1;
    case P_QUOTES: st->quotes = s->quotes; return 1;
    case P_DIRECTION: st->rtl = s->rtl; return 1;
    case P_TAB_SIZE: st->tab_size = s->tab_size; return 1;
    case P_FONT_VARIANT: case P_FONT_VARIANT_CAPS: st->small_caps = s->small_caps; return 1;
    case P_ACCENT_COLOR: st->accent = s->accent; return 1;
    case P_CARET_COLOR: st->caret = s->caret; return 1;
    case P_WRITING_MODE: st->wm = s->wm; return 1;
    default: return prop >= P_OUTLINE;    /* nur gelesene Eigenschaften: nichts zu kopieren */
    }
}

/* Gaensefuesschen/Zaehler-Listen: Rohtext; "none" = 0 */
static const char* liste(const char* v, int vlen, int* ok) {
    int l; const char* p = roh(v, vlen, &l);
    *ok = l > 0;
    if (l <= 0 || kw(p, l, "none")) return 0;
    return css_dup(p, l);
}

int css_mehr_anwenden(struct style* st, int prop, const char* v, int vlen, const struct vctx* cx, const struct style* parent) {
    const char* e = v + vlen; const char* w; int n;
    int l; const char* r = roh(v, vlen, &l);
    switch (prop) {
    case P_OUTLINE: {
        /* Breite, Stil, Farbe in beliebiger Reihenfolge; fehlende Teile auf Anfangswerte */
        int bw = 3, bs = BS_NONE, ok = 1; uint32_t bc = COL_CURRENT; const char* p = v;
        while ((n = wort(&p, e, &w)) > 0) {
            int s = stil_wort(w, n); if (s >= 0) { bs = s; continue; }
            int b = breite_wort(w, n, cx); if (b >= 0) { bw = b; continue; }
            uint32_t c; if (css_farbe(w, w + n, &c) == n) { bc = c; continue; }
            if (kw(w, n, "invert")) { bc = COL_CURRENT; continue; }
            ok = 0; break;
        }
        if (ok) { st->outline_w = (uint8_t)bw; st->outline_auto = bs == 100; st->outline_style = (uint8_t)(bs == 100 ? BS_SOLID : bs); st->outline_color = bc; }
        return 1;
    }
    case P_OUTLINE_WIDTH: { int b = l > 0 ? breite_wort(r, l, cx) : -1; if (b >= 0) st->outline_w = (uint8_t)b; return 1; }
    case P_OUTLINE_STYLE: { int s = l > 0 ? stil_wort(r, l) : -1; if (s >= 0) { st->outline_auto = s == 100; st->outline_style = (uint8_t)(s == 100 ? BS_SOLID : s); } return 1; }
    case P_OUTLINE_COLOR: { uint32_t c; if (kw(r, l, "invert")) st->outline_color = COL_CURRENT; else if (css_farbe(r, r + l, &c) == l && l) st->outline_color = c; return 1; }
    case P_OUTLINE_OFFSET: {
        if (kw(r, l, "inset")) { st->outline_innen = 1; st->outline_offset = 0; return 1; }
        struct len x; if (css_laenge(r, r + l, cx, &x) == l && l && x.k == LEN_PX && !x.pct) { st->outline_offset = (int16_t)x.px; st->outline_innen = 0; }
        return 1;
    }
    case P_TEXT_SHADOW: { if (l <= 0) return 1; st->text_shadow = kw(r, l, "none") ? 0 : css_dup(r, l); return 1; }
    case P_WORD_SPACING: {
        if (kw(r, l, "normal")) { st->word_spacing = 0; st->ws_pct = 0; return 1; }
        struct len x; if (css_laenge(r, r + l, cx, &x) == l && l && x.k == LEN_PX) { st->word_spacing = (int16_t)x.px; st->ws_pct = (uint16_t)(x.pct > 0 ? x.pct : 0); }   /* Prozent: der Schriftgroesse des Textes (bleibt beim Erben Prozent) */
        return 1;
    }
    case P_TEXT_DECORATION_COLOR: { uint32_t c; if (l && css_farbe(r, r + l, &c) == l) { st->deco_farbe = c; st->deco_eigen |= 1; } return 1; }
    case P_TEXT_DECORATION_STYLE: { int s = l ? deko_stil_wort(r, l) : -1; if (s >= 0) { st->deco_stil = (uint8_t)s; st->deco_eigen |= 2; } return 1; }
    case P_TEXT_DECORATION_THICKNESS: {
        if (kw(r, l, "auto") || kw(r, l, "from-font")) { st->deco_dicke = -1; return 1; }
        struct len x; if (l && css_laenge(r, r + l, cx, &x) == l && x.k == LEN_PX) { int d = x.px + (x.pct ? st->font_px * x.pct / 1000 : 0); st->deco_dicke = (int16_t)(d < 0 ? 0 : d); }
        return 1;
    }
    case P_TEXT_UNDERLINE_OFFSET: {
        if (kw(r, l, "auto")) { st->underline_off = -32768; return 1; }
        struct len x; if (l && css_laenge(r, r + l, cx, &x) == l && x.k == LEN_PX) st->underline_off = (int16_t)(x.px + (x.pct ? st->font_px * x.pct / 1000 : 0));
        return 1;
    }
    case P_TEXT_DECORATION: case P_TEXT_DECORATION_LINE: {
        /* Kurzform: Farbe und Stil hier, die Linien liest cssprop.c weiter */
        if (prop == P_TEXT_DECORATION) {
            const char* p = v; int stil = DS_SOLID; uint32_t far = 0; int hat_f = 0;
            while ((n = wort(&p, e, &w)) > 0) {
                int s = deko_stil_wort(w, n); if (s >= 0) { stil = s; continue; }
                uint32_t c; if (css_farbe(w, w + n, &c) == n && !kw(w, n, "underline") && !kw(w, n, "overline") && !kw(w, n, "none")) { far = c; hat_f = 1; }
            }
            st->deco_stil = (uint8_t)stil; st->deco_farbe = hat_f ? far : 0; st->deco_eigen = (uint8_t)((hat_f ? 1 : 0) | 2);
        }
        return 0;
    }
    case P_BG_CLIP: case P_BG_ORIGIN: {
        /* Liste: erste Angabe zaehlt (eine Hintergrundebene) */
        const char* p = v; if ((n = wort(&p, e, &w)) <= 0) return 1;
        int c = -1;
        if (kw(w, n, "border-box")) c = prop == P_BG_CLIP ? 0 : 1;
        else if (kw(w, n, "padding-box")) c = prop == P_BG_CLIP ? 1 : 0;
        else if (kw(w, n, "content-box")) c = 2;
        else if (kw(w, n, "text") && prop == P_BG_CLIP) c = 3;
        if (c >= 0) { if (prop == P_BG_CLIP) st->bg_clip = (uint8_t)c; else st->bg_origin = (uint8_t)c; }
        return 1;
    }
    case P_BG_ATTACHMENT: { const char* p = v; if ((n = wort(&p, e, &w)) > 0) st->bg_fixed = kw(w, n, "fixed"); return 1; }
    case P_OBJECT_POSITION: { struct len x, y; if (position_lesen(v, e, cx, &x, &y)) { st->obj_x = x; st->obj_y = y; } return 1; }
    case P_TABLE_LAYOUT: { if (kw(r, l, "fixed")) st->table_fixed = 1; else if (kw(r, l, "auto")) st->table_fixed = 0; return 1; }
    case P_CAPTION_SIDE: { if (kw(r, l, "bottom")) st->caption_unten = 1; else if (kw(r, l, "top")) st->caption_unten = 0; return 1; }
    case P_EMPTY_CELLS: { if (kw(r, l, "hide")) st->empty_hide = 1; else if (kw(r, l, "show")) st->empty_hide = 0; return 1; }
    case P_POINTER_EVENTS: { if (l) st->pointer_none = kw(r, l, "none"); return 1; }
    case P_USER_SELECT: { if (kw(r, l, "none")) st->select_none = 1; else if (kw(r, l, "auto") || kw(r, l, "text") || kw(r, l, "all") || kw(r, l, "contain")) st->select_none = 0; return 1; }
    case P_ISOLATION: { st->isolate = kw(r, l, "isolate"); return 1; }
    case P_LINE_CLAMP: {
        if (kw(r, l, "none")) { st->line_clamp = 0; return 1; }
        int x; int k = css_zahl1000(r, r + l, &x);
        if (k > 0 && x >= 1000) { x /= 1000; st->line_clamp = (uint8_t)(x > 255 ? 255 : x); }
        return 1;
    }
    case P_BOX_ORIENT: { st->box_vertikal = kw(r, l, "vertical") || kw(r, l, "block-axis"); return 1; }
    case P_COUNTER_RESET: { int ok; const char* q = liste(v, vlen, &ok); if (ok) st->counter_reset = q; return 1; }
    case P_COUNTER_INCREMENT: { int ok; const char* q = liste(v, vlen, &ok); if (ok) st->counter_inc = q; return 1; }
    case P_COUNTER_SET: { int ok; const char* q = liste(v, vlen, &ok); if (ok) st->counter_set = q; return 1; }
    case P_QUOTES: { if (kw(r, l, "auto")) st->quotes = 0; else if (kw(r, l, "none")) st->quotes = ""; else if (l) st->quotes = css_dup(r, l); return 1; }
    case P_DIRECTION: { if (kw(r, l, "rtl")) st->rtl = 1; else if (kw(r, l, "ltr")) st->rtl = 0; return 1; }
    case P_WRITING_MODE: {   /* auch die alten SVG-/IE-Werte (lr, tb-rl, ...) */
        if (kw(r, l, "horizontal-tb") || kw(r, l, "lr") || kw(r, l, "lr-tb") || kw(r, l, "rl") || kw(r, l, "rl-tb")) st->wm = WM_H;
        else if (kw(r, l, "vertical-rl") || kw(r, l, "tb") || kw(r, l, "tb-rl")) st->wm = WM_VRL;
        else if (kw(r, l, "vertical-lr") || kw(r, l, "tb-lr")) st->wm = WM_VLR;
        else if (kw(r, l, "sideways-rl")) st->wm = WM_SRL;
        else if (kw(r, l, "sideways-lr")) st->wm = WM_SLR;
        return 1;
    }
    case P_TEXT_ORIENTATION: return 1;     /* mixed/upright/sideways: Latin wird immer gedreht gesetzt */
    case P_TAB_SIZE: {
        int x; int k = css_zahl1000(r, r + l, &x);
        if (k == l && l && x >= 0) { x /= 1000; st->tab_size = (uint8_t)(x > 64 ? 64 : x); }
        else { struct len y; if (l && css_laenge(r, r + l, cx, &y) == l && y.k == LEN_PX) { int sp = st->font_px / 3 > 0 ? st->font_px / 3 : 1; int t = y.px / sp; st->tab_size = (uint8_t)(t > 64 ? 64 : t < 0 ? 0 : t); } }
        return 1;
    }
    case P_FONT_VARIANT: case P_FONT_VARIANT_CAPS: {
        const char* p = v; int sc = 0;
        while ((n = wort(&p, e, &w)) > 0) if (kw(w, n, "small-caps") || kw(w, n, "all-small-caps")) sc = 1;
        st->small_caps = (uint8_t)sc;
        return 1;
    }
    case P_ACCENT_COLOR: case P_CARET_COLOR: {
        uint32_t c = 0;
        if (!kw(r, l, "auto")) { if (!l || css_farbe(r, r + l, &c) != l) return 1; c = farbe_aufl(c, st); if (!c) c = 0x01u; }
        if (prop == P_ACCENT_COLOR) st->accent = c; else st->caret = c;
        return 1;
    }
    default:
        if (prop >= P_OUTLINE) return 1;    /* bekannt, ohne Wirkung */
        return 0;
    }
    (void)parent; (void)px_von; (void)ist_ws_c;
}

/* nach der Kaskade: Farben aufloesen, Dekoration an Nachfahren weitergeben (Farbe/Stil der dekorierenden Box) */
void css_mehr_ende(struct style* st, const struct style* parent, int deko_vom_eltern) {
    if (!parent) {   /* zweiter Durchlauf (Inline-Stil nachtraeglich): nur Farben aufloesen */
        if ((st->deco_eigen & 1) && st->deco_farbe == COL_CURRENT) st->deco_farbe = st->color;
        return;
    }
    int eigene_linien = st->decoration & ~(deko_vom_eltern ? parent->decoration : 0);
    if (st->deco_eigen & 1) st->deco_farbe = farbe_aufl(st->deco_farbe, st);
    else if (eigene_linien) st->deco_farbe = 0;
    if (deko_vom_eltern && parent && !eigene_linien && !(st->deco_eigen & 3)) {
        /* nur geerbte Linien: Farbe und Stil des Vorfahren, sonst zeichnet die Unterstreichung in der Textfarbe des Kindes */
        st->deco_farbe = parent->deco_farbe ? parent->deco_farbe : parent->color;
        st->deco_stil = parent->deco_stil; st->deco_dicke = parent->deco_dicke; st->underline_off = parent->underline_off;
    }
    if (st->deco_farbe == COL_CURRENT) st->deco_farbe = st->color;

}
