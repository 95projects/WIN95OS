/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * mobilfunk_ui.c - Systemsteuerung > Mobilfunk, Tray-Symbol, Fenster fuer eingehende Anrufe und neue SMS.
 * Windows-95-Stil mit den vorhandenen Bausteinen (wg_*). Technische Angaben, IMEI, IMSI, ICCID und die eigene Nummer stehen nur
 * hinter "Details >>". Nur gegen den Simulator getestet (MOBILFUNK_STATUS.md).
 */
#include "mobilfunk.h"
#include "aufwachen.h"
#include "s3.h"
#include "modem.h"
#include "programme.h"
#include "telefon_einbau.h"
#include "wm.h"
#include "framebuffer.h"
#include "font.h"
#include "widgets.h"
#include "string.h"

#define MA_W 460
#define MA_H 335
#define MA_H_DET 480
/* Aufwach-Optionen nur, wenn die Plattform Standby (S3) anbietet: zwei Zeilen mehr */
static int ma_wo(void) { return s3_verfuegbar() ? 40 : 0; }

static int ma_win = -1; WM_ID_REG(ma_win)
static int ma_details;
static int ma_pin_speichern;
static char ma_meldung[100];

static void app(char* d, const char* s, int max) { int n = (int)strlen(d), i = 0; while (s[i] && n < max - 1) d[n++] = s[i++]; d[n] = 0; }
static void app_i(char* d, int64_t v, int max) {
    char t[24]; int l = 0; uint64_t u = v < 0 ? (uint64_t)(-v) : (uint64_t)v;
    if (v < 0) app(d, "-", max);
    if (!u) t[l++] = '0';
    while (u) { t[l++] = (char)('0' + u % 10); u /= 10; }
    char o[24]; int p = 0; while (l) o[p++] = t[--l]; o[p] = 0; app(d, o, max);
}

static const char* sim_text(int sim) {
    switch (sim) {
    case SIM_BEREIT: return "bereit";
    case SIM_PIN: return "PIN wird verlangt";
    case SIM_PUK: return "PUK wird verlangt";
    case SIM_PIN2: return "PIN2 wird verlangt";
    case SIM_PUK2: return "PUK2 wird verlangt";
    case SIM_FEHLT: return "keine SIM-Karte eingelegt";
    case SIM_ANDERE_SPERRE: return "gesperrt (andere Sperre)";
    }
    return "unbekannt";
}
static const char* reg_text(int reg) {
    switch (reg) {
    case 0: return "nicht registriert";
    case 1: return "Heimnetz";
    case 2: return "sucht ein Netz";
    case 3: return "Registrierung abgelehnt";
    case 5: return "Roaming";
    }
    return "unbekannt";
}

/* ── Fenster "Mobilfunk" ── */
static void balken_zeichnen(int32_t x, int32_t y, int n) {
    for (int i = 0; i < 5; i++) {
        uint32_t h = 4 + (uint32_t)i * 3;
        fb_fill_rect((uint32_t)x + (uint32_t)i * 6, (uint32_t)y + 16 - h, 4, h, i < n ? 0x00000000 : 0x00808080);
    }
}

