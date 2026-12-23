/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#pragma GCC optimize("O2")
#include "cssint.h"
#include "wfont.h"
#include "string.h"
#include "utf8.h"
#include "text.h"

/* ─── Eigenschaftsnamen ─── */
struct pname { const char* n; int len; int id; };
static struct pname g_pnames[P_ANZAHL];
static int g_pn_n;
static int g_first[128];            /* erster Index je Anfangsbuchstabe (nach Sortierung nach Buchstabe) */

static void pnames_init(void) {
    if (g_pn_n) return;
    int n = 0;
#define X(ID_, name) g_pnames[n].n = name; g_pnames[n].len = (int)sizeof(name) - 1; g_pnames[n].id = P_##ID_; n++;
    CSS_PROPS(X)
#undef X
    g_pn_n = n;
}

uint32_t css_namenhash(const char* s, int len) { uint32_t h = 2166136261u; for (int i = 0; i < len; i++) { h ^= (unsigned char)s[i]; h *= 16777619u; } return h ? h : 1; }

int css_prop_id(const char* name, int len) {
    pnames_init();
    if (len >= 2 && name[0] == '-' && name[1] == '-') return P_CUSTOM;
    /* Herstellerpraefixe fuer einige Eigenschaften */
    if (len > 8 && name[0] == '-' && name[1] == 'w' && name[2] == 'e' && name[3] == 'b' && name[4] == 'k' && name[5] == 'i' && name[6] == 't' && name[7] == '-') {
        const char* r = name + 8; int rl = len - 8;
        return css_prop_id(r, rl);
        return P_NONE;
    }
    for (int i = 0; i < g_pn_n; i++) {
        if (g_pnames[i].len == len && css_ci_gleich(name, len, g_pnames[i].n)) return g_pnames[i].id;
    }
    return P_NONE;
}

/* ─── Anfangswerte / Vererbung ─── */
static struct len len_px(int px) { struct len l; l.px = px; l.pct = 0; l.k = LEN_PX; l.pad = 0; l.pfr = 0; return l; }
static struct len len_k(int k) { struct len l; l.px = 0; l.pct = 0; l.k = (uint8_t)k; l.pad = 0; l.pfr = 0; return l; }

void css_stil_grundwerte(struct style* st) {
    memset(st, 0, sizeof *st);
    st->display = STYLE_DISPLAY_INLINE;
    st->visibility = 1;
    st->color = 0xFF000000u;
    st->font_px = CSS_Z(16);
    st->weight = 400;
    st->opacity = 255;
    st->flex_shrink = 100;
    st->z_auto = 1;
    st->align_items = AL_NORMAL; st->justify = AL_NORMAL; st->align_content = AL_NORMAL; st->align_self = AL_AUTO;
    st->justify_items = AL_NORMAL; st->justify_self = AL_AUTO;
    st->list_type = LST_DISC;
    for (int i = 0; i < 4; i++) {
        st->margin[i] = len_px(0); st->padding[i] = len_px(0);
        st->inset[i] = len_k(LEN_AUTO);
        st->border_w[i] = 3; st->border_color[i] = COL_CURRENT; st->border_style[i] = BS_NONE;
    }
    st->max_w = len_k(LEN_NONE); st->max_h = len_k(LEN_NONE);
    st->flex_basis = len_k(LEN_AUTO);
    st->gap_r = len_px(0); st->gap_c = len_px(0); st->text_indent = len_px(0);
    st->col_span = 1; st->row_span = 1; st->tab_spacing = 2;
    css_mehr_grundwerte(st);
}

void css_stil_erben(struct style* st, const struct style* p) {
    if (!p) return;
    st->color = p->color; st->font_px = p->font_px; st->weight = p->weight; st->italic = p->italic; st->mono = p->mono;
    st->lh_kind = p->lh_kind; st->lh_val = p->lh_val; st->lh_fr = p->lh_fr; st->letter_spacing = p->letter_spacing;
    st->text_align = p->text_align; st->text_transform = p->text_transform; st->white_space = p->white_space;
    st->word_break = p->word_break; st->overflow_wrap = p->overflow_wrap; st->text_indent = p->text_indent;
    st->list_type = p->list_type; st->list_inside = p->list_inside; st->visibility = p->visibility; st->cursor = p->cursor; st->cursor_url = p->cursor_url; st->cursor_hx = p->cursor_hx; st->cursor_hy = p->cursor_hy;
    st->vars = p->vars; st->tab_spacing = p->tab_spacing; st->collapse = (uint8_t)(p->collapse & 1);
    css_mehr_erben(st, p);
}

/* ─── Wertlesen ─── */
static int kw(const char* v, int n, const char* w) { return css_ci_gleich(v, n, w); }

/* naechstes Wort (bis Leerraum/Komma) */
static int wort(const char** pp, const char* e, const char** w) {
    const char* p = css_ws(*pp, e);
    if (p >= e) { *pp = p; return 0; }
    const char* t = css_token_ende(p, e);
    if (t == p) t = p + 1;       /* einzelnes Satzzeichen wie "/" oder "," */
    *w = p; *pp = t;
    return (int)(t - p);
}

static int zahl_ganz(const char* v, const char* e, int* out) {
    int x; int n = css_zahl1000(v, e, &x);
    if (!n || (v + n < e && *(v + n) != ' ' && *(v + n) != ',' && *(v + n) != '/' && *(v + n) != '!')) return 0;
    *out = x / 1000; return n;
}

static int px_von_len(const struct len* l, int basis_pct_px) {
    return l->px + basis_pct_px * l->pct / 1000;
}

/* ─── Kantenwerte (1-4 Werte) ─── */
/* negative Zahl als eigener Wert (ausserhalb von calc() usw.)? Fuer Eigenschaften, die keine negativen Werte erlauben
   (padding, width/height, min-/max-): dann ist die ganze Deklaration ungueltig und wird verworfen (wie Chromium). */
static int auto_wert(const char* v, const char* e) {   /* Schluesselwort "auto" irgendwo im Wert (bei padding ungueltig) */
    for (const char* p = v; p + 4 <= e; p++) if ((p == v || p[-1] == ' ') && (p[0] | 32) == 'a' && (p[1] | 32) == 'u' && (p[2] | 32) == 't' && (p[3] | 32) == 'o' && (p + 4 == e || p[4] == ' ')) return 1;
    return 0;
}
static int neg_wert(const char* v, const char* e) {
    int tiefe = 0; char vor = ' ';
    for (const char* p = v; p < e; p++) {
        char c = *p;
        if (c == '(') tiefe++; else if (c == ')') { if (tiefe) tiefe--; }
        else if (!tiefe && c == '-' && (vor == ' ' || vor == '\t' || vor == '\n' || vor == ',') && p + 1 < e && ((p[1] >= '0' && p[1] <= '9') || p[1] == '.')) {
            /* "-0" ist erlaubt */
            const char* q = p + 1; int nicht_null = 0;
            while (q < e && ((*q >= '0' && *q <= '9') || *q == '.')) { if (*q >= '1' && *q <= '9') nicht_null = 1; q++; }
            if (nicht_null) return 1;
        }
        vor = c;
    }
    return 0;
}

static int kanten_lesen_len(const char* v, const char* e, const struct vctx* cx, struct len out[4], int auto_ok) {
    struct len t[4]; int n = 0;
    const char* p = v;
    for (;;) {
        p = css_ws(p, e);
        if (p >= e || n >= 4) break;
        struct len l;
        int c = css_laenge(p, e, cx, &l);
        if (!c) return 0;
        if (l.k == LEN_AUTO && !auto_ok) l = len_px(0);
        t[n++] = l; p += c;
    }
    if (n == 0) return 0;
    if (n == 1) { out[0] = out[1] = out[2] = out[3] = t[0]; }
    else if (n == 2) { out[0] = out[2] = t[0]; out[1] = out[3] = t[1]; }
    else if (n == 3) { out[0] = t[0]; out[1] = out[3] = t[1]; out[2] = t[2]; }
    else { out[0] = t[0]; out[1] = t[1]; out[2] = t[2]; out[3] = t[3]; }
    return 1;
}

static int stil_wort(const char* w, int n) {
    if (kw(w, n, "none") || kw(w, n, "hidden")) return kw(w, n, "none") ? BS_NONE : BS_NONE + 100;
    if (kw(w, n, "solid")) return BS_SOLID;
    if (kw(w, n, "dashed")) return BS_DASHED;
    if (kw(w, n, "dotted")) return BS_DOTTED;
    if (kw(w, n, "double")) return BS_DOUBLE;
    if (kw(w, n, "groove")) return BS_GROOVE;
    if (kw(w, n, "ridge")) return BS_RIDGE;
    if (kw(w, n, "inset")) return BS_INSET;
    if (kw(w, n, "outset")) return BS_OUTSET;
    return -1;
}

static void farbe_auflösen(struct style* st, uint32_t* c) { (void)st; (void)c; }

/* Rahmen einer Seite (side 0..3, oder -1 = alle) aus "breite stil farbe" */
static void rahmen_kurz(struct style* st, int side, const char* v, int vlen, const struct vctx* cx) {
    const char* e = v + vlen; const char* p = v; const char* w; int n;
    int bw = 3, bs = BS_NONE; uint32_t bc = COL_CURRENT;
    while ((n = wort(&p, e, &w)) > 0) {
        int s2 = stil_wort(w, n);
        if (s2 >= 0) { bs = s2 >= 100 ? BS_NONE : s2; continue; }
        struct len l; int c = css_laenge(w, w + n, cx, &l);
        if (c && l.k == LEN_PX) { bw = l.px < 0 ? 0 : l.px; if (bw > 250) bw = 250; continue; }
        uint32_t col; if (css_farbe(w, w + n, &col)) { bc = col; continue; }
    }
    for (int i = 0; i < 4; i++) if (side < 0 || side == i) { st->border_w[i] = (uint8_t)bw; st->border_style[i] = (uint8_t)bs; st->border_color[i] = bc; }
}

