/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * plotter.c — Funktionsplotter fuer Win95OS.
 *
 * Bis zu 4 Funktionen f(x) gleichzeitig. Ausdruecke siehe userlib/ausdruck.h
 * (sin, cos, sqrt, ^, wenn(...), pi, e ...). Ein Feld unten anklicken und tippen,
 * Enter uebernimmt, Tab wechselt das Feld.
 * Pfeile oder Maus ziehen = verschieben, + / - = zoomen, R = Ansicht zuruecksetzen.
 */
#include "spiel.h"
#include "widgets.h"
#include "framebuffer_user.h"
#include "ausdruck.h"

#define PW 640
#define PH 360
#define FELD_Y 366
#define FELD_H 22
#define KLIENT_B PW
#define KLIENT_H (FELD_Y + 4 * FELD_H + 24)
#define AMAX 80

static int win;
static char ausdr[4][AMAX + 1] = { "sin(x)", "x^2/4-2", "", "" };
static int alen[4];
static int fehler[4];
static int aktiv = -1;
static double cx = 0, cy = 0, sx = 40, sy = 40;
static int ziehen = 0, zx0, zy0; static double zcx0, zcy0;
static int maus_x = -1, maus_y = -1;
static int dirty = 1;

static const uint32_t FARBE[4] = { 0x00D00000, 0x000000D0, 0x00009000, 0x00B000B0 };

static int px_x(double x) { double p = PW / 2.0 + (x - cx) * sx; return p < -30000 ? -30000 : (p > 30000 ? 30000 : (int)p); }
static int px_y(double y) { double p = PH / 2.0 - (y - cy) * sy; return p < -30000 ? -30000 : (p > 30000 ? 30000 : (int)p); }

/* "schoener" Gitterabstand (1/2/5 * 10^k) fuer mindestens 'min_px' Pixel */
static double gitter_schritt(double skala, double min_px) {
    double roh = min_px / skala;
    double mag = w_pow(10.0, w_floor(w_log10(roh)));
    double m = roh / mag;
    double f = m <= 1 ? 1 : (m <= 2 ? 2 : (m <= 5 ? 5 : 10));
    return f * mag;
}

static void zahl_text(char* buf, double v) {
    if (w_fabs(v) < 1e-12) v = 0;
    if (w_fabs(v) >= 1e6 || (v != 0 && w_fabs(v) < 1e-4)) w_dtoa(buf, v, 3, 1);
    else w_dtoa(buf, v, 4, 1);
}