static void ma_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    (void)id;
    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);
    struct mobil_status s; mobilfunk_status(&s);
    char z[120];
    if (!s.vorhanden) {
        wg_text(x + 8, y + 8, "Es wurde kein Mobilfunkmodul gefunden.", 0);
        wg_text(x + 8, y + 26, "Gesucht wird an jeder seriellen USB-Schnittstelle mit dem Befehl AT.", 1);
        wg_knopf(x + 8, y + 60, 110, WG_KNOPF_H, ma_details ? "<< Details" : "Details >>", 0, 1);
        if (ma_details) wg_text(x + 8, y + 94, "Das Modul muss sich auf AT mit OK melden. Fuer die Datenverbindung muss es zusaetzlich als USB-Netzwerkgeraet erscheinen.", 1);
        return;
    }
    z[0] = 0; app(z, "Modul: ", sizeof z); app(z, s.modell[0] ? s.modell : "(Name unbekannt)", sizeof z);
    wg_text(x + 8, y + 8, z, 0);
    z[0] = 0; app(z, "SIM-Karte: ", sizeof z); app(z, sim_text(s.sim), sizeof z);
    wg_text(x + 8, y + 26, z, 0);
    z[0] = 0; app(z, "Netz: ", sizeof z);
    if (s.sim != SIM_BEREIT) app(z, "-", sizeof z);
    else if (s.im_netz) { app(z, s.netz[0] ? s.netz : "verbunden", sizeof z);
        const char* ft = s.funk >= 0 ? mat_funktechnik(s.funk) : ""; if (ft[0]) { app(z, " (", sizeof z); app(z, ft, sizeof z); app(z, ")", sizeof z); } }
    else app(z, s.reg == 2 || s.ereg == 2 ? "sucht ein Netz..." : "nicht im Netz", sizeof z);
    wg_text(x + 8, y + 44, z, 0);
    wg_text(x + 8, y + 62, "Signal:", 0);
    balken_zeichnen((int32_t)x + 64, (int32_t)y + 60, s.sim == SIM_BEREIT ? s.balken : 0);

    int32_t ky = (int32_t)y + 88;
    wg_knopf((int32_t)x + 8, ky, 130, WG_KNOPF_H, "PIN eingeben...", 0, s.sim == SIM_PIN);
    if (s.pin_gespeichert) wg_knopf((int32_t)x + 146, ky, 130, WG_KNOPF_H, "PIN vergessen", 0, 1);
    z[0] = 0; app(z, "Zugangspunkt (APN): ", sizeof z); app(z, s.apn[0] ? s.apn : "(nicht gesetzt)", sizeof z);
    wg_text(x + 8, ky + 36, z, 0);
    wg_knopf((int32_t)x + 8, ky + 52, 130, WG_KNOPF_H, "APN aendern...", 0, 1);
    wg_haekchen((int32_t)x + 8, ky + 88, "Datenverbindung einschalten", s.daten_ein, 1);
    wg_haekchen((int32_t)x + 8, ky + 108, "Beim Eingeben die PIN speichern (unverschluesselt)", ma_pin_speichern, 1);
    if (s.pin_gespeichert) wg_text(x + 8, ky + 128, "Eine PIN liegt unverschluesselt in C:\\WIN95OS\\SYSTEM\\MOBIL.CFG.", 1);

    /* Rueckmeldung zur PIN */
    int wo = ma_wo();
    if (wo) {
        int w = mobilfunk_wecken_lesen();
        wg_haekchen((int32_t)x + 8, ky + 148, "Bei Anruf aus dem Standby aufwecken", w & 1, 1);
        wg_haekchen((int32_t)x + 24, ky + 168, "Auch bei SMS aufwecken", (w & 2) != 0, (w & 1) != 0);
    }
    const char* m = ma_meldung[0] ? ma_meldung : "";
    if (!m[0]) {
        if (s.pin_antwort == PINANT_ANGENOMMEN) m = "PIN angenommen.";
        else if (s.pin_antwort == PINANT_FALSCH) m = "Die PIN war falsch.";
        else if (s.pin_antwort == PINANT_FEHLER) m = "Die SIM-Karte hat die PIN nicht angenommen.";
    }
    if (s.sim == SIM_PIN && s.pin_versuche == 1) m = "Das ist der letzte Versuch. Danach verlangt die SIM-Karte den PUK.";
    else if (s.sim == SIM_PUK) m = "Die SIM-Karte verlangt den PUK. Er laesst sich hier nicht eingeben.";
    if (m[0]) wg_text(x + 8, ky + 148 + wo, m, 0);

    int32_t dy = ky + 172 + wo;
    wg_knopf((int32_t)x + 8, dy, 110, WG_KNOPF_H, ma_details ? "<< Details" : "Details >>", 0, 1);
    if (ma_details) {
        int32_t ty = dy + WG_KNOPF_H + 8;
        z[0] = 0; app(z, "Signalstaerke (RSSI-Wert): ", sizeof z); if (s.rssi == 99) app(z, "unbekannt", sizeof z); else { app_i(z, s.rssi, sizeof z); app(z, " von 31, ", sizeof z); app_i(z, mat_csq_dbm(s.rssi), sizeof z); app(z, " dBm", sizeof z); }
        wg_text(x + 8, ty, z, 0); ty += 14;
        z[0] = 0; app(z, "Registrierung: GSM/UMTS ", sizeof z); app(z, reg_text(s.reg), sizeof z); app(z, ", LTE ", sizeof z); app(z, reg_text(s.ereg), sizeof z);
        wg_text(x + 8, ty, z, 0); ty += 14;
        if (s.pin_versuche >= 0) { z[0] = 0; app(z, "Verbleibende PIN-Versuche laut Modul: ", sizeof z); app_i(z, s.pin_versuche, sizeof z); wg_text(x + 8, ty, z, 0); ty += 14; }
        char imei[40], imsi[40], iccid[40], nr[40];
        mobilfunk_details_lesen(imei, imsi, iccid, nr, 40);
        z[0] = 0; app(z, "IMEI: ", sizeof z); app(z, imei[0] ? imei : "-", sizeof z); wg_text(x + 8, ty, z, 0); ty += 14;
        z[0] = 0; app(z, "IMSI: ", sizeof z); app(z, imsi[0] ? imsi : "-", sizeof z); wg_text(x + 8, ty, z, 0); ty += 14;
        z[0] = 0; app(z, "ICCID: ", sizeof z); app(z, iccid[0] ? iccid : "-", sizeof z); wg_text(x + 8, ty, z, 0); ty += 14;
        z[0] = 0; app(z, "Eigene Nummer: ", sizeof z); app(z, nr[0] ? nr : "-", sizeof z); wg_text(x + 8, ty, z, 0); ty += 14;
        wg_text(x + 8, ty, "Diese Angaben stehen in keinem Protokoll", 1); ty += 14;
        wg_text(x + 8, ty, "und werden beim Schliessen verworfen.", 1); ty += 14;
        if (wo) { wg_text(x + 8, ty, aufwachen_status_text(), 0); ty += 14; wg_text(x + 8, ty, "Aufwecken: ungetestet auf echter Hardware.", 1); ty += 14; }
        wg_text(x + 8, ty, "Treiber nur nach Spezifikation geschrieben,", 1); ty += 14;
        wg_text(x + 8, ty, "nicht an echter Hardware geprueft.", 1);
    }
}

