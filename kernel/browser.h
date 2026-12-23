/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef BROWSER_H
#define BROWSER_H

/* Browser-Fenster (Phase 10b, Browser, Schritt 6 "Darstellung im
 * Fenster" + Schritt 7 "Links und Verlauf"). Noch OHNE HTTP (Schritt
 * 9, separat) — laedt aktuell nur lokale Dateien ueber das VFS. */
void programm_browser_open(void);

/* Aus der Hauptschleife aufrufen: laedt die Bilder der aktuellen Seite nach (eins pro Aufruf). */
void programm_browser_tick(void);

/* Eine bestimmte lokale Datei direkt oeffnen (z.B. vom Explorer aus
 * per Doppelklick auf eine .htm-Datei) — oeffnet das Fenster falls
 * noetig und laedt sofort diesen Pfad. */
void programm_browser_open_pfad(const char* pfad);

#endif /* BROWSER_H */