static void rundung_lesen(struct style* st, int ecke_von, int ecke_bis, const char* v, const char* e, const struct vctx* cx) {
    int16_t r[4]; int n = 0;
    const char* p = v;
    for (;;) {
        p = css_ws(p, e);
        if (p >= e || *p == '/' || n >= 4) break;
        struct len l; int c = css_laenge(p, e, cx, &l);
        if (!c) return;
        int16_t val;
        if (l.pct && !l.px) { int pc = l.pct / 10; val = (int16_t)(-(pc < 1 ? 1 : pc > 100 ? 100 : pc)); }
        else val = (int16_t)(l.px < 0 ? 0 : l.px > 9999 ? 9999 : l.px);
        r[n++] = val; p += c;
    }
    if (!n) return;
    int16_t o[4];
    if (n == 1) o[0] = o[1] = o[2] = o[3] = r[0];
    else if (n == 2) { o[0] = o[2] = r[0]; o[1] = o[3] = r[1]; }
    else if (n == 3) { o[0] = r[0]; o[1] = o[3] = r[1]; o[2] = r[2]; }
    else { o[0] = r[0]; o[1] = r[1]; o[2] = r[2]; o[3] = r[3]; }
    if (ecke_von == ecke_bis) st->radius[ecke_von] = o[0];
    else for (int i = 0; i < 4; i++) st->radius[i] = o[i];
}

static int anzeige_wort(const char* v, int n) {
    if (kw(v, n, "none")) return STYLE_DISPLAY_NONE;
    if (kw(v, n, "block") || kw(v, n, "flow-root") || kw(v, n, "table-caption") || kw(v, n, "-webkit-box") || kw(v, n, "details") || kw(v, n, "flow")) return STYLE_DISPLAY_BLOCK;
    if (kw(v, n, "inline") || kw(v, n, "ruby") || kw(v, n, "ruby-text") || kw(v, n, "ruby-base")) return STYLE_DISPLAY_INLINE;
    if (kw(v, n, "inline-block") || kw(v, n, "-webkit-inline-box")) return STYLE_DISPLAY_INLINE_BLOCK;
    if (kw(v, n, "flex") || kw(v, n, "-webkit-flex") || kw(v, n, "-ms-flexbox")) return STYLE_DISPLAY_FLEX;
    if (kw(v, n, "inline-flex") || kw(v, n, "-webkit-inline-flex")) return STYLE_DISPLAY_INLINE_FLEX;
    if (kw(v, n, "grid")) return STYLE_DISPLAY_GRID;
    if (kw(v, n, "inline-grid")) return STYLE_DISPLAY_INLINE_GRID;
    if (kw(v, n, "table")) return STYLE_DISPLAY_TABLE;
    if (kw(v, n, "inline-table")) return STYLE_DISPLAY_INLINE_TABLE;
    if (kw(v, n, "table-row")) return STYLE_DISPLAY_TABLE_ROW;
    if (kw(v, n, "table-cell")) return STYLE_DISPLAY_TABLE_CELL;
    if (kw(v, n, "table-row-group") || kw(v, n, "table-header-group") || kw(v, n, "table-footer-group")) return STYLE_DISPLAY_TABLE_ROWGROUP;
    if (kw(v, n, "table-column") || kw(v, n, "table-column-group")) return STYLE_DISPLAY_NONE;
    if (kw(v, n, "list-item")) return STYLE_DISPLAY_LIST_ITEM;
    if (kw(v, n, "contents")) return STYLE_DISPLAY_CONTENTS;
    return -1;
}

static int ausricht_wort(const char* w, int n, int fuer_self) {
    if (kw(w, n, "flex-start")) return AL_START;
    if (kw(w, n, "flex-end")) return AL_END;
    if (kw(w, n, "start") || kw(w, n, "self-start")) return AL_SSTART;
    if (kw(w, n, "end") || kw(w, n, "self-end")) return AL_SEND;
    if (kw(w, n, "left")) return AL_LEFT;
    if (kw(w, n, "right")) return AL_RIGHT;
    if (kw(w, n, "center")) return AL_CENTER;
    if (kw(w, n, "stretch")) return AL_STRETCH;
    if (kw(w, n, "baseline") || kw(w, n, "first")) return AL_BASELINE;
    if (kw(w, n, "space-between")) return AL_BETWEEN;
    if (kw(w, n, "space-around")) return AL_AROUND;
    if (kw(w, n, "space-evenly")) return AL_EVENLY;
    if (kw(w, n, "normal")) return AL_NORMAL;
    if (kw(w, n, "auto")) return fuer_self ? AL_AUTO : AL_NORMAL;
    return -1;
}

static void liste_stil(struct style* st, const char* v, int vlen) {
    const char* e = v + vlen; const char* p = v; const char* w; int n;
    int typ = -1, innen = -1;
    while ((n = wort(&p, e, &w)) > 0) {
        if (kw(w, n, "none")) typ = LST_NONE;
        else if (kw(w, n, "disc")) typ = LST_DISC;
        else if (kw(w, n, "circle")) typ = LST_CIRCLE;
        else if (kw(w, n, "square")) typ = LST_SQUARE;
        else if (kw(w, n, "decimal")) typ = LST_DECIMAL;
        else if (kw(w, n, "decimal-leading-zero")) typ = LST_DECIMAL_ZERO;
        else if (kw(w, n, "lower-alpha") || kw(w, n, "lower-latin")) typ = LST_LOWER_ALPHA;
        else if (kw(w, n, "upper-alpha") || kw(w, n, "upper-latin")) typ = LST_UPPER_ALPHA;
        else if (kw(w, n, "lower-roman")) typ = LST_LOWER_ROMAN;
        else if (kw(w, n, "upper-roman")) typ = LST_UPPER_ROMAN;
        else if (kw(w, n, "inside")) innen = 1;
        else if (kw(w, n, "outside")) innen = 0;
    }
    if (typ >= 0) st->list_type = (uint8_t)typ;
    if (innen >= 0) st->list_inside = (uint8_t)innen;
}

static void mono_erkennen(struct style* st, const char* v, int vlen) {
    /* Webschrift (@font-face): erster Familienname der Liste, der geladen ist */
    {
        const char* a = v; const char* end = v + vlen;
        while (a < end) {
            const char* b = a; char qq = 0;
            while (b < end && (*b == ' ' || *b == '\t' || *b == '\n')) b++;
            if (b < end && (*b == '"' || *b == '\'')) qq = *b;
            const char* z = b;
            if (qq) { z++; while (z < end && *z != qq) z++; if (z < end) z++; }
            while (z < end && *z != ',') z++;
            int id = wf_familie_suchen(b, (int)(z - b));
            if (id) { st->mono = (uint8_t)id; return; }
            /* Nov 2026: Systemschriften und Ersatz fuer verbreitete Namen (Arial -> Liberation Sans, Times -> Liberation Serif,
             * Courier -> Liberation Mono, sans-serif/serif/monospace ...): der erste bekannte Name der Liste gilt */
            int sid = txt_system_familie(b, (int)(z - b));
            if (sid >= 1) { st->mono = (uint8_t)sid; return; }
            if (sid == -1) { st->mono = 0; return; }
            a = z < end ? z + 1 : end;
        }
    }
    /* erster Familienname */
    const char* e = v + vlen; const char* p = css_ws(v, e);
    const char* q = p; char qq = 0;
    if (q < e && (*q == '"' || *q == '\'')) { qq = *q; q++; }
    const char* s = q;
    while (q < e && ((qq && *q != qq) || (!qq && *q != ','))) q++;
    int fl = (int)(q - s);
    int mono = 0;
    static const char* const M[] = { "mono", "courier", "consolas", "menlo", "monaco", "lucida console", "fira code", "source code", "jetbrains", "ibm plex mono", "dejavu sans mono", 0 };
    for (int i = 0; M[i] && !mono; i++) {
        int ml = (int)strlen(M[i]);
        for (int k = 0; k + ml <= fl; k++) { if (css_ci_praefix(s + k, fl - k, M[i])) { mono = 1; break; } }
    }
    /* generische Familie monospace irgendwo, aber nicht nach Sans-Namen: nur wenn kein anderes generisches davor */
    if (!mono) {
        for (int k = 0; k + 9 <= vlen; k++) if (css_ci_praefix(v + k, vlen - k, "monospace")) {
            int vor = 0;
            for (int j = 0; j + 5 <= k; j++) if (css_ci_praefix(v + j, vlen - j, "serif") || css_ci_praefix(v + j, vlen - j, "sans-serif") || css_ci_praefix(v + j, vlen - j, "system-ui")) vor = 1;
            if (!vor) mono = 1;
            break;
        }
    }
    st->mono = (uint8_t)mono;
}

static int schriftgroesse(const char* v, int n, const struct vctx* cx, int* out) {
    static const struct { const char* n; int px; } T[] = {
        {"xx-small", 9}, {"x-small", 10}, {"small", 13}, {"medium", 16}, {"large", 18}, {"x-large", 24}, {"xx-large", 32}, {"xxx-large", 48}, {0, 0} };
    for (int i = 0; T[i].n; i++) if (kw(v, n, T[i].n)) { *out = CSS_Z(T[i].px); return 1; }
    if (kw(v, n, "smaller")) { *out = (cx->font_px * 5 + 3) / 6; return 1; }
    if (kw(v, n, "larger")) { *out = (cx->font_px * 6 + 2) / 5; return 1; }
    struct len l; int c = css_laenge(v, v + n, cx, &l);
    if (!c || l.k != LEN_PX) return 0;
    int px = l.px + cx->font_px * l.pct / 1000;
    if (px < 0) px = 0;
    if (px > 400) px = 400;
    *out = px;
    return 1;
}

static void zeilenhoehe_lesen(struct style* st, const char* v, int n, const struct vctx* cx) {
    if (kw(v, n, "normal")) { st->lh_kind = 0; return; }
    int x; int c = css_zahl1000(v, v + n, &x);
    if (c == n) { st->lh_kind = 1; st->lh_val = (int16_t)(x / 10 > 3000 ? 3000 : x / 10); return; }      /* Faktor*100 */
    struct len l;
    c = css_laenge(v, v + n, cx, &l);
    if (!c || l.k != LEN_PX) return;
    /* em und Prozent bleiben Faktoren (beziehen sich auf die eigene Schrift) */
    const char* u = v + n - 1;
    if (*u == '%') { st->lh_kind = 1; st->lh_val = (int16_t)(l.pct / 10); return; }
    if (n >= 2 && css_ci_gleich(v + n - 2, 2, "em") && !(n >= 3 && css_ci_gleich(v + n - 3, 3, "rem"))) {
        int f = 0; css_zahl1000(v, v + n, &f); st->lh_kind = 1; st->lh_val = (int16_t)(f / 10); return;
    }
    st->lh_kind = 2; st->lh_val = (int16_t)(l.px < 0 ? 0 : l.px > 3000 ? 3000 : l.px); st->lh_fr = (int8_t)(l.px < 0 || l.px > 3000 ? 0 : l.pad);
}