static void ma_event(int id, int type, int p1, int p2);
static void ma_fenster_neu(void) {
    if (ma_win >= 0) wm_destroy_window(ma_win);
    ma_win = wm_create_window("Mobilfunk", 140, 40, MA_W, (ma_details ? MA_H_DET + (ma_wo() ? 32 : 0) : MA_H) + ma_wo(), 0);
    if (ma_win >= 0) { wm_set_paint_callback(ma_win, ma_paint); wm_set_event_callback(ma_win, ma_event); }
    wm_mark_dirty();
}

/* ── PIN-Fenster (maskiert) ── */
static int pw_win = -1; WM_ID_REG(pw_win)
static struct wg_textfeld pw_feld;
static void pw_schliessen(int id) { memset(pw_feld.text, 0, sizeof pw_feld.text); wg_textfeld_init(&pw_feld, ""); wm_destroy_window(id); pw_win = -1; wm_mark_dirty(); }
static void pw_absenden(int id) {
    if (mobilfunk_pin_senden(pw_feld.text, ma_pin_speichern) != 0) { ma_meldung[0] = 0; app(ma_meldung, "Die PIN muss aus 4 bis 8 Ziffern bestehen.", sizeof ma_meldung); }
    else ma_meldung[0] = 0;
    pw_schliessen(id);
}
static void pw_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    (void)id;
    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);
    wg_text(x + 8, y + 8, "PIN der SIM-Karte:", 0);
    wg_textfeld_zeichnen(&pw_feld, (int32_t)x + 8, (int32_t)y + 28, w - 16);
    wg_text(x + 8, y + 56, ma_pin_speichern ? "Die PIN wird unverschluesselt gespeichert." : "Die PIN wird nicht gespeichert.", 1);
    wg_knopf((int32_t)x + 40, (int32_t)y + (int32_t)h - 12 - WG_KNOPF_H, 100, WG_KNOPF_H, "OK", 0, 1);
    wg_knopf((int32_t)x + 160, (int32_t)y + (int32_t)h - 12 - WG_KNOPF_H, 100, WG_KNOPF_H, "Abbrechen", 0, 1);
}
static void pw_event(int id, int type, int p1, int p2) {
    if (type == WM_EVENT_CLOSE) { pw_schliessen(id); return; }
    if (type == WM_EVENT_KEY) {
        int r = wg_textfeld_taste(&pw_feld, (char)p1);
        if (r == 2) pw_absenden(id); else if (r == 1) wm_mark_dirty();
        return;
    }
    if (type != WM_EVENT_CLICK) return;
    int32_t ox, oy; wm_client_offset(id, &ox, &oy);
    int32_t rx = p1 - ox, ry = p2 - oy;
    int32_t cx, cy; uint32_t cw, ch; wm_get_client_rect(id, &cx, &cy, &cw, &ch);
    if (wg_textfeld_getroffen(8, 28, cw - 16, rx, ry)) { pw_feld.aktiv = 1; wm_mark_dirty(); return; }
    if (wg_knopf_getroffen(40, (int32_t)ch - 12 - WG_KNOPF_H, 100, WG_KNOPF_H, rx, ry)) { pw_absenden(id); return; }
    if (wg_knopf_getroffen(160, (int32_t)ch - 12 - WG_KNOPF_H, 100, WG_KNOPF_H, rx, ry)) pw_schliessen(id);
}
static void pin_fenster_oeffnen(void) {
    if (pw_win >= 0) { wm_focus_window(pw_win); return; }
    wg_textfeld_init(&pw_feld, ""); pw_feld.maskiert = 1; pw_feld.aktiv = 1;
    pw_win = wm_create_window("SIM-PIN", 200, 120, 300, 140, 0);
    if (pw_win >= 0) { wm_set_paint_callback(pw_win, pw_paint); wm_set_event_callback(pw_win, pw_event); }
}

