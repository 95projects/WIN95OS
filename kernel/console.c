/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "console.h"
#include "framebuffer.h"
#include "font.h"
#include "string.h"
#include <stdarg.h>

static uint32_t con_cols;       /* Zeichen pro Zeile */
static uint32_t con_rows;       /* Zeilen gesamt */
static uint32_t con_cur_col;    /* Aktuelle Spalte */
static uint32_t con_cur_row;    /* Aktuelle Zeile */
static uint32_t con_fg_color;   /* Vordergrundfarbe */
static uint32_t con_bg_color;   /* Hintergrundfarbe */
static int con_gesperrt = 0;    /* 1 = GUI laeuft: Konsole/serielle Spiegelung zeichnet nichts mehr */
static int con_bereit = 0;      /* siehe console_ist_bereit() */

/* "Dirty"-Zeilenbereich (in Pixel-Y) seit dem letzten Zuruecksetzen —
 * siehe console_print()/console_printf() und fb_present_rect() in
 * framebuffer.c fuer die Begruendung (nur den tatsaechlich
 * beschriebenen Bereich an den Bildschirm uebertragen statt bei jeder
 * einzelnen Boot-Log-Zeile den kompletten Framebuffer). */
static uint32_t dirty_top;
static uint32_t dirty_bottom;   /* exklusiv */
static int      dirty_aktiv = 0;

static void dirty_reset(void) { dirty_aktiv = 0; }

static void dirty_mark(uint32_t y, uint32_t h) {
    if (!dirty_aktiv) {
        dirty_top = y;
        dirty_bottom = y + h;
        dirty_aktiv = 1;
        return;
    }
    if (y < dirty_top) dirty_top = y;
    if (y + h > dirty_bottom) dirty_bottom = y + h;
}

/* Verschachtelungstiefe: console_printf() ruft fuer %s/Zahlen intern
 * wieder console_print()/console_putchar() auf. Ohne diese Zaehlung
 * wuerde der innere Aufruf den Dirty-Bereich des aeusseren Aufrufs
 * zuruecksetzen UND vorzeitig praesentieren, bevor der aeussere Aufruf
 * fertig ist -- bereits gezeichnete, aber noch nicht praesentierte
 * Teile (z.B. der Text VOR einem "%s") wuerden dadurch nie auf den
 * sichtbaren Bildschirm uebertragen. Nur der AEUSSERSTE Aufruf setzt
 * zurueck und praesentiert. */
static int con_print_tiefe = 0;

static void con_print_enter(void) {
    if (con_print_tiefe == 0) dirty_reset();
    con_print_tiefe++;
}

static void con_print_exit(void) {
    con_print_tiefe--;
    if (con_print_tiefe == 0 && dirty_aktiv) {
        fb_present_rect(dirty_top, dirty_bottom - dirty_top);
        dirty_aktiv = 0;
    }
}

void console_init(void) {
    con_cols = fb_get_width() / FONT_WIDTH;
    con_rows = fb_get_height() / FONT_HEIGHT;
    con_cur_col = 0;
    con_cur_row = 0;
    con_fg_color = COLOR_WHITE;
    con_bg_color = COLOR_BLACK;
    con_bereit = 1;
}

/* Nach einer UI-Skalierungsaenderung: Zeichenraster und Schreibmarke an die neue logische Groesse anpassen. */
void console_groesse_neu(void) {
    con_cols = fb_get_width() / FONT_WIDTH;
    con_rows = fb_get_height() / FONT_HEIGHT;
    if (con_cur_col >= con_cols) con_cur_col = 0;
    if (con_cur_row >= con_rows) con_cur_row = con_rows ? con_rows - 1 : 0;
}

/* Fuer andere Subsysteme (z.B. serial.c), die erst NACH Anzeige-Init
 * sicher auf den Bildschirm schreiben duerfen — vorher ist fb_* noch
 * nicht aufgesetzt, ein Schreibversuch koennte abstuerzen. */
