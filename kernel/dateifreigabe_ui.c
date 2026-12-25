/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * dateifreigabe_ui.c - Systemsteuerung > Dateifreigabe: einen Ordner im Netzwerk freigeben (Win95OS-Ordnerfreigabe,
 * Server: netzwerkordner.c). Gegenstelle ist ein anderes Win95OS (Systemsteuerung > Netzlaufwerke, Adresse = IP[:Port]).
 * Windows, Linux und macOS koennen diese Freigabe nicht einbinden: es ist ein eigenes Protokoll, kein SMB.
 *
 * Einstellungen in C:\WIN95OS\DATEIFREIGABE.CFG (ORDNER, PORT, NURLESEN, AUTOSTART). Kein Kennwort, keine Verschluesselung:
 * "Nur lesen" ist deshalb vorgewaehlt.
 */
#include "programme.h"
#include "netzwerkordner.h"
#include "vncserver.h"
#include "richtlinien.h"
#include "ip.h"
#include "netdev.h"
#include "tcp.h"
#include "vfs.h"
#include "wm.h"
#include "framebuffer.h"
#include "widgets.h"
#include "string.h"
#include "timer.h"
#include "config.h"
#include "sprache.h"
#include "heap.h"
#include "tls.h"

#define DF_W 480
#define DF_H 372
#define DF_CFG "C:\\WIN95OS\\SYSTEM\\DATEIFREIGABE.CFG"

static int df_win = -1;
WM_ID_REG(df_win)
static struct wg_textfeld df_ordner, df_port;
static int df_nur_lesen = 1, df_autostart, df_https = 1, df_details;
static int df_geladen, df_autostart_geprueft;
static char df_status[160];

static void app(char* d, const char* s, int max) { int n = (int)strlen(d), i = 0; while (s[i] && n < max - 1) d[n++] = s[i++]; d[n] = 0; }
static void app_u(char* d, unsigned v, int max) { char t[12]; int n = 0; if (!v) t[n++] = '0'; while (v) { t[n++] = (char)('0' + v % 10); v /= 10; } char o[12]; int k = 0; while (n) o[k++] = t[--n]; o[k] = 0; app(d, o, max); }

static uint16_t df_port_zahl(void) {
    unsigned v = 0; for (uint32_t i = 0; i < df_port.laenge; i++) v = v * 10 + (unsigned)(df_port.text[i] - '0');
    if (v < 1 || v > 65535) v = NETZWERKORDNER_PORT;
    return (uint16_t)v;
}

static void df_laden(void) {
    if (df_geladen) return;
    df_geladen = 1;
    wg_textfeld_init(&df_ordner, "C:\\Freigabe");
    wg_textfeld_init(&df_port, "8095");
    struct config_datei* c = (struct config_datei*)kmalloc(sizeof *c);
    if (!c) return;
    if (config_laden(DF_CFG, c) == 0) {
        const char* v;
        if ((v = config_wert(c, "ORDNER")) && v[0]) wg_textfeld_init(&df_ordner, v);
        if ((v = config_wert(c, "PORT")) && v[0]) wg_textfeld_init(&df_port, v);
        if ((v = config_wert(c, "NURLESEN"))) df_nur_lesen = v[0] != 'N';
        if ((v = config_wert(c, "AUTOSTART"))) df_autostart = v[0] == 'J';
        if ((v = config_wert(c, "HTTPS"))) df_https = v[0] != 'N';
    }
    kfree(c);
}

static void df_speichern(void) {
    struct config_datei* c = (struct config_datei*)kmalloc(sizeof *c);
    if (!c) return;
    config_laden(DF_CFG, c);
    char p[8]; p[0] = 0; app_u(p, df_port_zahl(), sizeof p);
    config_setzen(c, "ORDNER", df_ordner.text);
    config_setzen(c, "PORT", p);
    config_setzen(c, "NURLESEN", df_nur_lesen ? "J" : "N");
    config_setzen(c, "AUTOSTART", df_autostart ? "J" : "N");
    config_setzen(c, "HTTPS", df_https ? "J" : "N");
    config_speichern(DF_CFG, c);
    kfree(c);
}

static void df_status_setzen(const char* t) { df_status[0] = 0; app(df_status, t, sizeof df_status); }

