/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2027 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * dreidprobe.c — 3D-Vorlage aus dem programm-sdk: eine kleine Szene mit userlib/dreid.h.
 *
 *   - Puffer mit sys_alloc holen, Kamera setzen, zeichnen, gfx_blit      (zeichnen)
 *   - Kamera drehen (Ziehen mit der Maus, Pfeiltasten) und Zoom (Mausrad)
 *   - anklicken, was man sieht: Kennungspuffer                            (klick)
 *   - jede Taste auch als Knopf                                          (KNOEPFE)
 *
 * Bauen: cd programm-sdk && make PROG=vorlage/dreidprobe   -> build/DREIDPROBE.ELF
 */
#include "w95lib.h"
#include "leiste.h"
#include "dreid.h"

#define KLIENT_B 520
#define KLIENT_H 384
#define BILD_H   300

static int win = -1;
static uint32_t* farbe;
static float* tiefe;
static uint32_t* kennung;
static d3_bild bild;
static d3_kam kam;
static float gier = 0.7f, neig = 0.5f, weit = 12.0f, zeit;
static int laeuft_drehen = 1;
static int gewaehlt;                       /* 0 = nichts */
static const char* const NAMEN[] = { "Nichts angeklickt.", "Boden", "Haus", "Dach", "Baum", "Ball" };

static int drehen_an(void) { return laeuft_drehen; }
static const lk_t KNOEPFE[] = {
    { "Links",           KEY_LINKS,  0, 0, 0 },
    { "Rechts",          KEY_RECHTS, 0, 0, 0 },
    { "Hoeher",          KEY_HOCH,   0, 0, 0 },
    { "Tiefer",          KEY_RUNTER, 0, 0, 0 },
    LK_TRENNER,
    { "Naeher (+)",      '+', 0, 0, 0 },
    { "Weiter (-)",      '-', 0, 0, 0 },
    LK_TRENNER,
    { "Ball (Leertaste)", ' ', 0, drehen_an, 0 },
};

static void szene(void) {
    d3_nebel_ab = 30; d3_nebel_bis = 80;
    d3_kam_setzen(&kam, d3_cos(gier) * d3_cos(neig) * weit, d3_sin(neig) * weit + 0.8f, d3_sin(gier) * d3_cos(neig) * weit,
                  0, 0.8f, 0, 420.0f);
    d3_himmel(&bild, &kam, 0x004A7CC4u);
    bild.marke = 1; d3_teppich(&bild, &kam, -14, -14, 14, 14, 0, 0x00508A38u, 2.0f);
    bild.marke = 2; d3_kasten(&bild, &kam, -2.5f, 0, -1.5f, 0.5f, 1.8f, 1.5f, 0x00D8C8A0u);
    bild.marke = 3;                              /* Dach: vier Dreiecke ueber den Ecken des Hauses */
    {
        float e[4][3] = { { -2.7f, 1.8f, -1.7f }, { 0.7f, 1.8f, -1.7f }, { 0.7f, 1.8f, 1.7f }, { -2.7f, 1.8f, 1.7f } };
        float spitze[3] = { -1.0f, 3.2f, 0 };
        for (int i = 0; i < 4; i++) d3_tri_w(&bild, &kam, e[i], e[(i + 1) % 4], spitze, 0x00B04030u, 0);
    }
    bild.marke = 4; d3_kegel(&bild, &kam, 2.8f, -1.5f, 0, 0.8f, 0.2f, 0.2f, 6, 0x00705030u);
                    d3_kegel(&bild, &kam, 2.8f, -1.5f, 0.8f, 3.0f, 1.0f, 0, 8, 0x00307030u);
    bild.marke = 5; d3_kugel(&bild, &kam, 2.0f, 0.5f + d3_abs(d3_sin(zeit * 3)) * 1.2f, 2.0f, 0.5f, 0.5f, 0.5f, 12, 0x00E0B020u);
}

