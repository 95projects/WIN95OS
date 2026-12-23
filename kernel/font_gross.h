/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef FONT_GROSS_H
#define FONT_GROSS_H

#include <stdint.h>

/*
 * 16x24 Bitmap-Schrift ("Gross")
 *
 * Zweite Schriftgroesse fuer WordPad (Phase 9.5). Die vorhandene
 * 8x16-Schrift (font.c) ist die einzige Bitmap-Schrift im Projekt;
 * fuer eine echte zweite Groesse reicht Hochskalieren nicht (grobe,
 * verzerrte Pixel) -- also wurde diese Schrift eigens aus einer
 * echten TrueType-Schrift (DejaVu Sans Mono) auf ein 16x24-Pixelraster
 * gerastert (Freetype-Rendering + Schwellwert, ausserhalb des Kernels
 * mit Python/PIL erzeugt, danach von Hand in dieses Format uebertragen).
 * Das ist dieselbe Technik, mit der auch reale eingebettete Bitmap-
 * Schriften ueblicherweise erzeugt werden.
 *
 * Format: 24 Zeilen pro Zeichen, je Zeile 16 Bit (uint16_t), Bit 15
 * (0x8000) = linkestes Pixel -- gleiche MSB-links-Konvention wie bei
 * der 8x16-Schrift, nur breiter.
 *
 * Abdeckung: ASCII 32-126, Euro (128), Latin-1 160-255, genau wie die 8x16-Schrift
 * (Zeichen 127 und 129-160 leer).
 */

#define FONT_GROSS_WIDTH  16
#define FONT_GROSS_HEIGHT 24
#define FONT_GROSS_FIRST  32
#define FONT_GROSS_LAST   255

/* Gibt Pointer auf die 24 uint16_t-Zeilen des Zeichens zurueck, oder
 * NULL falls ausserhalb des abgedeckten Bereichs (Aufrufer soll dann
 * wie bei font_get_glyph auf ein Leerzeichen ausweichen). */
const uint16_t* font_gross_get_glyph(char c);

#endif /* FONT_GROSS_H */
