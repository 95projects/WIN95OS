/* SPDX-License-Identifier: MPL-2.0
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Test-Client fuer wlkomp: Fenster mit Farbverlauf, meldet Zeiger-/Tastenereignisse. q beendet. */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <stdint.h>
#include <sys/mman.h>
#include <wayland-client.h>
#include "xdg-shell-client.h"
static struct wl_compositor* comp; static struct wl_shm* shm; static struct xdg_wm_base* wm; static struct wl_seat* seat;
static struct wl_surface* sf; static struct xdg_surface* xs; static struct wl_buffer* buf; static int W = 320, H = 200, fertig, konf, nptr, nkey, nclk, frames;
static void reg(void* d, struct wl_registry* r, uint32_t n, const char* i, uint32_t v) {
    (void)d;
    if (!strcmp(i, "wl_compositor")) comp = wl_registry_bind(r, n, &wl_compositor_interface, 4);
    else if (!strcmp(i, "wl_shm")) shm = wl_registry_bind(r, n, &wl_shm_interface, 1);
    else if (!strcmp(i, "xdg_wm_base")) wm = wl_registry_bind(r, n, &xdg_wm_base_interface, 2);
    else if (!strcmp(i, "wl_seat")) seat = wl_registry_bind(r, n, &wl_seat_interface, v < 5 ? v : 5);
}
static void reg_weg(void* d, struct wl_registry* r, uint32_t n) { (void)d; (void)r; (void)n; }
static const struct wl_registry_listener rl = { reg, reg_weg };
static void wmping(void* d, struct xdg_wm_base* b, uint32_t s) { (void)d; xdg_wm_base_pong(b, s); }
static const struct xdg_wm_base_listener wml = { wmping };
static void zeichnen(int farbe) {
    int fd = memfd_create("shm", 0); size_t n = (size_t)W * H * 4; ftruncate(fd, n);
    uint32_t* p = mmap(0, n, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) p[y * W + x] = 0xFF000000u | ((x * 255 / W) << (farbe ? 8 : 16)) | ((y * 255 / H) << (farbe ? 0 : 8)) | 0x40;
    struct wl_shm_pool* pool = wl_shm_create_pool(shm, fd, (int)n);
    buf = wl_shm_pool_create_buffer(pool, 0, W, H, W * 4, WL_SHM_FORMAT_XRGB8888);
    wl_shm_pool_destroy(pool); close(fd); munmap(p, n);
    wl_surface_attach(sf, buf, 0, 0); wl_surface_damage(sf, 0, 0, W, H); wl_surface_commit(sf);
}
static void xsconf(void* d, struct xdg_surface* x, uint32_t s) { (void)d; xdg_surface_ack_configure(x, s); if (!konf) { konf = 1; zeichnen(0); } }
static const struct xdg_surface_listener xsl = { xsconf };
static void tlconf(void* d, struct xdg_toplevel* t, int32_t w, int32_t h, struct wl_array* s) { (void)d; (void)t; (void)s; printf("toplevel.configure %dx%d\n", w, h); }
static void tlclose(void* d, struct xdg_toplevel* t) { (void)d; (void)t; puts("close"); fertig = 1; }
static const struct xdg_toplevel_listener tll = { tlconf, tlclose, 0, 0 };
static void p_enter(void* d, struct wl_pointer* p, uint32_t s, struct wl_surface* f, wl_fixed_t x, wl_fixed_t y) { (void)d; (void)p; (void)s; (void)f; printf("pointer.enter %d,%d\n", wl_fixed_to_int(x), wl_fixed_to_int(y)); }
static void p_leave(void* d, struct wl_pointer* p, uint32_t s, struct wl_surface* f) { (void)d; (void)p; (void)s; (void)f; puts("pointer.leave"); }
static void p_motion(void* d, struct wl_pointer* p, uint32_t t, wl_fixed_t x, wl_fixed_t y) { (void)d; (void)p; (void)t; (void)x; (void)y; nptr++; }
static void p_button(void* d, struct wl_pointer* p, uint32_t s, uint32_t t, uint32_t b, uint32_t st) { (void)d; (void)p; (void)s; (void)t; nclk++; printf("pointer.button %x %u\n", b, st); if (st == 1) { zeichnen(nclk & 1); } }
static void p_axis(void* d, struct wl_pointer* p, uint32_t t, uint32_t a, wl_fixed_t v) { (void)d; (void)p; (void)t; (void)a; printf("axis %d\n", wl_fixed_to_int(v)); }
static void p_frame(void* d, struct wl_pointer* p) { (void)d; (void)p; }
static void p_ast(void* d, struct wl_pointer* p, uint32_t a) { (void)d; (void)p; (void)a; }
static void p_ast2(void* d, struct wl_pointer* p, uint32_t a, uint32_t t) { (void)d; (void)p; (void)a; (void)t; }
static void p_adis(void* d, struct wl_pointer* p, uint32_t a, int32_t t) { (void)d; (void)p; (void)a; (void)t; }
static const struct wl_pointer_listener pl = { p_enter, p_leave, p_motion, p_button, p_axis, p_frame, p_ast, p_ast2, p_adis };
static void k_keymap(void* d, struct wl_keyboard* k, uint32_t f, int32_t fd, uint32_t sz) { (void)d; (void)k; printf("keyboard.keymap fmt %u size %u\n", f, sz); close(fd); }
static void k_enter(void* d, struct wl_keyboard* k, uint32_t s, struct wl_surface* f, struct wl_array* a) { (void)d; (void)k; (void)s; (void)f; (void)a; puts("keyboard.enter"); }
static void k_leave(void* d, struct wl_keyboard* k, uint32_t s, struct wl_surface* f) { (void)d; (void)k; (void)s; (void)f; }
static void k_key(void* d, struct wl_keyboard* k, uint32_t s, uint32_t t, uint32_t key, uint32_t st) { (void)d; (void)k; (void)s; (void)t; if (st) { nkey++; printf("key %u\n", key); if (key == 16) fertig = 1; } }
static void k_mod(void* d, struct wl_keyboard* k, uint32_t s, uint32_t a, uint32_t b, uint32_t c, uint32_t g) { (void)d; (void)k; (void)s; (void)b; (void)c; (void)g; printf("mods %x\n", a); }
static void k_rep(void* d, struct wl_keyboard* k, int32_t r, int32_t dl) { (void)d; (void)k; (void)r; (void)dl; }
static const struct wl_keyboard_listener kl = { k_keymap, k_enter, k_leave, k_key, k_mod, k_rep };
static void s_cap(void* d, struct wl_seat* s, uint32_t c) {
    (void)d;
    if (c & WL_SEAT_CAPABILITY_POINTER) wl_pointer_add_listener(wl_seat_get_pointer(s), &pl, 0);
    if (c & WL_SEAT_CAPABILITY_KEYBOARD) wl_keyboard_add_listener(wl_seat_get_keyboard(s), &kl, 0);
}
static void s_name(void* d, struct wl_seat* s, const char* n) { (void)d; (void)s; (void)n; }
static const struct wl_seat_listener sl = { s_cap, s_name };
int main(void) {
    struct wl_display* d = wl_display_connect(0);
    if (!d) { puts("client: keine Verbindung"); return 1; }
    struct wl_registry* r = wl_display_get_registry(d); wl_registry_add_listener(r, &rl, 0);
    wl_display_roundtrip(d);
    if (!comp || !shm || !wm || !seat) { puts("client: Globals fehlen"); return 1; }
    xdg_wm_base_add_listener(wm, &wml, 0); wl_seat_add_listener(seat, &sl, 0);
    sf = wl_compositor_create_surface(comp); xs = xdg_wm_base_get_xdg_surface(wm, sf); xdg_surface_add_listener(xs, &xsl, 0);
    struct xdg_toplevel* t = xdg_surface_get_toplevel(xs); xdg_toplevel_add_listener(t, &tll, 0); xdg_toplevel_set_title(t, "Test");
    wl_surface_commit(sf);
    while (!fertig && wl_display_dispatch(d) >= 0) { }
    printf("client ende: zeiger %d knoepfe %d tasten %d\n", nptr, nclk, nkey);
    return 0;
}
