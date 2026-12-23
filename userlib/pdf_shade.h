/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef PDF_SHADE_H
#define PDF_SHADE_H
/*
 * pdf_shade.h — Verlaeufe (Shading 1..7), sh-Operator, Verlaufsmuster und Kachelmuster.
 *   Typ 1: funktionsbasiert, 2: axial, 3: radial (je Pixel ueber Quellfunktion; Farbtabelle),
 *   4/5: Dreiecksnetze, 6/7: Coons-/Tensor-Flicken (in Gouraud-Dreiecke zerlegt, in Puffer gerastert).
 *   Kachelmuster: eine Zelle wird in einen Puffer gemalt und gekachelt abgetastet.
 */
#include "pdf_rend.h"

typedef struct {
    int type; const pdf_cs* cs; int ncomp;
    pdf_fn* fn[32]; int nfn;
    double dom[4], coords[6]; int ext0, ext1;
    pm_t inv;                 /* Zielpixel -> Verlaufsraum */
    pm_t m1inv;               /* Typ 1: Verlaufsraum -> Funktionsdefinitionsbereich */
    uint32_t lut[257]; double t0, t1;
    uint32_t bg; int hasbg;
    uint32_t* mesh; int mx0, my0, mw, mh;
    int mesh_fn;
} pdf_shd;

static void pdf_shd_eval(const pdf_shd* S, const double* in, double* out) {
    for (int i = 0; i < 32; i++) out[i] = 0;
    if (S->nfn == 1) pdf_fn_eval(S->fn[0], in, out);
    else for (int i = 0; i < S->nfn; i++) { double o[32]; for (int j = 0; j < 32; j++) o[j] = 0; pdf_fn_eval(S->fn[i], in, o); out[i] = o[0]; }
}
static uint32_t pdf_shd_rgb(const pdf_shd* S, const double* comps) { return 0xFF000000u | pdf_cs_rgbwert(S->cs, comps); }

static uint32_t pdf_shd_ausser(const pdf_shd* S) { return S->hasbg ? S->bg : 0; }

static uint32_t pdf_shd_axial(void* ud, int x, int y) {
    const pdf_shd* S = (const pdf_shd*)ud;
    double dx0 = x + 0.5, dy0 = y + 0.5, px = S->inv.a * dx0 + S->inv.c * dy0 + S->inv.e, py = S->inv.b * dx0 + S->inv.d * dy0 + S->inv.f;
    double x0 = S->coords[0], y0 = S->coords[1], dx = S->coords[2] - x0, dy = S->coords[3] - y0, den = dx * dx + dy * dy;
    if (den < 1e-18) return pdf_shd_ausser(S);
    double s = ((px - x0) * dx + (py - y0) * dy) / den;
    if (s < 0) { if (!S->ext0) return pdf_shd_ausser(S); s = 0; }
    if (s > 1) { if (!S->ext1) return pdf_shd_ausser(S); s = 1; }
    return S->lut[(int)(s * 256.0 + 0.5) > 256 ? 256 : (int)(s * 256.0 + 0.5)];
}
static uint32_t pdf_shd_radial(void* ud, int x, int y) {
    const pdf_shd* S = (const pdf_shd*)ud;
    double dx0 = x + 0.5, dy0 = y + 0.5, px = S->inv.a * dx0 + S->inv.c * dy0 + S->inv.e, py = S->inv.b * dx0 + S->inv.d * dy0 + S->inv.f;
    double x0 = S->coords[0], y0 = S->coords[1], r0 = S->coords[2], x1 = S->coords[3], y1 = S->coords[4], r1 = S->coords[5];
    double cdx = x1 - x0, cdy = y1 - y0, dr = r1 - r0, pdx = px - x0, pdy = py - y0;
    double a = cdx * cdx + cdy * cdy - dr * dr, b = pdx * cdx + pdy * cdy + r0 * dr, c = pdx * pdx + pdy * pdy - r0 * r0;
    double cand[2]; int nc = 0;
    if (pm_abs(a) < 1e-12) { if (pm_abs(b) > 1e-12) cand[nc++] = c / (2 * b); }
    else {
        double disc = b * b - a * c;
        if (disc >= 0) { double sq = pm_sqrt(disc), s1 = (b + sq) / a, s2 = (b - sq) / a; if (s1 < s2) { double t = s1; s1 = s2; s2 = t; } cand[nc++] = s1; cand[nc++] = s2; }
    }
    for (int i = 0; i < nc; i++) {
        double s = cand[i];
        if (r0 + s * dr < 0) continue;
        if (s < 0) { if (!S->ext0) continue; s = 0; }
        else if (s > 1) { if (!S->ext1) continue; s = 1; }
        return S->lut[(int)(s * 256.0 + 0.5)];
    }
    return pdf_shd_ausser(S);
}
static uint32_t pdf_shd_funktion(void* ud, int x, int y) {
    const pdf_shd* S = (const pdf_shd*)ud;
    double dx0 = x + 0.5, dy0 = y + 0.5, px = S->inv.a * dx0 + S->inv.c * dy0 + S->inv.e, py = S->inv.b * dx0 + S->inv.d * dy0 + S->inv.f;
    double u = S->m1inv.a * px + S->m1inv.c * py + S->m1inv.e, v = S->m1inv.b * px + S->m1inv.d * py + S->m1inv.f;
    if (u < S->dom[0] || u > S->dom[1] || v < S->dom[2] || v > S->dom[3]) return pdf_shd_ausser(S);
    double in[2] = { u, v }, out[32]; pdf_shd_eval(S, in, out);
    return pdf_shd_rgb(S, out);
}
static uint32_t pdf_shd_netz(void* ud, int x, int y) {
    const pdf_shd* S = (const pdf_shd*)ud;
    int lx = x - S->mx0, ly = y - S->my0;
    if (lx < 0 || ly < 0 || lx >= S->mw || ly >= S->mh) return pdf_shd_ausser(S);
    uint32_t p = S->mesh[(size_t)ly * S->mw + lx];
    return p ? p : pdf_shd_ausser(S);
}

