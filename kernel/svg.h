/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef SVG_H
#define SVG_H
/*
 * SVG-Darstellung auf dem Vektorkern (vg.h): inline <svg> im Seitenbaum, <img src=...svg>, data:image/svg+xml, CSS-Hintergrund.
 * Umfang und Grenzen: BROWSER_STATUS.md, Abschnitt "SVG".
 */
#include <stdint.h>

struct dom_node;
struct vg_flaeche;
struct browser_bild;

/* Rohdaten sind ein SVG-Dokument? (fuer browserbild_dekodieren) */
int svg_erkennen(const uint8_t* daten, uint32_t n);
/* SVG-Dokument -> Bild (0x00RRGGBB auf Weiss). Groessenwahl wie browserbild_dekodieren. */
struct browser_bild* svg_bild(const uint8_t* daten, uint32_t n, int ziel_w, int ziel_h, int max_w, const char** fehler);
/* Inline-<svg>: vormultipliziertes ARGB in Boxgroesse w x h (zwischengespeichert am Knoten); 0 = nicht darstellbar */
const uint32_t* svg_pixel(struct dom_node* svg, int w, int h, uint32_t farbe, int* sw, int* sh);
void svg_knoten_frei(struct dom_node* n);
int svg_animiert(void);                    /* 1, wenn ein gerade sichtbares <svg> animiert ist (SMIL): Hauptschleife soll neu zeichnen */
int svg_animierte(struct dom_node** out, int max);   /* sichtbare animierte <svg>: Anzahl, -1 = zu viele */
int svg_ereignisse_da(void);               /* 1, wenn ein <svg> Animationen mit Ereignis-begin (click, mouseover ...) enthaelt */
int svg_zeiger(struct dom_node* svg, int px, int py);   /* Zeiger bewegt: svg = <svg> unter dem Zeiger (oder 0); erzeugt mouseover/mouseout, auch beim Verlassen. 1 = Neuzeichnen */
int svg_ereignis(struct dom_node* svg, const char* ereignis, int px, int py);   /* click/mousedown/mouseup/mousemove; px,py in der <svg>-Box; 1 = Animation ausgeloest */
void svg_zeit_setzen(uint32_t ms);          /* nur Tests: feste Animationszeit (0xFFFFFFFF = Uhr) */
#endif
