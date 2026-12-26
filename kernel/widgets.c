/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "widgets.h"
#include "cursor.h"
#include "sprache.h"
/* widgets.c wird auch fuer Userspace-Programme gebaut: dort gibt es tr() nicht (schwach -> NULL = keine Uebersetzung). */
#define tr(t) (tr_schwach ? tr_schwach(t) : (t))
extern const char* tr_schwach(const char*) __attribute__((weak));
#include "framebuffer.h"
#include "font.h"
#include "string.h"
#include "keyboard.h"

uint32_t wg_feld_farbe = WG_FELD;

/*
 * Dialogelemente im Win95-Stil.
 * Siehe widgets.h für die Begründung.
 */

/* Nur im Kernel vorhanden (font_utf8.c); Userspace-Programme linken widgets.c ohne UTF-8-Zeichner */
extern int font_text_fb(int x, int y, const char* s, uint32_t fg, int64_t bg, int schatten, int maxz) __attribute__((weak));
extern int font_utf8_zellen(const char* s, int n) __attribute__((weak));

/* Text zeichnen — durchsichtiger Hintergrund */
static void text_an(int32_t x, int32_t y, const char* t, uint32_t farbe) {
    if (!t) return;
    t = tr(t);
    if (font_text_fb) { font_text_fb(x, y, t, farbe, -1, 0, -1); return; }   /* Kernel: UTF-8 */
    for (int i = 0; t[i]; i++) {                                              /* Userspace: Latin-1-Bitmap */
        const uint8_t* glyph = font_get_glyph(t[i]);
        if (!glyph) continue;
        for (int zeile = 0; zeile < FONT_HEIGHT; zeile++) {
            uint8_t bits = glyph[zeile];
            for (int spalte = 0; spalte < FONT_WIDTH; spalte++)
                if (bits & (0x80 >> spalte)) fb_put_pixel(x + i * FONT_WIDTH + spalte, y + zeile, farbe);
        }
    }
}

static uint32_t textbreite(const char* t) {
    uint32_t n = 0;
    t = tr(t);
    if (font_utf8_zellen && t) return (uint32_t)font_utf8_zellen(t, -1) * FONT_WIDTH;
    while (t && t[n]) n++;
    return n * FONT_WIDTH;
}

uint32_t wg_text_breite(const char* t) { return textbreite(t); }

void wg_text(int32_t x, int32_t y, const char* text, int grau) {
    text_an(x, y, text, grau ? WG_TEXT_GRAU : WG_TEXT);
}

/* ═══════════════════════════════════════════
 * Knopf
 * ═══════════════════════════════════════════ */

/* Zustand vom Fenstersystem + Anmeldeliste der gezeichneten Knoepfe */
#define WG_KN_MAX 192
static struct { int32_t x, y, w, h; int fenster; } g_reg[WG_KN_MAX];
static int g_reg_n, g_reg_fenster = -1;
static int32_t g_mx = -1, g_my = -1, g_sx = -1, g_sy = -1;
static int g_links, g_start_ok, g_gedr_gezeichnet;

void wg_maus_zustand(int32_t mx, int32_t my, int links_unten, int32_t start_x, int32_t start_y, int start_gueltig) {
    g_mx = mx; g_my = my; g_links = links_unten; g_sx = start_x; g_sy = start_y; g_start_ok = start_gueltig;
}
/* Zeigerbereiche: je Fenster beim Neuzeichnen neu angemeldet */
#define WG_ZB_MAX 96
static struct { int32_t x, y, w, h; int fenster; int form; } g_zb[WG_ZB_MAX];
static int g_zb_n;
static int g_zb_neu, g_zb_im_bild;
/* Nur Benutzerraum: Ende eines Zeichenvorgangs (w95lib). Wurde im Bild nichts angemeldet, ist die Liste veraltet; sonst wird sie bei der naechsten Anmeldung neu begonnen. */
void wg_zeiger_rahmen_ende(void) {
    if (!g_zb_im_bild) g_zb_n = 0;
    g_zb_im_bild = 0; g_zb_neu = 1;
}
void wg_zeiger_bereich(int32_t x, int32_t y, int32_t w, int32_t h, int form) {
    if (w <= 0 || h <= 0) return;
    if (g_zb_neu) { g_zb_n = 0; g_zb_neu = 0; }
    g_zb_im_bild = 1;
    for (int i = 0; i < g_zb_n; i++)
        if (g_zb[i].fenster == g_reg_fenster && g_zb[i].x == x && g_zb[i].y == y && g_zb[i].w == w && g_zb[i].h == h) { g_zb[i].form = form; return; }
    if (g_zb_n >= WG_ZB_MAX) { for (int i = 1; i < g_zb_n; i++) g_zb[i - 1] = g_zb[i]; g_zb_n--; }
    g_zb[g_zb_n].x = x; g_zb[g_zb_n].y = y; g_zb[g_zb_n].w = w; g_zb[g_zb_n].h = h;
    g_zb[g_zb_n].fenster = g_reg_fenster; g_zb[g_zb_n].form = form; g_zb_n++;
}
int wg_zeiger_form(int32_t mx, int32_t my, int fenster_id) {
    for (int i = g_zb_n - 1; i >= 0; i--) {
        if (g_zb[i].fenster != fenster_id) continue;
        if (mx >= g_zb[i].x && mx < g_zb[i].x + g_zb[i].w && my >= g_zb[i].y && my < g_zb[i].y + g_zb[i].h) return g_zb[i].form;
    }
    return -1;
}
static void zb_fenster_leeren(int id) {
    int j = 0;
    for (int i = 0; i < g_zb_n; i++) if (g_zb[i].fenster != id) g_zb[j++] = g_zb[i];
    g_zb_n = j;
}
void wg_reg_leeren(void) { g_reg_n = 0; g_zb_n = 0; }
void wg_reg_fenster(int id) { g_reg_fenster = id; if (id >= 0) zb_fenster_leeren(id); }
void wg_reg_bereich_leeren(int32_t x, int32_t y, int32_t w, int32_t h) {
    int j = 0;
    for (int i = 0; i < g_reg_n; i++) {
        int schneidet = g_reg[i].x < x + w && g_reg[i].x + g_reg[i].w > x &&
                        g_reg[i].y < y + h && g_reg[i].y + g_reg[i].h > y;
        if (!schneidet) g_reg[j++] = g_reg[i];
    }
    g_reg_n = j;
}
int wg_reg_treffer(int32_t mx, int32_t my, int fenster_id, int32_t* x, int32_t* y, int32_t* w, int32_t* h) {
    for (int i = g_reg_n - 1; i >= 0; i--) {
        if (g_reg[i].fenster != fenster_id) continue;
        if (mx >= g_reg[i].x && mx < g_reg[i].x + g_reg[i].w && my >= g_reg[i].y && my < g_reg[i].y + g_reg[i].h) {
            *x = g_reg[i].x; *y = g_reg[i].y; *w = g_reg[i].w; *h = g_reg[i].h;
            return 1;
        }
    }
    return 0;
}
int wg_reg_gedrueckt_gezeichnet(void) { return g_gedr_gezeichnet; }
void wg_reg_gezeichnet_zuruecksetzen(void) { g_gedr_gezeichnet = 0; }

