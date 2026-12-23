/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef PDF_DOC_H
#define PDF_DOC_H
/*
 * pdf_doc.h — Dokumentebene: Textzeichenfolgen, Seitentabelle, Ziele, Gliederung, Verweise, Anmerkungen, Textsuche.
 */
#include "pdf_render.h"
#include "pdf_image.h"
#include "pdf_shade.h"

/* ───────── Textzeichenfolgen -> UTF-8 ───────── */
static const uint16_t pdf_docenc_hi[32] = {   /* PDFDocEncoding 0x80..0x9F */
    0x2022, 0x2020, 0x2021, 0x2026, 0x2014, 0x2013, 0x0192, 0x2044, 0x2039, 0x203A, 0x2212, 0x2030, 0x201E, 0x201C, 0x201D, 0x2018,
    0x2019, 0x201A, 0x2122, 0xFB01, 0xFB02, 0x0141, 0x0152, 0x0160, 0x0178, 0x017D, 0x0131, 0x0142, 0x0153, 0x0161, 0x017E, 0xFFFD };
static int pdf_utf8_put(char* o, int cap, int pos, uint32_t c) {
    if (c < 0x80) { if (pos + 1 < cap) o[pos++] = (char)c; }
    else if (c < 0x800) { if (pos + 2 < cap) { o[pos++] = (char)(0xC0 | (c >> 6)); o[pos++] = (char)(0x80 | (c & 63)); } }
    else if (c < 0x10000) { if (pos + 3 < cap) { o[pos++] = (char)(0xE0 | (c >> 12)); o[pos++] = (char)(0x80 | ((c >> 6) & 63)); o[pos++] = (char)(0x80 | (c & 63)); } }
    else { if (pos + 4 < cap) { o[pos++] = (char)(0xF0 | (c >> 18)); o[pos++] = (char)(0x80 | ((c >> 12) & 63)); o[pos++] = (char)(0x80 | ((c >> 6) & 63)); o[pos++] = (char)(0x80 | (c & 63)); } }
    return pos;
}
/* PDF-Textstring -> UTF-8 (NUL-terminiert). Rueckgabe: Laenge. */
static int pdf_text_utf8(pdf_o* s, char* out, int cap) {
    int pos = 0; if (cap < 1) return 0; out[0] = 0;
    if (!s || s->t != PO_STR) return 0;
    const uint8_t* d = s->u.s; uint32_t n = s->n;
    if (n >= 2 && d[0] == 0xFE && d[1] == 0xFF) {
        for (uint32_t i = 2; i + 1 < n; i += 2) {
            uint32_t c = ((uint32_t)d[i] << 8) | d[i + 1];
            if (c >= 0xD800 && c < 0xDC00 && i + 3 < n) { uint32_t c2 = ((uint32_t)d[i + 2] << 8) | d[i + 3]; if (c2 >= 0xDC00 && c2 < 0xE000) { c = 0x10000 + ((c - 0xD800) << 10) + (c2 - 0xDC00); i += 2; } }
            pos = pdf_utf8_put(out, cap, pos, c);
        }
    } else if (n >= 2 && d[0] == 0xFF && d[1] == 0xFE) {
        for (uint32_t i = 2; i + 1 < n; i += 2) pos = pdf_utf8_put(out, cap, pos, ((uint32_t)d[i + 1] << 8) | d[i]);
    } else if (n >= 3 && d[0] == 0xEF && d[1] == 0xBB && d[2] == 0xBF) {
        for (uint32_t i = 3; i < n && pos + 1 < cap; i++) out[pos++] = (char)d[i];
    } else {
        for (uint32_t i = 0; i < n; i++) {
            uint32_t c = d[i];
            if (c >= 0x80 && c < 0xA0) c = pdf_docenc_hi[c - 0x80]; else if (c == 0xA0) c = 0x20AC;
            pos = pdf_utf8_put(out, cap, pos, c);
        }
    }
    out[pos] = 0; return pos;
}
static int pdf_info_feld(pdf_doc* D, const char* key, char* out, int cap) {
    out[0] = 0;
    pdf_o* info = pdf_get(D, pdf_dget(D, D->trailer, "Info"));
    if (!info || info->t != PO_DICT) return 0;
    return pdf_text_utf8(pdf_get(D, pdf_dget(D, info, key)), out, cap);
}

