/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef VG_H
#define VG_H

#include <stdint.h>

/*
 * Win95OS - Vektorgrafik (vg.c): der Zeichenkern fuer <canvas> (2D-Kontext) und SVG.
 *
 * Alles in Festkomma (der Kernel baut ohne SSE): Koordinaten und Matrizen sind 16.16 (vgf), Pfadpunkte liegen
 * im Raster als 24.8. Pixel sind 0xAARRGGBB, vormultipliziert (Flaechen, Verlaeufe, Muster).
 *
 * Rasterung: Kantenliste + 16 Teilzeilen je Pixelzeile, waagerecht exakte Abdeckung (24.8), Fuellregeln
 * "nonzero" und "evenodd". Strich: Segmente, Verbindungen (miter/round/bevel), Enden (butt/round/square), Strichelung
 * werden zu Vielecken, die zusammen mit nonzero gefuellt werden.
 *
 * Bewusste Grenzen (siehe BROWSER_STATUS.md): Schatten und filter ueber Zwischenflaeche (siehe vg.c), keine Pfadstriche mit
 * ungleichmaessiger Skalierung nach dem Pfadaufbau (die Strichbreite folgt der Matrix beim stroke()-Aufruf),
 * Text nur mit der eingebauten Bitmap-Schrift.
 */

typedef int32_t vgf;                    /* 16.16 */
#define VG_EINS 65536

struct vg_matrix { vgf a, b, c, d, e, f; };   /* x' = a*x + c*y + e, y' = b*x + d*y + f */

/* Bitmap, vormultipliziertes ARGB */
struct vg_flaeche {
    int w, h;
    uint32_t* px;
    uint64_t seiten;     /* Seitenspeicher-Seiten (0 = Heap) */
};

struct vg_pfad;          /* Pfad aus Linien und Kubiken */
struct vg_quelle;        /* Farbquelle: Verlauf oder Muster (Referenzzaehler) */
struct vg_ctx;           /* 2D-Zeichenkontext */

enum { VG_NONZERO = 0, VG_EVENODD = 1 };
enum { VG_CAP_BUTT = 0, VG_CAP_ROUND = 1, VG_CAP_SQUARE = 2 };
enum { VG_JOIN_MITER = 0, VG_JOIN_ROUND = 1, VG_JOIN_BEVEL = 2 };
enum { VG_ALIGN_START = 0, VG_ALIGN_END = 1, VG_ALIGN_LEFT = 2, VG_ALIGN_RIGHT = 3, VG_ALIGN_CENTER = 4 };
enum { VG_BASE_ALPHABETIC = 0, VG_BASE_TOP = 1, VG_BASE_HANGING = 2, VG_BASE_MIDDLE = 3, VG_BASE_IDEOGRAPHIC = 4, VG_BASE_BOTTOM = 5 };
enum { VG_REP_BEIDE = 0, VG_REP_X = 1, VG_REP_Y = 2, VG_REP_KEIN = 3 };
enum {
    VG_OP_SOURCE_OVER = 0, VG_OP_SOURCE_IN, VG_OP_SOURCE_OUT, VG_OP_SOURCE_ATOP,
    VG_OP_DEST_OVER, VG_OP_DEST_IN, VG_OP_DEST_OUT, VG_OP_DEST_ATOP,
    VG_OP_LIGHTER, VG_OP_COPY, VG_OP_XOR,
    VG_OP_MULTIPLY, VG_OP_SCREEN, VG_OP_OVERLAY, VG_OP_DARKEN, VG_OP_LIGHTEN,
    VG_OP_COLOR_DODGE, VG_OP_COLOR_BURN, VG_OP_HARD_LIGHT, VG_OP_SOFT_LIGHT, VG_OP_DIFFERENCE, VG_OP_EXCLUSION,
    VG_OP_ANZ
};

