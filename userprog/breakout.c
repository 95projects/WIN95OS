/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* breakout.c — Breakout fuer Win95OS.
 * Schlaeger: Maus (bewegen) oder Links/Rechts. Klick/Leertaste = Ball starten.
 * P = Pause, N = neu. Festkomma 8.8 statt Gleitkomma. */
#include "spiel.h"
#include "spielton.h"

#define KLIENT_B 480
#define KLIENT_H 420
#define KOPF 28
#define SP_Y 392            /* Schlaeger-Oberkante */
#define SP_H 10
#define BS 8                /* Ballgroesse */
#define BR 10               /* Bloecke je Reihe */
#define BZ 6                /* Reihen */
#define BW 44
#define BHH 16
#define BX0 10
#define BY0 (KOPF + 24)

static int win;
static uint8_t block[BZ][BR];
static int sp_x, sp_b;                       /* Schlaeger links, Breite */
static int bx, by, vx, vy;                   /* Ball in 1/256 Pixel */
static int laeuft_ball, leben, punkte, rekord, stufe, vorbei, pause, uebrig;

static const uint32_t REIHE[BZ] = { 0x00DD2222, 0x00EE7722, 0x00DDCC22, 0x0033BB33, 0x002288DD, 0x007733CC };

static void blocks_neu(void) {
    for (int r = 0; r < BZ; r++) for (int c = 0; c < BR; c++) block[r][c] = 1;
    uebrig = BZ * BR;
}

static void ball_parken(void) {
    laeuft_ball = 0;
    bx = (sp_x + sp_b / 2 - BS / 2) * 256; by = (SP_Y - BS) * 256; vx = vy = 0;
}

static void neu(void) {
    sp_b = 70; sp_x = (KLIENT_B - sp_b) / 2;
    leben = 3; punkte = 0; stufe = 1; vorbei = 0; pause = 0;
    blocks_neu(); ball_parken();
}

static void starten(void) {
    if (laeuft_ball || vorbei || pause) return;
    int speed = 560 + stufe * 60;                         /* 1/256 Pixel pro Schritt */
    vx = (sp_zufall() & 1) ? speed * 2 / 5 : -speed * 2 / 5;
    vy = -speed;
    laeuft_ball = 1;
}

static void schritt(void) {
    if (!laeuft_ball) { ball_parken(); return; }
    /* In zwei Teilschritten bewegen, damit schnelle Baelle nichts durchtunneln */
    for (int t = 0; t < 2; t++) {
        bx += vx / 2; by += vy / 2;
        int px = bx / 256, py = by / 256;
        if (px < 0) { bx = 0; vx = -vx; st_spielen(ST_PRALL); }
        if (px + BS > KLIENT_B) { bx = (KLIENT_B - BS) * 256; vx = -vx; st_spielen(ST_PRALL); }
        if (py < KOPF) { by = KOPF * 256; vy = -vy; st_spielen(ST_PRALL); }
        py = by / 256; px = bx / 256;
        /* Schlaeger */
        if (vy > 0 && py + BS >= SP_Y && py + BS <= SP_Y + SP_H + 6 && px + BS > sp_x && px < sp_x + sp_b) {
            int mitte = px + BS / 2 - (sp_x + sp_b / 2);          /* -35..35 */
            int speed = 560 + stufe * 60;
            vx = mitte * speed / 40;
            if (vx > speed * 3 / 4) vx = speed * 3 / 4;
            if (vx < -speed * 3 / 4) vx = -speed * 3 / 4;
            vy = -(speed * 9 / 10 + (mitte < 0 ? -mitte : mitte) * 2);
            by = (SP_Y - BS) * 256;
            st_spielen(ST_PRALL);
        }
        /* Bloecke */
        int c0 = (px - BX0) / (BW + 2), r0 = (py - BY0) / (BHH + 2);
        for (int dr = 0; dr <= 1; dr++)
            for (int dc = 0; dc <= 1; dc++) {
                int r = r0 + dr, c = c0 + dc;
                if (r < 0 || r >= BZ || c < 0 || c >= BR || !block[r][c]) continue;
                int rx = BX0 + c * (BW + 2), ry = BY0 + r * (BHH + 2);
                if (px + BS > rx && px < rx + BW && py + BS > ry && py < ry + BHH) {
                    block[r][c] = 0; uebrig--; punkte += (BZ - r) * 10;
                    st_spielen(ST_PUNKT);
                    int ox = (px + BS - rx < rx + BW - px) ? px + BS - rx : rx + BW - px;
                    int oy = (py + BS - ry < ry + BHH - py) ? py + BS - ry : ry + BHH - py;
                    if (ox < oy) vx = -vx; else vy = -vy;
                    dr = dc = 2;
                }
            }
        if (uebrig == 0) { stufe++; blocks_neu(); ball_parken(); st_spielen(ST_GEWONNEN); return; }
        if (by / 256 > KLIENT_H) {
            leben--;
            st_spielen(leben <= 0 ? ST_VERLOREN : ST_FEHLER);
            if (leben <= 0) { vorbei = 1; if (punkte > rekord) { rekord = punkte; sp_hi_speichern("BREAKOUT", rekord); } }
            ball_parken();
            return;
        }
    }
}

