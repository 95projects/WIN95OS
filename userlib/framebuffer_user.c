/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "framebuffer.h"
#include "framebuffer_user.h"
#include "w95lib.h"

/*
 * Framebuffer-Kompatibilitätsschicht für Userspace — siehe
 * framebuffer_user.h für die Begründung.
 */

static int aktuelles_fenster = -1;

void wg_fenster_setzen(int win_id) {
    aktuelles_fenster = win_id;
}

void fb_put_pixel(uint32_t x, uint32_t y, uint32_t color) {
    gfx_put_pixel(aktuelles_fenster, (int)x, (int)y, color);
}

void fb_fill_rect(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t color) {
    gfx_fill_rect(aktuelles_fenster, (int)x, (int)y, (int)w, (int)h, color);
}

void fb_draw_hline(uint32_t x, uint32_t y, uint32_t w, uint32_t color) {
    if (w == 0) return;
    gfx_draw_line(aktuelles_fenster, (int)x, (int)y,
                 (int)(x + w - 1), (int)y, color);
}

void fb_draw_vline(uint32_t x, uint32_t y, uint32_t h, uint32_t color) {
    if (h == 0) return;
    gfx_draw_line(aktuelles_fenster, (int)x, (int)y,
                 (int)x, (int)(y + h - 1), color);
}

void fb_draw_bevel_raised(uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    gfx_draw_bevel(aktuelles_fenster, (int)x, (int)y, (int)w, (int)h, 1);
}

void fb_draw_bevel_sunken(uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    gfx_draw_bevel(aktuelles_fenster, (int)x, (int)y, (int)w, (int)h, 0);
}
