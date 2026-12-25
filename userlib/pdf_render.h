/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef PDF_RENDER_H
#define PDF_RENDER_H
/*
 * pdf_render.h — Inhaltsstrom-Interpreter: Pfade, Text, Farben, Formulare, Bilder, Verlaeufe, Muster, Transparenz.
 */
#include "pdf_rend.h"

static void pdf_run(pdf_rend* R, const uint8_t* d, size_t n, pdf_o* res);
static void pdf_bild_zeichnen(pdf_rend* R, pdf_o* st, pdf_o* res, int inline_bild);
static void pdf_sh_zeichnen(pdf_rend* R, pdf_o* sh, pdf_o* res);
static int pdf_fill_muster(pdf_rend* R, int stroke, const rpath* p, const pm_t* m, int evenodd, pdf_o* res);
static int pdf_gruppe_noetig(pdf_rend* R, pdf_o* form);
static void pdf_annots_zeichnen(pdf_rend* R, const pdf_seite* s, const pm_t* pagem);

#include "pdf_image.h"
#include "pdf_shade.h"

/* ───────── optionale Inhalte (Ebenen) ───────── */
static int pdf_oc_verborgen(pdf_rend* R, pdf_o* oc) {
    pdf_doc* D = R->D;
    oc = pdf_get(D, oc);
    if (!oc || oc->t != PO_DICT) return 0;
    const char* t = pdf_dict_name(D, oc, "Type");
    if (pdf_seq(t, "OCMD")) {
        pdf_o* g = pdf_dget(D, oc, "OCGs");
        pdf_o* gv = pdf_get(D, g);
        if (!gv) return 0;
        const char* pol = pdf_dict_name(D, oc, "P"); if (!pol[0]) pol = "AnyOn";
        int an = 0, sichtbar_n = 0, n = 0;
        if (gv->t == PO_ARR) { for (uint32_t i = 0; i < gv->n; i++) { pdf_o* e = pdf_aget(D, gv, i); int h = pdf_oc_verborgen(R, e); n++; if (h) an++; else sichtbar_n++; } }
        else { int h = pdf_oc_verborgen(R, g); n = 1; if (h) an = 1; else sichtbar_n = 1; }
        if (n == 0) return 0;
        if (pdf_seq(pol, "AllOn")) return an > 0;
        if (pdf_seq(pol, "AnyOff")) return an == 0;
        if (pdf_seq(pol, "AllOff")) return sichtbar_n > 0;
        return sichtbar_n == 0;   /* AnyOn */
    }
    if (R->ocoff && R->ocoff->t == PO_ARR) {
        for (uint32_t i = 0; i < R->ocoff->n; i++) { pdf_o* e = pdf_get(D, pdf_aget(D, R->ocoff, i)); if (e == oc) return 1; }
    }
    return 0;
}

/* ───────── Farbe setzen ───────── */
static void pdf_cs_waehlen(pdf_rend* R, int stroke, pdf_o* nameobj, pdf_o* res) {
    pdf_cs* cs = pdf_cs_laden(R->D, &R->csc, nameobj, res, 0);
    if (!cs) cs = &pdf_cs_gray;
    pdf_gs* g = &R->g;
    double init[32]; for (int i = 0; i < 32; i++) init[i] = 0; pdf_cs_anfang(cs, init);
    if (stroke) { g->scs = cs; for (int i = 0; i < 32; i++) g->sc[i] = init[i]; g->spat = 0; }
    else { g->fcs = cs; for (int i = 0; i < 32; i++) g->fc[i] = init[i]; g->fpat = 0; }
    if (cs->t != CS_PATTERN) pdf_farbe_setzen(R, stroke, init);
}
static void pdf_farbe_direkt(pdf_rend* R, int stroke, pdf_cs* cs, const double* v, int n) {
    if (R->ignoriere_farbe) return;
    pdf_gs* g = &R->g;
    double comps[32]; for (int i = 0; i < 32; i++) comps[i] = i < n ? v[i] : 0;
    if (stroke) { g->scs = cs; for (int i = 0; i < 32; i++) g->sc[i] = comps[i]; g->spat = 0; }
    else { g->fcs = cs; for (int i = 0; i < 32; i++) g->fc[i] = comps[i]; g->fpat = 0; }
    pdf_farbe_setzen(R, stroke, comps);
}

/* ───────── Fuellen / Umranden des aktuellen Pfads ───────── */
static void pdf_pfad_fuellen(pdf_rend* R, int evenodd, pdf_o* res) {
    pdf_gs* g = &R->g;
    if (R->nur_text || R->unsichtbar) return;
    if (g->fcs && g->fcs->t == CS_PATTERN) { if (g->fpat) pdf_fill_muster(R, 0, &R->path, &g->ctm, evenodd, res); return; }
    if (g->fnone) return;
    rpaint P; pdf_paint_init(R, &P, g->frgb, g->fa);
    pdf_fill_quelle(R, &R->path, &g->ctm, evenodd, &P);
}
static void pdf_pfad_umranden(pdf_rend* R, pdf_o* res) {
    pdf_gs* g = &R->g;
    if (R->nur_text || R->unsichtbar) return;
    if (g->scs && g->scs->t == CS_PATTERN) {
        if (g->spat) pdf_fill_muster(R, 1, &R->path, &g->ctm, 0, res);
        return;
    }
    if (g->snone) return;
    rpaint P; pdf_paint_init(R, &P, g->srgb, g->sa);
    pdf_stroke_quelle(R, &R->path, &g->ctm, &P);
}
static void pdf_pfad_ende(pdf_rend* R) {
    if (R->clip_pending) { pdf_clip_pfad(R, &R->path, &R->g.ctm, R->clip_pending == 2); R->clip_pending = 0; }
    rp_clear(&R->path);
}

/* ───────── Transparenzgruppen ───────── */
typedef struct { const uint32_t* px; int x0, y0, w, h; } pdf_grpsrc;
static uint32_t pdf_grp_fn(void* ud, int x, int y) {
    const pdf_grpsrc* G = (const pdf_grpsrc*)ud;
    int lx = x - G->x0, ly = y - G->y0;
    if (lx < 0 || ly < 0 || lx >= G->w || ly >= G->h) return 0;
    return G->px[(size_t)ly * (size_t)G->w + (size_t)lx];
}

