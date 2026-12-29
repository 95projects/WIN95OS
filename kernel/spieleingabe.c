/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2027 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "spieleingabe.h"
#include "wm.h"
#include "timer.h"
#include "mouse.h"

static uint8_t gehalten[32];
static int fang_fenster = -1;
static int sperre = -1;          /* vom System freigegeben: erst nach fangen=0 wieder fangbar */
static uint64_t fang_zuletzt;
static void freigeben(void) { if (fang_fenster >= 0) sperre = fang_fenster; fang_fenster = -1; }
static int32_t sum_dx, sum_dy;

void spiel_taste_merken(int key, int down) {
    int i = (key & 0x7F) | ((key & 0x100) ? 0x80 : 0);
    if (down) gehalten[i >> 3] |= (uint8_t)(1u << (i & 7));
    else      gehalten[i >> 3] &= (uint8_t)~(1u << (i & 7));
    if (down && (key == 0x01 || key == 0x15B || key == 0x15C)) freigeben();   /* Esc und Windows-Taste */
}

void spiel_tasten_vergessen(void) { for (int i = 0; i < 32; i++) gehalten[i] = 0; }

static int bedienbar(int win_id) {
    struct window* w = wm_get_window(win_id);
    return w && wm_fokus_fenster() == win_id && !(w->flags & WF_MINIMIZED) && wm_modal_aktiv() < 0;
}

int spiel_maus_gefangen(void) {
    if (fang_fenster < 0) return 0;
    if (timer_get_ticks() - fang_zuletzt > 100 || !bedienbar(fang_fenster)) { freigeben(); return 0; }
    return 1;
}

void spiel_maus_bewegung(int32_t dx, int32_t dy) { sum_dx += dx; sum_dy += dy; }

void spiel_eingabe_holen(int win_id, int fangen, struct spiel_eingabe* e) {
    int da = bedienbar(win_id);
    for (int i = 0; i < 32; i++) e->tasten[i] = da ? gehalten[i] : 0;
    e->maus = da ? (mouse_button_held(MOUSE_LEFT) ? 1 : 0) | (mouse_button_held(MOUSE_RIGHT) ? 2 : 0) : 0;
    e->fokus = da;
    if (!fangen && sperre == win_id) sperre = -1;
    if (fangen && da && sperre != win_id) {
        if (fang_fenster != win_id) {
            struct window* w = wm_get_window(win_id);       /* Zeiger in die Fenstermitte: Klicks bleiben im Spiel */
            mouse_zeiger_setzen(w->x + (int32_t)w->width / 2, w->y + (int32_t)w->height / 2);
            fang_fenster = win_id; sum_dx = sum_dy = 0;
        }
        fang_zuletzt = timer_get_ticks();
    } else if (fang_fenster == win_id) fang_fenster = -1;
    e->gefangen = fang_fenster == win_id;
    e->dx = e->gefangen ? sum_dx : 0; e->dy = e->gefangen ? sum_dy : 0;
    sum_dx = sum_dy = 0;
}
