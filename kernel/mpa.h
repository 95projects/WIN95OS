/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef MPA_H
#define MPA_H
#include <stdint.h>
#include <stddef.h>
/*
 * MP3-Dekoder (MPEG-1/2/2.5 Layer III), eigener Code nach der Norm ISO 11172-3 / 13818-3. Gleitkomma -> wird mit SSE2 uebersetzt (QJS_C_SRC).
 * Nicht unterstuetzt: Layer I/II, Freiformat (Bitrate 0). Stereo: L/R, Mitte/Seite, Intensity (letzteres nur mit Normwerten geprueft, nicht mit Dateien).
 * Die Ausgabe kommt frameweise ueber aus(ctx, pcm, werte) (verschraenkte 16-Bit-Werte); Rueckgabe <0 bricht ab.
 * *ende_abzug = Frames, die der Aufrufer am Ende wieder abschneiden soll (LAME-Kopf: Encoder-Auffuellung). Der Anfang wird intern uebersprungen.
 * Rueckgabe 0 = ok.
 */
typedef int (*mpa_aus_fn)(void* ctx, const int16_t* pcm, uint32_t werte);
int mpa_alles(const uint8_t* d, size_t n, mpa_aus_fn aus, void* ctx, int* kan, int* rate, uint32_t* ende_abzug, const char** fehler);
#endif
