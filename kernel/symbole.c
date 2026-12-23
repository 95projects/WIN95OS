/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * Gemeinsamer Symbol-Baustein - siehe symbole.h.
 *
 * Teil 1: die aelteren Symbole aus desktop.c (32x32) und schnellstart.c (16x16), unveraendert umgezogen.
 * Teil 2: neue Symbole als Pixel-Tabellen + EINE Zeichenfunktion (tabelle_zeichnen).
 * Teil 3: Zuordnung Symbol-ID -> Zeichenweg, eingebaute Programme, Programmsymbol.
 */
#include "symbole.h"
#include "framebuffer.h"
#include "pe_icon.h"
#include "string.h"

/* ═══ Teil 1: umgezogene fb-Symbole ═══ */

/* aus desktop.c: Arbeitsplatz 32x32 */
static void alt_arbeitsplatz_32(int32_t x, int32_t y) {
    /* Monitor */
    fb_fill_rect(x + 4, y + 2, 24, 18, 0x00808080);    /* Gehäuse */
    fb_fill_rect(x + 6, y + 4, 20, 13, 0x00000080);     /* Bildschirm (blau) */
    fb_draw_rect(x + 4, y + 2, 24, 18, 0x00404040);     /* Rand */
    /* Fuß */
    fb_fill_rect(x + 12, y + 20, 8, 3, 0x00808080);
    fb_fill_rect(x + 8, y + 23, 16, 2, 0x00808080);
    /* Desktop auf dem Bildschirm */
    fb_fill_rect(x + 7, y + 5, 18, 11, 0x00008080);     /* Teal */
    fb_draw_hline(x + 7, y + 14, 18, 0x00C0C0C0);       /* Mini-Taskbar */
}

/* aus desktop.c: Papierkorb 32x32 */
static void alt_papierkorb_32(int32_t x, int32_t y) {
    /* Mülleimer */
    fb_fill_rect(x + 8, y + 6, 16, 20, 0x00C0C0C0);     /* Körper */
    fb_draw_rect(x + 8, y + 6, 16, 20, 0x00404040);
    /* Deckel */
    fb_fill_rect(x + 6, y + 3, 20, 4, 0x00808080);
    fb_draw_rect(x + 6, y + 3, 20, 4, 0x00404040);
    fb_fill_rect(x + 13, y + 1, 6, 3, 0x00808080);
    /* Streifen */
    fb_draw_vline(x + 12, y + 8, 16, 0x00404040);
    fb_draw_vline(x + 16, y + 8, 16, 0x00404040);
    fb_draw_vline(x + 20, y + 8, 16, 0x00404040);
}

/* aus desktop.c: Ordner 32x32. Dez 2026: gelb wie bei Windows 95 (vorher 0x0000DDFF = tuerkis, obwohl als
 * "gelber Ordner" gedacht; die Farbe war kein RGB/BGR-Tausch - den gleicht framebuffer.c ohnehin aus). */
#define ORDNER_KOERPER 0x00FFDD00   /* gelb */
#define ORDNER_LASCHE  0x00E0C000   /* etwas dunkler */
#define ORDNER_RAND    0x00808000   /* oliv */
static void alt_ordner_32(int32_t x, int32_t y) {
    /* Ordner (groß) */
    fb_fill_rect(x + 2, y + 6, 10, 4, ORDNER_LASCHE);    /* Tab */
    fb_fill_rect(x + 2, y + 8, 28, 18, ORDNER_KOERPER);  /* Körper */
    fb_draw_rect(x + 2, y + 8, 28, 18, ORDNER_RAND);     /* Rand */
    fb_draw_hline(x + 2, y + 6, 10, ORDNER_RAND);
    fb_draw_vline(x + 2, y + 6, 2, ORDNER_RAND);
    fb_draw_vline(x + 11, y + 6, 2, ORDNER_RAND);
}

/* aus desktop.c: Eingabeaufforderung 32x32 */
static void alt_cmd_32(int32_t x, int32_t y) {
    /* Schwarzes Fenster */
    fb_fill_rect(x + 3, y + 3, 26, 22, 0x00000000);
    fb_draw_rect(x + 3, y + 3, 26, 22, 0x00C0C0C0);
    /* Titelleiste */
    fb_fill_rect(x + 4, y + 4, 24, 3, 0x00808080);
    /* Prompt "C:\>" */
    fb_put_pixel(x + 6, y + 10, 0x00C0C0C0);
    fb_put_pixel(x + 8, y + 10, 0x00C0C0C0);
    fb_put_pixel(x + 10, y + 10, 0x00C0C0C0);
    fb_draw_hline(x + 6, y + 12, 8, 0x00C0C0C0);
    /* Blinkender Cursor */
    fb_fill_rect(x + 16, y + 10, 2, 4, 0x00C0C0C0);
}

static void alt_cmd_16(int32_t x, int32_t y);
/* Dez 2026: Terminal = Eingabeaufforderung mit kleinem 9-poligem COM-Stecker (D-Sub) unten links */
static void com_stecker(int32_t x, int32_t y, int breite, int hoehe, int pins_oben, int pins_unten) {
    for (int r = 0; r < hoehe; r++) {                      /* Trapez: oben breiter */
        int ein = r * 2 / hoehe + (r == hoehe - 1 ? 1 : 0);
        uint32_t f = (r == 0 || r == hoehe - 1) ? 0x00303030 : 0x00D0D0D0;
        fb_draw_hline(x + ein, y + r, (uint32_t)(breite - 2 * ein), f);
        if (r > 0 && r < hoehe - 1) { fb_put_pixel(x + ein, y + r, 0x00303030); fb_put_pixel(x + breite - 1 - ein, y + r, 0x00303030); }
    }
    int r1 = hoehe / 3, r2 = hoehe - 1 - hoehe / 3;
    for (int i = 0; i < pins_oben; i++) fb_put_pixel(x + breite / 2 - pins_oben + 1 + i * 2 - (pins_oben % 2 ? 0 : 0), y + r1, 0x00000080);
    for (int i = 0; i < pins_unten; i++) fb_put_pixel(x + breite / 2 - pins_unten + 2 + i * 2, y + r2, 0x00000080);
}
static void alt_terminal_32(int32_t x, int32_t y) { alt_cmd_32(x, y); com_stecker(x + 1, y + 21, 15, 9, 5, 4); }
static void alt_terminal_16(int32_t x, int32_t y) { alt_cmd_16(x, y); com_stecker(x, y + 10, 9, 6, 3, 2); }

/* Dez 2026: Zeichentabelle = kleines Fenster mit Zeichenraster, ein Feld markiert ("A") */
static void alt_zeichentabelle_32(int32_t x, int32_t y) {
    fb_fill_rect(x + 2, y + 3, 28, 24, 0x00C0C0C0);
    fb_draw_rect(x + 2, y + 3, 28, 24, 0x00000000);
    fb_fill_rect(x + 3, y + 4, 26, 4, 0x00000080);           /* Titelleiste */
    fb_fill_rect(x + 4, y + 10, 24, 15, 0x00FFFFFF);
    for (int i = 0; i <= 4; i++) fb_draw_vline(x + 4 + i * 6, y + 10, 15, 0x00808080);
    for (int j = 0; j <= 3; j++) fb_draw_hline(x + 4, y + 10 + j * 5, 25, 0x00808080);
    for (int j = 0; j < 3; j++) for (int i = 0; i < 4; i++) if (!(i == 1 && j == 1)) fb_put_pixel(x + 7 + i * 6, y + 12 + j * 5, 0x00000000);
    fb_fill_rect(x + 11, y + 16, 5, 4, 0x00000080);           /* markiertes Feld */
    fb_put_pixel(x + 13, y + 16, 0x00FFFFFF);                /* kleines "A" */
    fb_put_pixel(x + 12, y + 17, 0x00FFFFFF); fb_put_pixel(x + 14, y + 17, 0x00FFFFFF);
    fb_draw_hline(x + 12, y + 18, 3, 0x00FFFFFF);
    fb_put_pixel(x + 12, y + 19, 0x00FFFFFF); fb_put_pixel(x + 14, y + 19, 0x00FFFFFF);
}
static void alt_zeichentabelle_16(int32_t x, int32_t y) {
    fb_fill_rect(x + 1, y + 2, 14, 12, 0x00FFFFFF);
    fb_draw_rect(x + 1, y + 2, 14, 12, 0x00000000);
    fb_fill_rect(x + 2, y + 3, 12, 2, 0x00000080);
    for (int i = 1; i < 3; i++) fb_draw_vline(x + 1 + i * 5, y + 5, 8, 0x00808080);
    fb_draw_hline(x + 2, y + 9, 12, 0x00808080);
    fb_fill_rect(x + 7, y + 10, 4, 3, 0x00000080);
}


/* Dez 2026: Telefon = Handapparat mit Tastenfeld; SMS-Datei = Umschlag mit kleiner Sprechblase */
static void alt_telefon_32(int32_t x, int32_t y) {
    fb_fill_rect(x + 8, y + 2, 16, 28, 0x00808080);
    fb_draw_rect(x + 8, y + 2, 16, 28, 0x00000000);
    fb_fill_rect(x + 10, y + 5, 12, 8, 0x00000080);                       /* Anzeige */
    fb_fill_rect(x + 12, y + 7, 8, 1, 0x0080C0FF);
    for (int r = 0; r < 4; r++) for (int c = 0; c < 3; c++)
        fb_fill_rect(x + 10 + c * 4, y + 15 + r * 3, 3, 2, 0x00C0C0C0);   /* Tasten */
}
static void alt_telefon_16(int32_t x, int32_t y) {
    fb_fill_rect(x + 4, y + 1, 9, 14, 0x00808080);
    fb_draw_rect(x + 4, y + 1, 9, 14, 0x00000000);
    fb_fill_rect(x + 6, y + 3, 5, 3, 0x00000080);
    for (int r = 0; r < 3; r++) for (int c = 0; c < 3; c++) fb_put_pixel(x + 6 + c * 2, y + 8 + r * 2, 0x00C0C0C0);
}
/* Dez 2026: Uhr (Retro Watch) = Digitaluhr am Armband: Band oben/unten, Gehaeuse, gruene LCD-Anzeige, Taste rechts */
static void alt_retrowatch_32(int32_t x, int32_t y) {
    fb_fill_rect(x + 10, y + 0, 12, 8, 0x00404040);                        /* Band oben */
    fb_fill_rect(x + 10, y + 24, 12, 8, 0x00404040);                       /* Band unten */
    for (int i = 0; i < 3; i++) { fb_fill_rect(x + 12, y + 1 + i * 2, 8, 1, 0x00808080); fb_fill_rect(x + 12, y + 26 + i * 2, 8, 1, 0x00808080); }
    fb_fill_rect(x + 5, y + 7, 22, 18, 0x00C0C0C0);                        /* Gehaeuse */
    fb_draw_hline(x + 5, y + 7, 22, 0x00FFFFFF); fb_draw_vline(x + 5, y + 7, 18, 0x00FFFFFF);
    fb_draw_hline(x + 5, y + 24, 22, 0x00000000); fb_draw_vline(x + 26, y + 7, 18, 0x00000000);
    fb_fill_rect(x + 27, y + 13, 2, 6, 0x00808080);                        /* Taste */
    fb_fill_rect(x + 8, y + 10, 16, 12, 0x0090B090);                       /* LCD */
    fb_draw_rect(x + 8, y + 10, 16, 12, 0x00204020);
    static const uint8_t zf[4] = { 0x06, 0x5B, 0x3F, 0x6D };               /* 7-Segment: 1 2 0 5 (gfedcba) */
    for (int i = 0; i < 4; i++) {
        int32_t dx = x + 9 + i * 3 + (i >= 2 ? 2 : 0), dy = y + 13; uint8_t m = zf[i];
        if (m & 0x01) fb_fill_rect(dx, dy, 2, 1, 0x00102010);
        if (m & 0x02) fb_fill_rect(dx + 1, dy, 1, 3, 0x00102010);
        if (m & 0x04) fb_fill_rect(dx + 1, dy + 3, 1, 3, 0x00102010);
        if (m & 0x08) fb_fill_rect(dx, dy + 5, 2, 1, 0x00102010);
        if (m & 0x10) fb_fill_rect(dx, dy + 3, 1, 3, 0x00102010);
        if (m & 0x20) fb_fill_rect(dx, dy, 1, 3, 0x00102010);
        if (m & 0x40) fb_fill_rect(dx, dy + 2, 2, 1, 0x00102010);
    }
    fb_put_pixel(x + 15, y + 15, 0x00102010); fb_put_pixel(x + 15, y + 17, 0x00102010);   /* Doppelpunkt */
}
static void alt_retrowatch_16(int32_t x, int32_t y) {
    fb_fill_rect(x + 5, y + 0, 6, 4, 0x00404040);
    fb_fill_rect(x + 5, y + 12, 6, 4, 0x00404040);
    fb_fill_rect(x + 2, y + 3, 11, 10, 0x00C0C0C0);
    fb_draw_rect(x + 2, y + 3, 11, 10, 0x00000000);
    fb_fill_rect(x + 13, y + 6, 1, 4, 0x00808080);
    fb_fill_rect(x + 4, y + 5, 7, 6, 0x0090B090);
    fb_fill_rect(x + 5, y + 6, 1, 4, 0x00102010); fb_fill_rect(x + 9, y + 6, 1, 4, 0x00102010);
    fb_put_pixel(x + 7, y + 7, 0x00102010); fb_put_pixel(x + 7, y + 9, 0x00102010);
}

