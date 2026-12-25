/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * leiste.h — gemeinsame Werkzeugleiste fuer Win95OS-Programme.
 *
 * Jede Taste, die ein Programm kennt, gibt es auch als Knopf: ein Knopf ist
 * nichts anderes als "dieses Zeichen mit diesen Modifikatoren". Er ruft also
 * dieselbe taste()-Funktion auf wie die Tastatur -> beides verhaelt sich
 * garantiert gleich. Gezeichnet wird mit den vorhandenen Widgets (wg_knopf).
 *
 * Benutzung:
 *   static const lk_t K[] = { {"Oeffnen",'o',MOD_STRG,0,0}, LK_TRENNER, {"Info",'i',0,info_an,0} };
 *   leiste_zeichnen(win, K, LK_N(K), KLIENT_B);     // beim Zeichnen
 *   if (leiste_klick(K, LK_N(K), KLIENT_B, x, y, &c, &m)) taste(c, m);   // beim Klick
 *
 * Die Knoepfe stehen zugleich in der Menueleiste des Fensters (leiste_menue, automatisch beim Zeichnen).
 * an    : optional, liefert 1 wenn der Knopf "eingerastet" dargestellt werden soll
 * aktiv : optional, liefert 0 wenn der Knopf gerade nichts bewirkt (ausgegraut, kein Klick)
 * Zeilenumbruch automatisch; Hoehe einer Zeile = LK_ZEILE. Leistenhoehe = leiste_hoehe().
 */
#ifndef LEISTE_H
#define LEISTE_H

#include "w95lib.h"
#include "widgets.h"
#include "framebuffer_user.h"

typedef struct {
    const char* text;      /* 0 = Trenner */
    int taste;
    int mod;
    int (*an)(void);
    int (*aktiv)(void);
} lk_t;

#define LK_TRENNER { 0, 0, 0, 0, 0 }
#define LK_N(a) ((int)(sizeof(a) / sizeof((a)[0])))
#define LK_RAND   4          /* Abstand zum Fensterrand */
#define LK_LUECKE 2          /* zwischen Knoepfen */
#define LK_TRENN  8          /* Breite eines Trenners */
#define LK_PAD    8          /* Innenabstand je Knopf (Text + PAD) */
#define LK_ZEILE  (WG_KNOPF_H + 2)
#define LK_H(zeilen) (LK_RAND - 1 + (zeilen) * LK_ZEILE + 2)   /* Leistenhoehe in Pixeln */

static inline int lk_len(const char* s) { int n = 0; while (s[n]) n++; return n; }
static inline int lk_breite(const lk_t* k) { return lk_len(k->text) * 8 + LK_PAD; }

/* Position des i-ten Knopfes (Trenner: nur x-Vorschub). Rueckgabe: Zeilenanzahl */
static inline int lk_layout(const lk_t* k, int n, int breite, int* xs, int* ys) {
    int x = LK_RAND, zeile = 0;
    for (int i = 0; i < n; i++) {
        if (!k[i].text) {
            x += LK_TRENN - LK_LUECKE;
            xs[i] = x; ys[i] = zeile;
            continue;
        }
        int w = lk_breite(&k[i]);
        if (x + w > breite - LK_RAND && x > LK_RAND) { x = LK_RAND; zeile++; }
        xs[i] = x; ys[i] = zeile;
        x += w + LK_LUECKE;
    }
    return zeile + 1;
}

static inline int leiste_hoehe(const lk_t* k, int n, int breite) {
    int xs[96], ys[96];
    if (n > 96) n = 96;
    return LK_H(lk_layout(k, n, breite, xs, ys));
}

/* dieselben Befehle in der Menueleiste; nur bei einer Aenderung (Text, eingerastet, ausgegraut) neu melden */
static inline void leiste_menue(int win, const lk_t* k, int n) {
    static uint32_t alt; static int alt_win = -1;
    static struct menue_eintrag m[72];
    if (n > 72) n = 72;
    uint32_t h = 2166136261u ^ (uint32_t)n;
    for (int i = 0; i < n; i++) {
        struct menue_eintrag* e = &m[i];
        int j = 0;
        if (k[i].text) while (k[i].text[j] && j < 31) { e->text[j] = k[i].text[j]; j++; }
        e->text[j] = 0;
        e->taste = k[i].taste; e->mod = k[i].mod;
        e->art = !k[i].text ? MENUE_TRENNER : (((!k[i].aktiv || k[i].aktiv()) ? MENUE_AKTIV : 0) | ((k[i].an && k[i].an()) ? MENUE_HAKEN : 0));
        for (int q = 0; q < j; q++) h = (h ^ (uint8_t)e->text[q]) * 16777619u;
        h = (h ^ (uint32_t)(e->art * 65536 + e->taste * 8 + e->mod)) * 16777619u;
    }
    if (h == alt && win == alt_win) return;
    alt = h; alt_win = win;
    win_menue(win, m, n);
}

static inline void leiste_zeichnen(int win, const lk_t* k, int n, int breite) {
    leiste_menue(win, k, n);
    int xs[96], ys[96];
    if (n > 96) n = 96;
    int z = lk_layout(k, n, breite, xs, ys);
    int h = LK_H(z);
    wg_fenster_setzen(win);
    gfx_fill_rect(win, 0, 0, breite, h, COLOR_GREY);
    for (int i = 0; i < n; i++) {
        if (!k[i].text) continue;
        int akt = k[i].aktiv ? k[i].aktiv() : 1;
        int an = k[i].an ? k[i].an() : 0;
        wg_knopf(xs[i], LK_RAND - 1 + ys[i] * LK_ZEILE, (uint32_t)lk_breite(&k[i]), WG_KNOPF_H, k[i].text, an, akt);
    }
    gfx_draw_line(win, 0, h - 1, breite - 1, h - 1, COLOR_DARK_GREY);
}

/* 1 = ein (aktiver) Knopf wurde getroffen; *c / *m bekommen die zugehoerige Taste */
static inline int leiste_klick(const lk_t* k, int n, int breite, int mx, int my, int* c, int* m) {
    int xs[96], ys[96];
    if (n > 96) n = 96;
    lk_layout(k, n, breite, xs, ys);
    for (int i = 0; i < n; i++) {
        if (!k[i].text) continue;
        if (wg_knopf_getroffen(xs[i], LK_RAND - 1 + ys[i] * LK_ZEILE, (uint32_t)lk_breite(&k[i]), WG_KNOPF_H, mx, my)) {
            if (k[i].aktiv && !k[i].aktiv()) return 0;
            *c = k[i].taste; *m = k[i].mod;
            return 1;
        }
    }
    return 0;
}

#endif