/* ───────── Netze ───────── */
typedef struct { const uint8_t* d; size_t n, bit; } pdf_bits;
static int pdf_bits_hat(const pdf_bits* b, int n) { return b->bit + (size_t)n <= b->n * 8; }
static uint32_t pdf_bits_lies(pdf_bits* b, int n) {
    uint32_t v = 0;
    for (int i = 0; i < n; i++) { size_t p = b->bit++; v = (v << 1) | ((p >> 3) < b->n ? (uint32_t)((b->d[p >> 3] >> (7 - (p & 7))) & 1) : 0u); }
    return v;
}
static void pdf_bits_align(pdf_bits* b) { b->bit = (b->bit + 7) & ~(size_t)7; }

typedef struct { float x, y, c[3]; } pdf_mv;      /* Zielpixel-Koordinaten, Farbe (RGB 0..255 oder t 0..1) */

static void pdf_shd_dreieck(pdf_shd* S, const pdf_mv* a, const pdf_mv* b, const pdf_mv* c) {
    float minx = a->x, maxx = a->x, miny = a->y, maxy = a->y;
    if (b->x < minx) minx = b->x; if (c->x < minx) minx = c->x; if (b->x > maxx) maxx = b->x; if (c->x > maxx) maxx = c->x;
    if (b->y < miny) miny = b->y; if (c->y < miny) miny = c->y; if (b->y > maxy) maxy = b->y; if (c->y > maxy) maxy = c->y;
    int x0 = (int)pm_floor(minx) - S->mx0, x1 = (int)pm_ceil(maxx) - S->mx0, y0 = (int)pm_floor(miny) - S->my0, y1 = (int)pm_ceil(maxy) - S->my0;
    if (x0 < 0) x0 = 0; if (y0 < 0) y0 = 0; if (x1 > S->mw) x1 = S->mw; if (y1 > S->mh) y1 = S->mh;
    if (x1 <= x0 || y1 <= y0) return;
    double area = (double)(b->x - a->x) * (c->y - a->y) - (double)(c->x - a->x) * (b->y - a->y);
    if (area > -1e-9 && area < 1e-9) return;
    double ia = 1.0 / area;
    for (int py = y0; py < y1; py++) {
        double fy = py + S->my0 + 0.5;
        uint32_t* row = S->mesh + (size_t)py * S->mw;
        for (int px = x0; px < x1; px++) {
            double fx = px + S->mx0 + 0.5;
            double w1 = ((fx - a->x) * (c->y - a->y) - (c->x - a->x) * (fy - a->y)) * ia;
            double w2 = ((b->x - a->x) * (fy - a->y) - (fx - a->x) * (b->y - a->y)) * ia;
            double w0 = 1 - w1 - w2;
            const double eps = -0.0005;
            if (w0 < eps || w1 < eps || w2 < eps) continue;
            double v0 = w0 * a->c[0] + w1 * b->c[0] + w2 * c->c[0];
            if (S->mesh_fn) {
                int idx = (int)(v0 * 256.0 + 0.5); if (idx < 0) idx = 0; if (idx > 256) idx = 256;
                row[px] = S->lut[idx];
            } else {
                double v1 = w0 * a->c[1] + w1 * b->c[1] + w2 * c->c[1], v2 = w0 * a->c[2] + w1 * b->c[2] + w2 * c->c[2];
                int r = (int)(v0 + 0.5), g = (int)(v1 + 0.5), bl = (int)(v2 + 0.5);
                r = r < 0 ? 0 : r > 255 ? 255 : r; g = g < 0 ? 0 : g > 255 ? 255 : g; bl = bl < 0 ? 0 : bl > 255 ? 255 : bl;
                row[px] = 0xFF000000u | ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)bl;
            }
        }
    }
}

/* Netz-Zustand */
typedef struct {
    pdf_shd* S; const pm_t* m; pdf_bits B;
    int bcoord, bcomp, bflag, ncin; double dec[2 + 2 + 2 * 32]; double dmin[32], dmax[32];
} pdf_mesh;

static void pdf_mesh_farbe(pdf_mesh* M, const uint32_t* raw, float* out) {
    pdf_shd* S = M->S;
    double comp[32];
    double mx = M->bcomp >= 32 ? 4294967295.0 : (double)((1ull << M->bcomp) - 1);
    for (int i = 0; i < M->ncin; i++) comp[i] = M->dmin[i] + (double)raw[i] * (M->dmax[i] - M->dmin[i]) / mx;
    if (S->mesh_fn) {
        double t0 = M->dmin[0], t1 = M->dmax[0]; double t = comp[0];
        out[0] = t1 != t0 ? (float)((t - t0) / (t1 - t0)) : 0; out[1] = out[2] = 0;
    } else {
        uint32_t rgb = pdf_cs_rgbwert(S->cs, comp);
        out[0] = (float)((rgb >> 16) & 255); out[1] = (float)((rgb >> 8) & 255); out[2] = (float)(rgb & 255);
    }
}
static int pdf_mesh_punkt(pdf_mesh* M, double* x, double* y) {
    if (!pdf_bits_hat(&M->B, 2 * M->bcoord)) return 0;
    double mx = M->bcoord >= 32 ? 4294967295.0 : (double)((1ull << M->bcoord) - 1);
    uint32_t ux = pdf_bits_lies(&M->B, M->bcoord), uy = pdf_bits_lies(&M->B, M->bcoord);
    *x = M->dec[0] + (double)ux * (M->dec[1] - M->dec[0]) / mx;
    *y = M->dec[2] + (double)uy * (M->dec[3] - M->dec[2]) / mx;
    return 1;
}
static int pdf_mesh_vertex(pdf_mesh* M, pdf_mv* v, int mit_flag, int* flag) {
    if (!pdf_bits_hat(&M->B, (mit_flag ? M->bflag : 0) + 2 * M->bcoord + M->ncin * M->bcomp)) return 0;
    if (mit_flag) *flag = (int)pdf_bits_lies(&M->B, M->bflag);
    double x, y; if (!pdf_mesh_punkt(M, &x, &y)) return 0;
    double dx, dy; pm_pt(M->m, x, y, &dx, &dy); v->x = (float)dx; v->y = (float)dy;
    uint32_t raw[32]; for (int i = 0; i < M->ncin; i++) raw[i] = pdf_bits_lies(&M->B, M->bcomp);
    pdf_mesh_farbe(M, raw, v->c);
    pdf_bits_align(&M->B);
    return 1;
}