static int df_einschalten(int still) {
    struct netdev* dev = netdev_get(0);
    if (!dev) { df_status_setzen("Keine Netzwerkkarte gefunden."); return -1; }
    if (vnc_server_laeuft()) { df_status_setzen("Die Bildschirmfreigabe ist an und belegt den einzigen Lauscher. Erst sie ausschalten."); return -1; }
    if (df_ordner.laenge < 2 || df_ordner.text[1] != ':') { df_status_setzen("Der Ordner braucht einen Laufwerksbuchstaben, z.B. C:\\Freigabe."); return -1; }
    char pfad[VFS_MAX_PATH]; int n = 0;
    for (uint32_t i = 0; i < df_ordner.laenge && n < VFS_MAX_PATH - 1; i++) pfad[n++] = df_ordner.text[i] == '/' ? '\\' : df_ordner.text[i];
    pfad[n] = 0;
    if (!vfs_exists(pfad) && !(n == 3 && pfad[2] == '\\')) {
        if (vfs_mkdir(pfad) != 0) { df_status_setzen("Der Ordner fehlt und liess sich nicht anlegen."); return -1; }
        df_status_setzen("Der Ordner hat gefehlt und wurde angelegt.");
    } else if (!still) df_status[0] = 0;
    if (!still) df_speichern();
    netzwerkordner_wurzel_setzen(pfad, df_nur_lesen);
    int r = netzwerkordner_dienst_starten(dev, df_port_zahl(), df_https);
    if (r == -2) { df_status_setzen("Verschluesselt geht nicht: keine eigene TLS-Identitaet (siehe Details >>)."); return -1; }
    if (r != 0) { df_status_setzen("Die Freigabe liess sich nicht starten."); return -1; }
    return 0;
}

static void df_ausschalten(void) { netzwerkordner_server_stoppen(); df_status[0] = 0; }

static void df_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    (void)id;
    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);
    int an = netzwerkordner_laeuft();
    int32_t X = (int32_t)x, Y = (int32_t)y;
    wg_text(X, Y, "Gibt einen Ordner dieses Computers im Netzwerk frei.", 0);
    wg_text(X, Y + 16, "Einbinden kann ihn ein anderes Win95OS (Netzlaufwerke),", 0);
    wg_text(X, Y + 32, "ansehen und herunterladen jeder Browser (Adresse unten).", 1);

    wg_text(X, Y + 62, "Ordner:", 0);
    wg_textfeld_zeichnen(&df_ordner, X + 90, Y + 58, 330);
    wg_text(X, Y + 90, "Port:", 0);
    wg_textfeld_zeichnen(&df_port, X + 90, Y + 86, 70);
    wg_haekchen(X, Y + 118, "Nur lesen (Aenderungen von aussen werden abgelehnt)", df_nur_lesen, !an);
    wg_haekchen(X, Y + 140, "Beim Start von Win95OS automatisch einschalten", df_autostart, 1);
    wg_haekchen(X + 250, Y + 90, "Verschluesselt (HTTPS)", df_https, !an);
    wg_knopf(X, Y + 170, 140, WG_KNOPF_H, an ? "Ausschalten" : "Einschalten", 0, 1);
    wg_knopf(X + 300, Y + 170, 120, WG_KNOPF_H, df_details ? "Details <<" : "Details >>", 0, 1);

    wg_gruppe(X, Y + 208, DF_W - 24, 90, "Zustand");
    char z[160];
    z[0] = 0; app(z, tr("Status: "), sizeof z); app(z, an ? tr("Freigabe laeuft") : tr("Aus"), sizeof z);
    wg_text(X + 10, Y + 228, z, 0);
    const struct ip_konfig* k = ip_konfig_get();
    z[0] = 0; app(z, tr("Adresse: "), sizeof z);
    if (k && k->konfiguriert) {
        if (an ? netzwerkordner_verschluesselt() : df_https) app(z, "https://", sizeof z);
        for (int i = 0; i < 4; i++) { app_u(z, k->ip[i], sizeof z); if (i < 3) app(z, ".", sizeof z); }
        app(z, ":", sizeof z); app_u(z, df_port_zahl(), sizeof z);
    } else app(z, tr("(noch keine Netzwerkadresse)"), sizeof z);
    wg_text(X + 10, Y + 248, z, 0);
    z[0] = 0; app(z, tr("Bearbeitete Anfragen: "), sizeof z); app_u(z, netzwerkordner_anfragen(), sizeof z);
    wg_text(X + 10, Y + 268, z, 1);

    if (df_details) {
        /* Fingerabdruck der eigenen TLS-Identitaet: zum Vergleich auf der Gegenseite (Netzlaufwerke, Browser) */
        uint8_t fp[32];
        if (tls_server_fingerabdruck(fp) == 0) {
            char t[100]; tls_fingerabdruck_text(fp, 32, t);
            char a1[50]; int i = 0; for (; i < 47 && t[i]; i++) a1[i] = t[i]; a1[i] = 0;
            wg_text(X, Y + 306, "Fingerabdruck (SHA-256):", 0);
            wg_text(X, Y + 322, a1, 0);
            wg_text(X, Y + 338, t + 48, 0);
        } else wg_text(X, Y + 306, "Keine eigene TLS-Identitaet vorhanden.", 0);
        return;
    }
    if (df_status[0]) wg_text(X, Y + 306, tr(df_status), 0);
    if (an ? netzwerkordner_verschluesselt() : df_https) {
        wg_text(X, Y + 326, "Verschluesselt, aber ohne Kennwort: jeder im Netz,", 1);
        wg_text(X, Y + 342, "der die Adresse kennt, kann den Ordner lesen.", 1);
    } else {
        wg_text(X, Y + 326, "Kein Kennwort und keine Verschluesselung: jeder im", 1);
        wg_text(X, Y + 342, "Netz erreicht den Ordner und kann mitlesen.", 1);
    }
}

