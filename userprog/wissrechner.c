/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * wissrechner.c — Wissenschaftlicher Rechner fuer Win95OS.
 *
 * Ausdruck eintippen, Enter rechnet. 'ans' ist das letzte Ergebnis.
 * Hoch/Runter holt frueher eingegebene Ausdruecke zurueck, Esc loescht die Zeile.
 * Funktionen/Konstanten siehe userlib/ausdruck.h (Winkel im Bogenmass).
 */
#include "spiel.h"
#include "ausdruck.h"

#define KLIENT_B 520
#define KLIENT_H 380
#define ZEILEN 8
#define TA_X0 5
#define TA_Y0 216
#define TA_B 48
#define TA_H 26
#define TA_ABSTAND 3
#define TA_SPALTEN 10
#define TA_ZEILEN 4
#define LEN 70

static int win;
static char eing[LEN + 1]; static int elen = 0;
static char hist_e[32][LEN + 1], hist_r[32][32];
static int hist_n = 0;
static int blaettern = -1;
static double ans = 0;
static int dirty = 1;

static void tastenfeld_zeichnen(void);
static void rechnen(void) {
    if (!elen) return;
    eing[elen] = 0;
    double v; int e = ad_auswerten(eing, ans, &v, 0, 0);
    if (hist_n == 32) { for (int i = 1; i < 32; i++) { for (int k = 0; k <= LEN; k++) hist_e[i - 1][k] = hist_e[i][k]; for (int k = 0; k < 32; k++) hist_r[i - 1][k] = hist_r[i][k]; } hist_n = 31; }
    int i = hist_n++;
    for (int k = 0; k <= elen; k++) hist_e[i][k] = eing[k];
    if (e) {
        const char* m = e == AD_DIV0 ? "Division durch 0" : (e == AD_NAME ? "Unbekannter Name" : "Syntaxfehler");
        int k = 0; while (m[k]) { hist_r[i][k] = m[k]; k++; } hist_r[i][k] = 0;
    } else {
        w_dtoa(hist_r[i], v, 10, 1);
        ans = v;
    }
    elen = 0; blaettern = -1;
}

static void zeichnen(void) {
    gfx_fill_rect(win, 0, 0, KLIENT_B, KLIENT_H, COLOR_WHITE);
    gfx_fill_rect(win, 0, 0, KLIENT_B, 24, COLOR_GREY);
    gfx_draw_text(win, 8, 4, "Ausdruck + Enter. ans = letztes Ergebnis. Esc loescht.", COLOR_BLACK);
    int start = hist_n > ZEILEN ? hist_n - ZEILEN : 0;
    for (int i = start; i < hist_n; i++) {
        int y = 32 + (i - start) * 22;
        gfx_draw_text(win, 8, y, hist_e[i], COLOR_DARK_GREY);
        int l = 0; while (hist_r[i][l]) l++;
        int fehler = hist_r[i][0] >= 'A' && hist_r[i][0] <= 'Z';
        gfx_draw_text(win, KLIENT_B - 12 - l * 8, y + 10 - 2 + 0, hist_r[i], fehler ? COLOR_RED : COLOR_BLACK);
    }
    tastenfeld_zeichnen();
    gfx_fill_rect(win, 6, KLIENT_H - 34, KLIENT_B - 12, 26, COLOR_WHITE);
    gfx_draw_bevel(win, 6, KLIENT_H - 34, KLIENT_B - 12, 26, 0);
    char b[LEN + 3]; int n = 0;
    for (int i = 0; i < elen; i++) b[n++] = eing[i];
    b[n++] = '_'; b[n] = 0;
    gfx_draw_text(win, 12, KLIENT_H - 28, b, COLOR_BLACK);
}


/* Tastenfeld: Beschriftung, einzufuegender Text. Sondertexte: "\\C" = Zeile loeschen,
 * "\\B" = Rueckschritt, "\\E" = Rechnen (Enter). */
