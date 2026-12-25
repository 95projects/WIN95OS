/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* tetris.c — Tetris fuer Win95OS.
 * Links/Rechts = bewegen, Hoch (oder X) = drehen, Runter = schneller,
 * Leertaste = fallen lassen, P = Pause, Enter/R = neu. */
#include "spiel.h"
#include "spielton.h"
#define TON_X (BB * Z + 12)
#define TON_Y 392

#define BB 10
#define BH 20
#define Z  24
#define SEITE 150
#define KLIENT_B (BB * Z + SEITE)
#define KLIENT_H (BH * Z)

/* 7 Steine, je 4 Zellen in einer 4x4-Box (Rotation 0), als Bitmuster zeilenweise */
static const uint16_t FORM[7] = {
    0x0F00,   /* I */
    0x6600,   /* O */
    0x4E00,   /* T */
    0x6C00,   /* S */
    0xC600,   /* Z */
    0x8E00,   /* J */
    0x2E00,   /* L */
};
static const uint32_t FARBE[7] = {
    0x0000CCCC, 0x00DDDD00, 0x00AA00AA, 0x0000BB00, 0x00DD0000, 0x000000DD, 0x00EE8800
};

static int win;
static uint8_t feld[BH][BB];       /* 0 leer, sonst Stein-Typ+1 */
static int typ, rot, px, py, naechster;
static int punkte, linien, stufe, rekord, vorbei, pause;

static uint16_t gedreht(int t, int r) {
    uint16_t m = FORM[t];
    for (int i = 0; i < r; i++) {
        uint16_t n = 0;
        for (int y = 0; y < 4; y++)
            for (int x = 0; x < 4; x++)
                if (m & (0x8000 >> (y * 4 + x)))
                    n |= (uint16_t)(0x8000 >> (x * 4 + (3 - y)));
        m = n;
    }
    return m;
}

static int passt(int t, int r, int ax, int ay) {
    uint16_t m = gedreht(t, r);
    for (int y = 0; y < 4; y++)
        for (int x = 0; x < 4; x++)
            if (m & (0x8000 >> (y * 4 + x))) {
                int fx = ax + x, fy = ay + y;
                if (fx < 0 || fx >= BB || fy >= BH) return 0;
                if (fy >= 0 && feld[fy][fx]) return 0;
            }
    return 1;
}

static void neuer_stein(void) {
    typ = naechster;
    naechster = (int)(sp_zufall() % 7);
    rot = 0; px = 3; py = -1;
    if (!passt(typ, rot, px, py)) vorbei = 1;
}

static void neu(void) {
    for (int y = 0; y < BH; y++) for (int x = 0; x < BB; x++) feld[y][x] = 0;
    punkte = linien = 0; stufe = 1; vorbei = 0; pause = 0;
    naechster = (int)(sp_zufall() % 7);
    neuer_stein();
}

static void festsetzen(void) {
    uint16_t m = gedreht(typ, rot);
    for (int y = 0; y < 4; y++)
        for (int x = 0; x < 4; x++)
            if (m & (0x8000 >> (y * 4 + x))) {
                int fx = px + x, fy = py + y;
                if (fy >= 0 && fy < BH && fx >= 0 && fx < BB) feld[fy][fx] = (uint8_t)(typ + 1);
            }
    int voll = 0;
    for (int y = BH - 1; y >= 0; y--) {
        int ganz = 1;
        for (int x = 0; x < BB; x++) if (!feld[y][x]) { ganz = 0; break; }
        if (ganz) {
            voll++;
            for (int yy = y; yy > 0; yy--) for (int x = 0; x < BB; x++) feld[yy][x] = feld[yy - 1][x];
            for (int x = 0; x < BB; x++) feld[0][x] = 0;
            y++;   /* diese Zeile erneut pruefen */
        }
    }
    static const int PKT[5] = { 0, 40, 100, 300, 1200 };
    punkte += PKT[voll] * stufe;
    linien += voll;
    stufe = 1 + linien / 10;
    neuer_stein();
    st_spielen(vorbei ? ST_VERLOREN : voll ? ST_REIHE : ST_ABLEGEN);
}

