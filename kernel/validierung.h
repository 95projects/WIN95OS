/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef VALIDIERUNG_H
#define VALIDIERUNG_H
#include "html.h"
/* Formularvalidierung (Constraint Validation, Nov 2026): ValidityState-Flags und Meldungstexte fuer input/select/textarea. */
enum {
    VAL_FEHLT = 1, VAL_TYP = 2, VAL_MUSTER = 4, VAL_ZULANG = 8, VAL_ZUKURZ = 16, VAL_UNTER = 32, VAL_UEBER = 64,
    VAL_SCHRITT = 128, VAL_EINGABE = 256, VAL_EIGEN = 512
};
/* Wird das Feld ueberhaupt geprueft (willValidate)? */
int val_pruefbar(struct dom_node* n);
/* Flags (0 = gueltig); msg = Meldung (UTF-8, schon uebersetzt) oder leer */
unsigned val_flags(struct dom_node* n, char* msg, int max);
/* Bereichsfragen fuer :in-range / :out-of-range (0 = nicht zutreffend/kein Bereich) */
int val_hat_bereich(struct dom_node* n);
/* Alle Felder des Formulars pruefen: Anzahl ungueltiger Felder; liste (max Eintraege) in Dokumentreihenfolge */
int val_formular(struct dom_node* form, struct dom_node* ausloeser, struct dom_node** liste, int max);
/* Pfeiltaste im Zahl-/Datums-/Zeitfeld: Wert um einen Schritt aendern (dir = +1/-1). 1 = neuer Wert in out */
int val_schritt(struct dom_node* n, int dir, char* out, int max);
/* Heutiges Datum / jetzige Zeit (Uhr des Rechners) als Wert fuer den Typ ("date", "time", ...); 1 = ok */
int val_jetzt(const char* typ, char* out, int max);
/* 1 bei type=date/month/week/time/datetime-local */
int val_ist_zeittyp(struct dom_node* n);
/* Kalender (browser.c) */
void val_monat_info(int y, int m, int* erster_wochentag, int* tage);
void val_format(const char* typ, int y, int m, int d, int hh, int mi, char* out);
int val_zerlegen(const char* typ, const char* v, int* y, int* m, int* d, int* hh, int* mi);
/* Eigene Meldung (setCustomValidity) steht im Attribut data-w95-cv */
/* Muster-Pruefung (Regulaerer Ausdruck, vom JS-Teil geliefert): 1 passt, 0 passt nicht, -1 unbrauchbar */
extern int (*val_muster_fn)(const char* muster, const char* wert);
#endif
