/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef FLAC_H
#define FLAC_H
#include <stdint.h>
#include <stddef.h>
/* FLAC (Free Lossless Audio Codec): ganze Datei -> 16-Bit-PCM (verschraenkt), 1 oder 2 Kanaele, 4..32 Bit Quelltiefe.
 * Rueckgabe 0 = ok, -1 = Fehler (*fe = fester Text), -2 = Ausgabe lehnt ab (voll/Speicher). */
typedef int (*flac_aus_fn)(void* ctx, const int16_t* pcm, uint32_t werte);
int flac_alles(const uint8_t* d, size_t n, flac_aus_fn aus, void* ctx, int* kan, int* rate, const char** fe);
#endif