static void alt_sms_32(int32_t x, int32_t y) {
    fb_fill_rect(x + 3, y + 7, 26, 18, 0x00FFFFFF);
    fb_draw_rect(x + 3, y + 7, 26, 18, 0x00000000);
    for (int i = 0; i < 13; i++) { fb_put_pixel(x + 4 + i, y + 8 + i * 5 / 13, 0x00000000); fb_put_pixel(x + 27 - i, y + 8 + i * 5 / 13, 0x00000000); }   /* Umschlagklappe */
    fb_fill_rect(x + 6, y + 17, 10, 1, 0x00808080); fb_fill_rect(x + 6, y + 20, 14, 1, 0x00808080);
    fb_fill_rect(x + 20, y + 15, 10, 7, 0x000040D0);                       /* Sprechblase */
    fb_fill_rect(x + 22, y + 22, 3, 3, 0x000040D0);
    fb_fill_rect(x + 22, y + 17, 6, 1, 0x00FFFFFF); fb_fill_rect(x + 22, y + 19, 4, 1, 0x00FFFFFF);
}
static void alt_sms_16(int32_t x, int32_t y) {
    fb_fill_rect(x + 1, y + 3, 14, 10, 0x00FFFFFF);
    fb_draw_rect(x + 1, y + 3, 14, 10, 0x00000000);
    for (int i = 0; i < 7; i++) { fb_put_pixel(x + 2 + i, y + 4 + i / 3, 0x00000000); fb_put_pixel(x + 13 - i, y + 4 + i / 3, 0x00000000); }
    fb_fill_rect(x + 9, y + 8, 6, 5, 0x000040D0);
}

/* aus desktop.c: allgemeines Programmsymbol 32x32 (Fenster-Sinnbild, wenn ein Programm kein eigenes Symbol hat) */
static void alt_programm_32(int32_t x, int32_t y) {
    fb_fill_rect(x + 3, y + 3, 26, 22, 0x00C0C0C0);
    fb_draw_bevel_raised(x + 3, y + 3, 26, 22);
    fb_fill_rect(x + 6, y + 8, 20, 3, 0x00000080);      /* Titelleiste, blau */
    fb_fill_rect(x + 6, y + 13, 20, 9, 0x00FFFFFF);     /* "Inhalt" */
    fb_draw_hline(x + 8, y + 16, 12, 0x00808080);
    fb_draw_hline(x + 8, y + 19, 8, 0x00808080);
}

/* aus schnellstart.c: Desktop anzeigen 16x16 (Schreibtisch mit Stift) */
static void alt_desktop_16(int32_t x, int32_t y) {
    fb_fill_rect(x + 1, y + 1, 14, 11, 0x00008080);
    fb_draw_rect(x + 1, y + 1, 14, 11, 0x00000000);
    fb_fill_rect(x + 5, y + 12, 6, 2, 0x00808080);
    fb_fill_rect(x + 3, y + 14, 10, 1, 0x00808080);
    fb_fill_rect(x + 3, y + 3, 4, 4, 0x00FFFFFF);
    fb_draw_rect(x + 3, y + 3, 4, 4, 0x00000000);
}

/* aus schnellstart.c: Ordner 16x16 (Explorer) */
static void alt_ordner_16(int32_t x, int32_t y) {
    fb_fill_rect(x + 1, y + 3, 6, 2, ORDNER_LASCHE);   /* Dez 2026: gelb statt tuerkis, siehe alt_ordner_32 */
    fb_fill_rect(x + 1, y + 4, 14, 10, ORDNER_KOERPER);
    fb_draw_rect(x + 1, y + 4, 14, 10, ORDNER_RAND);
}

/* aus schnellstart.c: Browser 16x16 (Kugel) */
static void alt_browser_16(int32_t x, int32_t y) {
    fb_fill_rect(x + 2, y + 2, 12, 12, 0x00FF8000);
    fb_fill_rect(x + 3, y + 3, 10, 10, 0x000060D0);
    fb_fill_rect(x + 5, y + 5, 4, 3, 0x0000A000);
    fb_fill_rect(x + 9, y + 8, 3, 3, 0x0000A000);
    fb_draw_rect(x + 2, y + 2, 12, 12, 0x00000000);
}

/* aus schnellstart.c: Eingabeaufforderung 16x16 */
static void alt_cmd_16(int32_t x, int32_t y) {
    fb_fill_rect(x + 1, y + 2, 14, 12, 0x00000000);
    fb_draw_rect(x + 1, y + 2, 14, 12, 0x00C0C0C0);
    fb_draw_hline(x + 3, y + 6, 4, 0x00C0C0C0);
    fb_draw_hline(x + 3, y + 9, 3, 0x00C0C0C0);
}

/* aus schnellstart.c: allgemeines Programmsymbol 16x16, Titelleistenfarbe je Name */
static void alt_programm_16(int32_t x, int32_t y, uint32_t titelfarbe) {
    fb_fill_rect(x + 1, y + 2, 14, 12, 0x00C0C0C0);
    fb_draw_rect(x + 1, y + 2, 14, 12, 0x00000000);
    fb_fill_rect(x + 2, y + 3, 12, 3, titelfarbe);
    fb_fill_rect(x + 2, y + 7, 12, 6, 0x00FFFFFF);
    fb_draw_hline(x + 4, y + 9, 7, 0x00808080);
    fb_draw_hline(x + 4, y + 11, 5, 0x00808080);
}

/* aus explorer.c: bisheriges Dokumentsymbol (8x10), im 16er-Feld an derselben Stelle wie vorher in der Zeile */
static void alt_dokument_16(int32_t x, int32_t y) {
    x += 4; y += 3;
    /* Weißes Dokument mit Eselsohr */
    fb_fill_rect(x, y, 8, 10, 0x00FFFFFF);          /* Papier */
    fb_draw_rect(x, y, 8, 10, 0x00808080);           /* Rand */
    fb_fill_rect(x + 5, y, 3, 3, 0x00C0C0C0);       /* Eselsohr */
    fb_draw_hline(x + 2, y + 3, 4, 0x00808080);      /* Textlinie 1 */
    fb_draw_hline(x + 2, y + 5, 4, 0x00808080);      /* Textlinie 2 */
    fb_draw_hline(x + 2, y + 7, 3, 0x00808080);      /* Textlinie 3 */
}

/* aus schnellstart.c (farbe_fuer) */
uint32_t symbol_farbe_fuer(const char* s) {
    static const uint32_t pal[] = { 0x00000080, 0x00006060, 0x00800000, 0x00606000, 0x00600060, 0x00004080 };
    uint32_t h = 7; if (s) while (*s) h = h * 31 + (uint8_t)*s++;
    return pal[h % 6];
}

/* aus programme.c: Symbole der Systemsteuerung (32x32), unveraendert umgezogen */
/* Schlichte Platzhalter-Icons im Stil von desktop.c: flache
 * Formen aus fb_fill_rect/fb_draw_rect, keine externen Bilder. */

static void systst_icon_schloss(int32_t x, int32_t y) {
    fb_draw_rect(x + 9, y + 4, 14, 10, 0x00806000);      /* Buegel */
    fb_fill_rect(x + 6, y + 12, 20, 16, 0x00FFD700);      /* Koerper */
    fb_draw_rect(x + 6, y + 12, 20, 16, 0x00806000);
    fb_fill_rect(x + 14, y + 18, 4, 6, 0x00806000);       /* Schluesselloch */
}

static void systst_icon_schild(int32_t x, int32_t y) {
    /* Schild mit Haken */
    fb_fill_rect(x + 6, y + 3, 20, 14, 0x00C08000);
    fb_fill_rect(x + 8, y + 17, 16, 6, 0x00C08000);
    fb_fill_rect(x + 11, y + 23, 10, 4, 0x00C08000);
    fb_draw_rect(x + 6, y + 3, 20, 14, 0x00604000);
    fb_fill_rect(x + 11, y + 11, 3, 3, 0x00FFFFFF);
    fb_fill_rect(x + 14, y + 14, 3, 3, 0x00FFFFFF);
    fb_fill_rect(x + 17, y + 8, 3, 6, 0x00FFFFFF);
}

static void systst_icon_person(int32_t x, int32_t y) {
    fb_fill_rect(x + 12, y + 4, 8, 8, 0x00E0A070);        /* Kopf */
    fb_draw_rect(x + 12, y + 4, 8, 8, 0x00805030);
    fb_fill_rect(x + 8, y + 14, 16, 14, 0x000060C0);      /* Koerper */
    fb_draw_rect(x + 8, y + 14, 16, 14, 0x00003080);
}

static void systst_icon_anzeige(int32_t x, int32_t y) {
    fb_fill_rect(x + 4, y + 4, 24, 16, 0x00FF6000);
    fb_fill_rect(x + 4, y + 4, 12, 16, 0x00FFA000);
    fb_fill_rect(x + 16, y + 4, 12, 8, 0x00FFD000);
    fb_draw_rect(x + 4, y + 4, 24, 16, 0x00804000);
    fb_fill_rect(x + 12, y + 22, 8, 3, 0x00808080);
}

static void systst_icon_system(int32_t x, int32_t y) {
    fb_fill_rect(x + 4, y + 4, 24, 16, 0x00808080);
    fb_fill_rect(x + 6, y + 6, 20, 12, 0x00000080);
    fb_draw_rect(x + 4, y + 4, 24, 16, 0x00404040);
    fb_fill_rect(x + 12, y + 21, 8, 2, 0x00808080);
    fb_fill_rect(x + 9, y + 24, 14, 2, 0x00808080);
}