int console_ist_bereit(void) {
    /* Gesperrt (GUI laeuft) = fuer alle Aufrufer wie "nicht vorhanden": keine Bildschirmausgabe, keine Wartepausen (z.B. xhci_debug_pause) */
    return con_bereit && !con_gesperrt;
}

void console_set_color(uint32_t fg, uint32_t bg) {
    con_fg_color = fg;
    con_bg_color = bg;
}

void console_set_pos(uint32_t col, uint32_t row) {
    if (col < con_cols) con_cur_col = col;
    if (row < con_rows) con_cur_row = row;
}

void console_get_pos(uint32_t* col, uint32_t* row) {
    if (col) *col = con_cur_col;
    if (row) *row = con_cur_row;
}

void console_clear(void) {
    if (con_gesperrt) return;   /* GUI laeuft: nie den Desktop schwarz machen */
    fb_clear(con_bg_color);
    con_cur_col = 0;
    con_cur_row = 0;
}

/* Ein Zeichen an Position (col, row) zeichnen */
static void draw_char(uint32_t col, uint32_t row, char c, uint32_t fg, uint32_t bg) {
    const uint8_t* glyph = font_get_glyph(c);
    uint32_t px = col * FONT_WIDTH;
    uint32_t py = row * FONT_HEIGHT;

    for (uint32_t y = 0; y < FONT_HEIGHT; y++) {
        uint8_t line = glyph[y];
        for (uint32_t x = 0; x < FONT_WIDTH; x++) {
            uint32_t color = (line & (0x80 >> x)) ? fg : bg;
            fb_put_pixel(px + x, py + y, color);
        }
    }
    dirty_mark(py, FONT_HEIGHT);
}

/* Alle Zeilen eins nach oben scrollen */
static void console_scroll(void) {
    /* Einfache Variante: letzte Zeile leeren, Cursor zurücksetzen.
     * Echtes Pixel-Scrolling kommt in einer späteren Phase. */

    /* Letzte Zeile leeren */
    uint32_t last_row_y = (con_rows - 1) * FONT_HEIGHT;
    fb_fill_rect(0, last_row_y, fb_get_width(), FONT_HEIGHT, con_bg_color);
    dirty_mark(last_row_y, FONT_HEIGHT);

    con_cur_row = con_rows - 1;
}

void console_sperren(int an) { con_gesperrt = an; }

void console_putchar(char c) {
    if (con_gesperrt) return;
    if (c == '\n') {
        con_cur_col = 0;
        con_cur_row++;
    } else if (c == '\r') {
        con_cur_col = 0;
    } else if (c == '\t') {
        con_cur_col = (con_cur_col + 8) & ~7;
    } else if (c == '\b') {
        if (con_cur_col > 0) {
            con_cur_col--;
            draw_char(con_cur_col, con_cur_row, ' ', con_fg_color, con_bg_color);
        }
    } else {
        draw_char(con_cur_col, con_cur_row, c, con_fg_color, con_bg_color);
        con_cur_col++;
    }

    /* Zeilenumbruch */
    if (con_cur_col >= con_cols) {
        con_cur_col = 0;
        con_cur_row++;
    }

    /* Scrollen wenn nötig */
    if (con_cur_row >= con_rows) {
        console_scroll();
    }
}

void console_print(const char* str) {
    /* Boot-Log/Konsole muss WAEHREND des Hochfahrens sichtbar
     * bleiben — ohne ein Praesentieren hier wuerde mit der
     * Doppelpufferung (framebuffer.c) erst am Ende der komplette
     * Bootverlauf auf einen Schlag erscheinen, statt live
     * mitzulaufen wie bisher. NICHT mehr der komplette Bildschirm
     * (fb_present()), sondern nur der tatsaechlich beschriebene
     * Zeilenbereich (fb_present_rect(), siehe dortigen Kommentar in
     * framebuffer.c fuer die auf echter Hardware beobachtete
     * extreme Traegheit + Tearing durch volle 3-MB-Kopien pro
     * einzelner Boot-Log-Zeile). */
    con_print_enter();
    while (*str) {
        console_putchar(*str++);
    }
    con_print_exit();
}