static void gewicht_lesen(struct style* st, const char* v, int n, const struct style* parent) {
    if (kw(v, n, "normal")) st->weight = 400;
    else if (kw(v, n, "bold")) st->weight = 700;
    else if (kw(v, n, "bolder")) { int w = parent ? parent->weight : 400; st->weight = (uint16_t)(w < 400 ? 400 : w < 600 ? 700 : 900); }
    else if (kw(v, n, "lighter")) { int w = parent ? parent->weight : 400; st->weight = (uint16_t)(w > 700 ? 700 : w > 500 ? 400 : 100); }
    else { int x; if (zahl_ganz(v, v + n, &x) && x >= 1 && x <= 1000) st->weight = (uint16_t)x; }
}

static const char* erstes_zitat(const char* v, int vlen, int* out_len) {
    /* liest "..." oder '...' mit Escape-Sequenzen; Ergebnis in statischem Puffer (Latin-1) */
    static char buf[256];
    const char* e = v + vlen; const char* p = css_ws(v, e);
    if (p >= e || (*p != '"' && *p != '\'')) return 0;
    char q = *p++; int o = 0;
    while (p < e && *p != q && o < 250) {
        if (*p == '\\' && p + 1 < e) {
            p++;
            if ((*p >= '0' && *p <= '9') || (*p >= 'a' && *p <= 'f') || (*p >= 'A' && *p <= 'F')) {
                unsigned long cp = 0; int k = 0;
                while (p < e && k < 6 && ((*p >= '0' && *p <= '9') || (*p >= 'a' && *p <= 'f') || (*p >= 'A' && *p <= 'F'))) {
                    cp = cp * 16 + (unsigned long)((*p <= '9') ? *p - '0' : (*p | 32) - 'a' + 10); p++; k++;
                }
                if (p < e && *p == ' ') p++;
                if (cp == 0 || cp > 0x10FFFF) cp = 0xFFFD;
                o += utf8_schreiben((uint32_t)cp, buf + o);        /* UTF-8 (Nov 2026; vorher Latin-1, Icon-Schriften fielen weg) */
                continue;
            }
            if (*p == '\n') { p++; continue; }
            buf[o++] = *p++;
            continue;
        }
        buf[o++] = *p++;
    }
    buf[o] = 0; *out_len = o;
    return buf;
}

static void gitter_zeile(struct style* st, const char* v, int vlen, const struct vctx* cx);


/* ─── Hintergrundbild: Position, Groesse, Wiederholung ─── */
static int bg_pos_wort(const char* w, int n) {   /* 1 left, 2 right, 3 top, 4 bottom, 5 center, 0 sonst */
    return kw(w, n, "left") ? 1 : kw(w, n, "right") ? 2 : kw(w, n, "top") ? 3 : kw(w, n, "bottom") ? 4 : kw(w, n, "center") ? 5 : 0;
}
static void bg_pos_setzen(struct style* st, const char* t[2], int tn[2], int nt, const struct vctx* cx) {
    struct len x, y; x.px = 0; x.pct = 0; x.k = LEN_PX; x.pad = 0; x.pfr = 0; y = x;
    struct len v[2]; int kwd[2] = { 0, 0 };
    for (int i = 0; i < nt && i < 2; i++) {
        kwd[i] = bg_pos_wort(t[i], tn[i]);
        v[i].px = 0; v[i].pct = 0; v[i].k = LEN_PX; v[i].pad = 0; v[i].pfr = 0;
        if (!kwd[i]) { struct len l; if (css_laenge(t[i], t[i] + tn[i], cx, &l) && l.k == LEN_PX) v[i] = l; }
        else v[i].pct = (kwd[i] == 2 || kwd[i] == 4) ? 1000 : (kwd[i] == 5 ? 500 : 0);
    }
    if (nt == 1) {
        if (kwd[0] == 3 || kwd[0] == 4) { x.pct = 500; y = v[0]; }
        else { x = v[0]; y.pct = 500; }
    } else if (nt >= 2) {
        if (kwd[0] == 3 || kwd[0] == 4 || kwd[1] == 1 || kwd[1] == 2) { x = v[1]; y = v[0]; } else { x = v[0]; y = v[1]; }
    }
    st->bg_x = x; st->bg_y = y;
}
static void bg_groesse_setzen(struct style* st, const char* t[2], int tn[2], int nt, const struct vctx* cx) {
    st->bg_size_k = 0; st->bg_w.k = LEN_AUTO; st->bg_h.k = LEN_AUTO; st->bg_w.px = st->bg_w.pct = st->bg_h.px = st->bg_h.pct = 0;
    if (nt < 1) return;
    if (kw(t[0], tn[0], "cover")) { st->bg_size_k = 1; return; }
    if (kw(t[0], tn[0], "contain")) { st->bg_size_k = 2; return; }
    struct len a; a.k = LEN_AUTO; a.px = a.pct = 0; a.pad = 0; a.pfr = 0;
    struct len b = a;
    if (!kw(t[0], tn[0], "auto")) { if (!css_laenge(t[0], t[0] + tn[0], cx, &a)) return; }
    if (nt > 1 && !kw(t[1], tn[1], "auto")) { if (!css_laenge(t[1], t[1] + tn[1], cx, &b)) b.k = LEN_AUTO; }
    st->bg_size_k = 3; st->bg_w = a; st->bg_h = b;
}
static int bg_repeat_lesen(const char* w, int n, uint8_t* norep) {
    if (kw(w, n, "no-repeat")) { *norep = 3; return 1; }
    if (kw(w, n, "repeat") || kw(w, n, "space") || kw(w, n, "round")) { *norep = 0; return 1; }
    if (kw(w, n, "repeat-x")) { *norep = 2; return 1; }
    if (kw(w, n, "repeat-y")) { *norep = 1; return 1; }
    return 0;
}

/* Wert fuer inherit/initial/unset: Eigenschaft von src uebernehmen */
static void eigenschaft_kopieren(struct style* st, int prop, const struct style* s) {
    switch (prop) {
    case P_COLOR: st->color = s->color; break;
    case P_BG_COLOR: st->bg = s->bg; break;
    case P_BACKGROUND: st->bg = s->bg; st->bg_image = s->bg_image; st->bg_norep = s->bg_norep; st->bg_size_k = s->bg_size_k; st->bg_w = s->bg_w; st->bg_h = s->bg_h; st->bg_x = s->bg_x; st->bg_y = s->bg_y; break;
    case P_BG_SIZE: st->bg_size_k = s->bg_size_k; st->bg_w = s->bg_w; st->bg_h = s->bg_h; break;
    case P_BG_POSITION: st->bg_x = s->bg_x; st->bg_y = s->bg_y; break;
    case P_BG_REPEAT: st->bg_norep = s->bg_norep; break;
    case P_BG_IMAGE: st->bg_image = s->bg_image; break;
    case P_FONT_SIZE: st->font_px = s->font_px; break;
    case P_FONT_WEIGHT: st->weight = s->weight; break;
    case P_FONT_STYLE: st->italic = s->italic; break;
    case P_FONT_FAMILY: st->mono = s->mono; break;
    case P_LINE_HEIGHT: st->lh_kind = s->lh_kind; st->lh_val = s->lh_val; st->lh_fr = s->lh_fr; break;
    case P_LETTER_SPACING: st->letter_spacing = s->letter_spacing; break;
    case P_TEXT_ALIGN: st->text_align = s->text_align; st->ta_logisch = s->ta_logisch; st->justify_all = s->justify_all; break;
    case P_TEXT_DECORATION: case P_TEXT_DECORATION_LINE: st->decoration = s->decoration; break;
    case P_TEXT_TRANSFORM: st->text_transform = s->text_transform; break;
    case P_TEXT_INDENT: st->text_indent = s->text_indent; break;
    case P_WHITE_SPACE: st->white_space = s->white_space; break;
    case P_WORD_BREAK: st->word_break = s->word_break; break;
    case P_OVERFLOW_WRAP: case P_WORD_WRAP: st->overflow_wrap = s->overflow_wrap; break;
    case P_TEXT_OVERFLOW: st->text_overflow = s->text_overflow; break;
    case P_VERTICAL_ALIGN: st->valign = s->valign; break;
    case P_VISIBILITY: st->visibility = s->visibility; break;
    case P_DISPLAY: st->display = s->display; st->tab_art = s->tab_art; break;
    case P_POSITION: st->position = s->position; break;
    case P_TOP: st->inset[0] = s->inset[0]; break;
    case P_RIGHT: st->inset[1] = s->inset[1]; break;
    case P_BOTTOM: st->inset[2] = s->inset[2]; break;
    case P_LEFT: st->inset[3] = s->inset[3]; break;
    case P_INSET: for (int i = 0; i < 4; i++) st->inset[i] = s->inset[i]; break;
    case P_FLOAT: st->floating = s->floating; break;
    case P_CLEAR: st->clear = s->clear; break;
    case P_Z_INDEX: st->z_index = s->z_index; st->z_auto = s->z_auto; break;
    case P_WIDTH: st->width = s->width; break;
    case P_HEIGHT: st->height = s->height; break;
    case P_MIN_WIDTH: st->min_w = s->min_w; break;
    case P_MAX_WIDTH: st->max_w = s->max_w; break;
    case P_MIN_HEIGHT: st->min_h = s->min_h; break;
    case P_MAX_HEIGHT: st->max_h = s->max_h; break;
    case P_BOX_SIZING: st->box_sizing = s->box_sizing; break;
    case P_MARGIN: for (int i = 0; i < 4; i++) st->margin[i] = s->margin[i]; break;
    case P_MARGIN_T: st->margin[0] = s->margin[0]; break;
    case P_MARGIN_R: st->margin[1] = s->margin[1]; break;
    case P_MARGIN_B: st->margin[2] = s->margin[2]; break;
    case P_MARGIN_L: st->margin[3] = s->margin[3]; break;
    case P_PADDING: for (int i = 0; i < 4; i++) st->padding[i] = s->padding[i]; break;
    case P_PADDING_T: st->padding[0] = s->padding[0]; break;
    case P_PADDING_R: st->padding[1] = s->padding[1]; break;
    case P_PADDING_B: st->padding[2] = s->padding[2]; break;
    case P_PADDING_L: st->padding[3] = s->padding[3]; break;
    case P_BORDER: case P_BORDER_WIDTH: case P_BORDER_STYLE: case P_BORDER_COLOR:
        for (int i = 0; i < 4; i++) { st->border_w[i] = s->border_w[i]; st->border_style[i] = s->border_style[i]; st->border_color[i] = s->border_color[i]; } break;
    case P_BORDER_T: st->border_w[0] = s->border_w[0]; st->border_style[0] = s->border_style[0]; st->border_color[0] = s->border_color[0]; break;
    case P_BORDER_R: st->border_w[1] = s->border_w[1]; st->border_style[1] = s->border_style[1]; st->border_color[1] = s->border_color[1]; break;
    case P_BORDER_B: st->border_w[2] = s->border_w[2]; st->border_style[2] = s->border_style[2]; st->border_color[2] = s->border_color[2]; break;
    case P_BORDER_L: st->border_w[3] = s->border_w[3]; st->border_style[3] = s->border_style[3]; st->border_color[3] = s->border_color[3]; break;
    case P_BORDER_RADIUS: for (int i = 0; i < 4; i++) st->radius[i] = s->radius[i]; break;
    case P_OVERFLOW: st->overflow_x = s->overflow_x; st->overflow_y = s->overflow_y; break;
    case P_OVERFLOW_X: st->overflow_x = s->overflow_x; break;
    case P_CONTAINER_TYPE: case P_CONTAINER: st->cq_typ = s->cq_typ; if (prop == P_CONTAINER_TYPE) break; /* fallthrough */
    case P_CONTAINER_NAME: st->cq_name[0] = s->cq_name[0]; st->cq_name[1] = s->cq_name[1]; break;
    case P_SCROLL_BEHAVIOR: st->scroll_smooth = s->scroll_smooth; break;
    case P_OVERFLOW_Y: st->overflow_y = s->overflow_y; break;
    case P_OPACITY: st->opacity = s->opacity; break;
    case P_FLEX: st->flex_grow = s->flex_grow; st->flex_shrink = s->flex_shrink; st->flex_basis = s->flex_basis; break;
    case P_FLEX_GROW: st->flex_grow = s->flex_grow; break;
    case P_FLEX_SHRINK: st->flex_shrink = s->flex_shrink; break;
    case P_FLEX_BASIS: st->flex_basis = s->flex_basis; break;
    case P_FLEX_DIRECTION: st->flex_dir = s->flex_dir; break;
    case P_FLEX_WRAP: st->flex_wrap = s->flex_wrap; break;
    case P_ORDER: st->order = s->order; break;
    case P_JUSTIFY_CONTENT: st->justify = s->justify; break;
    case P_ALIGN_ITEMS: st->align_items = s->align_items; break;
    case P_ALIGN_SELF: st->align_self = s->align_self; break;
    case P_ALIGN_CONTENT: st->align_content = s->align_content; break;
    case P_GAP: st->gap_r = s->gap_r; st->gap_c = s->gap_c; break;
    case P_ROW_GAP: st->gap_r = s->gap_r; break;
    case P_COLUMN_GAP: st->gap_c = s->gap_c; break;
    case P_LIST_STYLE: case P_LIST_STYLE_TYPE: st->list_type = s->list_type; break;
    case P_BOX_SHADOW: st->box_shadow = s->box_shadow; break;
    case P_CONTENT: st->content = s->content; break;
    case P_ASPECT_RATIO: st->aspect_w = s->aspect_w; st->aspect_h = s->aspect_h; break;
    case P_OBJECT_FIT: st->object_fit = s->object_fit; break;
    default: if (!css_mehr_kopieren(st, prop, s)) css_neu_kopieren(st, prop, s); break;
    }
}

