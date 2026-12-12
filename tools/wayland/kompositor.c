/* SPDX-License-Identifier: MPL-2.0
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Win95OS-Wayland-Kompositor ("wlkomp"): kleiner Wayland-Server fuer die Linux-Schicht.
 * Ausgabe: /dev/fb0 (Fenster "Linux-Anzeige"), Eingabe: /dev/input/event0.
 * Unterstuetzt: wl_compositor, wl_subcompositor, wl_shm, xdg_wm_base (Toplevel + Popup), wl_seat (Zeiger + Tastatur),
 * wl_output, wl_data_device_manager (nur Gerueste). Beenden: Strg+Alt+Q.
 * Bau (Host):  gcc -O2 -o wlkomp kompositor.c xdg-shell-code.c -lwayland-server */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <stdint.h>
#include <time.h>
#include <errno.h>
#include <sys/mman.h>
#include <sys/ioctl.h>
#include <linux/fb.h>
#include <linux/input.h>
#include <wayland-server.h>
#include "xdg-shell-server.h"
#include "cursor-shape-server.h"
#include "xdg-decoration-server.h"
#include "relative-pointer-server.h"
#include "pointer-constraints-server.h"
#include "primary-selection-server.h"

#define MAXK 16
#define TB 18          /* Hoehe der Titelleiste */
#define RAHMEN 2

struct surf;
struct view { int x, y; };
struct surf {
    struct wl_resource* res;
    struct wl_client* client;
    uint32_t* px; int w, h, alpha;           /* aktueller Inhalt (ARGB, vormultipliziert) */
    struct wl_resource* pend_buf; int pend_att;
    struct wl_resource* cb_pend[MAXK]; int ncb_pend;
    struct wl_resource* cb_run[MAXK]; int ncb_run;
    struct wl_resource* xs;                  /* xdg_surface */
    struct wl_resource* top;                 /* xdg_toplevel */
    struct wl_resource* pop;                 /* xdg_popup */
    struct surf* parent;                     /* Eltern-Surface (Subsurface/Popup/Toplevel-Parent) */
    int is_sub, is_pop;
    int sub_x, sub_y, sub_px_, sub_py_;      /* Subsurface: Position (bestaetigt / anstehend) */
    int pop_x, pop_y;                        /* Popup: Position relativ zur Fenstergeometrie des Eltern */
    int gx, gy, gw, gh, has_geo;             /* Fenstergeometrie */
    int mapped, configured, fullscreen, maximized;
    int vx, vy;                              /* Toplevel: Bildschirmposition der Geometrie */
    int ox, oy;                              /* absolut: Ursprung des Puffers */
    char title[64];
    struct surf* kinder[MAXK]; int nk;
    int in_z;
    int grab, mini, is_cursor;
    int rx_w, rx_h;                          /* Groessenaenderung: gewuenschte Groesse */
    int sx, sy, sw, sh;                      /* Position/Groesse vor dem Maximieren */
};
static struct wl_display* disp;
static int FW = 800, FH = 600; static uint32_t* fbm; static uint32_t* bb;
static struct surf* z[64]; static int nz;     /* Toplevels von hinten nach vorn */
static struct wl_resource* zeiger[64]; static int nzeiger;
static struct wl_resource* tasten[64]; static int ntasten;
static struct surf* fokus_zeiger; static struct surf* fokus_taste; static struct surf* gezogen;
static int drag_dx, drag_dy;
static int px_ = 0, py_ = 0; static int knoepfe;
static int dirty = 1; static uint32_t serial_;
static int keymap_fd = -1; static uint32_t keymap_size;
static uint32_t mods_;
static int fb_fd = -1, os_form = -2;
static struct surf* cur_surf; static int cur_hx, cur_hy, cur_hide, cur_form = -1; static struct wl_client* cur_client;
static void os_zeiger(int f) { if (f != os_form) { os_form = f; if (fb_fd >= 0) ioctl(fb_fd, 0x4EF0, (long)f); } }
static void zeiger_form_pruefen(void);
static int sperre_bewegt(void); static int sperre_aktiv; static void sperre_wechsel(struct surf* neu);
struct dsrc;
static void dnd_bewegt(void); static int dnd_loslassen(void); static int dnd_aktiv;
static void auswahl_an_fokus(void); static void pauswahl_an_fokus(void);

static uint32_t jetzt_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint32_t)(t.tv_sec * 1000 + t.tv_nsec / 1000000); }
static uint32_t ser(void) { return ++serial_; }
static struct surf* s_von(struct wl_resource* r) { return wl_resource_get_user_data(r); }

/* ───── Baum ───── */
static void kind_weg(struct surf* p, struct surf* k) { for (int i = 0; i < p->nk; i++) if (p->kinder[i] == k) { p->kinder[i] = p->kinder[--p->nk]; return; } }
static void layout(struct surf* s) {
    for (int i = 0; i < s->nk; i++) {
        struct surf* k = s->kinder[i];
        if (k->is_sub) { k->ox = s->ox + k->sub_x; k->oy = s->oy + k->sub_y; }
        else if (k->is_pop) { k->ox = s->ox + (s->has_geo ? s->gx : 0) + k->pop_x - (k->has_geo ? k->gx : 0); k->oy = s->oy + (s->has_geo ? s->gy : 0) + k->pop_y - (k->has_geo ? k->gy : 0); }
        layout(k);
    }
}
static void alles_layout(void) {
    for (int i = 0; i < nz; i++) { struct surf* s = z[i]; s->ox = s->vx - (s->has_geo ? s->gx : 0); s->oy = s->vy - (s->has_geo ? s->gy : 0); layout(s); }
}
static void z_nach_vorn(struct surf* s) {
    int i; for (i = 0; i < nz; i++) if (z[i] == s) break;
    if (i == nz) return;
    for (; i < nz - 1; i++) z[i] = z[i + 1];
    z[nz - 1] = s; dirty = 1;
}
static int breite(struct surf* s) { return s->has_geo ? s->gw : s->w; }
static int hoehe(struct surf* s) { return s->has_geo ? s->gh : s->h; }

/* ───── Zeichnen ───── */
static void fuell(int x, int y, int w, int h, uint32_t c) {
    for (int j = y < 0 ? 0 : y; j < y + h && j < FH; j++) for (int i = x < 0 ? 0 : x; i < x + w && i < FW; i++) bb[j * FW + i] = c;
}
static void blit(struct surf* s) {
    if (!s->px) return;
    for (int j = 0; j < s->h; j++) {
        int y = s->oy + j; if (y < 0 || y >= FH) continue;
        int von = 0, bis = s->w;
        if (s->ox < 0) von = -s->ox;
        if (s->ox + bis > FW) bis = FW - s->ox;
        if (bis <= von) continue;
        uint32_t* d = bb + y * FW + s->ox; const uint32_t* q = s->px + (size_t)j * s->w;
        if (!s->alpha) memcpy(d + von, q + von, (size_t)(bis - von) * 4);
        else for (int i = von; i < bis; i++) {
            uint32_t p = q[i], a = p >> 24;
            if (a == 255) d[i] = p;
            else if (a) { uint32_t o = d[i], ia = 255 - a;
                uint32_t r = ((p >> 16) & 255) + ((o >> 16) & 255) * ia / 255, g = ((p >> 8) & 255) + ((o >> 8) & 255) * ia / 255, b = (p & 255) + (o & 255) * ia / 255;
                d[i] = (r > 255 ? 255 : r) << 16 | (g > 255 ? 255 : g) << 8 | (b > 255 ? 255 : b); }
        }
    }
}
static void baum_zeichnen(struct surf* s) {
    if (!s->mapped) return;
    blit(s);
    for (int i = 0; i < s->nk; i++) baum_zeichnen(s->kinder[i]);
}
static void bb_pix(int x, int y) { if (x >= 0 && y >= 0 && x < FW && y < FH) bb[y * FW + x] = 0; }
static void rahmen_zeichnen(struct surf* s) {
    int x = s->vx, y = s->vy, w = breite(s), h = hoehe(s);
    int aktiv = fokus_taste == s;
    fuell(x - RAHMEN, y - TB - RAHMEN, w + 2 * RAHMEN, h + TB + 2 * RAHMEN, 0xC0C0C0);
    fuell(x, y - TB, w, TB - 1, aktiv ? 0x000080 : 0x808080);
    fuell(x + w - 48, y - TB + 2, 14, 12, 0xC0C0C0); for (int i = 0; i < 7; i++) { bb_pix(x + w - 45 + i, y - TB + 11); bb_pix(x + w - 45 + i, y - TB + 12); }
    fuell(x + w - 32, y - TB + 2, 14, 12, 0xC0C0C0);
    for (int i = 0; i < 9; i++) { bb_pix(x + w - 29 + i, y - TB + 4); bb_pix(x + w - 29 + i, y - TB + 11); } for (int j = 4; j <= 11; j++) { bb_pix(x + w - 29, y - TB + j); bb_pix(x + w - 21, y - TB + j); }
    fuell(x + w - 16, y - TB + 2, 14, 12, 0xC0C0C0);
    fuell(x + w - 3, y + h - 3, 3, 3, 0x808080);
    for (int i = 0; i < 8; i++) { int px = x + w - 13 + i, py1 = y - TB + 4 + i, py2 = y - TB + 11 - i; if (px < FW) { if (py1 >= 0) bb[py1 * FW + px] = 0; if (py2 >= 0) bb[py2 * FW + px] = 0; } }
}
static void neu_zeichnen(void) {
    for (int i = 0; i < FW * FH; i++) bb[i] = 0x008080;
    alles_layout();
    for (int i = 0; i < nz; i++) {
        struct surf* s = z[i]; if (!s->mapped || s->mini) continue;
        if (!s->fullscreen) rahmen_zeichnen(s);
        baum_zeichnen(s);
    }
    { int bx = 4; for (int i = 0; i < nz; i++) if (z[i]->mapped && z[i]->mini) { fuell(bx, FH - 20, 76, 18, 0xC0C0C0); fuell(bx + 2, FH - 18, 72, 14, 0x000080); bx += 80; } }
    if (cur_surf && cur_surf->px && fokus_zeiger && fokus_zeiger->client == cur_client) { cur_surf->ox = px_ - cur_hx; cur_surf->oy = py_ - cur_hy; cur_surf->mapped = 1; blit(cur_surf); cur_surf->mapped = 0; }
    memcpy(fbm, bb, (size_t)FW * FH * 4);
}

