/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef TREIBER_H
#define TREIBER_H

#include <stdint.h>

/*
 * Geräteverzeichnis (früher: reines "Treiberverzeichnis")
 *
 * Alle Treiber stecken fest im Kernel. Bisher gab es aber keine
 * Stelle, an der man nachsehen konnte, welche das sind und ob sie
 * gestartet sind — das stand nur im Boot-Log, das nach ein paar
 * Sekunden vom Desktop überdeckt wird.
 *
 * Jeder Treiber trägt sich beim Start hier ein, MIT Angabe, zu
 * welcher Gerätekategorie er gehört — der Geräte-Manager zeigt die
 * Liste jetzt gruppiert an, so wie es das Original vorgemacht hat:
 * nicht "welche Treiber laufen", sondern "welche Geräte gibt es,
 * erkannt oder nicht, und welcher Treiber bedient sie".
 *
 * Wichtig ist die Unterscheidung zwischen "läuft" und "kein
 * Gerät gefunden": Der Treiber für die serielle Maus ist
 * einwandfrei geladen, findet aber in einer virtuellen Maschine
 * meist nichts. Das ist kein Fehler, sondern eine Feststellung.
 */

#define TREIBER_MAX 128   /* war 24 — bei 39+ Eintragungen im Kernel (Netzwerk/SMP/USB/...)
                           * liefen ab dem 25. Eintrag JEDE weitere Eintragung ins Leere,
                           * ohne jede Fehlermeldung. Grosszuegig hochgesetzt, mit Luft
                           * fuer kuenftige Treiber (z.B. eigene aus C:\TREIBER). */

enum treiber_status {
    TR_LAEUFT = 0,      /* alles in Ordnung */
    TR_KEIN_GERAET,     /* geladen, aber nichts gefunden */
    TR_FEHLER,          /* Initialisierung fehlgeschlagen */
    TR_AUS,             /* absichtlich nicht gestartet */
    TR_KEIN_TREIBER     /* Geraet ist da, aber dieses System hat keinen Treiber dafuer */
};

/* Gerätekategorien, angelehnt an die Gruppen des echten Windows-95-
 * Geräte-Managers — nicht 1:1 identisch (dort gab's z.B. keine
 * "Netzwerkadapter"-Sektion in genau dieser Form, aber das Prinzip
 * "Kategorie -> darunter die einzelnen Geräte" ist genau übernommen). */
enum treiber_kategorie {
    TK_SYSTEMGERAETE = 0,
    TK_ANSCHLUESSE,
    TK_TASTATUREN,
    TK_MAEUSE,
    TK_GRAFIK,
    TK_NETZWERKADAPTER,
    TK_USB_CONTROLLER,
    TK_LAUFWERKCONTROLLER,
    TK_LAUFWERKE,
    TK_AUDIO,           /* Phase 10a — AC'97/Intel HDA */
    TK_EIGENE_TREIBER,
    TK_UNBEKANNT,       /* PCI-Geraete, die kein Treiber beansprucht hat */
    TK_ANZAHL   /* muss immer der letzte Eintrag bleiben — siehe geraete_paint() */
};

/* Treiber (=Gerät) eintragen.
 *   name      kurzer Bezeichner, z.B. "ata" — dient als Treibername
 *   version   z.B. "1.0"
 *   info      Gerätebeschreibung, z.B. "ATA-PIO, Primary Master"
 *   status    siehe oben
 *   kategorie siehe oben — bestimmt, unter welcher Überschrift das
 *             Gerät im Geräte-Manager erscheint
 */
void treiber_eintragen(const char* name, const char* version,
                       const char* info, enum treiber_status status,
                       enum treiber_kategorie kategorie);

/* Angaben eines bereits eingetragenen Treibers nachbessern.
 * Praktisch, wenn sich erst später zeigt, was gefunden wurde.
 * Kategorie bleibt dabei unverändert (war beim ersten Eintragen schon
 * richtig, ändert sich durch ein Update nicht). */
void treiber_aktualisieren(const char* name, const char* info,
                           enum treiber_status status);

int  treiber_anzahl(void);

const char* treiber_name(int index);
const char* treiber_version(int index);
const char* treiber_info(int index);
enum treiber_status treiber_status_von(int index);
enum treiber_kategorie treiber_kategorie_von(int index);

/* Status als Text, z.B. "OK" oder "kein Geraet" */
const char* treiber_status_text(enum treiber_status s);

/* Kategorie als Überschriftstext, z.B. "Netzwerkadapter" */
const char* treiber_kategorie_text(enum treiber_kategorie k);

/* Wie viele laufen, wie viele haben Probleme? */
int treiber_anzahl_laufend(void);
int treiber_anzahl_fehler(void);

#endif /* TREIBER_H */
