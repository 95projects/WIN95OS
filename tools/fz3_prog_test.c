/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* PC-Lauftest des Programms fahrzeug.c mit Ersatz-Systemaufrufen: schreibt Bilder (/tmp/fzp_*.ppm), prueft nur grob.
 * gcc -O2 -w -I userlib -I kernel -o /tmp/fzp tools/fz3_prog_test.c kernel/font.c -lm && /tmp/fzp */
#include <unistd.h>
#include <fcntl.h>
int dprintf(int, const char*, ...);
#define printf(...) dprintf(1, __VA_ARGS__)
#include <stdlib.h>
#include <string.h>
#define _start prog_start
#include "../userprog/fahrzeug.c"
#undef _start
#include "../kernel/widgets.h"
#include "../kernel/font.h"
#define SW 600
#define SH 640
static uint32_t scr[SW * SH];
static uint64_t ticks = 1000; static int frame = 0;
void sys_exit(void) { printf("sys_exit\n"); exit(0); }
static void ppm(const char* n);
void sys_sleep(uint64_t ms) { ticks += 2; frame++; static const int F[] = { 25, 55, 150, 250, 320, 420, 600, 690, 780, 1000, 1390 }; for (int i = 0; i < 11; i++) if (frame == F[i]) { char n[] = "/tmp/fzp_00.ppm"; n[9] = (char)(48 + i / 10); n[10] = (char)(48 + i % 10); ppm(n); } }
uint64_t sys_get_ticks(void) { return ticks; }
int win_create(const char* t, int x, int y, int w, int h) { printf("win %s %dx%d LH=%d\n", t, w, h, LH); return 1; }
void win_capture_rightclick(int w) {}
void win_destroy(int w) {}
void* sys_alloc(uint64_t pages) { return calloc(pages, 4096); }
int mouse_left_held(void) { return 0; }
#include <dirent.h>
#include <fcntl.h>
#include <unistd.h>
static DIR* t_dir;
int dir_open(const char* p) { t_dir = opendir("paket/mod"); return t_dir ? 1 : -1; }
int dir_read(int h, struct dir_eintrag* e) { struct dirent* d = readdir(t_dir); if (!d) return -1; strcpy(e->name, d->d_name); e->attribute = d->d_type == DT_DIR ? 0x10 : 0; return 0; }
void dir_close(int h) { closedir(t_dir); }
int programm_ordner(char* buf, int max) { strcpy(buf, "C:\\X"); return 4; }
int file_open(const char* p) { const char* b = strrchr(p, '\\'); char q[200]; strcpy(q, "paket/mod/"); strcat(q, b ? b + 1 : p); return open(q, O_RDONLY); }
int file_create(const char* p) { return -1; }
int file_read(int fd, void* b, size_t n) { return read(fd, b, n); }
int file_write(int fd, const void* b, size_t n) { return 0; }
void file_close(int fd) { close(fd); }
size_t w95_strlen(const char* s) { return strlen(s); }
void gfx_blit(int w, int x, int y, int bw, int bh, const uint32_t* p) { for (int j = 0; j < bh; j++) memcpy(scr + (y + j) * SW + x, p + j * bw, bw * 4); }
void gfx_fill_rect(int w, int x, int y, int bw, int bh, uint32_t c) { for (int j = 0; j < bh; j++) for (int i = 0; i < bw; i++) if (x + i >= 0 && x + i < SW && y + j >= 0 && y + j < SH) scr[(y + j) * SW + x + i] = c; }
void gfx_draw_rect(int w, int x, int y, int bw, int bh, uint32_t c) { gfx_fill_rect(w, x, y, bw, 1, c); gfx_fill_rect(w, x, y + bh - 1, bw, 1, c); gfx_fill_rect(w, x, y, 1, bh, c); gfx_fill_rect(w, x + bw - 1, y, 1, bh, c); }
void gfx_draw_bevel(int w, int x, int y, int bw, int bh, int r) { gfx_draw_rect(w, x, y, bw, bh, r ? 0xFFFFFF : 0x404040); }
void gfx_draw_text(int w, int x, int y, const char* t, uint32_t c) {
    for (; *t; t++, x += 8) { const uint8_t* g = font_get_glyph(*t); if (!g) continue;
        for (int j = 0; j < 16; j++) for (int i = 0; i < 8; i++) if (g[j] & (0x80 >> i)) { int X = x + i, Y = y + j; if (X >= 0 && X < SW && Y >= 0 && Y < SH) scr[Y * SW + X] = c; } }
}
void wg_fenster_setzen(int w) {}
void wg_knopf(int x, int y, uint32_t w, uint32_t h, const char* t, int an, int akt) { gfx_fill_rect(1, x, y, w, h, an ? 0x808080 : 0xC0C0C0); gfx_draw_rect(1, x, y, w, h, 0); gfx_draw_text(1, x + 4, y + 3, t, akt ? 0 : 0x808080); }
int wg_knopf_getroffen(int x, int y, uint32_t w, uint32_t h, int mx, int my) { return mx >= x && mx < x + (int)w && my >= y && my < y + (int)h; }
typedef struct { int f, t, p1, p2; } ev_t;
static ev_t skript[] = {
    { 30, EVT_KEY, KEY_RECHTS, 0 }, { 40, EVT_KEY, 13, 0 },                         /* Pickup, Start */
    { 60, EVT_KEY, KEY_HOCH, 0 }, { 62, EVT_KEY, KEY_HOCH, 0 },
    { 200, EVT_KEY, KEY_LINKS, 0 }, { 205, EVT_KEY, KEY_LINKS, 0 }, { 260, EVT_KEY, 'c', 0 }, { 330, EVT_KEY, 'g', 0 },
    { 400, EVT_KEY, ' ', 0 }, { 700, EVT_KEY, 'i', 0 },
    { 760, EVT_KEY, 'i', 0 }, { 770, EVT_KEY, 'm', 0 }, { 805, EVT_KEY, '2', 0 },
    { 810, EVT_KEY, KEY_HOCH, 0 }, { 812, EVT_KEY, KEY_HOCH, 0 }, { 1400, EVT_CLOSE, 0, 0 },
};
static int si = 0;
int evt_poll(struct event* e) {
    if (si < (int)(sizeof skript / sizeof skript[0]) && skript[si].f <= frame) { e->type = skript[si].t; e->param1 = skript[si].p1; e->param2 = skript[si].p2; si++; return 1; }
    return 0;
}
static void ppm(const char* n) { int f = open(n, O_WRONLY | O_CREAT | O_TRUNC, 0644); dprintf(f, "P6\n%d %d\n255\n", SW, SH); static unsigned char buf[SW * SH * 3]; for (int i = 0; i < SW * SH; i++) { buf[i*3] = (scr[i] >> 16) & 255; buf[i*3+1] = (scr[i] >> 8) & 255; buf[i*3+2] = scr[i] & 255; } write(f, buf, sizeof buf); close(f); }
int main(void) {
    /* Bilder zu bestimmten Zeitpunkten: wir haken uns ueber sys_sleep nicht ein, sondern lassen das Programm in Schritten laufen */
    extern void prog_start(void);
    prog_start();
    return 0;
}
int dir_create(const char* p) { return 0; }
void gfx_draw_line(int w, int x0, int y0, int x1, int y1, uint32_t c) {}

