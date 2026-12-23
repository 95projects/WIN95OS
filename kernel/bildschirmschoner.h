/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef BILDSCHIRMSCHONER_H
#define BILDSCHIRMSCHONER_H
#include <stdint.h>

/*
 * Win95OS — Bildschirmschoner
 *
 * Baut auf zwei bereits vorhandenen Bausteinen auf, statt sie neu zu
 * erfinden: der Leerlauf-Erkennung, die kernel.c ohnehin schon bei
 * jeder Maus-/Tastatur-Aktivitaet auswertet (bisher nur fuer
 * "Deckel zu"/wm_bildschirm_aus_setzen() benutzt), und dem
 * SCHLUESSEL=WERT-Dateiformat aus config.c (wie TOENE.DAT).
 *
 * Persistiert in C:\WIN95OS\BSCHIRM.DAT.
 *
 * WICHTIG (Architektur): der Schoner zeichnet, wenn aktiv, DIREKT in
 * den Framebuffer und ruft dabei selbst fb_present() auf — er laeuft
 * am Fenstermanager vorbei, nicht als Fenster. Grund: er ist animiert
 * (Sternenfeld/Logos bewegen sich staendig), das bestehende Dirty-
 * Flag-Neuzeichnen (wm_take_dirty()/wm_update()) ist aber bewusst so
 * gebaut, dass es NUR bei einer echten Zustandsaenderung neu zeichnet
 * (siehe Kommentar in kernel.c zum Uhr-Flackern-Fix) — fuer eine
 * staendig laufende Animation waere das der falsche Mechanismus.
 * bildschirmschoner_tick() gibt deshalb 1 zurueck, solange er aktiv
 * ist, und die Hauptschleife (kernel.c) ueberspringt in dem Fall die
 * normale Neuzeichnen-Logik komplett fuer diese Runde.
 *
 * EHRLICH OFFEN (bewusste Vereinfachungen, siehe Antwort im Chat vor
 * der Umsetzung):
 *  - Kein Passwortschutz beim Beenden — jede Maus-/Tastaturaktivitaet
 *    beendet den Schoner sofort, wie bei "Deckel auf". Ein erneuter
 *    Anmeldedialog waere ein eigener, groesserer Zusatzaufwand (siehe
 *    Konten-System) und ist hier bewusst nicht gebaut.
 *  - Kein Pausieren bei laufender Medienwiedergabe/"Vollbild"-Programm
 *    — dieser Fenstermanager kennt kein Konzept von "Vollbildmodus",
 *    also gibt es auch keinen Sonderfall dafuer.
 *  - Nur drei Stile (siehe unten) statt der vielen Windows-95-
 *    Klassiker — bewusst klein angefangen.
 */

enum bildschirmschoner_stil {
    BILDSCHIRMSCHONER_AUS = 0,
    BILDSCHIRMSCHONER_LEER,
    BILDSCHIRMSCHONER_STERNENFELD,
    BILDSCHIRMSCHONER_LOGOS,
    BILDSCHIRMSCHONER_STIL_ANZAHL
};

/* Muss einmal beim Boot aufgerufen werden — laedt BSCHIRM.DAT (oder
 * setzt bei fehlender Datei Stil=AUS, Timeout=5 Minuten). */
void bildschirmschoner_laden(void);

/* Schreibt den aktuellen Stand zurueck. Vom Anzeige-Applet bei OK
 * aufgerufen (siehe programme.c). */
void bildschirmschoner_speichern(void);

enum bildschirmschoner_stil bildschirmschoner_stil_lesen(void);
void bildschirmschoner_stil_setzen(enum bildschirmschoner_stil s);

/* 1-60 — wird beim Setzen auf diesen Bereich begrenzt. */
int  bildschirmschoner_timeout_minuten_lesen(void);
void bildschirmschoner_timeout_minuten_setzen(int minuten);

/* Anzeigename fuer die Auswahl im Anzeige-Applet, z.B. "Sternenfeld". */
const char* bildschirmschoner_anzeigename(enum bildschirmschoner_stil s);

/* Von kernel.c bei JEDER erkannten Maus-/Tastatur-Aktivitaet
 * aufgerufen (auch wenn der Schoner gar nicht laeuft — setzt dann nur
 * den Leerlauf-Zaehler zurueck). Laeuft der Schoner gerade, wird er
 * sofort beendet und der echte Desktop per wm_mark_dirty() wieder
 * hergestellt. */
void bildschirmschoner_aktivitaet_melden(void);

/* Sekunden seit der letzten Maus-/Tastatur-Aktivitaet (auch bei Stil "Aus"). Von energie.c benutzt. */
uint32_t bildschirmschoner_leerlauf_sekunden(void);

/* Aus der Hauptschleife (kernel.c), einmal pro Runde, NACH der
 * Aktivitaetserkennung aufgerufen. Rueckgabe 1 = der Schoner ist
 * gerade aktiv (hat bei Bedarf einen neuen Frame gezeichnet und
 * fb_present() aufgerufen) — die Hauptschleife soll den Rest ihrer
 * normalen Neuzeichnen-Logik fuer diese Runde ueberspringen.
 * Rueckgabe 0 = inaktiv, normale Verarbeitung geht weiter. */
int  bildschirmschoner_tick(void);

int  bildschirmschoner_ist_aktiv(void);

#endif /* BILDSCHIRMSCHONER_H */
