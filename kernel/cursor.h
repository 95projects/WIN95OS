/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef CURSOR_HDR_H
#define CURSOR_HDR_H

#include <stdint.h>

/*
 * Maus-Cursor Rendering
 *
 * Software-Sprite: speichert den Hintergrund unter dem Cursor,
 * zeichnet den Cursor, und stellt beim Bewegen den Hintergrund wieder her.
 *
 * Win95-Standard-Cursor: weißer Pfeil mit schwarzem Rand.
 *
 * Zusaetzlich vier Groessenaenderungs-Formen (Doppelpfeile fuer
 * horizontal/vertikal/beide Diagonalen) — genau wie im echten
 * Windows: sobald die Maus ueber einem ziehbaren Fensterrand steht,
 * zeigt der Cursor SOFORT, in welche Richtung sich das Fenster
 * ziehen liesse, noch bevor man klickt. Wird von wm.c gesetzt,
 * abhaengig vom aktuellen Hit-Test (siehe cursor_form_setzen()).
 */

#define CURSOR_EIGEN 98        /* Zeigerbild aus CSS cursor: url(), siehe cursor_eigen_setzen() */
#define CURSOR_UNSICHTBAR 99   /* nur intern: Zeiger ausblenden (Linux-Programme zeichnen ihren eigenen) */
enum cursor_form {
    CURSOR_PFEIL = 0,
    CURSOR_GROESSE_H,       /* links-rechts, fuer Ost-/West-Rand */
    CURSOR_GROESSE_V,       /* oben-unten, fuer Nord-/Sued-Rand */
    CURSOR_GROESSE_NWSE,    /* Nordwest-Suedost-Diagonale */
    CURSOR_GROESSE_NESW,    /* Nordost-Suedwest-Diagonale */
    CURSOR_HILFE,           /* Pfeil mit Fragezeichen */
    CURSOR_ARBEIT,          /* Pfeil mit Sanduhr (arbeitet im Hintergrund) */
    CURSOR_WARTEN,          /* Sanduhr */
    CURSOR_FADENKREUZ,
    CURSOR_TEXT,            /* Textcursor (I-Balken) */
    CURSOR_VERBOTEN,        /* nicht verfuegbar */
    CURSOR_VERSCHIEBEN,     /* Vierfachpfeil */
    CURSOR_ALTERNATIV,      /* Pfeil nach oben (alternative Auswahl) */
    CURSOR_HAND,            /* Verweis-Hand */
    CURSOR_ANZ
};

/* Name der Form fuer Oberflaechen (Maus-Fenster) */
const char* cursor_form_name(enum cursor_form f);
/* Form samt Zeigergroesse faktor in ein Feld (x,y,w,h) zeichnen, ohne Schatten und ohne den Zeiger selbst zu beruehren */
void cursor_vorschau(int32_t x, int32_t y, int32_t w, int32_t h, enum cursor_form f, int faktor);
/* Hoechster Abstand, um den ein Zeiger ueber seinem Hotspot nach oben ragen kann (fuer das Auffrischen der Zeilen) */
uint32_t cursor_max_hotspot(void);

void cursor_init(void);
void cursor_draw(int32_t x, int32_t y);
void cursor_hide(void);

/* Zuletzt gezeichnete Position (VOR dem naechsten cursor_draw()) und
 * die groesstmoegliche Sprite-Hoehe -- fuer die Hauptschleife
 * (kernel.c), um bei reiner Mausbewegung nur den tatsaechlich
 * betroffenen Zeilenbereich zu praesentieren (fb_present_rect())
 * statt bei jeder Mausbewegung den kompletten Bildschirm zu kopieren.
 * Siehe framebuffer.c / console.c fuer denselben Trick beim Boot-Log —
 * hier aus demselben Grund: auf echter Hardware ist eine volle
 * 3-MB-VRAM-Kopie pro Mausbewegung sichtbar traege (gemeldet als
 * "~3 Sekunden Reaktionszeit"). */
void cursor_letzte_pos(int32_t* x, int32_t* y);
uint32_t cursor_max_sprite_hoehe(void);

/* Welche Form der Cursor beim naechsten cursor_draw() zeigt — wird
 * NICHT sofort neu gezeichnet, nur vorgemerkt (wm.c ruft ohnehin
 * gleich danach cursor_draw() fuer die aktuelle Mausposition auf). */
int  cursor_form_geaendert(void);   /* 1, wenn die gesetzte Form von der zuletzt gezeichneten abweicht */
void cursor_form_setzen(enum cursor_form form);
/* Eigenes Zeigerbild (ARGB, w,h <= 32, Hotspot hx,hy); wirkt, wenn cursor_form_setzen(CURSOR_EIGEN) gesetzt ist. Die Pixel werden kopiert. */
void cursor_eigen_setzen(const uint32_t* argb, int w, int h, int hx, int hy);

/* Zeigergroesse: Vergroesserungsfaktor 1 (Normal) bis CURSOR_SKALA_MAX; jedes Pixel des Zeigers wird ein Block aus faktor x faktor Pixeln.
 * Aenderungen gelten ab dem naechsten cursor_draw(); der alte Zeiger wird mit seiner damaligen Groesse entfernt. */
#define CURSOR_SKALA_MAX 16
#define CURSOR_SCHATTEN_MAX 12   /* groesster Schattenversatz in Pixeln */
void cursor_schatten_setzen(int an);   /* Zeigerschatten ein/aus (Vorgabe: ein) */
int  cursor_schatten_lesen(void);
void cursor_groesse_setzen(int faktor);
int  cursor_groesse_lesen(void);

#endif /* CURSOR_HDR_H */
