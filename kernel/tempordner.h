/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef TEMPORDNER_H
#define TEMPORDNER_H
#include <stdint.h>

/*
 * Win95OS - TEMP-Ordner (wie Windows %TEMP%)
 *
 *   C:\TEMP                          Programme fuer alle (alles ausserhalb von C:\BENUTZER)
 *   C:\BENUTZER\<Name>\TEMP(B)       Programme eines Benutzers (Programme(Be), Programme(I_Bx64), ...)
 *
 * Verwendet von: eigenen Programmen (SYS_TEMP_PFAD; w95lib.h: temp_ordner(), temp_datei()), Windows-Programmen (%TEMP%, %TMP%, GetTempPath -> als Z:\...), Batch-Dateien (%TEMP%, %TMP%
 * = C:\TEMP) und den Programmrechten (ein installiertes Programm ohne das Recht Dateien darf seinen TEMP-Ordner
 * benutzen). Linux-Programme behalten /tmp im Linux-Dateisystem (Sockets und Rechte gibt es auf FAT nicht).
 * Geleert wird nur auf Wunsch: ScanDisk > "TEMP leeren...". Der Ordner selbst bleibt bestehen.
 */
#define TEMP_ALLGEMEIN   "C:\\TEMP"
#define TEMP_BENUTZER    "TEMP(B)"

/* TEMP-Ordner fuer eine Programmdatei (ohne '\' am Ende); legt ihn an, falls er fehlt */
void temp_ordner_fuer(const char* programmpfad, char* out, int max);
/* TEMP-Ordner eines Benutzers: C:\BENUTZER\<Name>\TEMP(B) */
void temp_ordner_benutzer(const char* benutzer, char* out, int max);
/* beim Start: C:\TEMP anlegen, falls er fehlt (z.B. Live-Stick, auf dem der Installer nie lief) */
void temp_ordner_sicherstellen(void);
/* Inhalt zaehlen (rekursiv); -1 = Ordner fehlt */
int temp_zaehlen(const char* ordner, uint32_t* dateien, uint64_t* bytes);
/* Inhalt loeschen, der Ordner bleibt; Rueckgabe: Anzahl nicht loeschbarer Eintraege */
int temp_leeren(const char* ordner, uint32_t* geloescht);

#endif
