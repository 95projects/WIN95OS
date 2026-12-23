/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef CSSFILTER_H
#define CSSFILTER_H
#include <stdint.h>

/* CSS-Filter (filter: blur() brightness() contrast() grayscale() sepia() saturate() hue-rotate() invert() opacity() drop-shadow()) auf einem
 * Bild mit vormultipliziertem Alpha (0xAARRGGBB, Farben schon mit Alpha multipliziert). Ganzzahl-Rechnung, kein Gleitkomma. */

/* Wie weit der Filter ueber den Rand des Inhalts hinausmalt (Pixel): Unschaerfe und Schlagschatten */
int  filter_rand(const char* filter, int font_px);
/* Filterliste anwenden; tmp = Arbeitsspeicher fuer 2*w*h Pixel (Unschaerfe, Schlagschatten). Rueckgabe 0, wenn nichts zu tun war. */
int  filter_anwenden(uint32_t* px, int w, int h, const char* filter, int font_px, uint32_t* tmp);
/* Unschaerfe allein (Radius in Pixeln) auf vormultipliziertem ARGB */
void filter_unschaerfe(uint32_t* px, int w, int h, int radius, uint32_t* tmp);
#endif
