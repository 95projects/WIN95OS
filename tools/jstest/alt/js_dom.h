/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef JS_DOM_H
#define JS_DOM_H

#include "html.h"

/*
 * JavaScript im Browser: bindet die Engine (js.c) an den DOM-Baum (html.h) und die Formularfelder (formular.h).
 * Siehe BROWSER_STATUS.md fuer Umfang und Grenzen. Kurz: Inline-<script> und on...-Attribute laufen, externe Skripte
 * (<script src>) werden NICHT geladen, fetch/XMLHttpRequest gibt es nicht, alert/confirm/prompt zeigen kein Fenster.
 */

extern int jsd_erlaubt;                              /* 1 = JavaScript an (Vorgabe), 0 = aus */

/* Holt den Text eines externen Skripts (<script src>): 0 = nicht verfuegbar. Der Zeiger gilt, bis jsd_start zurueckkehrt. */
extern const char* (*jsd_skript_lader)(const char* src);
void jsd_start(struct dom_node* dokument, const char* url);   /* nach dem Parsen, vor dem Layout: Skripte ausfuehren */
void jsd_ende(void);                                          /* vor dem Freigeben des Baums */
int  jsd_aktiv(void);

/* Ereignis an ein Element (Klick, Eingabe, Taste ...). 1 = Standardaktion wurde vom Skript verhindert. */
int  jsd_ereignis(struct dom_node* el, const char* typ, int taste);
/* Element unter dem Punkt (Layout-Koordinaten) fuer Klick-Ereignisse, sonst Dokument/0 */
struct dom_node* jsd_element_an(struct dom_node* wurzel, int x, int y);
/* Klick hat ein Feld veraendert (Haken, Auswahlpunkt, Liste): input/change ausloesen */
void jsd_feld_geaendert(struct dom_node* feld);
/* Fokus hat gewechselt? Loest blur/focus/change aus. Nach jedem Ereignis des Browsers aufrufen. */
void jsd_fokus_pruefen(struct dom_node* fokus);

int  jsd_tick(unsigned long long ms);                         /* Zeitgeber; 1 = es lief etwas */
int  jsd_veraendert(void);                                    /* DOM seit dem letzten Aufruf geaendert (setzt zurueck) */
const char* jsd_navigation(void);                             /* vom Skript gewuenschte Adresse oder 0 (einmalig) */
struct dom_node* jsd_absenden(void);                          /* vom Skript ausgeloestes Absenden: Formular/Knopf oder 0 (einmalig) */

int  jsd_fehler_anzahl(void);
const char* jsd_meldungen(void);                              /* console.log und Fehler, Zeilen mit \n */

#endif
