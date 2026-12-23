/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef SCHUTZ_H
#define SCHUTZ_H

/*
 * Zentrale Schutzpruefung fuer Dateiaktionen (Warnstufen 1-4).
 *
 * Vorher waren die Warnstufen nur an wenigen Stellen verdrahtet
 * (Speichern-Dialog, Papierkorb leeren, Update, "echo >"). Shell-
 * Befehle wie del/ren/copy/rmdir und Explorer-Aktionen an Systemdateien
 * fragten nie nach. Jetzt entscheidet EINE Stelle, welche Stufe ein
 * Pfad beruehrt, und baut den Dialogtext. Aufrufer rufen nur
 * schutz_pruefen() und setzen im Callback fort.
 *
 * Zuordnung (Index = Stufe-1, wie profil_warnstufen()):
 *   0 Benutzer  - eigene Datei ueberschreiben / endgueltig loeschen
 *   1 System    - Pfad enthaelt Ordner WIN95OS oder ist SYSTEM.DAT
 *   2 Kernel    - KERNEL.BIN / KERNEL.SUM
 *   3 Bootloader- BOOTX64.EFI / BOOTMGR.EFI (+ .SUM)
 * Kontoarten: Benutzer/Gast brauchen fuer Systempfade, Gast ausserhalb des eigenen Profils,
 * erst die Rechteanfrage (Administrator-Kennwort), dann kommt ggf. die Warnung.
 * Stufe 5/6 (Partitionstabelle, Sektorzugriff) gehoeren zu diskpart.
 *
 * Ist die Stufe abgeschaltet, ruft warnung_pruefen() den Callback sofort
 * mit 1 auf - der Aufrufer merkt davon nichts.
 */

enum schutz_aktion {
    SCHUTZ_UEBERSCHREIBEN,      /* Ziel existiert schon und wird ersetzt */
    SCHUTZ_LOESCHEN,            /* endgueltig loeschen (kein Papierkorb) */
    SCHUTZ_AENDERN,             /* schreiben/umbenennen/verschieben/in Papierkorb */
};

/* Stufenindex 1..3 (System/Kernel/Bootloader) fuer Systempfade, sonst -1. */
int schutz_stufe_pfad(const char* pfad);

/* Fragt ggf. nach und ruft callback(1) = weiter, callback(0) = abgebrochen.
 * existiert: nur fuer SCHUTZ_UEBERSCHREIBEN relevant. */
void schutz_pruefen(enum schutz_aktion aktion, const char* pfad, int existiert,
                    void (*callback)(int bestaetigt));

/* 1 = fuer diesen Pfad kann eine Rueckfrage/Rechteanfrage kommen (Systempfad, oder Gast
 * ausserhalb des eigenen Profils). Aufrufer nutzen das, um nur dann den asynchronen
 * Weg zu gehen. */
int schutz_betroffen(const char* pfad);

/* Warnstufe mit eigenem Text; Benutzer/Gast brauchen fuer Stufe 2-4 zuerst die Rechteanfrage. */
void schutz_stufe_pruefen(int stufe, const char* titel, const char* z1, const char* z2,
                          const char* z3, void (*callback)(int bestaetigt));

/* Test fuer die Shell: zeigt die Warnung der Stufe 1..6. */
void schutz_test(int stufe, void (*callback)(int bestaetigt));

#endif
