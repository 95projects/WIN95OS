/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef CANVAS_H
#define CANVAS_H
/*
 * <canvas> 2D-Zeichenflaeche: Bruecke zwischen JavaScript (qjs_dom.c, Objekt D.cv) und dem Vektorkern (vg.h).
 * Alle Zahlen kommen als 16.16-Festkomma (vgf); ganze Zahlen ebenfalls (a[i] >> 16).
 * Die Operationsnamen stehen in CV_OPLIST; qjs_dom.c stellt sie dem Vorspann als D.cvop.<name> bereit.
 */
#include <stdint.h>

struct dom_node;
struct vg_pfad;

#define CV_OPLIST(X) \
    X(init) X(resize) X(groesse) \
    X(fillcol) X(strokecol) X(fillsrc) X(strokesrc) \
    X(q_lin) X(q_rad) X(q_kegel) X(q_stopp) X(q_muster) \
    X(linew) X(cap) X(join) X(miter) X(dash) X(dashoff) X(alpha) X(comp) X(font) X(align) X(baseline) X(smooth) X(shadowcol) X(shadowblur) X(shadowoff) X(filter) \
    X(save) X(restore) X(reset) X(translate) X(scale) X(rotate) X(transform) X(settransform) X(gettransform) \
    X(begin) X(move) X(lineto) X(bezier) X(quad) X(arc) X(ellipse) X(arcto) X(rect) X(rrect) X(close) X(svgpfad) X(addpfad) \
    X(fill) X(stroke) X(clip) X(inpfad) \
    X(fillrect) X(strokerect) X(clearrect) X(filltext) X(stroketext) X(messen) \
    X(drawimg) X(getimg) X(putimg) X(pnew) X(png) X(farbe)

enum {
#define X(n) CV_##n,
    CV_OPLIST(X)
#undef X
    CV_ANZ
};

/* Rueckgabe: ganze Zahl (meist 1 = ok, 0 = Fehler/ungueltig; Abfragen: Wert in res[]).
 * ziel: Pfad eines Path2D (Benutzerraum) oder 0 = laufender Pfad des Kontexts. */
long cv_op(struct dom_node* n, struct vg_pfad* ziel, int op, const int* a, int na, const char* s,
           struct dom_node* quelle, const void* buf, unsigned buflen, void* aus, unsigned auslen, int* res);
/* Path2D */
struct vg_pfad* cv_pfad_neu(void);
void cv_pfad_frei(struct vg_pfad* p);
/* PNG der Flaeche (Puffer mit cv_frei freigeben), 0 = keine Flaeche */
uint8_t* cv_png(struct dom_node* n, uint32_t* len);
void cv_frei(void* p);
/* Freigeben (html_baum_freigeben) */
void cv_knoten_frei(struct dom_node* n);
/* 1, wenn seit dem letzten Aufruf auf eine Flaeche gemalt wurde (setzt zurueck) */
int cv_neu_gemalt(void);
int cv_neu_gemalt_liste(struct dom_node** out, int max);   /* auf welche <canvas> gemalt wurde: Anzahl, 0 = nichts, -1 = unbekannt/zu viele (ganz neu zeichnen); setzt zurueck */
/* Flaeche eines Knotens fuer den Painter: Pixel (vormultipliziertes ARGB), Breite, Hoehe; 0 = keine */
const uint32_t* cv_pixel(const struct dom_node* n, int* w, int* h);
#endif
