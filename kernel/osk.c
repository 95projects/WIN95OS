/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "osk.h"
#include "keyboard.h"
#include "kbd_layouts.h"
#include "framebuffer.h"
#include "widgets.h"
#include "font.h"
#include "wm.h"
#include "mouse.h"
#include "timer.h"

/* Raster: eine Taste ist 4 "Viertel" breit, ein Viertel sind OSK_Q Pixel. Hauptblock 62 Viertel (15,5 Tasten),
 * dann 4 Viertel Luecke und ein Navigationsblock von 12 Vierteln. */
#define OSK_Q         9
#define OSK_ZEILE_H   36
#define OSK_RAND      4
#define OSK_TITEL_H   18
#define OSK_ZEILEN    6
#define OSK_BREITE_Q  81
#define OSK_BREITE         (OSK_BREITE_Q * OSK_Q + 2 * OSK_RAND)
#define OSK_HOEHE         (OSK_TITEL_H + OSK_ZEILEN * OSK_ZEILE_H + 2 * OSK_RAND + 2)
#define OSK_TASKLEISTE_H 28
#define OSK_TASTEN_MAX 96

enum { ART_LAYOUT, ART_SONDER, ART_MOD, ART_PFEIL };
enum { MOD_UMSCH, MOD_STRG, MOD_ALT, MOD_ALTGR, MOD_ANZAHL };
enum { PF_HOCH, PF_RUNTER, PF_LINKS, PF_RECHTS };

struct osk_taste {
    uint8_t     reihe, x, w;     /* Viertel */
    uint8_t     art;
    uint16_t    code;            /* ART_LAYOUT: Index in der Layout-Tabelle; ART_SONDER: Set-1-Code (0x100 = erweitert);
                                  * ART_MOD: MOD_*; ART_PFEIL: PF_* */
    const char* text;
};

static struct osk_taste g_tasten[OSK_TASTEN_MAX];
static int g_anzahl = 0;

/* Zustand */
static int g_x = 0, g_y = 0, g_pos_gesetzt = 0;
static int g_pos_manuell = 0;        /* 1 = der Nutzer hat die Tastatur selbst verschoben: dann bleibt alles, wie er es hingelegt hat */

/* Fenster-Ausweichen: liegt das fokussierte Fenster teilweise unter der Tastatur (z.B. OK/Abbrechen unten), wird es nach oben
 * geschoben, soweit der Bildschirm reicht, und beim Ausblenden/Fokuswechsel an die alte Stelle zurueckgesetzt. Hat der Nutzer
 * das Fenster selbst bewegt, oder die Tastatur selbst verschoben, greift das nicht ein. */
static int g_av_id = -1, g_av_alt = 0, g_av_neu = 0, g_av_bewegt = 0;
static int g_ziehen = 0, g_zieh_dx = 0, g_zieh_dy = 0;
static int g_gedrueckt = -1;
static uint8_t g_mod[MOD_ANZAHL];
static int g_manuell = 0;            /* 1 = von Hand an, -1 = von Hand aus, 0 = automatisch */
static int g_deaktiviert = 0;
static int g_da_vorher = -1;

/* Tastenwiederholung beim Halten (Maus: linke Taste gehalten; Touchscreen: Finger liegt auf). Nach 0,5 s alle 80 ms.
 * Beim Touchscreen kommt der Klick erst beim Loslassen: wurde schon wiederholt, wird dieser Klick verschluckt. */
#define OSK_REP_VERZOEGERUNG 50   /* Ticks zu 10 ms */
#define OSK_REP_INTERVALL    8
static int g_rep_idx = -1, g_rep_aktiv = 0;
static uint64_t g_rep_start, g_rep_naechste, g_rep_zuletzt = 0;

static const uint16_t mod_code[MOD_ANZAHL] = { 0x2A, 0x1D, 0x38, 0x138 };

/* ── Tabelle ── */
static void taste_neu(int reihe, int* x, int w, int art, int code, const char* text) {
    if (g_anzahl >= OSK_TASTEN_MAX) return;
    struct osk_taste* t = &g_tasten[g_anzahl++];
    t->reihe = (uint8_t)reihe; t->x = (uint8_t)*x; t->w = (uint8_t)w;
    t->art = (uint8_t)art; t->code = (uint16_t)code; t->text = text;
    *x += w;
}

