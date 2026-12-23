/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef PDF_REND_H
#define PDF_REND_H
/*
 * pdf_rend.h — Zustand und Grundoperationen der Seitendarstellung (Grafikzustand, Beschneidung, Fuellen, Umranden).
 */
#include "pdf_obj.h"
#include "pdf_raster.h"
#include "pdf_color.h"
#include "pdf_font.h"

#define PDF_GSMAX 40
#define PDF_PATHOPS 200000
#define PDF_PATHPTS 400000

enum { PW_JPX = 1, PW_JBIG2 = 2, PW_ZEIT = 4, PW_SPEICHER = 8, PW_BILD = 16, PW_SCHRIFT = 32, PW_MUSTER = 64, PW_SHADING = 128, PW_CMAP = 256 };

typedef struct {
    pm_t ctm;
    rclip clip; const rsoft* soft;
    pdf_cs* fcs; pdf_cs* scs; double fc[32], sc[32];
    uint32_t frgb, srgb; pdf_o* fpat; pdf_o* spat; uint8_t fnone, snone;
    double lw; int cap, join; double miter; double dash[16]; int ndash; double dphase;
    double fa, sa; int blend;
    double Tc, Tw, Th, Tl, Trise; int Tmode; pdf_font* font; double fsize;
} pdf_gs;

typedef struct { uint32_t u[2]; int nu; float x, y, w, h; float fs; int ende_zeile; } pdf_tglyph;
typedef void (*pdf_txt_fn)(void* ud, const pdf_tglyph* g);

typedef struct { pdf_o* key; pdf_font* f; } pdf_fcache_e;
typedef struct { pdf_o* key; pdf_fn* f; } pdf_fncache_e;

typedef struct pdf_rend {
    pdf_doc* D; rscratch* S; rcanvas* cv;
    uint8_t* arena; size_t arena_cap, arena_pos;           /* Stapel fuer Masken / Gruppen */
    pdf_cscache csc;
    pdf_fcache_e fonts[256]; int nfonts;
    pdf_fncache_e fns[128]; int nfns;
    pdf_gs g; pdf_gs stk[PDF_GSMAX]; size_t stk_arena[PDF_GSMAX]; int sp;
    pm_t base;                    /* Grundmatrix des aktuellen Inhaltsstroms (fuer Muster) */
    pm_t tm, tlm;
    rpath path; rpath gpath; rpath tclip;
    int clip_pending;
    int unsichtbar;               /* Tiefe verborgener optionaler Inhalt */
    int oc_stack[64]; int oc_n;   /* Markierte-Inhalt-Stapel: 1 = verbirgt */
    int tiefe;                    /* Rekursion (Formulare, Muster, Type 3) */
    int ignoriere_farbe;          /* Type 3 (d1) / unkolorierte Muster */
    int nur_text; pdf_txt_fn txt; void* txt_ud;
    uint32_t warn;
    uint32_t (*zeit)(void); uint32_t t_ende; int abbruch; uint32_t ops;
    pdf_o* ocoff;                 /* Liste der ausgeschalteten Ebenen (OCProperties /D /OFF) */
    double pt_scale;              /* Zielpixel je Benutzereinheit (fuer Genauigkeit) */
    int bild_qualitaet; int ohne_annots;
    uint32_t* pc_px; size_t pc_cap; pdf_o* pc_key; uint32_t pc_rgb; int pc_w, pc_h; double pc_sx, pc_sy; int pc_gueltig, pc_busy;   /* Zwischenspeicher fuer Kachelmuster */
} pdf_rend;

/* ───────── Arena (Stapel) ───────── */
static void* pdf_ar_alloc(pdf_rend* R, size_t n) {
    size_t p = (R->arena_pos + 15) & ~(size_t)15;
    if (n > R->arena_cap || p > R->arena_cap - n) { R->warn |= PW_SPEICHER; return 0; }
    R->arena_pos = p + n; return R->arena + p;
}

/* ───────── Hilfen ───────── */
static pdf_o* pdf_res_hole(pdf_rend* R, pdf_o* res, const char* kat, const char* name) {
    if (!res || res->t != PO_DICT) return 0;
    pdf_o* k = pdf_get(R->D, pdf_dget(R->D, res, kat));
    if (!k || k->t != PO_DICT) return 0;
    return pdf_get(R->D, pdf_dget(R->D, k, name));
}
static pdf_fn* pdf_fn_cached(pdf_rend* R, pdf_o* o) {
    pdf_o* g = pdf_get(R->D, o);
    if (!g) return 0;
    for (int i = 0; i < R->nfns; i++) if (R->fns[i].key == g) return R->fns[i].f;
    pdf_fn* f = pdf_fn_parse(R->D, g, 0);
    if (R->nfns < 128) { R->fns[R->nfns].key = g; R->fns[R->nfns].f = f; R->nfns++; }
    return f;
}
static pdf_font* pdf_font_cached(pdf_rend* R, pdf_o* fd) {
    if (!fd) return 0;
    for (int i = 0; i < R->nfonts; i++) if (R->fonts[i].key == fd) return R->fonts[i].f;
    pdf_font* f = pdf_font_laden(R->D, fd);
    if (R->nfonts < 256) { R->fonts[R->nfonts].key = fd; R->fonts[R->nfonts].f = f; R->nfonts++; }
    return f;
}