/* ───────── Seitentabelle ───────── */
static int pdf_tab_rek(pdf_doc* D, pdf_o* node, pdf_o** tab, int cap, int* n, int tiefe) {
    if (tiefe > 40 || !node || node->t != PO_DICT || *n >= cap) return 0;
    pdf_o* kids = pdf_dget(D, node, "Kids");
    int baum = kids->t == PO_ARR && !pdf_name_ist(pdf_dget(D, node, "Type"), "Page");
    if (!baum) { tab[(*n)++] = node; return 1; }
    for (uint32_t i = 0; i < kids->n; i++) pdf_tab_rek(D, pdf_aget(D, kids, i), tab, cap, n, tiefe + 1);
    return 1;
}
/* Tabelle der Seitenobjekte (einmal anlegen; dauerhaft). */
static pdf_o** pdf_st_tab = 0; static int pdf_st_n = 0; static pdf_doc* pdf_st_fuer = 0;
static void pdf_seiten_tabelle_vergessen(void) { pdf_st_tab = 0; pdf_st_n = 0; pdf_st_fuer = 0; }
static pdf_o** pdf_seiten_tabelle(pdf_doc* D, int* n) {
    if (pdf_st_fuer == D && pdf_st_tab) { *n = pdf_st_n; return pdf_st_tab; }
    int cap = D->seitenzahl > 0 ? D->seitenzahl : 1;
    pdf_o** t = (pdf_o**)pdf_dauer_alloc(&D->mem, sizeof(pdf_o*) * (size_t)cap);
    if (!t) { *n = 0; return 0; }
    int k = 0; pdf_tab_rek(D, D->pages_root, t, cap, &k, 0);
    pdf_st_fuer = D; pdf_st_tab = t; pdf_st_n = k; *n = k; return t;
}
static int pdf_seite_nr_von(pdf_doc* D, pdf_o* pageobj) {
    int n; pdf_o** t = pdf_seiten_tabelle(D, &n);
    if (!t) return -1;
    pdf_o* p = pdf_get(D, pageobj);
    for (int i = 0; i < n; i++) if (t[i] == p) return i;
    return -1;
}

/* ───────── Ziele ───────── */
typedef struct { int page; double left, top; int has_left, has_top; int fit; } pdf_dest;

