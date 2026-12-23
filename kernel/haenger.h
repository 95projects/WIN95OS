/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef HAENGER_H
#define HAENGER_H
/*
 * Haenger-Diagnose: misst, wie lange die Hauptschleife zwischen zwei Marken braucht.
 * Rein beobachtend; sagt dem Nutzer ehrlich, WO die Zeit blieb (z.B. "wm_handle_mouse: 5200 ms"),
 * damit ein "friert 5 Sekunden ein" einer Stelle zugeordnet werden kann. Sichtbar im Geraete-Manager
 * unter Ansicht > Details.
 */
extern const char* volatile g_haenger_letzte_marke;   /* zuletzt FERTIG gemeldete Marke: die Schleife steckt im Abschnitt DANACH */
#define HAENGER_RING 8
void haenger_marke(const char* name);         /* Zeit seit der vorigen Marke wird DIESER Marke zugeschrieben */
void haenger_schleife_beginn(void);           /* Schleifenanfang: setzt nur den Bezugspunkt */
int  haenger_anzahl(void);                    /* Stockungen >= 200 ms insgesamt */
int  haenger_ring_anzahl(void);               /* gespeicherte (juengste) Eintraege */
const char* haenger_ring_name(int i);         /* i = 0 -> juengster */
unsigned    haenger_ring_ms(int i);
const char* haenger_max_name(void);
unsigned    haenger_max_ms(void);
void        haenger_max_zuruecksetzen(void);          /* Ressourcenmonitor: Messwerte zuruecksetzen */
int  haenger_profil(unsigned* durchlaeufe_pro_s, unsigned* aktiv_prozent);   /* Lastprofil der Hauptschleife (2-s-Fenster), 0 = noch keins */
int  haenger_profil_top(int i, const char** name, unsigned* us_pro_s);      /* i-groesster Posten, Mikrosekunden je Sekunde */
unsigned haenger_profil_nummer(void);   /* zaehlt bei jedem neuen 2-s-Schnappschuss hoch */
#endif
