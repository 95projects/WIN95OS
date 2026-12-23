/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef LAYOUTINT_H
#define LAYOUTINT_H

/* Gemeinsame interne Deklarationen der Layout-Module
 * (layout.c, layout_inline.c, layout_flex.c, layout_grid.c, layout_table.c).
 * Alle Koordinaten sind absolut (Dokumentkoordinaten); x/y/w/h eines Knotens ist seine Rahmenbox (border box). */

#include <stdint.h>
#include "html.h"
#include "css.h"
#include "text.h"

static inline int imax(int a, int b) { return a > b ? a : b; }
static inline int imin(int a, int b) { return a < b ? a : b; }
#define BIG 0x3FFFFFFF

/* ─── Subpixel-Layout (wie Chromiums LayoutUnit): intern rechnen alle Layout-Module in 1/64 Pixel ("Einheiten").
 * Eingaben aus Stil/Text werden an den Grenzen umgerechnet (LU-Helfer unten); am Ende von lauf_impl rastet ein Durchlauf
 * alle Ergebnisse auf ganze Pixel ein (Kanten runden, Breite = gerundete rechte Kante - gerundete linke Kante). */
#define LU 64
static inline int lu_px(int v) { return (v + 32) >> 6; }                       /* Einheiten -> Pixel (gerundet) */
static inline int lu_len_px(const struct len* l) { return l->px * LU + l->pad; } /* Pixelanteil einer Laenge, genau */
#define LBW(st, i) ((int)(st)->border_w[i] * LU)
#define LFPX(st) (((st)->font_px < 1 ? 1 : (st)->font_px) * LU)
int lay_tb(const char* s, int start, int len, const struct style* st);            /* Textbreite in Einheiten */
int lay_zh(const struct style* st);                                                /* Zeilenhoehe in Einheiten */
#define LTA(st) (TXT_A(st) * LU)
#define LTD(st) (TXT_D(st) * LU)

/* ─── Floats ─── */
struct fl { int x0, x1, y0, y1; uint8_t seite; };       /* Margin-Box */
struct bfc { struct fl* f; int n, cap; int unten; int min_y; };

/* Aufgeloeste Abstaende einer Box in Pixeln */
struct boxm {
    int mt, mr, mb, ml;
    int pt, pr, pb, pl;
    int bt, br, bb, bl;
    int auto_l, auto_r, auto_t, auto_b;
};

/* ─── Inline-Zeilen ─── */
enum { LI_TEXT = 1, LI_SPACE, LI_ATOM, LI_OPEN, LI_CLOSE };
#define LI_F_ECHT 1              /* OPEN: erstes Teilstueck (linker Rand), CLOSE: echtes Ende (rechter Rand) */
#define LI_F_BRK 2               /* hinter diesem Element darf umgebrochen werden */
#define LI_F_HANG 4              /* haengender Leerraum (pre-wrap): zaehlt nicht fuer den Umbruch */
struct litem {
    uint8_t kind, flags;
    int8_t va;                   /* VA_TOP/VA_BOTTOM oder -1 */
    struct dom_node* n;
    int start, len;              /* Text */
    int w;                       /* Vorschub */
    int a, d;                    /* Hoehe ueber/unter der Grundlinie (vor der Verschiebung) */
    int shift;                   /* Anhebung ueber die Grundlinie (positiv = hoeher) */
    int dx, dy;                  /* Versatz durch position:relative */
    int x;                       /* Ergebnis */
    struct text_fragment* frag;  /* Bidi: Fragment dieses Elements (nur Text) */
    int8_t lvl;                  /* Bidi: Einbettungsebene (gerade = LTR, ungerade = RTL) */
};

struct offen { struct dom_node* n; int shift, dx, dy; int8_t va; uint8_t emitted; };
#define OFFEN_MAX 32

struct bctx {
    struct bfc* bfc;
    struct dom_node* box;
    const struct style* st;
    int cx, cw;                  /* Inhaltsbox: x und Breite */
    int mc_voll;                 /* Mehrspaltensatz: volle Inhaltsbreite (fuer column-span:all), sonst 0 */
    int cbh;                     /* definite Hoehe (fuer Prozentangaben der Kinder), -1 = unbekannt */
    int y;                       /* aktuelle Y-Position unterhalb des bisherigen Inhalts */
    int mpos, mneg;              /* ausstehender (zusammengefasster) Seitenabstand */
    int skip_top;                /* oberer Abstand des ersten Blocks wurde schon vom Elternteil beruecksichtigt */
    int hat_inhalt;              /* schon etwas im Fluss platziert */
    int bl_erste, bl_letzte;     /* Grundlinien (absolut) der ersten/letzten Zeile, -1 = keine */
    int indent_offen;

    struct litem* it; int nit, capit;
    int pen;
    int zeile_y, links, rechts;
    int zeile_offen;
    int begonnen;                /* Zeile enthaelt Text oder ein unteilbares Element */
    int ws_skip;                 /* naechster Leerraum faellt weg */
    int brk_n, brk_skip, brk_pen;
    struct offen off[OFFEN_MAX]; int noff;
    int shift_cur, dx_cur, dy_cur; int8_t va_cur;
    struct dom_node** spaeter; int nspaeter, capspaeter;
    int erzwungen;
    int pen0;                    /* Einrueckung der Zeile */
    struct dom_node* cont[OFFEN_MAX]; int ncont;   /* Elemente, die am Ende der letzten Zeile noch offen waren */
};

