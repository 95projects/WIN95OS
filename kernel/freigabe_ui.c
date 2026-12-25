/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * freigabe_ui.c - Systemsteuerung > Bildschirmfreigabe (Oberflaeche zum VNC-Server in vncserver.c).
 *
 * Einstellungen in C:\WIN95OS\FREIGABE.CFG (PORT, KENNWORT, NURANSICHT, AUTOSTART). Das Kennwort liegt dort im
 * Klartext - das VNC-Verfahren braucht es im Klartext, und die Datei ist nicht verschluesselt.
 */
#include "programme.h"
#include "vncserver.h"
#include "ip.h"
#include "wm.h"
#include "framebuffer.h"
#include "widgets.h"
#include "string.h"
#include "timer.h"
#include "config.h"
#include "sprache.h"
#include "heap.h"

#define FG_W 480
#define FG_H 352
#define FG_CFG "C:\\WIN95OS\\SYSTEM\\FREIGABE.CFG"

static int fg_win = -1;
WM_ID_REG(fg_win)
static struct wg_textfeld fg_port, fg_kw;
static int fg_nur_ansicht, fg_autostart;
static int fg_geladen, fg_autostart_geprueft;
static uint32_t fg_version_alt = 0xFFFFFFFFu;

static void app(char* d, const char* s, int max) { int n = (int)strlen(d), i = 0; while (s[i] && n < max - 1) d[n++] = s[i++]; d[n] = 0; }
static void app_u(char* d, unsigned v, int max) { char t[12]; int n = 0; if (!v) t[n++] = '0'; while (v) { t[n++] = (char)('0' + v % 10); v /= 10; } char o[12]; int k = 0; while (n) o[k++] = t[--n]; o[k] = 0; app(d, o, max); }

static uint16_t fg_port_zahl(void) {
    unsigned v = 0; for (uint32_t i = 0; i < fg_port.laenge; i++) v = v * 10 + (unsigned)(fg_port.text[i] - '0');
    if (v < 1 || v > 65535) v = VNC_PORT_STANDARD;
    return (uint16_t)v;
}

static void fg_laden(void) {
    if (fg_geladen) return;
    fg_geladen = 1;
    wg_textfeld_init(&fg_port, "5900");
    wg_textfeld_init(&fg_kw, "");
    fg_kw.maskiert = 1;
    struct config_datei* c = (struct config_datei*)kmalloc(sizeof *c);
    if (!c) return;
    if (config_laden(FG_CFG, c) == 0) {
        const char* v;
        if ((v = config_wert(c, "PORT")) && v[0]) wg_textfeld_init(&fg_port, v);
        if ((v = config_wert(c, "KENNWORT"))) { wg_textfeld_init(&fg_kw, v); fg_kw.maskiert = 1; }
        if ((v = config_wert(c, "NURANSICHT"))) fg_nur_ansicht = v[0] == 'J';
        if ((v = config_wert(c, "AUTOSTART"))) fg_autostart = v[0] == 'J';
    }
    kfree(c);
}

static void fg_speichern(void) {
    struct config_datei* c = (struct config_datei*)kmalloc(sizeof *c);
    if (!c) return;
    config_laden(FG_CFG, c);
    char p[8]; p[0] = 0; app_u(p, fg_port_zahl(), sizeof p);
    config_setzen(c, "PORT", p);
    config_setzen(c, "KENNWORT", fg_kw.text);
    config_setzen(c, "NURANSICHT", fg_nur_ansicht ? "J" : "N");
    config_setzen(c, "AUTOSTART", fg_autostart ? "J" : "N");
    config_speichern(FG_CFG, c);
    kfree(c);
}

static void fg_einschalten(void) {
    fg_speichern();
    vnc_server_starten(fg_port_zahl(), fg_kw.text, fg_nur_ansicht);
}