static int pdf_nametree_suche(pdf_doc* D, pdf_o* node, const uint8_t* key, uint32_t kn, pdf_o** out, int tiefe) {
    node = pdf_get(D, node);
    if (!node || node->t != PO_DICT || tiefe > 20) return 0;
    pdf_o* names = pdf_get(D, pdf_dget(D, node, "Names"));
    if (names && names->t == PO_ARR) {
        for (uint32_t i = 0; i + 1 < names->n; i += 2) {
            pdf_o* k = pdf_get(D, pdf_aget(D, names, i));
            if (k && k->t == PO_STR && k->n == kn) { uint32_t j = 0; while (j < kn && k->u.s[j] == key[j]) j++; if (j == kn) { *out = pdf_get(D, pdf_aget(D, names, i + 1)); return 1; } }
        }
    }
    pdf_o* kids = pdf_get(D, pdf_dget(D, node, "Kids"));
    if (kids && kids->t == PO_ARR) for (uint32_t i = 0; i < kids->n; i++) if (pdf_nametree_suche(D, pdf_aget(D, kids, i), key, kn, out, tiefe + 1)) return 1;
    return 0;
}
static int pdf_dest_lesen(pdf_doc* D, pdf_o* o, pdf_dest* d, int tiefe) {
    o = pdf_get(D, o);
    d->page = -1; d->has_left = d->has_top = 0; d->left = d->top = 0; d->fit = 0;
    if (!o || tiefe > 6) return 0;
    if (o->t == PO_DICT) return pdf_dest_lesen(D, pdf_dget(D, o, "D"), d, tiefe + 1);
    if (o->t == PO_NAME || o->t == PO_STR) {
        pdf_o* tgt = 0;
        pdf_o* dests = pdf_get(D, pdf_dget(D, D->root, "Dests"));
        if (o->t == PO_NAME && dests && dests->t == PO_DICT) tgt = pdf_get(D, pdf_dget(D, dests, (const char*)o->u.s));
        if ((!tgt || tgt->t == PO_NULL)) {
            pdf_o* nm = pdf_get(D, pdf_dget(D, D->root, "Names"));
            pdf_o* dt = nm && nm->t == PO_DICT ? pdf_dget(D, nm, "Dests") : 0;
            pdf_o* res = 0;
            if (dt && pdf_nametree_suche(D, dt, o->u.s, o->n, &res, 0)) tgt = res;
        }
        if (!tgt || tgt->t == PO_NULL) return 0;
        return pdf_dest_lesen(D, tgt, d, tiefe + 1);
    }
    if (o->t != PO_ARR || o->n < 1) return 0;
    pdf_o* pg = pdf_aget(D, o, 0);
    pdf_o* pgv = pdf_get(D, pg);
    if (pgv && (pgv->t == PO_INT)) d->page = (int)pgv->u.i;
    else d->page = pdf_seite_nr_von(D, pgv);
    if (d->page < 0) return 0;
    pdf_o* t = pdf_get(D, pdf_aget(D, o, 1));
    const char* tn = t && t->t == PO_NAME ? (const char*)t->u.s : "";
    pdf_o* a2 = pdf_get(D, pdf_aget(D, o, 2)); pdf_o* a3 = pdf_get(D, pdf_aget(D, o, 3));
    int num2 = a2 && (a2->t == PO_INT || a2->t == PO_REAL), num3 = a3 && (a3->t == PO_INT || a3->t == PO_REAL);
    if (pdf_seq(tn, "XYZ")) { if (num2) { d->left = pdf_zahl(a2, 0); d->has_left = 1; } if (num3) { d->top = pdf_zahl(a3, 0); d->has_top = 1; } }
    else if (pdf_seq(tn, "FitH") || pdf_seq(tn, "FitBH")) { if (num2) { d->top = pdf_zahl(a2, 0); d->has_top = 1; } d->fit = 1; }
    else if (pdf_seq(tn, "FitV") || pdf_seq(tn, "FitBV")) { if (num2) { d->left = pdf_zahl(a2, 0); d->has_left = 1; } d->fit = 2; }
    else if (pdf_seq(tn, "FitR")) { pdf_o* a5 = pdf_get(D, pdf_aget(D, o, 5)); if (a5) { d->top = pdf_zahl(a5, 0); d->has_top = 1; } if (num2) { d->left = pdf_zahl(a2, 0); d->has_left = 1; } }
    else d->fit = 3;
    return 1;
}

/* ───────── Gliederung ───────── */
typedef struct { const char* titel; int ebene, seite, hat_kinder, offen, has_top; double top; } pdf_gl_e;
typedef struct { pdf_gl_e* e; int n, cap; int voll; } pdf_gl;

static void pdf_gl_rek(pdf_doc* D, pdf_o* item, int ebene, pdf_gl* G, int* guard) {
    while (item && item->t == PO_DICT && G->n < G->cap && (*guard)++ < 100000) {
        pdf_gl_e* e = &G->e[G->n++];
        char buf[160];
        pdf_text_utf8(pdf_get(D, pdf_dget(D, item, "Title")), buf, sizeof buf);
        int l = 0; while (buf[l]) l++;
        char* t = (char*)pdf_dauer_alloc(&D->mem, (size_t)l + 1);
        if (t) { for (int i = 0; i <= l; i++) t[i] = buf[i]; }
        e->titel = t ? t : ""; e->ebene = ebene; e->seite = -1; e->has_top = 0; e->top = 0;
        pdf_dest dd;
        pdf_o* dest = pdf_dget(D, item, "Dest");
        if (dest->t == PO_NULL) {
            pdf_o* a = pdf_get(D, pdf_dget(D, item, "A"));
            if (a && a->t == PO_DICT && pdf_seq(pdf_dict_name(D, a, "S"), "GoTo")) dest = pdf_dget(D, a, "D");
        }
        if (dest->t != PO_NULL && pdf_dest_lesen(D, dest, &dd, 0)) { e->seite = dd.page; e->has_top = dd.has_top; e->top = dd.top; }
        pdf_o* first = pdf_get(D, pdf_dget(D, item, "First"));
        int cnt = (int)pdf_int(pdf_get(D, pdf_dget(D, item, "Count")), 0);
        e->hat_kinder = first && first->t == PO_DICT; e->offen = cnt > 0;
        if (e->hat_kinder && ebene < 12) pdf_gl_rek(D, first, ebene + 1, G, guard);
        item = pdf_get(D, pdf_dget(D, item, "Next"));
    }
    if (G->n >= G->cap) G->voll = 1;
}
static int pdf_gliederung_laden(pdf_doc* D, pdf_gl* G) {
    G->n = 0; G->voll = 0; G->cap = 4000; G->e = 0;
    pdf_o* ol = pdf_get(D, pdf_dget(D, D->root, "Outlines"));
    if (!ol || ol->t != PO_DICT) return 0;
    pdf_o* first = pdf_get(D, pdf_dget(D, ol, "First"));
    if (!first || first->t != PO_DICT) return 0;
    G->e = (pdf_gl_e*)pdf_dauer_alloc(&D->mem, sizeof(pdf_gl_e) * (size_t)G->cap);
    if (!G->e) return 0;
    int guard = 0;
    pdf_gl_rek(D, first, 0, G, &guard);
    return G->n;
}

