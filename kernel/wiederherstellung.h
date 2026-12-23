/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef WIEDERHERSTELLUNG_H
#define WIEDERHERSTELLUNG_H

#include <stdint.h>

/*
 * Wiederherstellung (Systemsteuerung > Wiederherstellung + Bootmanager)
 *
 * GRUNDREGEL (Quadrat): nichts hiervon laeuft von selbst. Beide
 * automatischen Funktionen sind standardmaessig AUS und werden nur ueber
 * die Haken in der Systemsteuerung eingeschaltet. Manuelle Aktionen
 * (Sicherung anlegen, Neustart in den Erweiterten Start/die
 * Wiederherstellung) passieren nur auf Knopfdruck.
 *
 * Konfiguration: C:\EFI\WIN95OS\WIEDERH.CFG, ein Byte (Bitmaske), auch vom
 * Bootmanager gelesen. Sicherung: C:\WIN95OS\SICHERUNG\{KERNEL.BIN,
 * BOOTX64.EFI,STAND.DAT}.
 */

#define WH_AUTO_SICHERN    0x01   /* letzte funktionierende Version automatisch sichern */
#define WH_AUTO_REPARATUR  0x02   /* Bootmanager zaehlt Fehlstarts, bietet nach 3 das Rettungsmenue an */

uint8_t wh_cfg_laden(void);
int     wh_cfg_speichern(uint8_t cfg);

/* Sicherung als Hintergrundauftrag starten (Kernel und, falls vorhanden,
 * Bootloader nach C:\WIN95OS\SICHERUNG). wh_tick() kopiert danach Block fuer
 * Block, die Oberflaeche bleibt bedienbar. Sicher gegen Abbruch: erst unter
 * Hilfsnamen, dann umbenennen. 0 = gestartet/laeuft schon, -1 = Fehler. */
int     wh_sicherung_starten(void);
int     wh_sicherung_laeuft(void);
int     wh_sicherung_prozent(void);     /* 0..100 */
int     wh_sicherung_ergebnis(void);    /* 1 = noch keiner, 0 = ok, -1 = Fehler */

/* 1 = Sicherung vorhanden. datum_out (>= 24 Zeichen, darf NULL sein) bekommt
 * "TT.MM.JJJJ hh:mm" des gesicherten Kernels. */
int     wh_sicherung_vorhanden(char* datum_out);

/* Marker fuer den Bootmanager schreiben ('E' = Erweiterter Start,
 * 'R' = Wiederherstellung) und neu starten. Kehrt nur bei Fehler zurueck (-1). */
int     wh_neustart_in(char art);

/* 1 = der Bootmanager hat diesen Start gemacht (Voraussetzung fuer wh_neustart_in). */
int     wh_via_bootmanager(void);

/* Aus der Hauptschleife rufen: ~30 s nach dem Start (= der Start gilt als
 * gelungen) wird der Fehlstart-Zaehler zurueckgesetzt und, NUR wenn
 * eingeschaltet, die Sicherung aktualisiert. */
void    wh_tick(void);

#endif
