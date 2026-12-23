/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Attrappen der Win95OS-Programm-API fuer tools/kmd_uitest.c (nur am PC) */
#ifndef W95LIB_H
#define W95LIB_H
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#define EVT_KEY 1
#define EVT_CLICK 2
#define EVT_CLOSE 3
#define EVT_REDRAW 6
#define EVT_RKLICK 7
#define EVT_MOVE 8
#define EVT_SCROLL 9
#define KEY_HOCH 0x1C
#define KEY_RUNTER 0x1D
#define KEY_LINKS 0x1E
#define KEY_RECHTS 0x1F
#define KEY_POS1 1
#define MOD_STRG 1
#define MOD_SHIFT 2
#define COLOR_BLACK 0
#define COLOR_WHITE 0xFFFFFF
#define COLOR_GREY 0xC0C0C0
#define COLOR_DARK_GREY 0x808080
struct event { uint32_t type, window_id; int32_t param1, param2; };
extern uint32_t FB[1024 * 768];
extern uint64_t g_ticks; extern int g_held;
static inline int evt_poll(struct event* e) { (void)e; return 0; }
static inline uint64_t sys_get_ticks(void) { return g_ticks; }
static inline void sys_sleep(uint64_t ms) { (void)ms; }
static inline void sys_exit(void) { exit(0); }
static inline int win_create(const char* t, int x, int y, int w, int h) { (void)t; (void)x; (void)y; (void)w; (void)h; return 1; }
static inline void win_destroy(int w) { (void)w; }
static inline void win_capture_rightclick(int w) { (void)w; }
static inline int mouse_left_held(void) { return g_held; }
static inline void* sys_alloc(uint64_t pages) { return calloc(pages, 4096); }
static inline void gfx_blit(int win, int x, int y, int w, int h, const uint32_t* p) {
    (void)win; for (int j = 0; j < h; j++) for (int i = 0; i < w; i++) if ((unsigned)(x + i) < 1024 && (unsigned)(y + j) < 768) FB[(y + j) * 1024 + x + i] = p[j * w + i];
}
static inline void gfx_fill_rect(int win, int x, int y, int w, int h, uint32_t c) {
    (void)win; for (int j = 0; j < h; j++) for (int i = 0; i < w; i++) if ((unsigned)(x + i) < 1024 && (unsigned)(y + j) < 768) FB[(y + j) * 1024 + x + i] = c;
}
static inline void gfx_draw_rect(int win, int x, int y, int w, int h, uint32_t c) { gfx_fill_rect(win, x, y, w, 1, c); gfx_fill_rect(win, x, y + h - 1, w, 1, c); gfx_fill_rect(win, x, y, 1, h, c); gfx_fill_rect(win, x + w - 1, y, 1, h, c); }
static inline void gfx_draw_bevel(int win, int x, int y, int w, int h, int r) { gfx_draw_rect(win, x, y, w, h, r ? 0xFFFFFF : 0x404040); }
static inline void gfx_draw_line(int win, int x1, int y1, int x2, int y2, uint32_t c) { (void)x2; (void)y2; gfx_fill_rect(win, x1, y1, 1, 1, c); }
void gfx_draw_text(int win, int x, int y, const char* t, uint32_t c);   /* im Test: Textlog */
static inline int w95_strlen(const char* s) { int n = 0; while (s[n]) n++; return n; }
#endif
