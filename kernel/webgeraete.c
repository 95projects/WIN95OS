/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * webgeraete.c — Unterbau fuer WebUSB / WebHID / Web Serial (siehe webgeraete.h): Auswahlfenster, USB-Zugriff ueber usb_hc_ops, serielle Ports.
 */
#include <stdint.h>
#include "webgeraete.h"
#include "wm.h"
#include "widgets.h"
#include "framebuffer.h"
#include "string.h"
#include "usb.h"
#include "usb_hid_touchpad.h"
#include "serial.h"
#include "io.h"
#include "timer.h"
#include "bt.h"
#include "webrtc.h"
#include "webcodecs.h"
#include "webtransport.h"
#include "browserdaten.h"
#include "bt_l2cap.h"

/* ───────── Auswahlfenster ───────── */
#define WW_MAX 16
#define WW_BREITE 460
#define WW_HOEHE  300

static int ww_win = -1;
WM_ID_REG(ww_win)
static struct wg_liste ww_liste;
static const char* ww_eintraege[WW_MAX];
static char ww_zeilen[WW_MAX][72];
static char ww_titel[96];
static char ww_hinweis[64];
static int ww_anzahl;
static int ww_stand = 0;   /* 0 frei, 1 offen, 2 abgebrochen, 3 gewaehlt */
static int ww_wahl = -1;
static int ww_ziel = 0;   /* 0..3 Geraet, 4 Berechtigung, 5 Passkey */

static void ww_zu(int id) { wm_destroy_window(id); ww_win = -1; wm_mark_dirty(); }

static void ww_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    (void)id;
    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);
    wg_text((int32_t)x + 8, (int32_t)y + 8, ww_titel, 0);
    wg_text((int32_t)x + 8, (int32_t)y + 26, ww_anzahl ? ww_hinweis : "Es wurde nichts gefunden.", 0);
    wg_liste_zeichnen(&ww_liste, (int32_t)x + 8, (int32_t)y + 44, w - 16, h - 44 - 40);
    wg_knopf((int32_t)x + 8, (int32_t)y + (int32_t)h - 32, 100, WG_KNOPF_H, ww_ziel == 5 ? "Erlauben" : (ww_ziel == 4 ? "Bestaetigen" : "Verbinden"), 0, ww_liste.ausgewaehlt >= 0);
    wg_knopf((int32_t)x + (int32_t)w - 108, (int32_t)y + (int32_t)h - 32, 100, WG_KNOPF_H, "Abbrechen", 0, 1);
}

static void ww_fertig(int id, int wahl) { ww_wahl = wahl; ww_stand = wahl >= 0 ? 3 : 2; ww_zu(id); }

static void ww_event(int id, int type, int p1, int p2) {
    if (type == WM_EVENT_CLOSE) { ww_fertig(id, -1); return; }
    if (type == WM_EVENT_KEY) { if ((char)p1 == '\n' || (char)p1 == '\r') { if (ww_liste.ausgewaehlt >= 0) ww_fertig(id, ww_liste.ausgewaehlt); } else if ((char)p1 == 27) ww_fertig(id, -1); return; }
    if (type != WM_EVENT_CLICK) return;
    int32_t ox, oy; wm_client_offset(id, &ox, &oy);
    int32_t rx = p1 - ox, ry = p2 - oy;
    int32_t cx, cy; uint32_t cw, ch; wm_get_client_rect(id, &cx, &cy, &cw, &ch); (void)cx; (void)cy;
    if (wg_liste_klick(&ww_liste, 8, 44, cw - 16, ch - 44 - 40, rx, ry) >= 0) { wm_mark_dirty(); return; }
    if (ww_liste.ausgewaehlt >= 0 && wg_knopf_getroffen(8, (int32_t)ch - 32, 100, WG_KNOPF_H, rx, ry)) { ww_fertig(id, ww_liste.ausgewaehlt); return; }
    if (wg_knopf_getroffen((int32_t)cw - 108, (int32_t)ch - 32, 100, WG_KNOPF_H, rx, ry)) ww_fertig(id, -1);
}

