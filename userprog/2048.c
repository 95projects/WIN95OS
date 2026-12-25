/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* 2048.c — 2048 fuer Win95OS.
 * Pfeiltasten/WASD schieben alle Kacheln, N = neu. */
#include "spiel.h"
#include "spielton.h"

#define K 96
#define RAND 10
#define KOPF 70
#define KLIENT_B (4 * K + 5 * RAND - 4 * 0)
#define KLIENT_H (KOPF + 4 * K + 5 * RAND)

static int win;
static int br[4][4];       /* Wert (2,4,8,...) oder 0 */
static int punkte, rekord, vorbei, gewonnen, weiter;

static void kachel_neu(void) {
    int frei[16], n = 0;
    for (int i = 0; i < 16; i++) if (!br[i / 4][i % 4]) frei[n++] = i;
    if (!n) return;
    int k = frei[sp_zufall() % (uint32_t)n];
    br[k / 4][k % 4] = (sp_zufall() % 10) ? 2 : 4;
}

static int zug_moeglich(void) {
    for (int y = 0; y < 4; y++)
        for (int x = 0; x < 4; x++) {
            if (!br[y][x]) return 1;
            if (x < 3 && br[y][x] == br[y][x + 1]) return 1;
            if (y < 3 && br[y][x] == br[y + 1][x]) return 1;
        }
    return 0;
}

static void neu(void) {
    for (int y = 0; y < 4; y++) for (int x = 0; x < 4; x++) br[y][x] = 0;
    punkte = 0; vorbei = gewonnen = weiter = 0;
    kachel_neu(); kachel_neu();
}

/* Eine Zeile/Spalte nach "vorn" schieben und verschmelzen. Gibt 1 zurueck bei Aenderung. */
static int linie(int* v) {
    int neu_[4] = {0, 0, 0, 0}, n = 0, geaendert = 0;
    for (int i = 0; i < 4; i++) {
        if (!v[i]) continue;
        if (n > 0 && neu_[n - 1] == v[i] && !(neu_[n - 1] & 0x10000)) {
            neu_[n - 1] = v[i] * 2 | 0x10000;      /* Markierung: schon verschmolzen */
            punkte += v[i] * 2;
        } else neu_[n++] = v[i];
    }
    for (int i = 0; i < 4; i++) {
        int w = neu_[i] & 0xFFFF;
        if (w != v[i]) geaendert = 1;
        v[i] = w;
    }
    return geaendert;
}

static int schieben(int r) {   /* 0 hoch 1 rechts 2 runter 3 links */
    int geaendert = 0, tmp[4];
    for (int a = 0; a < 4; a++) {
        for (int i = 0; i < 4; i++) {
            switch (r) {
                case 0: tmp[i] = br[i][a]; break;
                case 2: tmp[i] = br[3 - i][a]; break;
                case 3: tmp[i] = br[a][i]; break;
                default: tmp[i] = br[a][3 - i]; break;
            }
        }
        if (linie(tmp)) geaendert = 1;
        for (int i = 0; i < 4; i++) {
            switch (r) {
                case 0: br[i][a] = tmp[i]; break;
                case 2: br[3 - i][a] = tmp[i]; break;
                case 3: br[a][i] = tmp[i]; break;
                default: br[a][3 - i] = tmp[i]; break;
            }
        }
    }
    return geaendert;
}

static uint32_t kachel_farbe(int w) {
    switch (w) {
        case 0: return rgb(205, 193, 180);
        case 2: return rgb(238, 228, 218);
        case 4: return rgb(237, 224, 200);
        case 8: return rgb(242, 177, 121);
        case 16: return rgb(245, 149, 99);
        case 32: return rgb(246, 124, 95);
        case 64: return rgb(246, 94, 59);
        case 128: return rgb(237, 207, 114);
        case 256: return rgb(237, 204, 97);
        case 512: return rgb(237, 200, 80);
        case 1024: return rgb(237, 197, 63);
        default: return rgb(237, 194, 46);
    }
}

