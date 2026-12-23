/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef AUSFUEHREN_H
#define AUSFUEHREN_H

/*
 * Win95OS - "Ausfuehren" (Startmenue, Win+R) und der Shell-Befehl "run": ein gemeinsamer Weg, der eine Eingabe
 * deutet wie unter Windows: Programm, Ordner, Dokument oder Internetadresse, mit Argumenten.
 *
 * Reihenfolge der Suche:
 *   1. Internetadresse (http://, https://, www.) -> Browser
 *   2. Pfad (enthaelt '\' '/' oder ':') -> genau diese Datei/dieser Ordner (relativ zum aktuellen Ordner)
 *   3. eingebaute Programme (Editor/notepad, Rechner/calc, cmd, taskmgr, control ...)
 *   4. aktueller Ordner (nur Shell), Wurzel, installierte Programme, \Programme, Programme(Be) des Benutzers
 *   5. ueberall: alle Laufwerke rekursiv (Tiefe und Anzahl begrenzt), Programme vor Dokumenten
 * Fehlt die Endung, wird auch .ELF und .EXE probiert. Ordner oeffnen den Explorer, Dokumente laufen ueber
 * explorer_datei_oeffnen() (dieselben Zuordnungen wie ein Doppelklick).
 *
 * Rueckgabe: >= 0 Erfolg (Programm: Task-Nummer, sonst 0), < 0 ELF_ERR_* bzw. AUSF_NICHT_GEFUNDEN.
 * art: 1 Programm gestartet, 2 Ordner/Dokument/eingebautes Programm/Adresse geoeffnet.
 * gefunden: der tatsaechlich verwendete Pfad (leer bei eingebauten Programmen und Adressen).
 */
#define AUSF_NICHT_GEFUNDEN (-100)
#define AUSF_LEER           (-101)

int ausfuehren_befehl(const char* eingabe, const char* akt_ordner, int* art, char* gefunden, int gmax);

/* Datei mit der Doppelklick-Zuordnung oeffnen (aus einem Systemaufruf): 0 = vorgemerkt, -1 = gibt es nicht,
   -3 = Warteschlange voll. Geoeffnet wird in ausfuehren_tick (Hauptschleife). */
int ausfuehren_datei_anfordern(const char* pfad);

/* Win+R: aus dem Tastatur-Interrupt anfordern, die Hauptschleife oeffnet den Dialog */
void ausfuehren_anfordern(void);
void ausfuehren_tick(void);

#endif