/* ───────── Verweise einer Seite ───────── */
enum { LK_SEITE = 1, LK_URI, LK_NAMED };
typedef struct { double r[4]; int art; int seite; double top; int has_top; char uri[256]; int named; } pdf_link;
static void pdf_rect_norm(pdf_doc* D, pdf_o* a, double* r) {
    double v[4] = { 0, 0, 0, 0 }; pdf_arr_lies(D, a, v, 4);
    r[0] = v[0] < v[2] ? v[0] : v[2]; r[2] = v[0] < v[2] ? v[2] : v[0]; r[1] = v[1] < v[3] ? v[1] : v[3]; r[3] = v[1] < v[3] ? v[3] : v[1];
}
static int pdf_links_holen(pdf_doc* D, const pdf_seite* s, pdf_link* out, int max) {
    int n = 0;
    pdf_o* an = pdf_get(D, pdf_dget(D, s->page, "Annots"));
    if (!an || an->t != PO_ARR) return 0;
    for (uint32_t i = 0; i < an->n && n < max; i++) {
        pdf_o* a = pdf_get(D, pdf_aget(D, an, i));
        if (!a || a->t != PO_DICT || !pdf_seq(pdf_dict_name(D, a, "Subtype"), "Link")) continue;
        pdf_link* L = &out[n]; pdf_zero(L, sizeof *L);
        pdf_rect_norm(D, pdf_dget(D, a, "Rect"), L->r);
        pdf_dest dd; pdf_o* dest = pdf_dget(D, a, "Dest");
        pdf_o* act = pdf_get(D, pdf_dget(D, a, "A"));
        if (dest->t != PO_NULL) {
            if (pdf_dest_lesen(D, dest, &dd, 0)) { L->art = LK_SEITE; L->seite = dd.page; L->has_top = dd.has_top; L->top = dd.top; }
        } else if (act && act->t == PO_DICT) {
            const char* sn = pdf_dict_name(D, act, "S");
            if (pdf_seq(sn, "GoTo")) { if (pdf_dest_lesen(D, pdf_dget(D, act, "D"), &dd, 0)) { L->art = LK_SEITE; L->seite = dd.page; L->has_top = dd.has_top; L->top = dd.top; } }
            else if (pdf_seq(sn, "URI")) {
                pdf_o* u = pdf_get(D, pdf_dget(D, act, "URI"));
                if (u && u->t == PO_STR) { uint32_t k = 0; while (k < u->n && k < 255) { L->uri[k] = (char)u->u.s[k]; k++; } L->uri[k] = 0; L->art = LK_URI; }
            } else if (pdf_seq(sn, "Named")) {
                const char* nm = pdf_dict_name(D, act, "N");
                L->named = pdf_seq(nm, "NextPage") ? 1 : pdf_seq(nm, "PrevPage") ? 2 : pdf_seq(nm, "FirstPage") ? 3 : pdf_seq(nm, "LastPage") ? 4 : 0;
                if (L->named) L->art = LK_NAMED;
            }
        }
        if (L->art) n++;
    }
    return n;
}