/* ── Hilfen ── */
vgf  vg_mul(vgf a, vgf b);
vgf  vg_div(vgf a, vgf b);
vgf  vg_wurzel(vgf v);                              /* Wurzel aus 16.16 */
void vg_sincos(vgf winkel, vgf* s, vgf* c);         /* Winkel in Bogenmass (16.16) */
vgf  vg_atan2(vgf y, vgf x);
void vg_matrix_eins(struct vg_matrix* m);
void vg_matrix_mul(struct vg_matrix* r, const struct vg_matrix* a, const struct vg_matrix* b);   /* r = a * b (b zuerst angewendet) */
int  vg_matrix_inv(struct vg_matrix* r, const struct vg_matrix* a);                              /* 0 = nicht umkehrbar */
void vg_punkt(const struct vg_matrix* m, vgf x, vgf y, vgf* ox, vgf* oy);
/* Farbe laut CSS-Text (Farbname, #hex, rgb()/rgba()/hsl()); 1 = ok, *argb ist 0xAARRGGBB, nicht vormultipliziert */
int  vg_farbe_lesen(const char* s, uint32_t* argb);

/* ── Flaeche ── */
struct vg_flaeche* vg_flaeche_neu(int w, int h);    /* transparent schwarz; 0 bei zu gross/zu wenig Speicher */
int  vg_flaeche_groesse(struct vg_flaeche* f, int w, int h);   /* neue Groesse, Inhalt geloescht; 0 = Fehler */
void vg_flaeche_frei(struct vg_flaeche* f);
void vg_flaeche_lesen(const struct vg_flaeche* f, int x, int y, int w, int h, uint8_t* rgba);       /* gerade (nicht vormultipliziert) */
void vg_flaeche_schreiben(struct vg_flaeche* f, int x, int y, int w, int h, const uint8_t* rgba,
                          int dx, int dy, int dw, int dh);                                          /* ersetzt (kein Mischen); dx.. = Ausschnitt in rgba */
#define VG_MAX_PIXEL (4u * 1024u * 1024u)

/* ── Pfad ── */
struct vg_pfad* vg_pfad_neu(void);
void vg_pfad_frei(struct vg_pfad* p);
void vg_pfad_leeren(struct vg_pfad* p);
struct vg_pfad* vg_pfad_kopie(const struct vg_pfad* p);
int  vg_pfad_leer(const struct vg_pfad* p);
int  vg_pfad_grenzen(const struct vg_pfad* p, vgf* x0, vgf* y0, vgf* x1, vgf* y1);   /* 0 = leer */
/* Alle Aufbau-Funktionen: Koordinaten im Benutzerraum, m (darf 0 sein) bildet in den Raum des Pfades ab */
void vg_pfad_move(struct vg_pfad* p, vgf x, vgf y, const struct vg_matrix* m);
void vg_pfad_line(struct vg_pfad* p, vgf x, vgf y, const struct vg_matrix* m);
void vg_pfad_kubik(struct vg_pfad* p, vgf x1, vgf y1, vgf x2, vgf y2, vgf x, vgf y, const struct vg_matrix* m);
void vg_pfad_quad(struct vg_pfad* p, vgf x1, vgf y1, vgf x, vgf y, const struct vg_matrix* m);
void vg_pfad_zu(struct vg_pfad* p);
void vg_pfad_rect(struct vg_pfad* p, vgf x, vgf y, vgf w, vgf h, const struct vg_matrix* m);
/* 0 = ok, -1 = negativer Radius (IndexSizeError) */
int  vg_pfad_arc(struct vg_pfad* p, vgf x, vgf y, vgf r, vgf a0, vgf a1, int ccw, const struct vg_matrix* m);
int  vg_pfad_ellipse(struct vg_pfad* p, vgf x, vgf y, vgf rx, vgf ry, vgf rot, vgf a0, vgf a1, int ccw, const struct vg_matrix* m);
int  vg_pfad_arcto(struct vg_pfad* p, vgf x1, vgf y1, vgf x2, vgf y2, vgf r, const struct vg_matrix* m);
void vg_pfad_rrect(struct vg_pfad* p, vgf x, vgf y, vgf w, vgf h, const vgf* radien /* 4x (rx,ry): oben-links, oben-rechts, unten-rechts, unten-links */, const struct vg_matrix* m);
void vg_pfad_anhaengen(struct vg_pfad* p, const struct vg_pfad* q, const struct vg_matrix* m);   /* q (Raum von q) mit m anfuegen */
/* SVG-Pfaddaten ("M 10 10 L ... Z") in den Pfad; Rueckgabe 1 = ganz gelesen */
int  vg_pfad_svg(struct vg_pfad* p, const char* d, const struct vg_matrix* m);
struct vg_ecke { vgf x, y, ix, iy, ox, oy; uint8_t hat_ein, hat_aus; };   /* Ecke mit ein-/ausgehender Richtung (nicht normiert) */
int  vg_pfad_polygone(const struct vg_pfad* p, vgf* out, uint8_t* neu, int max);   /* alle Teilpfade, Paare (x,y); neu[i]=1 beim Start eines Teilpfades */
int  vg_pfad_linienzug(const struct vg_pfad* p, vgf* out, int max);   /* erster Teilpfad als Linienzug, Paare (x,y) */
int  vg_pfad_ecken(const struct vg_pfad* p, struct vg_ecke* e, int max);   /* Anzahl; Punkte im Raum des Pfades */
int  vg_pfad_enthaelt(const struct vg_pfad* p, const struct vg_matrix* p2dev, vgf x, vgf y, int regel);   /* Punkt in Geraetekoordinaten */