static void pdf_patch_zeichnen(pdf_mesh* M, const double P[4][4][2], const float C[4][3]) {
    /* Zielpunkte */
    double Q[4][4][2]; double minx = 1e30, maxx = -1e30, miny = 1e30, maxy = -1e30;
    for (int i = 0; i < 4; i++) for (int j = 0; j < 4; j++) {
        pm_pt(M->m, P[i][j][0], P[i][j][1], &Q[i][j][0], &Q[i][j][1]);
        if (Q[i][j][0] < minx) minx = Q[i][j][0]; if (Q[i][j][0] > maxx) maxx = Q[i][j][0];
        if (Q[i][j][1] < miny) miny = Q[i][j][1]; if (Q[i][j][1] > maxy) maxy = Q[i][j][1];
    }
    double ext = (maxx - minx) > (maxy - miny) ? (maxx - minx) : (maxy - miny);
    int n = (int)(ext / 5.0) + 4; if (n > 48) n = 48; if (n < 4) n = 4;
    pdf_mv grid[2][49];
    for (int iu = 0; iu <= n; iu++) {
        int cur = iu & 1, prev = cur ^ 1;
        double a = (double)iu / n, ba[4] = { (1 - a) * (1 - a) * (1 - a), 3 * a * (1 - a) * (1 - a), 3 * a * a * (1 - a), a * a * a };
        for (int iv = 0; iv <= n; iv++) {
            double b = (double)iv / n, bb[4] = { (1 - b) * (1 - b) * (1 - b), 3 * b * (1 - b) * (1 - b), 3 * b * b * (1 - b), b * b * b };
            double x = 0, y = 0;
            for (int i = 0; i < 4; i++) for (int j = 0; j < 4; j++) { double w = ba[i] * bb[j]; x += w * Q[i][j][0]; y += w * Q[i][j][1]; }
            pdf_mv* g = &grid[cur][iv]; g->x = (float)x; g->y = (float)y;
            for (int k = 0; k < 3; k++) g->c[k] = (float)(C[0][k] * (1 - a) * (1 - b) + C[1][k] * (1 - a) * b + C[2][k] * a * b + C[3][k] * a * (1 - b));
        }
        if (iu > 0) for (int iv = 0; iv < n; iv++) {
            pdf_shd_dreieck(M->S, &grid[prev][iv], &grid[cur][iv], &grid[prev][iv + 1]);
            pdf_shd_dreieck(M->S, &grid[cur][iv], &grid[cur][iv + 1], &grid[prev][iv + 1]);
        }
    }
}

