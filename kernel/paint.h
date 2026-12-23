/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef PAINT_H
#define PAINT_H

/*
 * Paint (Phase 7, Schritte 3–7)
 *
 * Schritt 4/5/6/7 (dieser Stand) — Stift, Pinsel, Radierer, Pipette,
 * Linie, Rechteck, Ellipse, Vieleck, Fuellen (Scanline), Text,
 * Auswahl (mit eigener Zwischenablage, clipboard.c) UND Neu/Oeffnen/
 * Speichern/Speichern-unter (eigenes W95-Bildformat, Plan Abschnitt
 * 4) funktionieren wirklich. Lupe bleibt bewusst dauerhaft Attrappe
 * (Ruecksprache mit dem Nutzer). Rueckgaengig fehlt weiterhin (kein
 * eigener Plan-Schritt). Damit ist Phase 7 bis auf die Spiele
 * (Minesweeper/Solitaire, Schritt 8/9) komplett. Siehe
 * PHASE7_PLAN-1.md.
 *
 * "System"-Programm (Kernel), keine ELF-Datei — siehe die
 * Architekturentscheidung zu Phase 7: dauerhafte Arbeitsprogramme
 * bleiben im Kernel, nur Spiele (Minesweeper, Solitaire) werden
 * eigenstaendige ELF-Prozesse.
 */

void programm_paint_open(void);

/* Fenster oeffnen (falls noetig) UND direkt eine bestimmte .W95-Datei
 * laden — fuer Doppelklick im Explorer. */
void programm_paint_open_pfad(const char* pfad);

#endif /* PAINT_H */
