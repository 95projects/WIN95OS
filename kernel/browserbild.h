/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef BROWSERBILD_H
#define BROWSERBILD_H

#include <stdint.h>

/*
 * Bilder fuer den Browser (<img>): dekodiert BMP/PNG/JPEG/GIF mit demselben
 * Dekoder wie der Bildbetrachter (userlib/bilddec.h, hier ohne Fliesskomma --
 * der Kernel ist ohne SSE gebaut) und rechnet das Ergebnis auf die
 * Anzeigegroesse herunter (Mittelwertbildung), Transparenz wird auf Weiss
 * gerechnet. Grosse Puffer kommen aus dem Seitenspeicher (pmm), nicht aus
 * dem 16-MB-Heap.
 *
 * WebP (verlustfrei, verlustbehaftet, Alpha, Animation; webp.c) und animierte GIFs werden als Bildfolge gehalten (alle Bilder fertig
 * skaliert, Gesamtspeicher begrenzt); browserbild_weiter() schaltet nach der Bilddauer weiter. Schleifenanzahl wird ignoriert (Endlosschleife).
 * Nicht unterstuetzt (ehrlich): Bilder > BROWSERBILD_MAX_PIXEL, Farbprofile (ICC) und Metadaten.
 */

#define BROWSERBILD_MAX_PIXEL (2000u * 1000u)          /* Quellbild, danach "zu gross" */
#define BROWSERBILD_MAX_DATEI (2u * 1024u * 1024u)     /* heruntergeladene Datei */

struct browser_bild {
    int w, h;            /* Anzeigegroesse (fertig skaliert) */
    uint32_t* px;        /* 0x00RRGGBB, zeilenweise, w*h */
    uint64_t seiten;     /* belegte Seiten (fuer die Freigabe) */
    /* Bildfolge (animiertes WebP/GIF): px zeigt auf das aktuelle Bild in alle; nf = 1: Standbild */
    uint32_t* alle; int nf, cur; uint32_t* dauer; uint64_t t_ms;
};
extern int browserbild_anim_zahl;                         /* lebende Bildfolgen (der Browser tickt nur, wenn > 0) */
int browserbild_weiter(struct browser_bild* b, uint64_t jetzt_ms);   /* 1 = Bild gewechselt */

/* Grosse Arbeits-/Download-Puffer (Seitenspeicher, identity-gemappt). */
void* browserbild_puffer(uint64_t bytes, uint64_t* seiten_out);
void  browserbild_puffer_frei(void* p, uint64_t seiten);

/* Datei -> skaliertes Bild. ziel_w/ziel_h: gewuenschte Anzeigegroesse aus den
 * HTML-Attributen (0 = unbekannt); max_w: breiter wird nicht (Seitenbreite).
 * Rueckgabe 0 = Fehler (*fehler zeigt auf einen statischen Text). */
/* Rechenfenster (SMP-Phase 4), siehe browserbild.c: nur aus einem Hintergrund-Task, der die Kernel-Sperre haelt. */
struct browser_bild* browserbild_dekodieren_ohne_sperre(const uint8_t* daten, uint32_t n, int ziel_w, int ziel_h, int max_w, const char** fehler);
struct browser_bild* browserbild_dekodieren(const uint8_t* daten, uint32_t n,
                                            int ziel_w, int ziel_h, int max_w,
                                            const char** fehler);
uint32_t* browserbild_argb(const uint8_t* daten, uint32_t n, int* w, int* h, uint64_t* seiten, const char** fehler);   /* volle Groesse, gerades ARGB */
uint32_t* browserbild_mjpeg_argb(const uint8_t* daten, uint32_t n, int* w, int* h, uint64_t* seiten, const char** fehler);   /* Kamerabild, fehlende DHT wird ergaenzt */
/* Mauszeiger-Bild fuer CSS cursor: url(): ARGB (0xAARRGGBB, mit Alpha), hoechstens 32x32 (groessere werden verkleinert). 0 = Fehler. Mit browserbild_freigeben() freigeben. */
struct browser_bild* browserbild_zeiger(const uint8_t* daten, uint32_t n, const char** fehler);
void browserbild_freigeben(struct browser_bild* b);

#endif