/* ───────── Weiche Masken (ExtGState /SMask) ───────── */
static void pdf_run_form(pdf_rend* R, pdf_o* form, pdf_o* res);
static void pdf_smask_aufbauen(pdf_rend* R, pdf_o* sm, pdf_o* res) {
    pdf_doc* D = R->D; pdf_gs* g = &R->g;
    sm = pdf_get(D, sm);
    if (!sm || sm->t != PO_DICT) { g->soft = 0; return; }       /* /None */
    pdf_o* G = pdf_get(D, pdf_dget(D, sm, "G"));
    if (!G || G->t != PO_STREAM) { g->soft = 0; return; }
    int lum = pdf_seq(pdf_dict_name(D, sm, "S"), "Luminosity");
    rclip* c = &g->clip;
    int x0 = c->x0, y0 = c->y0, x1 = c->x1, y1 = c->y1;
    if (x0 < R->cv->ox) x0 = R->cv->ox; if (y0 < R->cv->oy) y0 = R->cv->oy;
    if (x1 > R->cv->ox + R->cv->w) x1 = R->cv->ox + R->cv->w; if (y1 > R->cv->oy + R->cv->h) y1 = R->cv->oy + R->cv->h;
    if (x1 <= x0 || y1 <= y0 || R->tiefe > 6) { g->soft = 0; return; }
    int w = x1 - x0, h = y1 - y0;
    size_t amark = R->arena_pos;
    rsoft* S = (rsoft*)pdf_ar_alloc(R, sizeof(rsoft));
    uint8_t* mk = (uint8_t*)pdf_ar_alloc(R, (size_t)w * (size_t)h);
    if (!S || !mk) { R->arena_pos = amark; g->soft = 0; return; }
    size_t pos2 = R->arena_pos;
    uint32_t* gp = (uint32_t*)pdf_ar_alloc(R, (size_t)w * (size_t)h * 4);
    if (!gp) { R->arena_pos = amark; g->soft = 0; return; }
    /* Hintergrund */
    uint32_t bc = 0xFF000000u;
    if (lum) {
        pdf_o* bco = pdf_get(D, pdf_dget(D, sm, "BC"));
        pdf_o* grp = pdf_get(D, pdf_dget(D, G, "Group"));
        pdf_cs* cs = 0;
        if (grp && grp->t == PO_DICT) { pdf_o* cso = pdf_dget(D, grp, "CS"); if (cso) cs = pdf_cs_laden(D, &R->csc, cso, res, 0); }
        if (bco && bco->t == PO_ARR && bco->n > 0) {
            double comp[32]; int n = pdf_arr_lies(D, bco, comp, 32);
            if (!cs) cs = n == 1 ? &pdf_cs_gray : n == 4 ? &pdf_cs_cmyk : &pdf_cs_rgb;
            bc = 0xFF000000u | pdf_cs_rgbwert(cs, comp);
        }
    }
    for (size_t i = 0; i < (size_t)w * (size_t)h; i++) gp[i] = lum ? bc : 0;
    rcanvas gc; gc.px = gp; gc.w = w; gc.h = h; gc.ox = x0; gc.oy = y0;
    rcanvas* oldcv = R->cv;
    pdf_gs saved = g[0];
    pdf_gs* gg = &R->g;
    R->cv = &gc;
    gg->soft = 0; gg->fa = gg->sa = 1; gg->blend = BM_NORMAL;
    gg->clip.mask = 0; gg->clip.x0 = x0; gg->clip.y0 = y0; gg->clip.x1 = x1; gg->clip.y1 = y1;
    R->tiefe++;
    pdf_run_form(R, G, res);
    R->tiefe--;
    R->cv = oldcv; *gg = saved;
    /* Umrechnung */
    pdf_fn* tr = 0; { pdf_o* t = pdf_get(D, pdf_dget(D, sm, "TR")); if (t && !(t->t == PO_NAME)) tr = pdf_fn_cached(R, t); }
    uint8_t lut[256];
    for (int i = 0; i < 256; i++) { double in = i / 255.0, out = in; if (tr) { double o[8]; pdf_fn_eval(tr, &in, o); out = o[0]; } lut[i] = (uint8_t)pdf_cl255(out); }
    for (size_t i = 0; i < (size_t)w * (size_t)h; i++) {
        uint32_t p = gp[i]; int v;
        if (lum) { int a = (int)(p >> 24); int r = (int)((p >> 16) & 255), gr = (int)((p >> 8) & 255), b = (int)(p & 255);
            if (a < 255) { int br = (int)((bc >> 16) & 255), bg = (int)((bc >> 8) & 255), bb = (int)(bc & 255); r = (r * a + br * (255 - a)) / 255; gr = (gr * a + bg * (255 - a)) / 255; b = (b * a + bb * (255 - a)) / 255; }
            v = (r * 77 + gr * 151 + b * 28) >> 8; }
        else v = (int)(p >> 24);
        mk[i] = lut[v];
    }
    R->arena_pos = pos2;
    int bl = (int)((bc >> 16) & 255) * 77 + (int)((bc >> 8) & 255) * 151 + (int)(bc & 255) * 28;
    S->m = mk; S->x0 = x0; S->y0 = y0; S->w = w; S->h = h; S->aussen = lum ? lut[bl >> 8] : lut[0];
    g->soft = S;
}

/* ───────── ExtGState ───────── */
static void pdf_extgstate(pdf_rend* R, pdf_o* gsd, pdf_o* res) {
    pdf_doc* D = R->D; pdf_gs* g = &R->g;
    if (!gsd || gsd->t != PO_DICT) return;
    for (uint32_t i = 0; i < gsd->n; i++) {
        const char* k = gsd->keys[i]; pdf_o* v = pdf_get(D, gsd->u.a[i]);
        if (!v) continue;
        if (pdf_seq(k, "LW")) g->lw = pdf_zahl(v, g->lw);
        else if (pdf_seq(k, "LC")) g->cap = (int)pdf_int(v, 0);
        else if (pdf_seq(k, "LJ")) g->join = (int)pdf_int(v, 0);
        else if (pdf_seq(k, "ML")) g->miter = pdf_zahl(v, 10);
        else if (pdf_seq(k, "D") && v->t == PO_ARR && v->n >= 2) {
            pdf_o* da = pdf_get(D, pdf_aget(D, v, 0));
            if (da && da->t == PO_ARR) { g->ndash = pdf_arr_lies(D, da, g->dash, 16); g->dphase = pdf_arr_num(D, v, 1, 0); }
        }
        else if (pdf_seq(k, "CA")) g->sa = pdf_fn_clamp(pdf_zahl(v, 1), 0, 1);
        else if (pdf_seq(k, "ca")) g->fa = pdf_fn_clamp(pdf_zahl(v, 1), 0, 1);
        else if (pdf_seq(k, "BM")) {
            const char* bm = "Normal";
            if (v->t == PO_NAME) bm = (const char*)v->u.s; else if (v->t == PO_ARR) { pdf_o* e = pdf_get(D, pdf_aget(D, v, 0)); if (e && e->t == PO_NAME) bm = (const char*)e->u.s; }
            g->blend = pdf_seq(bm, "Multiply") ? BM_MULTIPLY : pdf_seq(bm, "Screen") ? BM_SCREEN : pdf_seq(bm, "Overlay") ? BM_OVERLAY : pdf_seq(bm, "Darken") ? BM_DARKEN :
                       pdf_seq(bm, "Lighten") ? BM_LIGHTEN : pdf_seq(bm, "ColorDodge") ? BM_COLORDODGE : pdf_seq(bm, "ColorBurn") ? BM_COLORBURN : pdf_seq(bm, "HardLight") ? BM_HARDLIGHT :
                       pdf_seq(bm, "SoftLight") ? BM_SOFTLIGHT : pdf_seq(bm, "Difference") ? BM_DIFFERENCE : pdf_seq(bm, "Exclusion") ? BM_EXCLUSION : BM_NORMAL;
        }
        else if (pdf_seq(k, "Font") && v->t == PO_ARR && v->n >= 2) {
            pdf_o* fo = pdf_get(D, pdf_aget(D, v, 0));
            if (fo) g->font = pdf_font_cached(R, fo);
            g->fsize = pdf_arr_num(D, v, 1, g->fsize);
        }
        else if (pdf_seq(k, "SMask")) {
            if (v->t == PO_NAME) g->soft = 0;
            else if (v->t == PO_DICT && !R->nur_text) pdf_smask_aufbauen(R, v, res);
        }
    }
}

