/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef DESKTOP_H
#define DESKTOP_H

#include <stdint.h>

/*
 * Desktop-Icons
 *
 * Zeichnet klickbare Icons auf dem Desktop:
 * - Arbeitsplatz (öffnet Explorer)
 * - Papierkorb
 * - Eigene Dateien (öffnet Explorer in C:\EIGENE~1)
 * - Eingabeaufforderung
 */

void desktop_init(void);
void desktop_draw(void);

/* Klick auf den Desktop verarbeiten — gibt 1 zurück wenn ein Icon getroffen wurde */
int  desktop_handle_click(int32_t x, int32_t y);

/* Doppelklick-Erkennung */
int  desktop_handle_dblclick(int32_t x, int32_t y);

/* Icon-Positionen lesen/setzen — fuer Benutzerprofile (Phase 6,
 * Schritt 9). Icons werden per Name identifiziert (nicht Index),
 * weil sich die Reihenfolge/Anzahl kuenftig aendern kann und ein
 * gespeichertes Profil trotzdem noch zum richtigen Icon passen
 * soll. Setzen eines unbekannten Namens tut nichts (kein Absturz,
 * das Icon existiert schlicht nicht mehr). */
int  desktop_icon_anzahl(void);
const char* desktop_icon_name(int index);
void desktop_icon_position_lesen(int index, int32_t* x, int32_t* y);
void desktop_icon_position_setzen(const char* name, int32_t x, int32_t y);

/* Desktop-Verknuepfungen — beliebige Programme (aus
 * programme_anzahl()/programme_name(), programme.h) auf den Desktop
 * legen. Die vier eingebauten Icons (Arbeitsplatz, Dokumente,
 * Papierkorb, CMD) sind dabei geschuetzt (desktop_icon_ist_fest()),
 * genau wie im echten Windows 95. */
int  desktop_verknuepfung_hinzufuegen(const char* programm_name);
/* Wie oben, aber fuer eine .ELF-Datei — pfad ist der volle VFS-Pfad,
 * anzeige_name die Icon-Beschriftung (nicht derselbe Text wie der
 * Pfad). */
int  desktop_verknuepfung_hinzufuegen_elf(const char* pfad, const char* anzeige_name);
int  desktop_verknuepfung_entfernen(int index);
int  desktop_icon_bei_position(int32_t x, int32_t y);
int  desktop_icon_ist_fest(int index);
int  desktop_icon_ist_elf(int index);
const char* desktop_icon_programm_pfad(int index);

/* Icons per Maus verschieben.
 *
 * desktop_handle_click() bereitet ein moegliches Ziehen schon vor
 * (merkt sich, welches Icon getroffen wurde und mit welchem Versatz
 * zur Mausposition) — tatsaechlich verschoben wird erst, wenn
 * wm.c waehrend gehaltener Maustaste Bewegung meldet. Bloss klicken
 * soll nicht schon als Verschieben zaehlen (sonst waere jeder
 * Doppelklick ein Mini-Ruckler). */
void desktop_handle_drag(int32_t mx, int32_t my);
void desktop_handle_release(void);
int  desktop_wird_gezogen(void);   /* 1 solange ein Symbol (oder die markierte Gruppe) gezogen oder ein Auswahlrechteck aufgezogen wird */
int  desktop_icon_ausgewaehlt(int index);
int  desktop_auswahl_anzahl(void);
int  desktop_ausgewaehlte_entfernen(void);   /* alle markierten Verknuepfungen entfernen (feste Symbole bleiben); Anzahl */

/* Doppelklick-Zeitfenster in PIT-Ticks (100 Hz) — Phase 6,
 * Schritt 15 (Maus-Applet). */
void desktop_doppelklick_zeit_setzen(int ticks);
int  desktop_doppelklick_zeit_lesen(void);

void desktop_icons_einpassen(void);   /* nach UI-Skalierung: Symbole in den sichtbaren Bereich */
void desktop_init(void);
void desktop_icon_position_nach_index(int index, int32_t x, int32_t y);

#endif /* DESKTOP_H */
