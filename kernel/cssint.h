/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef CSSINT_H
#define CSSINT_H

#include <stdint.h>
#include "style.h"

/* Gemeinsame interne Dinge von cssval.c, cssprop.c und css.c */

struct vctx {
    int font_px;        /* Bezugsgroesse fuer em */
    int root_px;        /* rem */
    int vw, vh;         /* sichtbarer Bereich in Pixeln */
    int cqw, cqh;       /* Container-Groesse fuer cqw/cqh (0 = kein Container -> vw/vh) */
    const struct css_var* vars;
    int mono;           /* Schrift (fuer ch = Vorschub der Ziffer 0); 0 = eingebaute */
};

/* ─── Seitenzoom (Nov 2026) ───
 * Wie in Chromium: Zoom veraendert die Groesse eines CSS-Pixels in Geraetepixeln. Absolute Einheiten (px, pt, in, ...),
 * die Grundschrift, Rahmenwoerter und die natuerliche Groesse von Bildern/Videos/Canvas werden mit dem Faktor
 * multipliziert; vw/vh, %, em und rem bleiben richtig, weil sie sich auf bereits umgerechnete Werte beziehen.
 * Media Queries sehen dadurch die Breite in CSS-Pixeln (Geraetebreite / Zoom). Schrift wird in der neuen Groesse
 * gezeichnet (scharf), nicht hochskaliert. */
extern int g_css_zoom_pm;                          /* Promille, 1000 = 100 % */
#define CSS_Z(v) (g_css_zoom_pm == 1000 ? (v) : (int)(((long)(v) * g_css_zoom_pm + 500) / 1000))

/* ─── Textwerkzeuge ─── */
int  css_ci_gleich(const char* a, int alen, const char* b);       /* a (alen Zeichen) == b, ohne Gross/Klein */
int  css_ci_praefix(const char* a, int alen, const char* b);      /* a beginnt mit b */
const char* css_ws(const char* s, const char* e);                  /* Leerraum ueberspringen */
const char* css_token_ende(const char* s, const char* e);          /* Ende eines Wertes (bis Leerraum/Komma auf oberster Ebene) */

const char* css_dup(const char* s, int len);                         /* Kopie im Arbeitsspeicher des Durchlaufs (NUL-terminiert) */

/* ─── Werte ─── */
int css_farbe(const char* s, const char* e, uint32_t* out);            /* gelesene Zeichen (0 = keine Farbe) */
int css_zahl1000(const char* s, const char* e, int* out);              /* "1.5" -> 1500; gelesene Zeichen */
int css_laenge(const char* s, const char* e, const struct vctx* cx, struct len* out);  /* gelesene Zeichen (0 = keine) */
/* Registrierte Eigenschaften (@property / CSS.registerProperty): Vorgabewert, inherits, Syntaxpruefung */
void css_prop_leeren(void);
int  css_prop_registrieren(const char* name, int nl, const char* syn, int sl, int inh, const char* init, int il);
int  css_prop_nicht_erbend(int i, const char** name, int* nl, const char** init, int* il);
int  css_prop_nein_anzahl(void);
int  css_prop_pruefen(const char* name, int nl, const char* v, int vl);
int  css_syntax_passt(const char* syn, int sl, const char* v, int vl);
int css_var_expandieren(const char* in, int len, char* out, int cap, const struct css_var* vars);  /* -1 bei Fehler */