/* ───────── Anmerkungen zeichnen ───────── */
static void pdf_annot_farbe(pdf_doc* D, pdf_o* a, const char* key, uint32_t def, uint32_t* out) {
    pdf_o* c = pdf_get(D, pdf_dget(D, a, key)); double v[4];
    *out = def;
    if (!c || c->t != PO_ARR) return;
    int n = pdf_arr_lies(D, c, v, 4);
    if (n == 1) *out = pdf_cs_rgbwert(&pdf_cs_gray, v); else if (n == 3) *out = pdf_cs_rgbwert(&pdf_cs_rgb, v); else if (n == 4) *out = pdf_cs_rgbwert(&pdf_cs_cmyk, v);
}
/* Ersatzdarstellung ohne Erscheinungsstrom */
static void pdf_annot_ersatz(pdf_rend* R, pdf_o* a, const char* st, const pm_t* pagem) {
    pdf_doc* D = R->D;
    uint32_t col; double ca = pdf_zahl(pdf_get(D, pdf_dget(D, a, "CA")), 1);
    uint8_t ops[40]; double pts[80]; rpath p; rp_init(&p, ops, 40, pts, 80);
    pdf_gs* g = &R->g;
    double r[4]; pdf_rect_norm(D, pdf_dget(D, a, "Rect"), r);
    if (pdf_seq(st, "Highlight") || pdf_seq(st, "Underline") || pdf_seq(st, "StrikeOut") || pdf_seq(st, "Squiggly")) {
        pdf_o* q = pdf_get(D, pdf_dget(D, a, "QuadPoints"));
        if (!q || q->t != PO_ARR) return;
        pdf_annot_farbe(D, a, "C", pdf_seq(st, "Highlight") ? 0xFFFF00 : 0xFF0000, &col);
        for (uint32_t i = 0; i + 7 < q->n; i += 8) {
            double v[8]; for (int k = 0; k < 8; k++) v[k] = pdf_arr_num(D, q, i + (uint32_t)k, 0);
            rp_clear(&p);
            if (pdf_seq(st, "Highlight")) {
                rp_move(&p, v[0], v[1]); rp_line(&p, v[2], v[3]); rp_line(&p, v[6], v[7]); rp_line(&p, v[4], v[5]); rp_close(&p);
                rpaint P; pdf_paint_init(R, &P, col, ca); P.mode = BM_MULTIPLY;
                pdf_fill_quelle(R, &p, pagem, 0, &P);
            } else {
                double x0, y0, x1, y1;
                if (pdf_seq(st, "StrikeOut")) { x0 = (v[0] + v[4]) / 2; y0 = (v[1] + v[5]) / 2; x1 = (v[2] + v[6]) / 2; y1 = (v[3] + v[7]) / 2; }
                else { x0 = v[4]; y0 = v[5]; x1 = v[6]; y1 = v[7]; }
                rp_move(&p, x0, y0); rp_line(&p, x1, y1);
                pdf_gs sv = *g; g->lw = 1; g->cap = 0; g->ndash = 0;
                rpaint P; pdf_paint_init(R, &P, col, ca);
                pdf_stroke_quelle(R, &p, pagem, &P);
                *g = sv;
            }
        }
        return;
    }
    if (pdf_seq(st, "Square") || pdf_seq(st, "Circle")) {
        double bw = 1; pdf_o* bs = pdf_get(D, pdf_dget(D, a, "BS")); if (bs && bs->t == PO_DICT) bw = pdf_zahl(pdf_get(D, pdf_dget(D, bs, "W")), 1);
        pdf_annot_farbe(D, a, "C", 0x000000, &col);
        double x0 = r[0] + bw / 2, y0 = r[1] + bw / 2, x1 = r[2] - bw / 2, y1 = r[3] - bw / 2;
        if (pdf_seq(st, "Square")) rp_rect(&p, x0, y0, x1 - x0, y1 - y0);
        else {
            double cx = (x0 + x1) / 2, cy = (y0 + y1) / 2, rx = (x1 - x0) / 2, ry = (y1 - y0) / 2, k = 0.5522847498;
            rp_move(&p, cx + rx, cy); rp_curve(&p, cx + rx, cy + k * ry, cx + k * rx, cy + ry, cx, cy + ry); rp_curve(&p, cx - k * rx, cy + ry, cx - rx, cy + k * ry, cx - rx, cy);
            rp_curve(&p, cx - rx, cy - k * ry, cx - k * rx, cy - ry, cx, cy - ry); rp_curve(&p, cx + k * rx, cy - ry, cx + rx, cy - k * ry, cx + rx, cy); rp_close(&p);
        }
        uint32_t ic; pdf_annot_farbe(D, a, "IC", 0xFFFFFFFFu, &ic);
        if (ic != 0xFFFFFFFFu) { rpaint P; pdf_paint_init(R, &P, ic, ca); pdf_fill_quelle(R, &p, pagem, 0, &P); }
        pdf_gs sv = *g; g->lw = bw; g->cap = 0; g->join = 0; g->ndash = 0;
        rpaint P; pdf_paint_init(R, &P, col, ca); pdf_stroke_quelle(R, &p, pagem, &P);
        *g = sv; return;
    }
    if (pdf_seq(st, "Line")) {
        pdf_o* l = pdf_get(D, pdf_dget(D, a, "L")); double v[4];
        if (!l || l->t != PO_ARR || pdf_arr_lies(D, l, v, 4) < 4) return;
        pdf_annot_farbe(D, a, "C", 0x000000, &col);
        rp_move(&p, v[0], v[1]); rp_line(&p, v[2], v[3]);
        pdf_gs sv = *g; g->lw = 1; g->ndash = 0; rpaint P; pdf_paint_init(R, &P, col, ca); pdf_stroke_quelle(R, &p, pagem, &P); *g = sv; return;
    }
    if (pdf_seq(st, "Ink")) {
        pdf_o* il = pdf_get(D, pdf_dget(D, a, "InkList")); if (!il || il->t != PO_ARR) return;
        pdf_annot_farbe(D, a, "C", 0x000000, &col);
        double bw = 1; pdf_o* bs = pdf_get(D, pdf_dget(D, a, "BS")); if (bs && bs->t == PO_DICT) bw = pdf_zahl(pdf_get(D, pdf_dget(D, bs, "W")), 1);
        for (uint32_t i = 0; i < il->n; i++) {
            pdf_o* st2 = pdf_get(D, pdf_aget(D, il, i)); if (!st2 || st2->t != PO_ARR) continue;
            rpath* pp = &R->gpath; rp_clear(pp);
            for (uint32_t k = 0; k + 1 < st2->n; k += 2) { double x = pdf_arr_num(D, st2, k, 0), y = pdf_arr_num(D, st2, k + 1, 0); if (k == 0) rp_move(pp, x, y); else rp_line(pp, x, y); }
            pdf_gs sv = *g; g->lw = bw; g->cap = 1; g->join = 1; g->ndash = 0;
            rpaint P; pdf_paint_init(R, &P, col, ca); pdf_stroke_quelle(R, pp, pagem, &P); *g = sv;
        }
    }
}

