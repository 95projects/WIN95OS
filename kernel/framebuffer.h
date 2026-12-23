/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef FRAMEBUFFER_H
#define FRAMEBUFFER_H

#include <stdint.h>
#include "../include/boot_info.h"

/*
 * Framebuffer-Treiber
 *
 * Zeichnet direkt in den GOP-Framebuffer (32 Bit pro Pixel).
 *
 * WICHTIG: Alle COLOR_*-Konstanten sind als 0x00RRGGBB notiert.
 * Die Umsortierung auf die Byte-Reihenfolge der Hardware (UEFI GOP
 * legt meist BGRA ab) macht fb_color() intern — hier also immer
 * ganz normal RGB schreiben.
 */

/* Win95-Farben — Format 0x00RRGGBB */
#define COLOR_BLACK       0x00000000
#define COLOR_WHITE       0x00FFFFFF
#define COLOR_LIGHT_GREY  0x00C0C0C0  /* Win95 Fenster-Hintergrund */
#define COLOR_DARK_GREY   0x00808080
#define COLOR_BLUE        0x000000FF  /* Blau */
#define COLOR_NAVY        0x00000080  /* Dunkelblau */
#define COLOR_TEAL        0x00008080  /* Win95 Desktop Teal */
#define COLOR_YELLOW      0x00FFFF00
#define COLOR_RED         0x00FF0000
#define COLOR_GREEN       0x0000FF00

/* Win95-spezifische UI-Farben — Format 0x00RRGGBB */
#define WIN95_DESKTOP     0x00008080  /* Teal Desktop */
#define WIN95_WINDOW_BG   0x00C0C0C0  /* Silbergrau */
#define WIN95_TITLEBAR    0x00000080  /* Dunkelblau */
#define WIN95_TITLE_TEXT  0x00FFFFFF  /* Weiß */
#define WIN95_HIGHLIGHT   0x00FFFFFF  /* 3D-Kante hell */
#define WIN95_SHADOW      0x00808080  /* 3D-Kante dunkel */
#define WIN95_DARK_SHADOW 0x00404040  /* 3D-Kante ganz dunkel */
#define WIN95_BUTTON_FACE 0x00C0C0C0  /* Button-Hintergrund */

void fb_init(struct framebuffer_info* fb_info);

/* Aktiviert den Doppelpuffer (fb_back) -- ERST aufrufen, NACHDEM
 * heap_init() gelaufen ist (siehe framebuffer.c fuer den echten Fehler,
 * der das noetig gemacht hat: fb_init() laeuft aus Boot-Reihenfolge-
 * Gruenden lange vor heap_init(), ein kmalloc() darin waere immer
 * fehlgeschlagen). Vor diesem Aufruf zeichnet fb_ziel() automatisch
 * direkt auf den sichtbaren Bildschirm (kein Fehler, nur weniger
 * Puffer) -- betrifft nur die Boot-Log-Ausgabe der ersten paar
 * Sekunden. */
void fb_back_aktivieren(void);

/* Farbformat umschalten: 1 = BGRA (UEFI-Standard, Vorgabe),
 * 0 = RGB direkt. Nur noetig, falls Farben vertauscht wirken. */
void fb_set_swap_rb(int enabled);
int  fb_get_swap_rb(void);

/* Zeichenziel zeitweise auf einen eigenen Pixelpuffer (w*h*4 Byte)
 * umleiten und wieder zurueck — siehe framebuffer.c. */
int  fb_ziel_umleiten(uint32_t* puffer, uint32_t w, uint32_t h);
/* Fenster-Zwischenpuffer (wm.c): Puffer steht fuer das Bildschirmrechteck (x,y,w,h), Koordinaten bleiben
 * Bildschirmkoordinaten; gezeichnet wird nur in (rx,ry,rw,rh). 1 = umgeschaltet. */
int  fb_ziel_bereich(uint32_t* puffer, int32_t x, int32_t y, uint32_t w, uint32_t h,
                     int32_t rx, int32_t ry, uint32_t rw, uint32_t rh);
void fb_ziel_bereich_ende(void);
void fb_ziel_zuruecksetzen(void);
void fb_puffer_kopieren(int32_t x, int32_t y, const uint32_t* src,
                        uint32_t w, uint32_t h);

void fb_blit_rgb(int32_t x, int32_t y, const uint32_t* src,
                 uint32_t w, uint32_t h);   /* Quelle 0x00RRGGBB */

/* Basis-Zeichenfunktionen */
void fb_put_pixel(uint32_t x, uint32_t y, uint32_t color);
void fb_fill_rect(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t color);
void fb_fill_rect_alpha(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t rgb, uint32_t alpha);   /* alpha 0..255 */
void fb_auswahl_rechteck(int x, int y, int w, int h, int cx, int cy, int cw, int ch);   /* Windows-10/11-Auswahlrechteck, beschnitten */
void fb_draw_hline(uint32_t x, uint32_t y, uint32_t w, uint32_t color);
void fb_draw_vline(uint32_t x, uint32_t y, uint32_t h, uint32_t color);
void fb_draw_rect(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t color);
void fb_clear(uint32_t color);

