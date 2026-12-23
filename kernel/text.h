/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef TEXT_H
#define TEXT_H

#include <stdint.h>

/*
 * Schrift fuer den Browser (Textmasse und Zeichnen). Text ist UTF-8 (Nov 2026); Start/Laenge sind Byte-Angaben.
 * Gezeichnet wird mit TrueType-Systemschriften (text.c: Liberation/DejaVu aus C:\WIN95OS\SCHRIFTEN, Ersatzkette je
 * Zeichen, Kaestchen fuer fehlende Zeichen). Nur ohne diese Dateien gilt die alte Bitmap-Schrift:
 *
 * Es gibt nur EINE Bitmap-Schrift (8x16, font.c). Der Browser rechnet sie auf jede Pixelgroesse um
 * (Flaechenmittelung beim Verkleinern, weiche Kanten beim Vergroessern) und gibt ihr
 * Proportionalschrift-Abstaende: die Breite eines Zeichens ist seine Tintenbreite + 1 (Leerzeichen 4),
 * hoechstens 8 Einheiten. Fuer Monospace-Schrift (code, pre) bleibt jedes Zeichen 8 Einheiten breit.
 * Eine Einheit ist px/16 Pixel; Breiten werden deshalb in 1/16 Pixel summiert und erst am Ende gerundet.
 */

struct canvas {
    uint32_t* px;           /* 0x00RRGGBB, zeilenweise */
    int w, h;               /* Groesse des Puffers */
    int cx0, cy0, cx1, cy1; /* Zeichenbereich (x1/y1 exklusiv) */
};

void txt_init(void);
/* Oberflaeche (8x16-Zellraster): Glyphe fuer beliebigen Codepunkt aus den Systemschriften; out >= 32 Byte (16 je Zelle); Rueckgabe 1 oder 2 Zellen */
int  txt_zelle_glyph(uint32_t cp, uint8_t* out);
/* Systemschriften laden (einmal, vor dem ersten Layout; Browserstart) */
void txt_systemschriften_laden(void);
int  txt_systemschriften_da(void);
/* Ansicht > Bitmap-Schrift: 1 = nur die eingebaute 8x16-Schrift (wie vor Nov 2026) */
void txt_bitmap_erzwingen(int an);
int  txt_bitmap_erzwungen(void);
/* Stilwert mono -> tatsaechliche Schrift (0/1 Bitmap, sonst wfont-ID); ist die Schrift Monospace? */
int  txt_schrift(int mono);
int  txt_ist_mono(int mono);
/* CSS-Familienname -> Systemschrift: 0 = keine, -1 = bekannt, aber nicht geladen, 1 = Monospace (Bitmap), sonst wfont-ID */
int  txt_system_familie(const char* name, int n);
uint32_t txt_gross(uint32_t c);
uint32_t txt_klein(uint32_t c);
/* Deckkraft (0..255) fuer alle folgenden Zeichen (wird nach dem Zeichnen auf 255 zurueckgesetzt) */
void txt_alpha_setzen(int a);

/* Vorschub eines Zeichens in 1/16 Pixel */
int  txt_adv16(uint32_t c, int px, int mono);
long txt_breite16(const char* t, int start, int len, int px, int mono, int bold, int ls, int tr);
int  txt_adv16_fett(uint32_t c, int px, int mono, int fett);
/* mono >= 2 steht fuer eine Webschrift (wfont.h); 0/1 = eingebaute Proportional-/Monospace-Schrift */
/* Breite einer Zeichenfolge in Pixeln (aufgerundet); bold/ls (Zeichenabstand in Pixeln) werden eingerechnet.
 * Unterstuetzt Texttransformation (0 keine, 1 GROSS, 2 klein, 3 Wortanfang gross); text[-1] darf gelesen werden,
 * wenn start > 0 (fuer Wortanfang), daher Zeiger auf den GANZEN Text plus Start/Laenge. */
/* Schnittwahl fuer Breitenfunktionen: Bit 0 fett, Bit 1 kursiv (Webschriften mit echtem Kursivschnitt haben eigene Breiten) */
#define TXT_STIL(st) (((st)->weight >= 600 ? 1 : 0) | ((st)->italic ? 2 : 0))
int  txt_breite(const char* text, int start, int len, int px, int mono, int bold, int ls, int transform);
/* Ein Zeichen (Codepunkt ab Byte idx) nach Texttransformation; _l liefert die Bytelaenge (Folgebyte: Zeichen 0, Laenge 1) */
uint32_t txt_zeichen(const char* text, int idx, int transform);
uint32_t txt_zeichen_l(const char* text, int idx, int transform, int* l);

/* Hoehe ueber der Grundlinie (Aufstieg) und darunter (Abstieg) fuer die Schriftgroesse px (Summe = px) */
int  txt_aufstieg(int px);
int  txt_abstieg(int px);
/* dasselbe fuer eine bestimmte Schrift (mono = Schrift-ID, bei Webschriften deren eigene Masse aus hhea/OS2) */
int  txt_aufstieg_f(int px, int mono, int stil);
int  txt_abstieg_f(int px, int mono, int stil);
/* ... aus einem Stil (Schrift, Groesse, Schnitt) */
#define TXT_A(st) txt_aufstieg_f((st)->font_px < 1 ? 1 : (st)->font_px, (st)->mono, TXT_STIL(st))
#define TXT_D(st) txt_abstieg_f((st)->font_px < 1 ? 1 : (st)->font_px, (st)->mono, TXT_STIL(st))

/* Text mit Leerraumzusammenfassung zeichnen (ein Fragment aus layout.c): (x, y) = linke obere Ecke der
 * Schriftbox (Hoehe px). pre = 1: Leerraum nicht zusammenfassen. */
void txt_zeichnen(struct canvas* cv, int x, int y, const char* text, int start, int len, int px, int mono,
                  int bold, int italic, int ls, int transform, int pre, uint32_t farbe);

/* Dasselbe von rechts nach links (RTL-Wort, Bidi): gleiche Breite, erstes Zeichen rechts, Klammern gespiegelt */
void txt_zeichnen_rtl(struct canvas* cv, int x, int y, const char* text, int start, int len, int px, int mono,
                      int bold, int italic, int ls, int transform, int pre, uint32_t farbe);

/* Einzelne Zeichen (Formulare, Aufzaehlung) */
void txt_zeichen_roh(struct canvas* cv, int x, int y, uint32_t c, int px, int mono, int bold, uint32_t farbe);

/* Pixel mit Alpha (0..255) ueberblenden, farbe = 0x00RRGGBB */
static inline void cv_misch(struct canvas* cv, int x, int y, uint32_t farbe, int a) {
    if (a <= 0 || x < cv->cx0 || x >= cv->cx1 || y < cv->cy0 || y >= cv->cy1) return;
    uint32_t* d = &cv->px[(long)y * cv->w + x];
    if (a >= 255) { *d = farbe & 0xFFFFFF; return; }
    uint32_t o = *d;
    uint32_t r = ((o >> 16) & 255) * (255 - a) + ((farbe >> 16) & 255) * a;
    uint32_t g = ((o >> 8) & 255) * (255 - a) + ((farbe >> 8) & 255) * a;
    uint32_t b = (o & 255) * (255 - a) + (farbe & 255) * a;
    r = (r + 127) / 255; g = (g + 127) / 255; b = (b + 127) / 255;
    *d = (r << 16) | (g << 8) | b;
}

#endif