static void pdf_annots_zeichnen(pdf_rend* R, const pdf_seite* s, const pm_t* pagem) {
    pdf_doc* D = R->D;
    pdf_o* an = pdf_get(D, pdf_dget(D, s->page, "Annots"));
    if (!an || an->t != PO_ARR) return;
    pdf_gs basegs = R->g; size_t am = R->arena_pos;
    for (uint32_t i = 0; i < an->n && !R->abbruch; i++) {
        pdf_o* a = pdf_get(D, pdf_aget(D, an, i));
        if (!a || a->t != PO_DICT) continue;
        const char* st = pdf_dict_name(D, a, "Subtype");
        if (pdf_seq(st, "Popup") || pdf_seq(st, "Link")) continue;
        int fl = (int)pdf_int(pdf_get(D, pdf_dget(D, a, "F")), 0);
        if (fl & (2 | 32)) continue;
        pdf_o* oc = pdf_dget(D, a, "OC"); if (oc->t != PO_NULL && pdf_oc_verborgen(R, oc)) continue;
        R->g = basegs; R->arena_pos = am;
        pdf_o* ap = pdf_get(D, pdf_dget(D, a, "AP"));
        pdf_o* nrm = ap && ap->t == PO_DICT ? pdf_get(D, pdf_dget(D, ap, "N")) : 0;
        if (nrm && nrm->t == PO_DICT) {
            const char* as = pdf_dict_name(D, a, "AS");
            nrm = as[0] ? pdf_get(D, pdf_dget(D, nrm, as)) : 0;
        }
        if (!nrm || nrm->t != PO_STREAM) {
            if (!ap || ap->t != PO_DICT || pdf_dget(D, ap, "N")->t == PO_NULL) pdf_annot_ersatz(R, a, st, pagem);
            continue;
        }
        double r[4]; pdf_rect_norm(D, pdf_dget(D, a, "Rect"), r);
        double bb[4] = { 0, 0, 1, 1 }; pdf_o* bo = pdf_get(D, pdf_dget(D, nrm, "BBox"));
        if (bo && bo->t == PO_ARR) pdf_rect_norm(D, bo, bb); else continue;
        pm_t fm = pm_ident(); pdf_o* mo = pdf_get(D, pdf_dget(D, nrm, "Matrix"));
        if (mo && mo->t == PO_ARR && mo->n >= 6) { double v[6]; for (int k = 0; k < 6; k++) v[k] = pdf_arr_num(D, mo, (uint32_t)k, 0); fm = pm_make(v[0], v[1], v[2], v[3], v[4], v[5]); }
        double cx[4] = { bb[0], bb[2], bb[2], bb[0] }, cy[4] = { bb[1], bb[1], bb[3], bb[3] };
        double tx0 = 1e30, ty0 = 1e30, tx1 = -1e30, ty1 = -1e30;
        for (int k = 0; k < 4; k++) { double x, y; pm_pt(&fm, cx[k], cy[k], &x, &y); if (x < tx0) tx0 = x; if (x > tx1) tx1 = x; if (y < ty0) ty0 = y; if (y > ty1) ty1 = y; }
        double sx = tx1 - tx0 > 1e-9 ? (r[2] - r[0]) / (tx1 - tx0) : 1, sy = ty1 - ty0 > 1e-9 ? (r[3] - r[1]) / (ty1 - ty0) : 1;
        pm_t A = pm_make(sx, 0, 0, sy, r[0] - tx0 * sx, r[1] - ty0 * sy);
        R->g.ctm = pm_mul(A, *pagem);
        pdf_do_form(R, nrm, s->resources);
    }
    R->g = basegs; R->arena_pos = am;
}