/* ── Farbquellen ── */
struct vg_quelle* vg_verlauf_linear(vgf x0, vgf y0, vgf x1, vgf y1);
struct vg_quelle* vg_verlauf_radial(vgf x0, vgf y0, vgf r0, vgf x1, vgf y1, vgf r1);
struct vg_quelle* vg_verlauf_kegel(vgf winkel, vgf x, vgf y);
void vg_verlauf_stopp(struct vg_quelle* q, vgf offset, uint32_t argb);       /* offset 0..1 */
/* Muster aus Pixeln (Kopie). argb=1: vormultipliziertes ARGB, sonst 0x00RRGGBB (undurchsichtig) */
struct vg_quelle* vg_muster_neu(const uint32_t* px, int w, int h, int argb, int wiederholen);
void vg_quelle_matrix(struct vg_quelle* q, const struct vg_matrix* m);   /* Quellraum -> Benutzerraum (0 = keine) */
void vg_quelle_spread(struct vg_quelle* q, int s);                       /* 0 pad, 1 reflect, 2 repeat */
void vg_quelle_halten(struct vg_quelle* q);
void vg_quelle_frei(struct vg_quelle* q);

/* ── Kontext ── */
struct vg_ctx* vg_ctx_neu(struct vg_flaeche* f);
void vg_ctx_frei(struct vg_ctx* c);
void vg_ctx_flaeche_neu(struct vg_ctx* c);                   /* Flaeche wurde in der Groesse geaendert: Zustand zuruecksetzen */
struct vg_pfad* vg_ctx_pfad(struct vg_ctx* c);               /* der laufende Pfad (Geraeteraum) */
void vg_ctx_pfad_neu(struct vg_ctx* c);                      /* beginPath */
const struct vg_matrix* vg_ctx_matrix(const struct vg_ctx* c);
void vg_ctx_matrix_setzen(struct vg_ctx* c, const struct vg_matrix* m);
void vg_ctx_transform(struct vg_ctx* c, const struct vg_matrix* m);      /* c.matrix = c.matrix * m */
int  vg_ctx_save(struct vg_ctx* c);
void vg_ctx_restore(struct vg_ctx* c);
void vg_ctx_zuruecksetzen(struct vg_ctx* c);

