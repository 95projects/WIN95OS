/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef DL_H
#define DL_H
#include <stdint.h>

/*
 * Datei-Download des Browsers (dl.c).
 *
 * Erkennung: dl_ist_datei() ist der Download-Pruefer der Seiten-Task (http_pruefer_setzen): Content-Disposition "attachment" oder ein Inhaltstyp,
 * den der Browser nicht selbst darstellt (Archive, Disk-Abbilder, Programme ...) -> Datei statt Seite.
 * Ablauf: Der Browser zeigt "Speichern unter", dann streamt ein eigener Task (eigener HTTP-Kontext, die Seite bleibt bedienbar) die Datei in
 * Stuecken auf die Platte: ohne Groessengrenze im Arbeitsspeicher, 64-Bit-Laengen. Dateien ueber 2 GB (2^31 Byte) werden in Teile zu je 2 GB
 * geschnitten: NAME.001, NAME.002 ... (zusammensetzen: Teile in dieser Reihenfolge hintereinanderhaengen). Bricht die Verbindung ab, setzt der
 * Task per "Range" fort (bis zu 8 Versuche ohne Fortschritt).
 */

#ifndef DL_TEIL_BYTES
#define DL_TEIL_BYTES (1ull << 31)           /* Teilgroesse: 2 GB */
#endif

int  dl_ist_datei(int status, const char* kopf_roh);                          /* Download-Pruefer (1 = Datei) */
void dl_name_ermitteln(const char* kopf_roh, const char* url, char* out, int max);   /* Vorschlag fuer den Dateinamen */
uint64_t dl_laenge_aus_kopf(const char* kopf_roh);                            /* Content-Length, 0 = unbekannt */

int  dl_starten(const char* url, const char* pfad, uint64_t erwartet);        /* 0 = gestartet, -1 = laeuft schon, -2 = kein Speicher/Task */
int  dl_ist_pdf(void);                                                        /* der letzte Pruefer-Aufruf sah eine PDF-Antwort (ohne attachment) */
int  dl_starten_oeffnen(const char* url, const char* pfad, uint64_t erwartet); /* wie dl_starten; nach Erfolg meldet dl_oeffnen_bereit() die Datei */
int  dl_oeffnen_bereit(char* pfad, int pmax, char* name, int nmax);            /* 1 = ein Download mit Oeffnen-Wunsch ist fertig (einmalig) */
int  dl_aktiv(void);
void dl_abbrechen(void);
const char* dl_text(void);                                                    /* Statuszeile: Fortschritt oder letztes Ergebnis ("" = nichts) */
const char* dl_details(void);                                                 /* technische Angaben ("Details >>") */
unsigned dl_version(void);                                                    /* zaehlt hoch, wenn sich Text oder Zustand aenderten */
void dl_meldung_loeschen(void);                                               /* Ergebnismeldung ausblenden (nicht waehrend eines Downloads) */
void dl_groesse_text(uint64_t b, char* out, int max);                         /* "4,70 GB" */

#endif