static void pdf_gs_anfang(pdf_rend* R) {
    pdf_gs* g = &R->g;
    pdf_zero(g, sizeof *g);
    g->ctm = pm_ident();
    g->fcs = &pdf_cs_gray; g->scs = &pdf_cs_gray;
    g->fc[0] = 0; g->sc[0] = 0; g->frgb = 0; g->srgb = 0;
    g->lw = 1; g->cap = 0; g->join = 0; g->miter = 10; g->fa = 1; g->sa = 1; g->blend = BM_NORMAL;
    g->Th = 1;
}
static void pdf_q(pdf_rend* R) {
    if (R->sp >= PDF_GSMAX) return;
    R->stk[R->sp] = R->g; R->stk_arena[R->sp] = R->arena_pos; R->sp++;
}
static void pdf_Q(pdf_rend* R) {
    if (R->sp <= 0) return;
    R->sp--; R->g = R->stk[R->sp]; R->arena_pos = R->stk_arena[R->sp];
}

/* Farbquelle der aktuellen Fuellung/Linie */
static void pdf_farbe_setzen(pdf_rend* R, int stroke, const double* comps) {
    pdf_gs* g = &R->g;
    pdf_cs* cs = stroke ? g->scs : g->fcs;
    uint32_t v = pdf_cs_rgbwert(cs, comps);
    if (stroke) { g->srgb = v; g->snone = cs && cs->t == CS_SEP && cs->is_none; }
    else { g->frgb = v; g->fnone = cs && cs->t == CS_SEP && cs->is_none; }
}

/* ───────── Beschneidung ───────── */
static void pdf_clip_rect(pdf_rend* R, int x0, int y0, int x1, int y1) {
    rclip* c = &R->g.clip;
    if (x0 > c->x0) c->x0 = x0; if (y0 > c->y0) c->y0 = y0; if (x1 < c->x1) c->x1 = x1; if (y1 < c->y1) c->y1 = y1;
    if (c->x1 < c->x0) c->x1 = c->x0; if (c->y1 < c->y0) c->y1 = c->y0;
}
/* Pfad (Benutzerraum, Matrix m) als Beschneidung anwenden */
static void pdf_clip_pfad(pdf_rend* R, const rpath* p, const pm_t* m, int evenodd) {
    rclip* c = &R->g.clip;
    if (p->nop == 0) { c->x1 = c->x0; c->y1 = c->y0; return; }
    /* Rechteck? */
    if (p->nop >= 4 && p->nop <= 6 && p->op[0] == RP_M && p->npt >= 4 && p->npt <= 5) {
        int ok = 1; for (int i = 1; i < p->nop; i++) if (p->op[i] != RP_L && p->op[i] != RP_Z) ok = 0;
        if (ok && p->npt == 5) { if (p->pt[0] != p->pt[8] || p->pt[1] != p->pt[9]) ok = 0; }
        if (ok) {
            double X[4], Y[4];
            for (int i = 0; i < 4; i++) pm_pt(m, p->pt[2 * i], p->pt[2 * i + 1], &X[i], &Y[i]);
            int axis = (pm_abs(X[0] - X[1]) < 1e-6 && pm_abs(Y[1] - Y[2]) < 1e-6 && pm_abs(X[2] - X[3]) < 1e-6 && pm_abs(Y[3] - Y[0]) < 1e-6) ||
                       (pm_abs(Y[0] - Y[1]) < 1e-6 && pm_abs(X[1] - X[2]) < 1e-6 && pm_abs(Y[2] - Y[3]) < 1e-6 && pm_abs(X[3] - X[0]) < 1e-6);
            if (axis) {
                double mnx = X[0], mxx = X[0], mny = Y[0], mxy = Y[0];
                for (int i = 1; i < 4; i++) { if (X[i] < mnx) mnx = X[i]; if (X[i] > mxx) mxx = X[i]; if (Y[i] < mny) mny = Y[i]; if (Y[i] > mxy) mxy = Y[i]; }
                pdf_clip_rect(R, (int)pm_floor(mnx + 0.5), (int)pm_floor(mny + 0.5), (int)pm_floor(mxx + 0.5), (int)pm_floor(mxy + 0.5));
                return;
            }
        }
    }
    /* Begrenzungsrahmen bestimmen */
    size_t mark = R->S->pos;
    rpoly P; int capp = 300000, capsub = 30000;
    for (;;) { R->S->pos = mark; if (rpoly_init(&P, R->S, capp, capsub, 0)) break; capp /= 2; capsub /= 2; if (capp < 1000) { R->S->pos = mark; return; } }
    rp_flatten(p, m, 0.1, &P);
    float mnx = 1e30f, mxx = -1e30f, mny = 1e30f, mxy = -1e30f;
    for (int i = 0; i < P.n; i++) { float x = P.p[i].x, y = P.p[i].y; if (x < mnx) mnx = x; if (x > mxx) mxx = x; if (y < mny) mny = y; if (y > mxy) mxy = y; }
    if (P.n < 3) { R->S->pos = mark; c->x1 = c->x0; c->y1 = c->y0; return; }
    int bx0 = (int)pm_floor(mnx), by0 = (int)pm_floor(mny), bx1 = (int)pm_ceil(mxx) + 1, by1 = (int)pm_ceil(mxy) + 1;
    if (bx0 < c->x0) bx0 = c->x0; if (by0 < c->y0) by0 = c->y0; if (bx1 > c->x1) bx1 = c->x1; if (by1 > c->y1) by1 = c->y1;
    if (bx1 <= bx0 || by1 <= by0) { R->S->pos = mark; c->x1 = c->x0; c->y1 = c->y0; return; }
    size_t sz = (size_t)(bx1 - bx0) * (size_t)(by1 - by0);
    uint8_t* mk = (uint8_t*)pdf_ar_alloc(R, sz);
    if (!mk) { pdf_clip_rect(R, bx0, by0, bx1, by1); R->S->pos = mark; return; }
    for (size_t i = 0; i < sz; i++) mk[i] = 0;
    rmaskb B; B.m = mk; B.x0 = bx0; B.y0 = by0; B.x1 = bx1; B.y1 = by1; B.alt = 0;
    r_fill_poly(R->S, &P, evenodd, bx0, by0, bx1, by1, r_maskzeile, &B);
    R->S->pos = mark;
    if (c->mask) {   /* mit alter Maske multiplizieren */
        for (int y = by0; y < by1; y++) {
            const uint8_t* om = c->mask + (size_t)(y - c->my0) * (size_t)c->mw - c->mx0;
            uint8_t* nm = mk + (size_t)(y - by0) * (size_t)(bx1 - bx0) - bx0;
            for (int x = bx0; x < bx1; x++) nm[x] = (uint8_t)(nm[x] * om[x] / 255);
        }
    }
    c->x0 = bx0; c->y0 = by0; c->x1 = bx1; c->y1 = by1; c->mask = mk; c->mx0 = bx0; c->my0 = by0; c->mw = bx1 - bx0;
}