static void pdf_mesh_bauen(pdf_rend* R, pdf_shd* S, pdf_o* sh, const pm_t* m, pdf_mesh* M) {
    pdf_doc* D = R->D;
    size_t len; const uint8_t* data = pdf_stream_decode(D, sh, &len, 0, 0);
    if (!data) return;
    M->S = S; M->m = m; M->B.d = data; M->B.n = len; M->B.bit = 0;
    M->bcoord = (int)pdf_int(pdf_get(D, pdf_dget(D, sh, "BitsPerCoordinate")), 8);
    M->bcomp = (int)pdf_int(pdf_get(D, pdf_dget(D, sh, "BitsPerComponent")), 8);
    M->bflag = (int)pdf_int(pdf_get(D, pdf_dget(D, sh, "BitsPerFlag")), 8);
    if (M->bcoord < 1 || M->bcoord > 32 || M->bcomp < 1 || M->bcomp > 16 || M->bflag < 0 || M->bflag > 8) return;
    M->ncin = S->mesh_fn ? 1 : S->ncomp;
    double dec[2 + 2 + 64]; for (int i = 0; i < 68; i++) dec[i] = 0;
    pdf_o* da = pdf_get(D, pdf_dget(D, sh, "Decode"));
    int nd = da && da->t == PO_ARR ? pdf_arr_lies(D, da, dec, 68) : 0;
    if (nd < 4 + 2 * M->ncin) return;
    for (int i = 0; i < 4; i++) M->dec[i] = dec[i];
    for (int i = 0; i < M->ncin; i++) { M->dmin[i] = dec[4 + 2 * i]; M->dmax[i] = dec[5 + 2 * i]; }
    if (S->mesh_fn) {
        /* Farbtabelle ueber den Decode-Bereich von t */
        double t0 = M->dmin[0], t1 = M->dmax[0];
        for (int i = 0; i <= 256; i++) { double t = t0 + (t1 - t0) * i / 256.0, in[1] = { t }, out[32]; pdf_shd_eval(S, in, out); S->lut[i] = pdf_shd_rgb(S, out); }
    }
    int type = S->type;
    if (type == 4) {
        pdf_mv va, vb, vc; int have = 0;
        while (pdf_bits_hat(&M->B, M->bflag)) {
            pdf_mv n; int f = 0;
            if (!have || 1) {
                if (!pdf_mesh_vertex(M, &n, 1, &f)) break;
            }
            if (f == 0 || !have) {
                va = n; int f2; if (!pdf_mesh_vertex(M, &vb, 1, &f2)) break; if (!pdf_mesh_vertex(M, &vc, 1, &f2)) break; have = 1;
            } else if (f == 1) { va = vb; vb = vc; vc = n; }
            else { vb = vc; vc = n; }
            pdf_shd_dreieck(S, &va, &vb, &vc);
            if ((R->ops++ & 0x3FF) == 0 && R->zeit && R->t_ende && (int32_t)(R->zeit() - R->t_ende) > 0) { R->abbruch = 1; R->warn |= PW_ZEIT; break; }
        }
    } else if (type == 5) {
        int vpr = (int)pdf_int(pdf_get(D, pdf_dget(D, sh, "VerticesPerRow")), 2);
        if (vpr < 2 || vpr > 100000) return;
        size_t cap = (size_t)vpr * sizeof(pdf_mv) * 2;
        size_t am = R->arena_pos;
        pdf_mv* rows = (pdf_mv*)pdf_ar_alloc(R, cap); if (!rows) return;
        pdf_mv* prev = rows; pdf_mv* cur = rows + vpr; int have = 0;
        for (;;) {
            int ok = 1;
            for (int i = 0; i < vpr; i++) if (!pdf_mesh_vertex(M, &cur[i], 0, 0)) { ok = 0; break; }
            if (!ok) break;
            if (have) for (int i = 0; i + 1 < vpr; i++) { pdf_shd_dreieck(S, &prev[i], &prev[i + 1], &cur[i]); pdf_shd_dreieck(S, &prev[i + 1], &cur[i + 1], &cur[i]); }
            pdf_mv* t = prev; prev = cur; cur = t; have = 1;
            if (R->abbruch) break;
        }
        R->arena_pos = am;
    } else {
        /* 6 = Coons, 7 = Tensor */
        double P[4][4][2]; float C[4][3]; int have = 0; double Pp[4][4][2]; float Cp[4][3];
        int npts = type == 6 ? 12 : 16;
        while (pdf_bits_hat(&M->B, M->bflag)) {
            int f = (int)pdf_bits_lies(&M->B, M->bflag); if (f > 3) f = 0;
            if (!have) f = 0;
            double pt[16][2]; int first = 0;
            float cc[4][3];
            /* Indizes im Strom -> Gitter (i,j) */
            static const int ord[16][2] = { {0,0},{0,1},{0,2},{0,3},{1,3},{2,3},{3,3},{3,2},{3,1},{3,0},{2,0},{1,0},{1,1},{1,2},{2,2},{2,1} };
            if (f != 0) {
                /* Kante des Vorgaengers uebernehmen */
                static const int ed[4][4][2] = { {{0,0},{0,0},{0,0},{0,0}},
                    {{0,3},{1,3},{2,3},{3,3}}, {{3,3},{3,2},{3,1},{3,0}}, {{3,0},{2,0},{1,0},{0,0}} };
                for (int k = 0; k < 4; k++) { pt[k][0] = Pp[ed[f][k][0]][ed[f][k][1]][0]; pt[k][1] = Pp[ed[f][k][0]][ed[f][k][1]][1]; }
                int c1 = f == 1 ? 1 : f == 2 ? 2 : 3, c2 = f == 1 ? 2 : f == 2 ? 3 : 0;
                for (int k = 0; k < 3; k++) { cc[0][k] = Cp[c1][k]; cc[1][k] = Cp[c2][k]; }
                first = 4;
            }
            int ok = 1;
            for (int k = first; k < npts; k++) { if (!pdf_mesh_punkt(M, &pt[k][0], &pt[k][1])) { ok = 0; break; } }
            if (!ok) break;
            int nci = f == 0 ? 4 : 2;
            for (int k = 4 - nci; k < 4 && ok; k++) {
                if (!pdf_bits_hat(&M->B, M->ncin * M->bcomp)) { ok = 0; break; }
                uint32_t raw[32]; for (int i = 0; i < M->ncin; i++) raw[i] = pdf_bits_lies(&M->B, M->bcomp);
                pdf_mesh_farbe(M, raw, cc[k]);
            }
            if (!ok) break;
            pdf_bits_align(&M->B);
            for (int k = 0; k < npts; k++) { P[ord[k][0]][ord[k][1]][0] = pt[k][0]; P[ord[k][0]][ord[k][1]][1] = pt[k][1]; }
            if (type == 6) {
                for (int c = 0; c < 2; c++) {
                    #define PP(i, j) P[i][j][c]
                    PP(1,1) = (-4 * PP(0,0) + 6 * (PP(0,1) + PP(1,0)) - 2 * (PP(0,3) + PP(3,0)) + 3 * (PP(3,1) + PP(1,3)) - PP(3,3)) / 9;
                    PP(1,2) = (-4 * PP(0,3) + 6 * (PP(0,2) + PP(1,3)) - 2 * (PP(0,0) + PP(3,3)) + 3 * (PP(3,2) + PP(1,0)) - PP(3,0)) / 9;
                    PP(2,1) = (-4 * PP(3,0) + 6 * (PP(3,1) + PP(2,0)) - 2 * (PP(3,3) + PP(0,0)) + 3 * (PP(0,1) + PP(2,3)) - PP(0,3)) / 9;
                    PP(2,2) = (-4 * PP(3,3) + 6 * (PP(3,2) + PP(2,3)) - 2 * (PP(3,0) + PP(0,3)) + 3 * (PP(0,2) + PP(2,0)) - PP(0,0)) / 9;
                    #undef PP
                }
            }
            for (int k = 0; k < 4; k++) for (int q = 0; q < 3; q++) C[k][q] = cc[k][q];
            pdf_patch_zeichnen(M, P, C);
            for (int i = 0; i < 4; i++) for (int j = 0; j < 4; j++) { Pp[i][j][0] = P[i][j][0]; Pp[i][j][1] = P[i][j][1]; }
            for (int k = 0; k < 4; k++) for (int q = 0; q < 3; q++) Cp[k][q] = C[k][q];
            have = 1;
            if ((R->ops++ & 0xFF) == 0 && R->zeit && R->t_ende && (int32_t)(R->zeit() - R->t_ende) > 0) { R->abbruch = 1; R->warn |= PW_ZEIT; break; }
        }
    }
}