/* Stubs fuer die Widgets, die das umgebaute Menue braucht */
int programm_datenordner(char* buf, int max) { (void)buf; (void)max; return 0; }
void wg_liste_init(struct wg_liste* l, const char** e, int n) { l->eintraege = e; l->anzahl = n; l->ausgewaehlt = -1; l->erster = 0; l->sichtbar = 4; }
void wg_liste_zeichnen(struct wg_liste* l, int32_t x, int32_t y, uint32_t w, uint32_t h) { for (int i = 0; i < l->anzahl && i < (int)(h - 4) / 16; i++) { gfx_fill_rect(1, x, y + i * 16, w, 16, i == l->ausgewaehlt ? 0x000080 : 0xFFFFFF); gfx_draw_text(1, x + 2, y + i * 16, l->eintraege[i], i == l->ausgewaehlt ? 0xFFFFFF : 0); } }
int wg_liste_klick(struct wg_liste* l, int32_t x, int32_t y, uint32_t w, uint32_t h, int32_t mx, int32_t my) { if (mx < x || mx >= x + (int)w || my < y || my >= y + (int)h) return -1; int i = (my - y) / 16; return i < l->anzahl ? i : -1; }
void wg_text(int32_t x, int32_t y, const char* t, int g) { gfx_draw_text(1, x, y, t, g ? 0x808080 : 0); }
void wg_gruppe(int32_t x, int32_t y, uint32_t w, uint32_t h, const char* t) { gfx_draw_rect(1, x, y + 6, w, h - 6, 0x808080); gfx_draw_text(1, x + 8, y, t, 0); }
void wg_punkt(int32_t x, int32_t y, const char* t, int s, int a) { gfx_draw_rect(1, x, y, 13, 13, 0); if (s) gfx_fill_rect(1, x + 4, y + 4, 5, 5, 0); gfx_draw_text(1, x + 18, y, t, 0); }
int wg_punkt_getroffen(int32_t x, int32_t y, const char* t, int32_t mx, int32_t my) { return mx >= x && mx < x + 120 && my >= y && my < y + 13; }
void wg_haekchen(int32_t x, int32_t y, const char* t, int s, int a) { gfx_draw_rect(1, x, y, 13, 13, 0); if (s) gfx_fill_rect(1, x + 3, y + 3, 7, 7, 0); gfx_draw_text(1, x + 18, y, t, 0); }
int wg_haekchen_getroffen(int32_t x, int32_t y, const char* t, int32_t mx, int32_t my) { return mx >= x && mx < x + 200 && my >= y && my < y + 13; }