static void fg_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    (void)id;
    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);
    int an = vnc_server_laeuft();
    int32_t X = (int32_t)x, Y = (int32_t)y;
    wg_text(X, Y, "Gibt den Bildschirm dieses Computers fuer ein", 0);
    wg_text(X, Y + 16, "VNC-Programm im Netzwerk frei (z. B. Remote Desktop,", 0);

    wg_text(X, Y + 32, "TigerVNC, RealVNC).", 0);
    wg_text(X, Y + 50, "Port:", 0);
    wg_textfeld_zeichnen(&fg_port, X + 90, Y + 46, 70);
    wg_text(X, Y + 78, "Kennwort:", 0);
    wg_textfeld_zeichnen(&fg_kw, X + 90, Y + 74, 130);
    wg_text(X + 230, Y + 78, "(max. 8, leer = keines)", 1);
    wg_haekchen(X, Y + 106, "Betrachter darf nur zusehen, nichts bedienen", fg_nur_ansicht, !an);
    wg_haekchen(X, Y + 128, "Beim Start von Win95OS automatisch einschalten", fg_autostart, 1);

    wg_knopf(X, Y + 158, 140, WG_KNOPF_H, an ? "Ausschalten" : "Einschalten", 0, 1);
    wg_knopf(X + 150, Y + 158, 160, WG_KNOPF_H, "Betrachter trennen", 0, vnc_server_verbunden());

    wg_gruppe(X, Y + 196, FG_W - 24, 86, "Zustand");
    char z[120];
    z[0] = 0; app(z, tr("Status: "), sizeof z); app(z, tr(vnc_server_status()), sizeof z);
    wg_text(X + 10, Y + 216, z, 0);
    const struct ip_konfig* k = ip_konfig_get();
    z[0] = 0; app(z, tr("Adresse fuer den Betrachter: "), sizeof z);
    if (k && k->konfiguriert) {
        for (int i = 0; i < 4; i++) { app_u(z, k->ip[i], sizeof z); if (i < 3) app(z, ".", sizeof z); }
        app(z, ":", sizeof z); app_u(z, fg_port_zahl(), sizeof z);
    } else app(z, tr("(noch keine Netzwerkadresse)"), sizeof z);
    wg_text(X + 10, Y + 236, z, 0);
    z[0] = 0; app(z, tr("Gesendet in dieser Sitzung: "), sizeof z); app_u(z, vnc_server_bytes(), sizeof z); app(z, " KiB", sizeof z);
    wg_text(X + 10, Y + 256, z, 1);

    wg_text(X, Y + 290, "Achtung: Die Verbindung ist nicht verschluesselt. Nur im", 1);
    wg_text(X, Y + 306, "vertrauten Netz nutzen und ein Kennwort setzen.", 1);
}

static void fg_event(int id, int type, int p1, int p2) {
    if (type == WM_EVENT_CLOSE) { wm_destroy_window(id); fg_win = -1; return; }
    int an = vnc_server_laeuft();
    if (type == WM_EVENT_KEY) {
        struct wg_textfeld* f = fg_port.aktiv ? &fg_port : (fg_kw.aktiv ? &fg_kw : 0);
        if (!f || an) return;
        char c = (char)p1;
        int druckbar = c >= 32 && c < 127;
        if (f == &fg_port && druckbar && (c < '0' || c > '9' || f->laenge >= 5)) return;
        if (f == &fg_kw && druckbar && f->laenge >= 8) return;
        if (wg_textfeld_taste(f, c)) { fg_speichern(); wm_mark_dirty(); }
        return;
    }
    if (type != WM_EVENT_CLICK) return;
    int32_t ox, oy; wm_client_offset(id, &ox, &oy);
    int32_t rx = p1 - ox, ry = p2 - oy;
    if (wg_textfeld_getroffen(90, 46, 70, rx, ry) && !an) { fg_port.aktiv = 1; fg_kw.aktiv = 0; }
    else if (wg_textfeld_getroffen(90, 74, 130, rx, ry) && !an) { fg_kw.aktiv = 1; fg_port.aktiv = 0; }
    else {
        fg_port.aktiv = fg_kw.aktiv = 0;
        if (!an && wg_haekchen_getroffen(0, 106, "Betrachter darf nur zusehen, nichts bedienen", rx, ry)) { fg_nur_ansicht = !fg_nur_ansicht; fg_speichern(); }
        else if (wg_haekchen_getroffen(0, 128, "Beim Start von Win95OS automatisch einschalten", rx, ry)) { fg_autostart = !fg_autostart; fg_speichern(); }
        else if (wg_knopf_getroffen(0, 158, 140, WG_KNOPF_H, rx, ry)) { if (an) vnc_server_stoppen(); else fg_einschalten(); }
        else if (wg_knopf_getroffen(150, 158, 160, WG_KNOPF_H, rx, ry) && vnc_server_verbunden()) vnc_server_trennen();
    }
    wm_mark_dirty();
}

void programm_freigabe_open(void) {
    fg_laden();
    if (fg_win >= 0) { wm_focus_window(fg_win); return; }
    fg_win = wm_create_window("Bildschirmfreigabe", 100, 40, FG_W, FG_H, 0);
    if (fg_win >= 0) { wm_set_paint_callback(fg_win, fg_paint); wm_set_event_callback(fg_win, fg_event); }
    wm_mark_dirty();
}

/* Aus der Hauptschleife: Selbststart, Fenster/Tray auffrischen, Strg+Alt+Entf des Betrachters. */
void freigabe_ui_tick(void) {
    if (!fg_autostart_geprueft && timer_get_ticks() > 800) {   /* ca. 8 s nach dem Start: Laufwerke und Netz stehen */
        fg_autostart_geprueft = 1;
        fg_laden();
        if (fg_autostart) fg_einschalten();
    }
    uint32_t v = vnc_server_version();
    if (v != fg_version_alt) { fg_version_alt = v; wm_mark_dirty(); }
    if (vnc_server_strgaltentf_abholen()) programm_taskmgr_open();
    if (fg_win >= 0 && vnc_server_verbunden()) {
        static uint64_t letzte;
        uint64_t t = timer_get_ticks();
        if (t - letzte >= 100) { letzte = t; wm_mark_dirty(); }   /* Zaehler "Gesendet" auffrischen */
    }
}