/* ───── Frame-Callbacks ───── */
static void frames_senden(struct surf* s, uint32_t t) {
    for (int i = 0; i < s->ncb_run; i++) { wl_callback_send_done(s->cb_run[i], t); wl_resource_destroy(s->cb_run[i]); }
    s->ncb_run = 0;
    for (int i = 0; i < s->nk; i++) frames_senden(s->kinder[i], t);
}

/* ───── Eingabe: Zeiger / Tastatur ───── */
static int in_surf(struct surf* s, int x, int y) { return s->px && x >= s->ox && y >= s->oy && x < s->ox + s->w && y < s->oy + s->h; }
static struct surf* treffer_baum(struct surf* s, int x, int y) {
    if (!s->mapped) return 0;
    for (int i = s->nk - 1; i >= 0; i--) { struct surf* t = treffer_baum(s->kinder[i], x, y); if (t) return t; }
    if (s->has_geo && !s->is_sub) { if (x < s->ox + s->gx || y < s->oy + s->gy || x >= s->ox + s->gx + s->gw || y >= s->oy + s->gy + s->gh) return 0; }
    return in_surf(s, x, y) ? s : 0;
}
static struct surf* treffer(int x, int y, struct surf** top, int* titel) {
    *top = 0; *titel = 0;
    for (int i = nz - 1; i >= 0; i--) {
        struct surf* s = z[i]; if (!s->mapped || s->mini) continue;
        struct surf* t = treffer_baum(s, x, y); if (t) { *top = s; return t; }
        if (!s->fullscreen && x >= s->vx && x < s->vx + breite(s) && y >= s->vy - TB && y < s->vy) { *top = s; *titel = 1; return 0; }
    }
    return 0;
}
static void zeiger_frame(struct wl_resource* r) { if (wl_resource_get_version(r) >= 5) wl_pointer_send_frame(r); }
static void zeiger_wechsel(struct surf* neu) {
    if (neu == fokus_zeiger) return;
    if (fokus_zeiger) for (int i = 0; i < nzeiger; i++) if (wl_resource_get_client(zeiger[i]) == fokus_zeiger->client) { wl_pointer_send_leave(zeiger[i], ser(), fokus_zeiger->res); zeiger_frame(zeiger[i]); }
    sperre_wechsel(neu);
    fokus_zeiger = neu; cur_surf = 0; cur_hide = 0; cur_form = -1; cur_client = neu ? neu->client : 0; dirty = 1;
    if (neu) for (int i = 0; i < nzeiger; i++) if (wl_resource_get_client(zeiger[i]) == neu->client) {
        wl_pointer_send_enter(zeiger[i], ser(), neu->res, wl_fixed_from_int(px_ - neu->ox), wl_fixed_from_int(py_ - neu->oy)); zeiger_frame(zeiger[i]); }
}
static void auswahl_an_fokus(void); static void pauswahl_an_fokus(void);
static void tasten_fokus(struct surf* top) {
    if (top == fokus_taste) return;
    if (fokus_taste) for (int i = 0; i < ntasten; i++) if (wl_resource_get_client(tasten[i]) == fokus_taste->client) wl_keyboard_send_leave(tasten[i], ser(), fokus_taste->res);
    fokus_taste = top; dirty = 1;
    if (top) for (int i = 0; i < ntasten; i++) if (wl_resource_get_client(tasten[i]) == top->client) {
        struct wl_array a; wl_array_init(&a); wl_keyboard_send_enter(tasten[i], ser(), top->res, &a); wl_array_release(&a);
        wl_keyboard_send_modifiers(tasten[i], ser(), mods_, 0, 0, 0); }
    auswahl_an_fokus(); pauswahl_an_fokus();
}
static void konfig(struct surf* s);
static struct surf* groesse_aendert; static int gr_x0, gr_y0, gr_w0, gr_h0, gr_vx, gr_vy, gr_mask, kanten_form = -1;
/* Kanten eines Fensters: 1 links, 2 rechts, 4 oben, 8 unten (Ecken kombiniert) */
static int kante(struct surf* s, int x, int y) {
    if (s->fullscreen || s->maximized || s->mini || !s->mapped) return 0;
    int w = breite(s), h = hoehe(s);
    if (x < s->vx - RAHMEN - 3 || x >= s->vx + w + RAHMEN + 3 || y < s->vy - TB - RAHMEN - 3 || y >= s->vy + h + RAHMEN + 3) return 0;
    int l = x < s->vx + 2, r = x >= s->vx + w - 2, t = y < s->vy - TB + 2, b = y >= s->vy + h - 2;
    if (!(l || r || t || b)) return 0;
    if ((t || b) && x < s->vx + 12) l = 1; if ((t || b) && x >= s->vx + w - 12) r = 1;
    if ((l || r) && y < s->vy - TB + 12) t = 1; if ((l || r) && y >= s->vy + h - 12) b = 1;
    return (l ? 1 : 0) | (r ? 2 : 0) | (t ? 4 : 0) | (b ? 8 : 0);
}
static struct surf* kante_unter(int x, int y, int* m) {
    for (int i = nz - 1; i >= 0; i--) { if (!z[i]->mapped || z[i]->mini) continue; *m = kante(z[i], x, y); if (*m) return z[i]; }
    *m = 0; return 0;
}
static int kante_form(int m) { if (m == 1 || m == 2) return 1; if (m == 4 || m == 8) return 2; if (m == 5 || m == 10) return 3; if (m) return 4; return -1; }
static void groesse_start(struct surf* s, int mask) { groesse_aendert = s; gr_mask = mask; gr_x0 = px_; gr_y0 = py_; gr_w0 = breite(s); gr_h0 = hoehe(s); gr_vx = s->vx; gr_vy = s->vy; }
static void groesse_bewegt(void) {
    struct surf* g = groesse_aendert; int dx = px_ - gr_x0, dy = py_ - gr_y0;
    int w = gr_w0 + ((gr_mask & 2) ? dx : (gr_mask & 1) ? -dx : 0), h = gr_h0 + ((gr_mask & 8) ? dy : (gr_mask & 4) ? -dy : 0);
    if (w < 120) w = 120; if (h < 60) h = 60;
    g->rx_w = w; g->rx_h = h; if (gr_mask & 1) g->vx = gr_vx + gr_w0 - w; if (gr_mask & 4) g->vy = gr_vy + gr_h0 - h;
    konfig(g); dirty = 1;
}
static void max_umschalten(struct surf* s) {
    if (!s->maximized) { s->sx = s->vx; s->sy = s->vy; s->sw = breite(s); s->sh = hoehe(s); s->maximized = 1; s->vx = 0; s->vy = TB + RAHMEN; }
    else { s->maximized = 0; s->vx = s->sx; s->vy = s->sy; s->rx_w = s->sw; s->rx_h = s->sh; }
    konfig(s); dirty = 1;
}
static int im_baum(struct surf* wurzel, struct surf* t) { if (!t) return 0; for (struct surf* p = t; p; p = p->parent) if (p == wurzel) return 1; return 0; }
static void popups_pruefen(struct surf* s, struct surf* t) {
    for (int i = 0; i < s->nk; i++) { struct surf* k = s->kinder[i]; popups_pruefen(k, t); if (k->is_pop && k->grab && k->mapped && k->pop && !im_baum(k, t)) { xdg_popup_send_popup_done(k->pop); k->grab = 0; } }
}
static void schliessen(struct surf* s) { if (s->top) xdg_toplevel_send_close(s->top); }
static void zeiger_form_pruefen(void) {
    int f = -1;
    if (kanten_form >= 0 || groesse_aendert) { os_zeiger(groesse_aendert ? kante_form(gr_mask) : kanten_form); return; }
    if (sperre_aktiv) { os_zeiger(99); return; }
    if (fokus_zeiger && !gezogen && !groesse_aendert && cur_client == fokus_zeiger->client) { if (cur_surf || cur_hide) f = 99; else if (cur_form >= 0) f = cur_form; }
    os_zeiger(f);
    if (cur_surf) dirty = 1;
}
static void zeiger_bewegt(void) {
    struct surf* top; int titel; struct surf* t = treffer(px_, py_, &top, &titel);
    if (groesse_aendert) { groesse_bewegt(); return; }
    if (sperre_bewegt()) return;
    { int km; struct surf* ks = kante_unter(px_, py_, &km); kanten_form = ks && !gezogen ? kante_form(km) : -1; if (kanten_form >= 0) { zeiger_wechsel(0); zeiger_form_pruefen(); return; } }
    if (dnd_aktiv) { dnd_bewegt(); return; }
    if (gezogen) { gezogen->vx = px_ - drag_dx; gezogen->vy = py_ - drag_dy; dirty = 1; return; }
    zeiger_wechsel(t);
    if (t) for (int i = 0; i < nzeiger; i++) if (wl_resource_get_client(zeiger[i]) == t->client) {
        wl_pointer_send_motion(zeiger[i], jetzt_ms(), wl_fixed_from_int(px_ - t->ox), wl_fixed_from_int(py_ - t->oy)); zeiger_frame(zeiger[i]); }
    zeiger_form_pruefen();
}
static void taste_zeiger(int code, int wert) {
    int bit = code == BTN_LEFT ? 1 : code == BTN_RIGHT ? 2 : 4;
    if (wert) knoepfe |= bit; else knoepfe &= ~bit;
    if (code == BTN_LEFT && !wert && dnd_aktiv) { dnd_loslassen(); return; }
    if (code == BTN_LEFT && !wert && groesse_aendert) { groesse_aendert = 0; return; }
    if (wert && code == BTN_LEFT && py_ >= FH - 20) { int bx = 4; for (int i = 0; i < nz; i++) if (z[i]->mapped && z[i]->mini) { if (px_ >= bx && px_ < bx + 76) { z[i]->mini = 0; z_nach_vorn(z[i]); tasten_fokus(z[i]); dirty = 1; return; } bx += 80; } }
    if (code == BTN_LEFT && !wert && gezogen) { gezogen = 0; return; }
    struct surf* top; int titel; struct surf* t = treffer(px_, py_, &top, &titel);
    if (wert && top) { z_nach_vorn(top); tasten_fokus(top); }
    if (wert) for (int i = 0; i < nz; i++) popups_pruefen(z[i], t);
    if (wert && code == BTN_LEFT) { int km; struct surf* ks = kante_unter(px_, py_, &km); if (ks) { z_nach_vorn(ks); tasten_fokus(ks); groesse_start(ks, km); return; } }
    if (wert && titel && code == BTN_LEFT) {
        if (px_ >= top->vx + breite(top) - 16) schliessen(top);
        else if (px_ >= top->vx + breite(top) - 32) max_umschalten(top);
        else if (px_ >= top->vx + breite(top) - 48) { top->mini = 1; if (fokus_taste == top) { fokus_taste = 0; for (int k = nz - 1; k >= 0; k--) if (z[k]->mapped && !z[k]->mini) { tasten_fokus(z[k]); break; } } dirty = 1; }
        else { gezogen = top; drag_dx = px_ - top->vx; drag_dy = py_ - top->vy; }
        return;
    }
    if (!t) return;
    for (int i = 0; i < nzeiger; i++) if (wl_resource_get_client(zeiger[i]) == t->client) {
        wl_pointer_send_button(zeiger[i], ser(), jetzt_ms(), code, wert ? WL_POINTER_BUTTON_STATE_PRESSED : WL_POINTER_BUTTON_STATE_RELEASED); zeiger_frame(zeiger[i]); }
}
static void rad(int v, int horiz) {
    if (!fokus_zeiger) return;
    for (int i = 0; i < nzeiger; i++) if (wl_resource_get_client(zeiger[i]) == fokus_zeiger->client) {
        int ax = horiz ? WL_POINTER_AXIS_HORIZONTAL_SCROLL : WL_POINTER_AXIS_VERTICAL_SCROLL; int sg = horiz ? v : -v;
        wl_pointer_send_axis(zeiger[i], jetzt_ms(), ax, wl_fixed_from_int(sg * 10));
        if (wl_resource_get_version(zeiger[i]) >= 5) wl_pointer_send_axis_discrete(zeiger[i], ax, sg);
        zeiger_frame(zeiger[i]); }
}
static int beenden;
static void taste(int code, int wert) {
    if (wert == 2) return;   /* Wiederholung: die Programme wiederholen selbst (repeat_info) */
    uint32_t bit = (code == KEY_LEFTSHIFT || code == KEY_RIGHTSHIFT) ? 1 : (code == KEY_LEFTCTRL || code == KEY_RIGHTCTRL) ? 4 : (code == KEY_LEFTALT || code == KEY_RIGHTALT) ? 8 : 0;
    if (bit) { uint32_t alt = mods_; if (wert) mods_ |= bit; else mods_ &= ~bit; if (alt != mods_ && fokus_taste) for (int i = 0; i < ntasten; i++) if (wl_resource_get_client(tasten[i]) == fokus_taste->client) wl_keyboard_send_modifiers(tasten[i], ser(), mods_, 0, 0, 0); }
    if (wert && code == KEY_Q && (mods_ & 4) && (mods_ & 8)) { beenden = 1; return; }
    if (!fokus_taste) return;
    for (int i = 0; i < ntasten; i++) if (wl_resource_get_client(tasten[i]) == fokus_taste->client)
        wl_keyboard_send_key(tasten[i], ser(), jetzt_ms(), code, wert ? WL_KEYBOARD_KEY_STATE_PRESSED : WL_KEYBOARD_KEY_STATE_RELEASED);
}
static void eingabe_lesen(int fd) {
    struct input_event e[64]; ssize_t n;
    while ((n = read(fd, e, sizeof e)) > 0) for (int i = 0; i < n / (int)sizeof e[0]; i++) {
        if (e[i].type == EV_ABS) { if (e[i].code == ABS_X) px_ = e[i].value; else if (e[i].code == ABS_Y) py_ = e[i].value; }
        else if (e[i].type == EV_REL && e[i].code == REL_WHEEL) rad(e[i].value, 0);
        else if (e[i].type == EV_REL && e[i].code == REL_HWHEEL) rad(e[i].value, 1);
        else if (e[i].type == EV_KEY) { if (e[i].code >= BTN_MOUSE) taste_zeiger(e[i].code, e[i].value); else taste(e[i].code, e[i].value); }
        else if (e[i].type == EV_SYN) zeiger_bewegt();
    }
}