static int ist_geerbt(int prop) {
    switch (prop) {
    case P_COLOR: case P_FONT_SIZE: case P_FONT_WEIGHT: case P_FONT_STYLE: case P_FONT_FAMILY: case P_LINE_HEIGHT: case P_LETTER_SPACING:
    case P_TEXT_ALIGN: case P_TEXT_TRANSFORM: case P_TEXT_INDENT: case P_WHITE_SPACE: case P_WORD_BREAK: case P_OVERFLOW_WRAP: case P_WORD_WRAP:
    case P_CURSOR: case P_VISIBILITY: case P_LIST_STYLE: case P_LIST_STYLE_TYPE: case P_LIST_STYLE_POSITION: case P_BORDER_COLLAPSE: case P_BORDER_SPACING:
        return 1;
    default: return css_mehr_geerbt(prop);
    }
}

static struct style g_anfang;
static int g_anfang_da;

void css_prop_anwenden(struct style* st, int prop, const char* v, int vlen, const struct vctx* cx, const struct style* parent) {
    const char* e = v + vlen;
    const char* w; int n;
    /* globale Stichwoerter */
    {
        const char* p = css_ws(v, e);
        int l = (int)(e - p);
        while (l > 0 && (p[l - 1] == ' ' || p[l - 1] == '\n' || p[l - 1] == '\t' || p[l - 1] == '\r')) l--;
        int inh = kw(p, l, "inherit"), ini = kw(p, l, "initial"), uns = kw(p, l, "unset"), rev = kw(p, l, "revert") || kw(p, l, "revert-layer");
        if (inh || ini || uns || rev) {
            if (!g_anfang_da) { css_stil_grundwerte(&g_anfang); g_anfang_da = 1; }
            const struct style* src = (inh || (uns && ist_geerbt(prop))) ? (parent ? parent : &g_anfang) : &g_anfang;
            eigenschaft_kopieren(st, prop, src);
            return;
        }
    }
    if ((prop >= P_OUTLINE || prop == P_TEXT_DECORATION || prop == P_TEXT_DECORATION_LINE) && css_mehr_anwenden(st, prop, v, vlen, cx, parent)) return;
    if (prop >= P_TRANSFORM && css_neu_anwenden(st, prop, v, vlen, cx)) return;
    if ((prop == P_COLUMN_GAP || prop == P_GRID_COLUMN_GAP || prop == P_GAP || prop == P_GRID_GAP)) css_neu_anwenden(st, prop, v, vlen, cx);
    {   /* Herkunft logisch/physisch merken (writing-mode: logische Angaben werden im senkrechten Fluss nicht umgestellt) */
        uint32_t setz = 0, weg = 0;
        switch (prop) {
        case P_WIDTH: weg = LG_W; break;  case P_INLINE_SIZE: setz = LG_W; break;
        case P_HEIGHT: weg = LG_H; break; case P_BLOCK_SIZE: setz = LG_H; break;
        case P_MIN_WIDTH: weg = LG_MINW; break; case P_MIN_INLINE_SIZE: setz = LG_MINW; break;
        case P_MAX_WIDTH: weg = LG_MAXW; break; case P_MAX_INLINE_SIZE: setz = LG_MAXW; break;
        case P_MARGIN: weg = LG_M(0) | LG_M(1) | LG_M(2) | LG_M(3); break;
        case P_MARGIN_T: case P_MARGIN_R: case P_MARGIN_B: case P_MARGIN_L: weg = LG_M(prop - P_MARGIN_T); break;
        case P_MARGIN_BLOCK: setz = LG_M(0) | LG_M(2); break; case P_MARGIN_INLINE: setz = LG_M(1) | LG_M(3); break;
        case P_MARGIN_BLOCK_START: setz = LG_M(0); break; case P_MARGIN_BLOCK_END: setz = LG_M(2); break;
        case P_MARGIN_INLINE_START: setz = LG_M(3); break; case P_MARGIN_INLINE_END: setz = LG_M(1); break;
        case P_PADDING: weg = LG_P(0) | LG_P(1) | LG_P(2) | LG_P(3); break;
        case P_PADDING_T: case P_PADDING_R: case P_PADDING_B: case P_PADDING_L: weg = LG_P(prop - P_PADDING_T); break;
        case P_PADDING_BLOCK: setz = LG_P(0) | LG_P(2); break; case P_PADDING_INLINE: setz = LG_P(1) | LG_P(3); break;
        case P_PADDING_BLOCK_START: setz = LG_P(0); break; case P_PADDING_BLOCK_END: setz = LG_P(2); break;
        case P_PADDING_INLINE_START: setz = LG_P(3); break; case P_PADDING_INLINE_END: setz = LG_P(1); break;
        case P_INSET: weg = LG_I(0) | LG_I(1) | LG_I(2) | LG_I(3); break;
        case P_TOP: case P_RIGHT: case P_BOTTOM: case P_LEFT: weg = LG_I(prop - P_TOP); break;
        case P_INSET_BLOCK: setz = LG_I(0) | LG_I(2); break; case P_INSET_INLINE: setz = LG_I(1) | LG_I(3); break;
        default: break;
        }
        st->logisch = (st->logisch & ~weg) | setz;
    }
    switch (prop) {
    case P_COLOR: { uint32_t c; if (css_farbe(v, e, &c)) st->color = (c == COL_CURRENT) ? (parent ? parent->color : 0xFF000000u) : c; break; }
    case P_BG_COLOR: { uint32_t c; if (css_farbe(v, e, &c)) st->bg = (c == COL_CURRENT) ? st->color : c; break; }
    case P_BACKGROUND: {
        const char* p = v; st->bg = 0; st->bg_image = 0;
        st->bg_norep = 0; st->bg_size_k = 0; st->bg_x.px = st->bg_x.pct = st->bg_y.px = st->bg_y.pct = 0; st->bg_x.k = st->bg_y.k = LEN_PX;
        const char* pt[2]; int ptn[2], npt = 0; const char* sz[2]; int szn[2], nsz = 0; int in_size = 0;
        uint8_t norep = 0; int hat_url = 0, schicht_url = 0, angewandt = 0;
        const char* bi_a = 0; const char* bi_e = 0;     /* alle Bildebenen zusammen (mit Kommas dazwischen) */
        for (;;) {
            n = wort(&p, e, &w);
            int ende = n <= 0 || (n == 1 && w[0] == ',');
            if (ende) {
                /* Position/Groesse/Wiederholung gelten von der Ebene mit url(); ohne url von der ersten */
                if ((schicht_url && !hat_url) || (!angewandt && !hat_url && !schicht_url)) {
                    if (npt) bg_pos_setzen(st, pt, ptn, npt, cx);
                    if (nsz) bg_groesse_setzen(st, sz, szn, nsz, cx);
                    st->bg_norep = norep;
                    angewandt = 1;
                    if (schicht_url) hat_url = 1;
                }
                npt = 0; nsz = 0; in_size = 0; norep = 0; schicht_url = 0;
                if (n <= 0) break;
                continue;
            }
            uint32_t c;
            if (n == 1 && w[0] == '/') { in_size = 1; continue; }
            int bild = css_ci_praefix(w, n, "url(") || css_ci_praefix(w, n, "linear-gradient(") || css_ci_praefix(w, n, "radial-gradient(") ||
                       css_ci_praefix(w, n, "repeating-linear-gradient(") || css_ci_praefix(w, n, "conic-gradient(");
            if (bild) {
                if (!bi_a) bi_a = w;
                bi_e = w + n;
                if (css_ci_praefix(w, n, "url(")) schicht_url = 1;
                continue;
            }
            if (in_size) { if (nsz < 2) { sz[nsz] = w; szn[nsz] = n; nsz++; } continue; }
            if (bg_repeat_lesen(w, n, &norep)) continue;
            if (kw(w, n, "scroll") || kw(w, n, "fixed") || kw(w, n, "local") || kw(w, n, "border-box") || kw(w, n, "padding-box") || kw(w, n, "content-box") || kw(w, n, "none")) continue;
            if (css_farbe(w, w + n, &c)) { st->bg = (c == COL_CURRENT) ? st->color : c; continue; }
            if (npt < 2) { pt[npt] = w; ptn[npt] = n; npt++; }
        }
        if (bi_a) st->bg_image = css_dup(bi_a, (int)(bi_e - bi_a));
        break;
    }
    case P_BG_SIZE: {
        const char* p = v; const char* t[2]; int tn[2], nt = 0;
        while ((n = wort(&p, e, &w)) > 0 && nt < 2) { if (n == 1 && w[0] == ',') break; t[nt] = w; tn[nt] = n; nt++; }
        bg_groesse_setzen(st, t, tn, nt, cx);
        break;
    }
    case P_BG_POSITION: {
        const char* p = v; const char* t[2]; int tn[2], nt = 0;
        while ((n = wort(&p, e, &w)) > 0 && nt < 2) { if (n == 1 && w[0] == ',') break; t[nt] = w; tn[nt] = n; nt++; }
        st->bg_x.px = st->bg_x.pct = st->bg_y.px = st->bg_y.pct = 0; st->bg_x.k = st->bg_y.k = LEN_PX;
        bg_pos_setzen(st, t, tn, nt, cx);
        break;
    }
    case P_BG_REPEAT: {
        const char* p = css_ws(v, e); const char* t1 = css_token_ende(p, e); const char* p2 = css_ws(t1, e); const char* t2 = css_token_ende(p2, e);
        uint8_t a = 0;
        if (p2 < t2 && kw(p, (int)(t1 - p), "repeat") && kw(p2, (int)(t2 - p2), "no-repeat")) a = 2;       /* waagerecht ja, senkrecht nein */
        else if (p2 < t2 && kw(p, (int)(t1 - p), "no-repeat") && kw(p2, (int)(t2 - p2), "repeat")) a = 1;
        else if (p2 < t2 && kw(p, (int)(t1 - p), "no-repeat") && kw(p2, (int)(t2 - p2), "no-repeat")) a = 3;
        else bg_repeat_lesen(p, (int)(t1 - p), &a);
        st->bg_norep = a;
        break;
    }
    case P_BG_IMAGE: {
        const char* p = css_ws(v, e);
        if (css_ci_praefix(p, (int)(e - p), "none")) { st->bg_image = 0; break; }
        if (css_ci_praefix(p, (int)(e - p), "url(") || strstr(p, "gradient(")) st->bg_image = css_dup(p, (int)(e - p));
        break;
    }
    case P_FONT_SIZE: { int px; const char* p = css_ws(v, e); const char* t = css_token_ende(p, e); if (schriftgroesse(p, (int)(t - p), cx, &px)) st->font_px = (int16_t)px; break; }
    case P_FONT_WEIGHT: { const char* p = css_ws(v, e); const char* t = css_token_ende(p, e); gewicht_lesen(st, p, (int)(t - p), parent); break; }
    case P_FONT_STYLE: { const char* p = css_ws(v, e); const char* t = css_token_ende(p, e); int l = (int)(t - p);
        if (kw(p, l, "italic") || kw(p, l, "oblique")) st->italic = 1; else if (kw(p, l, "normal")) st->italic = 0; break; }
    case P_FONT_FAMILY: mono_erkennen(st, v, vlen); break;
    case P_FONT: {
        const char* p = v; int hat_size = 0;
        st->italic = 0; st->weight = 400; st->lh_kind = 0;
        while ((n = wort(&p, e, &w)) > 0) {
            if (kw(w, n, "normal") || kw(w, n, "small-caps")) continue;
            if (kw(w, n, "italic") || kw(w, n, "oblique")) { st->italic = 1; continue; }
            if (kw(w, n, "bold") || kw(w, n, "bolder") || kw(w, n, "lighter")) { gewicht_lesen(st, w, n, parent); continue; }
            int x; if (zahl_ganz(w, w + n, &x) && x >= 100 && x <= 900 && x % 100 == 0) { st->weight = (uint16_t)x; continue; }
            int px;
            if (schriftgroesse(w, n, cx, &px)) {
                st->font_px = (int16_t)px; hat_size = 1;
                const char* q = css_ws(p, e);
                if (q < e && *q == '/') { q++; const char* lw; int ln = wort(&q, e, &lw); if (ln) { struct vctx c2 = *cx; c2.font_px = px; zeilenhoehe_lesen(st, lw, ln, &c2); } p = q; }
                break;
            }
        }
        if (hat_size) { const char* rest = css_ws(p, e); mono_erkennen(st, rest, (int)(e - rest)); }
        break;
    }
    case P_LINE_HEIGHT: { const char* p = css_ws(v, e); const char* t = css_token_ende(p, e); zeilenhoehe_lesen(st, p, (int)(t - p), cx); break; }
    case P_LETTER_SPACING: {
        struct len l; if (kw(css_ws(v, e), 6, "normal")) { st->letter_spacing = 0; break; }
        if (css_laenge(v, e, cx, &l) && l.k == LEN_PX) st->letter_spacing = (int16_t)(l.px > 50 ? 50 : l.px < -5 ? -5 : l.px);
        break;
    }
    case P_TEXT_ALIGN: {
        const char* p = css_ws(v, e); const char* t = css_token_ende(p, e); int l = (int)(t - p);
        /* ta_logisch: 1 = start, 2 = end (Seite haengt von direction ab), 0 = physisch */
        if (kw(p, l, "start")) { st->text_align = STYLE_AUSRICHTUNG_LINKS; st->ta_logisch = 1; st->justify_all = 0; }
        else if (kw(p, l, "end")) { st->text_align = STYLE_AUSRICHTUNG_RECHTS; st->ta_logisch = 2; st->justify_all = 0; }
        else if (kw(p, l, "left") || kw(p, l, "-webkit-left")) { st->text_align = STYLE_AUSRICHTUNG_LINKS; st->ta_logisch = 0; st->justify_all = 0; }
        else if (kw(p, l, "right") || kw(p, l, "-webkit-right")) { st->text_align = STYLE_AUSRICHTUNG_RECHTS; st->ta_logisch = 0; st->justify_all = 0; }
        else if (kw(p, l, "center") || kw(p, l, "-webkit-center")) { st->text_align = STYLE_AUSRICHTUNG_MITTE; st->ta_logisch = 0; st->justify_all = 0; }
        else if (kw(p, l, "justify")) { st->text_align = STYLE_AUSRICHTUNG_BLOCK; st->ta_logisch = 0; st->justify_all = 0; }
        /* justify-all: kennt Chromium nicht (ungueltig) - deshalb hier auch nicht */
        break;
    }
    case P_TEXT_DECORATION: case P_TEXT_DECORATION_LINE: {
        const char* p = v; int d = 0, gesehen = 0;
        while ((n = wort(&p, e, &w)) > 0) {
            if (kw(w, n, "underline")) { d |= DEC_UNDERLINE; gesehen = 1; }
            else if (kw(w, n, "line-through")) { d |= DEC_LINETHROUGH; gesehen = 1; }
            else if (kw(w, n, "overline")) { d |= DEC_OVERLINE; gesehen = 1; }
            else if (kw(w, n, "none")) gesehen = 1;
        }
        if (gesehen) st->decoration = (uint8_t)d;
        break;
    }
    case P_TEXT_TRANSFORM: {
        const char* p = css_ws(v, e); const char* t = css_token_ende(p, e); int l = (int)(t - p);
        if (kw(p, l, "uppercase")) st->text_transform = TT_UPPER; else if (kw(p, l, "lowercase")) st->text_transform = TT_LOWER;
        else if (kw(p, l, "capitalize")) st->text_transform = TT_CAP; else if (kw(p, l, "none")) st->text_transform = TT_NONE;
        break;
    }
    case P_TEXT_INDENT: { struct len l; if (css_laenge(v, e, cx, &l) && l.k == LEN_PX) st->text_indent = l; break; }
    case P_WHITE_SPACE: {
        const char* p = css_ws(v, e); const char* t = css_token_ende(p, e); int l = (int)(t - p);
        if (kw(p, l, "normal")) st->white_space = WS_NORMAL; else if (kw(p, l, "nowrap")) st->white_space = WS_NOWRAP;
        else if (kw(p, l, "pre")) st->white_space = WS_PRE; else if (kw(p, l, "pre-wrap") || kw(p, l, "break-spaces")) st->white_space = WS_PRE_WRAP;
        else if (kw(p, l, "pre-line")) st->white_space = WS_PRE_LINE;
        break;
    }
    case P_WORD_BREAK: {
        const char* p = css_ws(v, e); const char* t = css_token_ende(p, e); int l = (int)(t - p);
        st->word_break = kw(p, l, "break-all") ? 1 : kw(p, l, "break-word") ? 2 : 0;
        break;
    }
    case P_OVERFLOW_WRAP: case P_WORD_WRAP: {
        const char* p = css_ws(v, e); const char* t = css_token_ende(p, e); int l = (int)(t - p);
        st->overflow_wrap = (kw(p, l, "break-word") || kw(p, l, "anywhere")) ? 1 : 0;
        break;
    }
    case P_TEXT_OVERFLOW: { const char* p = css_ws(v, e); st->text_overflow = css_ci_praefix(p, (int)(e - p), "ellipsis") ? 1 : 0; break; }
    case P_VERTICAL_ALIGN: {
        const char* p = css_ws(v, e); const char* t = css_token_ende(p, e); int l = (int)(t - p);
        if (kw(p, l, "baseline")) st->valign = VA_BASELINE; else if (kw(p, l, "middle")) st->valign = VA_MIDDLE;
        else if (kw(p, l, "top")) st->valign = VA_TOP; else if (kw(p, l, "bottom")) st->valign = VA_BOTTOM;
        else if (kw(p, l, "sub")) st->valign = VA_SUB; else if (kw(p, l, "super")) st->valign = VA_SUPER;
        else if (kw(p, l, "text-top")) st->valign = VA_TEXT_TOP; else if (kw(p, l, "text-bottom")) st->valign = VA_TEXT_BOTTOM;
        break;
    }
    case P_VISIBILITY: { const char* p = css_ws(v, e); const char* t = css_token_ende(p, e); int l = (int)(t - p);
        if (kw(p, l, "visible")) st->visibility = 1; else if (kw(p, l, "hidden") || kw(p, l, "collapse")) st->visibility = 0; break; }
    case P_DISPLAY: {
        const char* p = v; int zw[2], zn = 0;
        int ta = 0;
        while ((n = wort(&p, e, &w)) > 0 && zn < 2) {
            if (kw(w, n, "flow-root")) st->collapse |= 2;
            if (kw(w, n, "table-caption")) ta = 1; else if (kw(w, n, "table-header-group")) ta = 2; else if (kw(w, n, "table-footer-group")) ta = 3;
            int d = anzeige_wort(w, n);
            if (d >= 0) zw[zn++] = d;
            else if (kw(w, n, "!important")) break;
        }
        if (zn >= 1) st->tab_art = (uint8_t)ta;
        if (zn == 1) st->display = (uint8_t)zw[0];
        else if (zn == 2) {
            /* "inline flex" / "block flex" / "inline flow-root" */
            int a = zw[0], b = zw[1];
            if (a == STYLE_DISPLAY_INLINE && b == STYLE_DISPLAY_FLEX) st->display = STYLE_DISPLAY_INLINE_FLEX;
            else if (a == STYLE_DISPLAY_INLINE && b == STYLE_DISPLAY_GRID) st->display = STYLE_DISPLAY_INLINE_GRID;
            else if (a == STYLE_DISPLAY_INLINE && b == STYLE_DISPLAY_BLOCK) st->display = STYLE_DISPLAY_INLINE_BLOCK;
            else if (a == STYLE_DISPLAY_INLINE && b == STYLE_DISPLAY_TABLE) st->display = STYLE_DISPLAY_INLINE_TABLE;
            else st->display = (uint8_t)(b == STYLE_DISPLAY_BLOCK || b == STYLE_DISPLAY_INLINE ? a : b);
        }
        break;
    }
    case P_POSITION: {
        const char* p = css_ws(v, e); const char* t = css_token_ende(p, e); int l = (int)(t - p);
        if (kw(p, l, "static")) st->position = POS_STATIC; else if (kw(p, l, "relative")) st->position = POS_RELATIVE;
        else if (kw(p, l, "absolute")) st->position = POS_ABSOLUTE; else if (kw(p, l, "fixed")) st->position = POS_FIXED;
        else if (kw(p, l, "sticky") || kw(p, l, "-webkit-sticky")) st->position = POS_STICKY;
        break;
    }
    case P_TOP: case P_RIGHT: case P_BOTTOM: case P_LEFT: {
        struct len l; if (css_laenge(v, e, cx, &l)) st->inset[prop - P_TOP] = l; break;
    }
    case P_INSET: { struct len o[4]; if (kanten_lesen_len(v, e, cx, o, 1)) for (int i = 0; i < 4; i++) st->inset[i] = o[i]; break; }
    case P_INSET_BLOCK: { struct len o[4]; if (kanten_lesen_len(v, e, cx, o, 1)) { st->inset[0] = o[0]; st->inset[2] = o[1]; } break; }
    case P_INSET_INLINE: { struct len o[4]; if (kanten_lesen_len(v, e, cx, o, 1)) { st->inset[3] = o[0]; st->inset[1] = o[1]; } break; }
    case P_FLOAT: {
        const char* p = css_ws(v, e); const char* t = css_token_ende(p, e); int l = (int)(t - p);
        if (kw(p, l, "left") || kw(p, l, "inline-start")) st->floating = FLT_LEFT; else if (kw(p, l, "right") || kw(p, l, "inline-end")) st->floating = FLT_RIGHT;
        else if (kw(p, l, "none")) st->floating = FLT_NONE;
        break;
    }
    case P_CLEAR: {
        const char* p = css_ws(v, e); const char* t = css_token_ende(p, e); int l = (int)(t - p);
        if (kw(p, l, "left") || kw(p, l, "inline-start")) st->clear = CLR_LEFT; else if (kw(p, l, "right") || kw(p, l, "inline-end")) st->clear = CLR_RIGHT;
        else if (kw(p, l, "both")) st->clear = CLR_BOTH; else if (kw(p, l, "none")) st->clear = CLR_NONE;
        break;
    }
    case P_Z_INDEX: {
        const char* p = css_ws(v, e); int x;
        if (css_ci_praefix(p, (int)(e - p), "auto")) st->z_auto = 1;
        else if (zahl_ganz(p, e, &x)) { st->z_auto = 0; st->z_index = (int16_t)(x > 30000 ? 30000 : x < -30000 ? -30000 : x); }
        break;
    }
    case P_WIDTH: case P_INLINE_SIZE: { struct len l; if (!neg_wert(v, e) && css_laenge(v, e, cx, &l)) st->width = l; break; }
    case P_HEIGHT: case P_BLOCK_SIZE: { struct len l; if (!neg_wert(v, e) && css_laenge(v, e, cx, &l)) st->height = l; break; }
    case P_MIN_WIDTH: case P_MIN_INLINE_SIZE: { struct len l; if (!neg_wert(v, e) && css_laenge(v, e, cx, &l)) st->min_w = l; break; }
    case P_MAX_WIDTH: case P_MAX_INLINE_SIZE: { struct len l; if (!neg_wert(v, e) && css_laenge(v, e, cx, &l)) st->max_w = l; break; }
    case P_MIN_HEIGHT: { struct len l; if (!neg_wert(v, e) && css_laenge(v, e, cx, &l)) st->min_h = l; break; }
    case P_MAX_HEIGHT: { struct len l; if (!neg_wert(v, e) && css_laenge(v, e, cx, &l)) st->max_h = l; break; }
    case P_BOX_SIZING: { const char* p = css_ws(v, e); st->box_sizing = css_ci_praefix(p, (int)(e - p), "border-box") ? BX_BORDER : BX_CONTENT; break; }
    case P_MARGIN: { struct len o[4]; if (kanten_lesen_len(v, e, cx, o, 1)) for (int i = 0; i < 4; i++) st->margin[i] = o[i]; break; }
    case P_MARGIN_T: case P_MARGIN_R: case P_MARGIN_B: case P_MARGIN_L: {
        struct len l; if (css_laenge(v, e, cx, &l)) st->margin[prop - P_MARGIN_T] = l; break; }
    case P_MARGIN_BLOCK: { struct len o[4]; if (kanten_lesen_len(v, e, cx, o, 1)) { st->margin[0] = o[0]; st->margin[2] = o[1]; } break; }
    case P_MARGIN_INLINE: { struct len o[4]; if (kanten_lesen_len(v, e, cx, o, 1)) { st->margin[3] = o[0]; st->margin[1] = o[1]; } break; }
    case P_MARGIN_BLOCK_START: { struct len l; if (css_laenge(v, e, cx, &l)) st->margin[0] = l; break; }
    case P_MARGIN_BLOCK_END: { struct len l; if (css_laenge(v, e, cx, &l)) st->margin[2] = l; break; }
    case P_MARGIN_INLINE_START: { struct len l; if (css_laenge(v, e, cx, &l)) st->margin[3] = l; break; }
    case P_MARGIN_INLINE_END: { struct len l; if (css_laenge(v, e, cx, &l)) st->margin[1] = l; break; }
    case P_PADDING: { struct len o[4]; if (!neg_wert(v, e) && !auto_wert(v, e) && kanten_lesen_len(v, e, cx, o, 0)) for (int i = 0; i < 4; i++) st->padding[i] = o[i]; break; }
    case P_PADDING_T: case P_PADDING_R: case P_PADDING_B: case P_PADDING_L: {
        struct len l; if (!neg_wert(v, e) && css_laenge(v, e, cx, &l) && l.k == LEN_PX) st->padding[prop - P_PADDING_T] = l; break; }
    case P_PADDING_BLOCK: { struct len o[4]; if (!neg_wert(v, e) && !auto_wert(v, e) && kanten_lesen_len(v, e, cx, o, 0)) { st->padding[0] = o[0]; st->padding[2] = o[1]; } break; }
    case P_PADDING_INLINE: { struct len o[4]; if (!neg_wert(v, e) && !auto_wert(v, e) && kanten_lesen_len(v, e, cx, o, 0)) { st->padding[3] = o[0]; st->padding[1] = o[1]; } break; }
    case P_PADDING_BLOCK_START: { struct len l; if (css_laenge(v, e, cx, &l) && l.k == LEN_PX) st->padding[0] = l; break; }
    case P_PADDING_BLOCK_END: { struct len l; if (css_laenge(v, e, cx, &l) && l.k == LEN_PX) st->padding[2] = l; break; }
    case P_PADDING_INLINE_START: { struct len l; if (css_laenge(v, e, cx, &l) && l.k == LEN_PX) st->padding[3] = l; break; }
    case P_PADDING_INLINE_END: { struct len l; if (css_laenge(v, e, cx, &l) && l.k == LEN_PX) st->padding[1] = l; break; }
    case P_BORDER: rahmen_kurz(st, -1, v, vlen, cx); break;
    case P_BORDER_T: case P_BORDER_BLOCK_START: rahmen_kurz(st, 0, v, vlen, cx); break;
    case P_BORDER_R: case P_BORDER_INLINE_END: rahmen_kurz(st, 1, v, vlen, cx); break;
    case P_BORDER_B: case P_BORDER_BLOCK_END: rahmen_kurz(st, 2, v, vlen, cx); break;
    case P_BORDER_L: case P_BORDER_INLINE_START: rahmen_kurz(st, 3, v, vlen, cx); break;
    case P_BORDER_WIDTH: {
        struct len o[4]; if (kanten_lesen_len(v, e, cx, o, 0)) for (int i = 0; i < 4; i++) st->border_w[i] = (uint8_t)(o[i].px < 0 ? 0 : o[i].px > 250 ? 250 : o[i].px);
        break;
    }
    case P_BORDER_T_WIDTH: case P_BORDER_R_WIDTH: case P_BORDER_B_WIDTH: case P_BORDER_L_WIDTH: {
        struct len l; if (css_laenge(v, e, cx, &l)) st->border_w[(prop - P_BORDER_T_WIDTH)] = (uint8_t)(l.px < 0 ? 0 : l.px > 250 ? 250 : l.px); break; }
    case P_BORDER_STYLE: {
        int t[4], k = 0; const char* p = v;
        while ((n = wort(&p, e, &w)) > 0 && k < 4) { int s2 = stil_wort(w, n); if (s2 < 0) return; t[k++] = s2 >= 100 ? 0 : s2; }
        if (!k) break;
        int o[4];
        if (k == 1) o[0] = o[1] = o[2] = o[3] = t[0]; else if (k == 2) { o[0] = o[2] = t[0]; o[1] = o[3] = t[1]; }
        else if (k == 3) { o[0] = t[0]; o[1] = o[3] = t[1]; o[2] = t[2]; } else { o[0] = t[0]; o[1] = t[1]; o[2] = t[2]; o[3] = t[3]; }
        for (int i = 0; i < 4; i++) st->border_style[i] = (uint8_t)o[i];
        break;
    }
    case P_BORDER_T_STYLE: case P_BORDER_R_STYLE: case P_BORDER_B_STYLE: case P_BORDER_L_STYLE: {
        const char* p = css_ws(v, e); const char* t = css_token_ende(p, e); int s2 = stil_wort(p, (int)(t - p));
        if (s2 >= 0) st->border_style[prop - P_BORDER_T_STYLE] = (uint8_t)(s2 >= 100 ? 0 : s2);
        break; }
    case P_BORDER_COLOR: {
        uint32_t t[4]; int k = 0; const char* p = v;
        while ((n = wort(&p, e, &w)) > 0 && k < 4) { uint32_t c; if (!css_farbe(w, w + n, &c)) return; t[k++] = c; }
        if (!k) break;
        uint32_t o[4];
        if (k == 1) o[0] = o[1] = o[2] = o[3] = t[0]; else if (k == 2) { o[0] = o[2] = t[0]; o[1] = o[3] = t[1]; }
        else if (k == 3) { o[0] = t[0]; o[1] = o[3] = t[1]; o[2] = t[2]; } else { o[0] = t[0]; o[1] = t[1]; o[2] = t[2]; o[3] = t[3]; }
        for (int i = 0; i < 4; i++) st->border_color[i] = o[i];
        break;
    }
    case P_BORDER_T_COLOR: case P_BORDER_R_COLOR: case P_BORDER_B_COLOR: case P_BORDER_L_COLOR: {
        uint32_t c; if (css_farbe(v, e, &c)) st->border_color[prop - P_BORDER_T_COLOR] = c; break; }
    case P_BORDER_RADIUS: rundung_lesen(st, 0, 3, v, e, cx); break;
    case P_BORDER_TL_RADIUS: rundung_lesen(st, 0, 0, v, e, cx); break;
    case P_BORDER_TR_RADIUS: rundung_lesen(st, 1, 1, v, e, cx); break;
    case P_BORDER_BR_RADIUS: rundung_lesen(st, 2, 2, v, e, cx); break;
    case P_BORDER_BL_RADIUS: rundung_lesen(st, 3, 3, v, e, cx); break;
    case P_OVERFLOW: case P_OVERFLOW_X: case P_OVERFLOW_Y: {
        int t[2], k = 0; const char* p = v;
        while ((n = wort(&p, e, &w)) > 0 && k < 2) {
            if (kw(w, n, "visible")) t[k++] = OVF_VISIBLE;
            else if (kw(w, n, "hidden") || kw(w, n, "clip")) t[k++] = OVF_HIDDEN;
            else if (kw(w, n, "scroll")) t[k++] = OVF_SCROLL;
            else if (kw(w, n, "auto") || kw(w, n, "overlay")) t[k++] = OVF_AUTO;
            else return;
        }
        if (!k) break;
        if (prop == P_OVERFLOW) { st->overflow_x = (uint8_t)t[0]; st->overflow_y = (uint8_t)t[k > 1 ? 1 : 0]; }
        else if (prop == P_OVERFLOW_X) st->overflow_x = (uint8_t)t[0]; else st->overflow_y = (uint8_t)t[0];
        break;
    }
    case P_CONTAINER_TYPE: {
        const char* p = v; n = wort(&p, e, &w);
        if (n > 0) st->cq_typ = kw(w, n, "size") ? 2 : kw(w, n, "inline-size") ? 1 : 0;
        break;
    }
    case P_CONTAINER_NAME: case P_CONTAINER: {
        const char* p = v; int k = 0;
        st->cq_name[0] = st->cq_name[1] = 0;
        if (prop == P_CONTAINER) st->cq_typ = 0;
        while ((n = wort(&p, e, &w)) > 0) {
            if (n == 1 && w[0] == '/') { if (prop != P_CONTAINER) break; n = wort(&p, e, &w); if (n > 0) st->cq_typ = kw(w, n, "size") ? 2 : kw(w, n, "inline-size") ? 1 : 0; break; }
            if (kw(w, n, "none")) continue;
            if (k < 2) st->cq_name[k++] = css_namenhash(w, n);
        }
        break;
    }
    case P_SCROLL_BEHAVIOR: { const char* p = v; n = wort(&p, e, &w); st->scroll_smooth = n > 0 && kw(w, n, "smooth"); break; }
    case P_OPACITY: {
        int x; int c = css_zahl1000(v, e, &x);
        if (c) { if (c < (int)(e - v) && v[c] == '%') x /= 100; x = x < 0 ? 0 : x > 1000 ? 1000 : x; st->opacity = (uint8_t)(x * 255 / 1000); }
        break;
    }
    case P_FLEX: {
        const char* p = v; int nz = 0, nn = 0; int nums[2]; struct len basis = len_k(LEN_AUTO); int hat_basis = 0;
        const char* p0 = css_ws(v, e);
        if (kw(p0, (int)(css_token_ende(p0, e) - p0), "none")) { st->flex_grow = 0; st->flex_shrink = 0; st->flex_basis = len_k(LEN_AUTO); break; }
        if (kw(p0, (int)(css_token_ende(p0, e) - p0), "auto")) { st->flex_grow = 100; st->flex_shrink = 100; st->flex_basis = len_k(LEN_AUTO); break; }
        (void)nz;
        while ((n = wort(&p, e, &w)) > 0) {
            int x; int c = css_zahl1000(w, w + n, &x);
            if (c == n && nn < 2) { nums[nn++] = x / 10; continue; }
            struct len l; c = css_laenge(w, w + n, cx, &l);
            if (c) { basis = l; hat_basis = 1; continue; }
            if (kw(w, n, "content")) { basis = len_k(LEN_AUTO); hat_basis = 1; }
        }
        st->flex_grow = (int16_t)(nn > 0 ? nums[0] : 100); st->flex_shrink = (int16_t)(nn > 1 ? nums[1] : 100);
        if (hat_basis) st->flex_basis = basis; else { st->flex_basis.k = LEN_PX; st->flex_basis.px = 0; st->flex_basis.pct = 0; st->flex_basis.pad = 0; st->flex_basis.pfr = 0; }
        break;
    }
    case P_FLEX_GROW: { int x; if (css_zahl1000(v, e, &x)) st->flex_grow = (int16_t)(x / 10 < 0 ? 0 : x / 10 > 30000 ? 30000 : x / 10); break; }
    case P_FLEX_SHRINK: { int x; if (css_zahl1000(v, e, &x)) st->flex_shrink = (int16_t)(x / 10 < 0 ? 0 : x / 10 > 30000 ? 30000 : x / 10); break; }
    case P_FLEX_BASIS: { struct len l; if (css_laenge(v, e, cx, &l)) st->flex_basis = l; else if (kw(css_ws(v, e), 7, "content")) st->flex_basis = len_k(LEN_AUTO); break; }
    case P_FLEX_DIRECTION: {
        const char* p = css_ws(v, e); const char* t = css_token_ende(p, e); int l = (int)(t - p);
        if (kw(p, l, "row")) st->flex_dir = FD_ROW; else if (kw(p, l, "row-reverse")) st->flex_dir = FD_ROW_REV;
        else if (kw(p, l, "column")) st->flex_dir = FD_COL; else if (kw(p, l, "column-reverse")) st->flex_dir = FD_COL_REV;
        break;
    }
    case P_FLEX_WRAP: {
        const char* p = css_ws(v, e); const char* t = css_token_ende(p, e); int l = (int)(t - p);
        if (kw(p, l, "nowrap")) st->flex_wrap = FW_NOWRAP; else if (kw(p, l, "wrap")) st->flex_wrap = FW_WRAP; else if (kw(p, l, "wrap-reverse")) st->flex_wrap = FW_WRAP_REV;
        break;
    }
    case P_FLEX_FLOW: {
        const char* p = v;
        while ((n = wort(&p, e, &w)) > 0) {
            if (kw(w, n, "row")) st->flex_dir = FD_ROW; else if (kw(w, n, "row-reverse")) st->flex_dir = FD_ROW_REV;
            else if (kw(w, n, "column")) st->flex_dir = FD_COL; else if (kw(w, n, "column-reverse")) st->flex_dir = FD_COL_REV;
            else if (kw(w, n, "nowrap")) st->flex_wrap = FW_NOWRAP; else if (kw(w, n, "wrap")) st->flex_wrap = FW_WRAP; else if (kw(w, n, "wrap-reverse")) st->flex_wrap = FW_WRAP_REV;
        }
        break;
    }
    case P_ORDER: { int x; if (zahl_ganz(css_ws(v, e), e, &x)) st->order = (int16_t)(x > 30000 ? 30000 : x < -30000 ? -30000 : x); break; }
    case P_JUSTIFY_CONTENT: case P_ALIGN_CONTENT: case P_ALIGN_ITEMS: case P_ALIGN_SELF: case P_JUSTIFY_ITEMS: case P_JUSTIFY_SELF: {
        const char* p = v; int a = -1;
        while ((n = wort(&p, e, &w)) > 0) {
            if (kw(w, n, "safe") || kw(w, n, "unsafe") || kw(w, n, "first") || kw(w, n, "last")) continue;
            int r = ausricht_wort(w, n, prop == P_ALIGN_SELF || prop == P_JUSTIFY_SELF);
            if (r >= 0) { a = r; break; }
        }
        if (a < 0) break;
        switch (prop) {
        case P_JUSTIFY_CONTENT: st->justify = (uint8_t)a; break;
        case P_ALIGN_CONTENT: st->align_content = (uint8_t)a; break;
        case P_ALIGN_ITEMS: st->align_items = (uint8_t)a; break;
        case P_ALIGN_SELF: st->align_self = (uint8_t)a; break;
        case P_JUSTIFY_ITEMS: st->justify_items = (uint8_t)a; break;
        default: st->justify_self = (uint8_t)a; break;
        }
        break;
    }
    case P_PLACE_ITEMS: case P_PLACE_CONTENT: case P_PLACE_SELF: {
        const char* p = v; int a[2], k = 0;
        while ((n = wort(&p, e, &w)) > 0 && k < 2) { int r = ausricht_wort(w, n, prop == P_PLACE_SELF); if (r >= 0) a[k++] = r; }
        if (!k) break;
        int b = k > 1 ? a[1] : a[0];
        if (prop == P_PLACE_ITEMS) { st->align_items = (uint8_t)a[0]; st->justify_items = (uint8_t)b; }
        else if (prop == P_PLACE_CONTENT) { st->align_content = (uint8_t)a[0]; st->justify = (uint8_t)b; }
        else { st->align_self = (uint8_t)a[0]; st->justify_self = (uint8_t)b; }
        break;
    }
    case P_GAP: case P_GRID_GAP: {
        struct len a, b; int c = css_laenge(v, e, cx, &a);
        if (!c) break;
        const char* q = css_ws(v + c, e);
        if (q < e && css_laenge(q, e, cx, &b)) { st->gap_r = a; st->gap_c = b; } else { st->gap_r = a; st->gap_c = a; }
        if (st->gap_r.k != LEN_PX) st->gap_r = len_px(0);
        if (st->gap_c.k != LEN_PX) st->gap_c = len_px(0);
        break;
    }
    case P_ROW_GAP: case P_GRID_ROW_GAP: { struct len l; if (css_laenge(v, e, cx, &l)) st->gap_r = l.k == LEN_PX ? l : len_px(0); break; }
    case P_COLUMN_GAP: case P_GRID_COLUMN_GAP: { struct len l; if (css_laenge(v, e, cx, &l)) st->gap_c = l.k == LEN_PX ? l : len_px(0); break; }
    case P_GRID_TEMPLATE_COLUMNS: case P_GRID_TEMPLATE_ROWS: case P_GRID_AUTO_ROWS: case P_GRID_AUTO_COLUMNS: {
        const char* p = css_ws(v, e);
        const char* val = (e - p <= 0 || css_ci_praefix(p, (int)(e - p), "none")) ? 0 : css_dup(p, (int)(e - p));
        if (prop == P_GRID_TEMPLATE_COLUMNS) st->grid_cols = val; else if (prop == P_GRID_TEMPLATE_ROWS) st->grid_rows = val;
        else if (prop == P_GRID_AUTO_ROWS) st->grid_auto_r = val; else st->grid_auto_c = val;
        break;
    }
    case P_GRID_TEMPLATE_AREAS: { const char* p = css_ws(v, e); st->grid_areas = (e - p <= 0 || css_ci_praefix(p, (int)(e - p), "none")) ? 0 : css_dup(p, (int)(e - p)); break; }
    case P_GRID_TEMPLATE: gitter_zeile(st, v, vlen, cx); break;
    case P_GRID_AREA: { const char* p = css_ws(v, e); st->grid_area = (e - p <= 0 || css_ci_praefix(p, (int)(e - p), "auto")) ? 0 : css_dup(p, (int)(e - p)); break; }
    case P_GRID_COLUMN: case P_GRID_ROW: {
        const char* p = css_ws(v, e);
        const char* val = (e - p <= 0 || css_ci_praefix(p, (int)(e - p), "auto")) ? 0 : css_dup(p, (int)(e - p));
        if (prop == P_GRID_COLUMN) st->grid_col = val; else st->grid_row = val;
        break;
    }
    case P_GRID_COLUMN_START: case P_GRID_COLUMN_END: case P_GRID_ROW_START: case P_GRID_ROW_END: {
        int istart = (prop == P_GRID_COLUMN_START || prop == P_GRID_ROW_START);
        const char** feld = (prop == P_GRID_COLUMN_START || prop == P_GRID_COLUMN_END) ? &st->grid_col : &st->grid_row;
        char buf[96]; int o = 0;
        const char* alt = *feld; const char* slash = alt ? strchr(alt, '/') : 0;
        const char* p = css_ws(v, e); int l = (int)(e - p);
        if (l > 40) l = 40;
        if (istart) { memcpy(buf, p, (size_t)l); o = l; if (slash) { buf[o++] = ' '; buf[o++] = '/'; buf[o++] = ' '; const char* r = slash + 1; while (*r == ' ') r++; int rl = (int)strlen(r); if (o + rl < 90) { memcpy(buf + o, r, (size_t)rl); o += rl; } } }
        else { if (alt) { int al = slash ? (int)(slash - alt) : (int)strlen(alt); while (al > 0 && alt[al - 1] == ' ') al--; if (al > 40) al = 40; memcpy(buf, alt, (size_t)al); o = al; } else { buf[o++] = 'a'; buf[o++] = 'u'; buf[o++] = 't'; buf[o++] = 'o'; } buf[o++] = ' '; buf[o++] = '/'; buf[o++] = ' '; memcpy(buf + o, p, (size_t)l); o += l; }
        *feld = css_dup(buf, o);
        break;
    }
    case P_GRID_AUTO_FLOW: { st->grid_flow_col = 0; for (int k = 0; k + 6 <= vlen; k++) if (css_ci_praefix(v + k, vlen - k, "column")) { st->grid_flow_col = 1; break; } break; }
    case P_ASPECT_RATIO: {
        const char* p = v; int a = 0, b = 0, k = 0;
        while ((n = wort(&p, e, &w)) > 0) {
            if (kw(w, n, "auto")) continue;
            if (kw(w, n, "/")) continue;
            int x; if (css_zahl1000(w, w + n, &x)) { if (k == 0) a = x; else b = x; k++; }
        }
        if (k == 1) b = 1000;
        if (a > 0 && b > 0) {
            int g = a, h = b; while (h) { int t = g % h; g = h; h = t; }
            a /= g; b /= g;
            while (a > 30000 || b > 30000) { a /= 2; b /= 2; }
            st->aspect_w = (int16_t)a; st->aspect_h = (int16_t)b;
        } else { st->aspect_w = 0; st->aspect_h = 0; }
        break;
    }
    case P_OBJECT_FIT: {
        const char* p = css_ws(v, e); const char* t = css_token_ende(p, e); int l = (int)(t - p);
        st->object_fit = kw(p, l, "contain") ? OF_CONTAIN : kw(p, l, "cover") ? OF_COVER : kw(p, l, "none") ? OF_NONE : kw(p, l, "scale-down") ? OF_SCALE_DOWN : OF_FILL;
        break;
    }
    case P_BOX_SHADOW: { const char* p = css_ws(v, e); st->box_shadow = (e - p <= 0 || css_ci_praefix(p, (int)(e - p), "none")) ? 0 : css_dup(p, (int)(e - p)); break; }
    case P_CONTENT: {
        const char* p = css_ws(v, e);
        if (css_ci_praefix(p, (int)(e - p), "none") || css_ci_praefix(p, (int)(e - p), "normal")) { st->content = 0; break; }
        /* Rohwert (Zeichenketten, attr(), counter(), counters(), open-/close-quote); ausgewertet beim Erzeugen von ::before/::after (layout.c) */
        int l = (int)(e - p); while (l > 0 && (p[l - 1] == ' ' || p[l - 1] == '\n' || p[l - 1] == '\t' || p[l - 1] == '\r')) l--;
        if (l > 0) st->content = css_dup(p, l); else st->content = 0;
        (void)erstes_zitat;
        break;
    }
    case P_LIST_STYLE: case P_LIST_STYLE_TYPE: case P_LIST_STYLE_POSITION: liste_stil(st, v, vlen); break;
    case P_BORDER_COLLAPSE: { const char* p = css_ws(v, e); if (css_ci_praefix(p, (int)(e - p), "collapse")) st->collapse |= 1; else st->collapse &= (uint8_t)~1; break; }
    case P_BORDER_SPACING: { struct len l; if (css_laenge(v, e, cx, &l) && l.k == LEN_PX) st->tab_spacing = (int16_t)(l.px < 0 ? 0 : l.px > 100 ? 100 : l.px); break; }
    case P_COLSPAN: { int x; if (zahl_ganz(v, e, &x)) st->col_span = (int16_t)(x < 1 ? 1 : x > 100 ? 100 : x); break; }
    case P_ROWSPAN: { int x; if (zahl_ganz(v, e, &x)) st->row_span = (int16_t)(x < 1 ? 1 : x > 100 ? 100 : x); break; }
    default: break;
    }
    (void)px_von_len; (void)farbe_auflösen;
}