static void systst_icon_geraete(int32_t x, int32_t y) {
    /* Schraubenschluessel */
    fb_fill_rect(x + 6, y + 20, 6, 6, 0x00707070);
    fb_fill_rect(x + 10, y + 16, 14, 4, 0x00A0A0A0);
    fb_draw_rect(x + 10, y + 16, 14, 4, 0x00404040);
    fb_fill_rect(x + 20, y + 6, 8, 8, 0x00A0A0A0);
    fb_draw_rect(x + 20, y + 6, 8, 8, 0x00404040);
}

static void systst_icon_software(int32_t x, int32_t y) {
    fb_fill_rect(x + 5, y + 4, 22, 24, 0x000090D0);       /* Diskette */
    fb_draw_rect(x + 5, y + 4, 22, 24, 0x00003060);
    fb_fill_rect(x + 9, y + 4, 12, 8, 0x00C0C0C0);
    fb_fill_rect(x + 8, y + 18, 16, 8, 0x00FFFFFF);
}

static void systst_icon_maus(int32_t x, int32_t y) {
    fb_fill_rect(x + 10, y + 4, 12, 20, 0x00E0E0E0);
    fb_draw_rect(x + 10, y + 4, 12, 20, 0x00404040);
    fb_draw_vline(x + 16, y + 4, 8, 0x00404040);
}

static void systst_icon_fingerabdruck(int32_t x, int32_t y) {
    /* Fingerkuppe aus konzentrischen Bogen (eigene, schlichte Form) */
    fb_fill_rect(x + 6, y + 3, 20, 26, 0x00E8D0B0);
    fb_draw_rect(x + 6, y + 3, 20, 26, 0x00404040);
    for (int k = 0; k < 4; k++) fb_draw_rect(x + 9 + k * 2, y + 7 + k * 2, 14 - k * 4, 18 - k * 3, 0x00804020);
}

static void systst_icon_usb(int32_t x, int32_t y) {
    /* Stecker: Griff oben, zwei Kontaktstifte unten — grob an das
     * bekannte USB-Symbol angelehnt, ohne den geschuetzten Trident
     * nachzubilden. */
    fb_fill_rect(x + 8, y + 4, 16, 10, 0x00C0C0C0);
    fb_draw_rect(x + 8, y + 4, 16, 10, 0x00404040);
    fb_fill_rect(x + 11, y + 14, 4, 10, 0x00A0A0A0);
    fb_fill_rect(x + 17, y + 14, 4, 10, 0x00A0A0A0);
    fb_draw_rect(x + 11, y + 14, 4, 10, 0x00404040);
    fb_draw_rect(x + 17, y + 14, 4, 10, 0x00404040);
}

static void systst_icon_bluetooth(int32_t x, int32_t y) {
    /* Blaues Rund mit weissem Zickzack (eigene, schlichte Form) */
    fb_fill_rect(x + 6, y + 2, 20, 28, 0x000050C0);
    fb_draw_rect(x + 6, y + 2, 20, 28, 0x00003070);
    for (int i = 0; i < 6; i++) { fb_put_pixel(x + 11 + i, y + 9 + i, 0x00FFFFFF); fb_put_pixel(x + 17 - i, y + 15 + i - 0, 0x00FFFFFF); }
    fb_fill_rect(x + 16, y + 6, 2, 20, 0x00FFFFFF);
}

static void systst_icon_freigabe(int32_t x, int32_t y) {   /* Bildschirm mit Pfeilen nach aussen */
    fb_fill_rect(x + 4, y + 6, 24, 17, 0x00404040);
    fb_fill_rect(x + 6, y + 8, 20, 13, 0x00008080);
    fb_fill_rect(x + 13, y + 23, 6, 3, 0x00404040);
    fb_fill_rect(x + 9, y + 26, 14, 2, 0x00404040);
    fb_fill_rect(x + 10, y + 13, 12, 2, COLOR_WHITE);
    fb_fill_rect(x + 18, y + 11, 2, 6, COLOR_WHITE);
    fb_fill_rect(x + 20, y + 12, 2, 4, COLOR_WHITE);
}

static void systst_icon_wlan(int32_t x, int32_t y) {
    /* Drei Funkbogen ueber einem Punkt */
    for (int r = 0; r < 3; r++) {
        int rad = 6 + r * 6;
        for (int dx = -rad; dx <= rad; dx++) {
            int dy2 = rad * rad - dx * dx; int dy = 0; while ((dy + 1) * (dy + 1) <= dy2) dy++;
            if (dx * dx * 2 >= rad * rad * 0 && dy * 2 >= rad) { fb_put_pixel(x + 16 + dx, y + 24 - dy, 0x00000080); fb_put_pixel(x + 16 + dx, y + 25 - dy, 0x00000080); }
        }
    }
    fb_fill_rect(x + 14, y + 23, 4, 4, 0x00000080);
}

static void systst_icon_wiederherstellung(int32_t x, int32_t y) {
    fb_draw_rect(x + 6, y + 6, 20, 20, 0x00404040);
    fb_fill_rect(x + 12, y + 12, 8, 8, 0x0000A000);
    fb_fill_rect(x + 20, y + 2, 6, 6, 0x00C0C0C0);
    fb_draw_hline(x + 14, y + 4, 12, 0x00404040);
    fb_fill_rect(x + 10, y + 1, 4, 6, 0x00404040);
}

static void systst_icon_festplatten(int32_t x, int32_t y) {
    fb_fill_rect(x + 3, y + 8, 26, 16, 0x00C0C0C0);
    fb_draw_rect(x + 3, y + 8, 26, 16, 0x00404040);
    fb_fill_rect(x + 6, y + 12, 9, 8, 0x000000A0);
    fb_fill_rect(x + 17, y + 12, 6, 8, 0x0000A000);
    fb_fill_rect(x + 25, y + 20, 2, 2, 0x0000C000);
}

static void systst_icon_tastatur(int32_t x, int32_t y) {
    fb_fill_rect(x + 2, y + 8, 28, 16, 0x00E0E0E0);
    fb_draw_rect(x + 2, y + 8, 28, 16, 0x00404040);
    /* Ein paar Tasten andeuten */
    for (int reihe = 0; reihe < 2; reihe++) {
        for (int spalte = 0; spalte < 6; spalte++) {
            fb_fill_rect(x + 4 + spalte * 4, y + 10 + reihe * 6, 3, 4, 0x00A0A0A0);
        }
    }
}

static void systst_icon_uhr(int32_t x, int32_t y) {
    fb_fill_rect(x + 6, y + 4, 20, 20, 0x00FFFFFF);
    fb_draw_rect(x + 6, y + 4, 20, 20, 0x00000000);
    fb_draw_hline(x + 16, y + 14, 6, 0x00000000);
    fb_draw_vline(x + 16, y + 8, 6, 0x00000000);
}

static void systst_icon_info(int32_t x, int32_t y) {
    fb_fill_rect(x + 6, y + 2, 20, 24, 0x000060C0);
    fb_draw_rect(x + 6, y + 2, 20, 24, 0x00003080);
    fb_fill_rect(x + 14, y + 6, 4, 4, 0x00FFFFFF);
    fb_fill_rect(x + 14, y + 12, 4, 12, 0x00FFFFFF);
}

static void systst_icon_systempruefung(int32_t x, int32_t y) {
    /* Lupe ueber einer Diskette — "System pruefen" */
    fb_fill_rect(x + 3, y + 14, 16, 14, 0x000090D0);
    fb_draw_rect(x + 3, y + 14, 16, 14, 0x00003060);
    fb_draw_rect(x + 14, y + 3, 12, 12, 0x00404040);
    fb_fill_rect(x + 16, y + 5, 8, 8, 0x00FFFFFF);
    fb_draw_hline(x + 23, y + 14, 6, 0x00404040);
}

static void systst_icon_update(int32_t x, int32_t y) {
    /* Pfeil nach oben in einen Kreis — "Update" */
    fb_draw_rect(x + 4, y + 4, 24, 24, 0x00006000);
    fb_fill_rect(x + 6, y + 6, 20, 20, 0x0000A000);
    fb_fill_rect(x + 14, y + 10, 4, 12, 0x00FFFFFF);
    fb_fill_rect(x + 11, y + 10, 10, 2, 0x00FFFFFF);
    fb_fill_rect(x + 9, y + 12, 4, 2, 0x00FFFFFF);
    fb_fill_rect(x + 19, y + 12, 4, 2, 0x00FFFFFF);
}

static void systst_icon_sicherung(int32_t x, int32_t y) {
    /* Diskette mit rueckwaertigem Pfeil — "Sicherung" */
    fb_fill_rect(x + 4, y + 4, 22, 24, 0x00A0A0E0);
    fb_draw_rect(x + 4, y + 4, 22, 24, 0x00404080);
    fb_fill_rect(x + 8, y + 4, 12, 8, 0x00FFFFFF);
    fb_fill_rect(x + 7, y + 18, 14, 8, 0x00FFFFFF);
    fb_fill_rect(x + 12, y + 20, 4, 4, 0x00404080);
}

static void systst_icon_ressourcenmonitor(int32_t x, int32_t y) {
    /* Kleines Balkendiagramm — "Ressourcenmonitor" */
    fb_draw_rect(x + 3, y + 4, 26, 22, 0x00404040);
    fb_fill_rect(x + 6, y + 16, 4, 8, 0x0000C000);
    fb_fill_rect(x + 12, y + 10, 4, 14, 0x000060FF);
    fb_fill_rect(x + 18, y + 6, 4, 18, 0x00FF6000);
}

static void systst_icon_scandisk(int32_t x, int32_t y) {
    /* Festplatte mit Haekchen — "ScanDisk" */
    fb_fill_rect(x + 3, y + 10, 26, 14, 0x00A0A0A0);
    fb_draw_rect(x + 3, y + 10, 26, 14, 0x00404040);
    fb_fill_rect(x + 22, y + 4, 3, 3, 0x00404040);
    fb_fill_rect(x + 20, y + 22, 3, 3, 0x0000A000);
    fb_fill_rect(x + 23, y + 19, 3, 6, 0x0000A000);
    fb_fill_rect(x + 26, y + 14, 3, 11, 0x0000A000);
}

static void systst_icon_defrag(int32_t x, int32_t y) {
    /* Zwei Reihen Kaestchen (bunt = fragmentiert, grau = geordnet) —
     * "Defragmentierung" */
    fb_draw_rect(x + 2, y + 3, 28, 26, 0x00404040);
    fb_fill_rect(x + 4, y + 5, 5, 5, 0x00FF6000);
    fb_fill_rect(x + 12, y + 5, 5, 5, 0x00808080);
    fb_fill_rect(x + 20, y + 5, 5, 5, 0x000060FF);
    fb_fill_rect(x + 4, y + 13, 5, 5, 0x00808080);
    fb_fill_rect(x + 12, y + 13, 5, 5, 0x00808080);
    fb_fill_rect(x + 20, y + 13, 5, 5, 0x00808080);
    fb_fill_rect(x + 4, y + 21, 5, 5, 0x00808080);
    fb_fill_rect(x + 12, y + 21, 5, 5, 0x00808080);
    fb_fill_rect(x + 20, y + 21, 5, 5, 0x00808080);
}