/* ───── wl_region / wl_surface ───── */
static void nichts(struct wl_client* c, struct wl_resource* r) { (void)c; (void)r; }
static void destroy_res(struct wl_client* c, struct wl_resource* r) { (void)c; wl_resource_destroy(r); }
static void region_add(struct wl_client* c, struct wl_resource* r, int32_t x, int32_t y, int32_t w, int32_t h) { (void)c; (void)r; (void)x; (void)y; (void)w; (void)h; }
static const struct wl_region_interface region_impl = { .destroy = destroy_res, .add = region_add, .subtract = region_add };

static void surf_attach(struct wl_client* c, struct wl_resource* r, struct wl_resource* buf, int32_t x, int32_t y) {
    (void)c; (void)x; (void)y; struct surf* s = s_von(r); s->pend_buf = buf; s->pend_att = 1;
}
static void surf_damage(struct wl_client* c, struct wl_resource* r, int32_t x, int32_t y, int32_t w, int32_t h) { (void)c; (void)r; (void)x; (void)y; (void)w; (void)h; }
static void cb_weg(struct wl_resource* r) { /* Callback vom Client zerstoert: aus Listen entfernen */
    struct surf* s = wl_resource_get_user_data(r); if (!s) return;
    for (int i = 0; i < s->ncb_pend; i++) if (s->cb_pend[i] == r) s->cb_pend[i] = s->cb_pend[--s->ncb_pend];
    for (int i = 0; i < s->ncb_run; i++) if (s->cb_run[i] == r) s->cb_run[i] = s->cb_run[--s->ncb_run];
}
static void surf_frame(struct wl_client* c, struct wl_resource* r, uint32_t id) {
    struct surf* s = s_von(r);
    struct wl_resource* cb = wl_resource_create(c, &wl_callback_interface, 1, id);
    if (!cb) { wl_client_post_no_memory(c); return; }
    wl_resource_set_implementation(cb, 0, s, cb_weg);
    if (s->ncb_pend < MAXK) s->cb_pend[s->ncb_pend++] = cb; else { wl_callback_send_done(cb, jetzt_ms()); wl_resource_destroy(cb); }
}
static void surf_leer(struct wl_client* c, struct wl_resource* r, struct wl_resource* reg) { (void)c; (void)r; (void)reg; }
static void toplevel_zeigen(struct surf* s);
static void surf_commit(struct wl_client* c, struct wl_resource* r) {
    (void)c; struct surf* s = s_von(r);
    if (s->pend_att) {
        struct wl_resource* b = s->pend_buf; s->pend_att = 0; s->pend_buf = 0;
        if (!b) { free(s->px); s->px = 0; s->w = s->h = 0; if (s->mapped && s->top) s->mapped = 0; }
        else {
            struct wl_shm_buffer* sb = wl_shm_buffer_get(b);
            if (sb) {
                int w = wl_shm_buffer_get_width(sb), h = wl_shm_buffer_get_height(sb), st = wl_shm_buffer_get_stride(sb);
                uint32_t fm = wl_shm_buffer_get_format(sb);
                if (w != s->w || h != s->h || !s->px) { free(s->px); s->px = malloc((size_t)w * h * 4); s->w = w; s->h = h; }
                if (s->px) {
                    s->alpha = fm == WL_SHM_FORMAT_ARGB8888;
                    wl_shm_buffer_begin_access(sb);
                    const uint8_t* q = wl_shm_buffer_get_data(sb);
                    for (int j = 0; j < h; j++) memcpy(s->px + (size_t)j * w, q + (size_t)j * st, (size_t)w * 4);
                    if (!s->alpha) for (int i = 0; i < w * h; i++) s->px[i] |= 0xFF000000u;
                    wl_shm_buffer_end_access(sb);
                }
            }
            wl_buffer_send_release(b);
        }
    }
    for (int i = 0; i < s->ncb_pend; i++) { if (s->ncb_run < MAXK) s->cb_run[s->ncb_run++] = s->cb_pend[i]; else { wl_callback_send_done(s->cb_pend[i], jetzt_ms()); wl_resource_destroy(s->cb_pend[i]); } }
    s->ncb_pend = 0;
    if (s->is_sub) { s->sub_x = s->sub_px_; s->sub_y = s->sub_py_; s->mapped = s->px != 0; }
    else if (s->is_pop) s->mapped = s->px != 0;
    else if (s->top && s->px && s->configured && !s->mapped) toplevel_zeigen(s);
    dirty = 1;
}
static void surf_trans(struct wl_client* c, struct wl_resource* r, int32_t v) { (void)c; (void)r; (void)v; }
static const struct wl_surface_interface surf_impl = {
    .destroy = destroy_res, .attach = surf_attach, .damage = surf_damage, .frame = surf_frame, .set_opaque_region = surf_leer,
    .set_input_region = surf_leer, .commit = surf_commit, .set_buffer_transform = surf_trans, .set_buffer_scale = surf_trans, .damage_buffer = surf_damage };