void console_print_hex(uint64_t value) {
    const char hex[] = "0123456789ABCDEF";
    console_print("0x");

    /* Führende Nullen bestimmen */
    int started = 0;
    for (int i = 60; i >= 0; i -= 4) {
        uint8_t nibble = (value >> i) & 0xF;
        if (nibble || started || i == 0) {
            console_putchar(hex[nibble]);
            started = 1;
        }
    }
}

void console_print_dec(uint64_t value) {
    if (value == 0) {
        console_putchar('0');
        return;
    }

    char buf[21]; /* Max 20 Ziffern für uint64_t */
    int pos = 0;

    while (value > 0) {
        buf[pos++] = '0' + (value % 10);
        value /= 10;
    }

    /* Rückwärts ausgeben */
    for (int i = pos - 1; i >= 0; i--) {
        console_putchar(buf[i]);
    }
}

/* Vereinfachtes printf: %s, %d, %u, %x, %p, %c, %% */
void console_printf(const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    con_print_enter();

    while (*fmt) {
        if (*fmt == '%') {
            fmt++;
            switch (*fmt) {
                case 's': {
                    const char* s = va_arg(args, const char*);
                    console_print(s ? s : "(null)");
                    break;
                }
                case 'd': {
                    int val = va_arg(args, int);
                    if (val < 0) {
                        console_putchar('-');
                        console_print_dec((uint64_t)(-(long long)val));
                    } else {
                        console_print_dec((uint64_t)val);
                    }
                    break;
                }
                case 'u': {
                    uint64_t val = va_arg(args, uint64_t);
                    console_print_dec(val);
                    break;
                }
                case 'x':
                case 'p': {
                    uint64_t val = va_arg(args, uint64_t);
                    console_print_hex(val);
                    break;
                }
                case 'c': {
                    char c = (char)va_arg(args, int);
                    console_putchar(c);
                    break;
                }
                case '%':
                    console_putchar('%');
                    break;
                default:
                    console_putchar('%');
                    console_putchar(*fmt);
                    break;
            }
        } else {
            console_putchar(*fmt);
        }
        fmt++;
    }

    va_end(args);
    con_print_exit();
}

/* Haenger-Bericht: schreibt Textzeilen oben links direkt ins Bild, auch bei gesperrter Konsole, und schickt sie sofort an den Bildschirm.
 * Lockfrei gedacht fuer einen Kern, der das Einfrieren eines anderen sieht. */
void console_bericht_zeigen(const char* const* zeilen, int n) {
    fb_clip_aufheben(); fb_ziel_zuruecksetzen();   /* der eingefrorene Kern kann mitten in einer Zeichnung mit Clip/Ersatzziel stecken */
    uint32_t w = 0; for (int i = 0; i < n; i++) { uint32_t l = 0; while (zeilen[i][l]) l++; if (l > w) w = l; }
    uint32_t px_w = (w + 2) * FONT_WIDTH, px_h = (uint32_t)n * FONT_HEIGHT + 8;
    fb_fill_rect(0, 0, px_w, px_h, 0x00A00000u);
    for (int i = 0; i < n; i++) {
        for (uint32_t c = 0; zeilen[i][c]; c++) {
            const uint8_t* glyph = font_get_glyph(zeilen[i][c]);
            uint32_t bx = (c + 1) * FONT_WIDTH, by = 4 + (uint32_t)i * FONT_HEIGHT;
            for (uint32_t y = 0; y < FONT_HEIGHT; y++)
                for (uint32_t x = 0; x < FONT_WIDTH; x++)
                    if (glyph[y] & (0x80 >> x)) fb_put_pixel(bx + x, by + y, 0x00FFFFFFu);
        }
    }
    fb_present_rect(0, px_h);
}
