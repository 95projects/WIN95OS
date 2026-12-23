/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Test: /dev/fb0 + /dev/input/event0 (Fenster "Linux-Anzeige") */
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <stdint.h>
#include <sys/mman.h>
#include <sys/ioctl.h>
#include <linux/fb.h>
#include <linux/input.h>
#include <poll.h>
int main(void) {
    int fb = open("/dev/fb0", O_RDWR);
    if (fb < 0) { puts("fb0: open fehlt"); return 1; }
    struct fb_var_screeninfo v; struct fb_fix_screeninfo fx;
    if (ioctl(fb, FBIOGET_VSCREENINFO, &v) || ioctl(fb, FBIOGET_FSCREENINFO, &fx)) { puts("ioctl fehlt"); return 1; }
    printf("fb: %ux%u bpp %u pitch %u len %u\n", v.xres, v.yres, v.bits_per_pixel, fx.line_length, fx.smem_len);
    uint32_t* m = mmap(0, fx.smem_len, PROT_READ | PROT_WRITE, MAP_SHARED, fb, 0);
    if (m == MAP_FAILED) { puts("mmap fehlt"); return 1; }
    for (unsigned y = 0; y < v.yres; y++) for (unsigned x = 0; x < v.xres; x++) m[y * (fx.line_length / 4) + x] = ((x * 255 / v.xres) << 16) | ((y * 255 / v.yres) << 8) | 0x60;
    int ev = open("/dev/input/event0", O_RDONLY | O_NONBLOCK);
    if (ev < 0) { puts("event0 fehlt"); return 1; }
    char nm[64] = ""; ioctl(ev, EVIOCGNAME(sizeof nm), nm); printf("evdev: %s\n", nm);
    puts("Maus im Fenster bewegen, Tasten tippen, q beendet");
    int mx = 100, my = 100, nk = 0, nm_ = 0, nb = 0;
    for (;;) {
        struct pollfd p = { ev, POLLIN, 0 };
        if (poll(&p, 1, 1000) <= 0) continue;
        struct input_event e;
        while (read(ev, &e, sizeof e) == sizeof e) {
            if (e.type == EV_ABS && e.code == ABS_X) mx = e.value, nm_++;
            if (e.type == EV_ABS && e.code == ABS_Y) my = e.value;
            if (e.type == EV_KEY && e.code >= 0x110 && e.code <= 0x112) { nb++; printf("taste %x %d\n", e.code, e.value); }
            if (e.type == EV_KEY && e.code < 0x100 && e.value == 1) { nk++; printf("key %d\n", e.code); if (e.code == KEY_Q) { printf("ende: tasten %d maus %d knoepfe %d\n", nk, nm_, nb); return 0; } }
            if (e.type == EV_SYN) for (int dy = -4; dy <= 4; dy++) for (int dx = -4; dx <= 4; dx++) { int x = mx + dx, y = my + dy; if (x >= 0 && y >= 0 && x < (int)v.xres && y < (int)v.yres) m[y * (fx.line_length / 4) + x] = 0xFFFFFF; }
        }
    }
}