static void apn_fertig(const char* text) {
    if (mobilfunk_apn_setzen(text) != 0) { ma_meldung[0] = 0; app(ma_meldung, "Der APN darf nur Buchstaben, Ziffern, Punkt, Minus und Unterstrich enthalten.", sizeof ma_meldung); }
    else ma_meldung[0] = 0;
    wm_mark_dirty();
}

static void ma_event(int id, int type, int p1, int p2) {
    if (type == WM_EVENT_CLOSE) { mobilfunk_details_vergessen(); wm_destroy_window(id); ma_win = -1; return; }
    if (type != WM_EVENT_CLICK) return;
    int32_t ox, oy; wm_client_offset(id, &ox, &oy);
    int32_t rx = p1 - ox, ry = p2 - oy;
    struct mobil_status s; mobilfunk_status(&s);
    if (!s.vorhanden) {
        if (wg_knopf_getroffen(8, 60, 110, WG_KNOPF_H, rx, ry)) { ma_details = !ma_details; ma_fenster_neu(); }
        return;
    }
    int32_t ky = 88;
    int wo = ma_wo();
    if (wo) {
        int w = mobilfunk_wecken_lesen();
        if (wg_haekchen_getroffen(8, ky + 148, "Bei Anruf aus dem Standby aufwecken", rx, ry)) { mobilfunk_wecken_setzen((w & 1) ? 0 : 1); wm_mark_dirty(); return; }
        if ((w & 1) && wg_haekchen_getroffen(24, ky + 168, "Auch bei SMS aufwecken", rx, ry)) { mobilfunk_wecken_setzen(w ^ 2); wm_mark_dirty(); return; }
    }
    if (s.sim == SIM_PIN && wg_knopf_getroffen(8, ky, 130, WG_KNOPF_H, rx, ry)) { pin_fenster_oeffnen(); return; }
    if (s.pin_gespeichert && wg_knopf_getroffen(146, ky, 130, WG_KNOPF_H, rx, ry)) { mobilfunk_pin_vergessen(); wm_mark_dirty(); return; }
    if (wg_knopf_getroffen(8, ky + 52, 130, WG_KNOPF_H, rx, ry)) { programm_eingabe_open("Mobilfunk", "Zugangspunkt (APN):", s.apn, apn_fertig, 1); return; }
    if (wg_haekchen_getroffen(8, ky + 88, "Datenverbindung einschalten", rx, ry)) { mobilfunk_daten(!s.daten_ein); wm_mark_dirty(); return; }
    if (wg_haekchen_getroffen(8, ky + 108, "Beim Eingeben die PIN speichern (unverschluesselt)", rx, ry)) { ma_pin_speichern = !ma_pin_speichern; wm_mark_dirty(); return; }
    if (wg_knopf_getroffen(8, ky + 172 + wo, 110, WG_KNOPF_H, rx, ry)) {
        ma_details = !ma_details;
        if (ma_details) mobilfunk_details_anfordern(); else mobilfunk_details_vergessen();
        ma_fenster_neu(); return;
    }
}

