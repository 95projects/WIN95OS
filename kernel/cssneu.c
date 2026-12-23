/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#pragma GCC optimize("O2")
#include "cssint.h"
#include "cssclip.h"
#include "string.h"

/*
 * Einlesen der Eigenschaften transform, filter, translate/rotate/scale, transition-*, animation-*, column-*, break-inside.
 * Die Werte werden hier nur zerlegt und als Rohtext im Stil abgelegt; ausgewertet werden sie beim Zeichnen (csstf.c, cssfilter.c)
 * bzw. in der Animationsverwaltung (cssanim.c).
 */

static int kw(const char* v, int n, const char* w) { return css_ci_gleich(v, n, w); }

static const char* roh(const char* v, int vlen, int* l) {
    const char* e = v + vlen; const char* p = css_ws(v, e);
    int n = (int)(e - p); while (n > 0 && (p[n - 1] == ' ' || p[n - 1] == '\n' || p[n - 1] == '\t' || p[n - 1] == '\r' || p[n - 1] == '\f')) n--;
    *l = n; return p;
}
static const char* roh_oder_null(const char* v, int vlen) {
    int l; const char* p = roh(v, vlen, &l);
    if (l <= 0 || kw(p, l, "none")) return 0;
    return css_dup(p, l);
}

/* ─── Zerlegung von Listen ─── */
/* naechster Eintrag einer Komma-Liste auf oberster Ebene: [*p, ende) ; gibt 0 am Ende */
static int liste_naechster(const char** pp, const char* e, const char** s, const char** se) {
    const char* p = css_ws(*pp, e);
    if (p >= e) return 0;
    int t = 0; const char* q = p;
    while (q < e && !(*q == ',' && t == 0)) { if (*q == '(') t++; else if (*q == ')') t--; q++; }
    *s = p; *se = q; *pp = q < e ? q + 1 : e;
    while (*se > *s && ((*se)[-1] == ' ' || (*se)[-1] == '\n' || (*se)[-1] == '\t')) (*se)--;
    return 1;
}
static int wort_naechstes(const char** pp, const char* e, const char** w) {
    const char* p = css_ws(*pp, e);
    if (p >= e) return 0;
    const char* t = css_token_ende(p, e);
    if (t <= p) t = p + 1;
    *w = p; *pp = t; return (int)(t - p);
}
static int ist_zeit(const char* w, int n) {
    if (n < 2) return 0;
    int i = 0; if (w[0] == '-' || w[0] == '+') i++;
    int ziffern = 0; while (i < n && ((w[i] >= '0' && w[i] <= '9') || w[i] == '.')) { i++; ziffern++; }
    if (!ziffern) return 0;
    return (n - i == 1 && (w[i] | 32) == 's') || (n - i == 2 && (w[i] | 32) == 'm' && (w[i + 1] | 32) == 's');
}
static int ist_timing(const char* w, int n) {
    return kw(w, n, "linear") || kw(w, n, "ease") || kw(w, n, "ease-in") || kw(w, n, "ease-out") || kw(w, n, "ease-in-out") ||
           kw(w, n, "step-start") || kw(w, n, "step-end") || css_ci_praefix(w, n, "cubic-bezier(") || css_ci_praefix(w, n, "steps(") || css_ci_praefix(w, n, "linear(");
}
static int ist_zahl(const char* w, int n) {
    int i = 0, z = 0; if (n && (w[0] == '+' || w[0] == '-')) i++;
    while (i < n && ((w[i] >= '0' && w[i] <= '9') || w[i] == '.')) { i++; z++; }
    return z && i == n;
}

struct sb { char b[420]; int n; };
static void sb_an(struct sb* s, const char* t, int l) {
    if (s->n && s->n < (int)sizeof s->b - 3) { s->b[s->n++] = ','; s->b[s->n++] = ' '; }
    for (int i = 0; i < l && s->n < (int)sizeof s->b - 1; i++) s->b[s->n++] = t[i];
    s->b[s->n] = 0;
}
static const char* sb_dup(struct sb* s) { return s->n ? css_dup(s->b, s->n) : 0; }

