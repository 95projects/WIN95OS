/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef FRAMEBUFFER_H
#define FRAMEBUFFER_H

#include <stdint.h>

/*
 * Schlanke Framebuffer-Deklarationen für Userspace (Ring 3).
 *
 * Derselbe Dateiname wie kernel/framebuffer.h — überdeckt sie
 * absichtlich, wenn ein Userspace-Programm (über -Iuserlib VOR
 * -Ikernel) kompiliert wird. widgets.c #included "framebuffer.h"
 * und bekommt dadurch, ohne selbst geaendert werden zu muessen,
 * automatisch diese Version statt der Kernel-Version.
 *
 * Nur die sechs Funktionen, die widgets.c wirklich aufruft — nicht
 * fb_init()/fb_get_base() usw., die fuer ein Ring-3-Programm ohnehin
 * keinen Sinn ergeben (kein direkter Framebuffer-Zugriff moeglich).
 * Implementiert in framebuffer_user.c ueber die gfx_*-Syscalls.
 */

void fb_put_pixel(uint32_t x, uint32_t y, uint32_t color);
void fb_fill_rect(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t color);
void fb_draw_hline(uint32_t x, uint32_t y, uint32_t w, uint32_t color);
void fb_draw_vline(uint32_t x, uint32_t y, uint32_t h, uint32_t color);
void fb_draw_bevel_raised(uint32_t x, uint32_t y, uint32_t w, uint32_t h);
void fb_draw_bevel_sunken(uint32_t x, uint32_t y, uint32_t w, uint32_t h);

#endif /* FRAMEBUFFER_H */
