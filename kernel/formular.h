/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef FORMULAR_H
#define FORMULAR_H

#include <stdint.h>
#include "html.h"

/*
 * Formularelemente im Browser: <input> (text, search, email, url, tel, password, number,
 * checkbox, radio, submit, button, reset, hidden), <textarea>, <select>, <button>.
 *
 * Bewusste Grenzen: Die Groesse kommt aus size/cols/rows und dem Inhalt, nicht aus CSS
 * (width/height werden ignoriert). <select> wird nicht als aufklappbare Liste, sondern als Feld
 * gezeigt, das per Klick (naechste Option) bzw. Pfeiltasten (Hoch/Runter) umschaltet.
 * Kein JavaScript: Seiten, die ihre Formulare erst per Skript aufbauen oder absenden, bleiben leer.
 */

/* 1, wenn knoten ein darzustellendes Steuerelement ist (input ausser hidden, textarea, select, button) */
int form_ist_steuerelement(struct dom_node* knoten);
/* 1, wenn Text getippt wird (input text/password/..., textarea): Zeiger wird zum I-Balken */
int form_ist_texteingabe(struct dom_node* knoten);
/* 1 bei Datums-/Zeitfeldern (Auswahlknopf rechts; form_klick liefert 4, wenn der Knopf getroffen wurde) */
int form_ist_datumsfeld(struct dom_node* knoten);

/* Zustand anlegen (aus den Attributen) und Groesse der INHALTSBOX bestimmen (Schrift aus dem Stil).
 * max_breite = verfuegbare Zeilenbreite. */
void form_groesse(struct dom_node* knoten, int max_breite, int* w, int* h);

/* Zeichnet den Inhalt des Steuerelements (Text, Haken, Beschriftung, Fokusring) in die Inhaltsbox
 * (cx,cy,cw,ch) des Puffers. Hintergrund und Rahmen malt der Painter aus dem Stil. */
struct canvas;
void form_zeichnen(struct dom_node* knoten, struct canvas* cv, int32_t cx, int32_t cy, int32_t cw, int32_t ch);

/* Steuerelement unter dem Punkt (Layout-Koordinaten), sonst 0 */
struct dom_node* form_treffer(struct dom_node* wurzel, int32_t x, int32_t y);

/* Fokus */
extern struct dom_node* form_fokus;
void form_fokus_setzen(struct dom_node* knoten);

/* Taste an das fokussierte Feld. Rueckgabe: 0 = nichts, 1 = geaendert (neu zeichnen),
 * 2 = Absenden angefordert (Eingabetaste in einzeiligem Feld). */
int form_befehl(struct dom_node* n, int k);   /* Menuebefehl 'a','c','x','v' wie Strg+Taste */
int form_taste(struct dom_node* knoten, int c);
/* Unicode-Eingabe/IME: UTF-8-Text an der Schreibmarke einfuegen (1 = ok); Textfeld? */
int form_text_einfuegen(struct dom_node* n, const char* utf8);
int form_ist_textfeld(struct dom_node* n);

/* Klick auf das Steuerelement. Rueckgabe: 0 = nichts, 1 = neu zeichnen, 2 = Absenden angefordert */
/* Maus bei gedrueckter Taste ueber/ausserhalb des Feldes: Markierung erweitern (1 = geaendert) */
int form_ziehen(struct dom_node* knoten, int32_t lokal_x, int32_t lokal_y);
int form_klick(struct dom_node* knoten, int32_t lokal_x, int32_t lokal_y);

/* Naechstes/vorheriges fokussierbares Steuerelement (Tabulator) */
struct dom_node* form_naechstes(struct dom_node* wurzel, struct dom_node* von, int rueckwaerts);

/* Umgebendes <form> oder 0 */
struct dom_node* form_formular_von(struct dom_node* knoten);

/* Daten des Formulars als "name=wert&..." (URL-kodiert, Umlaute als UTF-8) nach out. ausloeser =
 * der gedrueckte Absenden-Knopf (oder 0). Rueckgabe: Laenge. */
int form_daten_sammeln(struct dom_node* formular, struct dom_node* ausloeser, char* out, int max);

/* Formular zuruecksetzen (type=reset) */
void form_zuruecksetzen(struct dom_node* formular);

/* 1, wenn Absenden-Knopf (submit, <button> ohne type=button/reset, Bild) */
int form_ist_absenden(struct dom_node* knoten);

/* Zugriff fuer JavaScript (js_dom.c): Zustand eines Felds lesen/schreiben */
int form_ist_feld(struct dom_node* n);
const char* form_wert_lesen(struct dom_node* n);              /* 0 = kein Feld */
int form_wert_schreiben(struct dom_node* n, const char* v);   /* 1 = gesetzt */
int form_nutzer_geaendert(struct dom_node* n);   /* Wert wurde vom Nutzer getippt (minlength) */
int form_haken_lesen(struct dom_node* n);
void form_haken_schreiben(struct dom_node* n, int v);
int form_auswahl_lesen(struct dom_node* n);
void form_auswahl_schreiben(struct dom_node* n, int i);

#endif