static void zeichnen(void) {
    gfx_fill_rect(win, 0, 0, KLIENT_B, KLIENT_H, rgb(10, 10, 30));
    gfx_fill_rect(win, 0, 0, KLIENT_B, KOPF - 2, COLOR_GREY);
    sp_beschriftet(win, 4, 6, "Punkte: ", punkte, COLOR_BLACK);
    sp_beschriftet(win, 100, 6, "Leben: ", leben, COLOR_BLACK);
    sp_beschriftet(win, 172, 6, "Stufe: ", stufe, COLOR_BLACK);
    sp_beschriftet(win, 244, 6, "Rek: ", rekord, COLOR_BLACK);
    st_knopf(win, KLIENT_B - ST_KNOPF_B - 4, 1);
    wg_knopf(300, 1, 48, WG_KNOPF_H, "Pause", pause, !vorbei);
    wg_knopf(352, 1, 32, WG_KNOPF_H, "Neu", 0, 1);
    for (int r = 0; r < BZ; r++)
        for (int c = 0; c < BR; c++)
            if (block[r][c]) sp_stein(win, BX0 + c * (BW + 2), BY0 + r * (BHH + 2), BW, BHH, REIHE[r]);
    sp_stein(win, sp_x, SP_Y, sp_b, SP_H, COLOR_GREY);
    gfx_fill_rect(win, bx / 256, by / 256, BS, BS, COLOR_WHITE);
    if (!laeuft_ball && !vorbei) sp_mitte(win, KLIENT_B / 2, 300, "Klick oder Leertaste: Ball starten", COLOR_YELLOW);
    if (vorbei) {
        gfx_fill_rect(win, 140, 220, 200, 64, COLOR_GREY);
        gfx_draw_bevel(win, 140, 220, 200, 64, 1);
        sp_mitte(win, 240, 232, "Game Over", COLOR_RED);
        wg_knopf(184, 252, 112, 24, "Neues Spiel", 0, 1);
    } else if (pause) sp_mitte(win, 240, 250, "PAUSE", COLOR_WHITE);
}

void _start(void) {
    win = win_create("Breakout", 150, 50, KLIENT_B + 6, KLIENT_H + 24);
    if (win < 0) sys_exit();
    {   static const struct menue_eintrag M[] = { { "Neu", 'n', 0, MENUE_AKTIV }, { "Pause", 'p', 0, MENUE_AKTIV } };
        win_menue(win, M, 2); }
    sp_seed();
    rekord = sp_hi_laden("BREAKOUT");
    neu();
    int dirty = 1, laeuft = 1;
    uint64_t next = sys_get_ticks();
    struct event e;
    while (laeuft) {
        while (evt_poll(&e)) {
            if (e.type == EVT_CLICK) {   /* Knopf = dieselbe Taste */
                int t = 0, x = e.param1, y = e.param2;
                if (wg_knopf_getroffen(300, 1, 48, WG_KNOPF_H, x, y)) t = 'p';
                if (wg_knopf_getroffen(352, 1, 32, WG_KNOPF_H, x, y)) t = 'n';
                if (vorbei && wg_knopf_getroffen(184, 252, 112, 24, x, y)) t = 'n';
                if (t) { e.type = EVT_KEY; e.param1 = t; }
            }
            if (e.type == EVT_CLOSE) laeuft = 0;
            else if (e.type == EVT_REDRAW) dirty = 1;
            else if (e.type == EVT_MOVE) {
                sp_x = e.param1 - sp_b / 2;
                if (sp_x < 0) sp_x = 0;
                if (sp_x > KLIENT_B - sp_b) sp_x = KLIENT_B - sp_b;
                dirty = 1;
            } else if (e.type == EVT_CLICK) {
                if (st_knopf_getroffen(KLIENT_B - ST_KNOPF_B - 4, 1, e.param1, e.param2)) { st_umschalten(); dirty = 1; }
                else starten();
            }
            else if (e.type == EVT_KEY) {
                int c = e.param1;
                if (st_taste(c)) { dirty = 1; continue; }
                if (c >= 'A' && c <= 'Z') c += 32;
                if (c == 'n') { neu(); dirty = 1; }
                else if (c == 'p' && !vorbei) { pause = !pause; dirty = 1; }
                else if (c == ' ') starten();
                else if (c == KEY_LINKS || c == 'a') { sp_x -= 28; if (sp_x < 0) sp_x = 0; dirty = 1; }
                else if (c == KEY_RECHTS || c == 'd') { sp_x += 28; if (sp_x > KLIENT_B - sp_b) sp_x = KLIENT_B - sp_b; dirty = 1; }
            }
        }
        uint64_t jetzt = sys_get_ticks();
        if (!pause && !vorbei && jetzt >= next) {
            schritt();
            next = jetzt + 2;
            dirty = 1;
        }
        if (dirty) { zeichnen(); dirty = 0; }
        sys_sleep(10);
    }
    win_destroy(win);
    sys_exit();
}