static void zeichnen(void) {
    gfx_fill_rect(win, 0, 0, KLIENT_B, KLIENT_H, rgb(250, 248, 239));
    gfx_draw_text(win, 12, 12, "2048", rgb(119, 110, 101));
    sp_beschriftet(win, 12, 36, "Punkte: ", punkte, rgb(119, 110, 101));
    sp_beschriftet(win, 200, 36, "Rekord: ", rekord, rgb(119, 110, 101));
    gfx_draw_text(win, 200, 12, "Pfeile/WASD, N=neu", rgb(143, 122, 102));
    st_knopf(win, KLIENT_B - ST_KNOPF_B - 8, 32);
    wg_knopf(KLIENT_B - ST_KNOPF_B - 52, 32, 40, WG_KNOPF_H, "Neu", 0, 1);
    gfx_fill_rect(win, 0, KOPF, KLIENT_B, KLIENT_H - KOPF, rgb(187, 173, 160));
    for (int y = 0; y < 4; y++)
        for (int x = 0; x < 4; x++) {
            int px = RAND + x * (K + RAND), py = KOPF + RAND + y * (K + RAND), w = br[y][x];
            gfx_fill_rect(win, px, py, K, K, kachel_farbe(w));
            if (w) {
                int skal = w < 100 ? 5 : (w < 1000 ? 4 : 3);
                sp_gross_zahl(win, px + K / 2, py + K / 2 - skal * 7 / 2, w, skal,
                              w <= 4 ? rgb(119, 110, 101) : COLOR_WHITE);
            }
        }
    if (vorbei || (gewonnen && !weiter)) {
        gfx_fill_rect(win, 60, KOPF + 150, KLIENT_B - 120, 80, COLOR_GREY);
        gfx_draw_bevel(win, 60, KOPF + 150, KLIENT_B - 120, 80, 1);
        if (vorbei) {
            sp_mitte(win, KLIENT_B / 2, KOPF + 164, "Keine Zuege mehr!", COLOR_RED);
            wg_fenster_setzen(win); wg_knopf(KLIENT_B / 2 - 56, KOPF + 188, 112, 24, "Neues Spiel", 0, 1);
        } else {
            sp_mitte(win, KLIENT_B / 2, KOPF + 164, "2048 erreicht!", rgb(0, 128, 0));
            wg_fenster_setzen(win); wg_knopf(KLIENT_B / 2 - 64, KOPF + 188, 128, 24, "Weiterspielen", 0, 1);
        }
    }
}

void _start(void) {
    win = win_create("2048", 180, 50, KLIENT_B + 6, KLIENT_H + 24);
    if (win < 0) sys_exit();
    {   static const struct menue_eintrag M[] = { { "Neu", 'n', 0, MENUE_AKTIV } };
        win_menue(win, M, 1); }
    sp_seed();
    rekord = sp_hi_laden("2048");
    neu();
    int dirty = 1, laeuft = 1;
    struct event e;
    while (laeuft) {
        evt_wait(&e);
        if (e.type == EVT_CLICK) {   /* Knopf = dieselbe Taste */
            int t = 0, x = e.param1, y = e.param2;
            if (wg_knopf_getroffen(KLIENT_B - ST_KNOPF_B - 52, 32, 40, WG_KNOPF_H, x, y)) t = 'n';
            if (vorbei && wg_knopf_getroffen(KLIENT_B / 2 - 56, KOPF + 188, 112, 24, x, y)) t = 'n';
            if (!vorbei && gewonnen && !weiter && wg_knopf_getroffen(KLIENT_B / 2 - 64, KOPF + 188, 128, 24, x, y)) t = '\n';
            if (t) { e.type = EVT_KEY; e.param1 = t; }
        }
        if (e.type == EVT_CLOSE) laeuft = 0;
        else if (e.type == EVT_REDRAW) dirty = 1;
        else if (e.type == EVT_CLICK) {
            if (st_knopf_getroffen(KLIENT_B - ST_KNOPF_B - 8, 32, e.param1, e.param2)) { st_umschalten(); dirty = 1; }
        }
        else if (e.type == EVT_KEY) {
            int c = e.param1;
            if (st_taste(c)) { dirty = 1; continue; }
            if (c >= 'A' && c <= 'Z') c += 32;
            if (c == 'n') { neu(); st_spielen(ST_MISCHEN); dirty = 1; }
            else if (gewonnen && !weiter && (c == '\n' || c == '\r')) { weiter = 1; dirty = 1; }
            else if (!vorbei && !(gewonnen && !weiter)) {
                int r = -1;
                if (c == KEY_HOCH || c == 'w') r = 0;
                else if (c == KEY_RECHTS || c == 'd') r = 1;
                else if (c == KEY_RUNTER || c == 's') r = 2;
                else if (c == KEY_LINKS || c == 'a') r = 3;
                int vorher = punkte, war_gewonnen = gewonnen;
                if (r >= 0 && schieben(r)) {
                    kachel_neu();
                    for (int y = 0; y < 4; y++) for (int x = 0; x < 4; x++) if (br[y][x] >= 2048) gewonnen = 1;
                    if (!zug_moeglich()) vorbei = 1;
                    st_spielen(vorbei ? ST_VERLOREN : (gewonnen && !war_gewonnen) ? ST_GEWONNEN : punkte > vorher ? ST_PUNKT : ST_KLICK);
                    if (punkte > rekord) { rekord = punkte; sp_hi_speichern("2048", rekord); }
                    dirty = 1;
                }
            }
        }
        if (dirty) { zeichnen(); dirty = 0; }
    }
    win_destroy(win);
    sys_exit();
}