static int wahl_start(int ziel, const uint8_t* in, uint32_t n) {
    if (ww_stand == 1) return -1;
    static const char* const name[4] = { "USB-Geraet", "HID-Geraet", "Serieller Anschluss", "Bluetooth-Geraet" };
    ww_anzahl = 0; ww_titel[0] = 0;
    uint32_t i = 0; int zeile = -1; uint32_t q = 0;
    for (; i <= n; i++) {
        char c = i < n ? (char)in[i] : '\n';
        if (c == '\n') {
            if (zeile == -1) ww_titel[q] = 0;
            else if (ww_anzahl < WW_MAX) { ww_zeilen[ww_anzahl][q] = 0; ww_eintraege[ww_anzahl] = ww_zeilen[ww_anzahl]; ww_anzahl++; }
            if (i >= n) break;
            zeile++; q = 0; continue;
        }
        if (zeile == -1) { if (q < sizeof ww_titel - 1) ww_titel[q++] = c; }
        else if (q < 71) ww_zeilen[ww_anzahl < WW_MAX ? ww_anzahl : WW_MAX - 1][q++] = c;
    }
    /* Der Aufbau oben haengt das letzte Stueck an: Titel steht in zeile == -1, Eintraege folgen */
    {
        const char* h = "Waehlen Sie ein Geraet fuer diese Seite:";
        (void)name; int k = 0; while (h[k] && k < 63) { ww_hinweis[k] = h[k]; k++; } ww_hinweis[k] = 0;
        if (ziel == 2) { const char* h2 = "Waehlen Sie einen Anschluss fuer diese Seite:"; (void)h2; }
    }
    wg_liste_init(&ww_liste, ww_eintraege, ww_anzahl);
    ww_stand = 1; ww_wahl = -1; ww_ziel = ziel;
    if (ziel == 4) { const char* h4 = "Was soll fuer diese Website gelten?"; int k = 0; while (h4[k]) { ww_hinweis[k] = h4[k]; k++; } ww_hinweis[k] = 0; }
    if (ziel == 5) { const char* h5 = "Bitte bestaetigen Sie die Aktion fuer diese Website:"; int k = 0; while (h5[k]) { ww_hinweis[k] = h5[k]; k++; } ww_hinweis[k] = 0; }
    if (ww_win >= 0) { wm_destroy_window(ww_win); ww_win = -1; }
    ww_win = wm_create_window(ziel == 2 ? "Anschluss waehlen" : ziel == 4 ? "Berechtigung" : ziel == 5 ? "Passkey" : "Geraet waehlen", 240, 120, WW_BREITE, WW_HOEHE, 0);
    if (ww_win < 0) { ww_stand = 2; return 0; }
    wm_set_paint_callback(ww_win, ww_paint);
    wm_set_event_callback(ww_win, ww_event);
    wm_modal_setzen(ww_win);
    return 0;
}

/* ───────── Benachrichtigung (Toast) ───────── */
static int tw_win = -1;
WM_ID_REG(tw_win)
static char tw_titel[80], tw_text[160];
static int tw_stand = 0;   /* 0 keine, 1 offen, 2 geklickt, 3 geschlossen */
static void tw_zu(int id, int st) { wm_destroy_window(id); tw_win = -1; tw_stand = st; wm_mark_dirty(); }
static void tw_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    (void)id; (void)h; (void)w;
    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);
    wg_text((int32_t)x + 8, (int32_t)y + 6, tw_titel, 0);
    wg_text((int32_t)x + 8, (int32_t)y + 26, tw_text, 1);
}
static void tw_event(int id, int type, int p1, int p2) {
    (void)p1; (void)p2;
    if (type == WM_EVENT_CLOSE) tw_zu(id, 3);
    else if (type == WM_EVENT_CLICK) tw_zu(id, 2);
}
static int toast_zeigen(const uint8_t* in, uint32_t n) {
    uint32_t i = 0, q = 0; int teil = 0;
    tw_titel[0] = 0; tw_text[0] = 0;
    for (; i < n; i++) {
        char c = (char)in[i];
        if (c == '\n' && teil == 0) { tw_titel[q] = 0; teil = 1; q = 0; continue; }
        if (c == '\n') c = ' ';
        if (teil == 0) { if (q < sizeof tw_titel - 1) tw_titel[q++] = c; }
        else if (q < sizeof tw_text - 1) tw_text[q++] = c;
    }
    if (teil == 0) tw_titel[q] = 0; else tw_text[q] = 0;
    if (tw_win >= 0) { wm_destroy_window(tw_win); tw_win = -1; }
    uint32_t sw = fb_get_width(), sh = fb_get_height();
    tw_win = wm_create_window("Benachrichtigung", (int32_t)sw - 330, (int32_t)sh - 150, 320, 70, 0);
    if (tw_win < 0) { tw_stand = 0; return -1; }
    wm_set_paint_callback(tw_win, tw_paint);
    wm_set_event_callback(tw_win, tw_event);
    tw_stand = 1;
    return 0;
}