static void surf_zerstoert(struct wl_resource* r) {
    struct surf* s = s_von(r);
    if (fokus_zeiger == s) fokus_zeiger = 0;
    if (fokus_taste == s) fokus_taste = 0;
    if (gezogen == s) gezogen = 0;
    if (groesse_aendert == s) groesse_aendert = 0;
    if (cur_surf == s) cur_surf = 0;
    for (int i = 0; i < nz; i++) if (z[i] == s) { memmove(z + i, z + i + 1, (size_t)(nz - i - 1) * sizeof z[0]); nz--; break; }
    if (s->parent) kind_weg(s->parent, s);
    for (int i = 0; i < s->nk; i++) s->kinder[i]->parent = 0;
    for (int i = 0; i < s->ncb_pend; i++) { wl_resource_set_user_data(s->cb_pend[i], 0); wl_resource_destroy(s->cb_pend[i]); }
    for (int i = 0; i < s->ncb_run; i++) { wl_resource_set_user_data(s->cb_run[i], 0); wl_resource_destroy(s->cb_run[i]); }
    free(s->px); free(s); dirty = 1;
}
static void comp_surface(struct wl_client* c, struct wl_resource* r, uint32_t id) {
    (void)r;
    struct surf* s = calloc(1, sizeof *s); if (!s) { wl_client_post_no_memory(c); return; }
    s->client = c;
    s->res = wl_resource_create(c, &wl_surface_interface, wl_resource_get_version(r), id);
    if (!s->res) { free(s); wl_client_post_no_memory(c); return; }
    wl_resource_set_implementation(s->res, &surf_impl, s, surf_zerstoert);
}
static void comp_region(struct wl_client* c, struct wl_resource* r, uint32_t id) {
    struct wl_resource* g = wl_resource_create(c, &wl_region_interface, wl_resource_get_version(r), id);
    if (!g) { wl_client_post_no_memory(c); return; }
    wl_resource_set_implementation(g, &region_impl, 0, 0);
}
static const struct wl_compositor_interface comp_impl = { .create_surface = comp_surface, .create_region = comp_region };
static void bind_comp(struct wl_client* c, void* d, uint32_t v, uint32_t id) {
    (void)d; struct wl_resource* r = wl_resource_create(c, &wl_compositor_interface, v, id);
    if (!r) { wl_client_post_no_memory(c); return; }
    wl_resource_set_implementation(r, &comp_impl, 0, 0);
}

/* ───── Subcompositor ───── */
static void sub_pos(struct wl_client* c, struct wl_resource* r, int32_t x, int32_t y) { (void)c; struct surf* s = s_von(r); s->sub_px_ = x; s->sub_py_ = y; }
static void sub_rel(struct wl_client* c, struct wl_resource* r, struct wl_resource* o) { (void)c; (void)r; (void)o; }
static const struct wl_subsurface_interface sub_impl = { .destroy = destroy_res, .set_position = sub_pos, .place_above = sub_rel, .place_below = sub_rel, .set_sync = nichts, .set_desync = nichts };
static void sub_zerstoert(struct wl_resource* r) { struct surf* s = s_von(r); if (s) { if (s->parent) kind_weg(s->parent, s); s->parent = 0; s->is_sub = 0; s->mapped = 0; dirty = 1; } }
static void subc_get(struct wl_client* c, struct wl_resource* r, uint32_t id, struct wl_resource* sres, struct wl_resource* pres) {
    struct surf* s = s_von(sres); struct surf* p = s_von(pres);
    struct wl_resource* g = wl_resource_create(c, &wl_subsurface_interface, wl_resource_get_version(r), id);
    if (!g) { wl_client_post_no_memory(c); return; }
    wl_resource_set_implementation(g, &sub_impl, s, sub_zerstoert);
    s->is_sub = 1; s->parent = p; if (p->nk < MAXK) p->kinder[p->nk++] = s;
}
static const struct wl_subcompositor_interface subc_impl = { .destroy = destroy_res, .get_subsurface = subc_get };
static void bind_subc(struct wl_client* c, void* d, uint32_t v, uint32_t id) {
    (void)d; struct wl_resource* r = wl_resource_create(c, &wl_subcompositor_interface, v, id);
    if (!r) { wl_client_post_no_memory(c); return; }
    wl_resource_set_implementation(r, &subc_impl, 0, 0);
}

/* ───── xdg-shell ───── */
struct posi { int w, h, ax, ay, aw, ah, anchor, grav, ox, oy; };
static void pos_size(struct wl_client* c, struct wl_resource* r, int32_t w, int32_t h) { (void)c; struct posi* p = wl_resource_get_user_data(r); p->w = w; p->h = h; }
static void pos_rect(struct wl_client* c, struct wl_resource* r, int32_t x, int32_t y, int32_t w, int32_t h) { (void)c; struct posi* p = wl_resource_get_user_data(r); p->ax = x; p->ay = y; p->aw = w; p->ah = h; }
static void pos_anchor(struct wl_client* c, struct wl_resource* r, uint32_t a) { (void)c; struct posi* p = wl_resource_get_user_data(r); p->anchor = (int)a; }
static void pos_grav(struct wl_client* c, struct wl_resource* r, uint32_t a) { (void)c; struct posi* p = wl_resource_get_user_data(r); p->grav = (int)a; }
static void pos_adj(struct wl_client* c, struct wl_resource* r, uint32_t a) { (void)c; (void)r; (void)a; }
static void pos_off(struct wl_client* c, struct wl_resource* r, int32_t x, int32_t y) { (void)c; struct posi* p = wl_resource_get_user_data(r); p->ox = x; p->oy = y; }
static void pos_psize(struct wl_client* c, struct wl_resource* r, int32_t w, int32_t h) { (void)c; (void)r; (void)w; (void)h; }
static void pos_pconf(struct wl_client* c, struct wl_resource* r, uint32_t s) { (void)c; (void)r; (void)s; }
static const struct xdg_positioner_interface pos_impl = { .destroy = destroy_res, .set_size = pos_size, .set_anchor_rect = pos_rect, .set_anchor = pos_anchor,
    .set_gravity = pos_grav, .set_constraint_adjustment = pos_adj, .set_offset = pos_off, .set_reactive = nichts, .set_parent_size = pos_psize, .set_parent_configure = pos_pconf };
static void pos_frei(struct wl_resource* r) { free(wl_resource_get_user_data(r)); }
/* Anker: 0 keiner 1 oben 2 unten 3 links 4 rechts 5 o-l 6 u-l 7 o-r 8 u-r */
static void pos_berechnen(struct posi* p, int* x, int* y) {
    int ax = p->ax + p->aw / 2, ay = p->ay + p->ah / 2;
    int a = p->anchor;
    if (a == 3 || a == 5 || a == 6) ax = p->ax; if (a == 4 || a == 7 || a == 8) ax = p->ax + p->aw;
    if (a == 1 || a == 5 || a == 7) ay = p->ay; if (a == 2 || a == 6 || a == 8) ay = p->ay + p->ah;
    int g = p->grav, px = ax, py = ay;
    /* Schwerkraft: Richtung, in die das Popup vom Anker aus waechst */
    if (g == 3 || g == 5 || g == 6) px = ax - p->w; else if (g == 4 || g == 7 || g == 8) px = ax; else px = ax - p->w / 2;
    if (g == 1 || g == 5 || g == 7) py = ay - p->h; else if (g == 2 || g == 6 || g == 8) py = ay; else py = ay - p->h / 2;
    *x = px + p->ox; *y = py + p->oy;
}
static void xs_toplevel_zerstoert(struct wl_resource* r) { struct surf* s = s_von(r); if (s) { s->top = 0; s->mapped = 0; for (int i = 0; i < nz; i++) if (z[i] == s) { memmove(z + i, z + i + 1, (size_t)(nz - i - 1) * sizeof z[0]); nz--; break; } if (fokus_taste == s) fokus_taste = 0; dirty = 1; } }
static void tl_parent(struct wl_client* c, struct wl_resource* r, struct wl_resource* p) { (void)c; (void)r; (void)p; }
static void tl_title(struct wl_client* c, struct wl_resource* r, const char* t) { (void)c; struct surf* s = s_von(r); snprintf(s->title, sizeof s->title, "%s", t); }
static void tl_str(struct wl_client* c, struct wl_resource* r, const char* t) { (void)c; (void)r; (void)t; }
static void tl_menu(struct wl_client* c, struct wl_resource* r, struct wl_resource* seat, uint32_t sr, int32_t x, int32_t y) { (void)c; (void)r; (void)seat; (void)sr; (void)x; (void)y; }
static void tl_move(struct wl_client* c, struct wl_resource* r, struct wl_resource* seat, uint32_t sr) { (void)c; (void)seat; (void)sr; struct surf* s = s_von(r); if (knoepfe & 1) { gezogen = s; drag_dx = px_ - s->vx; drag_dy = py_ - s->vy; } }
static void tl_resize(struct wl_client* c, struct wl_resource* r, struct wl_resource* seat, uint32_t sr, uint32_t e) { (void)c; (void)seat; (void)sr; struct surf* s = s_von(r); if ((knoepfe & 1) && !s->maximized && !s->fullscreen) { int m = ((e & 4) ? 1 : 0) | ((e & 8) ? 2 : 0) | ((e & 1) ? 4 : 0) | ((e & 2) ? 8 : 0); if (m) groesse_start(s, m); } }
static void tl_size(struct wl_client* c, struct wl_resource* r, int32_t w, int32_t h) { (void)c; (void)r; (void)w; (void)h; }
static void konfig(struct surf* s) {
    struct wl_array st; wl_array_init(&st);
    int w = 0, h = 0;
    if (s->fullscreen || s->maximized) {
        uint32_t* p = wl_array_add(&st, 4); *p = s->fullscreen ? XDG_TOPLEVEL_STATE_FULLSCREEN : XDG_TOPLEVEL_STATE_MAXIMIZED;
        w = FW; h = s->fullscreen ? FH : FH - TB - 2 * RAHMEN;
    }
    else if (s->rx_w > 0) { w = s->rx_w; h = s->rx_h; if (groesse_aendert == s) { uint32_t* p = wl_array_add(&st, 4); *p = XDG_TOPLEVEL_STATE_RESIZING; } }
    if (fokus_taste == s) { uint32_t* p = wl_array_add(&st, 4); *p = XDG_TOPLEVEL_STATE_ACTIVATED; }
    xdg_toplevel_send_configure(s->top, w, h, &st); wl_array_release(&st);
    xdg_surface_send_configure(s->xs, ser());
}
static void tl_max(struct wl_client* c, struct wl_resource* r) { (void)c; struct surf* s = s_von(r); if (!s->maximized) max_umschalten(s); }
static void tl_unmax(struct wl_client* c, struct wl_resource* r) { (void)c; struct surf* s = s_von(r); if (s->maximized) max_umschalten(s); }
static void tl_full(struct wl_client* c, struct wl_resource* r, struct wl_resource* o) { (void)c; (void)o; struct surf* s = s_von(r); s->fullscreen = 1; s->vx = 0; s->vy = 0; konfig(s); }
static void tl_unfull(struct wl_client* c, struct wl_resource* r) { (void)c; struct surf* s = s_von(r); s->fullscreen = 0; s->vx = 40; s->vy = 60; konfig(s); }
static void tl_mini(struct wl_client* c, struct wl_resource* r) { (void)c; struct surf* s = s_von(r); s->mini = 1; if (fokus_taste == s) fokus_taste = 0; dirty = 1; }
static const struct xdg_toplevel_interface tl_impl = { .destroy = destroy_res, .set_parent = tl_parent, .set_title = tl_title, .set_app_id = tl_str, .show_window_menu = tl_menu,
    .move = tl_move, .resize = tl_resize, .set_max_size = tl_size, .set_min_size = tl_size, .set_maximized = tl_max, .unset_maximized = tl_unmax,
    .set_fullscreen = tl_full, .unset_fullscreen = tl_unfull, .set_minimized = tl_mini };
