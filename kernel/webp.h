/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef WEBP_H
#define WEBP_H
#include <stdint.h>
/* WebP-Dekoder (VP8 verlustbehaftet, VP8L verlustfrei, ALPH, Animation). Ausgabe: ARGB mit gerader Alpha (0xAARRGGBB). */
typedef struct webp webp_t;
webp_t* webp_neu(const uint8_t* d, uint32_t n);     /* 0 bei Fehler; d muss bis webp_frei gueltig bleiben */
void webp_masse(const webp_t* w, int* breite, int* hoehe, int* animiert, int* frames);
/* naechstes Bild (bei Animation: Leinwand nach Zusammensetzen, danach dauer_ms); bei Standbild immer dasselbe. 1 = ok */
int webp_naechstes(webp_t* w, uint32_t* leinwand, int* dauer_ms);
void webp_zurueck(webp_t* w);
void webp_frei(webp_t* w);
/* nur die Masse aus dem Kopf (ohne Dekodierung); 1 = ist WebP */
int webp_kopf(const uint8_t* d, uint32_t n, int* breite, int* hoehe, int* animiert);
#endif