/* ───────── USB ───────── */
#define UW_MAX 16
static uint8_t uw_belegt[256];                 /* je USB-Adresse: 1 = Web-Seite benutzt das Geraet */
static uint8_t uw_in_puf[USB_MAX_GERAETE][4096];
static uint8_t uw_in_ep[USB_MAX_GERAETE];      /* Endpunkt des laufenden IN-Empfangs (0 = keiner) */
static uint16_t uw_in_len[USB_MAX_GERAETE];

int wgw_hid_belegt(uint8_t a) { return uw_belegt[a]; }

static int usb_index(uint8_t adresse) {
    int n = usb_geraete_anzahl();
    for (int i = 0; i < n; i++) { struct usb_geraet* g = usb_geraet_get(i); if (g && g->adresse == adresse) return i; }
    return -1;
}

static int usb_steuer(struct usb_geraet* g, uint8_t rt, uint8_t req, uint16_t wv, uint16_t wi, void* buf, uint16_t len, int in) {
    uint8_t setup[8]; usb_setup_paket_bauen(setup, rt, req, wv, wi, len);
    return usb_control_transfer(g->adresse, g->max_paketgroesse0, setup, buf, len, in, g->lowspeed);
}

/* String-Deskriptor als ASCII (UTF-16 -> Byte, Nicht-ASCII wird '?') */
static void usb_text(struct usb_geraet* g, uint8_t idx, char* out, int max) {
    out[0] = 0; if (!idx) return;
    uint8_t b[128]; int n = usb_steuer(g, 0x80, USB_REQ_GET_DESCRIPTOR, (uint16_t)((USB_DESC_STRING << 8) | idx), 0x0409, b, sizeof b, 1);
    if (n < 4 || b[1] != USB_DESC_STRING) return;
    int l = b[0] < n ? b[0] : n, q = 0;
    for (int i = 2; i + 1 < l && q < max - 1; i += 2) { uint8_t c = b[i]; if (b[i + 1] || c < 32 || c == '|' || c == '\n') c = c == '|' || c == '\n' ? ' ' : '?'; out[q++] = (char)c; }
    out[q] = 0;
}

static int zahl_an(char* o, uint32_t max, uint32_t* p, uint32_t v) {
    char t[12]; int n = 0; if (!v) t[n++] = '0'; while (v) { t[n++] = (char)('0' + v % 10); v /= 10; }
    while (n && *p < max) o[(*p)++] = t[--n]; return 0;
}
static void text_an(char* o, uint32_t max, uint32_t* p, const char* s) { while (*s && *p < max) o[(*p)++] = *s++; }

static int usb_eligible(struct usb_geraet* g, int art, int idx) {
    uint8_t k = g->interface_klasse, u = g->interface_subklasse;
    if (g->dev_desc.bDeviceClass == 0x09) return 0;
    if (art == 1) return k == 0x03 && u != 0x01 && usb_hid_berichtsmodus(idx) == 0;
    if (k == 0xFF || k == 0x00 || k == 0xFE || k == 0x0A || k == 0x02) return k != 0x02 || u != 0x06;
    return 0;
}