static int fall_intervall(void) {
    int v = 55 - (stufe - 1) * 5;
    return v < 6 ? 6 : v;
}

static void box(int x, int y, uint32_t f) {
    gfx_fill_rect(win, x, y, Z, Z, f);
    gfx_draw_bevel(win, x, y, Z, Z, 1);
}

static void zeichnen(void) {
    gfx_fill_rect(win, 0, 0, BB * Z, BH * Z, rgb(16, 16, 32));
    for (int y = 0; y < BH; y++)
        for (int x = 0; x < BB; x++)
            if (feld[y][x]) box(x * Z, y * Z, FARBE[feld[y][x] - 1]);
    if (!vorbei) {
        /* Schatten (wohin der Stein fallen wuerde) */
        int sy = py; while (passt(typ, rot, px, sy + 1)) sy++;
        uint16_t m = gedreht(typ, rot);
        for (int y = 0; y < 4; y++)
            for (int x = 0; x < 4; x++)
                if (m & (0x8000 >> (y * 4 + x))) {
                    if (sy + y >= 0) gfx_draw_rect(win, (px + x) * Z + 2, (sy + y) * Z + 2, Z - 4, Z - 4, FARBE[typ]);
                    if (py + y >= 0) box((px + x) * Z, (py + y) * Z, FARBE[typ]);
                }
    }
    int sx = BB * Z;
    gfx_fill_rect(win, sx, 0, SEITE, KLIENT_H, COLOR_GREY);
    gfx_draw_text(win, sx + 12, 12, "TETRIS", COLOR_NAVY);
    gfx_draw_text(win, sx + 12, 44, "Naechster:", COLOR_BLACK);
    gfx_fill_rect(win, sx + 12, 64, 96, 72, rgb(16, 16, 32));
    {
        uint16_t m = gedreht(naechster, 0);
        for (int y = 0; y < 4; y++)
            for (int x = 0; x < 4; x++)
                if (m & (0x8000 >> (y * 4 + x)))
                    sp_stein(win, sx + 16 + x * 20, 68 + y * 16, 20, 16, FARBE[naechster]);
    }
    sp_beschriftet(win, sx + 12, 160, "Punkte: ", punkte, COLOR_BLACK);
    sp_beschriftet(win, sx + 12, 190, "Linien: ", linien, COLOR_BLACK);
    sp_beschriftet(win, sx + 12, 220, "Stufe: ", stufe, COLOR_BLACK);
    sp_beschriftet(win, sx + 12, 250, "Rekord: ", rekord, COLOR_BLACK);
    gfx_draw_text(win, sx + 12, 310, "Pfeile: Bewegen", COLOR_DARK_GREY);
    gfx_draw_text(win, sx + 12, 328, "Hoch: Drehen", COLOR_DARK_GREY);
    gfx_draw_text(win, sx + 12, 346, "Leer: Fallen", COLOR_DARK_GREY);
    wg_fenster_setzen(win);
    wg_knopf(TON_X, TON_Y + 28, 72, WG_KNOPF_H, "Pause", pause, !vorbei);
    wg_knopf(TON_X, TON_Y + 56, 72, WG_KNOPF_H, "Neu", 0, 1);
    st_knopf(win, TON_X, TON_Y);
    if (vorbei) {
        gfx_fill_rect(win, 20, 200, 200, 64, COLOR_GREY);
        gfx_draw_bevel(win, 20, 200, 200, 64, 1);
        sp_mitte(win, 120, 212, "Game Over", COLOR_RED);
        wg_knopf(64, 232, 112, 24, "Neues Spiel", 0, 1);
    } else if (pause) {
        gfx_fill_rect(win, 60, 220, 120, 30, COLOR_GREY);
        sp_mitte(win, 120, 228, "PAUSE", COLOR_BLACK);
    }
}

