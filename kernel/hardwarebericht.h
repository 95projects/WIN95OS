/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef HARDWAREBERICHT_H
#define HARDWAREBERICHT_H

/*
 * Hardware-Bericht: C:\WIN95OS\Hardware.log
 *
 * Was Win95OS auf diesem Rechner gefunden hat und was nicht: Prozessor, Speicher, Firmware, Bildschirm, alle Eintraege des
 * Geraete-Managers (mit Status), alle PCI-Geraete (mit Hinweis, ob ein Treiber sie uebernommen hat), USB-Controller je
 * Controller (angelaufen?, Ports, Geraete, BIOS-Uebergabe), USB-Geraete, Laufwerke, Netzwerkkarten und am Ende eine
 * Zusammenfassung "Fehler" / "Kein Treiber". Reiner Text (CRLF), lesbar mit jedem Editor, zum Weitergeben gedacht.
 * Wird einmal je Start geschrieben (ca. 20 s nach dem Start, wenn USB und Netz stehen) und auf Wunsch neu
 * (Eingabeaufforderung: hardwarebericht). Enthaelt keine Namen, Kennwoerter oder Dateien des Nutzers; MAC-Adressen
 * stehen drin (sie kennzeichnen die Karte).
 */
#define HARDWAREBERICHT_PFAD "C:\\WIN95OS\\Hardware.log"

int  hardwarebericht_schreiben(void);   /* 0 = geschrieben */
void hardwarebericht_tick(void);        /* Hauptschleife: einmal je Start */

#endif
