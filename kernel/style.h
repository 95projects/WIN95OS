/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef STYLE_H
#define STYLE_H

#include <stdint.h>

/* Nur eine Vorwaertsdeklaration noetig, kein #include "html.h" — so kann html.h umgekehrt style.h
 * einbinden (struct dom_node bekommt ein eingebettetes struct style). */
struct dom_node;

/*
 * Berechneter Stil eines Knotens (CSS-"computed value", soweit der Browser ihn braucht).
 *
 * Laengen sind in struct len gespeichert: Pixel + Prozent (Prozent erst im Layout aufloesbar, weil sie sich
 * auf die Breite/Hoehe des umgebenden Blocks beziehen). em/rem/vw/vh/pt... werden schon beim Berechnen in
 * Pixel umgerechnet. Farben sind 0xAARRGGBB (A = 255 deckend, 0 = durchsichtig); COL_CURRENT = "currentColor".
 */

enum style_display {
    STYLE_DISPLAY_BLOCK = 0,
    STYLE_DISPLAY_INLINE,
    STYLE_DISPLAY_NONE,
    STYLE_DISPLAY_INLINE_BLOCK,
    STYLE_DISPLAY_FLEX,
    STYLE_DISPLAY_INLINE_FLEX,
    STYLE_DISPLAY_GRID,
    STYLE_DISPLAY_INLINE_GRID,
    STYLE_DISPLAY_TABLE,
    STYLE_DISPLAY_INLINE_TABLE,
    STYLE_DISPLAY_TABLE_ROW,
    STYLE_DISPLAY_TABLE_CELL,
    STYLE_DISPLAY_TABLE_ROWGROUP,
    STYLE_DISPLAY_LIST_ITEM,
    STYLE_DISPLAY_CONTENTS
};

enum style_ausrichtung { STYLE_AUSRICHTUNG_LINKS = 0, STYLE_AUSRICHTUNG_MITTE, STYLE_AUSRICHTUNG_RECHTS, STYLE_AUSRICHTUNG_BLOCK };

enum { POS_STATIC = 0, POS_RELATIVE, POS_ABSOLUTE, POS_FIXED, POS_STICKY };
enum { FLT_NONE = 0, FLT_LEFT, FLT_RIGHT };
enum { CLR_NONE = 0, CLR_LEFT, CLR_RIGHT, CLR_BOTH };
enum { OVF_VISIBLE = 0, OVF_HIDDEN, OVF_SCROLL, OVF_AUTO };   /* scroll/auto: Bildlaufbereich (eigene Rollbalken) */
enum { WS_NORMAL = 0, WS_NOWRAP, WS_PRE, WS_PRE_WRAP, WS_PRE_LINE };
enum { TT_NONE = 0, TT_UPPER, TT_LOWER, TT_CAP };
enum { VA_BASELINE = 0, VA_MIDDLE, VA_TOP, VA_BOTTOM, VA_SUB, VA_SUPER, VA_TEXT_TOP, VA_TEXT_BOTTOM };
enum { DEC_UNDERLINE = 1, DEC_LINETHROUGH = 2, DEC_OVERLINE = 4 };
enum { BS_NONE = 0, BS_SOLID, BS_DASHED, BS_DOTTED, BS_DOUBLE, BS_GROOVE, BS_RIDGE, BS_INSET, BS_OUTSET };
enum { LST_DISC = 0, LST_CIRCLE, LST_SQUARE, LST_DECIMAL, LST_LOWER_ALPHA, LST_UPPER_ALPHA, LST_LOWER_ROMAN, LST_UPPER_ROMAN, LST_NONE, LST_DECIMAL_ZERO };
enum { FD_ROW = 0, FD_ROW_REV, FD_COL, FD_COL_REV };
enum { FW_NOWRAP = 0, FW_WRAP, FW_WRAP_REV };
/* justify-content / align-*: */
enum { AL_AUTO = 0, AL_START, AL_END, AL_CENTER, AL_STRETCH, AL_BASELINE, AL_BETWEEN, AL_AROUND, AL_EVENLY, AL_NORMAL,
       AL_SSTART, AL_SEND, AL_LEFT, AL_RIGHT };   /* AL_START/END = flex-start/-end; AL_SSTART/SEND = start/end (Schreibrichtung); LEFT/RIGHT = physisch */
