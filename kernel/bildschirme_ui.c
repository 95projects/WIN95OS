/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * bildschirme_ui.c - Systemsteuerung > Bildschirme (Uebersicht ueber die erkannten Bildschirme).
 *
 * Reine Anzeige: Lage und Groesse jedes Bildschirms im erweiterten Desktop. Bildschirme werden beim Start vom
 * Bootloader gefunden (je ein UEFI-Framebuffer, kein GPU-Treiber); die Anordnung ist fest (nebeneinander).
 */
#include "programme.h"
#include "wm.h"
#include "framebuffer.h"
#include "widgets.h"
#include "string.h"
#include "monitore.h"

#define BS_W 460
#define BS_H 380

static int bs_win = -1;
WM_ID_REG(bs_win)
static int bs_wahl = 0;               /* gewaehlter Platz (0 = Hauptbildschirm) */
static const char* bs_hinweis = "";
#define BS_KARTE_B 400
#define BS_KARTE_H 110

static void app(char* d, const char* s, int max) { int n = (int)strlen(d), i = 0; while (s[i] && n < max - 1) d[n++] = s[i++]; d[n] = 0; }
static void app_u(char* d, unsigned v, int max) { char t[12]; int n = 0; if (!v) t[n++] = '0'; while (v) { t[n++] = (char)('0' + v % 10); v /= 10; } char o[12]; int k = 0; while (n) o[k++] = t[--n]; o[k] = 0; app(d, o, max); }

static void bs_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    (void)id;
    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);
    int n = monitore_zahl();
    char z[96];

    /* Kleine Karte des erweiterten Desktops */
    uint32_t dw, dh; monitore_flaeche(&dw, &dh);
    uint32_t kw = 400, kh = 110;
    uint32_t mass = (dw * 100u) / kw; uint32_t m2 = (dh * 100u) / kh; if (m2 > mass) mass = m2; if (mass < 1) mass = 1;
    fb_fill_rect(x + 8, y + 8, kw + 4, kh + 4, 0x00808080);
    for (int i = 0; i < n; i++) {
        const struct monitor* m = monitor_hole(i);
        uint32_t rx = x + 10 + ((uint32_t)m->x * 100u) / mass, ry = y + 10 + ((uint32_t)m->y * 100u) / mass;
        uint32_t rw = (m->breite * 100u) / mass, rh = (m->hoehe * 100u) / mass;
        fb_fill_rect(rx, ry, rw, rh, i == 0 ? 0x00008080 : 0x00606060);
        fb_draw_rect(rx, ry, rw, rh, 0x00FFFFFF);
        if (i == bs_wahl) { fb_draw_rect(rx + 1, ry + 1, rw - 2, rh - 2, 0x00FFFF00); fb_draw_rect(rx + 2, ry + 2, rw - 4, rh - 4, 0x00FFFF00); }
        z[0] = 0; app_u(z, (unsigned)(i + 1), sizeof z);
        wg_text(rx + rw / 2 - 4, ry + rh / 2 - 8, z, 0);
    }

    wg_text(x + 8, y + 132, n > 1 ? "Erweiterter Desktop" : "Ein Bildschirm erkannt", 0);
    for (int i = 0; i < n && i < 8; i++) {
        const struct monitor* m = monitor_hole(i);
        z[0] = 0;
        app_u(z, (unsigned)(i + 1), sizeof z); app(z, i == 0 ? " (Haupt): " : ": ", sizeof z);
        app_u(z, m->breite, sizeof z); app(z, "x", sizeof z); app_u(z, m->hoehe, sizeof z);
        app(z, ", Lage ", sizeof z); app_u(z, (unsigned)m->x, sizeof z); app(z, ",", sizeof z); app_u(z, (unsigned)m->y, sizeof z);
        wg_text(x + 8, y + 152 + i * 16, z, 0);
    }
    if (n > 1) {
        wg_knopf(x + 8, y + 152 + (n < 8 ? n : 8) * 16 + 4, 200, WG_KNOPF_H, "Zum Hauptbildschirm machen", 0, bs_wahl != 0);
        if (bs_hinweis[0]) wg_text(x + 216, y + 152 + (n < 8 ? n : 8) * 16 + 10, bs_hinweis, 1);
    }
    int32_t uy = (int32_t)y + 152 + (n < 8 ? n : 8) * 16 + 8 + (n > 1 ? 26 : 0);
    wg_text(x + 8, uy,      "Jeder Bildschirm hat seine eigene Taskleiste.", 1);
    wg_text(x + 8, uy + 16, "Start-Menue, Schnellstart und Uhr: Hauptbildschirm.", 1);
    wg_text(x + 8, uy + 32, "Bildschirme werden beim Start erkannt.", 1);
    if (n > 1) wg_text(x + 8, uy + 48, "Mit mehreren Bildschirmen: Skalierung und Drehung aus.", 1);
}

static void bs_event(int id, int type, int p1, int p2) {
    (void)p1; (void)p2;
    if (type == WM_EVENT_CLOSE) { wm_destroy_window(id); bs_win = -1; return; }
    if (type != WM_EVENT_CLICK) return;
    int n = monitore_zahl();
    if (n < 2) return;
    int32_t ox, oy; wm_client_offset(id, &ox, &oy);
    int32_t rx = p1 - ox, ry = p2 - oy;
    uint32_t dw, dh; monitore_flaeche(&dw, &dh);
    uint32_t mass = (dw * 100u) / BS_KARTE_B; uint32_t m2 = (dh * 100u) / BS_KARTE_H; if (m2 > mass) mass = m2; if (mass < 1) mass = 1;
    for (int i = 0; i < n; i++) {
        const struct monitor* m = monitor_hole(i);
        int32_t kx = 10 + (int32_t)(((uint32_t)m->x * 100u) / mass), ky = 10 + (int32_t)(((uint32_t)m->y * 100u) / mass);
        int32_t kw = (int32_t)((m->breite * 100u) / mass), kh = (int32_t)((m->hoehe * 100u) / mass);
        if (rx >= kx && rx < kx + kw && ry >= ky && ry < ky + kh) { bs_wahl = i; bs_hinweis = ""; wm_mark_dirty(); return; }
    }
    int32_t by = 152 + (n < 8 ? n : 8) * 16 + 4;
    if (bs_wahl != 0 && wg_knopf_getroffen(8, by, 200, WG_KNOPF_H, rx, ry)) {
        bs_hinweis = monitore_haupt_speichern(monitor_platz_nummer(bs_wahl)) == 0 ? "Wirkt nach dem Neustart." : "Speichern fehlgeschlagen.";
        wm_mark_dirty();
    }
}

void programm_bildschirme_open(void) {
    if (bs_win >= 0) { wm_focus_window(bs_win); return; }
    bs_wahl = 0; bs_hinweis = "";
    bs_win = wm_create_window("Bildschirme", 170, 50, BS_W, BS_H, 0);
    if (bs_win >= 0) { wm_set_paint_callback(bs_win, bs_paint); wm_set_event_callback(bs_win, bs_event); }
}