void wg_knopf(int32_t x, int32_t y, uint32_t w, uint32_t h,
              const char* text, int gedrueckt, int aktiv) {
    int darueber = 0;
    if (aktiv && g_mx >= 0) {
        int innen = g_mx >= x && g_mx < x + (int32_t)w && g_my >= y && g_my < y + (int32_t)h;
        if (innen) {
            if (g_links && g_start_ok && g_sx >= x && g_sx < x + (int32_t)w && g_sy >= y && g_sy < y + (int32_t)h) {
                gedrueckt = 1; g_gedr_gezeichnet = 1;   /* Stufe 3: gehalten, Zeiger noch darauf */
            } else if (!g_links) {
                darueber = 1;                            /* Stufe 2: ausgewaehlt, noch nicht bestaetigt */
            }
        }
    }
    int schon = 0;
    if (aktiv) for (int i = 0; i < g_reg_n; i++)
        if (g_reg[i].x == x && g_reg[i].y == y && g_reg[i].w == (int32_t)w && g_reg[i].h == (int32_t)h && g_reg[i].fenster == g_reg_fenster) { schon = 1; break; }
    if (aktiv && !schon && g_reg_n >= WG_KN_MAX) {      /* voll (in Programmen wird die Liste nicht je Bild geleert): aeltesten verwerfen */
        for (int i = 1; i < g_reg_n; i++) g_reg[i - 1] = g_reg[i];
        g_reg_n--;
    }
    if (aktiv && !schon && g_reg_n < WG_KN_MAX) {
        g_reg[g_reg_n].x = x; g_reg[g_reg_n].y = y; g_reg[g_reg_n].w = (int32_t)w; g_reg[g_reg_n].h = (int32_t)h;
        g_reg[g_reg_n].fenster = g_reg_fenster; g_reg_n++;
    }

    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);

    if (gedrueckt) {
        fb_draw_bevel_sunken(x, y, w, h);
    } else {
        fb_draw_bevel_raised(x, y, w, h);
    }

    /* Beschriftung mittig; beim Drücken um einen Pixel versetzt */
    uint32_t tw = textbreite(text);
    int32_t tx = x + ((int32_t)w - (int32_t)tw) / 2;
    int32_t ty = y + ((int32_t)h - FONT_HEIGHT) / 2;

    if (gedrueckt) { tx++; ty++; }

    text_an(tx, ty, text, aktiv ? WG_TEXT : WG_TEXT_GRAU);

    if (darueber && w > 8 && h > 8) {
        /* grauer Rahmen innerhalb der Kanten */
        int32_t rx = x + 3, ry = y + 3, rw = (int32_t)w - 6, rh = (int32_t)h - 6;
        fb_fill_rect(rx, ry, (uint32_t)rw, 1, WG_TEXT_GRAU);
        fb_fill_rect(rx, ry + rh - 1, (uint32_t)rw, 1, WG_TEXT_GRAU);
        fb_fill_rect(rx, ry, 1, (uint32_t)rh, WG_TEXT_GRAU);
        fb_fill_rect(rx + rw - 1, ry, 1, (uint32_t)rh, WG_TEXT_GRAU);
    }
}

int wg_knopf_getroffen(int32_t x, int32_t y, uint32_t w, uint32_t h,
                       int32_t mx, int32_t my) {
    return (mx >= x && mx < x + (int32_t)w &&
            my >= y && my < y + (int32_t)h);
}

/* ═══════════════════════════════════════════
 * Häkchenfeld
 * ═══════════════════════════════════════════ */

void wg_haekchen(int32_t x, int32_t y, const char* text,
                 int gesetzt, int aktiv) {
    /* Versenktes Kästchen */
    fb_fill_rect(x, y, WG_KAESTCHEN, WG_KAESTCHEN, wg_feld_farbe);
    fb_draw_bevel_sunken(x, y, WG_KAESTCHEN, WG_KAESTCHEN);

    if (gesetzt) {
        /* Häkchen aus zwei Strichen */
        uint32_t f = aktiv ? WG_TEXT : WG_TEXT_GRAU;
        for (int i = 0; i < 3; i++) {
            fb_put_pixel(x + 3 + i, y + 6 + i, f);
            fb_put_pixel(x + 3 + i, y + 7 + i, f);
        }
        for (int i = 0; i < 4; i++) {
            fb_put_pixel(x + 6 + i, y + 8 - i, f);
            fb_put_pixel(x + 6 + i, y + 9 - i, f);
        }
    }

    text_an(x + WG_KAESTCHEN + 6, y + 2, text,
            aktiv ? WG_TEXT : WG_TEXT_GRAU);
}

int wg_haekchen_getroffen(int32_t x, int32_t y, const char* text,
                          int32_t mx, int32_t my) {
    /* Kästchen UND Beschriftung sind anklickbar — wie im Original */
    uint32_t breite = WG_KAESTCHEN + 6 + textbreite(text);
    return (mx >= x && mx < x + (int32_t)breite &&
            my >= y && my < y + WG_KAESTCHEN + 2);
}

/* ═══════════════════════════════════════════
 * Auswahlpunkt
 * ═══════════════════════════════════════════ */

