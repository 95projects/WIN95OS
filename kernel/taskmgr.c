/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "richtlinien.h"
#include "taskmgr.h"
#include "sprache.h"
#include "wm.h"
#include "task.h"
#include "framebuffer.h"
#include "widgets.h"
#include "font.h"
#include "string.h"
#include "pmm.h"
#include "heap.h"

/*
 * Win95 Task-Manager
 *
 * Layout:
 *   ┌──────────────────────────────────┐
 *   │ Name          PID  Status   RAM  │
 *   │─────────────────────────────────-│
 *   │ kernel_main    0   Running   -   │
 *   │ idle           1   Ready     8K  │
 *   │ Notepad        2   Ready     8K  │
 *   │ ...                              │
 *   │                                  │
 *   │        [Task beenden]            │
 *   └──────────────────────────────────┘
 */

#define TASKMGR_MAX_VISIBLE 12
#define ROW_HEIGHT 16
#define HEADER_H   20
#define BUTTON_H   26

static int taskmgr_win_id = -1;
WM_ID_REG(taskmgr_win_id)
static int selected_task = -1;

/* Text direkt zeichnen */
static void tm_text(uint32_t x, uint32_t y, const char* text, uint32_t color) {
    text = tr(text);
    font_text_fb((int)x, (int)y, text, color, -1, 0, -1);
}

/* Zahl als String */
static void int_to_str(int val, char* buf) {
    if (val < 0) { *buf++ = '-'; val = -val; }
    if (val == 0) { *buf++ = '0'; *buf = 0; return; }

    char tmp[12];
    int pos = 0;
    while (val > 0) { tmp[pos++] = '0' + val % 10; val /= 10; }
    for (int i = pos - 1; i >= 0; i--) *buf++ = tmp[i];
    *buf = 0;
}

static const char* state_name(int state) {
    switch (state) {
        case 0: return "Free";
        case 1: return "Ready";
        case 2: return "Running";
        case 3: return "Blocked";
        case 4: return "Zombie";
        default: return "???";
    }
}

static void taskmgr_paint(int id, uint32_t x, uint32_t y,
                           uint32_t w, uint32_t h) {
    uint32_t fg = 0x00000000;
    uint32_t bg_sel = 0x00000080;  /* Blau für Selektion */
    uint32_t fg_sel = 0x00FFFFFF;

    /* Spaltenheader */
    fb_fill_rect(x, y, w, HEADER_H, 0x00C0C0C0);
    fb_draw_hline(x, y + HEADER_H - 1, w, 0x00808080);

    tm_text(x + 4, y + 2, "Name", fg);
    tm_text(x + 160, y + 2, "PID", fg);
    tm_text(x + 210, y + 2, "Status", fg);
    tm_text(x + 300, y + 2, "RAM", fg);

    /* Task-Liste */
    uint32_t list_y = y + HEADER_H;
    int row = 0;

    for (int i = 0; i < TASK_MAX && row < TASKMGR_MAX_VISIBLE; i++) {
        struct task* t = task_get_by_index(i);
        if (!t || t->state == TASK_STATE_FREE) continue;

        uint32_t ry = list_y + row * ROW_HEIGHT;
        uint32_t text_color = fg;

        /* Selektion */
        if (i == selected_task) {
            fb_fill_rect(x, ry, w, ROW_HEIGHT, bg_sel);
            text_color = fg_sel;
        }

        /* Name */
        tm_text(x + 4, ry + 1, t->name, text_color);

        /* PID */
        char pid_str[8];
        int_to_str(t->id, pid_str);
        tm_text(x + 160, ry + 1, pid_str, text_color);

        /* Status */
        tm_text(x + 210, ry + 1, state_name(t->state), text_color);

        /* RAM (Kernel-Stack-Größe als Schätzung) */
        if (t->kernel_stack_base) {
            tm_text(x + 300, ry + 1, "8 KB", text_color);
        } else {
            tm_text(x + 300, ry + 1, "-", text_color);
        }

        row++;
    }

    /* ─── "Task beenden" Button ─── */
    uint32_t btn_w = 120;
    uint32_t btn_h = BUTTON_H;
    uint32_t btn_x = x + (w - btn_w) / 2;
    uint32_t btn_y = y + h - btn_h - 4;

    wg_knopf((int32_t)btn_x, (int32_t)btn_y, btn_w, btn_h, "Task beenden", 0, 1);

    /* ─── Speicher-Info am unteren Rand ─── */
    uint32_t info_y = btn_y - 20;
    char mem_str[64];
    uint64_t free_mb = pmm_free_pages() * 4 / 1024;
    uint64_t total_mb = pmm_ram_pages() * 4 / 1024;

    char free_s[8], total_s[8];
    int_to_str((int)free_mb, free_s);
    int_to_str((int)total_mb, total_s);

    /* "Speicher: XXX / YYY MB" manuell zusammenbauen */
    int pos = 0;
    const char* prefix = "Speicher: ";
    while (*prefix) mem_str[pos++] = *prefix++;
    for (int i = 0; free_s[i]; i++) mem_str[pos++] = free_s[i];
    mem_str[pos++] = ' ';
    mem_str[pos++] = '/';
    mem_str[pos++] = ' ';
    for (int i = 0; total_s[i]; i++) mem_str[pos++] = total_s[i];
    const char* suffix = " MB frei";
    while (*suffix) mem_str[pos++] = *suffix++;
    mem_str[pos] = 0;

    tm_text(x + 4, info_y, mem_str, 0x00808080);
}

