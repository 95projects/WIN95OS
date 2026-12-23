/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef FONT_H
#define FONT_H

#include <stdint.h>

/*
 * 8x16 Bitmap Font
 *
 * Jedes Zeichen ist 8 Pixel breit, 16 Pixel hoch.
 * Gespeichert als 16 Bytes pro Zeichen (1 Byte = 1 Zeile, MSB = links).
 *
 * Abdeckung: ASCII 32-126, Euro (128), Latin-1 160-255
 */

#define FONT_WIDTH  8
#define FONT_HEIGHT 16
#define FONT_FIRST  32   /* Erstes Zeichen (Leerzeichen) */
#define FONT_LAST   255  /* Letztes Zeichen (Latin-1 ydieresis); 128 = Euro */

/* Gibt Pointer auf die 16 Bytes des Zeichens zurück, oder NULL */
const uint8_t* font_get_glyph(char c);

/* UTF-8 (Nov 2026): naechstes Zeichen ab s[*i] (bis NUL; *i rueckt vor) als Zellenglyphe. Rueckgabe: 16 Byte je Zelle
 * (Latin-1 aus der Bitmap-Schrift, alles andere aus den TrueType-Systemschriften, gepuffert); *zellen = 1 oder 2 (CJK/Emoji). */
const uint8_t* font_utf8_glyph(const char* s, int* i, int* zellen);
const uint8_t* font_cp_glyph(uint32_t cp, int* zellen);
/* Anzahl Zellen eines UTF-8-Texts (bis NUL bzw. n Byte, n < 0 = NUL) */
int font_utf8_zellen(const char* s, int n);
/* Text (UTF-8) direkt auf den Bildschirm (Zellraster 8x16). bg < 0: durchsichtig; schatten: schwarzer Schatten +1/+1; maxz < 0: unbegrenzt.
 * Rueckgabe: gezeichnete Zellen. */
int font_text_fb(int x, int y, const char* s, uint32_t fg, int64_t bg, int schatten, int maxz);

#endif /* FONT_H */