/* ───────── Text ───────── */
static void pdf_text_glyph_zeichnen(pdf_rend* R, pdf_font* F, pdf_gz* z, pm_t tr, pdf_o* res) {
    pdf_gs* g = &R->g;
    if (F->typ == PF_TYPE3) {
        if (R->tiefe > 5 || z->code > 255) return;
        pdf_o* proc = F->t3_proc[z->code];
        if (!proc || proc->t != PO_STREAM) return;
        pdf_gs saved = R->g; size_t am = R->arena_pos;
        pm_t m = pm_mul(pm_mul(F->t3_mat, tr), saved.ctm);
        R->g.ctm = m;
        uint8_t* mk = pdf_temp_marke(&R->D->mem);
        size_t l; const uint8_t* d = pdf_stream_decode(R->D, proc, &l, 0, 0);
        if (d) {
            rpath sp = R->path; int sc = R->clip_pending; pm_t stm = R->tm, stlm = R->tlm;
            uint8_t* opbuf = R->path.op; double* ptbuf = R->path.pt;   /* eigenen Pfadpuffer hinten nutzen */
            (void)opbuf; (void)ptbuf;
            rp_clear(&R->path);
            R->tiefe++;
            pm_t sbase = R->base; R->base = m;
            int ign = R->ignoriere_farbe;
            R->g.Tmode = 0;
            pdf_run(R, d, l, F->t3_res ? F->t3_res : res);
            R->ignoriere_farbe = ign; R->base = sbase;
            R->tiefe--;
            R->path = sp; R->clip_pending = sc; R->tm = stm; R->tlm = stlm;
        }
        pdf_temp_zurueck(&R->D->mem, mk);
        R->g = saved; R->arena_pos = am;
        return;
    }
    if (z->gid < 0) { R->warn |= (F->prog == PP_NONE ? PW_SCHRIFT : 0); return; }
    rp_clear(&R->gpath);
    pm_t fm;
    if (!pdf_font_umriss(F, z->gid, &R->gpath, &fm)) return;
    if (F->typ == PF_SIMPLE && z->code < 256 && F->compress[z->code] != 1.0f) fm = pm_mul(fm, pm_make(F->compress[z->code], 0, 0, 1, 0, 0));
    pm_t gu = pm_mul(fm, tr);                     /* Glyphraum -> Benutzerraum */
    int mode = g->Tmode;
    if (mode == 3) return;
    if (mode == 0 || mode == 2 || mode == 4 || mode == 6) {
        if (g->fcs && g->fcs->t == CS_PATTERN) { if (g->fpat) { pm_t mm = pm_mul(gu, g->ctm); pdf_fill_muster(R, 0, &R->gpath, &mm, 0, res); } }
        else if (!g->fnone) {
            rpaint P; pdf_paint_init(R, &P, g->frgb, g->fa);
            pm_t mm = pm_mul(gu, g->ctm);
            pdf_fill_quelle(R, &R->gpath, &mm, 0, &P);
        }
    }
    if (mode == 1 || mode == 2 || mode == 5 || mode == 6) {
        static rpath tp; static uint8_t tpop[6000]; static double tppt[12000];
        rp_init(&tp, tpop, 6000, tppt, 12000);
        pdf_rp_transform(&R->gpath, &gu, &tp);
        if (g->scs && g->scs->t == CS_PATTERN) { if (g->spat) pdf_fill_muster(R, 1, &tp, &g->ctm, 0, res); }
        else if (!g->snone) { rpaint P; pdf_paint_init(R, &P, g->srgb, g->sa); pdf_stroke_quelle(R, &tp, &g->ctm, &P); }
    }
    if (mode >= 4) {
        pm_t mm = pm_mul(gu, g->ctm);
        /* an die Textbeschneidung anhaengen (Zielraum): Punkte direkt umrechnen, ohne Zwischenpuffer (Speicherfenster!) */
        const rpath* q = &R->gpath;
        int pi = 0;
        for (int i = 0; i < q->nop; i++) {
            double x, y, x2, y2, x3, y3;
            switch (q->op[i]) {
            case RP_M: pm_pt(&mm, q->pt[2 * pi], q->pt[2 * pi + 1], &x, &y); pi++; rp_move(&R->tclip, x, y); break;
            case RP_L: pm_pt(&mm, q->pt[2 * pi], q->pt[2 * pi + 1], &x, &y); pi++; rp_line(&R->tclip, x, y); break;
            case RP_C: pm_pt(&mm, q->pt[2 * pi], q->pt[2 * pi + 1], &x, &y); pm_pt(&mm, q->pt[2 * pi + 2], q->pt[2 * pi + 3], &x2, &y2);
                       pm_pt(&mm, q->pt[2 * pi + 4], q->pt[2 * pi + 5], &x3, &y3); pi += 3; rp_curve(&R->tclip, x, y, x2, y2, x3, y3); break;
            case RP_Z: rp_close(&R->tclip); break;
            }
        }
    }
}

static void pdf_text_zeigen(pdf_rend* R, const uint8_t* s, int n, pdf_o* res) {
    pdf_gs* g = &R->g; pdf_font* F = g->font;
    if (!F || n <= 0) return;
    int pos = 0; pdf_gz z;
    while (pdf_font_naechstes(F, s, n, &pos, &z)) {
        double fs = g->fsize;
        double w_em = (F->typ == PF_TYPE3) ? z.w * F->t3_mat.a : z.w / 1000.0;
        pm_t pre = pm_make(fs * g->Th, 0, 0, fs, 0, g->Trise);
        if (F->wmode && F->typ == PF_CID) pre.e -= z.vx / 1000.0 * fs * g->Th, pre.f -= z.vy / 1000.0 * fs;
        pm_t tr = pm_mul(pre, R->tm);
        if (R->nur_text) {
            if (R->txt) {
                pdf_tglyph tg; uint16_t u16[8]; int k = pdf_font_unicode(F, z.code, z.nbytes, u16, 8);
                tg.nu = 0;
                for (int i = 0; i < k && tg.nu < 2; i++) {
                    uint32_t u = u16[i];
                    if (u >= 0xD800 && u < 0xDC00 && i + 1 < k) { u = 0x10000 + ((u - 0xD800) << 10) + (u16[i + 1] - 0xDC00); i++; }
                    tg.u[tg.nu++] = u;
                }
                double ox, oy; pm_pt(&g->ctm, tr.e, tr.f, &ox, &oy);
                /* Breite und Hoehe im Zielraum */
                pm_t full = pm_mul(tr, g->ctm);
                double ex, ey; pm_pt(&full, w_em, 0, &ex, &ey);
                double hx, hy; pm_pt(&full, 0, 0.75, &hx, &hy);
                tg.x = (float)ox; tg.y = (float)oy; tg.w = (float)(ex - ox); tg.h = (float)(oy - hy); tg.fs = (float)(fs * pm_sqrt(pm_abs(pm_det(&full))) / (fs != 0 ? pm_abs(fs) : 1));
                tg.ende_zeile = 0;
                if (tg.nu > 0) R->txt(R->txt_ud, &tg);
            }
        } else if (!R->unsichtbar) pdf_text_glyph_zeichnen(R, F, &z, tr, res);
        if (F->wmode && F->typ == PF_CID) {
            double ty = z.w1 / 1000.0 * fs + g->Tc + (z.istspace ? g->Tw : 0);
            R->tm = pm_mul(pm_make(1, 0, 0, 1, 0, ty), R->tm);
        } else {
            double tx = (w_em * fs + g->Tc + (z.istspace ? g->Tw : 0)) * g->Th;
            R->tm = pm_mul(pm_make(1, 0, 0, 1, tx, 0), R->tm);
        }
        if (R->abbruch) return;
    }
}
static void pdf_text_array(pdf_rend* R, pdf_o* a, pdf_o* res) {
    pdf_gs* g = &R->g;
    for (uint32_t i = 0; i < a->n; i++) {
        pdf_o* e = a->u.a[i];
        if (!e) continue;
        if (e->t == PO_STR) pdf_text_zeigen(R, e->u.s, (int)e->n, res);
        else if (e->t == PO_INT || e->t == PO_REAL) {
            double adj = pdf_zahl(e, 0);
            if (g->font && g->font->wmode && g->font->typ == PF_CID) R->tm = pm_mul(pm_make(1, 0, 0, 1, 0, -adj / 1000.0 * g->fsize), R->tm);
            else {
                double tx = -adj / 1000.0 * g->fsize * g->Th;
                R->tm = pm_mul(pm_make(1, 0, 0, 1, tx, 0), R->tm);
                if (R->nur_text && R->txt && (adj < -150)) { pdf_tglyph tg; tg.nu = 1; tg.u[0] = ' '; double ox, oy; pm_pt(&g->ctm, R->tm.e, R->tm.f, &ox, &oy); tg.x = (float)ox; tg.y = (float)oy; tg.w = 0; tg.h = 0; tg.fs = 0; tg.ende_zeile = 2; R->txt(R->txt_ud, &tg); }
            }
        }
    }
}

