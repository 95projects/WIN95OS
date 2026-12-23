/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * hello.c — Win95OS Beispiel-Programm
 *
 * Erstellt ein Fenster und zeigt "Hallo Win95OS!" an.
 * Wartet auf Schließen-Event.
 *
 * Kompilieren:
 *   gcc -ffreestanding -nostdlib -static -I../userlib \
 *       -o hello.elf hello.c ../userlib/w95lib.c
 */

#include "w95lib.h"

void _start(void) {
    /* Fenster erstellen */
    int win = win_create("Hallo!", 150, 100, 300, 200);

    if (win < 0) {
        print("Fehler: Fenster konnte nicht erstellt werden!\n");
        sys_exit();
    }

    /* Inhalt zeichnen */
    gfx_fill_rect(win, 0, 0, 290, 170, COLOR_WHITE);
    gfx_draw_text(win, 20, 20, "Hallo Win95OS!", COLOR_BLACK);
    gfx_draw_text(win, 20, 44, "Dies ist ein User-Programm", COLOR_DARK_GREY);
    gfx_draw_text(win, 20, 62, "das ausserhalb des Kernels", COLOR_DARK_GREY);
    gfx_draw_text(win, 20, 80, "laeuft!", COLOR_DARK_GREY);

    /* PID anzeigen */
    gfx_draw_text(win, 20, 110, "Meine PID: ", COLOR_BLACK);

    /* OK-Button zeichnen */
    gfx_fill_rect(win, 100, 135, 80, 25, COLOR_GREY);
    gfx_draw_bevel(win, 100, 135, 80, 25, 1);
    gfx_draw_text(win, 125, 139, "OK", COLOR_BLACK);

    /* Event-Loop */
    struct event evt;
    while (1) {
        evt_wait(&evt);

        if (evt.type == EVT_CLOSE) {
            break;
        }

        if (evt.type == EVT_CLICK) {
            /* OK-Button geklickt? */
            int cx = evt.param1;
            int cy = evt.param2;
            if (cx >= 100 && cx < 180 && cy >= 135 && cy < 160) {
                break;
            }
        }

        if (evt.type == EVT_REDRAW) {
            /* Neuzeichnen */
            gfx_fill_rect(win, 0, 0, 290, 170, COLOR_WHITE);
            gfx_draw_text(win, 20, 20, "Hallo Win95OS!", COLOR_BLACK);
            gfx_draw_text(win, 20, 44, "Dies ist ein User-Programm", COLOR_DARK_GREY);
            gfx_fill_rect(win, 100, 135, 80, 25, COLOR_GREY);
            gfx_draw_bevel(win, 100, 135, 80, 25, 1);
            gfx_draw_text(win, 125, 139, "OK", COLOR_BLACK);
        }
    }

    win_destroy(win);
    sys_exit();
}
