/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef OEFFNEN_MIT_H
#define OEFFNEN_MIT_H

/*
 * "Oeffnen mit": Fenster zur Wahl des Programms fuer eine Datei (Explorer-Kontextmenue; erscheint ausserdem von selbst, wenn fuer eine
 * Dateiendung kein Programm bekannt ist). Mit dem Haekchen "Immer ..." wird die Wahl fuer die Endung gemerkt
 * (HKCU\Software\Win95OS\Dateizuordnung, Wertname = Endung, z. B. ".XYZ"). Eine gemerkte Wahl gilt vor der eingebauten Zuordnung.
 */
void oeffnen_mit_dialog(const char* voller_pfad, const char* name, int unbekannt);

/* Gibt es fuer die Endung von name eine gemerkte Wahl und laesst sich das Programm starten? 1 = Datei wurde damit geoeffnet. */
int  oeffnen_mit_zuordnung_starten(const char* voller_pfad, const char* name);
int  oeffnen_mit_zuordnung_kennung(const char* name, char* kennung, int max);   /* nur nachsehen: "K:Name" / "E:Pfad" */

#endif