/* ───────── Textauszug / Suche ───────── */
typedef struct { uint32_t cp; float x0, y0, x1, y1; } pdf_tz;     /* cp == '\n': Zeilenwechsel, cp == ' ' mit leerem Rechteck: Luecke */
typedef struct { pdf_tz* z; int n, cap; } pdf_txt;

static void pdf_txt_sammeln(void* ud, const pdf_tglyph* g) {
    pdf_txt* T = (pdf_txt*)ud;
    if (g->nu == 0 || g->ende_zeile == 1) {
        if (T->n > 0 && T->z[T->n - 1].cp != '\n' && T->n < T->cap) { pdf_tz* z = &T->z[T->n++]; z->cp = '\n'; z->x0 = z->y0 = z->x1 = z->y1 = 0; }
        return;
    }
    if (g->ende_zeile == 2) {
        if (T->n > 0 && T->z[T->n - 1].cp != ' ' && T->z[T->n - 1].cp != '\n' && T->n < T->cap) { pdf_tz* z = &T->z[T->n++]; z->cp = ' '; z->x0 = z->x1 = g->x; z->y0 = z->y1 = g->y; }
        return;
    }
    float x0 = g->x, x1 = g->x + g->w, y0 = g->y - (g->h > 0 ? g->h : 0), y1 = g->y;
    if (g->h < 0) { y0 = g->y; y1 = g->y - g->h; }
    if (x1 < x0) { float t = x0; x0 = x1; x1 = t; }
    for (int i = 0; i < g->nu && T->n < T->cap; i++) {
        pdf_tz* z = &T->z[T->n++]; z->cp = g->u[i];
        float w = (x1 - x0) / g->nu; z->x0 = x0 + w * i; z->x1 = x0 + w * (i + 1); z->y0 = y0; z->y1 = y1;
    }
}
/* Text einer Seite im Zielraum der Matrix m (ohne Zeichnen). Speicher der Arena wird anschliessend frei. */
static int pdf_seite_text(pdf_rend* R, const pdf_seite* s, pm_t m, pdf_txt* T) {
    rcanvas cv; uint32_t dummy = 0; cv.px = &dummy; cv.ox = -20000; cv.oy = -20000; cv.w = 40000; cv.h = 40000;   /* px wird nie beschrieben */
    R->nur_text = 1; R->txt = pdf_txt_sammeln; R->txt_ud = T; T->n = 0;
    pdf_seite_zeichnen(R, s, &cv, m);
    R->nur_text = 0; R->txt = 0; R->txt_ud = 0;
    return T->n;
}

