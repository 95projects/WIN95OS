/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef SCHNELLSTART_H
#define SCHNELLSTART_H

#include <stdint.h>

/*
 * Schnellstartleiste ("Quick Launch") wie in Windows 98 / Windows 95 mit Desktop-Update:
 * kleine 16x16-Symbole in der Taskleiste, rechts neben dem Start-Knopf, ein einfacher Klick startet.
 * Kein Anheften, keine Gruppierung wie bei neueren Windows-Versionen.
 *
 * Bedienung: Rechtsklick auf die Taskleiste -> "Schnellstartprogramm hinzufuegen" / ein- und ausblenden;
 * Rechtsklick auf ein Symbol -> Oeffnen / Entfernen (die Programmdatei bleibt dabei erhalten).
 * Pro Benutzerprofil gespeichert (SCHNELL.DAT, profil.c).
 */

#define SCHNELL_MAX   12
#define SCHNELL_NAME  28
#define SCHNELL_ZIEL  260

enum { SQ_PROGRAMM = 0,     /* eingebautes Programm, ziel = Name (programme.c) */
       SQ_ELF      = 1,     /* .ELF-Datei (portabel oder installiert), ziel = VFS-Pfad */
       SQ_DESKTOP  = 2 };   /* "Desktop anzeigen": alle Fenster minimieren / wiederherstellen */

struct schnell_eintrag {
    int  art;
    char name[SCHNELL_NAME];
    char ziel[SCHNELL_ZIEL];
};

/* Zustand */
void schnellstart_standard(void);                       /* Vorgabe: Explorer, Browser, Desktop anzeigen; sichtbar */
int  schnellstart_anzahl(void);
const struct schnell_eintrag* schnellstart_eintrag(int i);
int  schnellstart_sichtbar(void);
void schnellstart_sichtbar_setzen(int an);
/* Rueckgabe 1 = hinzugefuegt, 0 = Leiste voll, -1 = ungueltig; blendet die Leiste ein. Speichert das Profil. */
int  schnellstart_hinzufuegen(int art, const char* name, const char* ziel);

void schnellstart_speichern(void);                      /* Profil des angemeldeten Benutzers sichern (tut nichts ohne Anmeldung) */

/* Taskleiste (wm.c) */
uint32_t schnellstart_breite(void);                     /* Platz neben dem Start-Knopf; 0 wenn ausgeblendet */
void schnellstart_zeichnen(uint32_t taskleiste_y);
int  schnellstart_klick(int32_t mx, int32_t my, uint32_t taskleiste_y);        /* 1 = behandelt */
int  schnellstart_rechtsklick(int32_t mx, int32_t my, uint32_t taskleiste_y);  /* 1 = Menue geoeffnet */

/* Profildatei (profil.c): Schluessel SCHNELL_* */
struct config_datei;
void schnellstart_in_config(struct config_datei* cfg);
void schnellstart_aus_config(const struct config_datei* cfg);

#endif
