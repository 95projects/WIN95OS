/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef RENDER_H
#define RENDER_H

#include "html.h"
#include "text.h"

/*
 * Painter des Browsers.
 *
 * Zeichnet einen mit layout.c gelegten Baum in einen Pixelpuffer und blittet ihn ins Fenster. Reihenfolge nach
 * CSS: Stapelkontexte (z-index, position, opacity), je Kontext Hintergruende/Rahmen der Bloecke, Floats,
 * Inline-Inhalt (Text, Bilder, Steuerelemente), dann positionierte Elemente nach z-index.
 * Unterstuetzt: Hintergrundfarben, lineare/radiale Farbverlaeufe, abgerundete Ecken mit Kantenglaettung,
 * Rahmen (solid/dashed/dotted/double/groove/ridge/inset/outset, je Seite eigene Farbe), box-shadow (aussen und innen,
 * mit Unschaerfe), Deckkraft (auch fuer ganze Gruppen), overflow-Beschnitt, Textdekoration, Bilder mit object-fit,
 * aufgerundete Bilder, aufzaehlungszeichen, position:fixed.
 * Dazu: 2D-Transformationen und Filter (Teilbaum in eigenen Puffer, bilinear abgebildet), backdrop-filter, position:sticky, column-rule.
 * Nicht unterstuetzt: 3D-Transformationen (rotateX/Y nur als Stauchung), Mehrfach-Schatten-Ausschnitte.
 */

/* fenster_x/fenster_y: linke obere Ecke des sichtbaren Bereichs auf dem Bildschirm.
 * bildlauf_x/bildlauf_y: Verschiebung des Dokuments. sichtbreite/sichthoehe: Groesse des sichtbaren Bereichs. */
/* Muss bei jeder moeglichen Aenderung des sichtbaren Inhalts gerufen werden (ausser reinem Fenster-Bildlauf), sonst bleibt das Bild stehen */
void render_ungueltig(void);
void render_statistik(int* voll, int* streifen, int* kopie);
int  render_statistik_teil(void);
/* Teilweises Neuzeichnen: nur dieser Bereich (Seitenkoordinaten) hat sich geaendert (statt render_ungueltig()). Mehrere Aufrufe werden vereinigt; ein
 * render_ungueltig() dazwischen erzwingt wieder das ganze Bild. Der Aufrufer meldet denselben Bereich dem Fensterverwalter (wm_mark_dirty_rect). */
void render_ungueltig_bereich(int x0, int y0, int x1, int y1);
int  render_bereich_holen(int* x0, int* y0, int* x1, int* y1);   /* der angesammelte Schadensbereich (0 = keiner) */
/* Bereich, den ein Element samt Nachkommen, Schatten und eigener Transformation belegt (Seitenkoordinaten); 0 = nicht bestimmbar -> ganz neu zeichnen */
int  render_knoten_bereich(struct dom_node* n, int* x0, int* y0, int* x1, int* y1);
void render_baum(struct dom_node* wurzel, int32_t fenster_x, int32_t fenster_y,
                 int32_t bildlauf_x, int32_t bildlauf_y, int32_t sichtbreite, int32_t sichthoehe);

/* Wie render_baum, zeichnet aber nur in einen eigenen Puffer (0x00RRGGBB, sichtbreite*sichthoehe) -- fuer Tests */
void render_in_puffer(struct dom_node* wurzel, uint32_t* px, int32_t bildlauf_x, int32_t bildlauf_y,
                      int32_t sichtbreite, int32_t sichthoehe);

/* Verweis (<a href>) unter dem Punkt (Seitenkoordinaten, also inkl. Bildlauf), sonst 0. Beruecksichtigt die
 * Stapelreihenfolge: ein deckendes Element ueber einem Link blockiert ihn. */
/* Textauswahl auf der Seite: Textstelle unter einem Punkt (1 = gefunden), Bereich setzen/loeschen, alles, Text holen */
int  render_text_stelle(struct dom_node* wurzel, int32_t x, int32_t y, struct dom_node** knoten, int* idx);
void render_auswahl_setzen(struct dom_node* wurzel, struct dom_node* an, int ai, struct dom_node* fn, int fi);
void render_auswahl_loeschen(struct dom_node* wurzel);
/* CSS Custom Highlight API (CSS.highlights / ::highlight()): Bereiche in Textknoten (Byte-Offsets) mit Farben. bg/fg = CSS-Farbtext (0/leer = keine),
 * deko = DEC_*-Bits. Reihenfolge = Rangfolge (spaeter gezeichnet = oben). Rueckgabe 0, wenn die Tabelle voll ist. */