void vg_ctx_fill_farbe(struct vg_ctx* c, uint32_t argb);
void vg_ctx_fill_quelle(struct vg_ctx* c, struct vg_quelle* q);
void vg_ctx_stroke_farbe(struct vg_ctx* c, uint32_t argb);
void vg_ctx_stroke_quelle(struct vg_ctx* c, struct vg_quelle* q);
void vg_ctx_linie(struct vg_ctx* c, vgf breite, int cap, int join, vgf miter);
void vg_ctx_strichel(struct vg_ctx* c, const vgf* lang, int n, vgf versatz);   /* n=0: aus; ungerade Zahl wird verdoppelt */
void vg_ctx_alpha(struct vg_ctx* c, vgf alpha);              /* 0..1 */
void vg_ctx_op(struct vg_ctx* c, int op);
void vg_ctx_schatten(struct vg_ctx* c, uint32_t argb, vgf blur, vgf ox, vgf oy);   /* shadowColor/Blur/Offset (Geraetepixel) */
void vg_ctx_lese_schatten(const struct vg_ctx* c, uint32_t* argb, vgf* blur, vgf* ox, vgf* oy);
int  vg_ctx_filter(struct vg_ctx* c, const char* css);   /* CSS-filter-Liste; 1 = gueltig und uebernommen */
void vg_ctx_glaetten(struct vg_ctx* c, int an);
/* Zustand lesen (fuer die Getter) */
void vg_ctx_lese_linie(const struct vg_ctx* c, vgf* breite, int* cap, int* join, vgf* miter, vgf* versatz);
int  vg_ctx_lese_strichel(const struct vg_ctx* c, vgf* lang, int max);
vgf  vg_ctx_lese_alpha(const struct vg_ctx* c);
int  vg_ctx_lese_op(const struct vg_ctx* c);
uint32_t vg_ctx_lese_farbe(const struct vg_ctx* c, int stroke, int* ist_quelle);

/* Zeichnen. user=1: der Pfad liegt im Benutzerraum (Path2D), user=0: schon im Geraeteraum (laufender Pfad). */
void vg_ctx_fuellen(struct vg_ctx* c, const struct vg_pfad* p, int user, int regel);
void vg_ctx_strich(struct vg_ctx* c, const struct vg_pfad* p, int user);
void vg_ctx_clip(struct vg_ctx* c, const struct vg_pfad* p, int user, int regel);
void vg_ctx_rect_fuellen(struct vg_ctx* c, vgf x, vgf y, vgf w, vgf h);
void vg_ctx_rect_strich(struct vg_ctx* c, vgf x, vgf y, vgf w, vgf h);
void vg_ctx_rect_loeschen(struct vg_ctx* c, vgf x, vgf y, vgf w, vgf h);
/* drawImage: Quelle als Pixel; argb=1 vormultipliziert ARGB, 0 = 0x00RRGGBB. Quell-Ausschnitt (sx,sy,sw,sh) in Pixeln, Ziel (dx,dy,dw,dh) im Benutzerraum */
void vg_ctx_bild(struct vg_ctx* c, const uint32_t* px, int w, int h, int argb,
                 vgf sx, vgf sy, vgf sw, vgf sh, vgf dx, vgf dy, vgf dw, vgf dh);
int  vg_ctx_punkt_im_pfad(struct vg_ctx* c, const struct vg_pfad* p, int user, vgf x, vgf y, int regel);

/* Text (Bitmap-Schrift) */
int  vg_ctx_font(struct vg_ctx* c, const char* css);        /* 1 = gueltig und uebernommen */
void vg_ctx_text_ausrichtung(struct vg_ctx* c, int align, int baseline);
void vg_ctx_text(struct vg_ctx* c, const char* utf8_latin1, vgf x, vgf y, vgf maxbreite /* <=0: keine */, int stroke);
vgf  vg_ctx_text_breite(struct vg_ctx* c, const char* text);

/* PNG (unkomprimiert) der Flaeche; Rueckgabe: kmalloc/malloc-Puffer, *n Bytes (mit vg_frei freigeben) */
uint8_t* vg_png(const struct vg_flaeche* f, uint32_t* n);
void vg_frei(void* p);

/* Hilfen fuer Seitenpuffer */
void* vg_gross_neu(uint64_t bytes, uint64_t* seiten);
void  vg_gross_frei(void* p, uint64_t seiten);

#endif