/* grid-template: "<zeilen> / <spalten>" oder Bereichszeichenfolgen */
static void gitter_zeile(struct style* st, const char* v, int vlen, const struct vctx* cx) {
    (void)cx;
    const char* e = v + vlen; const char* p = css_ws(v, e);
    if (css_ci_praefix(p, (int)(e - p), "none")) { st->grid_rows = st->grid_cols = 0; return; }
    /* Zeichenfolgen -> Bereiche (und je Zeile eine Hoehe) */
    if (p < e && (*p == '"' || *p == '\'')) {
        char areas[512]; int ao = 0; char rows[256]; int ro = 0;
        while (p < e) {
            p = css_ws(p, e);
            if (p >= e || *p == '/') break;
            if (*p == '"' || *p == '\'') {
                char q = *p++; const char* s = p;
                while (p < e && *p != q) p++;
                int l = (int)(p - s); if (ao + l + 2 < (int)sizeof areas) { memcpy(areas + ao, s, (size_t)l); ao += l; areas[ao++] = '|'; }
                if (p < e) p++;
                const char* t = css_ws(p, e);
                const char* te = css_token_ende(t, e);
                if (te > t && *t != '"' && *t != '\'' && *t != '/') { int tl = (int)(te - t); if (ro + tl + 2 < (int)sizeof rows) { memcpy(rows + ro, t, (size_t)tl); ro += tl; rows[ro++] = ' '; } p = te; }
                else { if (ro + 6 < (int)sizeof rows) { memcpy(rows + ro, "auto ", 5); ro += 5; } }
            } else p++;
        }
        areas[ao] = 0; rows[ro] = 0;
        st->grid_areas = ao ? css_dup(areas, ao) : 0;
        st->grid_rows = ro ? css_dup(rows, ro) : 0;
        if (p < e && *p == '/') { p++; p = css_ws(p, e); st->grid_cols = (e - p > 0) ? css_dup(p, (int)(e - p)) : 0; }
        return;
    }
    /* rows / cols */
    int t = 0; const char* slash = 0;
    for (const char* q = p; q < e; q++) { if (*q == '(') t++; else if (*q == ')') t--; else if (*q == '/' && t == 0) { slash = q; break; } }
    if (slash) {
        const char* r = css_ws(slash + 1, e);
        int rl = (int)(slash - p); while (rl > 0 && p[rl - 1] == ' ') rl--;
        st->grid_rows = rl > 0 ? css_dup(p, rl) : 0;
        st->grid_cols = (e - r > 0) ? css_dup(r, (int)(e - r)) : 0;
    } else st->grid_rows = css_dup(p, (int)(e - p));
}