static struct stil_anim* anim_schreibbar(struct style* st) {
    static const char nullen[sizeof(struct stil_anim)];     /* ohne bisherige Werte: Kopie aus Nullen (nicht von Adresse 0 lesen) */
    struct stil_anim* a = (struct stil_anim*)css_dup(st->anim_d ? (const char*)st->anim_d : nullen, (int)sizeof(struct stil_anim));   /* Kopie im Arbeitsspeicher */
    if (!a) return 0;
    if (st->anim_d) memcpy(a, st->anim_d, sizeof *a); else memset(a, 0, sizeof *a);
    st->anim_d = a; return a;
}

static void uebergang_kurz(struct style* st, const char* v, int vlen) {
    const char* e = v + vlen; const char* p = v; const char *s, *se;
    struct sb pr = {0}, du = {0}, ti = {0}, de = {0};
    int l; const char* r = roh(v, vlen, &l);
    if (l <= 0 || kw(r, l, "none")) { struct stil_anim* a = anim_schreibbar(st); if (a) { a->tr_prop = "none"; a->tr_dur = a->tr_timing = a->tr_delay = 0; } return; }
    while (liste_naechster(&p, e, &s, &se)) {
        const char* q = s; const char* w; int n, nz = 0;
        const char* prop = "all"; int propl = 3; const char* tim = "ease"; int timl = 4; const char* dur = "0s"; int durl = 2; const char* del = "0s"; int dell = 2;
        while ((n = wort_naechstes(&q, se, &w)) > 0) {
            if (ist_zeit(w, n)) { if (nz == 0) { dur = w; durl = n; } else { del = w; dell = n; } nz++; }
            else if (ist_timing(w, n)) { tim = w; timl = n; }
            else if (kw(w, n, "allow-discrete") || kw(w, n, "normal")) continue;
            else { prop = w; propl = n; }
        }
        sb_an(&pr, prop, propl); sb_an(&du, dur, durl); sb_an(&ti, tim, timl); sb_an(&de, del, dell);
    }
    struct stil_anim* a = anim_schreibbar(st); if (!a) return;
    a->tr_prop = sb_dup(&pr); a->tr_dur = sb_dup(&du); a->tr_timing = sb_dup(&ti); a->tr_delay = sb_dup(&de);
}

static void animation_kurz(struct style* st, const char* v, int vlen) {
    const char* e = v + vlen; const char* p = v; const char *s, *se;
    struct sb nm = {0}, du = {0}, ti = {0}, de = {0}, ct = {0}, di = {0}, fi = {0}, sa = {0};
    int l; const char* r = roh(v, vlen, &l);
    if (l <= 0 || kw(r, l, "none")) { struct stil_anim* a = anim_schreibbar(st); if (a) { a->an_name = "none"; } return; }
    while (liste_naechster(&p, e, &s, &se)) {
        const char* q = s; const char* w; int n, nz = 0;
        const char* name = "none"; int namel = 4; const char* tim = "ease"; int timl = 4; const char* dur = "0s"; int durl = 2; const char* del = "0s"; int dell = 2;
        const char* cnt = "1"; int cntl = 1; const char* dir = "normal"; int dirl = 6; const char* fil = "none"; int fill = 4; const char* sta = "running"; int stal = 7;
        while ((n = wort_naechstes(&q, se, &w)) > 0) {
            if (ist_zeit(w, n)) { if (nz == 0) { dur = w; durl = n; } else { del = w; dell = n; } nz++; }
            else if (ist_timing(w, n)) { tim = w; timl = n; }
            else if (ist_zahl(w, n) || kw(w, n, "infinite")) { cnt = w; cntl = n; }
            else if (kw(w, n, "normal") || kw(w, n, "reverse") || kw(w, n, "alternate") || kw(w, n, "alternate-reverse")) { dir = w; dirl = n; }
            else if (kw(w, n, "forwards") || kw(w, n, "backwards") || kw(w, n, "both")) { fil = w; fill = n; }
            else if (kw(w, n, "running") || kw(w, n, "paused")) { sta = w; stal = n; }
            else { name = w; namel = n; }
        }
        sb_an(&nm, name, namel); sb_an(&du, dur, durl); sb_an(&ti, tim, timl); sb_an(&de, del, dell);
        sb_an(&ct, cnt, cntl); sb_an(&di, dir, dirl); sb_an(&fi, fil, fill); sb_an(&sa, sta, stal);
    }
    struct stil_anim* a = anim_schreibbar(st); if (!a) return;
    a->an_name = sb_dup(&nm); a->an_dur = sb_dup(&du); a->an_timing = sb_dup(&ti); a->an_delay = sb_dup(&de);
    a->an_count = sb_dup(&ct); a->an_dir = sb_dup(&di); a->an_fill = sb_dup(&fi); a->an_state = sb_dup(&sa);
}

