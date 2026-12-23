/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * widgettest.c — Beweis, dass kernel/widgets.c unveraendert auch in
 * Userspace-Programmen (Ring 3) funktioniert.
 *
 * Zaehlt einfach hoch, jeder Klick auf den Knopf zaehlt einen weiter
 * — wenig, aber genug, um wg_knopf() (Zeichnen UND Treffer-Test) und
 * die Ereignisschleife gemeinsam zu beweisen. Dient als Vorlage fuer
 * Minesweeper/Solitaire (Phase 7): dort einfach wg_haekchen()/
 * wg_liste()/wg_textfeld() usw. genauso einbinden.
 *
 * Kompilieren:
 *   gcc ... -o widgettest.elf widgettest.c \
 *       ../userlib/w95lib.c ../userlib/framebuffer_user.c \
 *       ../kernel/widgets.c ../kernel/font.c
 *   (macht das Makefile automatisch fuer jede Datei in userprog/)
 */

#include "w95lib.h"
#include "widgets.h"

static int win_id = -1;
static int zaehler = 0;

static void neu_zeichnen(void) {
    /* wg_fenster_setzen() einmal pro Zeichenvorgang — die
     * Kompatibilitätsschicht (framebuffer_user.c) muss wissen,
     * fuer welches Fenster die naechsten fb_*-Aufrufe (die
     * widgets.c intern nutzt) via Syscall gemeint sind. */
    wg_fenster_setzen(win_id);

    gfx_fill_rect(win_id, 0, 0, 200, 100, COLOR_GREY);

    char text[32];
    int pos = 0;
    const char* praefix = "Klicks: ";
    int i = 0;
    while (praefix[i]) text[pos++] = praefix[i++];
    /* Kleine Zahl, keine eigene itoa-Funktion noetig */
    if (zaehler == 0) {
        text[pos++] = '0';
    } else {
        char ziffern[8];
        int n = 0;
        int z = zaehler;
        while (z > 0) { ziffern[n++] = (char)('0' + (z % 10)); z /= 10; }
        while (n > 0) text[pos++] = ziffern[--n];
    }
    text[pos] = 0;

    gfx_draw_text(win_id, 12, 12, text, COLOR_BLACK);

    /* Dasselbe wg_knopf() wie jedes Kernel-Programm auch benutzt —
     * unveraendert, keine eigene Userspace-Version noetig. */
    wg_knopf(12, 40, 80, WG_KNOPF_H, "Zaehlen", 0, 1);
}

void _start(void) {
    win_id = win_create("Widget-Test", 100, 100, 220, 140);
    if (win_id < 0) {
        sys_exit();
        return;
    }

    neu_zeichnen();

    struct event evt;
    int laeuft = 1;

    while (laeuft) {
        evt_wait(&evt);

        if (evt.type == EVT_CLOSE) {
            laeuft = 0;
        } else if (evt.type == EVT_CLICK) {
            if (wg_knopf_getroffen(12, 40, 80, WG_KNOPF_H,
                                   evt.param1, evt.param2)) {
                zaehler++;
            }
            neu_zeichnen();
        } else if (evt.type == EVT_REDRAW) {
            neu_zeichnen();
        }
    }

    win_destroy(win_id);
    sys_exit();
}