/* ─── Eigenschaften ─── */
#define CSS_PROPS(X) \
    X(COLOR, "color") X(BG_COLOR, "background-color") X(BACKGROUND, "background") X(BG_IMAGE, "background-image") \
    X(FONT_SIZE, "font-size") X(FONT_WEIGHT, "font-weight") X(FONT_STYLE, "font-style") X(FONT_FAMILY, "font-family") \
    X(FONT, "font") X(LINE_HEIGHT, "line-height") X(LETTER_SPACING, "letter-spacing") \
    X(TEXT_ALIGN, "text-align") X(TEXT_DECORATION, "text-decoration") X(TEXT_DECORATION_LINE, "text-decoration-line") \
    X(TEXT_TRANSFORM, "text-transform") X(TEXT_INDENT, "text-indent") X(WHITE_SPACE, "white-space") \
    X(WORD_BREAK, "word-break") X(OVERFLOW_WRAP, "overflow-wrap") X(WORD_WRAP, "word-wrap") X(TEXT_OVERFLOW, "text-overflow") \
    X(VERTICAL_ALIGN, "vertical-align") X(VISIBILITY, "visibility") \
    X(DISPLAY, "display") X(POSITION, "position") X(TOP, "top") X(RIGHT, "right") X(BOTTOM, "bottom") X(LEFT, "left") \
    X(INSET, "inset") X(INSET_BLOCK, "inset-block") X(INSET_INLINE, "inset-inline") X(FLOAT, "float") X(CLEAR, "clear") X(Z_INDEX, "z-index") \
    X(WIDTH, "width") X(HEIGHT, "height") X(MIN_WIDTH, "min-width") X(MAX_WIDTH, "max-width") \
    X(MIN_HEIGHT, "min-height") X(MAX_HEIGHT, "max-height") X(BOX_SIZING, "box-sizing") \
    X(INLINE_SIZE, "inline-size") X(BLOCK_SIZE, "block-size") X(MAX_INLINE_SIZE, "max-inline-size") X(MIN_INLINE_SIZE, "min-inline-size") \
    X(MARGIN, "margin") X(MARGIN_T, "margin-top") X(MARGIN_R, "margin-right") X(MARGIN_B, "margin-bottom") X(MARGIN_L, "margin-left") \
    X(MARGIN_BLOCK, "margin-block") X(MARGIN_INLINE, "margin-inline") X(MARGIN_BLOCK_START, "margin-block-start") \
    X(MARGIN_BLOCK_END, "margin-block-end") X(MARGIN_INLINE_START, "margin-inline-start") X(MARGIN_INLINE_END, "margin-inline-end") \
    X(PADDING, "padding") X(PADDING_T, "padding-top") X(PADDING_R, "padding-right") X(PADDING_B, "padding-bottom") X(PADDING_L, "padding-left") \
    X(PADDING_BLOCK, "padding-block") X(PADDING_INLINE, "padding-inline") X(PADDING_BLOCK_START, "padding-block-start") \
    X(PADDING_BLOCK_END, "padding-block-end") X(PADDING_INLINE_START, "padding-inline-start") X(PADDING_INLINE_END, "padding-inline-end") \
    X(BORDER, "border") X(BORDER_T, "border-top") X(BORDER_R, "border-right") X(BORDER_B, "border-bottom") X(BORDER_L, "border-left") \
    X(BORDER_WIDTH, "border-width") X(BORDER_STYLE, "border-style") X(BORDER_COLOR, "border-color") \
    X(BORDER_T_WIDTH, "border-top-width") X(BORDER_R_WIDTH, "border-right-width") X(BORDER_B_WIDTH, "border-bottom-width") X(BORDER_L_WIDTH, "border-left-width") \
    X(BORDER_T_STYLE, "border-top-style") X(BORDER_R_STYLE, "border-right-style") X(BORDER_B_STYLE, "border-bottom-style") X(BORDER_L_STYLE, "border-left-style") \
    X(BORDER_T_COLOR, "border-top-color") X(BORDER_R_COLOR, "border-right-color") X(BORDER_B_COLOR, "border-bottom-color") X(BORDER_L_COLOR, "border-left-color") \
    X(BORDER_RADIUS, "border-radius") X(BORDER_TL_RADIUS, "border-top-left-radius") X(BORDER_TR_RADIUS, "border-top-right-radius") \
    X(BORDER_BR_RADIUS, "border-bottom-right-radius") X(BORDER_BL_RADIUS, "border-bottom-left-radius") \
    X(BORDER_BLOCK_START, "border-block-start") X(BORDER_BLOCK_END, "border-block-end") X(BORDER_INLINE_START, "border-inline-start") X(BORDER_INLINE_END, "border-inline-end") \
    X(OVERFLOW, "overflow") X(OVERFLOW_X, "overflow-x") X(OVERFLOW_Y, "overflow-y") X(OPACITY, "opacity") \
    X(CONTAINER_TYPE, "container-type") X(CONTAINER_NAME, "container-name") X(CONTAINER, "container") X(SCROLL_BEHAVIOR, "scroll-behavior") \
    X(FLEX, "flex") X(FLEX_GROW, "flex-grow") X(FLEX_SHRINK, "flex-shrink") X(FLEX_BASIS, "flex-basis") \
    X(FLEX_DIRECTION, "flex-direction") X(FLEX_WRAP, "flex-wrap") X(FLEX_FLOW, "flex-flow") X(ORDER, "order") \
    X(JUSTIFY_CONTENT, "justify-content") X(ALIGN_ITEMS, "align-items") X(ALIGN_SELF, "align-self") X(ALIGN_CONTENT, "align-content") \
    X(PLACE_ITEMS, "place-items") X(PLACE_CONTENT, "place-content") X(PLACE_SELF, "place-self") \
    X(JUSTIFY_ITEMS, "justify-items") X(JUSTIFY_SELF, "justify-self") \
    X(GAP, "gap") X(ROW_GAP, "row-gap") X(COLUMN_GAP, "column-gap") X(GRID_GAP, "grid-gap") X(GRID_ROW_GAP, "grid-row-gap") X(GRID_COLUMN_GAP, "grid-column-gap") \
    X(GRID_TEMPLATE_COLUMNS, "grid-template-columns") X(GRID_TEMPLATE_ROWS, "grid-template-rows") X(GRID_TEMPLATE, "grid-template") \
    X(GRID_TEMPLATE_AREAS, "grid-template-areas") X(GRID_AREA, "grid-area") \
    X(GRID_COLUMN, "grid-column") X(GRID_ROW, "grid-row") X(GRID_COLUMN_START, "grid-column-start") X(GRID_COLUMN_END, "grid-column-end") \
    X(GRID_ROW_START, "grid-row-start") X(GRID_ROW_END, "grid-row-end") X(GRID_AUTO_FLOW, "grid-auto-flow") \
    X(GRID_AUTO_ROWS, "grid-auto-rows") X(GRID_AUTO_COLUMNS, "grid-auto-columns") \
    X(ASPECT_RATIO, "aspect-ratio") X(OBJECT_FIT, "object-fit") X(BG_SIZE, "background-size") X(BG_POSITION, "background-position") X(BG_REPEAT, "background-repeat") X(BOX_SHADOW, "box-shadow") X(CONTENT, "content") \
    X(LIST_STYLE, "list-style") X(LIST_STYLE_TYPE, "list-style-type") X(LIST_STYLE_POSITION, "list-style-position") \
    X(TRANSFORM, "transform") X(PERSPECTIVE, "perspective") X(PERSPECTIVE_ORIGIN, "perspective-origin") X(TRANSFORM_STYLE, "transform-style") X(BACKFACE_VISIBILITY, "backface-visibility") X(TRANSFORM_ORIGIN, "transform-origin") X(TRANSLATE, "translate") X(ROTATE, "rotate") X(SCALE, "scale") \
    X(CURSOR, "cursor") X(FILTER, "filter") X(BACKDROP_FILTER, "backdrop-filter") X(CLIP_PATH, "clip-path") X(MIX_BLEND_MODE, "mix-blend-mode") X(BG_BLEND_MODE, "background-blend-mode") \
    X(TRANSITION, "transition") X(TRANSITION_PROPERTY, "transition-property") X(TRANSITION_DURATION, "transition-duration") \
    X(TRANSITION_TIMING_FUNCTION, "transition-timing-function") X(TRANSITION_DELAY, "transition-delay") \
    X(ANIMATION, "animation") X(ANIMATION_NAME, "animation-name") X(ANIMATION_DURATION, "animation-duration") X(ANIMATION_TIMING_FUNCTION, "animation-timing-function") \
    X(ANIMATION_DELAY, "animation-delay") X(ANIMATION_ITERATION_COUNT, "animation-iteration-count") X(ANIMATION_DIRECTION, "animation-direction") \
    X(ANIMATION_FILL_MODE, "animation-fill-mode") X(ANIMATION_PLAY_STATE, "animation-play-state") \
    X(COLUMNS, "columns") X(COLUMN_COUNT, "column-count") X(COLUMN_WIDTH, "column-width") X(COLUMN_FILL, "column-fill") X(COLUMN_SPAN, "column-span") \
    X(COLUMN_RULE, "column-rule") X(COLUMN_RULE_WIDTH, "column-rule-width") X(COLUMN_RULE_STYLE, "column-rule-style") X(COLUMN_RULE_COLOR, "column-rule-color") \
    X(BREAK_INSIDE, "break-inside") X(PAGE_BREAK_INSIDE, "page-break-inside") X(BREAK_BEFORE, "break-before") X(BREAK_AFTER, "break-after") \
    X(PAGE_BREAK_BEFORE, "page-break-before") X(PAGE_BREAK_AFTER, "page-break-after") \
    X(BORDER_COLLAPSE, "border-collapse") X(BORDER_SPACING, "border-spacing") X(COLSPAN, "-colspan") X(ROWSPAN, "-rowspan") \
    X(OUTLINE, "outline") X(OUTLINE_WIDTH, "outline-width") X(OUTLINE_STYLE, "outline-style") X(OUTLINE_COLOR, "outline-color") X(OUTLINE_OFFSET, "outline-offset") \
    X(TEXT_SHADOW, "text-shadow") X(WORD_SPACING, "word-spacing") X(TEXT_DECORATION_COLOR, "text-decoration-color") X(TEXT_DECORATION_STYLE, "text-decoration-style") \
    X(TEXT_DECORATION_THICKNESS, "text-decoration-thickness") X(TEXT_UNDERLINE_OFFSET, "text-underline-offset") \
    X(BG_CLIP, "background-clip") X(BG_ORIGIN, "background-origin") X(BG_ATTACHMENT, "background-attachment") X(OBJECT_POSITION, "object-position") \
    X(TABLE_LAYOUT, "table-layout") X(CAPTION_SIDE, "caption-side") X(EMPTY_CELLS, "empty-cells") \
    X(POINTER_EVENTS, "pointer-events") X(USER_SELECT, "user-select") X(ISOLATION, "isolation") X(LINE_CLAMP, "line-clamp") X(BOX_ORIENT, "box-orient") \
    X(COUNTER_RESET, "counter-reset") X(COUNTER_INCREMENT, "counter-increment") X(COUNTER_SET, "counter-set") X(QUOTES, "quotes") \
    X(DIRECTION, "direction") X(UNICODE_BIDI, "unicode-bidi") X(TAB_SIZE, "tab-size") X(FONT_VARIANT, "font-variant") X(FONT_VARIANT_CAPS, "font-variant-caps") \
    X(ACCENT_COLOR, "accent-color") X(CARET_COLOR, "caret-color") X(LIST_STYLE_IMAGE, "list-style-image") X(WILL_CHANGE, "will-change") \
    X(TEXT_DECORATION_SKIP_INK, "text-decoration-skip-ink") X(TOUCH_ACTION, "touch-action") X(OVERSCROLL_BEHAVIOR, "overscroll-behavior") \
    X(TEXT_RENDERING, "text-rendering") X(FONT_SMOOTHING, "font-smoothing") X(TAP_HIGHLIGHT_COLOR, "tap-highlight-color") X(TEXT_SIZE_ADJUST, "text-size-adjust") \
    X(APPEARANCE, "appearance") X(RESIZE, "resize") X(CONTAIN, "contain") \
    X(WRITING_MODE, "writing-mode") X(TEXT_ORIENTATION, "text-orientation")