static void tabelle_bauen(void) {
    if (g_anzahl) return;
    static const char* const fnamen[12] = { "F1","F2","F3","F4","F5","F6","F7","F8","F9","F10","F11","F12" };
    int x;

    x = 0;
    taste_neu(0, &x, 4, ART_SONDER, 0x01, "Esc");
    x += 2;
    for (int i = 0; i < 12; i++) {
        if (i == 4 || i == 8) x += 2;
        taste_neu(0, &x, 4, ART_SONDER, i < 10 ? 0x3B + i : (i == 10 ? 0x57 : 0x58), fnamen[i]);
    }

    x = 0;
    for (int i = 0; i < 13; i++) taste_neu(1, &x, 4, ART_LAYOUT, i, 0);
    taste_neu(1, &x, 10, ART_SONDER, 0x0E, "<--");
    x = 66;
    taste_neu(1, &x, 5, ART_SONDER, 0x152, "Einfg");
    taste_neu(1, &x, 5, ART_SONDER, 0x147, "Pos1");
    taste_neu(1, &x, 5, ART_SONDER, 0x14F, "Ende");

    x = 0;
    taste_neu(2, &x, 7, ART_SONDER, 0x0F, "Tab");
    for (int i = 13; i < 25; i++) taste_neu(2, &x, 4, ART_LAYOUT, i, 0);
    taste_neu(2, &x, 7, ART_SONDER, 0x153, "Entf");

    x = 0;
    taste_neu(3, &x, 8, ART_SONDER, 0x3A, "Caps");
    for (int i = 25; i < 37; i++) taste_neu(3, &x, 4, ART_LAYOUT, i, 0);
    taste_neu(3, &x, 6, ART_SONDER, 0x1C, "Enter");

    x = 0;
    taste_neu(4, &x, 6, ART_MOD, MOD_UMSCH, "Shift");
    for (int i = 37; i < 48; i++) taste_neu(4, &x, 4, ART_LAYOUT, i, 0);
    taste_neu(4, &x, 12, ART_MOD, MOD_UMSCH, "Shift");
    x = 71;
    taste_neu(4, &x, 5, ART_PFEIL, PF_HOCH, 0);

    x = 0;
    taste_neu(5, &x, 6, ART_MOD, MOD_STRG, "Strg");
    taste_neu(5, &x, 6, ART_MOD, MOD_ALT, "Alt");
    taste_neu(5, &x, 38, ART_SONDER, 0x39, "");
    taste_neu(5, &x, 6, ART_MOD, MOD_ALTGR, "AltGr");
    taste_neu(5, &x, 6, ART_MOD, MOD_STRG, "Strg");
    x = 66;
    taste_neu(5, &x, 5, ART_PFEIL, PF_LINKS, 0);
    taste_neu(5, &x, 5, ART_PFEIL, PF_RUNTER, 0);
    taste_neu(5, &x, 5, ART_PFEIL, PF_RECHTS, 0);
}

/* ── Sichtbarkeit ── */
int osk_deaktiviert(void) { return g_deaktiviert; }

void osk_deaktiviert_setzen(int aus) {
    g_deaktiviert = aus ? 1 : 0;
    if (g_deaktiviert) { g_gedrueckt = -1; g_ziehen = 0; osk_tick(); }
    wm_mark_dirty();
}

int osk_sichtbar(void) {
    if (g_deaktiviert) return 0;
    if (g_manuell > 0) return 1;
    if (g_manuell < 0) return 0;
    return !keyboard_physisch_da();
}

int osk_symbol_anzeigen(void) {
    if (g_deaktiviert) return 0;
    return !keyboard_physisch_da() || osk_sichtbar();
}

static void manuell_normalisieren(void) {
    int da = keyboard_physisch_da();
    if (g_manuell > 0 && !da) g_manuell = 0;    /* ohne Tastatur zeigt die Automatik sie ohnehin */
    if (g_manuell < 0 && da) g_manuell = 0;     /* mit Tastatur bleibt sie ohnehin verborgen */
}

void osk_umschalten(void) {
    if (g_deaktiviert) return;
    int sichtbar = osk_sichtbar();
    g_manuell = sichtbar ? -1 : 1;
    manuell_normalisieren();
    wm_mark_dirty();
}

static void osk_wiederholung(void);
static void ausweichen(void);

static void ausweichen_zuruecksetzen(void) {
    if (g_av_id >= 0) {
        struct window* w = wm_get_window(g_av_id);
        if (w && (w->flags & WF_VISIBLE) && !g_av_bewegt && w->y == g_av_neu && w->y != g_av_alt) { w->y = g_av_alt; wm_mark_dirty(); }
    }
    g_av_id = -1; g_av_bewegt = 0;
}

