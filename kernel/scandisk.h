/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef SCANDISK_H
#define SCANDISK_H

#include <stdint.h>
#include "exfat.h"

/*
 * Win95OS — ScanDisk (Systemwerkzeuge)
 *
 * Prueft die FAT32-STRUKTUR selbst (Cluster-Ketten, FAT-Kopien) —
 * etwas ganz anderes als die Systempruefung aus Phase 8.5, die
 * DATEIINHALTE gegen ein bekanntes Manifest vergleicht (Groesse +
 * CRC32). Ein Dateisystem kann strukturell voellig kaputt sein, ohne
 * dass sich das im Manifest-Abgleich zeigt (z.B. verlorene Cluster —
 * die betreffen ja gar keine Datei, die im Manifest stuende), und
 * umgekehrt kann eine Datei inhaltlich falsch sein, ohne dass die
 * FAT32-Struktur irgendein Problem hat.
 *
 * Wie bei der Systempruefung: NUR anzeigen und ankreuzen, NIE
 * automatisch reparieren (siehe scandisk_reparieren() — wird pro
 * einzelnem Problem separat aufgerufen, nie pauschal fuer alle).
 */

enum scandisk_problem_typ {
    SCANDISK_VERLORENE_KETTE,      /* in der FAT belegt, aber von keinem
                                    * Verzeichnis/keiner Datei referenziert —
                                    * sicher zu reparieren (Cluster freigeben,
                                    * verliert nichts, das noch erreichbar
                                    * waere) */
    SCANDISK_QUERVERWEIS,          /* derselbe Cluster wird von ZWEI
                                    * verschiedenen Ketten referenziert —
                                    * RISKANT zu reparieren (siehe
                                    * scandisk_reparieren(): eine der beiden
                                    * Ketten muss vor dem gemeinsamen Cluster
                                    * abgeschnitten werden, das verliert bei
                                    * EINER der beiden Dateien echte Daten,
                                    * welcher laesst sich nicht sicher
                                    * bestimmen) */
    SCANDISK_UNGUELTIGE_REFERENZ,  /* eine Kette zeigt auf einen Cluster
                                    * ausserhalb des gueltigen Bereichs —
                                    * die Kette wird an der letzten gueltigen
                                    * Stelle abgeschnitten (Ende-Markierung),
                                    * die Datei bleibt bis dahin erhalten
                                    * (die Groesse im Verzeichniseintrag wird
                                    * angepasst) */
    SCANDISK_EXFAT,                /* Nov 2026: ein Problem auf einem exFAT-Laufwerk; Art und Reparatur siehe
                                    * ex.typ (enum exfat_problem_typ in exfat.h) */
    SCANDISK_FAT_ABWEICHUNG,       /* die beiden FAT-Kopien stimmen fuer
                                    * einen Cluster nicht ueberein —
                                    * Reparatur uebernimmt den Wert der
                                    * ERSTEN Kopie in alle anderen (siehe
                                    * fat32_set_cluster(), das ohnehin immer
                                    * so schreibt) */
};

#define SCANDISK_MAX_PROBLEME 256

/* Haken: wird regelmaessig aufgerufen (Hintergrund-Task gibt dort die Kernel-Sperre frei). 0 = durchgehend ohne Pause. */
extern void (*scandisk_zwischenhalt)(void);
/* scandisk_pruefen(): -1 = nicht moeglich (kein Dateisystem/kein Speicher), -2 = Datentraeger wurde waehrend der Pruefung veraendert
 * (kein verwertbares Ergebnis), sonst Anzahl der Probleme. */
#define SCANDISK_BESCHREIBUNG_LAENGE 72

struct scandisk_problem {
    enum scandisk_problem_typ typ;
    uint32_t cluster;      /* betroffener (erster) Cluster */
    uint32_t laenge;       /* bei VERLORENE_KETTE: Anzahl Cluster in der Kette,
                            * sonst ungenutzt (0) */
    /* Nur bei QUERVERWEIS / UNGUELTIGE_REFERENZ (fuer die Reparatur): welche Kette betroffen ist.
     * Die Reparatur schneidet die Kette hinter dem letzten GUELTIGEN Cluster ab - der steht in
     * 'vorgaenger' (0 = schon der erste Cluster der Kette ist das Problem). */
    uint32_t vorgaenger;
    uint32_t kette_gueltig;    /* Anzahl gueltiger Cluster vor dem Problem */
    uint32_t eintrag_cluster;  /* Verzeichnis-Cluster, in dem der Eintrag dieser Datei/dieses Ordners steht (0 = unbekannt) */
    int32_t  eintrag_slot;     /* Platz (0..) in diesem Cluster */
    uint32_t eintrag_groesse;  /* Dateigroesse laut Eintrag */
    uint8_t  eintrag_ordner;   /* 1 = der Eintrag ist ein Ordner */
    char     dateiname[13];    /* "NAME.EXT" (8.3), leer wenn unbekannt */
    char beschreibung[SCANDISK_BESCHREIBUNG_LAENGE];   /* fertig formatiert fuer die Anzeige */
    char lw;                       /* nur SCANDISK_EXFAT: Laufwerksbuchstabe */
    struct exfat_problem ex;       /* nur SCANDISK_EXFAT */
};

/* Fuehrt die komplette Pruefung durch (Verzeichnisbaum durchlaufen,
 * FAT-Kopien vergleichen). Gibt die Anzahl gefundener Probleme
 * zurueck (0 = alles in Ordnung), oder -1 bei einem internen Fehler
 * (z.B. mehr als SCANDISK_MAX_PROBLEME Probleme — bewusst ein harter
 * Fehler statt stillschweigend abzuschneiden, siehe
 * PHASE8_6_PLAN.md-Philosophie: Ergebnis immer vollstaendig sichtbar). */
int scandisk_pruefen(struct scandisk_problem* out, int max_anzahl);

/* Repariert EIN bestimmtes Problem. Gibt 0 bei Erfolg zurueck, -1 bei
 * einem Fehler (z.B. Schreibfehler). Siehe scandisk_problem_typ oben
 * fuer das jeweilige Reparaturverhalten — insbesondere
 * SCANDISK_QUERVERWEIS ist NICHT verlustfrei, das muss der Aufrufer
 * (UI) dem Nutzer VOR der Bestaetigung deutlich sagen. */
int scandisk_reparieren(const struct scandisk_problem* problem);

/* Nov 2026: Pruefung eines exFAT-Laufwerks (Rueckgabe wie scandisk_pruefen). Reparatur ueber scandisk_reparieren():
 * sie verweigert (-1), wenn seit der Pruefung jemand anderes auf exFAT geschrieben hat - dann erst neu pruefen. */
int scandisk_pruefen_exfat(char laufwerk, struct scandisk_problem* out, int max_anzahl);
/* 1 = Reparatur dieses Problems verliert Daten (Querverweis; exFAT: Querverweis, kaputter Eintragssatz) */
int scandisk_problem_verlust(const struct scandisk_problem* p);
/* Kurzname der Art fuer die Liste (VERLOREN, QUERVERWEIS ...) */
const char* scandisk_art_name(const struct scandisk_problem* p);

#endif /* SCANDISK_H */