static void systst_icon_mobilfunk(int32_t x, int32_t y) {
    /* Telefon mit Signalbalken: graues Gehaeuse, blauer Bildschirm, rechts oben fuenf ansteigende Balken. */
    fb_fill_rect(x + 5, y + 4, 14, 24, 0x00808080);
    fb_draw_rect(x + 5, y + 4, 14, 24, 0x00404040);
    fb_fill_rect(x + 7, y + 7, 10, 13, 0x00000080);
    fb_fill_rect(x + 9, y + 23, 6, 3, 0x00C0C0C0);
    for (int i = 0; i < 5; i++) {
        int32_t h = 3 + i * 2;
        fb_fill_rect(x + 21 + i * 2, y + 14 - h, 2, h, 0x000040D0);
    }
}

static void systst_icon_netzwerk(int32_t x, int32_t y) {
    /* Zwei verbundene Rechteckterminals — "Netzwerk" */
    fb_fill_rect(x + 2, y + 6, 12, 10, 0x00A0A0E0);
    fb_draw_rect(x + 2, y + 6, 12, 10, 0x00404080);
    fb_fill_rect(x + 18, y + 6, 12, 10, 0x00A0A0E0);
    fb_draw_rect(x + 18, y + 6, 12, 10, 0x00404080);
    fb_draw_hline(x + 14, y + 11, 4, 0x00404080);
    fb_fill_rect(x + 6, y + 20, 4, 6, 0x00808080);
    fb_fill_rect(x + 22, y + 20, 4, 6, 0x00808080);
}

static void systst_icon_akku(int32_t x, int32_t y) {
    /* Groessere Fassung des Tray-Symbols, siehe
     * wm.c:wm_draw_akku_symbol(). */
    fb_draw_rect(x + 4, y + 8, 22, 14, 0x00404040);
    fb_fill_rect(x + 26, y + 12, 3, 6, 0x00404040);
    fb_fill_rect(x + 6, y + 10, 14, 10, 0x0000A000);
}

static void systst_icon_energie(int32_t x, int32_t y) {
    /* Aufgeklapptes Laptop-Symbol (Bildschirm + Basis) fuer das
     * Deckel-Verhalten. */
    fb_draw_rect(x + 6, y + 4, 20, 14, 0x00404080);
    fb_fill_rect(x + 8, y + 6, 16, 10, 0x00A0A0E0);
    fb_fill_rect(x + 2, y + 18, 28, 4, 0x00808080);
}

static void systst_icon_drucker(int32_t x, int32_t y) {
    /* Drucker-Gehaeuse mit herausragendem Blatt Papier. */
    fb_fill_rect(x + 8, y + 2, 16, 8, 0x00FFFFFF);
    fb_draw_rect(x + 8, y + 2, 16, 8, 0x00808080);
    fb_fill_rect(x + 2, y + 10, 28, 12, 0x00A0A0A0);
    fb_draw_rect(x + 2, y + 10, 28, 12, 0x00404040);
    fb_fill_rect(x + 10, y + 14, 4, 3, 0x0000A000);
    fb_fill_rect(x + 6, y + 22, 20, 6, 0x00FFFFFF);
    fb_draw_rect(x + 6, y + 22, 20, 6, 0x00808080);
}

static void systst_icon_toene(int32_t x, int32_t y) {
    /* Lautsprecher-Symbol (Trapez + Schallwellen). */
    fb_fill_rect(x + 4, y + 12, 6, 8, 0x00404040);
    fb_fill_rect(x + 10, y + 8, 6, 16, 0x00404040);
    fb_draw_hline(x + 20, y + 10, 6, 0x00404040);
    fb_draw_hline(x + 20, y + 16, 8, 0x00404040);
    fb_draw_hline(x + 20, y + 22, 6, 0x00404040);
}

static void systst_icon_sprache(int32_t x, int32_t y) {
    /* Zwei Sprechblasen mit je einem Buchstaben-Strich. */
    fb_fill_rect(x + 2, y + 4, 18, 12, 0x000000A0);
    fb_fill_rect(x + 6, y + 16, 4, 4, 0x000000A0);
    fb_fill_rect(x + 6, y + 8, 10, 2, 0x00FFFFFF);
    fb_fill_rect(x + 6, y + 12, 6, 2, 0x00FFFFFF);
    fb_fill_rect(x + 12, y + 12, 18, 12, 0x00008000);
    fb_fill_rect(x + 22, y + 24, 4, 4, 0x00008000);
    fb_fill_rect(x + 16, y + 16, 10, 2, 0x00FFFFFF);
    fb_fill_rect(x + 16, y + 20, 6, 2, 0x00FFFFFF);
}

/* ═══ Teil 2: Pixel-Tabellen ═══ */

/* 16-Farben-Palette von Windows 95: 0 schwarz, 1 dunkelrot, 2 dunkelgruen, 3 oliv, 4 marine, 5 lila, 6 petrol,
 * 7 silber, 8 grau, 9 rot, a hellgruen, b gelb, c blau, d magenta, e cyan, f weiss */
static const uint32_t sym_palette[16] = {
    0x00000000, 0x00800000, 0x00008000, 0x00808000, 0x00000080, 0x00800080, 0x00008080, 0x00C0C0C0,
    0x00808080, 0x00FF0000, 0x0000FF00, 0x00FFFF00, 0x000000FF, 0x00FF00FF, 0x0000FFFF, 0x00FFFFFF,
};

/* ── Pixel-Tabellen (eigene Entwuerfe im Windows-95-Stil, keine nachgezeichneten Microsoft-Symbole) ──
 * Je Zeile ein String, ein Zeichen = eine Farbe der 16-Farben-Palette (sym_palette), '.' = durchsichtig. */