static int usb_liste(int art, char* out, uint32_t max) {
    uint32_t p = 0; int n = usb_geraete_anzahl();
    for (int i = 0; i < n; i++) {
        struct usb_geraet* g = usb_geraet_get(i);
        if (!g || !g->adresse || !usb_eligible(g, art, i)) continue;
        char m[48], pr[48], sn[40]; usb_text(g, g->dev_desc.iManufacturer, m, sizeof m); usb_text(g, g->dev_desc.iProduct, pr, sizeof pr); usb_text(g, g->dev_desc.iSerialNumber, sn, sizeof sn);
        zahl_an(out, max, &p, g->adresse); text_an(out, max, &p, "|");
        zahl_an(out, max, &p, g->dev_desc.idVendor); text_an(out, max, &p, "|");
        zahl_an(out, max, &p, g->dev_desc.idProduct); text_an(out, max, &p, "|");
        zahl_an(out, max, &p, g->interface_klasse); text_an(out, max, &p, "|");
        zahl_an(out, max, &p, g->interface_subklasse); text_an(out, max, &p, "|");
        zahl_an(out, max, &p, g->interface_protokoll); text_an(out, max, &p, "|");
        zahl_an(out, max, &p, g->dev_desc.bcdUSB); text_an(out, max, &p, "|");
        zahl_an(out, max, &p, g->dev_desc.bcdDevice); text_an(out, max, &p, "|");
        zahl_an(out, max, &p, g->dev_desc.bDeviceClass); text_an(out, max, &p, "|");
        zahl_an(out, max, &p, g->dev_desc.bDeviceSubClass); text_an(out, max, &p, "|");
        zahl_an(out, max, &p, g->dev_desc.bDeviceProtocol); text_an(out, max, &p, "|");
        text_an(out, max, &p, m); text_an(out, max, &p, "|"); text_an(out, max, &p, pr); text_an(out, max, &p, "|"); text_an(out, max, &p, sn);
        text_an(out, max, &p, "\n");
    }
    return (int)p;
}

/* ───────── Serial ───────── */
static const uint16_t sw_port[3] = { COM2, COM3, COM4 };
static const char* const sw_name[3] = { "COM2", "COM3", "COM4" };
static uint8_t sw_offen[3];
#define SW_RING 4096
static uint8_t sw_ring[3][SW_RING];
static uint16_t sw_k[3], sw_g[3];   /* Schreib-/Leseposition */

static int sw_da(int i) {   /* Scratch-Register-Test: gibt es dort einen UART? */
    uint16_t p = sw_port[i]; uint8_t alt = inb(p + 7); outb(p + 7, 0xA5); uint8_t a = inb(p + 7); outb(p + 7, 0x5A); uint8_t b = inb(p + 7); outb(p + 7, alt);
    return a == 0xA5 && b == 0x5A;
}

void wgw_tick(void) {
    for (int i = 0; i < 3; i++) {
        if (!sw_offen[i]) continue;
        int c, n = 0;
        while (n < 64 && (c = serial_getc_nonblock(sw_port[i])) >= 0) {
            uint16_t nk = (uint16_t)((sw_k[i] + 1) % SW_RING); if (nk == sw_g[i]) break;
            sw_ring[i][sw_k[i]] = (uint8_t)c; sw_k[i] = nk; n++;
        }
    }
}

/* ───────── Einstieg ───────── */

/* ───────── Web Bluetooth: ATT-Kanal einer LE-Verbindung, GATT-Ablauf macht das JS ───────── */
static uint16_t wb_handle; static uint8_t wb_addr[6]; static int wb_stand;   /* 0 aus, 1 verbindet, 2 verbunden */
static uint64_t wb_start;
static uint8_t wb_ant[256]; static int wb_ant_n;
static uint8_t wb_nf[8][64]; static uint8_t wb_nf_n[8]; static int wb_nf_k, wb_nf_l;

int wgw_bt_att_rx(uint16_t handle, const uint8_t* d, uint16_t n) {
    if (wb_stand != 2 || handle != wb_handle || n < 1) return 0;
    uint8_t op = d[0];
    if (op == 0x1B || op == 0x1D) {
        if (op == 0x1D) { uint8_t c = 0x1E; bt_l2cap_fest_senden(handle, BT_CID_ATT, &c, 1); }
        int nx = (wb_nf_k + 1) & 7; if (nx == wb_nf_l) return 1;
        uint16_t l = n > 64 ? 64 : n; memcpy(wb_nf[wb_nf_k], d, l); wb_nf_n[wb_nf_k] = (uint8_t)l; wb_nf_k = nx; return 1;
    }
    if (op == 0x52 || op == 0x1E) return 1;
    uint16_t l = n > sizeof wb_ant ? (uint16_t)sizeof wb_ant : n; memcpy(wb_ant, d, l); wb_ant_n = l; return 1;
}