void wg_punkt(int32_t x, int32_t y, const char* text,
              int gesetzt, int aktiv) {
    /* Rundes Kästchen ist mit Bitmap-Grafik schwer — Win95 nutzt
     * hier ein kleines Quadrat mit abgeschrägten Ecken. Wir
     * zeichnen ein versenktes Feld mit Punkt. */
    fb_fill_rect(x + 1, y + 1, WG_KAESTCHEN - 2, WG_KAESTCHEN - 2, wg_feld_farbe);
    fb_draw_bevel_sunken(x, y, WG_KAESTCHEN, WG_KAESTCHEN);

    if (gesetzt) {
        uint32_t f = aktiv ? WG_TEXT : WG_TEXT_GRAU;
        fb_fill_rect(x + 4, y + 4, 5, 5, f);
    }

    text_an(x + WG_KAESTCHEN + 6, y + 2, text,
            aktiv ? WG_TEXT : WG_TEXT_GRAU);
}

int wg_punkt_getroffen(int32_t x, int32_t y, const char* text,
                       int32_t mx, int32_t my) {
    uint32_t breite = WG_KAESTCHEN + 6 + textbreite(text);
    return (mx >= x && mx < x + (int32_t)breite &&
            my >= y && my < y + WG_KAESTCHEN + 2);
}

/* ═══════════════════════════════════════════
 * Textfeld
 * ═══════════════════════════════════════════ */

__attribute__((weak)) int wg_hook_mods(void) { return 0; }
__attribute__((weak)) uint64_t wg_hook_ticks(void) { return 0; }
__attribute__((weak)) void wg_hook_zw_setzen(const char* t) { (void)t; }
__attribute__((weak)) const char* wg_hook_zw_lesen(void) { return 0; }

void wg_textfeld_init(struct wg_textfeld* f, const char* vorgabe) {
    if (!f) return;

    f->laenge = 0;
    f->cursor = 0;
    f->aktiv = 0;
    f->maskiert = 0;   /* Aufrufer setzt das gezielt auf 1, wenn noetig */

    if (vorgabe) {
        while (vorgabe[f->laenge] && f->laenge < sizeof(f->text) - 1) {
            f->text[f->laenge] = vorgabe[f->laenge];
            f->laenge++;
        }
        f->cursor = f->laenge;
    }
    f->text[f->laenge] = 0;
    f->anker = f->cursor; f->sel_cursor = f->cursor; f->sel_laenge = f->laenge;
}

void wg_textfeld_markieren(struct wg_textfeld* f, uint32_t anker, uint32_t cursor) {
    if (!f) return;
    if (anker > f->laenge) anker = f->laenge;
    if (cursor > f->laenge) cursor = f->laenge;
    f->anker = anker; f->cursor = cursor; f->sel_cursor = cursor; f->sel_laenge = f->laenge;
}
int wg_textfeld_markierung(const struct wg_textfeld* f, uint32_t* von, uint32_t* bis) {
    if (!f || f->anker == f->cursor || f->sel_cursor != f->cursor || f->sel_laenge != f->laenge || f->anker > f->laenge || f->cursor > f->laenge) return 0;
    uint32_t a = f->anker < f->cursor ? f->anker : f->cursor, e = f->anker < f->cursor ? f->cursor : f->anker;
    if (von) *von = a;
    if (bis) *bis = e;
    return 1;
}
void wg_textfeld_alles(struct wg_textfeld* f) { if (f) wg_textfeld_markieren(f, 0, f->laenge); }

#define WG_MF_MAX 24
static struct { int32_t x, y, w, h; int fenster; void (*cb)(int, int, int32_t, int32_t); int ctx; } g_mf[WG_MF_MAX];
static int g_mf_n, g_mf_zug = -1;
/* Anmeldung der gezeichneten Textfelder fuer die Maus */
#define WG_TF_MAX 48
static struct { struct wg_textfeld* f; int fenster; int32_t x, y; uint32_t w; } g_tf[WG_TF_MAX];
static int g_tf_n;
static struct wg_textfeld* g_tf_zug; static int g_tf_zug_i;
static struct wg_textfeld* g_tf_letzt; static uint64_t g_tf_t_letzt; static int g_tf_klicks;

static uint32_t tf_start(const struct wg_textfeld* f, uint32_t w) {
    uint32_t platz = (w - 8) / FONT_WIDTH;
    return f->cursor > platz ? f->cursor - platz : 0;
}
static void tf_anmelden(struct wg_textfeld* f, int32_t x, int32_t y, uint32_t w) {
    for (int i = 0; i < g_tf_n; i++) if (g_tf[i].f == f && g_tf[i].fenster == g_reg_fenster) { g_tf[i].x = x; g_tf[i].y = y; g_tf[i].w = w; return; }
    if (g_tf_n >= WG_TF_MAX) { for (int i = 1; i < g_tf_n; i++) g_tf[i - 1] = g_tf[i]; g_tf_n--; }
    g_tf[g_tf_n].f = f; g_tf[g_tf_n].fenster = g_reg_fenster; g_tf[g_tf_n].x = x; g_tf[g_tf_n].y = y; g_tf[g_tf_n].w = w; g_tf_n++;
}
/* Hat das Fenster ein gezeichnetes Textfeld, das gerade die Eingabe hat? (wm: dann bekommt es auch Pfeile, Pos1/Ende, Entf) */
int wg_textfeld_aktiv_in(int fenster) {
    for (int i = 0; i < g_tf_n; i++) if (g_tf[i].fenster == fenster && g_tf[i].f->aktiv) return 1;
    return 0;
}
void wg_textfeld_fenster_vergessen(int fenster) {
    { int n = 0; for (int i = 0; i < g_mf_n; i++) { if (g_mf[i].fenster == fenster) continue; g_mf[n++] = g_mf[i]; } g_mf_n = n; g_mf_zug = -1; }
    int n = 0;
    for (int i = 0; i < g_tf_n; i++) { if (g_tf[i].fenster == fenster) { if (g_tf[i].f == g_tf_zug) g_tf_zug = 0; if (g_tf[i].f == g_tf_letzt) g_tf_letzt = 0; continue; } g_tf[n++] = g_tf[i]; }
    g_tf_n = n;
}
static uint32_t tf_index(const struct wg_textfeld* f, int32_t x, uint32_t w, int32_t mx) {
    int32_t rel = mx - (x + 4) + FONT_WIDTH / 2;
    if (rel < 0) rel = 0;
    uint32_t i = tf_start(f, w) + (uint32_t)rel / FONT_WIDTH;
    return i > f->laenge ? f->laenge : i;
}
static int tf_wortzeichen(char c) { return c != ' ' && c != '\t'; }