static void ausweichen(void) {
    struct window* w = 0;
    int id = -1;
    if (osk_sichtbar() && !g_pos_manuell && g_pos_gesetzt) {
        id = wm_fokus_fenster();
        if (id >= 0) w = wm_get_window(id);
        if (w && (!(w->flags & WF_VISIBLE) || (w->flags & (WF_MINIMIZED | WF_MAXIMIZED)))) w = 0;
    }
    if (!w) { ausweichen_zuruecksetzen(); return; }
    if (id != g_av_id) {
        ausweichen_zuruecksetzen();
        g_av_id = id; g_av_alt = w->y; g_av_neu = w->y; g_av_bewegt = 0;
    } else if (!g_av_bewegt && w->y != g_av_neu) {
        g_av_bewegt = 1;                                  /* der Nutzer hat das Fenster verschoben: in Ruhe lassen */
    }
    if (g_av_bewegt) return;

    int ziel = g_av_alt;
    int ueberlappt_waagerecht = w->x < g_x + OSK_BREITE && w->x + (int32_t)w->width > g_x;
    if (ueberlappt_waagerecht && g_av_alt + (int32_t)w->height > g_y) {
        ziel = g_y - (int32_t)w->height;                  /* Unterkante an die Oberkante der Tastatur */
        if (ziel < 0) ziel = 0;                           /* Titelleiste bleibt erreichbar; was nicht passt, bleibt verdeckt */
        if (ziel > g_av_alt) ziel = g_av_alt;
    }
    if (w->y != ziel) { w->y = ziel; g_av_neu = ziel; wm_mark_dirty(); }
}

/* Pro Bild: aendert sich die Tastatur-Lage (ein-/ausgesteckt), gilt wieder die Automatik. */
void osk_tick(void) {
    int da = keyboard_physisch_da();
    if (da != g_da_vorher) {
        if (g_da_vorher >= 0) g_manuell = 0;
        g_da_vorher = da;
        wm_mark_dirty();
    }
    static int sichtbar_vorher = -1;
    int s = osk_sichtbar();
    if (s != sichtbar_vorher) { sichtbar_vorher = s; wm_mark_dirty(); if (!s) { g_pos_manuell = 0; g_pos_gesetzt = 0; } }
    osk_wiederholung();
    ausweichen();
}

/* ── Geometrie ── */
static void position_pruefen(void) {
    int sw = (int)fb_get_width(), sh = (int)fb_get_height();
    int max_y = sh - OSK_TASKLEISTE_H - OSK_HOEHE;
    if (!g_pos_gesetzt) {
        g_x = (sw - OSK_BREITE) / 2;
        g_y = max_y;
        g_pos_gesetzt = 1;
    }
    if (g_x > sw - OSK_BREITE) g_x = sw - OSK_BREITE;
    if (g_x < 0) g_x = 0;
    if (g_y > max_y) g_y = max_y;
    if (g_y < 0) g_y = 0;
}

static void taste_rechteck(const struct osk_taste* t, int* x, int* y, int* w, int* h) {
    *x = g_x + OSK_RAND + t->x * OSK_Q;
    *y = g_y + OSK_RAND + OSK_TITEL_H + 2 + t->reihe * OSK_ZEILE_H;
    *w = t->w * OSK_Q - 2;
    *h = OSK_ZEILE_H - 2;
}

/* ── Beschriftung ── */
static char akzent_zeichen(int kind) {
    switch (kind) {
    case KBD_AKZ_AKUT: return (char)0xB4;
    case KBD_AKZ_GRAVIS: return '`';
    case KBD_AKZ_ZIRKUMFLEX: return '^';
    case KBD_AKZ_TREMA: return (char)0xA8;
    case KBD_AKZ_TILDE: return '~';
    case KBD_AKZ_RING: return (char)0xB0;
    case KBD_AKZ_CEDILLE: return (char)0xB8;
    }
    return ' ';
}

static void titel_text(int x, int y, const char* t) {
    font_text_fb(x, y, t, 0x00FFFFFF, -1, 0, -1);
}

static void pfeil_zeichnen(int x, int y, int w, int h, int richtung) {
    int cx = x + w / 2, cy = y + h / 2;
    for (int i = 0; i < 7; i++) {
        int breite = i * 2 + 1;
        switch (richtung) {
        case PF_HOCH:   fb_draw_hline((uint32_t)(cx - i), (uint32_t)(cy - 5 + i), (uint32_t)breite, 0); break;
        case PF_RUNTER: fb_draw_hline((uint32_t)(cx - i), (uint32_t)(cy + 5 - i), (uint32_t)breite, 0); break;
        case PF_LINKS:  fb_draw_vline((uint32_t)(cx - 5 + i), (uint32_t)(cy - i), (uint32_t)breite, 0); break;
        case PF_RECHTS: fb_draw_vline((uint32_t)(cx + 5 - i), (uint32_t)(cy - i), (uint32_t)breite, 0); break;
        }
    }
}