static const char* const px_text_16[16] = {
    "..0000000.......",
    "..0fffff00......",
    "..0fffff000.....",
    "..0fffff0700....",
    "..0fffff00000...",
    "..0fffffffff0...",
    "..0f8888888f0...",
    "..0fffffffff0...",
    "..0f8888888f0...",
    "..0fffffffff0...",
    "..0f8888ffff0...",
    "..0fffffffff0...",
    "..0f8888888f0...",
    "..0fffffffff0...",
    "..0fffffffff0...",
    "..00000000000...",
};
static const char* const px_einstellung_16[16] = {
    "..0000000.......",
    "..0fffff00......",
    "..0fffff000.....",
    "..0fffff0700....",
    "..0fffff00000...",
    "..0fff00ffff0...",
    "..00ff00ff0f0...",
    "..0f000000ff0...",
    "..0f088880ff0...",
    "..0008ff800f0...",
    "..0008ff800f0...",
    "..0f088880ff0...",
    "..000000000f0...",
    "..0fff00ffff0...",
    "..0fffffffff0...",
    "..00000000000...",
};
static const char* const px_bild_16[16] = {
    "................",
    "................",
    ".00000000000000.",
    ".0eeeeeeeeeeee0.",
    ".0eeee2eeebbee0.",
    ".0eeee2eeebbee0.",
    ".0eee22eeeeeee0.",
    ".0eee222eeeeee0.",
    ".0ee22222eeeee0.",
    ".02222222222220.",
    ".02222222222220.",
    ".02222222222220.",
    ".02222222222220.",
    ".00000000000000.",
    "................",
    "................",
};
static const char* const px_audio_16[16] = {
    "..0000000.......",
    "..0fffff00......",
    "..0fffff000.....",
    "..0fffff0700....",
    "..0fffff00000...",
    "..0fffff000f0...",
    "..0fffff0f0f0...",
    "..0fffff0fff0...",
    "..0fffff0fff0...",
    "..0fffff0fff0...",
    "..0ff4440fff0...",
    "..0ff4440fff0...",
    "..0ff444ffff0...",
    "..0fffffffff0...",
    "..0fffffffff0...",
    "..00000000000...",
};
static const char* const px_video_16[16] = {
    "................",
    "................",
    ".00000000000000.",
    ".0f00f00f00f00f.",
    ".00000000000000.",
    ".00eeee00eeee00.",
    ".00eeee00ebbe00.",
    ".00eeee00ebbe00.",
    ".00e22e00eeee00.",
    ".00e22e00eeee00.",
    ".00eeee00eeee00.",
    ".00000000000000.",
    ".0f00f00f00f00f.",
    ".00000000000000.",
    "................",
    "................",
};
static const char* const px_pdf_16[16] = {
    "..0000000.......",
    "..0fffff00......",
    "..0fffff000.....",
    "..0fffff0700....",
    "..0fffff00000...",
    "..0f888888ff0...",
    "..0fffffffff0...",
    "..0f888888ff0...",
    "..0fffffffff0...",
    "..09999999990...",
    "..09fff9ff990...",
    "..09f999f9f90...",
    "..09fff9ff990...",
    "..09999999990...",
    "..0fffffffff0...",
    "..00000000000...",
};
static const char* const px_html_16[16] = {
    "..0000000.......",
    "..0fffff00......",
    "..0fffff000.....",
    "..0fffff0700....",
    "..0fffff00000...",
    "..0fffffffff0...",
    "..0ff44444ff0...",
    "..0f44c4c44f0...",
    "..044224cc440...",
    "..04c224ccc40...",
    "..04ccc4ccc40...",
    "..04ccc422c40...",
    "..044cc422440...",
    "..0f44c4c44f0...",
    "..0ff44444ff0...",
    "..00000000000...",
};
static const char* const px_archiv_16[16] = {
    "................",
    "................",
    ".00000019000000.",
    ".0bbbbb19bbbbb0.",
    ".0bbbbb19bbbbb0.",
    ".00000019000000.",
    ".03333319333330.",
    ".03333319333330.",
    ".03333319333330.",
    ".03333319333330.",
    ".03333319333330.",
    ".03333319333330.",
    ".03333319333330.",
    ".03333319333330.",
    ".00000019000000.",
    "................",
};
static const char* const px_batch_16[16] = {
    "................",
    "0000000000000...",
    "0444444444440...",
    "0444444444440...",
    "0000000000000...",
    "0000000000000...",
    "00ff000000000...",
    "0000f00000000...",
    "00ff000000000...",
    "00000000000000..",
    "000000000007770.",
    "0000000000777770",
    ".........0778770",
    ".........0777770",
    "..........07770.",
    "...........000..",
};
static const char* const px_schrift_16[16] = {
    "..0000000.......",
    "..0fffff00......",
    "..0fffff000.....",
    "..0fffff0700....",
    "..0fffff00000...",
    "..0fff44ffff0...",
    "..0ff4ff4fff0...",
    "..0f4ffff4ff0...",
    "..0f444444ff0...",
    "..0f4ffff4ff0...",
    "..0f4ffff4ff0...",
    "..0f4ffff4ff0...",
    "..0fffffffff0...",
    "..0fffffffff0...",
    "..0fffffffff0...",
    "..00000000000...",
};
static const char* const px_elf_16[16] = {
    "................",
    "................",
    "0000000000000000",
    "0666666666666660",
    "0666666666666660",
    "0ffffffffffffff0",
    "0fffffff6ffffff0",
    "0ffffff6f6fffff0",
    "0fffff6eee6ffff0",
    "0ffff6feeef6fff0",
    "0fffff6eee6ffff0",
    "0ffffff6f6fffff0",
    "0fffffff6ffffff0",
    "0000000000000000",
    "................",
    "................",
};
static const char* const px_festplatte_16[16] = {
    "................",
    "................",
    "................",
    "................",
    "................",
    "0000000000000000",
    "0ffffffffffffff0",
    "0777777777777770",
    "0788888777772a70",
    "0777777777777770",
    "0888888888888880",
    "0000000000000000",
    "................",
    "................",
    "................",
    "................",
};
static const char* const px_usb_16[16] = {
    "................",
    "................",
    "................",
    "................",
    "................",
    ".0000000000.....",
    ".04444444400000.",
    ".04cccc44400070.",
    ".04444444400770.",
    ".04444444400070.",
    ".04444444a00000.",
    ".0000000000.....",
    "................",
    "................",
    "................",
    "................",
};
static const char* const px_netzlw_16[16] = {
    "................",
    "................",
    "0000000000000000",
    "0ffffffffffffff0",
    "0777777777777770",
    "0788888777777a70",
    "0777777777777770",
    "0777777777777770",
    "0000000000000000",
    ".......0........",
    ".......0........",
    ".......0........",
    "......444.......",
    "..000044400000..",
    "..0..........0..",
    "................",
};
static const char* const px_papierkorb_16[16] = {
    "................",
    "......8888......",
    "...0000000000...",
    "...0000000000...",
    "....00000000....",
    "....07777770....",
    "....07070700....",
    "....07070700....",
    "....07070700....",
    "....07070700....",
    "....07070700....",
    "....07070700....",
    "....07070700....",
    "....07777770....",
    "....00000000....",
    "................",
};
static const char* const px_arbeitsplatz_16[16] = {
    "................",
    "..000000000000..",
    "..066666666660..",
    "..066666666660..",
    "..066666666660..",
    "..066666666660..",
    "..066666666660..",
    "..077777777770..",
    "..066666666660..",
    "..000000000000..",
    "......8888......",
    "......8888......",
    "....88888888....",
    "................",
    "................",
    "................",
};
static const char* const px_editor_16[16] = {
    "................",
    "....0..0..0.....",
    "..048448448440..",
    "..048448448440..",
    "..0ffffffffff0..",
    "..0ffffffffff0..",
    "..0f88888888f0..",
    "..0ffffffffff0..",
    "..0f88888888f0..",
    "..0ffffffffff0..",
    "..0f88888ffff0..",
    "..0ffffffffff0..",
    "..0f88888888f0..",
    "..0ffffffffff0..",
    "..000000000000..",
    "................",
};
static const char* const px_rechner_16[16] = {
    "..000000000000..",
    "..077777777770..",
    "..072222222270..",
    "..072222aaa270..",
    "..072222222270..",
    "..077777777770..",
    "..077777777770..",
    "..07887ff78870..",
    "..07887ff78870..",
    "..077777777770..",
    "..07ff7887ff70..",
    "..07ff7887ff70..",
    "..077777777770..",
    "..07887ff78870..",
    "..07887ff78870..",
    "..000000000000..",
};
static const char* const px_paint_16[16] = {
    "..............31",
    ".............31.",
    "............31..",
    ".....00000.31...",
    "...00bbbbb031...",
    "..00bbbbcc310...",
    "..0b99bbc31b0...",
    ".0bb99bbb0bbb0..",
    ".0bbbbbbbbbbb0..",
    ".0bbbbbffb22b0..",
    ".0bbbbbffb22b0..",
    ".0bbb55bbbbbb0..",
    "..0bb55bbbbb0...",
    "..00bbbbbbb00...",
    "...00bbbbb00....",
    ".....00000......",
};
static const char* const px_adressbuch_16[16] = {
    "................",
    "..000000000000..",
    "..010111111110f.",
    "..010111111110f.",
    "..010111bbb110f.",
    "..010111bbb110f.",
    "..010111bbb110f.",
    "..010111111110f.",
    "..01011bbbbb10f.",
    "..01011bbbbb10f.",
    "..01011bbbbb10f.",
    "..01011bbbbb10f.",
    "..010111111110f.",
    "..010111111110f.",
    "..000000000000..",
    "................",
};
static const char* const px_kalender_16[16] = {
    "................",
    "....0......0....",
    ".00000000000000.",
    ".09909999990990.",
    ".09999999999990.",
    ".09999999999990.",
    ".0ffffffffffff0.",
    ".0f88f88f88f880.",
    ".0ffffffffffff0.",
    ".0f88f88f99f880.",
    ".0ffffffffffff0.",
    ".0f88f88f88f880.",
    ".0ffffffffffff0.",
    ".0ffffffffffff0.",
    ".00000000000000.",
    "................",
};
static const char* const px_wordpad_16[16] = {
    "..0000000.......",
    "..0fffff00......",
    "..0fffff000.....",
    "..0fffff0700....",
    "..0fffff00000...",
    "..0f888888ff0...",
    "..0fffffffff0.4.",
    "..0f888888ff04.c",
    "..0fffffffff4.c.",
    "..0f888ffff40c..",
    "..0fffffff4fc...",
    "..0ffffff4fc0...",
    "..0fffff4fcf0...",
    "..0ffff4fcff0...",
    "..0fff00cfff0...",
    "..00000000000...",
};
static const char* const px_medien_16[16] = {
    "................",
    "........0.......",
    ".......00.....2.",
    "......070.....2.",
    ".....0770...2.2.",
    "....07770...2.2.",
    ".00077770.2.2.2.",
    ".08077770.2.2.2.",
    ".08077770.2.2.2.",
    ".08077770.2.2.2.",
    ".00077770.2.2.2.",
    "....07770...2.2.",
    ".....0770...2.2.",
    "......070.....2.",
    ".......00.....2.",
    "........0.......",
};
static const char* const px_taskmgr_16[16] = {
    "................",
    "0000000000000000",
    "0444444444444440",
    "0444444444444440",
    "0000000000000000",
    "0000000000000a00",
    "000000000000a000",
    "00000000000a0000",
    "00000a0000a00000",
    "0000a0aa0a000000",
    "000a0000a0000000",
    "00a0000000000000",
    "0000000000000000",
    "0000000000000000",
    "0000000000000000",
    "................",
};
static const char* const px_geraete_16[16] = {
    "................",
    "................",
    "................",
    "..........0000..",
    "..........0770..",
    "..........0770..",
    "..........0000..",
    "................",
    ".....0000000....",
    ".....0000000....",
    "...888..........",
    "...888..........",
    "...888..........",
    "................",
    "................",
    "................",
};
static const char* const px_syspruef_16[16] = {
    "................",
    ".......000000...",
    ".......0ffff0...",
    ".......0ffff0...",
    ".......0ffff0...",
    ".......0ffff0...",
    ".......000000...",
    ".44444444..000..",
    ".46666664.......",
    ".46666664.......",
    ".46666664.......",
    ".46666664.......",
    ".46666664.......",
    ".44444444.......",
    "................",
    "................",
};
static const char* const px_update_16[16] = {
    "................",
    "................",
    "..000000000000..",
    "..022222222220..",
    "..022222222220..",
    "..022ffffff220..",
    "..02ff2ff2ff20..",
    "..02222ff22220..",
    "..02222ff22220..",
    "..02222ff22220..",
    "..02222ff22220..",
    "..022222222220..",
    "..022222222220..",
    "..000000000000..",
    "................",
    "................",
};
static const char* const px_sicherung_16[16] = {
    "................",
    "................",
    "..44ffffff444...",
    "..47ffffff774...",
    "..47ffffff774...",
    "..47ffffff774...",
    "..47777777774...",
    "..47777777774...",
    "..47777777774...",
    "..4ffffffff74...",
    "..4fff44fff74...",
    "..4fff44fff74...",
    "..4ffffffff74...",
    "..44444444444...",
    "................",
    "................",
};
static const char* const px_resmon_16[16] = {
    "................",
    "................",
    ".0000000000000..",
    ".0.......99..0..",
    ".0.......99..0..",
    ".0....cc.99..0..",
    ".0....cc.99..0..",
    ".0....cc.99..0..",
    ".0.aa.cc.99..0..",
    ".0.aa.cc.99..0..",
    ".0.aa.cc.99..0..",
    ".0.aa.cc.99..0..",
    ".0000000000000..",
    "................",
    "................",
    "................",
};
static const char* const px_scandisk_16[16] = {
    "................",
    "................",
    "...........00...",
    "...........00...",
    "................",
    ".0000000000000..",
    ".0777777777770..",
    ".07777777777722.",
    ".07777777777722.",
    ".07777777772222.",
    ".07777777772222.",
    ".00000000022222.",
    "..........22.22.",
    "................",
    "................",
    "................",
};
static const char* const px_defrag_16[16] = {
    "................",
    ".00000000000000.",
    ".0............0.",
    ".0999.888.ccc.0.",
    ".0999.888.ccc.0.",
    ".0999.888.ccc.0.",
    ".0............0.",
    ".0888.888.888.0.",
    ".0888.888.888.0.",
    ".0888.888.888.0.",
    ".0............0.",
    ".0888.888.888.0.",
    ".0888.888.888.0.",
    ".08880888088800.",
    "................",
    "................",
};
static const char* const px_programme_32[32] = {
    "................................",
    "................................",
    "................................",
    "................................",
    "................................",
    "................................",
    "..33333333333...................",
    "..3bbbbbbbbb3...................",
    "..3bbbbbbbbb3...................",
    "..333333333333333333333333333...",
    "..3fffffffffffffffffffffffff3...",
    "..3fbbbbbbbbbbbbbbbbbbbbbbbb3...",
    "..3fbbbbbbbbbbbbbbbbbbbbbbbb3...",
    "..3fbbbbbb0000000000000000003...",
    "..3fbbbbbb0444444444444444403...",
    "..3fbbbbbb0444444444444444403...",
    "..3fbbbbbb0444444444444444403...",
    "..3fbbbbbb0777777777777777703...",
    "..3fbbbbbb0ffffffffffffffff03...",
    "..3fbbbbbb0ffffffffffffffff03...",
    "..3fbbbbbb0ff8888888888ffff03...",
    "..3fbbbbbb0ffffffffffffffff03...",
    "..3fbbbbbb0ff88888888ffffff03...",
    "..3fbbbbbb0ffffffffffffffff03...",
    "..3fbbbbbb0ff88888888888fff03...",
    "..3fbbbbbb0ffffffffffffffff03...",
    "..3fbbbbbb0000000000000000003...",
    "..333333333333333333333333333...",
    "................................",
    "................................",
    "................................",
    "................................",
};
static const char* const px_dokumente_32[32] = {
    "................................",
    "................................",
    "................................",
    ".........00000000000000.........",
    ".........0ffffffffffff0.........",
    ".........0ffffffffffff0.........",
    "..33333330f8888888888f0.........",
    "..3bbbbbb0ffffffffffff0.........",
    "..3bbbbbb0f8888888888f0.........",
    "..33333330ffffffffffff0333333...",
    "..3ffffff0f8888888888f0fffff3...",
    "..3fbbbbb0ffffffffffff0bbbbb3...",
    "..3fbbbbb0f8888888888f0bbbbb3...",
    "..333333333333333333333333333...",
    "..3fffffffffffffffffffffffff3...",
    "..3fbbbbbbbbbbbbbbbbbbbbbbbb3...",
    "..3fbbbbbbbbbbbbbbbbbbbbbbbb3...",
    "..3fbbbbbbbbbbbbbbbbbbbbbbbb3...",
    "..3fbbbbbbbbbbbbbbbbbbbbbbbb3...",
    "..3fbbbbbbbbbbbbbbbbbbbbbbbb3...",
    "..3fbbbbbbbbbbbbbbbbbbbbbbbb3...",
    "..3fbbbbbbbbbbbbbbbbbbbbbbbb3...",
    "..3fbbbbbbbbbbbbbbbbbbbbbbbb3...",
    "..3fbbbbbbbbbbbbbbbbbbbbbbbb3...",
    "..3fbbbbbbbbbbbbbbbbbbbbbbbb3...",
    "..3fbbbbbbbbbbbbbbbbbbbbbbbb3...",
    "..3fbbbbbbbbbbbbbbbbbbbbbbbb3...",
    "..333333333333333333333333333...",
    "................................",
    "................................",
    "................................",
    "................................",
};
static const char* const px_systemsteuerung_32[32] = {
    "................................",
    "................................",
    "................................",
    "................................",
    "................................",
    "................................",
    "..00000000000...................",
    "..07777777770...................",
    "..07777777770...................",
    "..000000000000000000000000000...",
    "..0ffffffff00fffffffffffffff0...",
    "..0f7777777007777777777777770...",
    "..0f7700770000070077777777770...",
    "..0f7700008888800077700077770...",
    "..0f777008888888007770f077770...",
    "..0f777088888888807770f077770...",
    "..0f7708888000888807000007770...",
    "..0f0008880777088800099907770...",
    "..0f0008880777088800000007770...",
    "..0f770888077708880770f077770...",
    "..0f770888800088880770f077770...",
    "..0f777088888888807770f077770...",
    "..0f770008888888007770f077770...",
    "..0f770000888880007770f077770...",
    "..0f777777000007777770f077770...",
    "..0f7777777007777777700077770...",
    "..0f7777777777777777777777770...",
    "..000000000000000000000000000...",
    "................................",
    "................................",
    "................................",
    "................................",
};
static const char* const px_suchen_32[32] = {
    "................................",
    "................................",
    "...000000000000000000...........",
    "...0ffffffffffffffff0...........",
    "...0ffffffffffffffff0...........",
    "...0ffffffffffffffff0...........",
    "...0ff888888888888ff0...........",
    "...0ffffffffffffffff0...........",
    "...0ffffffffffffffff0...........",
    "...0ff888888888888ff0...........",
    "...0fffffffffffff00000..........",
    "...0fffffffffff008888800........",
    "...0ff88888888088eeeee880.......",
    "...0fffffffff088eeeeeee880......",
    "...0fffffffff08effeeeeee80......",
    "...0ff88888808eeffeeeeeee80.....",
    "...0ffffffff08eeeeeeeeeee80.....",
    "...0ffffffff08eeeeeeeeeee80.....",
    "...0ff88888808eeeeeeeeeee80.....",
    "...0ffffffff08eeeeeeeeeee80.....",
    "...0fffffffff08eeeeeeeee80......",
    "...0ff8888888088eeeeeee880......",
    "...0ffffffffff088eeeee8800......",
    "...0fffffffffff008888800030.....",
    "...0fffffffffffff00000...030....",
    "...000000000000000000.....030...",
    "...........................030..",
    "............................030.",
    ".............................03.",
    "................................",
    "................................",
    "................................",
};
static const char* const px_hilfe_32[32] = {
    "................................",
    "................................",
    "................................",
    "....0000000000000000000000......",
    "....0440444444444444444440000...",
    "....04404444444444444444400f0...",
    "....04404444444444444444400f0...",
    "....04404444444444444444400f0...",
    "....044044444bbbb4444444400f0...",
    "....04404444bb44bb444444400f0...",
    "....044044444444bb444444400f0...",
    "....04404444444bb4444444400f0...",
    "....0440444444bb44444444400f0...",
    "....0440444444bb44444444400f0...",
    "....04404444444444444444400f0...",
    "....0440444444bb44444444400f0...",
    "....0440444444bb44444444400f0...",
    "....04404444444444444444400f0...",
    "....04404444444444444444400f0...",
    "....04404444444444444444400f0...",
    "....04404444444444444444400f0...",
    "....04404444444444444444400f0...",
    "....04404444444444444444400f0...",
    "....04404444444444444444400f0...",
    "....04404444444444444444400f0...",
    "....04404444444444444444400f0...",
    "....04404444444444444444400f0...",
    "....04404444444444444444400f0...",
    "....0000000000000000000000000...",
    "................................",
    "................................",
    "................................",
};
static const char* const px_ausfuehren_32[32] = {
    "................................",
    "................................",
    "................................",
    "................................",
    "..000000000000000000000000......",
    "..044444444444444444444440......",
    "..044444444444444444444440......",
    "..044444444444444444444440......",
    "..077777777777777777777770......",
    "..077777777777777777777770......",
    "..078888888888888888888870......",
    "..078ffffffffffffffffff870......",
    "..078ffffffffffffffffff870......",
    "..078ffffffffffffffffff070......",
    "..078ffffffffffffffffff000......",
    "..078ffffffffffffffffff0a0......",
    "..078ffffffffffffffffff0aa0.....",
    "..078ffffffff00000000000aaa0....",
    "..078ffffffff0aaaaaaaaaaaaaa0...",
    "..078ffffffff0aaaaaaaaaaaaaaa0..",
    "..078ffffffff0aaaaaaaaaaaaaa0...",
    "..0788888888800000000000aaa0....",
    "..0777777777777777777770aa0.....",
    "..0000000000000000000000a0......",
    ".......................00.......",
    ".......................0........",
    "................................",
    "................................",
    "................................",
    "................................",
    "................................",
    "................................",
};
static const char* const px_bildschirmfoto_32[32] = {
    "................................",
    "................................",
    ".000000000000000000000000.......",
    ".088888888888888888888880.......",
    ".086666666666666666666680.......",
    ".086666666666666666666680.......",
    ".086666666666666666666680.......",
    ".086666666666666666666680.......",
    ".086666666666666666666680.......",
    ".086666666666666666666680.......",
    ".086666666666666666666680.......",
    ".086666666666666666666680.......",
    ".086666666666666666666680.......",
    ".086666666666600000066680.......",
    ".086666666666600000066680.......",
    ".08666666600000000000000000000..",
    ".08666666608888888888888888880..",
    ".08888888808888888000008889980..",
    ".00000000008888880044400889980..",
    ".........808888800444440088880..",
    ".........8088888044ee444088880..",
    "..........088888044ee444088880..",
    "..........08888804444444088880..",
    "..........08888800444440088880..",
    "..........08888880044400888880..",
    "..........08888888000008888880..",
    "..........08888888888888888880..",
    "..........00000000000000000000..",
    "................................",
    "................................",
    "................................",
    "................................",
};
static const char* const px_beenden_32[32] = {
    "................................",
    "................................",
    "................................",
    "...00000000000000000000000000...",
    "...08888888888888888888888880...",
    "...08444444444499944444444480...",
    "...08444444444499944444444480...",
    "...08444444444499944444444480...",
    "...08444444499499949944444480...",
    "...08444444999999999994444480...",
    "...08444444994499944994444480...",
    "...08444449994499944999444480...",
    "...08444449944499944499444480...",
    "...08444449944499944499444480...",
    "...08444449944444444499444480...",
    "...08444449994444444999444480...",
    "...08444444994444444994444480...",
    "...08444444999944499994444480...",
    "...08444444499999999944444480...",
    "...08444444444999994444444480...",
    "...08444444444444444444444480...",
    "...08888888888888888888888880...",
    "...00000000000000000000000000...",
    "............88888888............",
    "............88888888............",
    "............88888888............",
    "........0000000000000000........",
    "........0000000000000000........",
    "................................",
    "................................",
    "................................",
    "................................",
};
static const char* const px_editor_32[32] = {
    "................................",
    "................................",
    "........0....0....0....0........",
    "........8....8....8....8........",
    "....000080000800008000080000....",
    "....044484444844448444484440....",
    "....044404444044440444404440....",
    "....044444444444444444444440....",
    "....044444444444444444444440....",
    "....0ffffffffffffffffffffff0....",
    "....0ffffffffffffffffffffff0....",
    "....0ffffffffffffffffffffff0....",
    "....0fff8888888888888888fff0....",
    "....0ffffffffffffffffffffff0....",
    "....0ffffffffffffffffffffff0....",
    "....0fff8888888888888888fff0....",
    "....0ffffffffffffffffffffff0....",
    "....0ffffffffffffffffffffff0....",
    "....0fff8888888888fffffffff0....",
    "....0ffffffffffffffffffffff0....",
    "....0ffffffffffffffffffffff0....",
    "....0fff8888888888888888fff0....",
    "....0ffffffffffffffffffffff0....",
    "....0ffffffffffffffffffffff0....",
    "....0fff8888888888888888fff0....",
    "....0ffffffffffffffffffffff0....",
    "....0ffffffffffffffffffffff0....",
    "....0fff8888888888fffffffff0....",
    "....0ffffffffffffffffffffff0....",
    "....000000000000000000000000....",
    "................................",
    "................................",
};
static const char* const px_rechner_32[32] = {
    "................................",
    ".....0000000000000000000000.....",
    ".....0ffffffffffffffffffff0.....",
    ".....0f77777777777777777770.....",
    ".....0f70000000000000000770.....",
    ".....0f70222222222222220770.....",
    ".....0f70222222222222220770.....",
    ".....0f702222222aaaaaa20770.....",
    ".....0f70222222222222220770.....",
    ".....0f70000000000000000770.....",
    ".....0f77777777777777777770.....",
    ".....0f77777777777777777770.....",
    ".....0f77777777777777777770.....",
    ".....0f7fff0fff0fff08880770.....",
    ".....0f7fff0fff0fff08880770.....",
    ".....0f7fff0fff0fff08880770.....",
    ".....0f70000000000000000770.....",
    ".....0f7fff0fff0fff08880770.....",
    ".....0f7fff0fff0fff08880770.....",
    ".....0f7fff0fff0fff08880770.....",
    ".....0f70000000000000000770.....",
    ".....0f7fff0fff0fff08880770.....",
    ".....0f7fff0fff0fff08880770.....",
    ".....0f7fff0fff0fff08880770.....",
    ".....0f70000000000000000770.....",
    ".....0f7fff0fff0fff09990770.....",
    ".....0f7fff0fff0fff09990770.....",
    ".....0f7fff0fff0fff09990770.....",
    ".....0f70000000000000000770.....",
    ".....0f77777777777777777770.....",
    ".....0000000000000000000000.....",
    "................................",
};
static const char* const px_paint_32[32] = {
    "................................",
    ".............................30.",
    "............................30.3",
    "...........................30.1.",
    "..........................30.1..",
    ".........................30.1...",
    "...........0000000......30.1....",
    "........000bbbbbbb000..30.1.....",
    ".......00bbbbbbbbbbb003.01......",
    "......0bbbbbbbb0000bb30013......",
    ".....0bbbbbbbbb0cc0b3b013.......",
    "....0bbb0000bbb0cc03b0130.......",
    "...00bbb0990bbb0003b013b00......",
    "...0bbbb0990bbbb0000130000......",
    "...0bbbb0000bbbb000b302200......",
    "..0bbbbbbbbbbbbb000bb0220b0.....",
    "..0bbbbbbbbbbbbbbbbbb0000b0.....",
    "..0bbbbbb0bbbbbbbbbbbbbbbb0.....",
    "..0bbbb00000bbbbbbbbbbbbbb0.....",
    "..0bbbb07770bbbbbbbbbbbbbb0.....",
    "..0bbb0077700bbbbbbbbbbbbb0.....",
    "..0bbbb07770bbbbbbbb0000bb0.....",
    "...0bbb00000bbbbbbbb0550b0......",
    "...0bbbbb0bbbbbbbbbb0550b0......",
    "...00bbbbbbbbbbbbbbb000000......",
    "....0bbbbbbbb0000bbbbbbb0.......",
    ".....0bbbbbbb0ee0bbbbbb0........",
    "......0bbbbbb0ee0bbbbb0.........",
    ".......00bbbb0000bbb00..........",
    "........000bbbbbbb000...........",
    "...........0000000..............",
    "................................",
};
static const char* const px_adressbuch_32[32] = {
    "................................",
    "................................",
    "....000000000000000000000000....",
    "....011101111111111111111110....",
    "....011101111111111111111110ff0.",
    "....011101111111111111111110ff0.",
    "....011101111111111111111110ff0.",
    "....011101111111100000111110ff0.",
    "....01110111111100bbb0011110ff0.",
    "....0111011111100bbbbb001110ff0.",
    "....011101111110bbbbbbb01110ff0.",
    "....011101111110bbbbbbb01110ff0.",
    "....011101111110bbbbbbb01110ff0.",
    "....0111011111100bbbbb001110ff0.",
    "....01110111111100bbb0011110ff0.",
    "....011101111111100000111110ff0.",
    "....011101111111111111111110ff0.",
    "....0111011110bbbbbbbbbbb010ff0.",
    "....0111011110bbbbbbbbbbb010ff0.",
    "....0111011110bbbbbbbbbbb010ff0.",
    "....0111011110bbbbbbbbbbb010ff0.",
    "....0111011110bbbbbbbbbbb010ff0.",
    "....0111011110bbbbbbbbbbb010ff0.",
    "....0111011110bbbbbbbbbbb010ff0.",
    "....011101111000000000000010ff0.",
    "....011101111111111111111110ff0.",
    "....011101111111111111111110ff0.",
    "....011101111111111111111110ff0.",
    "....011101111111111111111110ff0.",
    "....000000000000000000000000....",
    "................................",
    "................................",
};
static const char* const px_kalender_32[32] = {
    "................................",
    "................................",
    "........00............00........",
    "........00............00........",
    "..0000000000000000000000000000..",
    "..0999990099999999999900999990..",
    "..0999990099999999999900999990..",
    "..0999990099999999999900999990..",
    "..0999999999999999999999999990..",
    "..0999999999999999999999999990..",
    "..0999999999999999999999999990..",
    "..0000000000000000000000000000..",
    "..0ffffffffffffffffffffffffff0..",
    "..0f888ff888ff888ff888ff888ff0..",
    "..0f888ff888ff888ff888ff888ff0..",
    "..0ffffffffffffffffffffffffff0..",
    "..0ffffffffffffffffffffffffff0..",
    "..0f888ff888ff888ff999ff888ff0..",
    "..0f888ff888ff888ff999ff888ff0..",
    "..0ffffffffffffffffffffffffff0..",
    "..0ffffffffffffffffffffffffff0..",
    "..0f888ff888ff888ff888ff888ff0..",
    "..0f888ff888ff888ff888ff888ff0..",
    "..0ffffffffffffffffffffffffff0..",
    "..0ffffffffffffffffffffffffff0..",
    "..0f888ff888ff888ff888ff888ff0..",
    "..0f888ff888ff888ff888ff888ff0..",
    "..0ffffffffffffffffffffffffff0..",
    "..0ffffffffffffffffffffffffff0..",
    "..0000000000000000000000000000..",
    "................................",
    "................................",
};
static const char* const px_wordpad_32[32] = {
    "................................",
    "....000000000000000000..........",
    "....0ffffffffffffff07ff.........",
    "....0ffffffffffffff077ff........",
    "....0ffffffffffffff0777f0.......",
    "....0ffffffffffffff077700.......",
    "....0ffffffffffffff000000.......",
    "....0fffffffffffffffffff0.......",
    "....0fffffffffffffffffff0.......",
    "....0fff888888888888ffff0.......",
    "....0fffffffffffffffffff0.......",
    "....0fffffffffffffffffff0.......",
    "....0fff88888888ffffffff0....c0.",
    "....0fffffffffffffffffff0...c0.4",
    "....0fffffffffffffffffff0..c0.0.",
    "....0fff888888888888ffff0.c0.0..",
    "....0fffffffffffffffffff0c0.0...",
    "....0fffffffffffffffffffc0.0....",
    "....0fff88888888fffffffc0.0.....",
    "....0fffffffffffffffffc000......",
    "....0ffffffffffffffffc0f0.......",
    "....0fff888888888888c0f00.......",
    "....0ffffffffffffffc0f0f0.......",
    "....0fffffffffffffc0f0ff0.......",
    "....0ffffffffffffc0f0fff0.......",
    "....0fffffffffffc0f0ffff0.......",
    "....0ffffffffffc0f0fffff0.......",
    "....0fffffffffc0f0ffffff0.......",
    "....0fffffff000f0fffffff0.......",
    "....0fffffff000fffffffff0.......",
    "....000000000000000000000.......",
    "................................",
};
static const char* const px_medien_32[32] = {
    "................................",
    "................................",
    "................................",
    "................0...............",
    "...............00...............",
    "..............070...............",
    ".............0770...........22..",
    "............07770...........22..",
    "...........077770...........22..",
    "..........0777770.......22..22..",
    ".........07777770.......22..22..",
    "..000000077777770.......22..22..",
    "..088880777777770...22..22..22..",
    "..088880777777770...22..22..22..",
    "..088880777777770...22..22..22..",
    "..088880777777770...22..22..22..",
    "..088880777777770...22..22..22..",
    "..088880777777770...22..22..22..",
    "..088880777777770...22..22..22..",
    "..088880777777770...22..22..22..",
    "..000000077777770.......22..22..",
    ".........07777770.......22..22..",
    "..........0777770.......22..22..",
    "...........077770...........22..",
    "............07770...........22..",
    ".............0770...........22..",
    "..............070...............",
    "...............00...............",
    "................0...............",
    "................................",
    "................................",
    "................................",
};
static const char* const px_video_32[32] = {
    "................................",
    "................................",
    "................................",
    "................................",
    ".000000000000000000000000000000.",
    ".000000000000000000000000000000.",
    ".00ff000ff000ff000ff000ff000ff0.",
    ".00ff000ff000ff000ff000ff000ff0.",
    ".000000000000000000000000000000.",
    ".000000000000000000000000000000.",
    ".000eeeeeeeeee0000eeeeeeeeee000.",
    ".000eeeeeeeeee0000eeeeeeeeee000.",
    ".000eeeeeeeeee0000eeeeebbbee000.",
    ".000eee222eeee0000eeeeebbbee000.",
    ".000eee222eeee0000eeeeebbbee000.",
    ".000ee222222ee0000eeeeeeeeee000.",
    ".000ee222222ee0000eeeeeeeeee000.",
    ".000ee222222ee0000eeeeeeeeee000.",
    ".000ee222222ee00002222222222000.",
    ".000ee222222ee00002222222222000.",
    ".000ee222222ee00002222222222000.",
    ".000ee222222ee00002222222222000.",
    ".000000000000000000000000000000.",
    ".000000000000000000000000000000.",
    ".00ff000ff000ff000ff000ff000ff0.",
    ".00ff000ff000ff000ff000ff000ff0.",
    ".000000000000000000000000000000.",
    ".000000000000000000000000000000.",
    "................................",
    "................................",
    "................................",
    "................................",
};
static const char* const px_taskmgr_32[32] = {
    "................................",
    "................................",
    ".000000000000000000000000000000.",
    ".044444444444444444444444444440.",
    ".044444444444444444444444444440.",
    ".044444444444444444444444444440.",
    ".044444444444444444444444444440.",
    ".077777777777777777777777777770.",
    ".077777777777777777777777777770.",
    ".070000000000000000000000000070.",
    ".070020000200002000020000200070.",
    ".070020000200002000020000200070.",
    ".0700200002000020000aa000200070.",
    ".070222222222222222aaaaaaa22070.",
    ".070020000200002000a20aaaaaa070.",
    ".07002000020000200aa200002aa070.",
    ".07002000a2000020aa020000200070.",
    ".0700200aaa00002aa0020000200070.",
    ".070222aa2aaa222a22222222222070.",
    ".070020a002aaa0aa00020000200070.",
    ".07002aa00200aaa000020000200070.",
    ".0700aa0002000a2000020000200070.",
    ".070aa0000200002000020000200070.",
    ".070a22222222222222222222222070.",
    ".070020000200002000020000200070.",
    ".070020000200002000020000200070.",
    ".070000000000000000000000000070.",
    ".077777777777777777777777777770.",
    ".000000000000000000000000000000.",
    "................................",
    "................................",
    "................................",
};
static const char* const px_browser_32[32] = {
    "................................",
    "................................",
    "...............00...............",
    "...........0000000000...........",
    ".........00444444444400.........",
    ".......0044cccccccccc4400.......",
    "......0044cccccccccccc4400......",
    ".....0042222222ccccccccc400.....",
    ".....04c2aaaa22cccccccccc40.....",
    "....044c2aaaa22ccccc2222c440....",
    "....04cc2222222ccccc2222cc40....",
    "...04ccc2222222ccccc2222ccc40...",
    "...04c222222ccccccccccccccc40...",
    "...04c222222ccccccccccccccc40...",
    "...04c222222ccccccccccccccc40...",
    "..004c222222cccccc222222ccc400..",
    "..004c222222cccccc2aaa22ccc400..",
    "...04c222222cccccc2aaa22ccc40...",
    "...04ccccccccccccc222222ccc40...",
    "...04ccccccccccccc222222ccc40...",
    "...04ccccccccccccc222222ccc40...",
    "....04cccccccccccc222222cc40....",
    "....044ccccc22222cccccccc440....",
    ".....04ccccc22222cccccccc40.....",
    ".....004cccc22222ccccccc400.....",
    "......0044cccccccccccc4400......",
    ".......0044cccccccccc4400.......",
    ".........00444444444400.........",
    "...........0000000000...........",
    "...............00...............",
    "................................",
    "................................",
};

