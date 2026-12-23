/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef SVGFX_H
#define SVGFX_H

#include <stdint.h>
#include "vg.h"

/*
 * Win95OS - SVG-Filtergrundbausteine (svgfx.c): reine Pixelfunktionen auf vormultipliziertem ARGB (0xAARRGGBB).
 * svg.c liest die <filter>-Elemente und ruft diese Bausteine auf (feGaussianBlur, feOffset, feColorMatrix, feComponentTransfer,
 * feComposite, feBlend, feMorphology, feDisplacementMap, feConvolveMatrix, feTurbulence, feTile, feFlood, Beleuchtung).
 * Alles in Festkomma (der Kernel baut ohne SSE).
 */
struct fx { int w, h; uint32_t* p; uint64_t seiten; };

struct fx* fx_neu(int w, int h);                         /* transparent; 0 bei zu wenig Speicher */
struct fx* fx_kopie(const struct fx* a);
void fx_frei(struct fx* f);

void fx_nach_linear(struct fx* f);                       /* sRGB -> linearRGB (auf unvormultiplizierten Farben) */
void fx_nach_srgb(struct fx* f);
uint32_t fx_farbe_linear(uint32_t argb_vormult);         /* einzelne Farbe sRGB -> linear (vormultipliziert) */

void fx_weich(struct fx* f, vgf sx, vgf sy);             /* Gauss'scher Weichzeichner, Standardabweichung in Pixeln */
struct fx* fx_versatz(const struct fx* a, int dx, int dy);
void fx_farbmatrix(struct fx* f, const vgf m[20]);       /* 4x5, Zeilen R,G,B,A; Versatz in 0..1 */
void fx_uebertragung(struct fx* f, const uint8_t lut[4][256]);   /* R,G,B,A */
void fx_decke(struct fx* f, int alphamaske);             /* alphamaske=1: nur Alpha behalten (SourceAlpha) */

enum { FXC_OVER = 0, FXC_IN, FXC_OUT, FXC_ATOP, FXC_XOR, FXC_ARITH };
struct fx* fx_komposit(const struct fx* a, const struct fx* b, int op, vgf k1, vgf k2, vgf k3, vgf k4);   /* a = in, b = in2 */
enum { FXB_NORMAL = 0, FXB_MULTIPLY, FXB_SCREEN, FXB_DARKEN, FXB_LIGHTEN, FXB_DIFFERENCE, FXB_EXCLUSION, FXB_OVERLAY, FXB_HARDLIGHT };
struct fx* fx_mischen(const struct fx* a, const struct fx* b, int modus);   /* a liegt ueber b */
struct fx* fx_morph(const struct fx* a, int rx, int ry, int dilate);
struct fx* fx_verschieben(const struct fx* a, const struct fx* map, vgf sx, vgf sy, int xk, int yk);   /* Kanaele 0=R 1=G 2=B 3=A */
struct fx* fx_faltung(const struct fx* a, int ox, int oy, const vgf* kern, vgf teiler, vgf bias, int tx, int ty, int rand, int alpha_behalten);   /* rand 0 duplicate, 1 wrap, 2 none */
void fx_kachel(struct fx* f, const struct fx* a, int x0, int y0, int w, int h);   /* Ausschnitt (x0,y0,w,h) von a kachelartig in f */
void fx_fuellen(struct fx* f, uint32_t argb_vormult);
void fx_beschneiden(struct fx* f, int x0, int y0, int x1, int y1);                /* ausserhalb transparent */
/* Turbulenz: Pixel (x,y) liegt bei Benutzerraum m * (x+ox, y+oy); bfx,bfy Grundfrequenz */
void fx_turbulenz(struct fx* f, const struct vg_matrix* geraet_zu_benutzer, int ox, int oy, vgf bfx, vgf bfy, int oktaven, int seed, int fraktal);
/* Beleuchtung: Hoehe = Alpha * flaeche; art 0 diffus, 1 spiegelnd; Licht: 0 fern, 1 Punkt, 2 Scheinwerfer */
struct fx_licht {
    int art; vgf azim, elev;               /* fern (Bogenmass) */
    vgf x, y, z, px, py, pz, ex;            /* Punkt/Scheinwerfer: Ort, Ziel, Exponent (bereits in Pixeln) */
    vgf kegel;                              /* limitingConeAngle als cos, 0 = aus */
};
struct fx* fx_beleuchtung(const struct fx* a, const struct fx_licht* l, int spiegel, vgf flaeche, vgf konst, vgf expo, vgf dsx, vgf dsy, uint32_t farbe);

#endif