static int rahmen_stil_wort(const char* w, int n) {
    if (kw(w, n, "none") || kw(w, n, "hidden")) return BS_NONE;
    if (kw(w, n, "solid")) return BS_SOLID; if (kw(w, n, "dashed")) return BS_DASHED; if (kw(w, n, "dotted")) return BS_DOTTED;
    if (kw(w, n, "double")) return BS_DOUBLE; if (kw(w, n, "groove")) return BS_GROOVE; if (kw(w, n, "ridge")) return BS_RIDGE;
    if (kw(w, n, "inset")) return BS_INSET; if (kw(w, n, "outset")) return BS_OUTSET;
    return -1;
}
static int breite_wort(const char* w, int n, const struct vctx* cx, int* px) {
    if (kw(w, n, "thin")) { *px = CSS_Z(1); return 1; } if (kw(w, n, "medium")) { *px = CSS_Z(3); return 1; } if (kw(w, n, "thick")) { *px = CSS_Z(5); return 1; }
    struct len l; if (css_laenge(w, w + n, cx, &l) && l.k == LEN_PX) { *px = l.px < 0 ? 0 : l.px > 100 ? 100 : l.px; return 1; }
    return 0;
}

static void spalten_kurz(struct style* st, const char* v, int vlen, const struct vctx* cx) {
    const char* e = v + vlen; const char* p = v; const char* w; int n;
    st->col_count = 0; st->col_width.k = LEN_AUTO; st->col_width.px = 0; st->col_width.pct = 0; st->col_width.pad = 0;
    while ((n = wort_naechstes(&p, e, &w)) > 0) {
        if (kw(w, n, "auto")) continue;
        if (ist_zahl(w, n) && !(n >= 1 && w[0] == '0' && n == 1 && 0)) {
            int z; if (css_zahl1000(w, w + n, &z)) { int c = z / 1000; st->col_count = (uint8_t)(c < 0 ? 0 : c > 64 ? 64 : c); }
            continue;
        }
        struct len l; if (css_laenge(w, w + n, cx, &l) && l.k == LEN_PX) st->col_width = l;
    }
}

