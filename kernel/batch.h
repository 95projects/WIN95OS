/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef BATCH_H
#define BATCH_H

/*
 * Batchdateien (.BAT / .CMD) fuer die Eingabeaufforderung.
 * Zeilenweiser Interpreter, vom Hauptschleifen-Takt (batch_tick) getrieben,
 * damit Rueckfragen (Warnstufen/Rechte) und die Oberflaeche nie blockieren.
 */

/* Datei ausfuehren; laeuft schon eine Batchdatei, wird sie wie "call" aufgerufen. */
void batch_starten(const char* pfad, const char* args);
/* Aus dem Explorer: Eingabeaufforderung oeffnen und die Datei dort starten. */
void batch_datei_im_fenster(const char* pfad);

int  batch_aktiv(void);
void batch_taste(char c);          /* Tasten waehrend der Ausfuehrung (pause, Abbruch) */
void batch_tick(void);
void batch_abbrechen_still(void);  /* Fenster schliesst sich: nur Zustand verwerfen */

#endif
