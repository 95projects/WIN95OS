/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef AVIF_H
#define AVIF_H
#include <stdint.h>
/* AVIF-Dekoder: ISOBMFF/HEIF-Container (Einzelbild, Raster/grid, Alpha-Hilfsbild, irot/imir/clap) und Bildfolgen (avis) auf dem AV1-Dekoder av1.c.
 * Ausgabe: ARGB mit gerader Alpha. */
typedef struct avif avif_t;
avif_t* avif_neu(const uint8_t* d, uint32_t n);     /* d bleibt bis avif_frei gueltig; 0 = Fehler (avif_fehler()) */
void avif_masse(const avif_t* a, int* breite, int* hoehe, int* animiert, int* frames);
int avif_naechstes(avif_t* a, uint32_t* argb, int* dauer_ms);   /* 1 = ok; bei Standbild immer dasselbe Bild */
void avif_frei(avif_t* a);
const char* avif_fehler(void);
int avif_kopf(const uint8_t* d, uint32_t n, int* breite, int* hoehe, int* animiert);   /* 1 = AVIF (ftyp avif/avis) mit Massen aus ispe */
int avif_erkennen(const uint8_t* d, uint32_t n);
#endif