/* Kleinschreibung / Falten fuer die Suche */
static uint32_t pdf_fold(uint32_t c) {
    if (c >= 'A' && c <= 'Z') return c + 32;
    if (c >= 0xC0 && c <= 0xDE && c != 0xD7) return c + 32;
    if (c >= 0x391 && c <= 0x3A9) return c + 32;
    if (c >= 0x410 && c <= 0x42F) return c + 32;
    if (c == 0xFB01 || c == 0xFB02) return c;
    if (c == 0xA0 || c == 0x2009 || c == 0x202F) return ' ';
    return c;
}
/* UTF-8 -> Codepunkte */
static int pdf_utf8_cps(const char* s, uint32_t* out, int max) {
    int n = 0;
    while (*s && n < max) {
        uint32_t c = (uint8_t)*s++;
        if (c >= 0xF0) { c = ((c & 7) << 18) | (((uint8_t)s[0] & 63) << 12) | (((uint8_t)s[1] & 63) << 6) | ((uint8_t)s[2] & 63); s += 3; }
        else if (c >= 0xE0) { c = ((c & 15) << 12) | (((uint8_t)s[0] & 63) << 6) | ((uint8_t)s[1] & 63); s += 2; }
        else if (c >= 0xC0) { c = ((c & 31) << 6) | ((uint8_t)s[0] & 63); s += 1; }
        out[n++] = c;
    }
    return n;
}
typedef struct { float x0, y0, x1, y1; } pdf_trect;
/* Suchen: liefert Rechtecke (je Treffer pro Zeile eines), Anzahl Treffer in *treffer */
static int pdf_text_suchen(const pdf_txt* T, const uint32_t* q, int qn, pdf_trect* out, int max, int* treffer) {
    int nr = 0; *treffer = 0;
    if (qn <= 0) return 0;
    for (int i = 0; i < T->n; i++) {
        int a = i, b = 0; int last = -1;
        while (a < T->n && b < qn) {
            uint32_t c = T->z[a].cp, qc = q[b];
            int cws = (c == '\n' || c == ' '), qws = (qc == ' ');
            if (cws && qws) { b++; a++; while (a < T->n && (T->z[a].cp == '\n' || T->z[a].cp == ' ')) a++; while (b < qn && q[b] == ' ') b++; last = a - 1; continue; }
            if (cws && !qws) { a++; continue; }          /* Zeilenwechsel im Text ueberspringen (Silbentrennung etc. nicht beruecksichtigt) */
            if (pdf_fold(c) != qc) break;
            last = a; a++; b++;
        }
        if (b >= qn && last >= i) {
            (*treffer)++;
            /* Rechtecke je Zeile */
            int s0 = i;
            while (s0 <= last) {
                if (T->z[s0].cp == '\n' || (T->z[s0].x0 == T->z[s0].x1 && T->z[s0].y0 == T->z[s0].y1)) { s0++; continue; }
                pdf_trect rc = { T->z[s0].x0, T->z[s0].y0, T->z[s0].x1, T->z[s0].y1 }; int e = s0 + 1;
                while (e <= last && T->z[e].cp != '\n') {
                    const pdf_tz* z = &T->z[e];
                    if (!(z->x0 == z->x1 && z->y0 == z->y1)) {
                        float ymid = (z->y0 + z->y1) / 2;
                        if (ymid < rc.y0 - (rc.y1 - rc.y0) || ymid > rc.y1 + (rc.y1 - rc.y0)) break;
                        if (z->x0 < rc.x0) rc.x0 = z->x0; if (z->x1 > rc.x1) rc.x1 = z->x1; if (z->y0 < rc.y0) rc.y0 = z->y0; if (z->y1 > rc.y1) rc.y1 = z->y1;
                    }
                    e++;
                }
                if (nr < max) out[nr++] = rc;
                s0 = e;
            }
            i = last;
        }
    }
    return nr;
}
#endif
