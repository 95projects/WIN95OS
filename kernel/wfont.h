/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef WFONT_H
#define WFONT_H

#include <stdint.h>

/*
 * Win95OS - Webschriften (wfont.c): TrueType-/WOFF1-Schriften aus @font-face.
 *
 * Gelesen werden sfnt-Dateien mit "glyf"-Umrissen (TrueType; auch WOFF1, das nur zlib-gepackte Tabellen sind).
 * Kerning aus GPOS (PairPos, Merkmal "kern") oder der alten "kern"-Tabelle. Nicht unterstuetzt: CFF-Umrisse (.otf mit "CFF "), GSUB (Ligaturen), Variationsachsen
 * (es gilt die Standardinstanz). Text im DOM ist Latin-1, daher zaehlt jedes Byte als Unicode-Zeichen U+0000..U+00FF.
 *
 * Eine Familie hat bis zu vier Schnitte (normal, fett, kursiv, fett kursiv; stil = fett | kursiv << 1). Der Browser kodiert die Familie im Stilfeld "mono":
 * 0 = Proportionalschrift, 1 = Monospace, ab WF_ID_BASIS (2) = Webschrift (Familie = Wert - 2).
 * Registrierte Schriften werden nie freigegeben (Zeiger bleiben fuer Layout und Painter stabil).
 */

#define WF_ID_BASIS 2
#define WF_FAMILIEN 40

struct wf_maske {
    int w, h;            /* Groesse der Alpha-Maske */
    int links, oben;     /* Versatz: Maske beginnt links Pixel rechts vom Stift und oben Pixel ueber der Grundlinie */
    const uint8_t* a;    /* w*h Alpha-Werte, 0..255 */
};

/* Familie nach Name suchen (Gross-/Kleinschreibung egal); 0 = unbekannt, sonst ID (>= WF_ID_BASIS) */
int  wf_familie_suchen(const char* name, int len);
/* Schrift registrieren. data = sfnt oder WOFF1 (kmalloc, wird uebernommen, auch bei Fehler freigegeben);
 * 1 = ok, 0 = nicht lesbar/zu viele. fett: Schnitt ist fett (Gewicht >= 600). */
int  wf_registrieren(const char* name, int len, int stil, uint8_t* data, uint32_t n);
/* Gibt es diesen Schnitt der Familie schon? stil = fett (Bit 0) | kursiv (Bit 1) */
int  wf_hat_schnitt(const char* name, int len, int stil);
/* Name der Familie (klein geschrieben) oder 0 */
const char* wf_familie_name(int id);
/* Gesamtzahl der gehaltenen Schriftbytes (zur Begrenzung) */
uint32_t wf_bytes(void);
/* Alles bisher Geladene gilt als Systemschrift und zaehlt nicht mehr in wf_bytes() (Grenze fuer Webschriften) */
void wf_systemschriften_fertig(void);

/* Vorschub in 1/16 Pixel (0 bei unbekanntem Zeichen -> der Aufrufer nimmt die Bitmap-Schrift) */
int  wf_adv16(int id, int stil, unsigned c, int px);
/* Hat die gewaehlte Schrift fuer c ein Zeichen? */
int  wf_hat_zeichen(int id, int stil, unsigned c);
/* Gewaehlter Schnitt tatsaechlich fett / kursiv? (sonst baut der Aufrufer Fett bzw. Schraegstellung nach) */
int  wf_schnitt_fett(int id, int stil);
int  wf_schnitt_kursiv(int id, int stil);
/* Kerning zwischen c1 und c2 in 1/16 Pixel (0 = keines) */
int  wf_kern16(int id, int stil, unsigned c1, unsigned c2, int px);
/* Zeilenmasse der Webschrift in Pixeln (Aufstieg, Abstieg, Zeilenabstand; gerundet); 0 = keine Webschrift */
int  wf_metrik(int id, int stil, int px, int* asc, int* desc, int* gap);
/* Maske fuer Zeichen c bei Groesse px (gepuffert); 0 = leer/unbekannt */
const struct wf_maske* wf_maske(int id, int stil, unsigned c, int px);

/* Farb-Bitmap-Zeichen (CBDT/CBLC, z. B. Noto Color Emoji): ARGB (nicht vormultipliziert), links/oben wie bei wf_maske; 0 = keines */
struct wf_bild { int w, h; int links, oben; const uint32_t* a; };
int wf_hat_farbe(int id, int stil);
const struct wf_bild* wf_farbbild(int id, int stil, unsigned c, int px);

#endif