void wg_maus_flaeche(int32_t x, int32_t y, int32_t w, int32_t h, void (*cb)(int, int, int32_t, int32_t), int ctx) {
    for (int i = 0; i < g_mf_n; i++) if (g_mf[i].fenster == g_reg_fenster && g_mf[i].ctx == ctx && g_mf[i].cb == cb) { g_mf[i].x = x; g_mf[i].y = y; g_mf[i].w = w; g_mf[i].h = h; return; }
    if (g_mf_n >= WG_MF_MAX) { for (int i = 1; i < g_mf_n; i++) g_mf[i - 1] = g_mf[i]; g_mf_n--; g_mf_zug = -1; }
    g_mf[g_mf_n].x = x; g_mf[g_mf_n].y = y; g_mf[g_mf_n].w = w; g_mf[g_mf_n].h = h; g_mf[g_mf_n].fenster = g_reg_fenster; g_mf[g_mf_n].cb = cb; g_mf[g_mf_n].ctx = ctx; g_mf_n++;
}
int wg_textfeld_maus(int fenster, int32_t mx, int32_t my, int art) {
    if (art == 0) g_mf_zug = -1;
    if (art != 0 && g_mf_zug >= 0 && !g_tf_zug) {
        if (g_mf_zug < g_mf_n) g_mf[g_mf_zug].cb(g_mf[g_mf_zug].ctx, art, mx, my);
        if (art == 2) g_mf_zug = -1;
        return 1;
    }
    if (art == 0) {
        for (int i = g_tf_n - 1; i >= 0; i--) {
            if (g_tf[i].fenster != fenster) continue;
            if (mx < g_tf[i].x || mx >= g_tf[i].x + (int32_t)g_tf[i].w || my < g_tf[i].y || my >= g_tf[i].y + WG_FELD_H) continue;
            struct wg_textfeld* f = g_tf[i].f;
            uint32_t idx = tf_index(f, g_tf[i].x, g_tf[i].w, mx);
            uint64_t t = wg_hook_ticks();
            int doppelt = (f == g_tf_letzt && t && t - g_tf_t_letzt < 40);
            if (doppelt) g_tf_klicks++; else g_tf_klicks = 1;
            g_tf_letzt = f; g_tf_t_letzt = t;
            if (doppelt && g_tf_klicks >= 3) { wg_textfeld_markieren(f, 0, f->laenge); g_tf_zug = 0; }
            else if (doppelt && !f->maskiert) {      /* Wort markieren */
                uint32_t a = idx, e = idx;
                while (a > 0 && tf_wortzeichen(f->text[a - 1])) a--;
                while (e < f->laenge && tf_wortzeichen(f->text[e])) e++;
                wg_textfeld_markieren(f, a, e); g_tf_zug = 0;
            } else if (wg_hook_mods() & 2) { uint32_t an = wg_textfeld_markierung(f, 0, 0) ? f->anker : f->cursor; wg_textfeld_markieren(f, an, idx); g_tf_zug = f; g_tf_zug_i = i; }
            else { wg_textfeld_markieren(f, idx, idx); g_tf_zug = f; g_tf_zug_i = i; }
            return 1;
        }
        for (int i = g_mf_n - 1; i >= 0; i--) {
            if (g_mf[i].fenster != fenster) continue;
            if (mx < g_mf[i].x || mx >= g_mf[i].x + g_mf[i].w || my < g_mf[i].y || my >= g_mf[i].y + g_mf[i].h) continue;
            g_mf_zug = i; g_mf[i].cb(g_mf[i].ctx, 0, mx, my);
            return 1;
        }
        return 0;
    }
    if (!g_tf_zug) return 0;
    if (art == 2) { g_tf_zug = 0; return 1; }
    if (g_tf_zug_i >= g_tf_n || g_tf[g_tf_zug_i].f != g_tf_zug) { g_tf_zug = 0; return 0; }
    uint32_t idx = tf_index(g_tf_zug, g_tf[g_tf_zug_i].x, g_tf[g_tf_zug_i].w, mx);
    if (idx != g_tf_zug->cursor) wg_textfeld_markieren(g_tf_zug, g_tf_zug->anker > g_tf_zug->laenge ? g_tf_zug->cursor : g_tf_zug->anker, idx);
    (void)my;
    return 1;
}

void wg_textfeld_zeichnen(struct wg_textfeld* f, int32_t x, int32_t y,
                          uint32_t w) {
    if (!f) return;
    wg_zeiger_bereich(x, y, (int32_t)w, WG_FELD_H, CURSOR_TEXT);
    tf_anmelden(f, x, y, w);

    fb_fill_rect(x, y, w, WG_FELD_H, wg_feld_farbe);
    fb_draw_bevel_sunken(x, y, w, WG_FELD_H);

    /* Wie viele Zeichen passen hinein? */
    uint32_t platz = (w - 8) / FONT_WIDTH;

    /* Bei zu langem Text den Ausschnitt um die Schreibmarke zeigen */
    uint32_t start = 0;
    if (f->cursor > platz) start = f->cursor - platz;

    uint32_t sa = 0, se = 0; int sel = wg_textfeld_markierung(f, &sa, &se);
    for (uint32_t i = start; i < f->laenge && (i - start) < platz; i++) {
        int in = sel && i >= sa && i < se;
        if (in) fb_fill_rect(x + 4 + (int32_t)(i - start) * FONT_WIDTH, y + 3, FONT_WIDTH, FONT_HEIGHT + 2, WG_AUSWAHL);
        char c[2] = { f->maskiert ? '*' : f->text[i], 0 };
        text_an(x + 4 + (i - start) * FONT_WIDTH, y + 4, c, in ? WG_AUSWAHL_TEXT : WG_TEXT);
    }

    /* Schreibmarke */
    if (f->aktiv && !sel) {
        int32_t cx = x + 4 + (int32_t)(f->cursor - start) * FONT_WIDTH;
        fb_draw_vline(cx, y + 3, FONT_HEIGHT + 2, WG_TEXT);
    }
}

int wg_textfeld_getroffen(int32_t x, int32_t y, uint32_t w,
                          int32_t mx, int32_t my) {
    return (mx >= x && mx < x + (int32_t)w &&
            my >= y && my < y + WG_FELD_H);
}