static const char* tasten[TA_ZEILEN * TA_SPALTEN][2] = {
    {"7","7"},{"8","8"},{"9","9"},{"/","/"},{"(","("},{")",")"},{"sin","sin("},{"cos","cos("},{"tan","tan("},{"C","\\C"},
    {"4","4"},{"5","5"},{"6","6"},{"*","*"},{"^","^"},{"sqrt","sqrt("},{"asin","asin("},{"acos","acos("},{"atan","atan("},{"<-","\\B"},
    {"1","1"},{"2","2"},{"3","3"},{"-","-"},{"pi","pi"},{"e","e"},{"ln","ln("},{"log","log("},{"exp","exp("},{"ans","ans"},
    {"0","0"},{".","."},{",",","},{"+","+"},{"abs","abs("},{"mod","mod("},{"floor","floor("},{"round","round("},{"pow","pow("},{"=","\\E"},
};

static void taste(int c);

static void tastenfeld_zeichnen(void) {
    for (int z = 0; z < TA_ZEILEN; z++) for (int sp = 0; sp < TA_SPALTEN; sp++) {
        int x = TA_X0 + sp * (TA_B + TA_ABSTAND), y = TA_Y0 + z * (TA_H + TA_ABSTAND);
        const char* l = tasten[z * TA_SPALTEN + sp][0];
        int n = 0; while (l[n]) n++;
        gfx_fill_rect(win, x, y, TA_B, TA_H, COLOR_GREY);
        gfx_draw_bevel(win, x, y, TA_B, TA_H, 1);
        gfx_draw_text(win, x + (TA_B - n * 8) / 2, y + (TA_H - 16) / 2, l, COLOR_BLACK);
    }
}

static void taste_klick(int mx, int my) {
    mx -= TA_X0; my -= TA_Y0;
    if (mx < 0 || my < 0) return;
    int sp = mx / (TA_B + TA_ABSTAND), z = my / (TA_H + TA_ABSTAND);
    if (sp >= TA_SPALTEN || z >= TA_ZEILEN) return;
    if (mx % (TA_B + TA_ABSTAND) >= TA_B || my % (TA_H + TA_ABSTAND) >= TA_H) return;   /* Zwischenraum */
    const char* t = tasten[z * TA_SPALTEN + sp][1];
    if (t[0] == '\\') {
        if (t[1] == 'C') taste(27);
        else if (t[1] == 'B') taste('\b');
        else taste('\n');
    } else {
        for (int i = 0; t[i]; i++) taste((unsigned char)t[i]);
    }
}

static void taste(int c) {
    if (c == '\n' || c == '\r') rechnen();
    else if (c == 27) { elen = 0; blaettern = -1; }
    else if (c == '\b') { if (elen) elen--; }
    else if (c == KEY_HOCH) {
        if (hist_n) {
            blaettern = blaettern < 0 ? hist_n - 1 : (blaettern > 0 ? blaettern - 1 : 0);
            elen = 0; for (int k = 0; hist_e[blaettern][k]; k++) eing[elen++] = hist_e[blaettern][k];
        }
    } else if (c == KEY_RUNTER) {
        if (blaettern >= 0 && blaettern < hist_n - 1) {
            blaettern++; elen = 0; for (int k = 0; hist_e[blaettern][k]; k++) eing[elen++] = hist_e[blaettern][k];
        } else { blaettern = -1; elen = 0; }
    }
    else if (c >= 32 && c < 127 && elen < LEN) eing[elen++] = (char)c;
    dirty = 1;
}

void _start(void) {
    win = win_create("Wissenschaftlicher Rechner", 120, 60, KLIENT_B + 6, KLIENT_H + 24);
    if (win < 0) sys_exit();
    struct event e; int laeuft = 1;
    while (laeuft) {
        evt_wait(&e);
        do {
            if (e.type == EVT_CLOSE) laeuft = 0;
            else if (e.type == EVT_REDRAW) dirty = 1;
            else if (e.type == EVT_KEY) taste(e.param1);
            else if (e.type == EVT_CLICK) taste_klick(e.param1, e.param2);
        } while (evt_poll(&e));
        if (dirty) { zeichnen(); dirty = 0; }
    }
    win_destroy(win); sys_exit();
}