/* EINE Zeichenfunktion fuer alle Tabellen; faktor 2 = verdoppelt (16 -> 32), jedes Pixel als 2x2-Block. */
static void tabelle_zeichnen(const char* const* zeilen, int n, int faktor, int32_t x, int32_t y) {
    for (int j = 0; j < n; j++) {
        const char* z = zeilen[j];
        for (int i = 0; i < n && z[i]; i++) {
            char c = z[i];
            int f;
            if (c >= '0' && c <= '9') f = c - '0';
            else if (c >= 'a' && c <= 'f') f = c - 'a' + 10;
            else continue;   /* '.' = durchsichtig */
            if (faktor == 1) fb_put_pixel((uint32_t)(x + i), (uint32_t)(y + j), sym_palette[f]);
            else fb_fill_rect((uint32_t)(x + i * faktor), (uint32_t)(y + j * faktor), (uint32_t)faktor, (uint32_t)faktor, sym_palette[f]);
        }
    }
}

/* ═══ Teil 3: Zuordnung ═══ */

struct sym_eintrag {
    void (*fb16)(int32_t, int32_t);
    void (*fb32)(int32_t, int32_t);
    const char* const* t16;
    const char* const* t32;
};

static const struct sym_eintrag sym_tab[SYM_ANZAHL] = {
    [SYM_ARBEITSPLATZ]    = { 0, alt_arbeitsplatz_32, px_arbeitsplatz_16, 0 },
    [SYM_ORDNER]          = { alt_ordner_16, alt_ordner_32, 0, 0 },
    [SYM_PAPIERKORB]      = { 0, alt_papierkorb_32, px_papierkorb_16, 0 },
    [SYM_CMD]             = { alt_cmd_16, alt_cmd_32, 0, 0 },
    [SYM_TERMINAL]        = { alt_terminal_16, alt_terminal_32, 0, 0 },
    [SYM_ZEICHENTABELLE]  = { alt_zeichentabelle_16, alt_zeichentabelle_32, 0, 0 },
    [SYM_PROGRAMM]        = { 0, alt_programm_32, 0, 0 },          /* 16: alt_programm_16 mit Farbe, siehe unten */
    [SYM_DESKTOP]         = { alt_desktop_16, 0, 0, 0 },
    [SYM_BROWSER]         = { alt_browser_16, 0, 0, px_browser_32 },
    [SYM_DOKUMENT]        = { alt_dokument_16, 0, 0, 0 },
    [SYM_TEXT]            = { 0, 0, px_text_16, 0 },
    [SYM_EINSTELLUNG]     = { 0, 0, px_einstellung_16, 0 },
    [SYM_BILD]            = { 0, 0, px_bild_16, 0 },
    [SYM_AUDIO]           = { 0, 0, px_audio_16, 0 },
    [SYM_VIDEO]           = { 0, 0, px_video_16, px_video_32 },
    [SYM_PDF]             = { 0, 0, px_pdf_16, 0 },
    [SYM_HTML]            = { 0, 0, px_html_16, 0 },
    [SYM_ARCHIV]          = { 0, 0, px_archiv_16, 0 },
    [SYM_BATCH]           = { 0, 0, px_batch_16, 0 },
    [SYM_SCHRIFT]         = { 0, 0, px_schrift_16, 0 },
    [SYM_ELF]             = { 0, 0, px_elf_16, 0 },
    [SYM_FESTPLATTE]      = { 0, 0, px_festplatte_16, 0 },
    [SYM_USB]             = { 0, 0, px_usb_16, 0 },
    [SYM_NETZLW]          = { 0, 0, px_netzlw_16, 0 },
    [SYM_EDITOR]          = { 0, 0, px_editor_16, px_editor_32 },
    [SYM_RECHNER]         = { 0, 0, px_rechner_16, px_rechner_32 },
    [SYM_PAINT]           = { 0, 0, px_paint_16, px_paint_32 },
    [SYM_ADRESSBUCH]      = { 0, 0, px_adressbuch_16, px_adressbuch_32 },
    [SYM_KALENDER]        = { 0, 0, px_kalender_16, px_kalender_32 },
    [SYM_WORDPAD]         = { 0, 0, px_wordpad_16, px_wordpad_32 },
    [SYM_MEDIEN]          = { 0, 0, px_medien_16, px_medien_32 },
    [SYM_TASKMGR]         = { 0, 0, px_taskmgr_16, px_taskmgr_32 },
    [SYM_GERAETE] = { 0, systst_icon_geraete, px_geraete_16, 0 },
    [SYM_SYSPRUEF] = { 0, systst_icon_systempruefung, px_syspruef_16, 0 },
    [SYM_UPDATE] = { 0, systst_icon_update, px_update_16, 0 },
    [SYM_SICHERUNG] = { 0, systst_icon_sicherung, px_sicherung_16, 0 },
    [SYM_RESMON] = { 0, systst_icon_ressourcenmonitor, px_resmon_16, 0 },
    [SYM_SCANDISK] = { 0, systst_icon_scandisk, px_scandisk_16, 0 },
    [SYM_DEFRAG] = { 0, systst_icon_defrag, px_defrag_16, 0 },
    [SYM_SICHERHEIT] = { 0, systst_icon_schloss, 0, 0 },
    [SYM_SCHILD] = { 0, systst_icon_schild, 0, 0 },
    [SYM_BENUTZER] = { 0, systst_icon_person, 0, 0 },
    [SYM_ANZEIGE] = { 0, systst_icon_anzeige, 0, 0 },
    [SYM_SYSTEM] = { 0, systst_icon_system, 0, 0 },
    [SYM_SOFTWARE] = { 0, systst_icon_software, 0, 0 },
    [SYM_MAUS] = { 0, systst_icon_maus, 0, 0 },
    [SYM_FINGERABDRUCK] = { 0, systst_icon_fingerabdruck, 0, 0 },
    [SYM_USB_EINST] = { 0, systst_icon_usb, 0, 0 },
    [SYM_BLUETOOTH] = { 0, systst_icon_bluetooth, 0, 0 },
    [SYM_FREIGABE] = { 0, systst_icon_freigabe, 0, 0 },
    [SYM_WLAN] = { 0, systst_icon_wlan, 0, 0 },
    [SYM_WIEDERHERST] = { 0, systst_icon_wiederherstellung, 0, 0 },
    [SYM_PLATTENVERW] = { 0, systst_icon_festplatten, 0, 0 },
    [SYM_TASTATUR] = { 0, systst_icon_tastatur, 0, 0 },
    [SYM_UHR] = { 0, systst_icon_uhr, 0, 0 },
    [SYM_INFO] = { 0, systst_icon_info, 0, 0 },
    [SYM_NETZWERK] = { 0, systst_icon_netzwerk, 0, 0 },
    [SYM_AKKU] = { 0, systst_icon_akku, 0, 0 },
    [SYM_ENERGIE] = { 0, systst_icon_energie, 0, 0 },
    [SYM_DRUCKER] = { 0, systst_icon_drucker, 0, 0 },
    [SYM_TOENE] = { 0, systst_icon_toene, 0, 0 },
    [SYM_SPRACHE] = { 0, systst_icon_sprache, 0, 0 },
    [SYM_MOBILFUNK] = { 0, systst_icon_mobilfunk, 0, 0 },
    [SYM_TELEFON]   = { alt_telefon_16, alt_telefon_32, 0, 0 },
    [SYM_RETROWATCH] = { alt_retrowatch_16, alt_retrowatch_32, 0, 0 },
    [SYM_SMS]       = { alt_sms_16, alt_sms_32, 0, 0 },
    [SYM_PROGRAMME]       = { 0, 0, 0, px_programme_32 },
    [SYM_DOKUMENTE]       = { 0, 0, 0, px_dokumente_32 },
    [SYM_SYSTEMSTEUERUNG] = { 0, 0, 0, px_systemsteuerung_32 },
    [SYM_SUCHEN]          = { 0, 0, 0, px_suchen_32 },
    [SYM_HILFE]           = { 0, 0, 0, px_hilfe_32 },
    [SYM_AUSFUEHREN]      = { 0, 0, 0, px_ausfuehren_32 },
    [SYM_BILDSCHIRMFOTO]  = { 0, 0, 0, px_bildschirmfoto_32 },
    [SYM_BEENDEN]         = { 0, 0, 0, px_beenden_32 },
};

