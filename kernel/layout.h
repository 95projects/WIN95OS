/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef LAYOUT_H
#define LAYOUT_H

#include "html.h"
#include "css.h"

/*
 * Layout-Engine des Browsers.
 *
 * Berechnet fuer den ganzen Baum den Stil (css.c, inkl. ::before/::after) und danach die Boxen:
 * Block- und Inline-Fluss mit Seitenabstaenden, Floats, relative/absolute/fixe Positionierung, Flexbox,
 * Gitter (grid), Tabellen, ersetzte Elemente (Bilder, Videos, Steuerelemente), Mindest-/Hoechstbreiten.
 * Ergebnis je Knoten: x/y/w/h (Rahmenbox, Dokumentkoordinaten), Textfragmente (Textknoten), ibox (Inline-
 * Elemente mit Hintergrund/Rahmen). Mehrspaltensatz (layout_spalten.c); position:sticky wird beim Zeichnen angewandt (render.c). Nicht unterstuetzt: Schriftarten.
 */

/* Fuehrt Stil- und Layout-Durchlauf aus. breite = Breite des sichtbaren Bereichs (ohne Bildlaufleiste).
 * Gibt die Hoehe des Dokuments zurueck. start_x/start_y werden nicht mehr benutzt (immer 0). */
int layout_ausfuehren(struct dom_node* wurzel, int start_x, int start_y, int breite,
                      struct css_stylesheet* sheet);

/* Wie layout_ausfuehren, mit Hoehe des sichtbaren Bereichs (fuer vh, height:100%, position:fixed) */
int layout_ausfuehren_vh(struct dom_node* wurzel, int breite, int hoehe, struct css_stylesheet* sheet);

/* Hoehe des sichtbaren Bereichs fuer spaetere layout_ausfuehren-Aufrufe */
void layout_viewport_hoehe_setzen(int h);

/* Ausdehnung des Dokuments nach dem letzten Layout (fuer waagerechten und senkrechten Bildlauf) */
int layout_generation(void);   /* zaehlt jedes Layout (zum Zwischenspeichern der Zeichnung) */
int layout_breite(void);
int layout_hoehe(void);

/* :hover/:active/:focus OHNE neues Layout der ganzen Seite: nur die betroffenen Elemente neu gestalten.
 * alt/neu je {hover, active, focus}. Reine Farb-/Zeichenaenderungen werden direkt uebernommen, ausserhalb des Flusses
 * liegende Kaesten (Aufklappmenues, Kurzinfos) einzeln neu gelegt.
 * Rueckgabe: Bit 1 = neu zeichnen, Bit 2 = etwas braucht ein Layout der ganzen Seite (Elemente stehen dann in offen). */
int layout_zustand(struct dom_node* wurzel, struct css_stylesheet* sheet, struct dom_node* const alt[3], struct dom_node* const neu[3],
                   struct dom_node** offen, int* noffen, int max);
/* weicht der Stil eines dieser Elemente noch so ab, dass ein ganzes Layout noetig ist? */
int layout_zustand_offen(struct dom_node* wurzel, struct dom_node* const* offen, int noffen);

#endif /* LAYOUT_H */
