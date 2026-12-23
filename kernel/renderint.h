/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef RENDERINT_H
#define RENDERINT_H

/* Zeichenwerkzeuge des Painters (render_gfx.c). Alle Koordinaten sind Puffer-Koordinaten, Farben 0xAARRGGBB. */

#include <stdint.h>
#include "text.h"
#include "style.h"

/* Waagerechte Linie [x0,x1) mit Farbe c (Alpha aus c, zusaetzlich a_mul 0..255), geklemmt auf den Zeichenbereich */
void gx_span(struct canvas* cv, int y, int x0, int x1, uint32_t c, int a);
void gx_rect(struct canvas* cv, int x0, int y0, int x1, int y1, uint32_t c);

/* Eckenradien (Pixel) einer Box w*h aus dem Stil; Rueckgabe 1, wenn mindestens eine Ecke rund ist */
int  gx_radien(const struct style* st, int w, int h, int r[4]);
/* Abdeckung (0..255) der abgerundeten Box w*h am Pixel (px,py) relativ zur Box */
int  gx_cov(int w, int h, const int* r, int px, int py);
/* Abgerundetes Rechteck fuellen */
void gx_rrect(struct canvas* cv, int x, int y, int w, int h, const int* r, uint32_t c);
/* Rahmen mit den Breiten bw (oben, rechts, unten, links); Farben/Arten aus st */
void gx_rahmen(struct canvas* cv, const struct style* st, int x, int y, int w, int h, const int* r, const int* bw);
/* box-shadow: aussen (vor dem Hintergrund) bzw. innen (nach dem Hintergrund) */
void gx_schatten_aussen(struct canvas* cv, const struct style* st, int x, int y, int w, int h, const int* r);
void gx_schatten_innen(struct canvas* cv, const struct style* st, int x, int y, int w, int h, const int* r);
/* Farbverlauf aus background-image; Rueckgabe 1, wenn etwas gezeichnet wurde */
int  gx_verlauf(struct canvas* cv, const struct style* st, int x, int y, int w, int h, const int* r);
/* Kreisscheibe/Ring (Mitte in 1/4 Pixel), fuer Aufzaehlungszeichen */
void gx_kreis(struct canvas* cv, int cx4, int cy4, int rad4, int ring4, uint32_t c);

uint32_t gx_dunkler(uint32_t c, int pct);
long gx_isqrt(long v);

#endif
