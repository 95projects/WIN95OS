/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * notepad.c — Win95OS Notepad als User-Programm
 *
 * Einfacher Texteditor mit Fenster: Schreibmarke, Markierung (dunkelblau), Pfeiltasten, Maus (Klick, Ziehen,
 * Doppelklick-Wort ueber die Maus-Flaeche nicht, Umschalt+Klick erweitert), Strg+A/C/X/V mit der systemweiten Zwischenablage.
 * Die Textbearbeitung steckt in kernel/textedit.c (mit dem Kernel-Notepad und WordPad gemeinsam).
 *
 * Kompilieren:
 *   gcc -ffreestanding -nostdlib -static -I../userlib -I../kernel \
 *       -o notepad.elf notepad.c ../userlib/w95lib.c ../kernel/textedit.c ../kernel/widgets.c ...
 */

#include "w95lib.h"
#include "../kernel/textedit.h"
#include "../kernel/widgets.h"

#define BUF_SIZE 8192
#define MAX_COLS 50
#define MAX_ROWS 16

static char text_buf[BUF_SIZE];
static int text_len = 0, cur = 0, anker = 0, wunsch = -1, erste = 0;
static int win_id = -1;

static struct te_zustand te(void) {
    struct te_zustand t = { text_buf, &text_len, BUF_SIZE, &cur, &anker, MAX_COLS, &wunsch };
    return t;
}

static void erste_nachfuehren(void) {
    int z, s; te_position(text_buf, text_len, MAX_COLS, cur, &z, &s);
    if (z < erste) erste = z;
    if (z >= erste + MAX_ROWS) erste = z - MAX_ROWS + 1;
}

/* Maus: Ctx unbenutzt; art 0 = Druck, 1 = Ziehen, 2 = Loslassen */
static void maus(int ctx, int art, int32_t mx, int32_t my) {
    (void)ctx;
    if (art == 2) return;
    struct te_zustand t = te();
    int zeile = (my < 0 ? 0 : my / 16) + erste, spalte = (mx + 4) / 8;
    te_maus(&t, zeile, spalte, art == 1 || (modifiers() & MOD_SHIFT));
}

static void redraw(void) {
    struct te_zustand t = te();
    int von = 0, bis = 0;
    int mk = te_markiert(&t, &von, &bis);
    /* Client-Bereich löschen */
    gfx_fill_rect(win_id, 0, 0, 410, 270, COLOR_WHITE);
    zeiger_bereich(0, 0, 410, 270, ZG_TEXT);
    wg_maus_flaeche(0, 0, 410, 270, maus, 0);

    int col = 0, row = 0;
    for (int i = 0; i <= text_len; i++) {
        if (i == cur && !mk && row >= erste && row < erste + MAX_ROWS)
            gfx_fill_rect(win_id, col * 8, (row - erste) * 16, 2, 16, COLOR_BLACK);
        if (i == text_len) break;
        if (text_buf[i] == '\n') {
            if (mk && i >= von && i < bis && row >= erste && row < erste + MAX_ROWS)
                gfx_fill_rect(win_id, col * 8, (row - erste) * 16, 4, 16, COLOR_NAVY);
            col = 0; row++;
            continue;
        }
        if (col >= MAX_COLS) { col = 0; row++; }
        if (row >= erste && row < erste + MAX_ROWS) {
            int m = mk && i >= von && i < bis;
            if (m) gfx_fill_rect(win_id, col * 8, (row - erste) * 16, 8, 16, COLOR_NAVY);
            char str[2] = { text_buf[i], 0 };
            gfx_draw_text(win_id, col * 8, (row - erste) * 16, str, m ? COLOR_WHITE : COLOR_BLACK);
        }
        col++;
    }
}

void _start(void) {
    w95_memset(text_buf, 0, BUF_SIZE);
    text_len = 0;

    win_id = win_create("Notepad", 80, 40, 420, 300);
    if (win_id < 0) {
        print("Notepad: Fenster konnte nicht erstellt werden\n");
        sys_exit();
    }
    {   static const struct menue_eintrag M[] = { { "Alles markieren", 'a', 1, MENUE_AKTIV }, { "Kopieren", 'c', 1, MENUE_AKTIV }, { "Ausschneiden", 'x', 1, MENUE_AKTIV }, { "Einfuegen", 'v', 1, MENUE_AKTIV } };
        win_menue(win_id, M, 4); }

    redraw();

    /* Event-Loop */
    struct event evt;
    while (1) {
        evt_wait(&evt);

        switch (evt.type) {
            case EVT_KEY: {
                struct te_zustand t = te();
                int m = (int)evt.param2;
                te_taste(&t, (int)evt.param1, (m & MOD_STRG) != 0, (m & MOD_SHIFT) != 0);
                erste_nachfuehren();
                redraw();
                break;
            }

            case EVT_CLICK:
            case EVT_MOVE:
                erste_nachfuehren();
                redraw();
                break;

            case EVT_CLOSE:
                win_destroy(win_id);
                sys_exit();
                break;

            case EVT_REDRAW:
                erste_nachfuehren();
                redraw();
                break;
        }
    }
}
