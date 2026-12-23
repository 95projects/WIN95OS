/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef NETZLW_H
#define NETZLW_H

#include <stdint.h>

/*
 * Netzlaufwerke verbinden/trennen — gemeinsamer Kern fuer Eingabeaufforderung (netuse) und Fenster (netzlw_ui.c).
 *
 * ziel:
 *   "\\server\freigabe"  oder  "//server/freigabe"   -> SMB (Windows, Samba, NAS), Server = IP oder DNS-Name, optional :Port
 *   "192.168.1.5" oder "192.168.1.5:8095"             -> Win95OS-Ordnerfreigabe (eigenes Protokoll, kein Kennwort)
 *   "https://192.168.1.5[:8095]"                      -> dieselbe, verschluesselt (Fingerabdruck vorher bestaetigt, s. u.)
 * benutzer/kennwort gelten nur fuer SMB; ein leerer Benutzer meldet als Gast/anonym an.
 * Rueckgabe 0 = verbunden, sonst -1 und fehler enthaelt einen Satz (nichts davon wird still verschluckt).
 */
int  netzlw_verbinden(char buchstabe, const char* ziel, const char* benutzer, const char* kennwort, char* fehler, int fehler_max);
int  netzlw_trennen(char buchstabe, char* fehler, int fehler_max);

/* Verschluesselte Win95OS-Freigabe (ziel "https://IP[:Port]"): erst den Fingerabdruck der Gegenseite holen und mit den
 * bestaetigten vergleichen; der Nutzer vergleicht ihn mit der Anzeige auf dem anderen Rechner (Dateifreigabe > Details >>)
 * und bestaetigt; danach verbindet netzlw_verbinden() mit diesem Fingerabdruck (eine Abweichung laesst jede Anfrage scheitern). */
#define NETZLW_FP_NEU     1   /* noch nie bestaetigt */
#define NETZLW_FP_BEKANNT 2   /* gleich wie bestaetigt */
#define NETZLW_FP_ANDERS  3   /* anders als beim letzten Mal bestaetigt */
int  netzlw_https_pruefen(const char* ziel, uint8_t fp[32], char* fehler, int fehler_max);   /* -1 Fehler, sonst NETZLW_FP_* */
int  netzlw_https_bestaetigen(const char* ziel, const uint8_t fp[32]);

/* Text zum Anzeigen: "\\server\freigabe" bei SMB, sonst "IP:Port". 0 = kein Netzlaufwerk. */
int  netzlw_beschreibung(char buchstabe, char* aus, int max);

/* Alle Netzlaufwerk-Buchstaben (ohne abschliessende 0 gezaehlt); Rueckgabe = Anzahl */
int  netzlw_liste(char* buchstaben, int max);

#endif
