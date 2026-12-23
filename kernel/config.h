/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef CONFIG_H
#define CONFIG_H

#include <stdint.h>

/*
 * Einstellungsdatei-Format (Phase 6, Schritt 5)
 *
 * Schlichte Textzeilen, "SCHLUESSEL=WERT". Menschenlesbar, mit
 * Notepad reparierbar. Kein Binärformat, keine Registry — siehe
 * PHASE6_PLAN-3.md Abschnitt 8.
 *
 * Wird von SYSTEM.DAT, WARNUNG.DAT, FARBEN.DAT und DESKTOP.DAT
 * gleichermassen benutzt. Eine Datei wird komplett in den Speicher
 * geladen, dort gelesen/veraendert, und komplett zurueckgeschrieben
 * — das reicht fuer die kleinen Dateien, um die es hier geht (ein
 * paar Dutzend Zeilen), und bleibt einfach.
 */

#define CONFIG_MAX_ZEILEN     96
#define CONFIG_MAX_SCHLUESSEL 32
#define CONFIG_MAX_WERT       192

struct config_eintrag {
    char schluessel[CONFIG_MAX_SCHLUESSEL];
    char wert[CONFIG_MAX_WERT];
};

struct config_datei {
    struct config_eintrag eintraege[CONFIG_MAX_ZEILEN];
    int anzahl;
};

/* Laedt eine SCHLUESSEL=WERT-Datei komplett in den Speicher.
 * Gibt 0 bei Erfolg zurueck.
 * Gibt -1 zurueck, wenn die Datei nicht existiert — cfg->anzahl
 * wird dabei auf 0 gesetzt (leere, aber gueltige Struktur), damit
 * der Aufrufer nach einem Fehlschlag trotzdem gefahrlos
 * config_wert() und config_setzen() benutzen kann, statt erst
 * selbst pruefen zu muessen. Genau die Art Randfall, die in dieser
 * Codebasis schon mehrfach zu stillen Bugs gefuehrt hat (siehe
 * WIN95OS_KONTEXT-6.md, "Das Muster hinter den Fehlern") — hier
 * bewusst vermieden. */
int config_laden(const char* pfad, struct config_datei* cfg);

/* Schreibt eine config_datei-Struktur als SCHLUESSEL=WERT-Datei.
 * Ueberschreibt eine vorhandene Datei komplett (legt sie neu an,
 * falls sie noch nicht existiert). Gibt 0 bei Erfolg zurueck. */
int config_speichern(const char* pfad, const struct config_datei* cfg);

/* Wert zu einem Schluessel finden. NULL wenn nicht vorhanden. */
const char* config_wert(const struct config_datei* cfg, const char* schluessel);

/* Wert setzen — ueberschreibt einen vorhandenen Eintrag, oder legt
 * einen neuen an, falls der Schluessel noch nicht existiert und
 * noch Platz ist (CONFIG_MAX_ZEILEN). Stillschweigend verworfen,
 * wenn kein Platz mehr da ist — für diese kleinen Dateien in der
 * Praxis nicht zu erwarten, aber sauberer als ein Overflow. */
void config_setzen(struct config_datei* cfg, const char* schluessel,
                   const char* wert);

/* Bequeme Ganzzahl-Varianten, fuer Werte wie Warnstufen-Haekchen
 * oder Fensterpositionen. */
int64_t config_wert_zahl(const struct config_datei* cfg,
                         const char* schluessel, int64_t standard);
void config_setzen_zahl(struct config_datei* cfg, const char* schluessel,
                        int64_t wert);

/* Eine Einstellungsdatei, die an einen neuen Ort verlegt wurde: laden liest zuerst den neuen Pfad, sonst den alten (Datei einer aelteren
 * Version); speichern schreibt den neuen Pfad (legt den Ordner an) und entfernt danach die alte Datei. */
void config_datei_verlegen(const char* neu, const char* alt);   /* alte Einstellungsdatei an den neuen Ort verlegen (einmalig, still) */
int config_laden_verlegt(const char* neu, const char* alt, struct config_datei* cfg);
int config_speichern_verlegt(const char* neu, const char* alt, const struct config_datei* cfg);

#endif /* CONFIG_H */