/* auf START/END abbilden (Block-/Grid-Ausrichtung, waagerechte Schreibrichtung links nach rechts) */
static inline int al_einfach(int a) { return (a == AL_SSTART || a == AL_LEFT) ? AL_START : (a == AL_SEND || a == AL_RIGHT) ? AL_END : a; }
enum { OF_FILL = 0, OF_CONTAIN, OF_COVER, OF_NONE, OF_SCALE_DOWN };
enum { BX_CONTENT = 0, BX_BORDER };

/* Laenge: Pixel + Prozent (in Zehntelprozent) */
enum { LEN_AUTO = 0, LEN_PX, LEN_NONE, LEN_MINC, LEN_MAXC, LEN_FIT, LEN_MIN, LEN_MAX };
struct len {
    int32_t px;
    int16_t pct;     /* Zehntelprozent: 1000 = 100% */
    uint8_t k;       /* LEN_* ; LEN_MIN/LEN_MAX: Ergebnis = min/max(px, Basis*pct/1000) */
    int8_t pad;      /* Bruchteil zu px in 1/64 Pixel (genauer Wert = px*64 + pad), fuer das Subpixel-Layout */
    int8_t pfr;      /* Bruchteil zu pct in 1/64 Zehntelprozent */
};

#define COL_CURRENT 0x01000000u

/* Eintrag einer CSS-Variable (--name: wert) im Geltungsbereich eines Elements */
struct css_var {
    const char* name; int name_len;
    const char* val;  int val_len;
    const struct css_var* next;
};

struct style {
    uint8_t display, position, floating, clear;
    uint8_t visibility;           /* 1 = sichtbar */
    uint8_t overflow_x, overflow_y, box_sizing;
    uint8_t cq_typ;               /* container-type: 0 normal, 1 inline-size, 2 size */
    uint8_t scroll_smooth;        /* scroll-behavior:smooth */
    uint32_t cq_name[2];          /* container-name (Hashwerte, 0 = keiner) */
    uint8_t text_align, valign, white_space, text_transform;
    uint8_t decoration;           /* DEC_* (eigene + von Vorfahren uebernommen) */
    uint8_t list_type, list_inside;
    uint8_t flex_dir, flex_wrap, justify, align_items, align_self, align_content;
    uint8_t word_break, overflow_wrap, text_overflow, object_fit;
    uint8_t italic, mono, opacity;  /* opacity 0..255 */
    uint8_t justify_items, justify_self;
    uint8_t grid_flow_col, z_auto, collapse, lh_kind;
    uint8_t bg_norep;             /* 1 = kein Wiederholen waagerecht, 2 = senkrecht (background-repeat) */
    uint8_t bg_size_k;            /* 0 auto, 1 cover, 2 contain, 3 Masse in bg_w/bg_h */
    uint8_t border_style[4];      /* oben, rechts, unten, links */
    uint8_t border_w[4];          /* berechnete Rahmenbreite in Pixel (0 bei style none) */

    uint16_t weight;              /* 100..900 */
    int16_t  font_px;
    int16_t  lh_val;              /* lh_kind 1: Faktor*100, 2: Pixel */
    int8_t   lh_fr;               /* lh_kind 2: Bruchteil in 1/64 px */
    int16_t  letter_spacing;
    int16_t  radius[4];           /* oben-links, oben-rechts, unten-rechts, unten-links: >=0 Pixel, <0 -Prozent */
    int16_t  order, flex_grow, flex_shrink;   /* grow/shrink *100 */
    int16_t  z_index;
    int16_t  aspect_w, aspect_h;
    int16_t  col_span, row_span;  /* Tabellenzelle/Gitterelement */
    int16_t  tab_spacing;         /* border-spacing (Pixel) */