static void taskmgr_event(int id, int type, int p1, int p2) {
    switch (type) {
        case WM_EVENT_CLICK: {
            /* Welche Zeile angeklickt? */
            int32_t cx, cy;
            uint32_t cw, ch;
            wm_get_client_rect(id, &cx, &cy, &cw, &ch);

            /* Klick-Koordinaten sind fensterrelativ, die Zeichnung
             * beginnt erst hinter Rahmen und Titelleiste.
             * Frueher standen hier die geratenen Werte 24 und 5. */
            int32_t ox, oy;
            wm_client_offset(id, &ox, &oy);

            int local_y = p2 - oy - HEADER_H;

            /* "Task beenden" Button - dieselbe Rechnung wie beim Zeichnen (taskmgr_paint), in Client-Koordinaten.
             * Frueher: feste 24 Pixel statt des echten Versatzes (Menue- und Knopfleiste fehlten) und 8 statt 4 Pixel
             * Abstand zum Rand - der Klick traf nie, "Task beenden" tat nichts. */
            uint32_t btn_w = 120;
            int32_t btn_x = ((int32_t)cw - (int32_t)btn_w) / 2;
            int32_t btn_y = (int32_t)ch - BUTTON_H - 4;
            int32_t lx = p1 - ox, ly = p2 - oy;

            if (ly >= btn_y && ly < btn_y + BUTTON_H && lx >= btn_x && lx < btn_x + (int32_t)btn_w) {
                /* Kill! */
                if (selected_task > 1) {  /* Task 0 (kernel) und 1 (idle) schützen */
                    task_kill(selected_task);
                    selected_task = -1;
                }
                break;
            }

            /* Task-Zeile auswählen */
            if (local_y >= 0) {
                int clicked_row = local_y / ROW_HEIGHT;
                int row = 0;

                for (int i = 0; i < TASK_MAX; i++) {
                    extern struct task* task_get_by_index(int index);
                    struct task* t = task_get_by_index(i);
                    if (!t || t->state == 0) continue;

                    if (row == clicked_row) {
                        selected_task = i;
                        break;
                    }
                    row++;
                }
            }
            break;
        }

        case WM_EVENT_CLOSE:
            wm_destroy_window(id);
            taskmgr_win_id = -1;
            break;
    }
}

/* ── Menueleiste ── */
#define TM_AKTUALISIEREN 1
#define TM_SCHLIESSEN    2
#define TM_UEBER         3

static struct wm_menubar taskmgr_menu = {
    .menu_count = 3,
    .menus = {
        { .title = "Datei", .item_count = 1, .items = {
            { "Schliessen", TM_SCHLIESSEN, 1, 0 },
        }},
        { .title = "Ansicht", .item_count = 1, .items = {
            { "Aktualisieren", TM_AKTUALISIEREN, 1, 0 },
        }},
        { .title = "?", .item_count = 1, .items = {
            { "Ueber Task-Manager", TM_UEBER, 1, 0 },
        }}
    }
};

static void taskmgr_menu_click(int win_id, int item_id) {
    extern void programm_about_open(void);

    if (item_id == TM_SCHLIESSEN) {
        wm_destroy_window(win_id);
        taskmgr_win_id = -1;
    } else if (item_id == TM_AKTUALISIEREN) {
        wm_mark_dirty();
    } else if (item_id == TM_UEBER) {
        programm_about_open();
    }
}

void taskmgr_open(void) {
    if (!richtlinie_erlaubt(RL_KEIN_TASKMANAGER)) return;
    if (taskmgr_win_id >= 0) {
        wm_focus_window(taskmgr_win_id);
        return;
    }

    selected_task = -1;

    taskmgr_win_id = wm_create_window("Task-Manager", 100, 60, 380, 358, 0);
    if (taskmgr_win_id >= 0) {
        wm_set_menubar(taskmgr_win_id, &taskmgr_menu,
                       taskmgr_menu_click);
        wm_menubar_knoepfe(taskmgr_win_id, 1);
        wm_set_paint_callback(taskmgr_win_id, taskmgr_paint);
        wm_set_event_callback(taskmgr_win_id, taskmgr_event);
    }
}