/* ───────── Formulare ───────── */
static void pdf_run_form(pdf_rend* R, pdf_o* form, pdf_o* res) {
    pdf_doc* D = R->D;
    if (!form || form->t != PO_STREAM || R->tiefe > 12) return;
    pdf_o* fres = pdf_get(D, pdf_dget(D, form, "Resources"));
    if (!fres || fres->t != PO_DICT) fres = res;
    pdf_gs saved = R->g; size_t am = R->arena_pos;
    pm_t mat = pm_ident();
    pdf_o* m = pdf_get(D, pdf_dget(D, form, "Matrix"));
    if (m && m->t == PO_ARR && m->n >= 6) { double v[6]; for (int i = 0; i < 6; i++) v[i] = pdf_arr_num(D, m, (uint32_t)i, 0); mat = pm_make(v[0], v[1], v[2], v[3], v[4], v[5]); }
    R->g.ctm = pm_mul(mat, R->g.ctm);
    pdf_o* bb = pdf_get(D, pdf_dget(D, form, "BBox"));
    rpath sp = R->path; int sc = R->clip_pending; pm_t stm = R->tm, stlm = R->tlm; pm_t sbase = R->base;
    int sps = R->sp;
    rp_clear(&R->path);
    if (bb && bb->t == PO_ARR && bb->n >= 4) {
        double v[4]; for (int i = 0; i < 4; i++) v[i] = pdf_arr_num(D, bb, (uint32_t)i, 0);
        rp_rect(&R->path, v[0], v[1], v[2] - v[0], v[3] - v[1]);
        pdf_clip_pfad(R, &R->path, &R->g.ctm, 0);
        rp_clear(&R->path);
    }
    R->base = R->g.ctm;
    uint8_t* mk = pdf_temp_marke(&D->mem);
    size_t l; const uint8_t* d = pdf_stream_decode(D, form, &l, 0, 0);
    if (d) { R->tiefe++; pdf_run(R, d, l, fres); R->tiefe--; }
    pdf_temp_zurueck(&D->mem, mk);
    R->path = sp; R->clip_pending = sc; R->tm = stm; R->tlm = stlm; R->base = sbase;
    R->sp = sps;
    R->g = saved; R->arena_pos = am;
}
static int pdf_gruppe_noetig(pdf_rend* R, pdf_o* form) {
    pdf_doc* D = R->D;
    pdf_o* grp = pdf_get(D, pdf_dget(D, form, "Group"));
    if (!grp || grp->t != PO_DICT) return 0;
    if (!pdf_seq(pdf_dict_name(D, grp, "S"), "Transparency")) return 0;
    return R->g.fa < 0.999 || R->g.soft != 0 || R->g.blend != BM_NORMAL;
}
static void pdf_do_form(pdf_rend* R, pdf_o* form, pdf_o* res) {
    pdf_doc* D = R->D;
    if (pdf_gruppe_noetig(R, form) && !R->nur_text) {
        rclip* c = &R->g.clip;
        int x0 = c->x0, y0 = c->y0, x1 = c->x1, y1 = c->y1;
        if (x0 < R->cv->ox) x0 = R->cv->ox; if (y0 < R->cv->oy) y0 = R->cv->oy;
        if (x1 > R->cv->ox + R->cv->w) x1 = R->cv->ox + R->cv->w; if (y1 > R->cv->oy + R->cv->h) y1 = R->cv->oy + R->cv->h;
        if (x1 <= x0 || y1 <= y0) return;
        int w = x1 - x0, h = y1 - y0;
        size_t am = R->arena_pos;
        uint32_t* gp = (uint32_t*)pdf_ar_alloc(R, (size_t)w * (size_t)h * 4);
        if (gp) {
            for (size_t i = 0; i < (size_t)w * (size_t)h; i++) gp[i] = 0;
            rcanvas gc; gc.px = gp; gc.w = w; gc.h = h; gc.ox = x0; gc.oy = y0;
            rcanvas* old = R->cv; pdf_gs saved = R->g;
            R->cv = &gc;
            R->g.fa = R->g.sa = 1; R->g.blend = BM_NORMAL; R->g.soft = 0;
            R->g.clip.mask = 0; R->g.clip.x0 = x0; R->g.clip.y0 = y0; R->g.clip.x1 = x1; R->g.clip.y1 = y1;
            pdf_run_form(R, form, res);
            R->cv = old; R->g = saved;
            /* einblenden */
            pdf_grpsrc gs; gs.px = gp; gs.x0 = x0; gs.y0 = y0; gs.w = w; gs.h = h;
            rpath rp; uint8_t rop[8]; double rpt[16]; rp_init(&rp, rop, 8, rpt, 8);
            rp_rect(&rp, x0, y0, w, h);
            rpaint P; pdf_paint_init(R, &P, 0, R->g.fa); P.fn = pdf_grp_fn; P.fud = &gs;
            pm_t id = pm_ident();
            pdf_fill_quelle(R, &rp, &id, 0, &P);
            R->arena_pos = am;
            return;
        }
        R->arena_pos = am;
    }
    pdf_run_form(R, form, res);
}

/* ───────── Inline-Bilder ───────── */
static const char* pdf_ib_key(const char* k) {
    static const char* const T[][2] = { {"BPC","BitsPerComponent"}, {"CS","ColorSpace"}, {"D","Decode"}, {"DP","DecodeParms"}, {"F","Filter"}, {"H","Height"}, {"IM","ImageMask"}, {"I","Interpolate"}, {"W","Width"}, {"L","Length"} };
    for (int i = 0; i < 10; i++) if (pdf_seq(k, T[i][0])) return T[i][1];
    return k;
}
static const char* pdf_ib_wert(const char* v) {
    static const char* const T[][2] = { {"AHx","ASCIIHexDecode"}, {"A85","ASCII85Decode"}, {"LZW","LZWDecode"}, {"Fl","FlateDecode"}, {"RL","RunLengthDecode"}, {"CCF","CCITTFaxDecode"}, {"DCT","DCTDecode"},
        {"G","DeviceGray"}, {"RGB","DeviceRGB"}, {"CMYK","DeviceCMYK"}, {"I","Indexed"} };
    for (int i = 0; i < 11; i++) if (pdf_seq(v, T[i][0])) return T[i][1];
    return v;
}
static void pdf_ib_normalisieren(pdf_rend* R, pdf_o* o, int tief) {
    if (!o || tief > 4) return;
    if (o->t == PO_NAME) { const char* n = pdf_ib_wert((const char*)o->u.s); if (n != (const char*)o->u.s) { o->u.s = (const uint8_t*)n; o->n = (uint32_t)pdf_slen(n); } return; }
    if (o->t == PO_ARR) { for (uint32_t i = 0; i < o->n; i++) pdf_ib_normalisieren(R, o->u.a[i], tief + 1); }
    if (o->t == PO_DICT) for (uint32_t i = 0; i < o->n; i++) { o->keys[i] = pdf_ib_key(o->keys[i]); pdf_ib_normalisieren(R, o->u.a[i], tief + 1); }
}

