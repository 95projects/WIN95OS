/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* snake.c — Snake fuer Win95OS. Pfeiltasten/WASD, P = Pause, Enter/R = neu. */
#include "spiel.h"
#include "spielton.h"

#define ZB 24            /* Zellen breit */
#define ZH 20            /* Zellen hoch */
#define Z  20            /* Pixel je Zelle */
#define KOPF 32
#define KLIENT_B (ZB * Z)
#define KLIENT_H (KOPF + ZH * Z)
#define MAXL (ZB * ZH)

static int win;
static int sx[MAXL], sy[MAXL];
static int laenge, richtung, neue_richtung;   /* 0 hoch 1 rechts 2 runter 3 links */
static int fx, fy, punkte, rekord, vorbei, pause, wachsen;
static int intervall;                          /* Ticks (1/100 s) je Schritt */

static void futter_setzen(void) {
    for (;;) {
        fx = (int)(sp_zufall() % ZB); fy = (int)(sp_zufall() % ZH);
        int frei = 1;
        for (int i = 0; i < laenge; i++) if (sx[i] == fx && sy[i] == fy) { frei = 0; break; }
        if (frei) return;
    }
}

static void neu(void) {
    laenge = 4; richtung = neue_richtung = 1;
    for (int i = 0; i < laenge; i++) { sx[i] = 8 - i; sy[i] = ZH / 2; }
    punkte = 0; vorbei = 0; pause = 0; wachsen = 0; intervall = 14;
    futter_setzen();
}

static void schritt(void) {
    richtung = neue_richtung;
    int nx = sx[0], ny = sy[0];
    if (richtung == 0) ny--; else if (richtung == 1) nx++; else if (richtung == 2) ny++; else nx--;
    if (nx < 0 || nx >= ZB || ny < 0 || ny >= ZH) { vorbei = 1; return; }
    int endpunkt = wachsen ? 0 : 1;   /* Schwanzende gibt Feld frei, ausser beim Wachsen */
    for (int i = 0; i < laenge - endpunkt; i++)
        if (sx[i] == nx && sy[i] == ny) { vorbei = 1; return; }
    if (wachsen) { laenge++; wachsen = 0; }
    for (int i = laenge - 1; i > 0; i--) { sx[i] = sx[i - 1]; sy[i] = sy[i - 1]; }
    sx[0] = nx; sy[0] = ny;
    if (nx == fx && ny == fy) {
        punkte += 10;
        wachsen = 1;
        st_spielen(ST_PUNKT);
        if (intervall > 5 && punkte % 50 == 0) intervall--;
        futter_setzen();
    }
}

static void zeichnen(void) {
    gfx_fill_rect(win, 0, 0, KLIENT_B, KOPF, COLOR_GREY);
    sp_beschriftet(win, 8, 8, "Punkte: ", punkte, COLOR_BLACK);
    sp_beschriftet(win, 200, 8, "Rekord: ", rekord, COLOR_BLACK);
    wg_fenster_setzen(win);
    wg_knopf(276, 4, 56, WG_KNOPF_H, "Pause", pause, !vorbei);
    wg_knopf(336, 4, 44, WG_KNOPF_H, "Neu", 0, 1);
    st_knopf(win, KLIENT_B - ST_KNOPF_B - 4, 4);
    gfx_fill_rect(win, 0, KOPF, KLIENT_B, ZH * Z, rgb(20, 40, 20));
    gfx_fill_rect(win, fx * Z + 3, KOPF + fy * Z + 3, Z - 6, Z - 6, COLOR_RED);
    for (int i = laenge - 1; i >= 0; i--) {
        uint32_t f = i == 0 ? rgb(120, 255, 120) : rgb(40, 190 - (i % 2) * 25, 40);
        gfx_fill_rect(win, sx[i] * Z + 1, KOPF + sy[i] * Z + 1, Z - 2, Z - 2, f);
    }
    if (vorbei) {
        gfx_fill_rect(win, 120, KOPF + 150, 240, 70, COLOR_GREY);
        gfx_draw_bevel(win, 120, KOPF + 150, 240, 70, 1);
        sp_mitte(win, 240, KOPF + 162, "Game Over", COLOR_RED);
        wg_knopf(184, KOPF + 182, 112, 24, "Neues Spiel", 0, 1);
    } else if (pause) {
        sp_mitte(win, 240, KOPF + 190, "PAUSE", COLOR_WHITE);
    }
}

void _start(void) {
    win = win_create("Snake", 140, 60, KLIENT_B + 6, KLIENT_H + 24);
    if (win < 0) sys_exit();
    {   static const struct menue_eintrag M[] = { { "Neu", 'r', 0, MENUE_AKTIV }, { "Pause", 'p', 0, MENUE_AKTIV } };
        win_menue(win, M, 2); }
    sp_seed();
    rekord = sp_hi_laden("SNAKE");
    neu();
    int dirty = 1, laeuft = 1;
    uint64_t next = sys_get_ticks() + intervall;
    struct event e;
    while (laeuft) {
        while (evt_poll(&e)) {
            if (e.type == EVT_CLICK) {   /* Knopf = dieselbe Taste */
                int t = 0, x = e.param1, y = e.param2;
                if (wg_knopf_getroffen(276, 4, 56, WG_KNOPF_H, x, y)) t = 'p';
                if (wg_knopf_getroffen(336, 4, 44, WG_KNOPF_H, x, y)) t = 'r';
                if (vorbei && wg_knopf_getroffen(184, KOPF + 182, 112, 24, x, y)) t = 'r';
                if (t) { e.type = EVT_KEY; e.param1 = t; }
            }
            if (e.type == EVT_CLOSE) laeuft = 0;
            else if (e.type == EVT_REDRAW) dirty = 1;
            else if (e.type == EVT_CLICK) {
                if (st_knopf_getroffen(KLIENT_B - ST_KNOPF_B - 4, 4, e.param1, e.param2)) { st_umschalten(); dirty = 1; }
            }
            else if (e.type == EVT_KEY) {
                int c = e.param1;
                if (st_taste(c)) { dirty = 1; continue; }
                if (c >= 'A' && c <= 'Z') c += 32;
                if (vorbei) { if (c == '\n' || c == '\r' || c == 'r') { neu(); dirty = 1; } continue; }
                if ((c == KEY_HOCH || c == 'w') && richtung != 2) neue_richtung = 0;
                else if ((c == KEY_RECHTS || c == 'd') && richtung != 3) neue_richtung = 1;
                else if ((c == KEY_RUNTER || c == 's') && richtung != 0) neue_richtung = 2;
                else if ((c == KEY_LINKS || c == 'a') && richtung != 1) neue_richtung = 3;
                else if (c == 'p') { pause = !pause; dirty = 1; }
                else if (c == 'r') { neu(); dirty = 1; }
            }
        }
        uint64_t jetzt = sys_get_ticks();
        if (!pause && !vorbei && jetzt >= next) {
            schritt();
            next = jetzt + intervall;
            if (vorbei) st_spielen(ST_VERLOREN);
            if (vorbei && punkte > rekord) { rekord = punkte; sp_hi_speichern("SNAKE", rekord); }
            dirty = 1;
        }
        if (dirty) { zeichnen(); dirty = 0; }
        sys_sleep(10);
    }
    win_destroy(win);
    sys_exit();
}
