/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef AUDIO_MIX_H
#define AUDIO_MIX_H
#include <stdint.h>

/*
 * Rechenkern des Audio-Mischers (rein ganzzahlig, ohne Kernel-Abhaengigkeiten, deshalb auch auf dem Rechner testbar:
 * tools/audio_mix_test.c). Die Verwaltung (Streams, Ringe, Aufgabe) steht in audio.c.
 */
#define AMX_BLK   1024          /* Ausgabebloecke: 1024 Stereo-Frames = 4096 Byte = ein Puffer der Treiber */
#define AMX_RING  8192          /* Frames je Stream-Ring (Zweierpotenz) */
#define AMX_VOR   64            /* Vorlauf: Zaehler beginnen hier, davor liegen Nullen (Filter-Vorgeschichte) */

/* Art der Umrechnung von Quell- auf Ausgaberate: 0 = gleiche Rate (kopieren), 1 = Sinc 56 Stuetzstellen (Quelle < Ausgang),
 * 2 = Sinc 112 (Quelle bis 2x Ausgang), -1 = nicht unterstuetzt. */
int      amx_art(uint32_t src, uint32_t dst);
int      amx_halb(int art);                         /* halbe Filterlaenge = Vor-/Nachlauf in Quell-Frames */
uint64_t amx_schritt(uint32_t src, uint32_t dst);   /* Quell-Frames je Ausgabe-Frame, Q24 */

/* AMX_BLK Ausgabe-Frames aus dem Ring (Stereo int16, ring[2*(idx & (AMX_RING-1))]) ab Position pos (Q24, absolut) auf L/R addieren. */
void amx_block_mischen(const int16_t* ring, uint64_t pos, uint64_t schritt, int art, int32_t* L, int32_t* R);

/* Summe -> Ausgabe: optional weicher Begrenzer (nur bei mehreren Quellen), Lautstaerke g0..g1 (Q15, linear ueber den Block),
 * TPDF-Dither bei Daempfung, Ausgabe interleaved int16. rng: Zustand des Zufallsgenerators. */
void amx_ausgabe(const int32_t* L, const int32_t* R, int begrenzen, uint32_t g0, uint32_t g1, uint32_t* rng, int16_t* aus);

uint32_t amx_lautstaerke_q15(uint8_t prozent);      /* 0..100 -> 0..32768 */
#endif