void render_highlight_loeschen(void);
void render_highlight_knoten_frei(struct dom_node* t);   /* Knoten wird freigegeben: seine Bereiche entfernen */
int  render_highlight_add(struct dom_node* t, int von, int bis, const char* bg, const char* fg, int deko);
int  render_auswahl_alles(struct dom_node* wurzel, struct dom_node** an, int* ai, struct dom_node** fn, int* fi);
int  render_auswahl_text(struct dom_node* wurzel, char* out, int max);   /* Laenge, 0 = nichts markiert */
/* Suchen auf der Seite: Anzahl der Treffer; Treffer Nummer nr (ab 0) kommt in kn/von/bis (Textknoten, Byte-Bereich) */
int  render_suchen(struct dom_node* wurzel, const char* q, int nr, struct dom_node** kn, int* von, int* bis);
int  render_caret_ort(struct dom_node* t, int idx, int32_t* x, int32_t* y, int32_t* h);   /* genauer Ort der Schreibmarke (Text oder Element) */
int  render_text_ort(struct dom_node* t, int idx, int32_t* x, int32_t* y, int32_t* h);   /* Ort (Dokument) der Textstelle */
struct dom_node* render_treffer_finden(struct dom_node* wurzel, int32_t x, int32_t y);

/* <video> unter dem Punkt (Seitenkoordinaten), sonst 0 */
struct dom_node* render_video_finden(struct dom_node* wurzel, int32_t x, int32_t y);

/* <summary> eines <details> unter dem Punkt (Seitenkoordinaten), sonst 0 */
struct dom_node* render_zusammenfassung_finden(struct dom_node* wurzel, int32_t x, int32_t y);

/* Optional: liefert das aktuelle Bild eines <video> (0x00RRGGBB, *w x *h) oder 0 (dann wird ein Platzhalter gezeichnet) */
extern const uint32_t* (*render_video_quelle)(struct dom_node* video, int* w, int* h);

/* Optional: Zustand der Wiedergabe fuer dieses <video>: 1 = hat Bild, *pos/*dauer in ms (dauer 0 = unbekannt),
 * *zustand 0 spielt, 1 angehalten, 2 zu Ende. 0 = keine Anzeige. */
extern int (*render_video_status)(struct dom_node* video, uint32_t* pos, uint32_t* dauer, int* zustand);

/* Bildlaufbereiche (overflow:auto/scroll). Koordinaten = Seitenkoordinaten. */
int render_ist_scroller(struct dom_node* n);
void render_scroll_stand(struct dom_node* n, int* sx, int* sy);               /* begrenzter Stand (0/0, wenn kein Bereich) */
struct dom_node* render_scroller_an(struct dom_node* wurzel, int x, int y);   /* tiefster Bereich unter dem Punkt */
/* Rollbalken unter dem Punkt; teil 1 Pfeil zurueck, 2 Seite zurueck, 3 Griff, 4 Seite vor, 5 Pfeil vor; achse 0 senkrecht */
int render_scroll_leiste(struct dom_node* wurzel, int x, int y, struct dom_node** n, int* achse, int* teil);
int render_scroll_schritt(struct dom_node* n, int achse, int delta);
int render_scroll_seite(struct dom_node* n, int achse, int richtung);
int render_scroll_ziehen(struct dom_node* n, int achse, int start, int dpx);
int render_scroll_stand_achse(struct dom_node* n, int achse);
int render_scroll_rad(struct dom_node* wurzel, int x, int y, int dx, int dy);  /* 1 = ein Bereich hat gescrollt */

struct dom_node* render_scroll_geaendert(void);   /* zuletzt gescrollter Bereich (und vergessen), fuer das JS-Ereignis "scroll" */
void render_scroll_vergessen(struct dom_node* n);
int render_scroll_masse(struct dom_node* n, int* sx, int* sy, int* sw, int* sh, int* cw, int* ch);
void render_scroll_setzen_xy(struct dom_node* n, int x, int y);
void render_scroll_sichtbar(struct dom_node* n);
void render_scroll_animieren(struct dom_node* n, int x, int y);   /* sanft (220 ms) */
int render_scroll_tick(unsigned long long ms);                    /* 1, solange etwas animiert wird */
struct dom_node* render_scroll_ende_holen(void);                  /* Bereich, dessen Animation gerade endete */
void render_scroll_anim_verwerfen(void);

#endif /* RENDER_H */