static void zeichnen(void) {
    int lh = leiste_hoehe(KNOEPFE, LK_N(KNOEPFE), KLIENT_B);
    szene();
    gfx_blit(win, 0, lh, KLIENT_B, BILD_H, farbe);
    zeiger_bereich(0, lh, KLIENT_B, BILD_H, ZG_VERSCHIEBEN);      /* Systemzeiger: hier laesst sich ziehen */
    int y = lh + BILD_H;
    gfx_fill_rect(win, 0, y, KLIENT_B, KLIENT_H - y, COLOR_GREY);
    gfx_draw_text(win, 8, y + 6, NAMEN[gewaehlt], COLOR_BLACK);
    leiste_zeichnen(win, KNOEPFE, LK_N(KNOEPFE), KLIENT_B);
    gfx_flush();
}

static void taste(int c) {
    if (c == KEY_LINKS) gier += 0.15f;
    else if (c == KEY_RECHTS) gier -= 0.15f;
    else if (c == KEY_HOCH) neig = d3_min(neig + 0.1f, 1.4f);
    else if (c == KEY_RUNTER) neig = d3_max(neig - 0.1f, 0.05f);
    else if (c == '+') weit = d3_max(weit - 1.0f, 5.0f);
    else if (c == '-') weit = d3_min(weit + 1.0f, 30.0f);
    else if (c == ' ') laeuft_drehen = !laeuft_drehen;
}

void _start(void) {
    win = win_create("3D-Probe", 60, 40, KLIENT_B + 6, KLIENT_H + 24);
    if (win < 0) sys_exit();
    uint64_t seiten = ((uint64_t)KLIENT_B * BILD_H * 4 + 4095) / 4096;
    farbe = (uint32_t*)sys_alloc(seiten);
    tiefe = (float*)sys_alloc(seiten);
    kennung = (uint32_t*)sys_alloc(seiten);
    if (!farbe || !tiefe || !kennung) { win_destroy(win); sys_exit(); }
    bild.vp = farbe; bild.zb = tiefe; bild.kennung = kennung; bild.vw = KLIENT_B; bild.vh = BILD_H;

    int ende = 0, ziehen = 0, mx = 0, my = 0, weg = 0;
    uint64_t vorher = sys_get_ticks();               /* 100 Takte je Sekunde */
    while (!ende) {
        struct event e;
        int lh = leiste_hoehe(KNOEPFE, LK_N(KNOEPFE), KLIENT_B);
        while (evt_poll(&e)) {
            if (e.type == EVT_CLOSE) ende = 1;
            else if (e.type == EVT_KEY) taste(e.param1);
            else if (e.type == EVT_SCROLL) taste(e.param1 > 0 ? '-' : '+');
            else if (e.type == EVT_CLICK) {
                int c, m;
                if (leiste_klick(KNOEPFE, LK_N(KNOEPFE), KLIENT_B, e.param1, e.param2, &c, &m)) taste(c);
                else if (e.param2 >= lh && e.param2 < lh + BILD_H) { ziehen = 1; mx = e.param1; my = e.param2; weg = 0; }
            } else if (e.type == EVT_MOVE && ziehen && mouse_left_held()) {
                int dx = e.param1 - mx, dy = e.param2 - my;
                mx = e.param1; my = e.param2;
                weg += (dx < 0 ? -dx : dx) + (dy < 0 ? -dy : dy);
                gier += (float)dx * 0.01f;
                neig = d3_klemm(neig + (float)dy * 0.01f, 0.05f, 1.4f);
            }
        }
        if (ziehen && !mouse_left_held()) {          /* losgelassen ohne zu ziehen = angeklickt */
            ziehen = 0;
            if (weg < 4 && my >= lh && my < lh + BILD_H) gewaehlt = (int)kennung[(my - lh) * KLIENT_B + mx];
        }
        uint64_t jetzt = sys_get_ticks();
        if (laeuft_drehen) zeit += (float)(jetzt - vorher) * 0.01f;
        vorher = jetzt;
        if (!ende) zeichnen();
        sys_sleep(20);
    }
    win_destroy(win);
    sys_exit();
}