/* ───────── Hauptschleife ───────── */
typedef struct { uint8_t t; double d; const char* s; pdf_o* o; } pdf_opd;
#define PDF_OPD_MAX 40

static int pdf_zahl_lies(const uint8_t* d, size_t n, size_t* pp, double* out) {
    size_t i = *pp; int neg = 0, got = 0; double v = 0;
    if (i < n && (d[i] == '+' || d[i] == '-')) { neg = d[i] == '-'; i++; while (i < n && (d[i] == '-' || d[i] == '+')) i++; }
    while (i < n && d[i] >= '0' && d[i] <= '9') { v = v * 10 + (d[i] - '0'); i++; got = 1; }
    if (i < n && d[i] == '.') { i++; double sc = 0.1; while (i < n && d[i] >= '0' && d[i] <= '9') { v += (d[i] - '0') * sc; sc *= 0.1; i++; got = 1; } while (i < n && d[i] == '-') i++; }
    if (!got) return 0;
    /* Reste wie "1.2.3": ignorieren */
    while (i < n && (d[i] == '.' || (d[i] >= '0' && d[i] <= '9'))) i++;
    *pp = i; *out = neg ? -v : v; return 1;
}
#define PK2(a, b) ((uint32_t)(a) | ((uint32_t)(b) << 8))
#define PK3(a, b, c) ((uint32_t)(a) | ((uint32_t)(b) << 8) | ((uint32_t)(c) << 16))

static void pdf_op_bild_inline(pdf_rend* R, const uint8_t* d, size_t n, size_t* pp, pdf_o* res) {
    pdf_doc* D = R->D; size_t pos = *pp;
    /* Woerterbuch bis ID */
    pdf_o* dict = (pdf_o*)pdf_temp_alloc(&D->mem, sizeof(pdf_o)); if (!dict) return;
    pdf_zero(dict, sizeof *dict); dict->t = PO_DICT;
    enum { MAXK = 24 }; const char** keys = (const char**)pdf_temp_alloc(&D->mem, sizeof(char*) * MAXK); pdf_o** vals = (pdf_o**)pdf_temp_alloc(&D->mem, sizeof(pdf_o*) * MAXK);
    if (!keys || !vals) return;
    int nk = 0;
    for (;;) {
        while (pos < n && pdf_ws(d[pos])) pos++;
        if (pos + 1 < n && d[pos] == 'I' && d[pos + 1] == 'D' && (pos + 2 >= n || pdf_ws(d[pos + 2]))) { pos += 2; break; }
        if (pos >= n) { *pp = n; return; }
        if (d[pos] != '/') { pos++; continue; }
        pdf_o* k = pdf_parse_roh(D, d, n, &pos, 0, 0);
        if (!k || k->t != PO_NAME) continue;
        while (pos < n && pdf_ws(d[pos])) pos++;
        pdf_o* v = pdf_parse_roh(D, d, n, &pos, 0, 0);
        if (!v) continue;
        if (nk < MAXK) { keys[nk] = pdf_ib_key((const char*)k->u.s); vals[nk] = v; nk++; }
    }
    if (pos < n && pdf_ws(d[pos])) { if (d[pos] == 13 && pos + 1 < n && d[pos + 1] == 10) pos += 2; else pos++; }
    dict->n = (uint32_t)nk; dict->keys = keys; dict->u.a = vals;
    pdf_ib_normalisieren(R, dict, 0);
    /* Datenlaenge */
    int w = (int)pdf_int(pdf_dget(D, dict, "Width"), 0), h = (int)pdf_int(pdf_dget(D, dict, "Height"), 0);
    pdf_o* filt = pdf_dget(D, dict, "Filter");
    size_t len = 0; int found = 0;
    if (!filt) {
        int bpc = (int)pdf_int(pdf_dget(D, dict, "BitsPerComponent"), 8); pdf_o* im = pdf_dget(D, dict, "ImageMask");
        int ismask = im && im->t == PO_BOOL && im->u.i; int nc = 1;
        if (ismask) bpc = 1;
        else { pdf_o* cso = pdf_dget(D, dict, "ColorSpace"); pdf_cs* cs = cso ? pdf_cs_laden(D, &R->csc, cso, res, 0) : 0; nc = cs ? (cs->t == CS_INDEXED ? 1 : cs->n) : 1; }
        len = (size_t)((w * nc * bpc + 7) / 8) * (size_t)h;
        if (pos + len <= n) found = 1;
    }
    if (!found) {
        /* "EI" mit Leerraum davor und danach suchen */
        size_t i = pos;
        for (; i + 1 < n; i++) {
            if (d[i] == 'E' && d[i + 1] == 'I' && (i == pos || pdf_ws(d[i - 1])) && (i + 2 >= n || pdf_ws(d[i + 2]))) {
                /* nachfolgend darf kein Binaermuell stehen */
                size_t j = i + 2; int ok = 1;
                for (size_t q = j; q < n && q < j + 12; q++) { int c = d[q]; if (c > 127 || (c < 32 && !pdf_ws(c))) { ok = 0; break; } }
                if (ok) break;
            }
        }
        len = i > pos ? i - pos : 0;
        if (i + 1 >= n) len = n - pos;
    }
    pdf_o* st = (pdf_o*)pdf_temp_alloc(&D->mem, sizeof(pdf_o));
    if (st) {
        *st = *dict; st->t = PO_STREAM; st->sdata = d + pos; st->slen = (uint32_t)len; st->krypto_aus = 1; st->onum = 0;
        if (!R->nur_text && !R->unsichtbar) pdf_bild_zeichnen(R, st, res, 1);
    }
    pos += len;
    /* EI ueberspringen */
    for (size_t i = pos; i + 1 < n; i++) { if (d[i] == 'E' && d[i + 1] == 'I') { pos = i + 2; break; } if (i > pos + 16) { break; } }
    *pp = pos;
}