void _start(void) {
    win = win_create("Tetris", 160, 40, KLIENT_B + 6, KLIENT_H + 24);
    if (win < 0) sys_exit();
    {   static const struct menue_eintrag M[] = { { "Neu", 'r', 0, MENUE_AKTIV }, { "Pause", 'p', 0, MENUE_AKTIV } };
        win_menue(win, M, 2); }
    sp_seed();
    rekord = sp_hi_laden("TETRIS");
    neu();
    int dirty = 1, laeuft = 1;
    uint64_t next = sys_get_ticks() + fall_intervall();
    struct event e;
    while (laeuft) {
        while (evt_poll(&e)) {
            if (e.type == EVT_CLICK) {   /* Knopf = dieselbe Taste */
                int t = 0, x = e.param1, y = e.param2;
                if (wg_knopf_getroffen(TON_X, TON_Y + 28, 72, WG_KNOPF_H, x, y)) t = 'p';
                if (wg_knopf_getroffen(TON_X, TON_Y + 56, 72, WG_KNOPF_H, x, y)) t = 'r';
                if (vorbei && wg_knopf_getroffen(64, 232, 112, 24, x, y)) t = 'r';
                if (t) { e.type = EVT_KEY; e.param1 = t; }
            }
            if (e.type == EVT_CLOSE) laeuft = 0;
            else if (e.type == EVT_REDRAW) dirty = 1;
            else if (e.type == EVT_CLICK) {
                if (st_knopf_getroffen(TON_X, TON_Y, e.param1, e.param2)) { st_umschalten(); dirty = 1; }
            }
            else if (e.type == EVT_KEY) {
                int c = e.param1;
                if (st_taste(c)) { dirty = 1; continue; }
                if (c >= 'A' && c <= 'Z') c += 32;
                if (vorbei) { if (c == '\n' || c == '\r' || c == 'r') { neu(); dirty = 1; next = sys_get_ticks() + fall_intervall(); } continue; }
                if (c == 'p') { pause = !pause; dirty = 1; continue; }
                if (c == 'r') { neu(); dirty = 1; continue; }
                if (pause) continue;
                if ((c == KEY_LINKS || c == 'a') && passt(typ, rot, px - 1, py)) { px--; dirty = 1; }
                else if ((c == KEY_RECHTS || c == 'd') && passt(typ, rot, px + 1, py)) { px++; dirty = 1; }
                else if (c == KEY_HOCH || c == 'w' || c == 'x') {
                    int nr = (rot + 1) & 3;
                    if (passt(typ, nr, px, py)) { rot = nr; dirty = 1; st_spielen(ST_KLICK); }
                    else if (passt(typ, nr, px - 1, py)) { rot = nr; px--; dirty = 1; }
                    else if (passt(typ, nr, px + 1, py)) { rot = nr; px++; dirty = 1; }
                }
                else if (c == KEY_RUNTER || c == 's') {
                    if (passt(typ, rot, px, py + 1)) { py++; punkte++; } else festsetzen();
                    next = sys_get_ticks() + fall_intervall(); dirty = 1;
                }
                else if (c == ' ') {
                    while (passt(typ, rot, px, py + 1)) { py++; punkte += 2; }
                    festsetzen(); next = sys_get_ticks() + fall_intervall(); dirty = 1;
                }
                if (vorbei && punkte > rekord) { rekord = punkte; sp_hi_speichern("TETRIS", rekord); }
            }
        }
        uint64_t jetzt = sys_get_ticks();
        if (!pause && !vorbei && jetzt >= next) {
            if (passt(typ, rot, px, py + 1)) py++; else festsetzen();
            next = jetzt + fall_intervall();
            if (vorbei && punkte > rekord) { rekord = punkte; sp_hi_speichern("TETRIS", rekord); }
            dirty = 1;
        }
        if (dirty) { zeichnen(); dirty = 0; }
        sys_sleep(10);
    }
    win_destroy(win);
    sys_exit();
}