void osk_zeichnen(void) {
    if (!osk_sichtbar()) return;
    tabelle_bauen();
    position_pruefen();

    /* Rahmen und Titelleiste wie bei den Fenstern */
    fb_fill_rect((uint32_t)g_x, (uint32_t)g_y, OSK_BREITE, OSK_HOEHE, WG_HINTERGRUND);
    fb_draw_bevel_raised((uint32_t)g_x, (uint32_t)g_y, OSK_BREITE, OSK_HOEHE);
    fb_fill_rect((uint32_t)(g_x + 3), (uint32_t)(g_y + 3), OSK_BREITE - 6, OSK_TITEL_H - 3, 0x00000080);
    titel_text(g_x + 7, g_y + 3, "Bildschirmtastatur");
    int bx = g_x + OSK_BREITE - 3 - 14 - 2, by = g_y + 5;
    wg_knopf(bx, by, 14, 14, "", 0, 1);
    for (int i = 3; i < 11; i++) {
        fb_put_pixel((uint32_t)(bx + i), (uint32_t)(by + i - 1), 0);
        fb_put_pixel((uint32_t)(bx + i + 1), (uint32_t)(by + i - 1), 0);
        fb_put_pixel((uint32_t)(bx + 14 - i - 1), (uint32_t)(by + i - 1), 0);
        fb_put_pixel((uint32_t)(bx + 14 - i), (uint32_t)(by + i - 1), 0);
    }

    int caps = keyboard_capslock();
    for (int i = 0; i < g_anzahl; i++) {
        const struct osk_taste* t = &g_tasten[i];
        int x, y, w, h;
        taste_rechteck(t, &x, &y, &w, &h);
        int gedr = (i == g_gedrueckt);
        char beschr[3] = { 0, 0, 0 };
        const char* text = beschr;

        switch (t->art) {
        case ART_LAYOUT: {
            uint16_t v = keyboard_taste_beschriftung(t->code, g_mod[MOD_UMSCH], g_mod[MOD_ALTGR]);
            if (v & KBD_TOT) beschr[0] = akzent_zeichen(v & 0xFF);
            else beschr[0] = (char)(v & 0xFF);
            {   /* Buchstaben wie auf einer echten Tastatur gross beschriftet (Latin-1: a-z, 0xE0-0xFE ohne 0xF7) */
                uint8_t c = (uint8_t)beschr[0];
                if ((c >= 'a' && c <= 'z') || (c >= 0xE0 && c <= 0xFE && c != 0xF7)) beschr[0] = (char)(c - 0x20);
            }
            break;
        }
        case ART_SONDER:
            text = t->text;
            if (t->code == 0x3A && caps) gedr = 1;
            break;
        case ART_MOD:
            text = t->text;
            if (g_mod[t->code]) gedr = 1;
            break;
        case ART_PFEIL:
            text = "";
            break;
        }
        wg_knopf(x, y, (uint32_t)w, (uint32_t)h, text, gedr, 1);
        if (t->art == ART_PFEIL) pfeil_zeichnen(x + gedr, y + gedr, w, h, t->code);
    }
}

/* ── Eingabe ── */
static void taste_tippen(int code) {
    keyboard_taste(code, 1, 1);
    keyboard_taste(code, 0, 1);
}

static void module_loesen(void) {
    for (int m = 0; m < MOD_ANZAHL; m++)
        if (g_mod[m]) { g_mod[m] = 0; keyboard_taste(mod_code[m], 0, 1); }
}

static void taste_ausloesen(const struct osk_taste* t) {
    switch (t->art) {
    case ART_MOD:
        g_mod[t->code] = !g_mod[t->code];
        keyboard_taste(mod_code[t->code], g_mod[t->code], 1);   /* bleibt gehalten bis zur naechsten Taste */
        return;
    case ART_LAYOUT:
        taste_tippen(kbd_tasten_scan[t->code]);
        break;
    case ART_SONDER:
        taste_tippen(t->code);
        break;
    case ART_PFEIL: {
        static const uint16_t pf[4] = { 0x148, 0x150, 0x14B, 0x14D };
        taste_tippen(pf[t->code]);
        break;
    }
    }
    if (!(t->art == ART_SONDER && t->code == 0x3A)) module_loesen();   /* Feststelltaste laesst Umschalt/Strg/Alt stehen */
}