static void pdf_operator(pdf_rend* R, uint32_t k, const char* kw, pdf_opd* a, int na, pdf_o* res) {
    pdf_doc* D = R->D; pdf_gs* g = &R->g;
    #define NUM(i) ((i) < na && a[i].t == 'n' ? a[i].d : 0.0)
    switch (k) {
    case PK2('q', 0): pdf_q(R); return;
    case PK2('Q', 0): pdf_Q(R); return;
    case PK2('c', 'm'): if (na >= 6) g->ctm = pm_mul(pm_make(NUM(0), NUM(1), NUM(2), NUM(3), NUM(4), NUM(5)), g->ctm); return;
    case PK2('w', 0): g->lw = NUM(0); return;
    case PK2('J', 0): g->cap = (int)NUM(0); return;
    case PK2('j', 0): g->join = (int)NUM(0); return;
    case PK2('M', 0): g->miter = NUM(0); return;
    case PK2('d', 0): if (na >= 2 && a[0].o && a[0].o->t == PO_ARR) { g->ndash = pdf_arr_lies(D, a[0].o, g->dash, 16); g->dphase = NUM(1); int all0 = 1; for (int i = 0; i < g->ndash; i++) if (g->dash[i] > 0) all0 = 0; if (all0) g->ndash = 0; } return;
    case PK2('r', 'i'): case PK2('i', 0): return;
    case PK2('g', 's'): if (na >= 1 && a[0].t == '/') { pdf_o* e = pdf_res_hole(R, res, "ExtGState", a[0].s); pdf_extgstate(R, e, res); } return;
    /* Pfade */
    case PK2('m', 0): if (na >= 2) rp_move(&R->path, NUM(0), NUM(1)); return;
    case PK2('l', 0): if (na >= 2) rp_line(&R->path, NUM(0), NUM(1)); return;
    case PK2('c', 0): if (na >= 6) rp_curve(&R->path, NUM(0), NUM(1), NUM(2), NUM(3), NUM(4), NUM(5)); return;
    case PK2('v', 0): if (na >= 4) rp_curve(&R->path, R->path.cx, R->path.cy, NUM(0), NUM(1), NUM(2), NUM(3)); return;
    case PK2('y', 0): if (na >= 4) rp_curve(&R->path, NUM(0), NUM(1), NUM(2), NUM(3), NUM(2), NUM(3)); return;
    case PK2('h', 0): rp_close(&R->path); return;
    case PK2('r', 'e'): if (na >= 4) rp_rect(&R->path, NUM(0), NUM(1), NUM(2), NUM(3)); return;
    case PK2('S', 0): pdf_pfad_umranden(R, res); pdf_pfad_ende(R); return;
    case PK2('s', 0): rp_close(&R->path); pdf_pfad_umranden(R, res); pdf_pfad_ende(R); return;
    case PK2('f', 0): case PK2('F', 0): pdf_pfad_fuellen(R, 0, res); pdf_pfad_ende(R); return;
    case PK2('f', '*'): pdf_pfad_fuellen(R, 1, res); pdf_pfad_ende(R); return;
    case PK2('B', 0): pdf_pfad_fuellen(R, 0, res); pdf_pfad_umranden(R, res); pdf_pfad_ende(R); return;
    case PK2('B', '*'): pdf_pfad_fuellen(R, 1, res); pdf_pfad_umranden(R, res); pdf_pfad_ende(R); return;
    case PK2('b', 0): rp_close(&R->path); pdf_pfad_fuellen(R, 0, res); pdf_pfad_umranden(R, res); pdf_pfad_ende(R); return;
    case PK2('b', '*'): rp_close(&R->path); pdf_pfad_fuellen(R, 1, res); pdf_pfad_umranden(R, res); pdf_pfad_ende(R); return;
    case PK2('n', 0): pdf_pfad_ende(R); return;
    case PK2('W', 0): R->clip_pending = 1; return;
    case PK2('W', '*'): R->clip_pending = 2; return;
    /* Farben */
    case PK2('C', 'S'): case PK2('c', 's'): if (na >= 1 && a[0].t == '/' && !R->ignoriere_farbe) { pdf_o nm; pdf_zero(&nm, sizeof nm); nm.t = PO_NAME; nm.u.s = (const uint8_t*)a[0].s; pdf_cs_waehlen(R, k == PK2('C', 'S'), &nm, res); } return;
    case PK2('S', 'C'): case PK2('s', 'c'): case PK3('S', 'C', 'N'): case PK3('s', 'c', 'n'): {
        if (R->ignoriere_farbe) return;
        int stroke = (kw[0] == 'S');
        pdf_cs* cs = stroke ? g->scs : g->fcs;
        if (na >= 1 && a[na - 1].t == '/') {
            pdf_o* pat = pdf_res_hole(R, res, "Pattern", a[na - 1].s);
            double comps[32]; int nc = 0; for (int i = 0; i < na - 1 && nc < 32; i++) if (a[i].t == 'n') comps[nc++] = a[i].d;
            if (stroke) { g->spat = pat; if (nc) { for (int i = 0; i < nc; i++) g->sc[i] = comps[i]; if (cs->base) g->srgb = pdf_cs_rgbwert(cs->base, comps); } }
            else { g->fpat = pat; if (nc) { for (int i = 0; i < nc; i++) g->fc[i] = comps[i]; if (cs->base) g->frgb = pdf_cs_rgbwert(cs->base, comps); } }
            return;
        }
        double comps[32]; int nc = 0; for (int i = 0; i < na && nc < 32; i++) if (a[i].t == 'n') comps[nc++] = a[i].d;
        if (cs->t == CS_PATTERN) return;
        for (int i = nc; i < 32; i++) comps[i] = 0;
        if (stroke) { for (int i = 0; i < 32; i++) g->sc[i] = comps[i]; pdf_farbe_setzen(R, 1, comps); }
        else { for (int i = 0; i < 32; i++) g->fc[i] = comps[i]; pdf_farbe_setzen(R, 0, comps); }
        return; }
    case PK2('G', 0): case PK2('g', 0): { double c[1] = { NUM(0) }; pdf_farbe_direkt(R, k == PK2('G', 0), &pdf_cs_gray, c, 1); return; }
    case PK2('R', 'G'): case PK2('r', 'g'): { double c[3] = { NUM(0), NUM(1), NUM(2) }; pdf_farbe_direkt(R, k == PK2('R', 'G'), &pdf_cs_rgb, c, 3); return; }
    case PK2('K', 0): case PK2('k', 0): { double c[4] = { NUM(0), NUM(1), NUM(2), NUM(3) }; pdf_farbe_direkt(R, k == PK2('K', 0), &pdf_cs_cmyk, c, 4); return; }
    case PK2('s', 'h'): if (na >= 1 && a[0].t == '/' && !R->nur_text && !R->unsichtbar) { pdf_o* sh = pdf_res_hole(R, res, "Shading", a[0].s); if (sh) pdf_sh_zeichnen(R, sh, res); } return;
    /* Text */
    case PK2('B', 'T'): R->tm = pm_ident(); R->tlm = pm_ident(); rp_clear(&R->tclip); return;
    case PK2('E', 'T'):
        if (R->tclip.nop > 0) { pm_t id = pm_ident(); pdf_clip_pfad(R, &R->tclip, &id, 0); rp_clear(&R->tclip); }
        return;
    case PK2('T', 'c'): g->Tc = NUM(0); return;
    case PK2('T', 'w'): g->Tw = NUM(0); return;
    case PK2('T', 'z'): g->Th = NUM(0) / 100.0; return;
    case PK2('T', 'L'): g->Tl = NUM(0); return;
    case PK2('T', 'r'): g->Tmode = (int)NUM(0); return;
    case PK2('T', 's'): g->Trise = NUM(0); return;
    case PK2('T', 'f'): if (na >= 2 && a[0].t == '/') { pdf_o* fd = pdf_res_hole(R, res, "Font", a[0].s); g->font = fd ? pdf_font_cached(R, fd) : 0; g->fsize = NUM(1); } return;
    case PK2('T', 'd'): R->tlm = pm_mul(pm_make(1, 0, 0, 1, NUM(0), NUM(1)), R->tlm); R->tm = R->tlm; if (R->nur_text && R->txt) { pdf_tglyph tg; tg.nu = 0; tg.ende_zeile = 1; tg.x = tg.y = tg.w = tg.h = tg.fs = 0; R->txt(R->txt_ud, &tg); } return;
    case PK2('T', 'D'): g->Tl = -NUM(1); R->tlm = pm_mul(pm_make(1, 0, 0, 1, NUM(0), NUM(1)), R->tlm); R->tm = R->tlm; if (R->nur_text && R->txt) { pdf_tglyph tg; tg.nu = 0; tg.ende_zeile = 1; tg.x = tg.y = tg.w = tg.h = tg.fs = 0; R->txt(R->txt_ud, &tg); } return;
    case PK2('T', 'm'): if (na >= 6) { R->tlm = pm_make(NUM(0), NUM(1), NUM(2), NUM(3), NUM(4), NUM(5)); R->tm = R->tlm; if (R->nur_text && R->txt) { pdf_tglyph tg; tg.nu = 0; tg.ende_zeile = 1; tg.x = tg.y = tg.w = tg.h = tg.fs = 0; R->txt(R->txt_ud, &tg); } } return;
    case PK2('T', '*'): R->tlm = pm_mul(pm_make(1, 0, 0, 1, 0, -g->Tl), R->tlm); R->tm = R->tlm; if (R->nur_text && R->txt) { pdf_tglyph tg; tg.nu = 0; tg.ende_zeile = 1; tg.x = tg.y = tg.w = tg.h = tg.fs = 0; R->txt(R->txt_ud, &tg); } return;
    case PK2('T', 'j'): if (na >= 1 && a[0].o && a[0].o->t == PO_STR) pdf_text_zeigen(R, a[0].o->u.s, (int)a[0].o->n, res); return;
    case PK2('T', 'J'): if (na >= 1 && a[0].o && a[0].o->t == PO_ARR) pdf_text_array(R, a[0].o, res); return;
    case PK2('\'', 0): R->tlm = pm_mul(pm_make(1, 0, 0, 1, 0, -g->Tl), R->tlm); R->tm = R->tlm; if (na >= 1 && a[0].o && a[0].o->t == PO_STR) pdf_text_zeigen(R, a[0].o->u.s, (int)a[0].o->n, res); return;
    case PK2('"', 0): if (na >= 3) { g->Tw = NUM(0); g->Tc = NUM(1); R->tlm = pm_mul(pm_make(1, 0, 0, 1, 0, -g->Tl), R->tlm); R->tm = R->tlm; if (a[2].o && a[2].o->t == PO_STR) pdf_text_zeigen(R, a[2].o->u.s, (int)a[2].o->n, res); } return;
    case PK2('d', '0'): return;
    case PK2('d', '1'): R->ignoriere_farbe = 1; return;
    /* XObject */
    case PK2('D', 'o'): {
        if (na < 1 || a[0].t != '/' || R->unsichtbar) return;
        pdf_o* xo = pdf_res_hole(R, res, "XObject", a[0].s);
        if (!xo || xo->t != PO_STREAM) return;
        pdf_o* oc = pdf_dget(D, xo, "OC");
        if (oc && pdf_oc_verborgen(R, oc)) return;
        const char* st = pdf_dict_name(D, xo, "Subtype");
        if (pdf_seq(st, "Image")) { if (!R->nur_text) pdf_bild_zeichnen(R, xo, res, 0); }
        else if (pdf_seq(st, "Form")) pdf_do_form(R, xo, res);
        return; }
    /* markierter Inhalt */
    case PK3('B', 'M', 'C'): if (R->oc_n < 64) R->oc_stack[R->oc_n++] = 0; return;
    case PK3('B', 'D', 'C'): {
        int hide = 0;
        if (na >= 2 && a[0].t == '/' && pdf_seq(a[0].s, "OC")) {
            pdf_o* p = 0;
            if (a[1].t == '/') p = pdf_res_hole(R, res, "Properties", a[1].s); else if (a[1].t == 'o') p = a[1].o;
            if (p && pdf_oc_verborgen(R, p)) hide = 1;
        }
        if (R->oc_n < 64) R->oc_stack[R->oc_n++] = hide;
        if (hide) R->unsichtbar++;
        return; }
    case PK3('E', 'M', 'C'): if (R->oc_n > 0) { int h = R->oc_stack[--R->oc_n]; if (h && R->unsichtbar > 0) R->unsichtbar--; } return;
    default: return;
    }
    #undef NUM
}