static int tf_auswahl_loeschen(struct wg_textfeld* f) {
    uint32_t a, e;
    if (!wg_textfeld_markierung(f, &a, &e)) return 0;
    for (uint32_t i = a; i + (e - a) <= f->laenge; i++) f->text[i] = f->text[i + (e - a)];
    f->laenge -= e - a; f->text[f->laenge] = 0;
    wg_textfeld_markieren(f, a, a);
    return 1;
}
static int tf_einfuegen(struct wg_textfeld* f, char c) {
    if (f->laenge >= sizeof(f->text) - 1) return 0;
    for (uint32_t i = f->laenge; i > f->cursor; i--) f->text[i] = f->text[i - 1];
    f->text[f->cursor] = c; f->laenge++; f->text[f->laenge] = 0;
    wg_textfeld_markieren(f, f->cursor + 1, f->cursor + 1);
    return 1;
}
static void tf_kopieren(const struct wg_textfeld* f) {
    uint32_t a, e;
    if (f->maskiert || !wg_textfeld_markierung(f, &a, &e)) return;
    char puf[sizeof f->text]; uint32_t n = 0;
    for (uint32_t i = a; i < e && n < sizeof puf - 1; i++) puf[n++] = f->text[i];
    puf[n] = 0; wg_hook_zw_setzen(puf);
}

int wg_textfeld_taste(struct wg_textfeld* f, char c) {
    if (!f || !f->aktiv) return 0;

    if (c == '\n' || c == '\r') return 2;      /* Eingabetaste */

    int mods = wg_hook_mods(), strg = mods & 1, umsch = mods & 2;
    unsigned char u = (unsigned char)c;

    if (strg && ((u | 32) >= 'a' && (u | 32) <= 'z')) {
        switch (u | 32) {
            case 'a': wg_textfeld_alles(f); return 1;
            case 'c': tf_kopieren(f); return 1;
            case 'x': { uint32_t a, e; if (f->maskiert || !wg_textfeld_markierung(f, &a, &e)) return 0; tf_kopieren(f); tf_auswahl_loeschen(f); return 1; }
            case 'v': {
                const char* t = wg_hook_zw_lesen(); if (!t) return 0;
                int geaendert = tf_auswahl_loeschen(f);
                for (; *t && *t != '\n' && *t != '\r'; t++) { unsigned char k = (unsigned char)*t; if (k < 32 || k == 127) continue; if (!tf_einfuegen(f, (char)k)) break; geaendert = 1; }
                return geaendert;
            }
            default: return 0;
        }
    }

    if (u == KEY_CODE_LINKS || u == KEY_CODE_RECHTS || u == KEY_CODE_POS1 || u == KEY_CODE_ENDE) {
        uint32_t a, e, neu = f->cursor;
        int hat = wg_textfeld_markierung(f, &a, &e);
        if (!umsch && hat && (u == KEY_CODE_LINKS || u == KEY_CODE_RECHTS)) { neu = (u == KEY_CODE_LINKS) ? a : e; wg_textfeld_markieren(f, neu, neu); return 1; }   /* Markierung aufloesen: Marke springt ans Ende */
        if (u == KEY_CODE_POS1) neu = 0;
        else if (u == KEY_CODE_ENDE) neu = f->laenge;
        else if (u == KEY_CODE_LINKS) {
            if (neu > 0) { neu--; if (strg) { while (neu > 0 && !tf_wortzeichen(f->text[neu])) neu--; while (neu > 0 && tf_wortzeichen(f->text[neu - 1])) neu--; } }
        } else {
            if (neu < f->laenge) { neu++; if (strg) { while (neu < f->laenge && tf_wortzeichen(f->text[neu - 1])) neu++; while (neu < f->laenge && !tf_wortzeichen(f->text[neu])) neu++; } }
        }
        uint32_t anker = umsch ? (hat ? f->anker : f->cursor) : neu;
        if (neu == f->cursor && anker == f->anker) return 0;
        wg_textfeld_markieren(f, anker, neu);
        return 1;
    }

    if (u == KEY_CODE_ENTF) {
        if (tf_auswahl_loeschen(f)) return 1;
        if (f->cursor >= f->laenge) return 0;
        for (uint32_t i = f->cursor; i < f->laenge; i++) f->text[i] = f->text[i + 1];
        f->laenge--; wg_textfeld_markieren(f, f->cursor, f->cursor);
        return 1;
    }

    if (c == '\b') {                            /* Rücktaste */
        if (tf_auswahl_loeschen(f)) return 1;
        if (f->cursor == 0) return 0;

        for (uint32_t i = f->cursor - 1; i < f->laenge - 1; i++) {
            f->text[i] = f->text[i + 1];
        }
        f->laenge--;
        f->cursor--;
        f->text[f->laenge] = 0;
        wg_textfeld_markieren(f, f->cursor, f->cursor);
        return 1;
    }

    if (u < 32 || u == 127 || (u >= 128 && u < 160 && u != 128)) return 0;   /* nicht druckbar (128 = Euro, 160-255 = Latin-1) */
    int ersetzt = tf_auswahl_loeschen(f);
    if (f->laenge >= sizeof(f->text) - 1) return ersetzt;
    tf_einfuegen(f, c);
    return 1;
}

/* ═══════════════════════════════════════════
 * Liste
 * ═══════════════════════════════════════════ */

/* ── Mausrad-Registry fuer Listen ── */
#define WG_REG_MAX 24
int wg_zeichen_fenster = -1;
static struct { struct wg_liste* l; int win; int32_t x, y; uint32_t w, h; } wg_reg[WG_REG_MAX];

void wg_liste_fenster_vergessen(int win) {
    for (int i = 0; i < WG_REG_MAX; i++) if (wg_reg[i].l && wg_reg[i].win == win) wg_reg[i].l = 0;
}

int wg_liste_rad(int win, int32_t mx, int32_t my, int rasten) {
    for (int i = WG_REG_MAX - 1; i >= 0; i--) {
        if (!wg_reg[i].l || wg_reg[i].win != win) continue;
        if (mx < wg_reg[i].x || my < wg_reg[i].y) continue;
        if (mx >= wg_reg[i].x + (int32_t)wg_reg[i].w || my >= wg_reg[i].y + (int32_t)wg_reg[i].h) continue;
        struct wg_liste* l = wg_reg[i].l;
        if (l->anzahl <= l->sichtbar) return 0;   /* passt komplett: nichts zu scrollen, Fenster darf es bekommen */
        wg_liste_rollen(l, rasten * 3);
        return 1;
    }
    return 0;
}