int css_neu_anwenden(struct style* st, int prop, const char* v, int vlen, const struct vctx* cx) {
    const char* e = v + vlen; const char* w; int n;
    switch (prop) {
    case P_TRANSFORM: st->transform = roh_oder_null(v, vlen); return 1;
    case P_PERSPECTIVE: st->perspective = roh_oder_null(v, vlen); return 1;
    case P_PERSPECTIVE_ORIGIN: { int l; const char* p = roh(v, vlen, &l); st->perspective_origin = l > 0 ? css_dup(p, l) : 0; return 1; }
    case P_TRANSFORM_STYLE: { int l; const char* p = roh(v, vlen, &l); st->preserve3d = l >= 11 && css_ci_praefix(p, l, "preserve-3d"); return 1; }
    case P_CURSOR: {
        /* Werteliste "url(...) x y, url(...), auto": der letzte Schluesselwert (Rueckfall) zaehlt, Bilder werden nicht geladen */
        static const struct { const char* n; uint8_t f; } T[] = {
            {"auto",0},{"default",1},{"pointer",14},{"text",10},{"vertical-text",10},{"wait",8},{"progress",7},{"help",6},
            {"crosshair",9},{"not-allowed",11},{"no-drop",11},{"move",12},{"all-scroll",12},{"grab",12},{"grabbing",12},
            {"e-resize",2},{"w-resize",2},{"ew-resize",2},{"col-resize",2},{"n-resize",3},{"s-resize",3},{"ns-resize",3},{"row-resize",3},
            {"nw-resize",4},{"se-resize",4},{"nwse-resize",4},{"ne-resize",5},{"sw-resize",5},{"nesw-resize",5},
            {"alias",13},{"copy",13},{"context-menu",13},{"cell",9},{"zoom-in",9},{"zoom-out",9},{"none",15},{0,0}};
        int l; const char* p = roh(v, vlen, &l);
        st->cursor_url = 0; st->cursor_hx = st->cursor_hy = 0;
        for (int i = 0; i + 4 <= l; i++) if ((p[i] | 32) == 'u' && (p[i + 1] | 32) == 'r' && (p[i + 2] | 32) == 'l' && p[i + 3] == '(') {   /* erstes url(...) samt Hotspot */
            int j = i + 4; char qz = 0; if (j < l && (p[j] == '"' || p[j] == '\'')) qz = p[j++];
            while (j < l && (qz ? p[j] != qz : p[j] != ')')) j++;
            if (qz && j < l) j++;
            while (j < l && p[j] != ')') j++;
            if (j < l) j++;
            st->cursor_url = css_dup(p + i, j - i);
            while (j < l && p[j] == ' ') j++;
            int zahl[2] = { 0, 0 }, zn = 0;
            while (zn < 2 && j < l && ((p[j] >= '0' && p[j] <= '9') || p[j] == '-')) { int vz = 1, z = 0; if (p[j] == '-') { vz = -1; j++; } while (j < l && p[j] >= '0' && p[j] <= '9') { if (z < 10000) z = z * 10 + (p[j] - '0'); j++; } zahl[zn++] = vz * z; while (j < l && p[j] == ' ') j++; }
            st->cursor_hx = (int16_t)zahl[0]; st->cursor_hy = (int16_t)zahl[1];
            break;
        }
        const char* q = p + l;
        while (q > p && q[-1] != ',') q--;
        while (q < p + l && (*q == ' ' || *q == ',')) q++;
        int wl = 0; while (q + wl < p + l && q[wl] != ' ' && q[wl] != '!' && q[wl] != ';') wl++;
        uint8_t f = 0;
        for (int i = 0; T[i].n; i++) { int tl = 0; while (T[i].n[tl]) tl++; if (tl == wl && css_ci_praefix(q, wl, T[i].n)) { f = T[i].f; break; } }
        st->cursor = f; return 1; }
    case P_BACKFACE_VISIBILITY: { int l; const char* p = roh(v, vlen, &l); st->backface_hidden = l >= 6 && css_ci_praefix(p, l, "hidden"); return 1; }
    case P_TRANSFORM_ORIGIN: { int l; const char* p = roh(v, vlen, &l); st->transform_origin = l > 0 ? css_dup(p, l) : 0; return 1; }
    case P_TRANSLATE: st->tr_translate = roh_oder_null(v, vlen); return 1;
    case P_ROTATE: st->tr_rotate = roh_oder_null(v, vlen); return 1;
    case P_SCALE: st->tr_scale = roh_oder_null(v, vlen); return 1;
    case P_FILTER: st->filter = roh_oder_null(v, vlen); return 1;
    case P_BACKDROP_FILTER: st->backdrop_filter = roh_oder_null(v, vlen); return 1;
    case P_CLIP_PATH: st->clip_path = roh_oder_null(v, vlen); return 1;
    case P_MIX_BLEND_MODE: { int l; const char* p = roh(v, vlen, &l); st->blend = (uint8_t)blend_modus(p, l); return 1; }
    case P_BG_BLEND_MODE: { int l; const char* p = roh(v, vlen, &l); int k = 0; while (k < l && p[k] != ',' && p[k] != ' ') k++; st->bg_blend = (uint8_t)blend_modus(p, k); return 1; }
    case P_TRANSITION: uebergang_kurz(st, v, vlen); return 1;
    case P_TRANSITION_PROPERTY: { struct stil_anim* a = anim_schreibbar(st); if (a) a->tr_prop = roh_oder_null(v, vlen) ? roh_oder_null(v, vlen) : "none"; return 1; }
    case P_TRANSITION_DURATION: { struct stil_anim* a = anim_schreibbar(st); if (a) a->tr_dur = roh_oder_null(v, vlen); return 1; }
    case P_TRANSITION_TIMING_FUNCTION: { struct stil_anim* a = anim_schreibbar(st); if (a) a->tr_timing = roh_oder_null(v, vlen); return 1; }
    case P_TRANSITION_DELAY: { struct stil_anim* a = anim_schreibbar(st); if (a) a->tr_delay = roh_oder_null(v, vlen); return 1; }
    case P_ANIMATION: animation_kurz(st, v, vlen); return 1;
    case P_ANIMATION_NAME: { struct stil_anim* a = anim_schreibbar(st); if (a) { const char* t = roh_oder_null(v, vlen); a->an_name = t ? t : "none"; } return 1; }
    case P_ANIMATION_DURATION: { struct stil_anim* a = anim_schreibbar(st); if (a) a->an_dur = roh_oder_null(v, vlen); return 1; }
    case P_ANIMATION_TIMING_FUNCTION: { struct stil_anim* a = anim_schreibbar(st); if (a) a->an_timing = roh_oder_null(v, vlen); return 1; }
    case P_ANIMATION_DELAY: { struct stil_anim* a = anim_schreibbar(st); if (a) a->an_delay = roh_oder_null(v, vlen); return 1; }
    case P_ANIMATION_ITERATION_COUNT: { struct stil_anim* a = anim_schreibbar(st); if (a) a->an_count = roh_oder_null(v, vlen); return 1; }
    case P_ANIMATION_DIRECTION: { struct stil_anim* a = anim_schreibbar(st); if (a) a->an_dir = roh_oder_null(v, vlen); return 1; }
    case P_ANIMATION_FILL_MODE: { struct stil_anim* a = anim_schreibbar(st); if (a) a->an_fill = roh_oder_null(v, vlen); return 1; }
    case P_ANIMATION_PLAY_STATE: { struct stil_anim* a = anim_schreibbar(st); if (a) a->an_state = roh_oder_null(v, vlen); return 1; }
    case P_COLUMNS: spalten_kurz(st, v, vlen, cx); return 1;
    case P_COLUMN_COUNT: { const char* p = v; n = wort_naechstes(&p, e, &w); int z; st->col_count = 0; if (n > 0 && !kw(w, n, "auto") && css_zahl1000(w, w + n, &z)) { int c = z / 1000; st->col_count = (uint8_t)(c < 0 ? 0 : c > 64 ? 64 : c); } return 1; }
    case P_COLUMN_WIDTH: { const char* p = v; n = wort_naechstes(&p, e, &w); struct len l; st->col_width.k = LEN_AUTO; st->col_width.px = 0; st->col_width.pct = 0; st->col_width.pad = 0; if (n > 0 && css_laenge(w, w + n, cx, &l) && l.k == LEN_PX) st->col_width = l; return 1; }
    case P_COLUMN_FILL: { const char* p = v; n = wort_naechstes(&p, e, &w); st->col_fill_auto = n > 0 && kw(w, n, "auto"); return 1; }
    case P_COLUMN_SPAN: { const char* p = v; n = wort_naechstes(&p, e, &w); st->col_span_all = n > 0 && kw(w, n, "all"); return 1; }
    case P_COLUMN_RULE: case P_COLUMN_RULE_WIDTH: case P_COLUMN_RULE_STYLE: case P_COLUMN_RULE_COLOR: {
        const char* p = v;
        if (prop == P_COLUMN_RULE) { st->col_rule_style = BS_NONE; st->col_rule_w = 3; st->col_rule_color = COL_CURRENT; }
        while ((n = wort_naechstes(&p, e, &w)) > 0) {
            int s = rahmen_stil_wort(w, n); int px; uint32_t c;
            if (s >= 0 && (prop == P_COLUMN_RULE || prop == P_COLUMN_RULE_STYLE)) st->col_rule_style = (uint8_t)s;
            else if (breite_wort(w, n, cx, &px) && (prop == P_COLUMN_RULE || prop == P_COLUMN_RULE_WIDTH)) st->col_rule_w = (uint8_t)px;
            else if (css_farbe(w, w + n, &c) && (prop == P_COLUMN_RULE || prop == P_COLUMN_RULE_COLOR)) st->col_rule_color = c;
        }
        return 1;
    }
    case P_BREAK_INSIDE: case P_PAGE_BREAK_INSIDE: { const char* p = v; n = wort_naechstes(&p, e, &w); st->break_avoid = n > 0 && css_ci_praefix(w, n, "avoid"); return 1; }
    case P_BREAK_BEFORE: case P_BREAK_AFTER: case P_PAGE_BREAK_BEFORE: case P_PAGE_BREAK_AFTER: {
        const char* p = v; n = wort_naechstes(&p, e, &w);
        int col = n == 6 && css_ci_praefix(w, n, "column") && (prop == P_BREAK_BEFORE || prop == P_BREAK_AFTER);
        if (prop == P_BREAK_BEFORE || prop == P_PAGE_BREAK_BEFORE) st->break_before_col = (uint8_t)col; else st->break_after_col = (uint8_t)col;
        return 1;
    }
    case P_COLUMN_GAP: case P_GRID_COLUMN_GAP: case P_GAP: case P_GRID_GAP: {
        /* nur der Spaltenabstand fuer Mehrspaltensatz; die Gitter-/Flex-Werte setzt cssprop.c */
        const char* p = v; const char* letztes = 0; int ln = 0;
        while ((n = wort_naechstes(&p, e, &w)) > 0) { letztes = w; ln = n; }
        if (letztes) {
            struct len l;
            if (kw(letztes, ln, "normal")) { st->col_gap.k = LEN_AUTO; st->col_gap.px = 0; st->col_gap.pct = 0; st->col_gap.pad = 0; }
            else if (css_laenge(letztes, letztes + ln, cx, &l)) st->col_gap = l;
        }
        return 0;   /* weiter an cssprop.c */
    }
    default: return 0;
    }
}