static void toplevel_zeigen(struct surf* s) {
    static int n; if (!s->vx && !s->vy && !s->fullscreen) { s->vx = 30 + (n % 8) * 24; s->vy = 40 + TB + (n % 8) * 24; n++; }
    s->mapped = 1;
    if (nz < 64) z[nz++] = s;
    tasten_fokus(s); dirty = 1;
    /* Oberflaeche groesser als der Bildschirm (z. B. VS Code waehlt 1200x800): wie Maximieren behandeln, der Client zeichnet dann in passender Groesse neu */
    if (!s->maximized && !s->fullscreen && (breite(s) > FW || hoehe(s) + TB + 2 * RAHMEN > FH)) max_umschalten(s);
}
static void xs_toplevel(struct wl_client* c, struct wl_resource* r, uint32_t id) {
    struct surf* s = s_von(r);
    struct wl_resource* t = wl_resource_create(c, &xdg_toplevel_interface, wl_resource_get_version(r), id);
    if (!t) { wl_client_post_no_memory(c); return; }
    wl_resource_set_implementation(t, &tl_impl, s, xs_toplevel_zerstoert);
    s->top = t; konfig(s);
}
static void pop_grab(struct wl_client* c, struct wl_resource* r, struct wl_resource* seat, uint32_t sr) { (void)c; (void)seat; (void)sr; struct surf* s = s_von(r); if (s) s->grab = 1; }
static void pop_repos(struct wl_client* c, struct wl_resource* r, struct wl_resource* pos, uint32_t tok) { (void)c; (void)r; (void)pos; (void)tok; }
static const struct xdg_popup_interface pop_impl = { .destroy = destroy_res, .grab = pop_grab, .reposition = pop_repos };
static void pop_zerstoert(struct wl_resource* r) { struct surf* s = s_von(r); if (s) { s->pop = 0; s->mapped = 0; if (s->parent) kind_weg(s->parent, s); s->parent = 0; s->is_pop = 0; dirty = 1; } }
static void xs_popup(struct wl_client* c, struct wl_resource* r, uint32_t id, struct wl_resource* par, struct wl_resource* posr) {
    struct surf* s = s_von(r); struct posi* p = wl_resource_get_user_data(posr);
    struct wl_resource* t = wl_resource_create(c, &xdg_popup_interface, wl_resource_get_version(r), id);
    if (!t) { wl_client_post_no_memory(c); return; }
    wl_resource_set_implementation(t, &pop_impl, s, pop_zerstoert);
    s->pop = t; s->is_pop = 1;
    if (par) { struct surf* ps = wl_resource_get_user_data(par); s->parent = ps; if (ps->nk < MAXK) ps->kinder[ps->nk++] = s; }
    pos_berechnen(p, &s->pop_x, &s->pop_y);
    xdg_popup_send_configure(t, s->pop_x, s->pop_y, p->w, p->h);
    xdg_surface_send_configure(r, ser());
    s->configured = 1;
}
static void xs_geo(struct wl_client* c, struct wl_resource* r, int32_t x, int32_t y, int32_t w, int32_t h) { (void)c; struct surf* s = s_von(r); s->gx = x; s->gy = y; s->gw = w; s->gh = h; s->has_geo = w > 0 && h > 0; dirty = 1; }
static void xs_ack(struct wl_client* c, struct wl_resource* r, uint32_t serial) { (void)c; (void)serial; struct surf* s = s_von(r); s->configured = 1; }
static const struct xdg_surface_interface xs_impl = { .destroy = destroy_res, .get_toplevel = xs_toplevel, .get_popup = xs_popup, .set_window_geometry = xs_geo, .ack_configure = xs_ack };
static void wm_pos(struct wl_client* c, struct wl_resource* r, uint32_t id) {
    struct posi* p = calloc(1, sizeof *p);
    struct wl_resource* g = wl_resource_create(c, &xdg_positioner_interface, wl_resource_get_version(r), id);
    if (!p || !g) { free(p); wl_client_post_no_memory(c); return; }
    wl_resource_set_implementation(g, &pos_impl, p, pos_frei);
}
static void wm_xs(struct wl_client* c, struct wl_resource* r, uint32_t id, struct wl_resource* sres) {
    struct surf* s = s_von(sres);
    struct wl_resource* g = wl_resource_create(c, &xdg_surface_interface, wl_resource_get_version(r), id);
    if (!g) { wl_client_post_no_memory(c); return; }
    wl_resource_set_implementation(g, &xs_impl, s, 0);
    s->xs = g;
}
static void wm_pong(struct wl_client* c, struct wl_resource* r, uint32_t s) { (void)c; (void)r; (void)s; }
static const struct xdg_wm_base_interface wm_impl = { .destroy = destroy_res, .create_positioner = wm_pos, .get_xdg_surface = wm_xs, .pong = wm_pong };
static void bind_wm(struct wl_client* c, void* d, uint32_t v, uint32_t id) {
    (void)d; struct wl_resource* r = wl_resource_create(c, &xdg_wm_base_interface, v, id);
    if (!r) { wl_client_post_no_memory(c); return; }
    wl_resource_set_implementation(r, &wm_impl, 0, 0);
}

/* ───── Seat ───── */
static void ptr_cursor(struct wl_client* c, struct wl_resource* r, uint32_t se, struct wl_resource* sf, int32_t x, int32_t y) {
    (void)r; (void)se; if (!fokus_zeiger || fokus_zeiger->client != c) return;
    cur_client = c; cur_form = -1;
    if (!sf) { cur_surf = 0; cur_hide = 1; } else { cur_surf = s_von(sf); cur_surf->is_cursor = 1; cur_hx = x; cur_hy = y; cur_hide = 0; }
    zeiger_form_pruefen();
}
static const struct wl_pointer_interface ptr_impl = { .set_cursor = ptr_cursor, .release = destroy_res };
static const struct wl_keyboard_interface kbd_impl = { .release = destroy_res };
static void ptr_weg(struct wl_resource* r) { for (int i = 0; i < nzeiger; i++) if (zeiger[i] == r) { zeiger[i] = zeiger[--nzeiger]; return; } }
static void kbd_weg(struct wl_resource* r) { for (int i = 0; i < ntasten; i++) if (tasten[i] == r) { tasten[i] = tasten[--ntasten]; return; } }
static void seat_ptr(struct wl_client* c, struct wl_resource* r, uint32_t id) {
    struct wl_resource* g = wl_resource_create(c, &wl_pointer_interface, wl_resource_get_version(r), id);
    if (!g) { wl_client_post_no_memory(c); return; }
    wl_resource_set_implementation(g, &ptr_impl, 0, ptr_weg);
    if (nzeiger < 64) zeiger[nzeiger++] = g;
}
static void seat_kbd(struct wl_client* c, struct wl_resource* r, uint32_t id) {
    struct wl_resource* g = wl_resource_create(c, &wl_keyboard_interface, wl_resource_get_version(r), id);
    if (!g) { wl_client_post_no_memory(c); return; }
    wl_resource_set_implementation(g, &kbd_impl, 0, kbd_weg);
    if (ntasten < 64) tasten[ntasten++] = g;
    if (keymap_fd >= 0) wl_keyboard_send_keymap(g, WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1, keymap_fd, keymap_size);
    if (wl_resource_get_version(g) >= 4) wl_keyboard_send_repeat_info(g, 25, 400);
}
static void seat_touch(struct wl_client* c, struct wl_resource* r, uint32_t id) { (void)c; (void)r; (void)id; wl_resource_post_error(r, WL_SEAT_ERROR_MISSING_CAPABILITY, "kein Touch"); }
static const struct wl_seat_interface seat_impl = { .get_pointer = seat_ptr, .get_keyboard = seat_kbd, .get_touch = seat_touch, .release = destroy_res };
static void bind_seat(struct wl_client* c, void* d, uint32_t v, uint32_t id) {
    (void)d; struct wl_resource* r = wl_resource_create(c, &wl_seat_interface, v, id);
    if (!r) { wl_client_post_no_memory(c); return; }
    wl_resource_set_implementation(r, &seat_impl, 0, 0);
    wl_seat_send_capabilities(r, WL_SEAT_CAPABILITY_POINTER | WL_SEAT_CAPABILITY_KEYBOARD);
    if (v >= 2) wl_seat_send_name(r, "seat0");
}

