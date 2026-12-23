/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef JPEG_SCHREIBEN_H
#define JPEG_SCHREIBEN_H
#include <stdint.h>
/* Zeile y des Bildes holen: w Pixel zu 3 Byte (R,G,B) bzw. 1 Byte (grau) */
typedef void (*jpeg_zeile_fn)(void* ctx, int y, uint8_t* zeile);
/* Baseline-JPEG. 0 = ok (*out mit kfree freigeben), -1 = Fehler/zu wenig Speicher */
int jpeg_kodieren(int w, int h, int grau, int dpi, jpeg_zeile_fn zeile, void* ctx, uint8_t** out, uint32_t* n);
#endif
