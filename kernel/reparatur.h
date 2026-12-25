/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef REPARATUR_H
#define REPARATUR_H

#include <stdint.h>

/*
 * Win95OS Reparatur — Rettung eines INSTALLIERTEN Systems vom Live-Medium aus.
 *
 * GRUNDREGELN (Quadrat): "Der Nutzer hat das letzte Wort, immer." Das Fenster
 * sucht installierte Systeme auf den ANDEREN Platten (nie auf dem Medium, von
 * dem gebootet wurde), zeigt ehrlich, was jede Aktion tut, und fuehrt sie nur
 * nach ausdruecklichem Klick aus. Nichts laeuft von selbst, es wird nichts
 * empfohlen, und Ergebnisse (auch Fehlschlaege) werden unveraendert benannt.
 *
 * Aktionen je gefundenem System:
 *   - Startprotokoll anzeigen (BOOTLOG.TXT, nur lesen)
 *   - Dateisystem pruefen (Scandisk, nur lesen; Reparatur nur fuer angehakte Punkte)
 *   - Systemdateien erneuern (Kernel + Bootloader vom Medium; alter Kernel wird
 *     vorher nach \WIN95OS\REPARATUR\ kopiert)
 *   - Boot-Eintrag neu anlegen (Bootloader/Bootmanager + SETBOOT.REQ)
 *   - Sicherung zurueckspielen (\WIN95OS\SICHERUNG, wie im Bootmanager-Rettungsmenue)
 *   - Einstellungen zuruecksetzen (Kopien in \WIN95OS\ZURUECKGESETZT)
 *
 * Bewusst NICHT enthalten: Konten/Passwoerter aendern oder umgehen.
 */

/* von_startauswahl = 1: Fenster ist modal, nach dem Schliessen erscheint die Startauswahl wieder. */
void reparatur_open(int von_startauswahl);

/* Das Fenster "Wiederherstellung" mit der Seite "Dieses System" (Systemsteuerung). reparatur_open() zeigt dasselbe
 * Fenster auf der Seite "Andere Installation". */
void wiederherstellung_fenster_open(void);

/* Seite "Dieses System" (programme.c) */
void wh_seite_zeichnen(uint32_t x, uint32_t y, uint32_t w, uint32_t h);
void wh_seite_klick(int32_t rx, int32_t ry);

/* Aus der Hauptschleife (kernel.c): fuehrt die vom Fenster angeforderte Arbeit aus. */
void reparatur_tick(void);

#endif