/* ───── Ausgabe ───── */
static const struct wl_output_interface out_impl = { .release = destroy_res };
static void bind_out(struct wl_client* c, void* d, uint32_t v, uint32_t id) {
    (void)d; struct wl_resource* r = wl_resource_create(c, &wl_output_interface, v, id);
    if (!r) { wl_client_post_no_memory(c); return; }
    wl_resource_set_implementation(r, &out_impl, 0, 0);
    wl_output_send_geometry(r, 0, 0, 211, 158, WL_OUTPUT_SUBPIXEL_UNKNOWN, "Win95OS", "Anzeige", WL_OUTPUT_TRANSFORM_NORMAL);
    wl_output_send_mode(r, WL_OUTPUT_MODE_CURRENT | WL_OUTPUT_MODE_PREFERRED, FW, FH, 60000);
    if (v >= 2) { wl_output_send_scale(r, 1); wl_output_send_done(r); }
}

/* ───── Zwischenablage (Textauswahl zwischen Programmen) ───── */
struct dsrc { struct wl_resource* res; char mime[8][64]; int n; };
static struct dsrc* drag_src; static struct surf* drag_ziel; static struct wl_resource* drag_offer;
static struct dsrc* auswahl;                       /* aktuelle Auswahl (Quelle) */
static struct wl_resource* ddevs[64]; static int nddev;
static void ds_offer(struct wl_client* c, struct wl_resource* r, const char* m) { (void)c; struct dsrc* d = wl_resource_get_user_data(r); if (d && d->n < 8) snprintf(d->mime[d->n++], 64, "%s", m); }
static void ds_act(struct wl_client* c, struct wl_resource* r, uint32_t a) { (void)c; (void)r; (void)a; }
static void ds_weg(struct wl_resource* r) { struct dsrc* d = wl_resource_get_user_data(r); if (auswahl == d) auswahl = 0; if (drag_src == d) { drag_src = 0; dnd_aktiv = 0; } free(d); }
static const struct wl_data_source_interface dsrc_impl = { .offer = ds_offer, .destroy = destroy_res, .set_actions = ds_act };
static void off_accept(struct wl_client* c, struct wl_resource* r, uint32_t se, const char* m) { (void)c; (void)r; (void)se; (void)m; }
static void off_receive(struct wl_client* c, struct wl_resource* r, const char* m, int32_t fd) {
    (void)c; struct dsrc* d = wl_resource_get_user_data(r);
    if (d && (d == auswahl || d == drag_src)) wl_data_source_send_send(d->res, m, fd);
    close(fd);
}
static void off_fin(struct wl_client* c, struct wl_resource* r) { (void)c; struct dsrc* d = wl_resource_get_user_data(r); if (d && d == drag_src && wl_resource_get_version(d->res) >= 3) wl_data_source_send_dnd_finished(d->res); }
static void off_act(struct wl_client* c, struct wl_resource* r, uint32_t a, uint32_t p) { (void)c; (void)r; (void)a; (void)p; }
static const struct wl_data_offer_interface off_impl = { .accept = off_accept, .receive = off_receive, .destroy = destroy_res, .finish = off_fin, .set_actions = off_act };
static void auswahl_senden(struct wl_resource* dev) {
    struct wl_client* c = wl_resource_get_client(dev);
    if (!auswahl) { wl_data_device_send_selection(dev, 0); return; }
    struct wl_resource* o = wl_resource_create(c, &wl_data_offer_interface, wl_resource_get_version(dev), 0);
    if (!o) return;
    wl_resource_set_implementation(o, &off_impl, auswahl, 0);
    wl_data_device_send_data_offer(dev, o);
    for (int i = 0; i < auswahl->n; i++) wl_data_offer_send_offer(o, auswahl->mime[i]);
    wl_data_device_send_selection(dev, o);
}
static void auswahl_an_fokus(void) {
    if (!fokus_taste) return;
    for (int i = 0; i < nddev; i++) if (wl_resource_get_client(ddevs[i]) == fokus_taste->client) auswahl_senden(ddevs[i]);
}
static struct wl_resource* dnd_offer_senden(struct wl_resource* dev, struct surf* t) {
    struct wl_resource* o = wl_resource_create(wl_resource_get_client(dev), &wl_data_offer_interface, wl_resource_get_version(dev), 0);
    if (!o) return 0;
    wl_resource_set_implementation(o, &off_impl, drag_src, 0);
    wl_data_device_send_data_offer(dev, o);
    for (int i = 0; i < drag_src->n; i++) wl_data_offer_send_offer(o, drag_src->mime[i]);
    if (wl_resource_get_version(o) >= 3) { wl_data_offer_send_source_actions(o, 3); wl_data_offer_send_action(o, 1); }
    wl_data_device_send_enter(dev, ser(), t->res, wl_fixed_from_int(px_ - t->ox), wl_fixed_from_int(py_ - t->oy), o);
    return o;
}
static void dnd_ziel_verlassen(void) {
    if (!drag_ziel) return;
    for (int i = 0; i < nddev; i++) if (wl_resource_get_client(ddevs[i]) == drag_ziel->client) wl_data_device_send_leave(ddevs[i]);
    drag_ziel = 0; drag_offer = 0;
}
static void dnd_bewegt(void) {
    struct surf* top; int titel; struct surf* t = treffer(px_, py_, &top, &titel);
    if (t != drag_ziel) { dnd_ziel_verlassen(); if (t && drag_src) { drag_ziel = t; for (int i = 0; i < nddev; i++) if (wl_resource_get_client(ddevs[i]) == t->client) drag_offer = dnd_offer_senden(ddevs[i], t); } }
    else if (t) for (int i = 0; i < nddev; i++) if (wl_resource_get_client(ddevs[i]) == t->client) wl_data_device_send_motion(ddevs[i], jetzt_ms(), wl_fixed_from_int(px_ - t->ox), wl_fixed_from_int(py_ - t->oy));
}
static int dnd_loslassen(void) {
    int ok = drag_ziel && drag_src && drag_offer;
    if (ok) { for (int i = 0; i < nddev; i++) if (wl_resource_get_client(ddevs[i]) == drag_ziel->client) wl_data_device_send_drop(ddevs[i]);
              if (wl_resource_get_version(drag_src->res) >= 3) wl_data_source_send_dnd_drop_performed(drag_src->res); }
    else { dnd_ziel_verlassen(); if (drag_src) wl_data_source_send_cancelled(drag_src->res); }
    dnd_aktiv = 0; if (!ok) drag_src = 0; return ok;
}
static void dd_drag(struct wl_client* c, struct wl_resource* r, struct wl_resource* s, struct wl_resource* o, struct wl_resource* i, uint32_t se) {
    (void)c; (void)r; (void)o; (void)i; (void)se;
    if (!s || !(knoepfe & 1)) return;
    drag_src = wl_resource_get_user_data(s); dnd_aktiv = 1; drag_ziel = 0; drag_offer = 0; dnd_bewegt();
}
static void dd_sel(struct wl_client* c, struct wl_resource* r, struct wl_resource* s, uint32_t se) {
    (void)c; (void)r; (void)se;
    struct dsrc* alt = auswahl; auswahl = s ? wl_resource_get_user_data(s) : 0;
    if (alt && alt != auswahl) wl_data_source_send_cancelled(alt->res);
    auswahl_an_fokus();
}
static void dd_weg(struct wl_resource* r) { for (int i = 0; i < nddev; i++) if (ddevs[i] == r) { ddevs[i] = ddevs[--nddev]; return; } }
static const struct wl_data_device_interface ddev_impl = { .start_drag = dd_drag, .set_selection = dd_sel, .release = destroy_res };
static void ddm_src(struct wl_client* c, struct wl_resource* r, uint32_t id) {
    struct dsrc* d = calloc(1, sizeof *d);
    struct wl_resource* g = wl_resource_create(c, &wl_data_source_interface, wl_resource_get_version(r), id);
    if (!g || !d) { free(d); wl_client_post_no_memory(c); return; }
    d->res = g; wl_resource_set_implementation(g, &dsrc_impl, d, ds_weg);
}
static void ddm_dev(struct wl_client* c, struct wl_resource* r, uint32_t id, struct wl_resource* seat) {
    (void)seat; struct wl_resource* g = wl_resource_create(c, &wl_data_device_interface, wl_resource_get_version(r), id);
    if (!g) { wl_client_post_no_memory(c); return; }
    wl_resource_set_implementation(g, &ddev_impl, 0, dd_weg);
    if (nddev < 64) ddevs[nddev++] = g;
    if (fokus_taste && wl_resource_get_client(g) == fokus_taste->client) auswahl_senden(g);
}
/* ───── Server-seitige Fensterrahmen (xdg-decoration) ───── */
static void dec_mode(struct wl_client* c, struct wl_resource* r, uint32_t m) { (void)c; (void)m; struct surf* s = wl_resource_get_user_data(r); zxdg_toplevel_decoration_v1_send_configure(r, ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE); if (s && s->top) konfig(s); }
static void dec_unset(struct wl_client* c, struct wl_resource* r) { dec_mode(c, r, 0); }
static const struct zxdg_toplevel_decoration_v1_interface dec_impl = { .destroy = destroy_res, .set_mode = dec_mode, .unset_mode = dec_unset };
static void decm_get(struct wl_client* c, struct wl_resource* r, uint32_t id, struct wl_resource* top) {
    struct wl_resource* g = wl_resource_create(c, &zxdg_toplevel_decoration_v1_interface, wl_resource_get_version(r), id);
    if (!g) { wl_client_post_no_memory(c); return; }
    wl_resource_set_implementation(g, &dec_impl, wl_resource_get_user_data(top), 0);
    zxdg_toplevel_decoration_v1_send_configure(g, ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE);
}
static const struct zxdg_decoration_manager_v1_interface decm_impl = { .destroy = destroy_res, .get_toplevel_decoration = decm_get };
static void bind_decm(struct wl_client* c, void* d, uint32_t v, uint32_t id) { (void)d; struct wl_resource* r = wl_resource_create(c, &zxdg_decoration_manager_v1_interface, v, id); if (!r) { wl_client_post_no_memory(c); return; } wl_resource_set_implementation(r, &decm_impl, 0, 0); }
/* ───── Zeigerform (cursor-shape-v1) -> Win95OS-Zeigerformen ───── */
static const signed char shape_tab[35] = { 0, 0, 0, 5, 13, 6, 7, 8, 8, 9, 9, 0, 0, 11, 10, 10, 13, 13, 1, 2, 4, 3, 2, 3, 4, 1, 1, 2, 4, 3, 1, 2, 11, 8, 8 };
static void cs_set(struct wl_client* c, struct wl_resource* r, uint32_t se, uint32_t shape) {
    (void)se; struct wl_resource* p = wl_resource_get_user_data(r);
    if (!fokus_zeiger || wl_resource_get_client(p) != fokus_zeiger->client) return;
    cur_client = c; cur_surf = 0; cur_hide = 0; cur_form = shape >= 1 && shape < 35 ? shape_tab[shape] : 0; zeiger_form_pruefen();
}
static const struct wp_cursor_shape_device_v1_interface cs_impl = { .destroy = destroy_res, .set_shape = cs_set };
static void csm_ptr(struct wl_client* c, struct wl_resource* r, uint32_t id, struct wl_resource* p) {
    struct wl_resource* g = wl_resource_create(c, &wp_cursor_shape_device_v1_interface, wl_resource_get_version(r), id);
    if (!g) { wl_client_post_no_memory(c); return; }
    wl_resource_set_implementation(g, &cs_impl, p, 0);
}
static void csm_tab(struct wl_client* c, struct wl_resource* r, uint32_t id, struct wl_resource* p) { (void)c; (void)r; (void)id; (void)p; }
static const struct wp_cursor_shape_manager_v1_interface csm_impl = { .destroy = destroy_res, .get_pointer = csm_ptr, .get_tablet_tool_v2 = csm_tab };
static void bind_csm(struct wl_client* c, void* d, uint32_t v, uint32_t id) { (void)d; struct wl_resource* r = wl_resource_create(c, &wp_cursor_shape_manager_v1_interface, v, id); if (!r) { wl_client_post_no_memory(c); return; } wl_resource_set_implementation(r, &csm_impl, 0, 0); }
/* ───── Gefangene Maus (relative-pointer + pointer-constraints) ─────
 * Die Eingabe liefert nur absolute Positionen. Bei "lock" wird die Position nach jeder Bewegung in die Mitte des Programmfensters
 * zurueckgesetzt (ioctl 0x4EF1 auf /dev/fb0), die Differenz geht als relative Bewegung an das Programm. "confine" haelt den Zeiger im Fenster. */