static int bt_adr_lesen(const uint8_t* t, uint32_t n, uint8_t* a) {
    if (n < 17) return -1;
    for (int i = 0; i < 6; i++) {
        int v = 0;
        for (int k = 0; k < 2; k++) { char c = (char)t[i * 3 + k]; v <<= 4; if (c >= '0' && c <= '9') v |= c - '0'; else if (c >= 'A' && c <= 'F') v |= c - 'A' + 10; else if (c >= 'a' && c <= 'f') v |= c - 'a' + 10; else return -1; }
        a[5 - i] = (uint8_t)v;
    }
    return 0;
}

static int bt_liste(int a, char* out, uint32_t max) {
    if (a == 1) { bt_suche_starten(); return 0; }
    if (a == 2) { bt_suche_stoppen(); return 0; }
    if (a == 3) return bt_bereit() ? 1 : 0;
    uint32_t p = 0; int n = bt_fund_anzahl();
    for (int i = 0; i < n; i++) {
        const struct bt_fund* f = bt_fund_lesen(i); if (!f || !f->da || !f->le) continue;
        char ad[18]; bt_adr_text(f->addr, ad);
        if (p + 40 > max) break;
        text_an(out, max, &p, ad); out[p++] = '|'; zahl_an(out, max, &p, f->addr_typ); out[p++] = '|';
        text_an(out, max, &p, f->name); out[p++] = '|';
        if (f->rssi < 0) { out[p++] = '-'; zahl_an(out, max, &p, (uint32_t)(-f->rssi)); } else zahl_an(out, max, &p, (uint32_t)f->rssi);
        out[p++] = '\n';
    }
    return (int)p;
}

static int bt_verbinden_op(int typ, const uint8_t* in, uint32_t n) {
    if (wb_stand == 0) {
        if (bt_adr_lesen(in, n, wb_addr) < 0 || !bt_bereit()) return -1;
        if (bt_verbinden(wb_addr, typ ? 2 : 1) != 0) return -1;
        wb_stand = 1; wb_start = timer_get_ticks(); wb_ant_n = 0; wb_nf_k = wb_nf_l = 0;
        return 0;
    }
    struct bt_verb* v = bt_verb_von_addr(wb_addr, 1);
    if (v && v->aktiv) { wb_handle = v->handle; wb_stand = 2; return 1; }
    if (wb_stand == 2) return 1;
    if (timer_get_ticks() - wb_start > 1500) { wb_stand = 0; return -1; }
    return 0;
}