/* Verlauf vorbereiten. m: Verlaufsraum -> Zielpixel. Bereich [rx0,rx1) x [ry0,ry1) wird fuer Netze gepuffert.
 * Rueckgabe: Quellfunktion oder 0. */
static rsrc_fn pdf_shd_init(pdf_rend* R, pdf_shd* S, pdf_o* sh, const pm_t* m, int mit_hintergrund, int rx0, int ry0, int rx1, int ry1) {
    pdf_doc* D = R->D;
    pdf_zero(S, sizeof *S);
    if (!sh || (sh->t != PO_DICT && sh->t != PO_STREAM)) return 0;
    S->type = (int)pdf_int(pdf_get(D, pdf_dget(D, sh, "ShadingType")), 0);
    if (S->type < 1 || S->type > 7) return 0;
    pdf_o* cso = pdf_get(D, pdf_dget(D, sh, "ColorSpace"));
    S->cs = cso ? pdf_cs_laden(D, &R->csc, cso, 0, 0) : 0;
    if (!S->cs || S->cs->t == CS_PATTERN) return 0;
    S->ncomp = S->cs->t == CS_INDEXED ? 1 : S->cs->n; if (S->ncomp < 1) S->ncomp = 1;
    if (!pm_inv(m, &S->inv)) return 0;
    pdf_o* bg = mit_hintergrund ? pdf_get(D, pdf_dget(D, sh, "Background")) : 0;
    if (bg && bg->t == PO_ARR) { double c[32]; int n = pdf_arr_lies(D, bg, c, 32); if (n >= S->ncomp) { S->bg = pdf_shd_rgb(S, c); S->hasbg = 1; } }
    /* Funktionen */
    pdf_o* fo = pdf_get(D, pdf_dget(D, sh, "Function"));
    if (fo && fo->t != PO_NULL) {
        if (fo->t == PO_ARR) { for (uint32_t i = 0; i < fo->n && S->nfn < 32; i++) { pdf_fn* f = pdf_fn_cached(R, pdf_aget(D, fo, i)); if (!f) return 0; S->fn[S->nfn++] = f; } }
        else { pdf_fn* f = pdf_fn_cached(R, fo); if (!f) return 0; S->fn[0] = f; S->nfn = 1; }
    }
    if (S->type >= 2 && S->type <= 3) {
        if (!S->nfn) return 0;
        S->dom[0] = 0; S->dom[1] = 1;
        pdf_o* dm = pdf_get(D, pdf_dget(D, sh, "Domain")); if (dm && dm->t == PO_ARR) pdf_arr_lies(D, dm, S->dom, 2);
        int nco = S->type == 2 ? 4 : 6;
        double cr[6] = { 0, 0, 0, 0, 0, 0 };
        pdf_o* co = pdf_get(D, pdf_dget(D, sh, "Coords"));
        if (!co || co->t != PO_ARR || pdf_arr_lies(D, co, cr, nco) < nco) return 0;
        for (int i = 0; i < 6; i++) S->coords[i] = cr[i];
        pdf_o* ex = pdf_get(D, pdf_dget(D, sh, "Extend"));
        if (ex && ex->t == PO_ARR) {
            pdf_o* e0 = pdf_get(D, pdf_aget(D, ex, 0)); pdf_o* e1 = pdf_get(D, pdf_aget(D, ex, 1));
            S->ext0 = e0 && e0->t == PO_BOOL && e0->u.i; S->ext1 = e1 && e1->t == PO_BOOL && e1->u.i;
        }
        for (int i = 0; i <= 256; i++) { double t = S->dom[0] + (S->dom[1] - S->dom[0]) * i / 256.0, in[1] = { t }, out[32]; pdf_shd_eval(S, in, out); S->lut[i] = pdf_shd_rgb(S, out); }
        return S->type == 2 ? pdf_shd_axial : pdf_shd_radial;
    }
    if (S->type == 1) {
        if (!S->nfn) return 0;
        S->dom[0] = 0; S->dom[1] = 1; S->dom[2] = 0; S->dom[3] = 1;
        pdf_o* dm = pdf_get(D, pdf_dget(D, sh, "Domain")); if (dm && dm->t == PO_ARR) pdf_arr_lies(D, dm, S->dom, 4);
        pm_t fm = pm_ident();
        pdf_o* mo = pdf_get(D, pdf_dget(D, sh, "Matrix"));
        if (mo && mo->t == PO_ARR && mo->n >= 6) { double v[6]; for (int i = 0; i < 6; i++) v[i] = pdf_arr_num(D, mo, (uint32_t)i, 0); fm = pm_make(v[0], v[1], v[2], v[3], v[4], v[5]); }
        if (!pm_inv(&fm, &S->m1inv)) return 0;
        return pdf_shd_funktion;
    }
    /* Netze */
    if (sh->t != PO_STREAM) return 0;
    S->mesh_fn = S->nfn > 0;
    if (rx1 <= rx0 || ry1 <= ry0) return 0;
    size_t w = (size_t)(rx1 - rx0), h = (size_t)(ry1 - ry0);
    S->mesh = (uint32_t*)pdf_ar_alloc(R, w * h * 4);
    if (!S->mesh) return 0;
    for (size_t i = 0; i < w * h; i++) S->mesh[i] = 0;
    S->mx0 = rx0; S->my0 = ry0; S->mw = (int)w; S->mh = (int)h;
    pdf_mesh M; pdf_zero(&M, sizeof M);
    pdf_mesh_bauen(R, S, sh, m, &M);
    return pdf_shd_netz;
}