void symbol_zeichnen(int id, int groesse, int32_t x, int32_t y) {
    if (id <= SYM_KEINS || id >= SYM_ANZAHL) return;
    const struct sym_eintrag* e = &sym_tab[id];
    if (groesse >= 32) {
        if (e->fb32) { e->fb32(x, y); return; }
        if (e->t32)  { tabelle_zeichnen(e->t32, 32, 1, x, y); return; }
        if (e->t16)  { tabelle_zeichnen(e->t16, 16, 2, x, y); return; }   /* verdoppelt, ohne Glaettung */
        if (id == SYM_PROGRAMM) { alt_programm_32(x, y); return; }
        if (e->fb16) { e->fb16(x + 8, y + 8); return; }                    /* nur klein vorhanden: mittig */
        return;
    }
    if (e->fb16) { e->fb16(x, y); return; }
    if (e->t16)  { tabelle_zeichnen(e->t16, 16, 1, x, y); return; }
    if (id == SYM_PROGRAMM) { alt_programm_16(x, y, symbol_farbe_fuer("")); return; }
    if (e->t32) {   /* nur gross vorhanden: jedes zweite Pixel */
        static const char* halb[16]; static char puffer[16][17];
        for (int j = 0; j < 16; j++) { for (int i = 0; i < 16; i++) puffer[j][i] = e->t32[j * 2][i * 2]; puffer[j][16] = 0; halb[j] = puffer[j]; }
        tabelle_zeichnen(halb, 16, 1, x, y);
    }
}