int wgw_aufruf(int op, int a, int b, const uint8_t* in, uint32_t in_len, uint8_t* out, uint32_t out_max) {
    if (op >= 100) return bd_aufruf(op, a, b, in, in_len, out, out_max);
    if (op >= 80) return wt_aufruf(op, a, b, in, in_len, out, out_max);
    if (op >= 70) return wcod_aufruf(op, a, b, in, in_len, out, out_max);
    if (op >= 50) return wrtc_aufruf(op, a, b, in, in_len, out, out_max);
    switch (op) {
    case WGW_TOAST: return toast_zeigen(in, in_len);
    case WGW_TOAST_STAND: { int r = tw_stand; if (r >= 2) tw_stand = 0; return r; }
    case WGW_TOAST_ZU: if (tw_win >= 0) { wm_destroy_window(tw_win); tw_win = -1; } tw_stand = 0; return 0;
    case WGW_WAHL_START: return wahl_start(a, in, in_len);
    case WGW_WAHL_STAND: return ww_stand == 1 ? -2 : (ww_stand == 3 ? (ww_stand = 0, ww_wahl) : (ww_stand = 0, -1));

    case WGW_USB_LISTE: return usb_liste(a, (char*)out, out_max);
    case WGW_USB_DA: { return usb_index((uint8_t)a) >= 0; }
    case WGW_USB_BELEGEN: { if (a < 1 || a > 255) return -1; uw_belegt[a] = (uint8_t)b; return 0; }
    case WGW_USB_KONFIG: {
        int i = usb_index((uint8_t)a); if (i < 0) return -1; struct usb_geraet* g = usb_geraet_get(i);
        uint8_t k[9]; if (usb_steuer(g, 0x80, USB_REQ_GET_DESCRIPTOR, USB_DESC_CONFIG << 8, 0, k, 9, 1) < 9) return -1;
        uint32_t l = (uint32_t)k[2] | ((uint32_t)k[3] << 8); if (l > out_max) l = out_max; if (l < 9) return -1;
        int n = usb_steuer(g, 0x80, USB_REQ_GET_DESCRIPTOR, USB_DESC_CONFIG << 8, 0, out, (uint16_t)l, 1);
        return n;
    }
    case WGW_USB_STEUER: {
        int i = usb_index((uint8_t)a); if (i < 0 || in_len < 8) return -1; struct usb_geraet* g = usb_geraet_get(i);
        uint16_t len = (uint16_t)(in[6] | (in[7] << 8));
        if (b) { if (len > out_max) len = (uint16_t)out_max; uint8_t s[8]; memcpy(s, in, 8); s[6] = (uint8_t)len; s[7] = (uint8_t)(len >> 8); return usb_control_transfer(g->adresse, g->max_paketgroesse0, s, out, len, 1, g->lowspeed); }
        uint8_t tmp[1024]; if (len > sizeof tmp || in_len - 8 < len) return -1; memcpy(tmp, in + 8, len);
        return usb_control_transfer(g->adresse, g->max_paketgroesse0, in, len ? tmp : 0, len, 0, g->lowspeed);
    }
    case WGW_USB_EP: {
        int i = usb_index((uint8_t)a); if (i < 0) return -1; const struct usb_hc_ops* hc = usb_hc_ops_lesen(); if (!hc) return -1;
        uint8_t ep = (uint8_t)(b & 0xFF), typ = (uint8_t)((b >> 8) & 0xFF); uint16_t mps = (uint16_t)((b >> 16) & 0xFFFF);
        if (typ == 2 && hc->bulk_endpunkt_einrichten) return hc->bulk_endpunkt_einrichten((uint8_t)a, ep, mps, (ep & 0x80) ? 1 : 0);
        if (typ == 3 && hc->interrupt_endpunkt_einrichten) return hc->interrupt_endpunkt_einrichten((uint8_t)a, ep, mps, 8);
        return 0;
    }
    case WGW_USB_BULK_OUT: {
        int i = usb_index((uint8_t)a); if (i < 0) return -1; const struct usb_hc_ops* hc = usb_hc_ops_lesen(); if (!hc || !hc->bulk_transfer) return -1;
        static uint8_t tmp[4096]; if (in_len > sizeof tmp) in_len = sizeof tmp; memcpy(tmp, in, in_len);
        return hc->bulk_transfer((uint8_t)a, (uint8_t)b, tmp, in_len, 0);
    }
    case WGW_USB_IN_START: {
        int i = usb_index((uint8_t)a); if (i < 0 || in_len < 4) return -1; const struct usb_hc_ops* hc = usb_hc_ops_lesen(); if (!hc || !hc->bulk_in_starten) return -1;
        uint32_t l = (uint32_t)in[0] | ((uint32_t)in[1] << 8) | ((uint32_t)in[2] << 16); if (l > sizeof uw_in_puf[0]) l = sizeof uw_in_puf[0]; if (!l) l = 64;
        if (uw_in_ep[i]) {   /* Rest eines frueheren Empfangs (Seite neu geladen)? Abgeschlossenes verwerfen, Laufendes weiter abwarten */
            if (uw_in_ep[i] == (uint8_t)b) { int r0 = hc->bulk_in_ergebnis ? hc->bulk_in_ergebnis((uint8_t)a, (uint8_t)b) : -1; if (r0 == 0) return 2; uw_in_ep[i] = 0; } else return 0;
        }
        if (!hc->bulk_in_starten((uint8_t)a, (uint8_t)b, uw_in_puf[i], l)) return 0;
        uw_in_ep[i] = (uint8_t)b; uw_in_len[i] = (uint16_t)l; return 1;
    }
    case WGW_USB_IN_ERG: {
        int i = usb_index((uint8_t)a); if (i < 0) return -1; const struct usb_hc_ops* hc = usb_hc_ops_lesen(); if (!hc || !hc->bulk_in_ergebnis || uw_in_ep[i] != (uint8_t)b) return -1;
        int r = hc->bulk_in_ergebnis((uint8_t)a, (uint8_t)b);
        if (r == 0) return 0;
        uw_in_ep[i] = 0;
        if (r < 0) return r;
        if ((uint32_t)r > out_max) r = (int)out_max;
        memcpy(out, uw_in_puf[i], (size_t)r); return r;
    }
    case WGW_USB_INTR: {
        int i = usb_index((uint8_t)a); if (i < 0) return -1; const struct usb_hc_ops* hc = usb_hc_ops_lesen(); if (!hc || !hc->interrupt_bericht_abholen) return -1;
        uint32_t m = out_max > 1024 ? 1024 : out_max; return hc->interrupt_bericht_abholen((uint8_t)a, (uint8_t)b, out, (uint16_t)m);
    }

    case WGW_SER_LISTE: {
        uint32_t p = 0;
        for (int i = 0; i < 3; i++) if (sw_da(i)) { zahl_an((char*)out, out_max, &p, (uint32_t)i); text_an((char*)out, out_max, &p, "|"); text_an((char*)out, out_max, &p, sw_name[i]); text_an((char*)out, out_max, &p, "\n"); }
        return (int)p;
    }
    case WGW_SER_OEFFNEN: {
        if (a < 0 || a > 2 || in_len < 3 || b < 50 || b > 115200) return -1;
        if (!serial_init(sw_port[a], (uint32_t)b, in[0], in[1], in[2])) return -1;
        sw_k[a] = sw_g[a] = 0; sw_offen[a] = 1; return 1;
    }
    case WGW_SER_SCHLIESSEN: { if (a >= 0 && a <= 2) sw_offen[a] = 0; return 0; }
    case WGW_SER_LESEN: {
        if (a < 0 || a > 2 || !sw_offen[a]) return -1;
        wgw_tick(); uint32_t n = 0; while (n < out_max && sw_g[a] != sw_k[a]) { out[n++] = sw_ring[a][sw_g[a]]; sw_g[a] = (uint16_t)((sw_g[a] + 1) % SW_RING); }
        return (int)n;
    }
    case WGW_SER_SCHREIBEN: {
        if (a < 0 || a > 2 || !sw_offen[a]) return -1;
        for (uint32_t i = 0; i < in_len; i++) serial_putc(sw_port[a], (char)in[i]); return (int)in_len;
    }
    case WGW_SER_LEITUNGEN: {
        if (a < 0 || a > 2 || !sw_offen[a]) return -1;
        if (b & 0x100) { serial_set_dtr(sw_port[a], b & 1); serial_set_rts(sw_port[a], (b >> 1) & 1); }
        uint8_t m = inb(sw_port[a] + 6); return ((m & 0x10) ? 1 : 0) | ((m & 0x20) ? 2 : 0) | ((m & 0x40) ? 4 : 0) | ((m & 0x80) ? 8 : 0);
    }
    case WGW_BT_LISTE: return bt_liste(a, (char*)out, out_max);
    case WGW_BT_VERBINDEN: return bt_verbinden_op(b, in, in_len);
    case WGW_BT_TRENNEN: { if (wb_stand == 2) bt_trennen(wb_handle); wb_stand = 0; return 0; }
    case WGW_BT_ATT: {
        if (wb_stand != 2) return -1;
        struct bt_verb* v = bt_verb_von_handle(wb_handle); if (!v || !v->aktiv) { wb_stand = 0; return -1; }
        if (a == 3) return 1;
        if (a == 0) { wb_ant_n = 0; return bt_l2cap_fest_senden(wb_handle, BT_CID_ATT, in, (uint16_t)in_len) == 0 ? 0 : -1; }
        if (a == 1) { if (!wb_ant_n) return 0; int l = wb_ant_n; if ((uint32_t)l > out_max) l = (int)out_max; memcpy(out, wb_ant, (size_t)l); wb_ant_n = 0; return l; }
        if (wb_nf_l == wb_nf_k) return 0;
        int l = wb_nf_n[wb_nf_l]; if ((uint32_t)l > out_max) l = (int)out_max; memcpy(out, wb_nf[wb_nf_l], (size_t)l); wb_nf_l = (wb_nf_l + 1) & 7; return l;
    }
    default: return -1;
    }
}