/* Begrenzungsrahmen eines Pfades im Zielraum, mit Beschneidung geschnitten */
static int pdf_pfad_bereich(pdf_rend* R, const rpath* p, const pm_t* m, double rand_, int* x0, int* y0, int* x1, int* y1) {
    double mnx = 1e30, mxx = -1e30, mny = 1e30, mxy = -1e30;
    for (int i = 0; i < p->npt; i++) {
        double x, y; pm_pt(m, p->pt[2 * i], p->pt[2 * i + 1], &x, &y);
        if (x < mnx) mnx = x; if (x > mxx) mxx = x; if (y < mny) mny = y; if (y > mxy) mxy = y;
    }
    if (p->npt == 0) return 0;
    const rclip* c = &R->g.clip;
    double lx = mnx - rand_, hx = mxx + rand_, ly = mny - rand_, hy = mxy + rand_;
    int ax = (int)pm_floor(lx < -1e8 ? -1e8 : lx), ay = (int)pm_floor(ly < -1e8 ? -1e8 : ly), bx = (int)pm_ceil(hx > 1e8 ? 1e8 : hx) + 1, by = (int)pm_ceil(hy > 1e8 ? 1e8 : hy) + 1;
    if (ax < c->x0) ax = c->x0; if (ay < c->y0) ay = c->y0; if (bx > c->x1) bx = c->x1; if (by > c->y1) by = c->y1;
    *x0 = ax; *y0 = ay; *x1 = bx; *y1 = by;
    return bx > ax && by > ay;
}

static void pdf_sh_zeichnen(pdf_rend* R, pdf_o* sh, pdf_o* res) {
    (void)res;
    pdf_doc* D = R->D; pdf_gs* g = &R->g;
    if (pdf_leer_clip(R)) return;
    size_t am = R->arena_pos; uint8_t* tm = pdf_temp_marke(&D->mem);
    pdf_shd S;
    int x0 = g->clip.x0, y0 = g->clip.y0, x1 = g->clip.x1, y1 = g->clip.y1;
    if (x0 < R->cv->ox) x0 = R->cv->ox; if (y0 < R->cv->oy) y0 = R->cv->oy;
    if (x1 > R->cv->ox + R->cv->w) x1 = R->cv->ox + R->cv->w; if (y1 > R->cv->oy + R->cv->h) y1 = R->cv->oy + R->cv->h;
    uint8_t ops[8]; double pts[16]; rpath p; rp_init(&p, ops, 8, pts, 16);
    pm_t id = pm_ident(); const pm_t* pm = &g->ctm;
    pdf_o* bb = pdf_get(D, pdf_dget(D, sh, "BBox"));
    if (bb && bb->t == PO_ARR && bb->n >= 4) {
        double v[4]; for (int i = 0; i < 4; i++) v[i] = pdf_arr_num(D, bb, (uint32_t)i, 0);
        rp_rect(&p, v[0], v[1], v[2] - v[0], v[3] - v[1]);
        int bx0, by0, bx1, by1;
        if (!pdf_pfad_bereich(R, &p, &g->ctm, 0, &bx0, &by0, &bx1, &by1)) goto ende;
        if (bx0 > x0) x0 = bx0; if (by0 > y0) y0 = by0; if (bx1 < x1) x1 = bx1; if (by1 < y1) y1 = by1;
    } else { rp_rect(&p, x0, y0, x1 - x0, y1 - y0); pm = &id; }
    if (x1 <= x0 || y1 <= y0) goto ende;
    rsrc_fn fn = pdf_shd_init(R, &S, sh, &g->ctm, 0, x0, y0, x1, y1);
    if (!fn) { R->warn |= PW_SHADING; goto ende; }
    rpaint P; pdf_paint_init(R, &P, 0, g->fa); P.fn = fn; P.fud = &S;
    pdf_fill_quelle(R, &p, pm, 0, &P);
ende:
    R->arena_pos = am; pdf_temp_zurueck(&D->mem, tm);
}

