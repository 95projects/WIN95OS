/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * rechner.c — Win95OS Taschenrechner als User-Programm
 *
 * Klickbare Buttons, Grundrechenarten.
 *
 * Kompilieren:
 *   gcc -ffreestanding -nostdlib -static -I../userlib \
 *       -o rechner.elf rechner.c ../userlib/w95lib.c
 */

#include "w95lib.h"

static int win_id = -1;
static char display[32] = "0";
static int64_t value = 0;
static int64_t operand = 0;
static char operator = 0;
static int new_input = 1;

static void draw_display(void) {
    gfx_fill_rect(win_id, 4, 4, 172, 24, COLOR_WHITE);
    gfx_draw_bevel(win_id, 4, 4, 172, 24, 0);  /* Sunken */

    /* Zahl rechtsbündig */
    int len = w95_strlen(display);
    gfx_draw_text(win_id, 170 - len * 8, 8, display, COLOR_BLACK);
}

static void draw_buttons(void) {
    const char* labels[] = {
        "7", "8", "9", "/",
        "4", "5", "6", "*",
        "1", "2", "3", "-",
        "C", "0", "=", "+",
    };

    int btn_w = 38;
    int btn_h = 28;

    for (int row = 0; row < 4; row++) {
        for (int col = 0; col < 4; col++) {
            int bx = 4 + col * (btn_w + 4);
            int by = 34 + row * (btn_h + 4);

            gfx_fill_rect(win_id, bx, by, btn_w, btn_h, COLOR_GREY);
            gfx_draw_bevel(win_id, bx, by, btn_w, btn_h, 1);

            int idx = row * 4 + col;
            gfx_draw_text(win_id, bx + (btn_w - 8) / 2,
                          by + (btn_h - 16) / 2,
                          labels[idx], COLOR_BLACK);
        }
    }
}

static void process_input(char c) {
    if (c >= '0' && c <= '9') {
        if (new_input) {
            display[0] = c;
            display[1] = 0;
            new_input = 0;
        } else {
            int len = w95_strlen(display);
            if (len < 15) {
                display[len] = c;
                display[len + 1] = 0;
            }
        }
        /* String zu Zahl */
        value = 0;
        for (int i = 0; display[i]; i++) {
            value = value * 10 + (display[i] - '0');
        }
    } else if (c == '+' || c == '-' || c == '*' || c == '/') {
        operand = value;
        operator = c;
        new_input = 1;
    } else if (c == '=' || c == '\n') {
        if (operator) {
            switch (operator) {
                case '+': value = operand + value; break;
                case '-': value = operand - value; break;
                case '*': value = operand * value; break;
                case '/': if (value != 0) value = operand / value; break;
            }
            operator = 0;

            /* Zahl zu String */
            int64_t v = value;
            int neg = 0;
            if (v < 0) { neg = 1; v = -v; }
            int pos = 0;
            char tmp[20];
            if (v == 0) { tmp[pos++] = '0'; }
            while (v > 0) { tmp[pos++] = '0' + (v % 10); v /= 10; }
            if (neg) tmp[pos++] = '-';

            for (int i = 0; i < pos; i++) {
                display[i] = tmp[pos - 1 - i];
            }
            display[pos] = 0;
            new_input = 1;
        }
    } else if (c == 'C' || c == 'c') {
        value = 0;
        operand = 0;
        operator = 0;
        display[0] = '0';
        display[1] = 0;
        new_input = 1;
    }
}

static void redraw(void) {
    gfx_fill_rect(win_id, 0, 0, 180, 170, COLOR_GREY);
    draw_display();
    draw_buttons();
}

void _start(void) {
    value = 0;
    operand = 0;
    operator = 0;
    display[0] = '0';
    display[1] = 0;
    new_input = 1;

    win_id = win_create("Rechner", 200, 100, 190, 200);
    if (win_id < 0) {
        print("Rechner: Fehler\n");
        sys_exit();
    }
    {   static const struct menue_eintrag M[] = { { "Loeschen", 'c', 0, MENUE_AKTIV } };
        win_menue(win_id, M, 1); }

    redraw();

    struct event evt;
    while (1) {
        evt_wait(&evt);

        switch (evt.type) {
            case EVT_KEY:
                process_input((char)evt.param1);
                draw_display();
                break;

            case EVT_CLICK: {
                /* Welcher Button? */
                int mx = evt.param1 - 5;
                int my = evt.param2 - 34;
                int btn_w = 38;
                int btn_h = 28;

                if (mx >= 0 && my >= 0) {
                    int col = mx / (btn_w + 4);
                    int row = my / (btn_h + 4);

                    if (col >= 0 && col < 4 && row >= 0 && row < 4) {
                        const char keys[] = "789/456*123-C0=+";
                        process_input(keys[row * 4 + col]);
                        draw_display();
                    }
                }
                break;
            }

            case EVT_CLOSE:
                win_destroy(win_id);
                sys_exit();
                break;

            case EVT_REDRAW:
                redraw();
                break;
        }
    }
}