void programm_mobilfunk_open(void) {
    if (ma_win >= 0) { wm_focus_window(ma_win); return; }
    ma_details = 0; ma_meldung[0] = 0;
    ma_fenster_neu();
}

/* ── Tray-Symbol: fuenf Balken, blau = im Netz, grau = Modul da, aber kein Netz/keine SIM ── */
int mobilfunk_symbol_da(void) { return modem_vorhanden(); }
void mobilfunk_symbol_zeichnen(uint32_t x, uint32_t y) {
    if (!modem_vorhanden()) return;
    const struct modem_zustand* m = modem_zustand_lesen();
    int im_netz = m->sim == SIM_BEREIT && modem_registriert();
    int n = im_netz ? m->balken : 0;
    for (int i = 0; i < 5; i++) {
        uint32_t h = 3 + (uint32_t)i * 2;
        uint32_t f = i < n ? 0x000040D0 : (im_netz ? 0x00A0A0A0 : 0x00808080);
        fb_fill_rect(x + 1 + (uint32_t)i * 4, y + 13 - h, 3, h, f);
    }
}

/* ── Fenster fuer eingehende Anrufe ── */
static int aw_win = -1; WM_ID_REG(aw_win)
static int aw_zaehler = -1;
static void aw_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    (void)id;
    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);
    struct mobil_status s; mobilfunk_status(&s);
    char z[80];
    if (s.anruf == ANRUF_EINGEHEND) {
        wg_text(x + 8, y + 8, "Eingehender Anruf", 0);
        z[0] = 0; app(z, s.anruf_nr[0] ? s.anruf_nr : "Nummer unbekannt", sizeof z); wg_text(x + 8, y + 28, z, 0);
        wg_knopf((int32_t)x + 20, (int32_t)y + (int32_t)h - 12 - WG_KNOPF_H, 100, WG_KNOPF_H, "Annehmen", 0, 1);
        wg_knopf((int32_t)x + 140, (int32_t)y + (int32_t)h - 12 - WG_KNOPF_H, 100, WG_KNOPF_H, "Abweisen", 0, 1);
    } else {
        wg_text(x + 8, y + 8, s.anruf == ANRUF_VERBUNDEN ? "Anruf laeuft" : "Verbindung wird aufgebaut...", 0);
        z[0] = 0; app(z, s.anruf_nr[0] ? s.anruf_nr : "", sizeof z); wg_text(x + 8, y + 28, z, 0);
        if (s.anruf == ANRUF_VERBUNDEN) { z[0] = 0; app(z, "Dauer: ", sizeof z); app_i(z, s.anruf_dauer_s / 60, sizeof z); app(z, ":", sizeof z); if (s.anruf_dauer_s % 60 < 10) app(z, "0", sizeof z); app_i(z, s.anruf_dauer_s % 60, sizeof z); wg_text(x + 8, y + 46, z, 1); }
        wg_knopf((int32_t)x + 80, (int32_t)y + (int32_t)h - 12 - WG_KNOPF_H, 100, WG_KNOPF_H, "Auflegen", 0, 1);
    }
}
static void aw_event(int id, int type, int p1, int p2) {
    if (type == WM_EVENT_CLOSE) { wm_destroy_window(id); aw_win = -1; return; }   /* Schliessen legt nicht auf */
    if (type != WM_EVENT_CLICK) return;
    int32_t ox, oy; wm_client_offset(id, &ox, &oy);
    int32_t rx = p1 - ox, ry = p2 - oy;
    int32_t cx, cy; uint32_t cw, ch; wm_get_client_rect(id, &cx, &cy, &cw, &ch);
    struct mobil_status s; mobilfunk_status(&s);
    int32_t ky = (int32_t)ch - 12 - WG_KNOPF_H;
    if (s.anruf == ANRUF_EINGEHEND) {
        if (wg_knopf_getroffen(20, ky, 100, WG_KNOPF_H, rx, ry)) mobilfunk_anruf(1, 0);
        else if (wg_knopf_getroffen(140, ky, 100, WG_KNOPF_H, rx, ry)) mobilfunk_anruf(2, 0);
    } else if (wg_knopf_getroffen(80, ky, 100, WG_KNOPF_H, rx, ry)) mobilfunk_anruf(2, 0);
    wm_mark_dirty();
}