/* ───────── Kachelmuster ───────── */
typedef struct {
    const uint32_t* px; int cw, ch; double x0, y0, xs, ys; pm_t inv; int nearest;
} pdf_tile;
static uint32_t pdf_tile_fn(void* ud, int x, int y) {
    const pdf_tile* T = (const pdf_tile*)ud;
    double dx = x + 0.5, dy = y + 0.5, px = T->inv.a * dx + T->inv.c * dy + T->inv.e, py = T->inv.b * dx + T->inv.d * dy + T->inv.f;
    double u = (px - T->x0) / T->xs, v = (py - T->y0) / T->ys;
    u -= pm_floor(u); v -= pm_floor(v);
    double fx = u * T->cw, fy = v * T->ch;
    int cw = T->cw, ch = T->ch;
    if (T->nearest) {
        int ix = (int)fx, iy = (int)fy; if (ix >= cw) ix = cw - 1; if (iy >= ch) iy = ch - 1;
        return T->px[(size_t)iy * cw + ix];
    }
    fx -= 0.5; fy -= 0.5;
    int x0 = (int)pm_floor(fx), y0 = (int)pm_floor(fy);
    int tx = (int)((fx - x0) * 256), ty = (int)((fy - y0) * 256);
    int x1 = x0 + 1, y1 = y0 + 1;
    x0 = ((x0 % cw) + cw) % cw; x1 = ((x1 % cw) + cw) % cw; y0 = ((y0 % ch) + ch) % ch; y1 = ((y1 % ch) + ch) % ch;
    uint32_t p00 = T->px[(size_t)y0 * cw + x0], p10 = T->px[(size_t)y0 * cw + x1], p01 = T->px[(size_t)y1 * cw + x0], p11 = T->px[(size_t)y1 * cw + x1];
    uint64_t w00 = (uint64_t)((256 - tx) * (256 - ty)), w10 = (uint64_t)(tx * (256 - ty)), w01 = (uint64_t)((256 - tx) * ty), w11 = (uint64_t)(tx * ty);
    uint64_t wa0 = (p00 >> 24) * w00, wa1 = (p10 >> 24) * w10, wa2 = (p01 >> 24) * w01, wa3 = (p11 >> 24) * w11, A = wa0 + wa1 + wa2 + wa3;
    if (A == 0) return 0;
    uint64_t r = (((p00 >> 16) & 255) * wa0 + ((p10 >> 16) & 255) * wa1 + ((p01 >> 16) & 255) * wa2 + ((p11 >> 16) & 255) * wa3) / A;
    uint64_t g = (((p00 >> 8) & 255) * wa0 + ((p10 >> 8) & 255) * wa1 + ((p01 >> 8) & 255) * wa2 + ((p11 >> 8) & 255) * wa3) / A;
    uint64_t b = ((p00 & 255) * wa0 + (p10 & 255) * wa1 + (p01 & 255) * wa2 + (p11 & 255) * wa3) / A;
    return ((uint32_t)(A >> 16) << 24) | ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
}

