/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef SETUP_H
#define SETUP_H

/*
 * Installations-Assistent — Phase 9, Schritt 3 (PHASE9_PLAN.md,
 * Abschnitt 9) + Schritt 8 (echte Installation).
 *
 * Fuehrt durch alle Bildschirme des Plans (Willkommen, Datentraeger
 * waehlen, Art waehlen, Groesse festlegen, Zusammenfassung) und fuehrt
 * bei "Jetzt installieren" die komplette Installation synchron aus:
 * Partitionieren (gpt.h), Formatieren (mkfs_fat32.h), Dateien kopieren
 * mit Fortschrittsanzeige (installer_copy.h), bootfaehig machen
 * (installer_boot.h) — siehe setup_installation_ausfuehren() in
 * setup.c. Bricht bei einem Fehler sofort ab und nennt die betroffene
 * Datei/den betroffenen Schritt, statt eine Installation vorzutaeuschen.
 *
 * Aufgerufen aus der Startauswahl (programme.c,
 * programm_startauswahl_open()), wenn der Nutzer "Installieren"
 * waehlt.
 */

void setup_assistent_open(void);

#endif /* SETUP_H */