static void df_event(int id, int type, int p1, int p2) {
    if (type == WM_EVENT_CLOSE) { wm_destroy_window(id); df_win = -1; return; }
    int an = netzwerkordner_laeuft();
    if (type == WM_EVENT_KEY) {
        struct wg_textfeld* f = df_ordner.aktiv ? &df_ordner : (df_port.aktiv ? &df_port : 0);
        if (!f || an) return;
        char c = (char)p1;
        if (c == '\t') { df_ordner.aktiv = !df_ordner.aktiv; df_port.aktiv = !df_ordner.aktiv; wm_mark_dirty(); return; }
        int druckbar = c >= 32 && c < 127;
        if (f == &df_port && druckbar && (c < '0' || c > '9' || f->laenge >= 5)) return;
        if (wg_textfeld_taste(f, c)) { df_speichern(); wm_mark_dirty(); }
        return;
    }
    if (type != WM_EVENT_CLICK) return;
    int32_t ox, oy; wm_client_offset(id, &ox, &oy);
    int32_t rx = p1 - ox, ry = p2 - oy;
    if (wg_textfeld_getroffen(90, 58, 330, rx, ry) && !an) { df_ordner.aktiv = 1; df_port.aktiv = 0; }
    else if (wg_textfeld_getroffen(90, 86, 70, rx, ry) && !an) { df_port.aktiv = 1; df_ordner.aktiv = 0; }
    else {
        df_ordner.aktiv = df_port.aktiv = 0;
        if (!an && wg_haekchen_getroffen(0, 118, "Nur lesen (Aenderungen von aussen werden abgelehnt)", rx, ry)) { df_nur_lesen = !df_nur_lesen; df_speichern(); }
        else if (wg_haekchen_getroffen(0, 140, "Beim Start von Win95OS automatisch einschalten", rx, ry)) { df_autostart = !df_autostart; df_speichern(); }
        else if (!an && wg_haekchen_getroffen(250, 90, "Verschluesselt (HTTPS)", rx, ry)) { df_https = !df_https; df_speichern(); }
        else if (wg_knopf_getroffen(300, 170, 120, WG_KNOPF_H, rx, ry)) df_details = !df_details;
        else if (wg_knopf_getroffen(0, 170, 140, WG_KNOPF_H, rx, ry)) { if (an) df_ausschalten(); else df_einschalten(0); }
    }
    wm_mark_dirty();
}

void programm_dateifreigabe_open(void) {
    if (!richtlinie_erlaubt(RL_KEIN_NETZWERK)) return;
    df_laden();
    if (df_win >= 0) { wm_focus_window(df_win); return; }
    df_win = wm_create_window("Dateifreigabe", 100, 40, DF_W, DF_H + 24, 0);
    if (df_win >= 0) { wm_set_paint_callback(df_win, df_paint); wm_set_event_callback(df_win, df_event); }
    wm_mark_dirty();
}

/* Aus der Hauptschleife: Selbststart, und im laufenden Betrieb eingehende Anfragen bedienen (nicht blockierend, wenn keine da ist). */
void dateifreigabe_ui_tick(void) {
    if (!df_autostart_geprueft && timer_get_ticks() > 900) {   /* etwas nach der Bildschirmfreigabe (800), damit Netz und Laufwerke stehen */
        df_autostart_geprueft = 1;
        df_laden();
        if (df_autostart && !netzwerkordner_laeuft()) df_einschalten(1);
    }
    if (netzwerkordner_laeuft()) {
        static uint32_t letzte_anfragen;
        if (!netzwerkordner_dienst_aktiv() && tcp_eingehend_bereit()) netzwerkordner_server_bedienen(50);   /* nur alter Weg (Shell) */
        uint32_t a = netzwerkordner_anfragen();
        if (a != letzte_anfragen) { letzte_anfragen = a; if (df_win >= 0) wm_mark_dirty(); }
    }
}
