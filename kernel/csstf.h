/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef CSSTF_H
#define CSSTF_H
#include <stdint.h>
#include "style.h"

/*
 * Zweidimensionale Transformationen in Festkomma (16.16, ohne Gleitkomma). Matrix wie in CSS: x' = a*x + c*y + e, y' = b*x + d*y + f.
 * Perspektivische Abbildung: g/h (28 Nachkommastellen) ergeben w = 1 + g*x + h*y; x' = (a*x + c*y + e) / w, y' = (b*x + d*y + f) / w.
 * Mit g = h = 0 ist es eine reine affine 2D-Abbildung. 3D-Transformationen (rotateX/Y, translateZ, perspective, matrix3d ...) werden in einer
 * 4x4-Matrix (struct mat4) gerechnet und fuer die flache Elementebene auf diese Form projiziert.
 */
struct mat { int32_t a, b, c, d, e, f; int32_t g, h; };
#define TF_GS 28
struct mat4 { int64_t m[16]; };    /* Zeile*4+Spalte, Spaltenvektoren, 28 Nachkommastellen */

#define FP 65536

void tf_einheit(struct mat* m);
void tf_mul(struct mat* r, const struct mat* l, const struct mat* rr);     /* r = l * rr (rr wird zuerst angewandt) */
int  tf_invers(const struct mat* m, struct mat* out);                       /* 0, wenn nicht umkehrbar */
void tf_punkt(const struct mat* m, int64_t x16, int64_t y16, int64_t* ox16, int64_t* oy16);
int  tf_ist_einheit(const struct mat* m);
int  tf_ist_verschiebung(const struct mat* m);                              /* nur e/f */

/* Rohtext einer Funktionsliste in Matrix (Ursprung = 0,0). w/h = Boxgroesse (Prozent), font_px fuer em. 0 bei Fehler (Matrix = Einheit). */
int  tf_liste(const char* s, int w, int h, int font_px, struct mat* m);
/* Gesamtmatrix eines Elements um seinen Ursprung, in Koordinaten relativ zur linken oberen Ecke der Rahmenbox. 0 = keine Transformation. */
int  tf_stil(const struct style* st, int w, int h, struct mat* m);
int  tf_projektiv(const struct mat* m);                                      /* g/h ungleich 0 */
int  tf_punkt_w(const struct mat* m, int64_t x16, int64_t y16, int64_t* ox16, int64_t* oy16);   /* 0, wenn w <= 0 (Punkt hinter der Kamera) */

/* 3D */
int  tf_hat_3d(const struct style* st);                                      /* Transformation braucht die 4x4-Rechnung */
void tf4_einheit(struct mat4* m);
void tf4_mul(struct mat4* r, const struct mat4* l, const struct mat4* q);
void tf4_verschiebung(struct mat4* m, int32_t x16, int32_t y16, int32_t z16);
int  tf4_stil(const struct style* st, int w, int h, struct mat4* m);          /* 0 = keine Transformation */
int  tf4_perspektive(const struct style* pst, int pw, int ph, int dx, int dy, struct mat4* m);   /* Eltern-perspective; (dx,dy) = Elternursprung im Kindrahmen. 0 = keine */
int  tf4_zu_mat(const struct mat4* m4, struct mat* m);                       /* flache Ebene z=0 projizieren; 0 bei Entartung */
int64_t tf4_tiefe(const struct mat4* m4, int64_t x16, int64_t y16);           /* z im Kameraraum (16.16) */
/* Transformation eines Elements einschliesslich perspective des Elternelements (Rahmenkoordinaten). pdx/pdy = Eltern-Ursprung im Kindrahmen */
int  tf_stil_eltern(const struct style* st, const struct style* pst, int w, int h, int pw, int ph, int pdx, int pdy, struct mat* m);

int32_t tf_sin16(int32_t milligrad);
int32_t tf_cos16(int32_t milligrad);
/* Winkel "45deg", "1.5rad", "0.25turn", "100grad" -> Tausendstel Grad; Rueckgabe gelesene Zeichen (0 = kein Winkel) */
int  tf_winkel(const char* s, const char* e, int32_t* mgrad);

#endif