struct sperre { struct wl_resource* res; struct surf* s; int lock, aktiv, einmal; struct sperre* next; };
static struct sperre* sperren; static struct wl_resource* relptr[32]; static int nrelptr; static int sp_cx, sp_cy;
static void sperre_zentrum(void) { struct surf* s = fokus_zeiger; if (!s) return; sp_cx = s->ox + s->w / 2; sp_cy = s->oy + s->h / 2; if (fb_fd >= 0) ioctl(fb_fd, 0x4EF1, (long)((sp_cy << 16) | sp_cx)); px_ = sp_cx; py_ = sp_cy; }
static void sperre_loesen(struct sperre* p) { if (!p->aktiv) return; p->aktiv = 0; if (p->lock) sperre_aktiv = 0; if (p->lock) zwp_locked_pointer_v1_send_unlocked(p->res); else zwp_confined_pointer_v1_send_unconfined(p->res); if (p->einmal) { p->s = 0; } }
static void sperre_wechsel(struct surf* neu) {
    for (struct sperre* p = sperren; p; p = p->next) {
        if (p->aktiv && p->s != neu) sperre_loesen(p);
        if (!p->aktiv && p->s && p->s == neu && !(p->einmal && !p->s)) { p->aktiv = 1; if (p->lock) { sperre_aktiv = 1; zwp_locked_pointer_v1_send_locked(p->res); } else zwp_confined_pointer_v1_send_confined(p->res); }
    }
}
static int sperre_bewegt(void) {
    if (!fokus_zeiger) return 0;
    for (struct sperre* p = sperren; p; p = p->next) if (p->aktiv && p->s == fokus_zeiger) {
        if (p->lock) {
            if (!sp_cx) sperre_zentrum();
            int dx = px_ - sp_cx, dy = py_ - sp_cy;
            if (dx || dy) { for (int i = 0; i < nrelptr; i++) if (wl_resource_get_client(relptr[i]) == fokus_zeiger->client) { uint64_t t = (uint64_t)jetzt_ms() * 1000; zwp_relative_pointer_v1_send_relative_motion(relptr[i], (uint32_t)(t >> 32), (uint32_t)t, wl_fixed_from_int(dx), wl_fixed_from_int(dy), wl_fixed_from_int(dx), wl_fixed_from_int(dy)); }
                for (int i = 0; i < nzeiger; i++) if (wl_resource_get_client(zeiger[i]) == fokus_zeiger->client) zeiger_frame(zeiger[i]);
                sperre_zentrum(); }
            return 1;
        } else {
            struct surf* s = fokus_zeiger; int x = px_, y = py_;
            if (x < s->ox) x = s->ox; if (y < s->oy) y = s->oy; if (x >= s->ox + s->w) x = s->ox + s->w - 1; if (y >= s->oy + s->h) y = s->oy + s->h - 1;
            if (x != px_ || y != py_) { if (fb_fd >= 0) ioctl(fb_fd, 0x4EF1, (long)((y << 16) | x)); px_ = x; py_ = y; }
            return 0;
        }
    }
    sp_cx = 0; return 0;
}
static void sp_weg(struct wl_resource* r) { struct sperre* p = wl_resource_get_user_data(r); if (p->aktiv && p->lock) sperre_aktiv = 0; for (struct sperre** q = &sperren; *q; q = &(*q)->next) if (*q == p) { *q = p->next; break; } free(p); sp_cx = 0; }
static void sp_destroy(struct wl_client* c, struct wl_resource* r) { (void)c; wl_resource_destroy(r); }
static void sp_region(struct wl_client* c, struct wl_resource* r, struct wl_resource* reg) { (void)c; (void)r; (void)reg; }
static void sp_hint(struct wl_client* c, struct wl_resource* r, wl_fixed_t x, wl_fixed_t y) { (void)c; (void)r; (void)x; (void)y; }
static const struct zwp_locked_pointer_v1_interface lock_impl = { .destroy = sp_destroy, .set_cursor_position_hint = sp_hint, .set_region = sp_region };
static const struct zwp_confined_pointer_v1_interface conf_impl = { .destroy = sp_destroy, .set_region = sp_region };
static void pc_neu(struct wl_client* c, struct wl_resource* r, uint32_t id, struct wl_resource* sf, uint32_t lifetime, int lock) {
    struct sperre* p = calloc(1, sizeof *p); if (!p) { wl_client_post_no_memory(c); return; }
    p->res = wl_resource_create(c, lock ? &zwp_locked_pointer_v1_interface : &zwp_confined_pointer_v1_interface, wl_resource_get_version(r), id);
    if (!p->res) { free(p); wl_client_post_no_memory(c); return; }
    p->s = s_von(sf); p->lock = lock; p->einmal = lifetime == ZWP_POINTER_CONSTRAINTS_V1_LIFETIME_ONESHOT;
    wl_resource_set_implementation(p->res, lock ? (const void*)&lock_impl : (const void*)&conf_impl, p, sp_weg);
    p->next = sperren; sperren = p;
    if (fokus_zeiger == p->s) { p->aktiv = 1; if (lock) { sperre_aktiv = 1; sp_cx = 0; zwp_locked_pointer_v1_send_locked(p->res); } else zwp_confined_pointer_v1_send_confined(p->res); }
}
static void pc_lock(struct wl_client* c, struct wl_resource* r, uint32_t id, struct wl_resource* sf, struct wl_resource* ptr, struct wl_resource* reg, uint32_t lt) { (void)ptr; (void)reg; pc_neu(c, r, id, sf, lt, 1); }
static void pc_conf(struct wl_client* c, struct wl_resource* r, uint32_t id, struct wl_resource* sf, struct wl_resource* ptr, struct wl_resource* reg, uint32_t lt) { (void)ptr; (void)reg; pc_neu(c, r, id, sf, lt, 0); }
static const struct zwp_pointer_constraints_v1_interface pcm_impl = { .destroy = sp_destroy, .lock_pointer = pc_lock, .confine_pointer = pc_conf };
static void bind_pcm(struct wl_client* c, void* d, uint32_t v, uint32_t id) { (void)d; struct wl_resource* r = wl_resource_create(c, &zwp_pointer_constraints_v1_interface, v, id); if (!r) { wl_client_post_no_memory(c); return; } wl_resource_set_implementation(r, &pcm_impl, 0, 0); }
static void rel_weg(struct wl_resource* r) { for (int i = 0; i < nrelptr; i++) if (relptr[i] == r) { relptr[i] = relptr[--nrelptr]; return; } }
static const struct zwp_relative_pointer_v1_interface rel_impl = { .destroy = sp_destroy };
static void relm_get(struct wl_client* c, struct wl_resource* r, uint32_t id, struct wl_resource* ptr) {
    (void)ptr; struct wl_resource* g = wl_resource_create(c, &zwp_relative_pointer_v1_interface, wl_resource_get_version(r), id);
    if (!g) { wl_client_post_no_memory(c); return; }
    wl_resource_set_implementation(g, &rel_impl, 0, rel_weg); if (nrelptr < 32) relptr[nrelptr++] = g;
}
static const struct zwp_relative_pointer_manager_v1_interface relm_impl = { .destroy = sp_destroy, .get_relative_pointer = relm_get };
static void bind_relm(struct wl_client* c, void* d, uint32_t v, uint32_t id) { (void)d; struct wl_resource* r = wl_resource_create(c, &zwp_relative_pointer_manager_v1_interface, v, id); if (!r) { wl_client_post_no_memory(c); return; } wl_resource_set_implementation(r, &relm_impl, 0, 0); }
/* ───── Primaerauswahl (Mittelklick einfuegen) ───── */
struct psrc { struct wl_resource* res; char mime[8][64]; int n; };
static struct psrc* pauswahl; static struct wl_resource* pdevs[64]; static int npdev;
static void ps_offer(struct wl_client* c, struct wl_resource* r, const char* m) { (void)c; struct psrc* d = wl_resource_get_user_data(r); if (d && d->n < 8) snprintf(d->mime[d->n++], 64, "%s", m); }
static void ps_weg(struct wl_resource* r) { struct psrc* d = wl_resource_get_user_data(r); if (pauswahl == d) pauswahl = 0; free(d); }
static const struct zwp_primary_selection_source_v1_interface psrc_impl = { .offer = ps_offer, .destroy = sp_destroy };
static void po_recv(struct wl_client* c, struct wl_resource* r, const char* m, int32_t fd) { (void)c; struct psrc* d = wl_resource_get_user_data(r); if (d && d == pauswahl) zwp_primary_selection_source_v1_send_send(d->res, m, fd); close(fd); }
static const struct zwp_primary_selection_offer_v1_interface poff_impl = { .receive = po_recv, .destroy = sp_destroy };
static void pauswahl_senden(struct wl_resource* dev) {
    if (!pauswahl) { zwp_primary_selection_device_v1_send_selection(dev, 0); return; }
    struct wl_resource* o = wl_resource_create(wl_resource_get_client(dev), &zwp_primary_selection_offer_v1_interface, wl_resource_get_version(dev), 0); if (!o) return;
    wl_resource_set_implementation(o, &poff_impl, pauswahl, 0);
    zwp_primary_selection_device_v1_send_data_offer(dev, o);
    for (int i = 0; i < pauswahl->n; i++) zwp_primary_selection_offer_v1_send_offer(o, pauswahl->mime[i]);
    zwp_primary_selection_device_v1_send_selection(dev, o);
}
static void pauswahl_an_fokus(void) { if (!fokus_taste) return; for (int i = 0; i < npdev; i++) if (wl_resource_get_client(pdevs[i]) == fokus_taste->client) pauswahl_senden(pdevs[i]); }
static void pd_set(struct wl_client* c, struct wl_resource* r, struct wl_resource* s, uint32_t se) {
    (void)c; (void)r; (void)se; struct psrc* alt = pauswahl; pauswahl = s ? wl_resource_get_user_data(s) : 0;
    if (alt && alt != pauswahl) zwp_primary_selection_source_v1_send_cancelled(alt->res);
    pauswahl_an_fokus();
}
static void pd_weg(struct wl_resource* r) { for (int i = 0; i < npdev; i++) if (pdevs[i] == r) { pdevs[i] = pdevs[--npdev]; return; } }
static const struct zwp_primary_selection_device_v1_interface pdev_impl = { .set_selection = pd_set, .destroy = sp_destroy };
static void psm_src(struct wl_client* c, struct wl_resource* r, uint32_t id) {
    struct psrc* d = calloc(1, sizeof *d); struct wl_resource* g = wl_resource_create(c, &zwp_primary_selection_source_v1_interface, wl_resource_get_version(r), id);
    if (!g || !d) { free(d); wl_client_post_no_memory(c); return; } d->res = g; wl_resource_set_implementation(g, &psrc_impl, d, ps_weg);
}
static void psm_dev(struct wl_client* c, struct wl_resource* r, uint32_t id, struct wl_resource* seat) {
    (void)seat; struct wl_resource* g = wl_resource_create(c, &zwp_primary_selection_device_v1_interface, wl_resource_get_version(r), id);
    if (!g) { wl_client_post_no_memory(c); return; }
    wl_resource_set_implementation(g, &pdev_impl, 0, pd_weg); if (npdev < 64) pdevs[npdev++] = g;
    if (fokus_taste && wl_resource_get_client(g) == fokus_taste->client) pauswahl_senden(g);
}
static const struct zwp_primary_selection_device_manager_v1_interface psm_impl = { .create_source = psm_src, .get_device = psm_dev, .destroy = sp_destroy };
static void bind_psm(struct wl_client* c, void* d, uint32_t v, uint32_t id) { (void)d; struct wl_resource* r = wl_resource_create(c, &zwp_primary_selection_device_manager_v1_interface, v, id); if (!r) { wl_client_post_no_memory(c); return; } wl_resource_set_implementation(r, &psm_impl, 0, 0); }
static const struct wl_data_device_manager_interface ddm_impl = { .create_data_source = ddm_src, .get_data_device = ddm_dev };
static void bind_ddm(struct wl_client* c, void* d, uint32_t v, uint32_t id) {
    (void)d; struct wl_resource* r = wl_resource_create(c, &wl_data_device_manager_interface, v, id);
    if (!r) { wl_client_post_no_memory(c); return; }
    wl_resource_set_implementation(r, &ddm_impl, 0, 0);
}