void wg_liste_init(struct wg_liste* l, const char** eintraege, int anzahl) {
    if (!l) return;
    l->eintraege = eintraege;
    l->anzahl = anzahl;
    l->ausgewaehlt = -1;
    l->erster = 0;
    l->sichtbar = 0;
    l->sel_gesehen = -2;
}


void wg_liste_zeichnen(struct wg_liste* l, int32_t x, int32_t y,
                       uint32_t w, uint32_t h) {
    if (!l) return;

    fb_fill_rect(x, y, w, h, wg_feld_farbe);
    fb_draw_bevel_sunken(x, y, w, h);

    l->sichtbar = (h - 4) / WG_ZEILE_H;

    /* Mausrad-Registrierung (siehe wg_liste_rad) */
    {
        int frei = -1;
        for (int i = 0; i < WG_REG_MAX; i++) {
            if (wg_reg[i].l == l && wg_reg[i].win == wg_zeichen_fenster) { frei = i; break; }
            if (frei < 0 && !wg_reg[i].l) frei = i;
        }
        if (frei >= 0) { wg_reg[frei].l = l; wg_reg[frei].win = wg_zeichen_fenster;
                         wg_reg[frei].x = x; wg_reg[frei].y = y; wg_reg[frei].w = w; wg_reg[frei].h = h; }
    }

    /* Ausgewählten Eintrag sichtbar halten — nur wenn sich die Auswahl
     * seit dem letzten Zeichnen geaendert hat, sonst wuerde Scrollen
     * (Mausrad) sofort wieder zur Auswahl zurueckspringen. */
    if (l->ausgewaehlt >= 0 && l->ausgewaehlt != l->sel_gesehen) {
        l->sel_gesehen = l->ausgewaehlt;
        if (l->ausgewaehlt < l->erster) {
            l->erster = l->ausgewaehlt;
        } else if (l->ausgewaehlt >= l->erster + l->sichtbar) {
            l->erster = l->ausgewaehlt - l->sichtbar + 1;
        }
    }

    for (int i = 0; i < l->sichtbar; i++) {
        int idx = l->erster + i;
        if (idx >= l->anzahl) break;

        int32_t zy = y + 2 + i * WG_ZEILE_H;

        if (idx == l->ausgewaehlt) {
            fb_fill_rect(x + 2, zy, w - 4, WG_ZEILE_H, WG_AUSWAHL);
            text_an(x + 5, zy + 2, l->eintraege[idx], WG_AUSWAHL_TEXT);
        } else {
            text_an(x + 5, zy + 2, l->eintraege[idx], WG_TEXT);
        }
    }

    /* Andeutung einer Bildlaufleiste, wenn nicht alles passt */
    if (l->anzahl > l->sichtbar) {
        int32_t bx = x + (int32_t)w - 14;
        fb_fill_rect(bx, y + 2, 12, h - 4, WG_HINTERGRUND);
        fb_draw_bevel_sunken(bx, y + 2, 12, h - 4);

        /* Schieber */
        uint32_t hoehe = ((h - 8) * l->sichtbar) / l->anzahl;
        if (hoehe < 10) hoehe = 10;
        uint32_t pos = ((h - 8 - hoehe) * l->erster)
                       / (l->anzahl - l->sichtbar);

        fb_fill_rect(bx + 2, y + 4 + pos, 8, hoehe, WG_HINTERGRUND);
        fb_draw_bevel_raised(bx + 2, y + 4 + pos, 8, hoehe);
    }
}

int wg_liste_klick(struct wg_liste* l, int32_t x, int32_t y,
                   uint32_t w, uint32_t h, int32_t mx, int32_t my) {
    if (!l) return -1;

    if (mx < x || mx >= x + (int32_t)w) return -1;
    if (my < y || my >= y + (int32_t)h) return -1;

    int zeile = (my - y - 2) / WG_ZEILE_H;
    int idx = l->erster + zeile;

    if (idx < 0 || idx >= l->anzahl) return -1;

    l->ausgewaehlt = idx;
    return idx;
}

void wg_liste_rollen(struct wg_liste* l, int n) {
    if (!l) return;

    l->erster += n;

    int max = l->anzahl - l->sichtbar;
    if (max < 0) max = 0;

    if (l->erster < 0)   l->erster = 0;
    if (l->erster > max) l->erster = max;
}

/* ═══════════════════════════════════════════
 * Gruppenrahmen
 * ═══════════════════════════════════════════ */

void wg_gruppe(int32_t x, int32_t y, uint32_t w, uint32_t h,
               const char* titel) {
    /* Win95 zeichnet hier eine versenkte Linie, oben unterbrochen
     * für die Beschriftung. */
    int32_t oben = y + FONT_HEIGHT / 2;

    uint32_t lueckenbreite = titel ? textbreite(titel) + 8 : 0;

    /* Oberkante links und rechts der Beschriftung */
    fb_draw_hline(x, oben, 8, 0x00808080);
    fb_draw_hline(x, oben + 1, 8, 0x00FFFFFF);

    if (w > 8 + lueckenbreite) {
        fb_draw_hline(x + 8 + lueckenbreite, oben,
                      w - 8 - lueckenbreite, 0x00808080);
        fb_draw_hline(x + 8 + lueckenbreite, oben + 1,
                      w - 8 - lueckenbreite, 0x00FFFFFF);
    }

    /* Seiten und Unterkante */
    fb_draw_vline(x, oben, h - (oben - y), 0x00808080);
    fb_draw_vline(x + 1, oben, h - (oben - y), 0x00FFFFFF);

    fb_draw_vline(x + w - 2, oben, h - (oben - y), 0x00808080);
    fb_draw_vline(x + w - 1, oben, h - (oben - y), 0x00FFFFFF);

    fb_draw_hline(x, y + h - 2, w, 0x00808080);
    fb_draw_hline(x, y + h - 1, w, 0x00FFFFFF);

    if (titel) {
        text_an(x + 12, y, titel, WG_TEXT);
    }
}

/* ═══════════════════════════════════════════
 * Vertikale Bildlaufleiste
 * ═══════════════════════════════════════════ */

#define RB_PFEIL 16