static void pdf_run(pdf_rend* R, const uint8_t* d, size_t n, pdf_o* res) {
    if (PDF_STACK_KNAPP()) { R->warn |= PW_SPEICHER; return; }
    pdf_doc* D = R->D;
    pdf_opd a[PDF_OPD_MAX]; int na = 0;
    char namebuf[PDF_OPD_MAX][96]; int nn = 0;
    size_t pos = 0;
    int hat_sp = R->sp; int oc_base = R->oc_n;
    uint8_t* mark0 = pdf_temp_marke(&D->mem);
    int ign0 = R->ignoriere_farbe;
    while (pos < n && !R->abbruch) {
        while (pos < n && pdf_ws(d[pos])) pos++;
        if (pos >= n) break;
        int c = d[pos];
        if (c == '%') { while (pos < n && d[pos] != '\n' && d[pos] != '\r') pos++; continue; }
        if ((c >= '0' && c <= '9') || c == '.' || c == '-' || c == '+') {
            double v;
            if (pdf_zahl_lies(d, n, &pos, &v)) { if (na < PDF_OPD_MAX) { a[na].t = 'n'; a[na].d = v; a[na].o = 0; a[na].s = 0; na++; } }
            else pos++;
            continue;
        }
        if (c == '/') {
            pos++; int l = 0;
            char* nb = namebuf[nn < PDF_OPD_MAX ? nn : PDF_OPD_MAX - 1];
            while (pos < n && pdf_regular(d[pos])) {
                int ch = d[pos++];
                if (ch == '#' && pos + 1 < n && pdf_hexval(d[pos]) >= 0 && pdf_hexval(d[pos + 1]) >= 0) { ch = pdf_hexval(d[pos]) * 16 + pdf_hexval(d[pos + 1]); pos += 2; }
                if (l < 95) nb[l++] = (char)ch;
            }
            nb[l] = 0;
            if (na < PDF_OPD_MAX) { a[na].t = '/'; a[na].s = nb; a[na].o = 0; a[na].d = 0; na++; nn++; }
            continue;
        }
        if (c == '(' || c == '[' || (c == '<')) {
            pdf_o* o = pdf_parse_roh(D, d, n, &pos, 0, 0);
            if (o) { if (na < PDF_OPD_MAX) { a[na].t = 'o'; a[na].o = o; a[na].s = 0; a[na].d = 0; na++; } }
            else pos++;
            continue;
        }
        if (c == ']' || c == '>' || c == ')' || c == '{' || c == '}') { pos++; continue; }
        /* Schluesselwort */
        char kw[16]; int l = 0;
        while (pos < n && pdf_regular(d[pos])) { if (l < 15) kw[l++] = (char)d[pos]; pos++; }
        kw[l] = 0;
        if (l == 4 && pdf_seq(kw, "true")) { if (na < PDF_OPD_MAX) { a[na].t = 'n'; a[na].d = 1; a[na].o = 0; na++; } continue; }
        if (l == 5 && pdf_seq(kw, "false")) { if (na < PDF_OPD_MAX) { a[na].t = 'n'; a[na].d = 0; a[na].o = 0; na++; } continue; }
        if (l == 4 && pdf_seq(kw, "null")) { continue; }
        if (l == 2 && kw[0] == 'B' && kw[1] == 'I') { pdf_op_bild_inline(R, d, n, &pos, res); na = 0; nn = 0; pdf_temp_zurueck(&D->mem, mark0); continue; }
        uint32_t k = (uint32_t)(unsigned char)kw[0] | (l > 1 ? (uint32_t)(unsigned char)kw[1] << 8 : 0) | (l > 2 ? (uint32_t)(unsigned char)kw[2] << 16 : 0);
        if (l > 3) k = 0xFFFFFF;
        pdf_operator(R, k, kw, a, na, res);
        na = 0; nn = 0;
        pdf_temp_zurueck(&D->mem, mark0);
        if ((++R->ops & 255) == 0 && R->zeit && R->t_ende) {
            uint32_t now = R->zeit();
            if ((int32_t)(now - R->t_ende) > 0) { R->abbruch = 1; R->warn |= PW_ZEIT; }
        }
    }
    /* Zustand dieses Stroms zuruecksetzen */
    while (R->sp > hat_sp) pdf_Q(R);
    while (R->oc_n > oc_base) { int h = R->oc_stack[--R->oc_n]; if (h && R->unsichtbar > 0) R->unsichtbar--; }
    R->ignoriere_farbe = ign0;
    pdf_temp_zurueck(&D->mem, mark0);
}