/* Kompletten Zeichenpuffer auf den echten Bildschirm bringen — siehe
 * ausfuehrlichen Kommentar in framebuffer.c. Nach einem fertigen
 * Neuaufbau aufrufen, NICHT nach jeder einzelnen Zeichenfunktion. */
void fb_present(void);
void fb_parallel_setzen(int an);   /* 0 = Praesentieren nur auf einem Kern (Notschalter) */
void fb_praesent_messwerte(uint64_t* letzt_tsc, uint64_t* max_tsc, int* kerne);
void fb_neu_zeichnen_erzwingen(void);   /* Schattenbild verwerfen: naechstes fb_present() sendet alles (nach S3) */

/* Wie fb_present(), aber nur fuer den Zeilenstreifen [y, y+h) (in
 * Pixeln) -- siehe framebuffer.c fuer die Begruendung (Boot-Log-
 * Textzeilen in console.c). */
void fb_present_rect(uint32_t y, uint32_t h);

/* Schnittbereich: solange gesetzt, schreiben alle fb_*-Zeichenfunktionen nur
 * innerhalb (x,y,w,h) — fuer teilweises Neuzeichnen, siehe framebuffer.c. */
void fb_present_area(uint32_t x, uint32_t y, uint32_t w, uint32_t h);   /* wie _rect, auch waagerecht begrenzt */
void fb_clip_setzen(uint32_t x, uint32_t y, uint32_t w, uint32_t h);
void fb_clip_aufheben(void);
int  fb_clip_trifft(int32_t x, int32_t y, uint32_t w, uint32_t h);   /* beruehrt das Rechteck den Schnittbereich? */
void fb_clip_schnitt(uint32_t x, uint32_t y, uint32_t w, uint32_t h);   /* verengt den Schnittbereich (eine Ebene) */
void fb_clip_zurueck(void);                                              /* stellt den Zustand vor fb_clip_schnitt() her */

/* Win95-3D-Rahmen */
void fb_draw_bevel_raised(uint32_t x, uint32_t y, uint32_t w, uint32_t h);
void fb_draw_bevel_sunken(uint32_t x, uint32_t y, uint32_t w, uint32_t h);

/* Info */
uint32_t fb_get_width(void);   /* Breite des HAUPTBILDSCHIRMS (logisch) */
uint32_t fb_desk_width(void);  /* ganzer erweiterter Desktop; bei einem Bildschirm == fb_get_width() */
uint32_t fb_desk_height(void);
int      fb_mehrere_bildschirme(void);   /* 1 = der Desktop ist ueber mehrere Bildschirme verteilt */
int      fb_haupt_setzen(int phys);       /* Hauptbildschirm wechseln (nur mit mehreren Bildschirmen), 0 = ok */
const uint32_t* fb_zeichenpuffer(uint32_t* pitch);   /* Zeichenpuffer (nur lesen), *pitch = Bytes pro Zeile */
uint32_t fb_get_pixel(uint32_t x, uint32_t y);  /* rohes Pixel lesen */
void     fb_put_pixel_raw(uint32_t x, uint32_t y, uint32_t raw);
uint64_t fb_get_base(void);    /* physische Framebuffer-Adresse */
uint32_t fb_get_pitch(void);   /* Bytes pro Zeile */
uint32_t fb_get_height(void);
uint32_t fb_get_phys_width(void);    /* echte Bildschirmgroesse (fb_get_width/height = logisch, durch UI-Skalierung geteilt) */
uint32_t fb_get_phys_height(void);
uint32_t fb_skalierung_lesen(void);  /* Prozent, 100 = keine */
uint32_t fb_skalierung_max(void);    /* groesste moegliche Stufe: logisch mindestens 640x480, hoechstens 400 */
int      fb_skalierung_setzen(uint32_t prozent);   /* 0 = ok, -1 = nicht moeglich; siehe skalierung.h fuer das Uebernehmen */
uint32_t fb_drehung_lesen(void);                   /* 0..3 = 0/90/180/270 Grad im Uhrzeigersinn */
int      fb_drehung_setzen(uint32_t drehung);      /* 0 = ok; kuerzt die Skalierung auf das Maximum der neuen Ausrichtung */
/* Absolute Touchscreen-Position (Bruchteile xv/xr, yv/yr der panelfesten Achsen) -> logische Bildschirmkoordinaten (mit Drehung) */
void     fb_beruehrung_abbilden(int64_t xv, int64_t xr, int64_t yv, int64_t yr, int* lx, int* ly);

#endif /* FRAMEBUFFER_H */