static int taste_an(int32_t mx, int32_t my) {
    for (int i = 0; i < g_anzahl; i++) {
        int x, y, w, h;
        taste_rechteck(&g_tasten[i], &x, &y, &w, &h);
        if (mx >= x && mx < x + w && my >= y && my < y + h) return i;
    }
    return -1;
}

static int wiederholbar(const struct osk_taste* t) {
    return t->art == ART_LAYOUT || t->art == ART_PFEIL || (t->art == ART_SONDER && t->code != 0x3A);   /* nicht Umschalter/Feststelltaste */
}

static void osk_wiederholung(void) {
    int idx = -1, touch = 0;
    if (osk_sichtbar() && g_anzahl) {
        int32_t mx, my;
        mouse_position_lesen(&mx, &my);
        if (mouse_touch_unten()) { idx = taste_an(mx, my); touch = 1; }
        else if (g_gedrueckt >= 0 && mouse_button_held(MOUSE_LEFT)) idx = g_gedrueckt;
    }
    if (idx >= 0 && !wiederholbar(&g_tasten[idx])) idx = -1;
    uint64_t jetzt = timer_get_ticks();
    if (idx < 0) { g_rep_idx = -1; g_rep_aktiv = 0; return; }
    if (idx != g_rep_idx) { g_rep_idx = idx; g_rep_start = jetzt; g_rep_aktiv = 0; return; }
    if (!g_rep_aktiv && jetzt - g_rep_start >= OSK_REP_VERZOEGERUNG) { g_rep_aktiv = 1; g_rep_naechste = jetzt; }
    if (g_rep_aktiv) {
        if (touch) g_rep_zuletzt = jetzt;
        if (jetzt >= g_rep_naechste) {
            taste_ausloesen(&g_tasten[idx]);
            g_rep_naechste = jetzt + OSK_REP_INTERVALL;
            wm_mark_dirty();
        }
    }
}

int osk_maus(int32_t mx, int32_t my, uint8_t tasten, uint8_t vorher) {
    if (!osk_sichtbar()) { g_ziehen = 0; g_gedrueckt = -1; return 0; }
    tabelle_bauen();
    position_pruefen();

    int links = tasten & 1, links_vorher = vorher & 1;
    int innen = mx >= g_x && my >= g_y && mx < g_x + OSK_BREITE && my < g_y + OSK_HOEHE;

    /* Ein aufgeklapptes Startmenue/Fenstermenue/Kontextmenue liegt ueber der Tastatur und bekommt die Klicks -- auch dort,
     * wo es die Tastatur ueberdeckt. (Ein laufendes Ziehen der Tastatur bleibt davon unberuehrt.) */
    if (!g_ziehen && (wm_start_menu_offen() || wm_menu_is_open() || wm_kontext_is_open())) return 0;

    if (g_ziehen) {
        if (links) {
            g_x = mx - g_zieh_dx; g_y = my - g_zieh_dy;
            position_pruefen();
            wm_mark_dirty();
        } else g_ziehen = 0;
        return 1;
    }

    if (links && !links_vorher && innen) {
        wm_mark_dirty();
        int bx = g_x + OSK_BREITE - 3 - 14 - 2, by = g_y + 5;
        if (my < g_y + 3 + OSK_TITEL_H) {
            if (mx >= bx && mx < bx + 14 && my >= by && my < by + 14) { osk_umschalten(); return 1; }
            g_ziehen = 1; g_pos_manuell = 1; g_zieh_dx = mx - g_x; g_zieh_dy = my - g_y;
            return 1;
        }
        {
            int i = taste_an(mx, my);
            if (i >= 0) {
                /* Touchscreen: wurde dieser Finger schon als Wiederholung getippt, ist der Klick beim Loslassen ein Doppel */
                if (g_rep_zuletzt && timer_get_ticks() - g_rep_zuletzt <= 20) { g_rep_zuletzt = 0; return 1; }
                g_gedrueckt = i;
                taste_ausloesen(&g_tasten[i]);
            }
        }
        return 1;
    }

    if (!links && links_vorher && g_gedrueckt >= 0) {   /* Loslassen: Taste wieder oben zeigen */
        g_gedrueckt = -1;
        wm_mark_dirty();
        return innen;
    }
    if ((tasten != vorher) && innen) return 1;           /* andere Tasten/Loslassen im Bereich nicht an Fenster darunter weitergeben */
    return 0;
}