static void zeichne_plot(void) {
    zeiger_bereich(0, 0, PW, PH, ZG_FADENKREUZ);
    gfx_fill_rect(win, 0, 0, PW, PH, COLOR_WHITE);
    double gx = gitter_schritt(sx, 70), gy = gitter_schritt(sy, 50);
    double x0 = cx - PW / 2.0 / sx, x1 = cx + PW / 2.0 / sx;
    double y0 = cy - PH / 2.0 / sy, y1 = cy + PH / 2.0 / sy;
    /* Gitter */
    for (double x = w_ceil(x0 / gx) * gx; x <= x1; x += gx) gfx_draw_line(win, px_x(x), 0, px_x(x), PH - 1, rgb(225, 225, 225));
    for (double y = w_ceil(y0 / gy) * gy; y <= y1; y += gy) gfx_draw_line(win, 0, px_y(y), PW - 1, px_y(y), rgb(225, 225, 225));
    /* Achsen */
    int ax = px_x(0), ay = px_y(0);
    if (ay >= 0 && ay < PH) gfx_draw_line(win, 0, ay, PW - 1, ay, COLOR_BLACK);
    if (ax >= 0 && ax < PW) gfx_draw_line(win, ax, 0, ax, PH - 1, COLOR_BLACK);
    /* Beschriftung */
    char t[24];
    int ly = ay < 2 ? 2 : (ay > PH - 18 ? PH - 18 : ay + 3);
    for (double x = w_ceil(x0 / gx) * gx; x <= x1; x += gx) {
        if (w_fabs(x) < gx * 0.01) continue;
        zahl_text(t, x); gfx_draw_text(win, px_x(x) + 2, ly, t, COLOR_DARK_GREY);
    }
    int lx = ax < 2 ? 2 : (ax > PW - 60 ? PW - 60 : ax + 4);
    for (double y = w_ceil(y0 / gy) * gy; y <= y1; y += gy) {
        if (w_fabs(y) < gy * 0.01) continue;
        zahl_text(t, y); gfx_draw_text(win, lx, px_y(y) - 8, t, COLOR_DARK_GREY);
    }
    /* Funktionen */
    for (int f = 0; f < 4; f++) {
        fehler[f] = 0;
        if (!alen[f]) continue;
        int vx = 0, vy = 0, hat = 0;
        for (int p = 0; p < PW; p++) {
            double x = cx + (p - PW / 2.0) / sx, v;
            int e = ad_auswerten(ausdr[f], x, &v, 0, 0);
            if (e && e != AD_DIV0) { fehler[f] = e; break; }
            if (e || w_isnan(v) || w_isinf(v)) { hat = 0; continue; }
            int yy = px_y(v);
            if (hat && w_fabs((double)(yy - vy)) < PH * 2) gfx_draw_line(win, vx, vy, p, yy, FARBE[f]);
            else if (yy >= 0 && yy < PH) gfx_put_pixel(win, p, yy, FARBE[f]);
            vx = p; vy = yy; hat = 1;
        }
    }
    gfx_draw_rect(win, 0, 0, PW, PH, COLOR_DARK_GREY);
}

static void zeichne_panel(void) {
    gfx_fill_rect(win, 0, PH, PW, KLIENT_H - PH, COLOR_GREY);
    for (int f = 0; f < 4; f++) {
        int y = FELD_Y + f * FELD_H;
        char lab[8] = { 'f', (char)('1' + f), '(', 'x', ')', '=', 0 };
        gfx_draw_text(win, 8, y + 3, lab, FARBE[f]);
        zeiger_bereich(64, y, 480, FELD_H - 2, ZG_TEXT);
        gfx_fill_rect(win, 64, y, 480, FELD_H - 2, COLOR_WHITE);
        gfx_draw_bevel(win, 64, y, 480, FELD_H - 2, 0);
        char buf[AMAX + 2]; int n = 0;
        for (int i = 0; i < alen[f]; i++) buf[n++] = ausdr[f][i];
        if (aktiv == f) buf[n++] = '_';
        buf[n] = 0;
        gfx_draw_text(win, 70, y + 3, buf, COLOR_BLACK);
        if (fehler[f]) {
            const char* m = fehler[f] == AD_SYNTAX ? "Syntaxfehler" : (fehler[f] == AD_NAME ? "Unbekannter Name" : "Fehler");
            gfx_draw_text(win, 552, y + 3, m, COLOR_RED);
        }
    }
    char st[96]; int n = 0;
    const char* h = "Ziehen: verschieben";
    while (h[n]) { st[n] = h[n]; n++; }
    st[n] = 0;
    gfx_draw_text(win, 232, FELD_Y + 4 * FELD_H + 4, st, COLOR_DARK_GREY);
    wg_fenster_setzen(win);
    wg_knopf(8, FELD_Y + 4 * FELD_H, 64, WG_KNOPF_H, "Zoom +", 0, 1);
    wg_knopf(76, FELD_Y + 4 * FELD_H, 64, WG_KNOPF_H, "Zoom -", 0, 1);
    wg_knopf(144, FELD_Y + 4 * FELD_H, 72, WG_KNOPF_H, "Zurueck", 0, 1);
    if (maus_x >= 0 && maus_x < PW && maus_y >= 0 && maus_y < PH) {
        double x = cx + (maus_x - PW / 2.0) / sx, y = cy - (maus_y - PH / 2.0) / sy;
        char a[24], b[24], u[64];
        zahl_text(a, x); zahl_text(b, y);
        int p = 0; u[p++] = 'x'; u[p++] = '='; for (int i = 0; a[i]; i++) u[p++] = a[i];
        u[p++] = ' '; u[p++] = ' '; u[p++] = 'y'; u[p++] = '='; for (int i = 0; b[i]; i++) u[p++] = b[i]; u[p] = 0;
        gfx_draw_text(win, 440, FELD_Y + 4 * FELD_H + 2, u, COLOR_BLACK);
    }
}