/* ───────── Seite ───────── */
/* Matrix Seite -> Pixel bei Zoom z (1.0 = 72 dpi) und zusaetzlicher Drehung (Vielfache von 90 Grad); liefert Pixelgroesse */
static pm_t pdf_seiten_matrix(const pdf_seite* s, double zoom, int rot_extra, double* pw, double* ph) {
    double x0 = s->box[0], y0 = s->box[1], x1 = s->box[2], y1 = s->box[3];
    int rot = (((int)s->rot + rot_extra) % 360 + 360) % 360;
    double w = x1 - x0, h = y1 - y0;
    pm_t m;
    switch (rot) {
    case 90:  m = pm_make(0, 1, 1, 0, -y0, -x0); *pw = h * zoom; *ph = w * zoom; break;
    case 180: m = pm_make(-1, 0, 0, 1, x1, -y0); *pw = w * zoom; *ph = h * zoom; break;
    case 270: m = pm_make(0, -1, -1, 0, y1, x1); *pw = h * zoom; *ph = w * zoom; break;
    default:  m = pm_make(1, 0, 0, -1, -x0, y1); *pw = w * zoom; *ph = h * zoom; break;
    }
    m.a *= zoom; m.b *= zoom; m.c *= zoom; m.d *= zoom; m.e *= zoom; m.f *= zoom;
    return m;
}

static void pdf_rend_init(pdf_rend* R, pdf_doc* D, rscratch* S, uint8_t* arena, size_t arena_cap, uint8_t* pathop, double* pathpt, uint8_t* gop, double* gpt, uint8_t* top, double* tpt) {
    pdf_zero(R, sizeof *R);
    R->D = D; R->S = S; R->arena = arena; R->arena_cap = arena_cap;
    rp_init(&R->path, pathop, PDF_PATHOPS, pathpt, PDF_PATHPTS);
    rp_init(&R->gpath, gop, 6000, gpt, 12000);
    rp_init(&R->tclip, top, 20000, tpt, 40000);
}
static void pdf_ocoff_suchen(pdf_rend* R) {
    pdf_doc* D = R->D; R->ocoff = 0;
    pdf_o* ocp = pdf_get(D, pdf_dget(D, D->root, "OCProperties"));
    if (!ocp || ocp->t != PO_DICT) return;
    pdf_o* dd = pdf_get(D, pdf_dget(D, ocp, "D"));
    if (!dd || dd->t != PO_DICT) return;
    pdf_o* off = pdf_get(D, pdf_dget(D, dd, "OFF"));
    if (off && off->t == PO_ARR) R->ocoff = off;
}

/* Seite auf die Zeichenflaeche malen. cv deckt Zielpixel [ox,ox+w) x [oy,oy+h) der Seite (Matrix m). */
static void pdf_seite_zeichnen(pdf_rend* R, const pdf_seite* s, rcanvas* cv, pm_t m) {
    pdf_doc* D = R->D;
    R->cv = cv; R->arena_pos = 0; R->sp = 0; R->tiefe = 0; R->abbruch = 0; R->warn = 0; R->unsichtbar = 0; R->oc_n = 0; R->ops = 0; R->clip_pending = 0;
    R->ignoriere_farbe = 0;
    pdf_ocoff_suchen(R);
    pdf_gs_anfang(R);
    R->g.ctm = m; R->base = m;
    R->g.clip.x0 = cv->ox; R->g.clip.y0 = cv->oy; R->g.clip.x1 = cv->ox + cv->w; R->g.clip.y1 = cv->oy + cv->h; R->g.clip.mask = 0;
    rp_clear(&R->path); rp_clear(&R->tclip);
    R->tm = R->tlm = pm_ident();
    /* Seitenbegrenzung */
    {
        rp_rect(&R->path, s->box[0], s->box[1], s->box[2] - s->box[0], s->box[3] - s->box[1]);
        pdf_clip_pfad(R, &R->path, &m, 0); rp_clear(&R->path);
    }
    uint8_t* mk = pdf_temp_marke(&D->mem);
    pdf_o* c = pdf_get(D, pdf_dget(D, s->page, "Contents"));
    if (c && c->t == PO_STREAM) {
        size_t l; const uint8_t* d = pdf_stream_decode(D, c, &l, 0, 0);
        if (d) pdf_run(R, d, l, s->resources);
    } else if (c && c->t == PO_ARR) {
        /* alle Teile hintereinander (ein Token darf zwischen Teilen nicht zerrissen werden: Leerzeichen dazwischen) */
        size_t total = 0; uint8_t* big = 0;
        for (int pass = 0; pass < 2; pass++) {
            size_t o = 0;
            for (uint32_t i = 0; i < c->n; i++) {
                pdf_o* e = pdf_get(D, pdf_aget(D, c, i)); if (!e || e->t != PO_STREAM) continue;
                uint8_t* mk2 = pdf_temp_marke(&D->mem); size_t l; const uint8_t* d = pdf_stream_decode(D, e, &l, 0, 0);
                if (pass == 0) { total += l + 1; pdf_temp_zurueck(&D->mem, mk2); }
                else if (d) { for (size_t q = 0; q < l; q++) big[o + q] = d[q]; o += l; big[o++] = '\n'; pdf_temp_zurueck(&D->mem, mk2); }
            }
            if (pass == 0) { big = (uint8_t*)pdf_temp_alloc(&D->mem, total + 16); if (!big) break; }
        }
        if (big) pdf_run(R, big, total, s->resources);
    }
    pdf_temp_zurueck(&D->mem, mk);
    /* Anmerkungen (Erscheinungsstroeme) darueber */
    if (!R->ohne_annots && !R->nur_text && !R->abbruch) {
        R->sp = 0; R->arena_pos = 0; R->clip_pending = 0; R->unsichtbar = 0; R->oc_n = 0;
        pdf_gs_anfang(R);
        R->g.ctm = m; R->base = m;
        R->g.clip.x0 = cv->ox; R->g.clip.y0 = cv->oy; R->g.clip.x1 = cv->ox + cv->w; R->g.clip.y1 = cv->oy + cv->h; R->g.clip.mask = 0;
        rp_clear(&R->path);
        rp_rect(&R->path, s->box[0], s->box[1], s->box[2] - s->box[0], s->box[3] - s->box[1]);
        pdf_clip_pfad(R, &R->path, &m, 0); rp_clear(&R->path);
        uint8_t* mk2 = pdf_temp_marke(&D->mem);
        pdf_annots_zeichnen(R, s, &m);
        pdf_temp_zurueck(&D->mem, mk2);
    }
}

#endif