enum css_prop {
    P_NONE = 0,
#define X(id, name) P_##id,
    CSS_PROPS(X)
#undef X
    P_ANZAHL,
    P_SVG = 0x7FFE,           /* SVG-Darstellungseigenschaft (fill, stroke, ...): Wert wird fuer svg.c am Knoten vermerkt, nicht auf den Stil angewandt */
    P_CUSTOM = 0x7FFF         /* --name */
};

uint32_t css_namenhash(const char* s, int len);                         /* container-name / @container */
int  css_prop_id(const char* name, int len);                           /* P_NONE wenn unbekannt */
/* Wert (bereits ohne var()) auf den Stil anwenden. important wird vom Aufrufer behandelt. */
void css_prop_anwenden(struct style* st, int prop, const char* v, int vlen, const struct vctx* cx, const struct style* parent);
int  css_neu_anwenden(struct style* st, int prop, const char* v, int vlen, const struct vctx* cx);   /* cssneu.c: 1 = erledigt */
void css_neu_kopieren(struct style* st, int prop, const struct style* s);
int  css_mehr_anwenden(struct style* st, int prop, const char* v, int vlen, const struct vctx* cx, const struct style* parent);   /* cssmehr.c: 1 = erledigt */
int  css_mehr_kopieren(struct style* st, int prop, const struct style* s);   /* 1 = erledigt */
int  css_mehr_geerbt(int prop);
void css_mehr_grundwerte(struct style* st);
void css_mehr_erben(struct style* st, const struct style* p);
void css_mehr_ende(struct style* st, const struct style* parent, int deko_vom_eltern);   /* nach der Kaskade */
void css_stil_grundwerte(struct style* st);                              /* Anfangswerte */
void css_stil_erben(struct style* st, const struct style* parent);       /* vererbte Eigenschaften uebernehmen */

#endif

extern int g_cq_benutzt;   /* gesetzt, wenn beim Stilberechnen eine Container-Einheit aufgeloest wurde */