static void keymap_laden(const char* pfad) {
    FILE* f = fopen(pfad, "r"); if (!f) { fprintf(stderr, "wlkomp: keine Tastaturbelegung (%s)\n", pfad); return; }
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    char* b = malloc((size_t)n + 1); if (!b || fread(b, 1, (size_t)n, f) != (size_t)n) { fclose(f); free(b); return; }
    b[n] = 0; fclose(f);
    keymap_fd = memfd_create("keymap", 0);
    if (keymap_fd < 0 || write(keymap_fd, b, (size_t)n + 1) != n + 1) { keymap_fd = -1; free(b); return; }
    keymap_size = (uint32_t)n + 1; free(b);
}

int main(int argc, char** argv) {
    const char* km = argc > 1 ? argv[1] : "/usr/share/win95os/de.xkb";
    if (!getenv("XDG_RUNTIME_DIR")) setenv("XDG_RUNTIME_DIR", "/tmp", 1);
    int fb = open("/dev/fb0", O_RDWR); if (fb < 0) { perror("/dev/fb0"); return 1; }
    fb_fd = fb;
    struct fb_var_screeninfo v; if (ioctl(fb, FBIOGET_VSCREENINFO, &v)) { perror("fb ioctl"); return 1; }
    FW = (int)v.xres; FH = (int)v.yres;
    fbm = mmap(0, (size_t)FW * FH * 4, PROT_READ | PROT_WRITE, MAP_SHARED, fb, 0);
    if (fbm == MAP_FAILED) { perror("mmap fb"); return 1; }
    bb = malloc((size_t)FW * FH * 4); if (!bb) return 1;
    int ev = open("/dev/input/event0", O_RDONLY | O_NONBLOCK); if (ev < 0) { perror("event0"); return 1; }
    keymap_laden(km);
    disp = wl_display_create(); if (!disp) { fprintf(stderr, "wlkomp: wl_display_create\n"); return 1; }
    const char* sock = wl_display_add_socket_auto(disp);
    if (!sock) { fprintf(stderr, "wlkomp: kein Socket\n"); return 1; }
    wl_display_init_shm(disp);
    wl_global_create(disp, &wl_compositor_interface, 4, 0, bind_comp);
    wl_global_create(disp, &wl_subcompositor_interface, 1, 0, bind_subc);
    wl_global_create(disp, &xdg_wm_base_interface, 2, 0, bind_wm);
    wl_global_create(disp, &wl_seat_interface, 5, 0, bind_seat);
    wl_global_create(disp, &wl_output_interface, 2, 0, bind_out);
    wl_global_create(disp, &wl_data_device_manager_interface, 3, 0, bind_ddm);
    wl_global_create(disp, &zxdg_decoration_manager_v1_interface, 1, 0, bind_decm);
    wl_global_create(disp, &wp_cursor_shape_manager_v1_interface, 1, 0, bind_csm);
    wl_global_create(disp, &zwp_relative_pointer_manager_v1_interface, 1, 0, bind_relm);
    wl_global_create(disp, &zwp_pointer_constraints_v1_interface, 1, 0, bind_pcm);
    wl_global_create(disp, &zwp_primary_selection_device_manager_v1_interface, 1, 0, bind_psm);
    printf("wlkomp: bereit, WAYLAND_DISPLAY=%s (%dx%d), Beenden mit Strg+Alt+Q\n", sock, FW, FH); fflush(stdout);
    struct wl_event_loop* loop = wl_display_get_event_loop(disp);
    while (!beenden) {
        wl_event_loop_dispatch(loop, 16);
        eingabe_lesen(ev);
        if (dirty) { dirty = 0; neu_zeichnen(); uint32_t t = jetzt_ms(); for (int i = 0; i < nz; i++) frames_senden(z[i], t); }
        else { uint32_t t = jetzt_ms(); for (int i = 0; i < nz; i++) frames_senden(z[i], t); }
        wl_display_flush_clients(disp);
    }
    wl_display_destroy(disp);
    return 0;
}