void css_neu_kopieren(struct style* st, int prop, const struct style* s) {
    switch (prop) {
    case P_TRANSFORM: st->transform = s->transform; break;
    case P_TRANSFORM_ORIGIN: st->transform_origin = s->transform_origin; break;
    case P_PERSPECTIVE: st->perspective = s->perspective; break;
    case P_PERSPECTIVE_ORIGIN: st->perspective_origin = s->perspective_origin; break;
    case P_TRANSFORM_STYLE: st->preserve3d = s->preserve3d; break;
    case P_BACKFACE_VISIBILITY: st->backface_hidden = s->backface_hidden; break;
    case P_CURSOR: st->cursor = s->cursor; st->cursor_url = s->cursor_url; st->cursor_hx = s->cursor_hx; st->cursor_hy = s->cursor_hy; break;
    case P_TRANSLATE: st->tr_translate = s->tr_translate; break;
    case P_ROTATE: st->tr_rotate = s->tr_rotate; break;
    case P_SCALE: st->tr_scale = s->tr_scale; break;
    case P_FILTER: st->filter = s->filter; break;
    case P_BACKDROP_FILTER: st->backdrop_filter = s->backdrop_filter; break;
    case P_CLIP_PATH: st->clip_path = s->clip_path; break;
    case P_MIX_BLEND_MODE: st->blend = s->blend; break;
    case P_BG_BLEND_MODE: st->bg_blend = s->bg_blend; break;
    case P_TRANSITION: case P_TRANSITION_PROPERTY: case P_TRANSITION_DURATION: case P_TRANSITION_TIMING_FUNCTION: case P_TRANSITION_DELAY:
    case P_ANIMATION: case P_ANIMATION_NAME: case P_ANIMATION_DURATION: case P_ANIMATION_TIMING_FUNCTION: case P_ANIMATION_DELAY:
    case P_ANIMATION_ITERATION_COUNT: case P_ANIMATION_DIRECTION: case P_ANIMATION_FILL_MODE: case P_ANIMATION_PLAY_STATE: st->anim_d = s->anim_d; break;
    case P_COLUMNS: st->col_count = s->col_count; st->col_width = s->col_width; break;
    case P_COLUMN_COUNT: st->col_count = s->col_count; break;
    case P_COLUMN_WIDTH: st->col_width = s->col_width; break;
    case P_COLUMN_FILL: st->col_fill_auto = s->col_fill_auto; break;
    case P_COLUMN_SPAN: st->col_span_all = s->col_span_all; break;
    case P_COLUMN_RULE: st->col_rule_style = s->col_rule_style; st->col_rule_w = s->col_rule_w; st->col_rule_color = s->col_rule_color; break;
    case P_COLUMN_RULE_WIDTH: st->col_rule_w = s->col_rule_w; break;
    case P_COLUMN_RULE_STYLE: st->col_rule_style = s->col_rule_style; break;
    case P_COLUMN_RULE_COLOR: st->col_rule_color = s->col_rule_color; break;
    case P_BREAK_INSIDE: case P_PAGE_BREAK_INSIDE: st->break_avoid = s->break_avoid; break;
    case P_BREAK_BEFORE: case P_PAGE_BREAK_BEFORE: st->break_before_col = s->break_before_col; break;
    case P_BREAK_AFTER: case P_PAGE_BREAK_AFTER: st->break_after_col = s->break_after_col; break;
    case P_COLUMN_GAP: case P_GRID_COLUMN_GAP: case P_GAP: case P_GRID_GAP: st->col_gap = s->col_gap; break;
    default: break;
    }
}