static void rb_schieber(uint32_t h, int gesamt, int sichtbar, int pos, int* sy, int* sh) {
    int spur = (int)h - 2 * RB_PFEIL;
    if (spur < 1) spur = 1;
    int hh = gesamt > 0 ? (int)((int64_t)spur * sichtbar / gesamt) : spur;
    if (hh < 12) hh = 12;
    if (hh > spur) hh = spur;
    int max = gesamt - sichtbar;
    int yy = (max > 0) ? (int)((int64_t)(spur - hh) * pos / max) : 0;
    *sy = RB_PFEIL + yy;
    *sh = hh;
}

void wg_rollbalken_zeichnen(int32_t x, int32_t y, uint32_t h, int gesamt, int sichtbar, int pos) {
    if (h < 2 * RB_PFEIL + 8) return;
    int kann = gesamt > sichtbar;
    fb_fill_rect(x, y, WG_ROLLBALKEN_B, h, 0x00D8D8D8);
    wg_knopf(x, y, WG_ROLLBALKEN_B, RB_PFEIL, "^", 0, kann);
    wg_knopf(x, y + h - RB_PFEIL, WG_ROLLBALKEN_B, RB_PFEIL, "v", 0, kann);
    if (kann) {
        int sy, sh;
        rb_schieber(h, gesamt, sichtbar, pos, &sy, &sh);
        fb_fill_rect(x, y + sy, WG_ROLLBALKEN_B, sh, WG_HINTERGRUND);
        fb_draw_bevel_raised(x, y + sy, WG_ROLLBALKEN_B, sh);
    }
}

int wg_rollbalken_klick(int32_t x, int32_t y, uint32_t h, int gesamt, int sichtbar, int schritt,
                        int* pos, int* zieh_versatz, int32_t mx, int32_t my) {
    if (zieh_versatz) *zieh_versatz = -1;
    if (mx < x || mx >= x + WG_ROLLBALKEN_B || my < y || my >= y + (int32_t)h) return 0;
    int max = gesamt - sichtbar;
    if (max < 0) max = 0;
    int rel = my - y;
    int p = *pos;
    if (max > 0) {
        if (rel < RB_PFEIL) p -= schritt;
        else if (rel >= (int)h - RB_PFEIL) p += schritt;
        else {
            int sy, sh;
            rb_schieber(h, gesamt, sichtbar, p, &sy, &sh);
            if (rel < sy) p -= sichtbar;
            else if (rel >= sy + sh) p += sichtbar;
            else if (zieh_versatz) *zieh_versatz = rel - sy;
        }
    }
    if (p < 0) p = 0;
    if (p > max) p = max;
    *pos = p;
    return 1;
}

int wg_rollbalken_ziehen(int32_t y, uint32_t h, int gesamt, int sichtbar, int zieh_versatz, int32_t my) {
    int max = gesamt - sichtbar;
    if (max <= 0) return 0;
    int sy, sh;
    rb_schieber(h, gesamt, sichtbar, 0, &sy, &sh);
    int spur = (int)h - 2 * RB_PFEIL - sh;
    if (spur < 1) return 0;
    int oben = (my - y) - zieh_versatz - RB_PFEIL;
    if (oben < 0) oben = 0;
    if (oben > spur) oben = spur;
    return (int)((int64_t)max * oben / spur);
}

/* ── Fenster-Zwischenpuffer (siehe widgets.h) ── */
void wg_reg_schnappschuss(int fenster, int32_t ox, int32_t oy, struct wg_reg_schnapp* s) {
    s->n_kn = 0; s->n_zb = 0; s->voll = 0;
    for (int i = 0; i < g_reg_n; i++) {
        if (g_reg[i].fenster != fenster) continue;
        if (s->n_kn >= WG_SCHNAPP_KN) { s->voll = 1; break; }
        s->kn[s->n_kn].x = g_reg[i].x - ox; s->kn[s->n_kn].y = g_reg[i].y - oy;
        s->kn[s->n_kn].w = g_reg[i].w; s->kn[s->n_kn].h = g_reg[i].h; s->n_kn++;
    }
    for (int i = 0; i < g_zb_n; i++) {
        if (g_zb[i].fenster != fenster) continue;
        if (s->n_zb >= WG_SCHNAPP_ZB) { s->voll = 1; break; }
        s->zb[s->n_zb].x = g_zb[i].x - ox; s->zb[s->n_zb].y = g_zb[i].y - oy;
        s->zb[s->n_zb].w = g_zb[i].w; s->zb[s->n_zb].h = g_zb[i].h; s->zb[s->n_zb].form = g_zb[i].form; s->n_zb++;
    }
}

void wg_reg_zurueckspielen(int fenster, int32_t ox, int32_t oy, const struct wg_reg_schnapp* s) {
    int j = 0;
    for (int i = 0; i < g_reg_n; i++) if (g_reg[i].fenster != fenster) g_reg[j++] = g_reg[i];
    g_reg_n = j;
    for (int k = 0; k < s->n_kn && g_reg_n < WG_KN_MAX; k++) {
        g_reg[g_reg_n].x = s->kn[k].x + ox; g_reg[g_reg_n].y = s->kn[k].y + oy;
        g_reg[g_reg_n].w = s->kn[k].w; g_reg[g_reg_n].h = s->kn[k].h; g_reg[g_reg_n].fenster = fenster; g_reg_n++;
    }
    zb_fenster_leeren(fenster);
    for (int k = 0; k < s->n_zb && g_zb_n < WG_ZB_MAX; k++) {
        g_zb[g_zb_n].x = s->zb[k].x + ox; g_zb[g_zb_n].y = s->zb[k].y + oy;
        g_zb[g_zb_n].w = s->zb[k].w; g_zb[g_zb_n].h = s->zb[k].h; g_zb[g_zb_n].form = s->zb[k].form;
        g_zb[g_zb_n].fenster = fenster; g_zb_n++;
    }
}

void wg_fenster_versetzen(int fenster, int32_t dx, int32_t dy) {
    if (!dx && !dy) return;
    for (int i = 0; i < WG_REG_MAX; i++) if (wg_reg[i].l && wg_reg[i].win == fenster) { wg_reg[i].x += dx; wg_reg[i].y += dy; }
    for (int i = 0; i < g_mf_n; i++) if (g_mf[i].fenster == fenster) { g_mf[i].x += dx; g_mf[i].y += dy; }
    for (int i = 0; i < g_tf_n; i++) if (g_tf[i].fenster == fenster) { g_tf[i].x += dx; g_tf[i].y += dy; }
}


/* ═══════════════════════════════════════════
 * Waagerechte Bildlaufleiste (Gegenstueck zur senkrechten; Einheiten frei waehlbar, meist Pixel)
 * ═══════════════════════════════════════════ */
