/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef VIDSTREAM_H
#define VIDSTREAM_H

#include <stdint.h>

/*
 * Win95OS - Video-Streaming per HTTP-Range (Browser).
 *
 * Statt die ganze Datei vor dem Abspielen zu laden, holt ein Hintergrund-Task Abschnitte von 1 MB mit "Range: bytes=a-b"
 * und haelt bis zu 8 davon im Speicher. Der Player liest ueber vs_lese() (wie aus einer Datei): fehlt ein Abschnitt, wartet
 * er, bis er da ist; der Rest wird vorausgeholt. So laeuft ein Video nach dem ersten Megabyte los, und eine MP4-Datei mit
 * moov am Ende (nicht "faststart") braucht nur den letzten Abschnitt statt der ganzen Datei.
 *
 * Es gibt hoechstens einen Strom. Die Abrufe laufen als Hintergrund-Netz-Task des Browsers (immer nur ein Abschnitt,
 * dazwischen ist das Netz fuer Seiten und Bilder frei, siehe browser.c). Antwortet der Server ohne Range-Unterstuetzung
 * (200 statt 206), meldet vs_zustand() VS_KEIN_RANGE und der Browser laedt die Datei wie bisher komplett.
 *
 * Grenzen: jeder Abschnitt ist eine eigene Verbindung (bei https mit eigenem TLS-Aufbau); eine Wiedergabe von Streams
 * ohne Laengenangabe (Content-Range total "*") ist nicht moeglich; Quellen ueber 4 GB nicht.
 */

enum { VS_AUS = 0, VS_SONDIERT, VS_BEREIT, VS_KEIN_RANGE, VS_FEHLER };

int  vs_neu(const char* url);                 /* 1 = Strom angelegt, 0 = der letzte laeuft noch aus */
void vs_schliessen(void);                     /* Wiedergabe beendet / Seite gewechselt */
int  vs_zustand(void);
uint64_t vs_groesse(void);
const char* vs_text(void);                    /* Fortschritt/Fehler (fuer die Statuszeile) */
/* mp4_lese_fn: wartet (task_yield), bis die Daten da sind. 1 = Fehler/Abbruch. Der Player setzt vs_stopmarke auf sein Stopp-Flag. */
int  vs_lese(void* ctx, uint64_t pos, void* buf, uint32_t n);
extern volatile int* vs_stopmarke;
int  vs_wartet(void);                         /* 1 = der Player wartet gerade auf einen Abschnitt */
uint32_t vs_geladen_prozent(void);            /* Anteil der Datei, der im Speicher liegt */

/* Fuer den Browser-Tick: ist ein Abruf faellig, und der Abruf selbst (laeuft im Hintergrund-Task) */
int  vs_abruf_noetig(void);
void vs_abrufen(void);

#endif
