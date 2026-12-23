/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef MSE_H
#define MSE_H

#include <stdint.h>
#include "mp4.h"

/*
 * Win95OS - Speicher hinter MediaSource/SourceBuffer (Browser).
 *
 * Eine "Sitzung" gehoert dem Browser-Fenster: bis zu zwei SourceBuffer (Video 0, Ton 1). Angehaengte Daten (fragmentiertes MP4:
 * Init-Segment, dann moof/mdat) landen hintereinander in einem festen Speicherblock; mp4.c baut daraus fortlaufend die
 * Sample-Tabellen. Der Videoplayer liest dieselben Tabellen waehrend der Wiedergabe mit.
 *
 * Der Speicher ist ein Ringpuffer (Video 32 MB, Ton 8 MB, bei Speichermangel weniger). remove() am Anfang gibt Platz frei,
 * ist der Puffer voll, meldet appendBuffer QuotaExceeded. Ein neues Init-Segment mitten im Strom (andere Aufloesung) wird
 * erkannt, der Player stellt den Decoder an der Stelle um. Nur MP4 mit H.264 (avc1/avc3) und AAC (mp4a).
 * Grenzen: remove() eines Bereichs mitten im Puffer wird nicht ausgefuehrt; hoechstens 4 GB im Fenster, 16 Aufloesungen.
 */

#define MSE_VIDEO 0
#define MSE_TON   1

void mse_tick(void);                        /* aus der Hauptschleife: verworfene Puffer freigeben, sobald der Player sie nicht mehr braucht */
void mse_neu_sitzung(void);                 /* alles verwerfen (neue Seite, neues MediaSource) */
int  mse_sitzung_aktiv(void);               /* 1 = es gibt einen SourceBuffer */
int  mse_puffer_neu(int art);               /* art MSE_VIDEO/MSE_TON; Rueckgabe: Kennung >= 0 oder < 0 */
/* 0 = ok, -1 = voll (Quota), -2 = Format nicht unterstuetzt/beschaedigt, -3 = ungueltige Kennung */
int  mse_anhaengen(int id, const void* d, uint32_t n);
int  mse_id_art(int art);                   /* Kennung des SourceBuffers dieser Art oder -1 */
struct mp4* mse_mp4(int id);                /* erst gueltig, wenn das Init-Segment gelesen wurde, sonst 0 */
uint32_t mse_belegt(int id);                /* Bytes im Puffer */
/* Zeitbereich der vorhandenen Samples in ms. 0 = leer */
int  mse_bereich(int id, uint32_t* von_ms, uint32_t* bis_ms);
void mse_ende_setzen(int e);                /* endOfStream() */
int  mse_ende(void);
void mse_dauer_setzen(uint32_t ms);         /* MediaSource.duration */
uint32_t mse_dauer(void);
int  mse_entfernen(int id, uint32_t von_ms, uint32_t bis_ms);   /* SourceBuffer.remove(); gibt Platz frei (Rueckgabe: freie Bytes) */
const char* mse_fehlertext(void);           /* letzter Fehler (leer = keiner) */

#endif
