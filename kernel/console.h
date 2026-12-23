/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef CONSOLE_H
#define CONSOLE_H

#include <stdint.h>

/*
 * Text-Konsole auf dem Framebuffer
 *
 * Emuliert einen Textmodus-Bildschirm mit dem 8x16 Bitmap-Font.
 * Unterstützt Farben, Scrolling, und Cursor-Positionierung.
 */

void console_init(void);
void console_groesse_neu(void);   /* nach UI-Skalierung */
int console_ist_bereit(void);
/* an=1: Textkonsole zeichnet nicht mehr (Desktop laeuft; sonst ueberschreiben Debug-Ausgaben den Bildschirm) */
void console_sperren(int an);
void console_clear(void);
void console_bericht_zeigen(const char* const* zeilen, int n);   /* Haenger-Bericht (smp.c) */
void console_putchar(char c);
void console_print(const char* str);
void console_print_hex(uint64_t value);
void console_print_dec(uint64_t value);
void console_set_color(uint32_t fg, uint32_t bg);
void console_set_pos(uint32_t col, uint32_t row);
void console_get_pos(uint32_t* col, uint32_t* row);

/* Printf-ähnlich (vereinfacht: %s, %d, %x, %%) */
void console_printf(const char* fmt, ...);

#endif /* CONSOLE_H */