/* ── Hinweis auf neue SMS ── */
static int sw_win = -1; WM_ID_REG(sw_win)
static int sw_zaehler_alt = -1;
static int sw_neu;
static void sw_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    (void)id;
    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);
    char z[80]; z[0] = 0; app_i(z, sw_neu, sizeof z); app(z, sw_neu == 1 ? " neue SMS ist eingegangen." : " neue SMS sind eingegangen.", sizeof z);
    wg_text(x + 8, y + 12, z, 0);
    wg_knopf((int32_t)x + 30, (int32_t)y + (int32_t)h - 12 - WG_KNOPF_H, 100, WG_KNOPF_H, "Oeffnen", 0, 1);
    wg_knopf((int32_t)x + 140, (int32_t)y + (int32_t)h - 12 - WG_KNOPF_H, 100, WG_KNOPF_H, "OK", 0, 1);
}
static void sw_event(int id, int type, int p1, int p2) {
    if (type == WM_EVENT_CLOSE) { wm_destroy_window(id); sw_win = -1; sw_neu = 0; return; }
    if (type != WM_EVENT_CLICK) return;
    int32_t ox, oy; wm_client_offset(id, &ox, &oy);
    int32_t rx = p1 - ox, ry = p2 - oy;
    int32_t cx, cy; uint32_t cw, ch; wm_get_client_rect(id, &cx, &cy, &cw, &ch);
    if (wg_knopf_getroffen(30, (int32_t)ch - 12 - WG_KNOPF_H, 100, WG_KNOPF_H, rx, ry)) {
        wm_destroy_window(id); sw_win = -1; sw_neu = 0;
        telefon_starten();   /* Telefon holt die SMS selbst vom Modul ab; ein Fehler zeigt sich dort nicht, der Knopf bleibt ohne Folgen */
        return;
    }
    if (wg_knopf_getroffen(140, (int32_t)ch - 12 - WG_KNOPF_H, 100, WG_KNOPF_H, rx, ry)) { wm_destroy_window(id); sw_win = -1; sw_neu = 0; }
}

void mobilfunk_ui_tick(void) {
    struct mobil_status s; mobilfunk_status(&s);
    static uint32_t ma_alt;
    if (ma_win >= 0) {
        uint32_t v = (uint32_t)s.sim * 7u + (uint32_t)s.balken * 13u + (uint32_t)s.im_netz * 29u + (uint32_t)s.pin_antwort * 53u + (uint32_t)(s.pin_versuche + 2) * 97u
                   + (uint32_t)s.pin_gespeichert * 211u + (uint32_t)s.daten_ein * 401u + (uint32_t)s.vorhanden * 809u + (uint32_t)s.rssi * 1601u;
        for (const char* c = s.netz; *c; c++) v = v * 31u + (uint8_t)*c;
        if (ma_details) { char a[40], b[40], c2[40], d[40]; mobilfunk_details_lesen(a, b, c2, d, 40); for (const char* c = a; *c; c++) v = v * 31u + (uint8_t)*c; for (const char* c = d; *c; c++) v = v * 17u + (uint8_t)*c; }
        if (v != ma_alt) { ma_alt = v; wm_mark_dirty(); }
    }
    /* Anruf */
    if (s.anruf != ANRUF_KEINER && s.anruf_eingehend && aw_win < 0 && s.anruf_zaehler != aw_zaehler) {
        aw_zaehler = s.anruf_zaehler;
        aw_win = wm_create_window("Anruf", 260, 160, 260, 140, 0);
        if (aw_win >= 0) { wm_set_paint_callback(aw_win, aw_paint); wm_set_event_callback(aw_win, aw_event); }
    }
    if (aw_win >= 0) {
        if (s.anruf == ANRUF_KEINER) { wm_destroy_window(aw_win); aw_win = -1; wm_mark_dirty(); }
        else wm_mark_dirty();
    }
    /* SMS */
    if (sw_zaehler_alt < 0) sw_zaehler_alt = s.sms_zaehler;
    if (s.sms_zaehler != sw_zaehler_alt) {
        sw_neu += s.sms_zaehler - sw_zaehler_alt; sw_zaehler_alt = s.sms_zaehler;
        if (sw_win < 0) {
            sw_win = wm_create_window("Neue SMS", 280, 200, 260, 100, 0);
            if (sw_win >= 0) { wm_set_paint_callback(sw_win, sw_paint); wm_set_event_callback(sw_win, sw_event); }
        } else wm_mark_dirty();
    }
}