/* Eingebaute Programme (deutsche Namen wie im Startmenue/Ausfuehren) -> Symbol */
static const struct { const char* name; int sym; } eingebaut[] = {
    { "Eingabeaufforderung", SYM_CMD },     { "Explorer", SYM_ORDNER },       { "Browser", SYM_BROWSER },
    { "Editor", SYM_EDITOR },               { "Rechner", SYM_RECHNER },       { "Paint", SYM_PAINT },
    { "Adressbuch", SYM_ADRESSBUCH },       { "Kalender", SYM_KALENDER },     { "WordPad", SYM_WORDPAD },
    { "Medienwiedergabe", SYM_MEDIEN },     { "Videoplayer", SYM_VIDEO },     { "Task-Manager", SYM_TASKMGR },
    { "Geraete-Manager", SYM_GERAETE },     { "Systempruefung", SYM_SYSPRUEF }, { "Update", SYM_UPDATE },
    { "Sicherung", SYM_SICHERUNG },         { "Ressourcenmonitor", SYM_RESMON }, { "ScanDisk", SYM_SCANDISK },
    { "Defragmentierung", SYM_DEFRAG },     { "Arbeitsplatz", SYM_ARBEITSPLATZ }, { "Papierkorb", SYM_PAPIERKORB },
    { "Dokumente", SYM_ORDNER },            { "Systemsteuerung", SYM_SYSTEMSTEUERUNG },
    { "Terminal", SYM_TERMINAL },           { "Zeichentabelle", SYM_ZEICHENTABELLE },
    { "Mobilfunk", SYM_MOBILFUNK },
    { "Telefon", SYM_TELEFON },             { "Phone", SYM_TELEFON },
    { "Uhr", SYM_RETROWATCH },
};

int symbol_fuer_eingebaut(const char* name) {
    if (!name) return SYM_KEINS;
    for (unsigned i = 0; i < sizeof eingebaut / sizeof eingebaut[0]; i++)
        if (strcmp(name, eingebaut[i].name) == 0) return eingebaut[i].sym;
    return SYM_KEINS;
}

void symbol_programm_zeichnen(const char* prog, const char* farbname, int groesse, int32_t x, int32_t y) {
    int s = symbol_fuer_eingebaut(prog);
    if (s != SYM_KEINS) { symbol_zeichnen(s, groesse, x, y); return; }
    if (prog && pe_icon_ist_exe(prog)) {                 /* Windows-Programm/Paketprogramm: Symbol aus der Datei */
        const uint32_t* px = groesse >= 32 ? pe_icon_32(prog) : pe_icon_16(prog);
        if (px) { pe_icon_zeichnen(px, groesse >= 32 ? 32 : 16, x, y); return; }
    }
    if (groesse >= 32) alt_programm_32(x, y);
    else alt_programm_16(x, y, symbol_farbe_fuer(farbname ? farbname : (prog ? prog : "")));
}