/* ───────── Zeichnen ───────── */
static void pdf_paint_init(pdf_rend* R, rpaint* P, uint32_t rgb, double alpha) {
    P->cv = R->cv; P->clip = &R->g.clip; P->soft = R->g.soft; P->farbe = rgb; P->fn = 0; P->fud = 0;
    int a = (int)(alpha * 255 + 0.5); P->alpha = a < 0 ? 0 : a > 255 ? 255 : a; P->mode = R->g.blend;
}
static int pdf_leer_clip(pdf_rend* R) { return R->g.clip.x1 <= R->g.clip.x0 || R->g.clip.y1 <= R->g.clip.y0; }

/* Pfad p (Benutzerraum) mit Matrix m fuellen; Quelle: einfarbig oder Funktion */
static void pdf_fill_quelle(pdf_rend* R, const rpath* p, const pm_t* m, int evenodd, rpaint* P) {
    if (pdf_leer_clip(R)) return;
    r_fill_path(R->S, p, m, evenodd, R->g.clip.x0, R->g.clip.y0, R->g.clip.x1, R->g.clip.y1, r_malen, P);
}
static void pdf_stroke_quelle(pdf_rend* R, const rpath* p, const pm_t* m, rpaint* P) {
    if (pdf_leer_clip(R)) return;
    rstroke st; pdf_gs* g = &R->g;
    st.breite = g->lw; st.cap = g->cap; st.join = g->join; st.miter = g->miter; st.dash = g->dash; st.ndash = g->ndash; st.phase = g->dphase;
    st.min_dev = g->lw <= 0 ? 1.0 : 0.6;
    r_stroke_path(R->S, p, m, &st, g->clip.x0, g->clip.y0, g->clip.x1, g->clip.y1, r_malen, P);
}
/* Pfad Benutzerraum -> Zielraum-Kopie mit Matrix (fuer Glyphenumrisse etc.) */
static void pdf_rp_transform(const rpath* src, const pm_t* m, rpath* dst) {
    dst->nop = 0; dst->npt = 0; dst->hat_punkt = 0; dst->voll = 0;
    int pi = 0;
    for (int i = 0; i < src->nop; i++) {
        double x, y, x2, y2, x3, y3;
        switch (src->op[i]) {
        case RP_M: pm_pt(m, src->pt[2 * pi], src->pt[2 * pi + 1], &x, &y); pi++; rp_move(dst, x, y); break;
        case RP_L: pm_pt(m, src->pt[2 * pi], src->pt[2 * pi + 1], &x, &y); pi++; rp_line(dst, x, y); break;
        case RP_C: pm_pt(m, src->pt[2 * pi], src->pt[2 * pi + 1], &x, &y); pm_pt(m, src->pt[2 * pi + 2], src->pt[2 * pi + 3], &x2, &y2); pm_pt(m, src->pt[2 * pi + 4], src->pt[2 * pi + 5], &x3, &y3); pi += 3; rp_curve(dst, x, y, x2, y2, x3, y3); break;
        case RP_Z: rp_close(dst); break;
        }
    }
}

#endif