static void zuruecksetzen(void) { cx = cy = 0; sx = sy = 40; }

static void zoom(double f) { sx *= f; sy *= f; if (sx < 1e-6) sx = sy = 1e-6; if (sx > 1e9) sx = sy = 1e9; }

static void taste(int c) {
    if (aktiv >= 0) {
        int f = aktiv;
        if (c == '\n' || c == '\r') { aktiv = -1; }
        else if (c == '\t') { aktiv = (aktiv + 1) % 4; }
        else if (c == 27) { aktiv = -1; }
        else if (c == '\b') { if (alen[f] > 0) ausdr[f][--alen[f]] = 0; }
        else if (c >= 32 && c < 127 && alen[f] < AMAX) { ausdr[f][alen[f]++] = (char)c; ausdr[f][alen[f]] = 0; }
        dirty = 1;
        return;
    }
    double schritt_x = 40.0 / sx, schritt_y = 40.0 / sy;
    if (c == KEY_LINKS) cx -= schritt_x;
    else if (c == KEY_RECHTS) cx += schritt_x;
    else if (c == KEY_HOCH) cy += schritt_y;
    else if (c == KEY_RUNTER) cy -= schritt_y;
    else if (c == '+' || c == '=') zoom(1.25);
    else if (c == '-') zoom(0.8);
    else if (c == 'r' || c == 'R') zuruecksetzen();
    else return;
    dirty = 1;
}

void _start(void) {
    win = win_create("Funktionsplotter", 60, 20, KLIENT_B + 6, KLIENT_H + 24);
    if (win < 0) sys_exit();
    for (int f = 0; f < 4; f++) { alen[f] = 0; while (ausdr[f][alen[f]]) alen[f]++; }
    struct event e;
    int laeuft = 1;
    while (laeuft) {
        evt_wait(&e);
        do {
            if (e.type == EVT_CLOSE) laeuft = 0;
            else if (e.type == EVT_REDRAW) dirty = 1;
            else if (e.type == EVT_KEY) taste(e.param1);
            else if (e.type == EVT_CLICK) {
                int x = e.param1, y = e.param2;
                int t = 0, b = FELD_Y + 4 * FELD_H;
                if (wg_knopf_getroffen(8, b, 64, WG_KNOPF_H, x, y)) t = '+';
                if (wg_knopf_getroffen(76, b, 64, WG_KNOPF_H, x, y)) t = '-';
                if (wg_knopf_getroffen(144, b, 72, WG_KNOPF_H, x, y)) t = 'r';
                if (t) { aktiv = -1; taste(t); }
                else if (y >= 0 && y < PH) { aktiv = -1; ziehen = 1; zx0 = x; zy0 = y; zcx0 = cx; zcy0 = cy; dirty = 1; }
                else if (y >= FELD_Y && y < FELD_Y + 4 * FELD_H) { aktiv = (y - FELD_Y) / FELD_H; ziehen = 0; dirty = 1; }
            } else if (e.type == EVT_MOVE) {
                int x = e.param1, y = e.param2;
                maus_x = x; maus_y = y;
                if (ziehen) {
                    if (mouse_left_held()) { cx = zcx0 - (x - zx0) / sx; cy = zcy0 + (y - zy0) / sy; }
                    else ziehen = 0;
                }
                dirty = 1;
            }
        } while (evt_poll(&e));
        if (dirty) {
            zeichne_plot(); zeichne_panel(); dirty = 0;
        }
    }
    win_destroy(win);
    sys_exit();
}
