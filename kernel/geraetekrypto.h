/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef GERAETEKRYPTO_H
#define GERAETEKRYPTO_H
#include <stdint.h>

/*
 * Geraeteverschluesselung (Kernel-Anbindung zu gkcore.h): Laufwerksverzeichnis, durchsichtiges Ver-/Entschluesseln
 * im Plattenzugriff (ata.c) und der Umwandel-Auftrag (laeuft in kleinen Stuecken aus der Hauptschleife).
 * Bedienung: Festplatten > Verschluesselung (kernel/gk_ui.c).
 */

extern int gk_aktiv;     /* Anzahl bekannter verschluesselter Laufwerke (0 = Zugriffe laufen unveraendert durch) */
void gk_nach_lesen(int drive, uint64_t lba, uint32_t count, void* buf);
int  gk_vor_schreiben(int drive, uint64_t lba, uint32_t count, const void* buf);

enum { GK_ST_NORMAL = 0, GK_ST_GESPERRT, GK_ST_OFFEN, GK_ST_VERSCHL_UNTERBR, GK_ST_ENTSCHL_UNTERBR, GK_ST_LAEUFT };
struct gk_status { int code; int prozent; };

/* Status einer Partition (liest den Kopf, merkt sich verschluesselte Laufwerke). */
struct gk_status gk_k_status(int drive, uint32_t start, uint64_t sektoren);

/* Aktionen. Rueckgabe 0 = ok, sonst GK_E_* (gkcore.h). Geheimnisse: Kennwort-Text, Wiederherstellungstext, Schluesseldatei-Inhalt. */
int  gk_k_einrichten(int drive, uint32_t start, uint64_t sektoren, const char* kennwort, const uint8_t* dateigeheimnis, char wieder_text[56]);
int  gk_k_job_starten(int drive, uint32_t start);                       /* Verschluesseln beginnen/fortsetzen (Schluessel offen) */
int  gk_k_entsperren_kennwort(int drive, uint32_t start, uint64_t sektoren, const char* kennwort);
int  gk_k_entsperren_wieder(int drive, uint32_t start, uint64_t sektoren, const char* text);
int  gk_k_entsperren_datei(int drive, uint32_t start, uint64_t sektoren, const uint8_t* inhalt, uint32_t n);
void gk_k_sperren(int drive, uint32_t start);                           /* Schluessel aus dem Speicher loeschen */
int  gk_k_entschluesseln(int drive, uint32_t start);                    /* Entschluesseln beginnen/fortsetzen */
int  gk_k_kennwort_aendern(int drive, uint32_t start, const char* kennwort);
int  gk_k_wieder_neu(int drive, uint32_t start, char wieder_text[56]);
int  gk_k_datei_setzen(int drive, uint32_t start, const uint8_t* geheimnis);   /* 0 = entfernen */
int  gk_k_abbrechen_einrichten(int drive, uint32_t start);              /* Einrichten zuruecknehmen (nur solange noch nichts umgewandelt ist) */
void gk_k_vergessen(int drive, uint32_t start, uint64_t sektoren);      /* vor Formatieren: Kopf entfernen, Eintrag loeschen */
void gk_datei_hash(const uint8_t* d, uint32_t n, uint8_t out[32]);

/* Umwandel-Auftrag */
int  gk_job_aktiv(void);
void gk_job_anhalten(void);
int  gk_job_fortschritt(int* prozent, int* verschluesseln);
int  gk_job_fehler(void);                                                /* 0 = keiner */
int  gk_job_ist(int drive, uint32_t start);
void geraetekrypto_tick(void);

/* Oberflaeche (gk_ui.c) */
struct dp_platte;
void gk_ui_open(const struct dp_platte* p, uint64_t start, uint64_t ende);
void gk_ui_tick(void);
void gk_ui_tresor(void);          /* Festplatten > Tresor...: anlegen oder entsperren */
void gk_ui_tresor_start(void);    /* Hauptschleife: einmalig nach dem Start, falls ein Tresor existiert */
int  gk_zufall_aussen(void* buf, int n);

#endif