    uint32_t color, bg;
    uint32_t border_color[4];

    struct len margin[4];         /* oben, rechts, unten, links */
    struct len padding[4];
    struct len inset[4];          /* top, right, bottom, left */
    struct len width, height, min_w, max_w, min_h, max_h;
    struct len flex_basis, gap_r, gap_c, text_indent;
    struct len bg_w, bg_h;        /* background-size (LEN_AUTO = nach Seitenverhaeltnis) */
    struct len bg_x, bg_y;        /* background-position: px + Zehntelprozent (50% = Mitte) */

    const char* grid_cols;        /* Rohtext aus dem Stylesheet (gueltig bis zur naechsten Stilberechnung) */
    const char* grid_rows;
    const char* grid_col;         /* grid-column */
    const char* grid_row;
    const char* grid_auto_r;      /* grid-auto-rows / -columns */
    const char* grid_auto_c;
    const char* grid_areas;
    const char* grid_area;
    const char* bg_image;
    const char* box_shadow;
    const char* content;          /* fuer ::before/::after */
    const struct css_var* vars;
    /* Transformationen, Filter, Uebergaenge, Animationen, Spalten (cssneu.c) */
    const char* transform;        /* Rohtext (Funktionsliste), 0 = none */
    const char* transform_origin; /* Rohtext, 0 = 50% 50% (optional dritter Wert = z) */
    const char* perspective;      /* Rohtext (Laenge), 0 = none */
    const char* perspective_origin; /* Rohtext, 0 = 50% 50% */
    uint8_t preserve3d;           /* transform-style: preserve-3d */
    uint8_t backface_hidden;      /* backface-visibility: hidden */
    uint8_t cursor;               /* cursor: 0 auto, sonst enum cursor_form + 1, 15 = none (geerbt) */
    const char* cursor_url;       /* erstes url(...) aus cursor (Rohtext, geerbt), 0 = keins */
    int16_t cursor_hx, cursor_hy; /* Hotspot dazu (-1 = Bildmitte/oben links nach Angabe) */
    const char* tr_translate;     /* Einzel-Eigenschaften translate / rotate / scale */
    const char* tr_rotate;
    const char* tr_scale;
    const char* filter;
    const char* backdrop_filter;
    const char* clip_path;        /* Rohtext (Basisform), 0 = none */
    uint8_t blend;                /* mix-blend-mode (BL_* aus cssclip.h), 0 = normal */
    uint8_t bg_blend;             /* background-blend-mode (erster Wert; BL_*), 0 = normal */
    const struct stil_anim* anim_d;   /* transition-* und animation-* (Listen als Rohtext), 0 = keine */
    struct len col_width, col_gap;    /* column-width (LEN_AUTO = auto), column-gap (LEN_AUTO = normal = 1em) */
    uint32_t col_rule_color;
    uint8_t col_count;                /* 0 = auto */
    uint8_t col_fill_auto, col_rule_style, col_rule_w;
    uint8_t col_span_all, break_avoid;
    uint8_t break_before_col, break_after_col;   /* break-before/-after: column (erzwingt Spaltenwechsel im Mehrspaltensatz) */
    /* weitere Eigenschaften (cssmehr.c; Chromium-Abgleich) */
    uint32_t outline_color;       /* outline-color (COL_CURRENT = currentColor) */
    int16_t  outline_offset;
    uint8_t  outline_w, outline_style;   /* Breite in Pixel (0 wenn style none), BS_* */
    uint32_t deco_farbe;          /* Farbe der Textdekoration, aufgeloest (0 = Textfarbe) */
    uint8_t  deco_stil;           /* DS_* */
    uint8_t  deco_eigen;          /* 1 = Element setzt text-decoration-color/-style selbst */
    int16_t  deco_dicke;          /* text-decoration-thickness in Pixel, -1 = auto */
    int16_t  underline_off;       /* text-underline-offset in Pixel, -32768 = auto */
    int16_t  word_spacing;        /* Pixel (geerbt) */
    const char* text_shadow;      /* Rohtext (geerbt), 0 = none */
    uint8_t  bg_clip;             /* 0 border-box, 1 padding-box, 2 content-box, 3 text */
    uint8_t  bg_origin;           /* 0 padding-box, 1 border-box, 2 content-box */
    uint8_t  bg_fixed;            /* background-attachment: fixed */
    uint8_t  table_fixed;         /* table-layout: fixed */
    uint8_t  caption_unten;       /* caption-side: bottom (geerbt) */
    uint8_t  empty_hide;          /* empty-cells: hide (geerbt) */
    uint8_t  pointer_none;        /* pointer-events: none (geerbt) */
    uint8_t  select_none;         /* user-select: none (wirkt auf Nachfahren) */
    uint8_t  isolate;             /* isolation: isolate (Stapelkontext) */
    uint8_t  line_clamp;          /* -webkit-line-clamp / line-clamp: Zeilen (0 = none) */
    uint8_t  rtl;                 /* direction: rtl (geerbt) */
    uint8_t  tab_size;            /* tab-size in Leerzeichen (geerbt) */
    uint8_t  small_caps;          /* font-variant(-caps): small-caps (geerbt) */
    uint8_t  box_vertikal;        /* -webkit-box-orient: vertical */
    uint32_t accent, caret;       /* accent-color / caret-color (geerbt), 0 = auto */
    struct len obj_x, obj_y;      /* object-position (Zehntelprozent + px), Vorgabe 50% 50% */
    const char* counter_reset;    /* Rohtext, 0 = none */
    const char* counter_inc;
    const char* counter_set;
    const char* quotes;           /* Rohtext (geerbt), 0 = auto */
    uint8_t  tab_art;             /* display: 1 table-caption, 2 table-header-group, 3 table-footer-group (sonst 0) */
    uint8_t  outline_auto;        /* outline-style: auto (Fokusring; Farbe = accent-color, sonst dunkel) */
    uint8_t  outline_innen;       /* outline-offset: inset (nach innen, um die eigene Breite) */
    uint16_t ws_pct;              /* word-spacing in Promille der Schriftgroesse (zusaetzlich zu word_spacing) */
    uint8_t  justify_all;         /* text-align: justify-all (auch die letzte Zeile) */
    uint8_t  ta_logisch;          /* text-align: 1 start (Vorgabe), 2 end - Seite nach direction; 0 = left/right/center/justify */
    uint8_t  wm;                  /* writing-mode (geerbt): WM_* */
    uint32_t logisch;             /* aus logischen Angaben (inline-size, margin-block-start ...) stammende Felder: LG_* -- im senkrechten Fluss nicht umstellen */
    uint8_t  wm_innen;            /* Layout: Element liegt im gedrehten senkrechten Fluss (bzw. ist dessen Wurzel) */
};
enum { WM_H = 0, WM_VRL, WM_VLR, WM_SRL, WM_SLR };
#define LG_W 1u
#define LG_H 2u
#define LG_MINW 4u
#define LG_MAXW 8u
#define LG_M(i) (16u << (i))
#define LG_P(i) (256u << (i))
#define LG_I(i) (4096u << (i))
enum { DS_SOLID = 0, DS_DOUBLE, DS_DOTTED, DS_DASHED, DS_WAVY };

/* Listen aus transition-* und animation-* (kommagetrennter Rohtext, im Arbeitsspeicher des Stildurchlaufs) */
struct stil_anim {
    const char *tr_prop, *tr_dur, *tr_timing, *tr_delay;
    const char *an_name, *an_dur, *an_timing, *an_delay, *an_count, *an_dir, *an_fill, *an_state;
};

/* Hoehe einer Zeile in Pixeln fuer diesen Stil */
int style_zeilenhoehe(const struct style* s);

#endif /* STYLE_H */