void wg_rollbalken_h_zeichnen(int32_t x, int32_t y, uint32_t w, int gesamt, int sichtbar, int pos) {
    if (w < 2 * RB_PFEIL + 8) return;
    int kann = gesamt > sichtbar;
    fb_fill_rect(x, y, w, WG_ROLLBALKEN_B, 0x00D8D8D8);
    wg_knopf(x, y, RB_PFEIL, WG_ROLLBALKEN_B, "<", 0, kann);
    wg_knopf(x + (int32_t)w - RB_PFEIL, y, RB_PFEIL, WG_ROLLBALKEN_B, ">", 0, kann);
    if (kann) {
        int sx, sw;
        rb_schieber(w, gesamt, sichtbar, pos, &sx, &sw);
        fb_fill_rect(x + sx, y, sw, WG_ROLLBALKEN_B, WG_HINTERGRUND);
        fb_draw_bevel_raised(x + sx, y, sw, WG_ROLLBALKEN_B);
    }
}

int wg_rollbalken_h_klick(int32_t x, int32_t y, uint32_t w, int gesamt, int sichtbar, int schritt,
                          int* pos, int* zieh_versatz, int32_t mx, int32_t my) {
    if (zieh_versatz) *zieh_versatz = -1;
    if (my < y || my >= y + WG_ROLLBALKEN_B || mx < x || mx >= x + (int32_t)w) return 0;
    int max = gesamt - sichtbar;
    if (max < 0) max = 0;
    int rel = mx - x;
    int p = *pos;
    if (max > 0) {
        if (rel < RB_PFEIL) p -= schritt;
        else if (rel >= (int)w - RB_PFEIL) p += schritt;
        else {
            int sx, sw;
            rb_schieber(w, gesamt, sichtbar, p, &sx, &sw);
            if (rel < sx) p -= sichtbar;
            else if (rel >= sx + sw) p += sichtbar;
            else if (zieh_versatz) *zieh_versatz = rel - sx;
        }
    }
    if (p < 0) p = 0;
    if (p > max) p = max;
    *pos = p;
    return 1;
}

int wg_rollbalken_h_ziehen(int32_t x, uint32_t w, int gesamt, int sichtbar, int zieh_versatz, int32_t mx) {
    return wg_rollbalken_ziehen(x, w, gesamt, sichtbar, zieh_versatz, mx);   /* gleiche Rechnung, nur andere Achse */
}

/* ═══ Haekchenliste mit Bildlaufleiste ═══ */
static void hakliste_grenzen(struct wg_hakliste* l) {
    if (l->erster > l->anzahl - l->zeilen) l->erster = l->anzahl - l->zeilen;
    if (l->erster < 0) l->erster = 0;
}

void wg_hakliste_zeichnen(struct wg_hakliste* l, int32_t ox, int32_t oy, int lx, int ly, int w, int zeilen,
                          int anzahl, const int* gesetzt, void (*text)(int i, char* out, int max)) {
    l->lx = lx; l->ly = ly; l->w = w; l->zeilen = zeilen > 0 ? zeilen : 0; l->anzahl = anzahl;
    if (l->zeilen == 0) return;
    hakliste_grenzen(l);
    int32_t x = ox + lx, y = oy + ly;
    int h = WG_HAKLISTE_H(l->zeilen), leiste = anzahl > l->zeilen;
    fb_fill_rect(x, y, w, h, wg_feld_farbe);
    fb_draw_bevel_sunken(x, y, w, h);
    int max = (w - 8 - WG_KAESTCHEN - 6 - (leiste ? WG_ROLLBALKEN_B : 0)) / 8;
    for (int z = 0; z < l->zeilen && l->erster + z < anzahl; z++) {
        int i = l->erster + z;
        char t[320];
        t[0] = 0;
        text(i, t, (int)sizeof(t));
        t[sizeof(t) - 1] = 0;
        int n = 0;
        while (t[n]) n++;
        if (n > max && max > 6) {   /* zu lang: Anfang und Ende zeigen */
            int vorn = (max - 3) / 2, hinten = max - 3 - vorn;
            t[vorn] = '.'; t[vorn + 1] = '.'; t[vorn + 2] = '.';
            for (int k = 0; k <= hinten; k++) t[vorn + 3 + k] = t[n - hinten + k];
        }
        wg_haekchen(x + 4, y + 2 + z * WG_ZEILE_H + 1, t, gesetzt[i], 1);
    }
    if (leiste) wg_rollbalken_zeichnen(x + w - WG_ROLLBALKEN_B - 2, y + 2, (uint32_t)(h - 4), anzahl, l->zeilen, l->erster);
}

int wg_hakliste_klick(struct wg_hakliste* l, int* gesetzt, int32_t mx, int32_t my) {
    if (l->zeilen <= 0) return -1;
    int h = WG_HAKLISTE_H(l->zeilen);
    if (mx < l->lx || mx >= l->lx + l->w || my < l->ly || my >= l->ly + h) return -1;
    if (l->anzahl > l->zeilen) {
        int pos = l->erster, versatz = -1;
        if (wg_rollbalken_klick(l->lx + l->w - WG_ROLLBALKEN_B - 2, l->ly + 2, (uint32_t)(h - 4), l->anzahl, l->zeilen, 1,
                                &pos, &versatz, mx, my)) {
            l->erster = pos;
            l->zieh = versatz >= 0 ? versatz + 1 : 0;
            hakliste_grenzen(l);
            return -2;
        }
    }
    int i = l->erster + (my - l->ly - 2) / WG_ZEILE_H;
    if (my < l->ly + 2 || i >= l->anzahl || i >= l->erster + l->zeilen) return -1;
    gesetzt[i] = !gesetzt[i];
    return i;
}

void wg_hakliste_rad(struct wg_hakliste* l, int rasten) {
    l->erster += rasten * 3;
    hakliste_grenzen(l);
}

int wg_hakliste_ziehen(struct wg_hakliste* l, int32_t my) {
    if (!l->zieh || l->zeilen <= 0) return 0;
    l->erster = wg_rollbalken_ziehen(l->ly + 2, (uint32_t)(WG_HAKLISTE_H(l->zeilen) - 4), l->anzahl, l->zeilen, l->zieh - 1, my);
    hakliste_grenzen(l);
    return 1;
}