/* ─── layout.c ─── */
extern int lay_vw, lay_vh;
extern int lay_tiefe;
int  lay_len(const struct len* l, int basis);
int  lay_definit(const struct len* l, int basis);
void lay_boxm(const struct style* st, int cbw, struct boxm* m);
int  lay_wert_zu_bb(const struct style* st, const struct boxm* m, int v, int horiz);
int  lay_bb_zu_inhalt(const struct style* st, const struct boxm* m, int v, int horiz);
void lay_verschieben(struct dom_node* n, int dx, int dy);
int  lay_svg_fremdobjekte(struct dom_node* sv, struct dom_node** out, int max);   /* <foreignObject>-Knoten eines Inline-<svg> */
int  lay_ist_ersatz(const struct dom_node* n);
int  lay_ist_bfc_wurzel(const struct dom_node* n);
struct dom_node* lay_kind_erstes(struct dom_node* p);
struct dom_node* lay_kind_naechstes(struct dom_node* c);
struct dom_node* lay_flat_erstes(struct dom_node* p);      /* Kinder im flachen Baum (Shadow DOM), ohne Pseudo-Elemente */
struct dom_node* lay_flat_naechstes(struct dom_node* c);
struct dom_node* lay_flat_eltern(struct dom_node* c);
void lay_komposition(struct dom_node* wurzel);
void lay_children(struct bctx* B, struct dom_node* parent);
void lay_flush_ausstehend(struct bctx* B);
int  lay_box_inhalt(struct dom_node* n, const struct boxm* m, int x, int y, int bw, int bh_forced, int cbh,
                    struct bfc* shared, int skip_top, int* bpos, int* bneg);
enum { K_NICHTS, K_TEXT, K_INLINE, K_ATOM, K_BLOCK, K_FLOAT, K_ABS, K_INHALT, K_BR };
int  lay_kind(struct dom_node* c);
void* lay_auf_stapel(void* (*fn)(void*), void* arg);
void lay_box_frei(struct dom_node* n, int cbw, int cbh, int avail_bb, int bw_forced, int bh_forced);   /* als Atom/Float/Flex-Element mit eigener Groesse */
void lay_intrinsic(struct dom_node* n, int* minbb, int* maxbb);
int  lay_fit_breite(struct dom_node* n, int avail_bb);
void lay_ersatz_groesse(struct dom_node* n, int cbw, int cbh, int* w, int* h);
int  lay_bfc_band(struct bfc* b, int y, int h, int cx, int cw, int* l, int* r);
int  lay_float_unten(struct bfc* b, int clear);
void lay_float_ein(struct bfc* b, int x0, int x1, int y0, int y1, int seite);
void lay_abs_vormerken(struct dom_node* n, int sx, int sy);
void lay_relativ(struct dom_node* n, int cbw, int cbh);
struct bctx* lay_bctx_neu(void);
void lay_bctx_frei(void);

/* Kinder eines Flex-/Gitter-Containers (Textstuecke werden in anonyme Elemente gefasst) */
struct kitem { struct dom_node* n; struct dom_node* text; struct dom_node* snext; int order; int idx; };
int  lay_kinder_sammeln(struct dom_node* c, int sx, int sy, int reg, struct kitem** out);
void lay_kitem_an(struct kitem* k);
void lay_kitem_ab(struct kitem* k);
void lay_kinder_frei(struct kitem* k, int n);
void lay_intr_inhalt(struct dom_node* n, int* mn, int* mx);   /* reiner Inhalt (Rahmenbox), ohne width/min/max */
int  lay_ausrichtung(const struct style* c, const struct style* it);   /* align-self aufgeloest */

/* ─── layout_spalten.c (Mehrspaltensatz) ─── */
int  spalten_param(const struct style* st, int cw, int* ncol, int* colw, int* gap);
int  spalten_verteilen(struct dom_node* n, int cx, int cy, int ncol, int colw, int gap, int hoch, int chf);

/* ─── layout_inline.c ─── */
void inl_text(struct bctx* B, struct dom_node* t);
void inl_element_oeffnen(struct bctx* B, struct dom_node* e);
void inl_element_schliessen(struct bctx* B, struct dom_node* e);
void inl_atom(struct bctx* B, struct dom_node* e);
void inl_br(struct bctx* B, struct dom_node* e);
void inl_flush(struct bctx* B);
void inl_float(struct bctx* B, struct dom_node* c);
void inl_statische_position(struct bctx* B, int* x, int* y);
void inl_init(struct bctx* B);
void inl_neu_beginnen(void);
int  inl_zeilen_hoehe(const struct style* st);
void inl_intrinsic(struct dom_node* n, int* mn, int* mx);      /* Inhalt eines Blocks (Breiten) */

/* ─── layout_flex.c / layout_grid.c / layout_table.c: Inhaltsbox, Rueckgabe = Inhaltshoehe; *bl = absolute Grundlinie oder -1 ─── */
int  flex_layout(struct dom_node* n, int cx, int cy, int cw, int ch_forced, int* bl);
extern int g_flex_minc, g_flex_maxc;
void flex_intrinsic(struct dom_node* n, int* minw, int* maxw);
int  grid_layout(struct dom_node* n, int cx, int cy, int cw, int ch_forced, int* bl);
void grid_intrinsic(struct dom_node* n, int* minw, int* maxw);
int  table_layout(struct dom_node* n, int cx, int cy, int cw, int ch_forced, int* bl);
void table_intrinsic(struct dom_node* n, int* minw, int* maxw);

#endif
