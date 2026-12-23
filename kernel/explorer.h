/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef EXPLORER_H
#define EXPLORER_H

/*
 * Datei-Explorer — Win95-Stil
 *
 * Zweispaltiges Layout:
 *   Links:  Verzeichnisbaum
 *   Rechts: Dateiliste mit Icons
 */

void explorer_open(void);

/* Wie explorer_open(), aber mit eigenem Startordner statt C:\ —
 * fuer "Dokumente" (Benutzerprofil-Ordner), Phase 6 Nachtrag. */
void explorer_open_bei(const char* start_pfad);

/* Oeffnet eine Datei anhand ihrer Endung, exakt wie ein Doppelklick
 * im Explorer (dieselbe Dispatch-Logik) — exportiert fuer die
 * Dateisuche (dateisuche.c), damit ein Treffer genauso geoeffnet wird
 * wie im Explorer selbst, statt die Endungs-Zuordnung zu duplizieren.
 * voller_pfad: kompletter Pfad ("C:\..."), name: nur der Dateiname
 * (fuer den Endungsvergleich). */
void explorer_datei_oeffnen(const char* voller_pfad, const char* name);

#endif /* EXPLORER_H */