static int pdf_fill_muster(pdf_rend* R, int stroke, const rpath* p, const pm_t* m, int evenodd, pdf_o* res) {
    pdf_doc* D = R->D; pdf_gs* g = &R->g;
    pdf_o* pat = pdf_get(D, stroke ? g->spat : g->fpat);
    if (!pat || (pat->t != PO_DICT && pat->t != PO_STREAM) || R->tiefe > 8) { R->warn |= PW_MUSTER; return 0; }
    if (pdf_leer_clip(R)) return 1;
    int ptype = (int)pdf_int(pdf_get(D, pdf_dget(D, pat, "PatternType")), 0);
    pm_t pm = pm_ident();
    pdf_o* mo = pdf_get(D, pdf_dget(D, pat, "Matrix"));
    if (mo && mo->t == PO_ARR && mo->n >= 6) { double v[6]; for (int i = 0; i < 6; i++) v[i] = pdf_arr_num(D, mo, (uint32_t)i, 0); pm = pm_make(v[0], v[1], v[2], v[3], v[4], v[5]); }
    pm_t M = pm_mul(pm, R->base);
    size_t am = R->arena_pos; uint8_t* tmk = pdf_temp_marke(&D->mem);
    /* Pfad sichern: das Zellenmalen benutzt denselben Pfadspeicher */
    rpath pcopy;
    {
        uint8_t* cop = (uint8_t*)pdf_ar_alloc(R, (size_t)p->nop + 8); double* cpt = (double*)pdf_ar_alloc(R, sizeof(double) * 2 * (size_t)(p->npt + 1));
        if (!cop || !cpt) { R->arena_pos = am; pdf_temp_zurueck(&D->mem, tmk); return 1; }
        for (int i = 0; i < p->nop; i++) cop[i] = p->op[i];
        for (int i = 0; i < 2 * p->npt; i++) cpt[i] = p->pt[i];
        pcopy = *p; pcopy.op = cop; pcopy.pt = cpt; pcopy.cop = p->nop + 8; pcopy.cpt = p->npt + 1; pcopy.nop = p->nop; pcopy.npt = p->npt;
        p = &pcopy;
    }
    rpaint P; pdf_paint_init(R, &P, 0, stroke ? g->sa : g->fa);
    int rx0, ry0, rx1, ry1;
    double rand_ = stroke ? (g->lw * pm_scale(m) * 2 + 4) : 1;
    if (!pdf_pfad_bereich(R, p, m, rand_, &rx0, &ry0, &rx1, &ry1)) goto ende;
    if (ptype == 2) {
        pdf_shd S;
        pdf_o* sh = pdf_get(D, pdf_dget(D, pat, "Shading"));
        rsrc_fn fn = pdf_shd_init(R, &S, sh, &M, 1, rx0, ry0, rx1, ry1);
        if (!fn) { R->warn |= PW_SHADING; goto ende; }
        P.fn = fn; P.fud = &S;
        if (stroke) pdf_stroke_quelle(R, p, m, &P); else pdf_fill_quelle(R, p, m, evenodd, &P);
    } else if (ptype == 1 && pat->t == PO_STREAM) {
        pdf_o* bb = pdf_get(D, pdf_dget(D, pat, "BBox"));
        double v[4] = { 0, 0, 0, 0 };
        if (!bb || bb->t != PO_ARR || pdf_arr_lies(D, bb, v, 4) < 4) goto ende;
        double bx0 = v[0] < v[2] ? v[0] : v[2], bx1 = v[0] < v[2] ? v[2] : v[0], by0 = v[1] < v[3] ? v[1] : v[3], by1 = v[1] < v[3] ? v[3] : v[1];
        double xs = pdf_zahl(pdf_get(D, pdf_dget(D, pat, "XStep")), bx1 - bx0), ys = pdf_zahl(pdf_get(D, pdf_dget(D, pat, "YStep")), by1 - by0);
        if (xs < 0) xs = -xs; if (ys < 0) ys = -ys;
        if (xs < 1e-6) xs = bx1 - bx0; if (ys < 1e-6) ys = by1 - by0;
        if (xs < 1e-6 || ys < 1e-6) goto ende;
        int paint = (int)pdf_int(pdf_get(D, pdf_dget(D, pat, "PaintType")), 1);
        double sx = pm_sqrt(M.a * M.a + M.b * M.b), sy = pm_sqrt(M.c * M.c + M.d * M.d);
        double cwd = xs * sx, chd = ys * sy;
        double lim = 2048;
        if (cwd > lim) cwd = lim; if (chd > lim) chd = lim;
        int cw = (int)(cwd + 0.5), ch = (int)(chd + 0.5); if (cw < 1) cw = 1; if (ch < 1) ch = 1;
        while ((size_t)cw * (size_t)ch > (1u << 22)) { cw = (cw + 1) / 2; ch = (ch + 1) / 2; }
        double csx = cw / xs, csy = ch / ys;
        uint32_t crgb = paint == 2 ? (stroke ? g->srgb : g->frgb) : 0;
        uint32_t* cell = 0; int fertig = 0;
        size_t cnt = (size_t)cw * (size_t)ch;
        int use_cache = R->pc_px && cnt <= R->pc_cap && !R->pc_busy;
        if (use_cache) {
            if (R->pc_gueltig && R->pc_key == pat && R->pc_w == cw && R->pc_h == ch && R->pc_rgb == crgb && R->pc_sx == csx && R->pc_sy == csy) { cell = R->pc_px; fertig = 1; }
            else { cell = R->pc_px; R->pc_gueltig = 0; }
        } else cell = (uint32_t*)pdf_ar_alloc(R, cnt * 4);
        if (!cell) goto ende;
        if (!fertig) {
            for (size_t i = 0; i < cnt; i++) cell[i] = 0;
            rcanvas cc; cc.px = cell; cc.w = cw; cc.h = ch; cc.ox = 0; cc.oy = 0;
            rcanvas* oldcv = R->cv; pdf_gs saved = R->g; rpath sp = R->path; int scp = R->clip_pending; pm_t stm = R->tm, stlm = R->tlm, sbase = R->base;
            int sps = R->sp, sig = R->ignoriere_farbe, sbusy = R->pc_busy; size_t am2 = R->arena_pos;
            pdf_o* pres = pdf_get(D, pdf_dget(D, pat, "Resources")); if (!pres || pres->t != PO_DICT) pres = res;
            uint8_t* mk = pdf_temp_marke(&D->mem);
            size_t l; const uint8_t* d = pdf_stream_decode(D, pat, &l, 0, 0);
            if (d) {
                int nx = (int)pm_ceil((bx1 - bx0) / xs) - 1; if (nx > 2) nx = 2; if (nx < 0) nx = 0;
                int ny = (int)pm_ceil((by1 - by0) / ys) - 1; if (ny > 2) ny = 2; if (ny < 0) ny = 0;
                R->cv = &cc; R->pc_busy = 1; R->tiefe++;
                for (int jy = -ny; jy <= 0; jy++) for (int ix = -nx; ix <= 0; ix++) {
                    pdf_gs_anfang(R);
                    pm_t cm = pm_make(csx, 0, 0, csy, (-bx0 + ix * xs) * csx, (-by0 + jy * ys) * csy);
                    R->g.ctm = cm; R->base = cm; R->sp = sps; R->clip_pending = 0;
                    R->g.clip.x0 = 0; R->g.clip.y0 = 0; R->g.clip.x1 = cw; R->g.clip.y1 = ch; R->g.clip.mask = 0;
                    R->tm = R->tlm = pm_ident();
                    rp_clear(&R->path);
                    rp_rect(&R->path, bx0, by0, bx1 - bx0, by1 - by0);
                    pdf_clip_pfad(R, &R->path, &cm, 0); rp_clear(&R->path);
                    if (paint == 2) { R->g.frgb = crgb; R->g.srgb = crgb; R->ignoriere_farbe = 1; } else R->ignoriere_farbe = 0;
                    pdf_run(R, d, l, pres);
                    R->arena_pos = am2;
                }
                R->tiefe--;
            }
            pdf_temp_zurueck(&D->mem, mk);
            R->cv = oldcv; R->g = saved; R->path = sp; R->clip_pending = scp; R->tm = stm; R->tlm = stlm; R->base = sbase; R->sp = sps; R->ignoriere_farbe = sig; R->pc_busy = sbusy;
            if (use_cache) { R->pc_key = pat; R->pc_w = cw; R->pc_h = ch; R->pc_rgb = crgb; R->pc_sx = csx; R->pc_sy = csy; R->pc_gueltig = 1; }
        }
        pdf_tile T; T.px = cell; T.cw = cw; T.ch = ch; T.x0 = bx0; T.y0 = by0; T.xs = xs; T.ys = ys;
        if (!pm_inv(&M, &T.inv)) goto ende;
        { double fx = pm_sqrt(T.inv.a * T.inv.a + T.inv.b * T.inv.b) * csx, fy = pm_sqrt(T.inv.c * T.inv.c + T.inv.d * T.inv.d) * csy;
          int achs = (pm_abs(M.b) < 1e-6 && pm_abs(M.c) < 1e-6);
          T.nearest = achs && fx > 0.97 && fx < 1.03 && fy > 0.97 && fy < 1.03; }
        P.fn = pdf_tile_fn; P.fud = &T;
        if (stroke) pdf_stroke_quelle(R, p, m, &P); else pdf_fill_quelle(R, p, m, evenodd, &P);
    } else R->warn |= PW_MUSTER;
ende:
    R->arena_pos = am; pdf_temp_zurueck(&D->mem, tmk);
    return 1;
}
#endif
