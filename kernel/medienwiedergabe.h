/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef MEDIENWIEDERGABE_H
#define MEDIENWIEDERGABE_H

/*
 * Win95OS — Medienwiedergabe (Phase 10a, PHASE10_PLAN.md Abschnitt 6
 * "Medienwiedergabe" + Abschnitt 7, Schritt 8)
 *
 * Schlichtes Abspielprogramm im Win95-Stil: Datei oeffnen (nur WAV,
 * siehe wav.h fuer die Begruendung "kein MP3"), Abspielen/Pause/
 * Stopp, Fortschrittsbalken, Zeitanzeige.
 *
 * Laeuft als eigene Hintergrund-Task (siehe medienwiedergabe.c,
 * gleiches Muster wie ScanDisk/Defrag in programme.c) statt
 * synchron im Klick-Handler — ein WAV kann Minuten lang sein, und
 * wav_wiedergabe_schritt() (wav.h) blockweise synchron im
 * Klick-Handler aufzurufen wuerde die gesamte Oberflaeche fuer die
 * gesamte Wiedergabedauer einfrieren.
 */

void programm_medienwiedergabe_open(void);

/* Oeffnet das Fenster (falls noch nicht offen) und laedt direkt die
 * angegebene WAV-Datei — fuer den Explorer-Doppelklick-Weg (siehe
 * explorer.c, gleiches Muster wie programm_notepad_open_pfad()). */
void programm_medienwiedergabe_open_pfad(const char* pfad);

/* Muss aus der Hauptschleife heraus regelmaessig gerufen werden
 * (siehe kernel.c, gleiches Muster wie programm_scandisk_tick()) —
 * sorgt dafuer, dass Fortschrittsbalken/Zeitanzeige waehrend der
 * Wiedergabe zeitnah aktualisiert werden, nicht erst beim naechsten
 * ohnehin faelligen Redraw. */
void programm_medienwiedergabe_tick(void);

/* 1 = Endung einer Audiodatei, die die Medienwiedergabe spielt (WAV, MP3, FLAC, OGG, OPUS, M4A, AAC, WEBA) */
int medienwiedergabe_ist_audio(const char* name);

#endif /* MEDIENWIEDERGABE_H */
