/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * bluetooth_ui.c - Systemsteuerung > Bluetooth.
 *
 * Eine Liste mit allen bekannten Geraeten (gekoppelt und/oder in der Naehe gefunden), darunter die Knoepfe
 * Suchen, Koppeln/Verbinden, Trennen und Entfernen. Technische Angaben (Adapter, Adressen, Zustaende)
 * stehen hinter "Details >>". Gekoppelt wird nur, wenn man selbst auf "Koppeln" klickt.
 */
#include "uhr.h"
#include "uhr_einbau.h"
#include "programme.h"
#include "bt.h"
#include "bt_hid.h"
#include "bt_a2dp.h"
#include "bt_hfp.h"
#include "bt_pair.h"
#include "bt_store.h"
#include "wm.h"
#include "framebuffer.h"
#include "font.h"
#include "widgets.h"
#include "string.h"

#define BU_W      560
#define BU_H      420
#define BU_H_DET  560
#define BU_MAX    32
#define BU_ZEILE_B 80

enum { ART_UNBEKANNT = 0, ART_MAUS, ART_TASTATUR, ART_HID, ART_AUDIO, ART_ANDERE, ART_UHR };

struct bu_eintrag {
    uint8_t addr[6];
    uint8_t le, addr_typ, art, gekoppelt, gefunden, verbunden, verbindet;
    int8_t  rssi;
    char    name[28];
};

static int bu_win = -1;
WM_ID_REG(bu_win)
static int bu_details;
static struct bu_eintrag bu_e[BU_MAX];
static int bu_n;
static char bu_zeilen[BU_MAX][BU_ZEILE_B];
static const char* bu_zeiger[BU_MAX];
static struct wg_liste bu_liste;
static uint8_t bu_sel_addr[6]; static int bu_sel_le = -1;
static char bu_msg[96];
static int bu_letzte_art;          /* 1 = HID, 2 = Audio: woran der letzte Verbindungsversuch hing */
static int bu_pin_dialog;
static uint32_t bu_version_alt = 0xFFFFFFFFu;

static void app(char* d, const char* s, int max) { int n = (int)strlen(d), i = 0; while (s[i] && n < max - 1) d[n++] = s[i++]; d[n] = 0; }
static void app_u(char* d, uint64_t v, int max) {
    char t[24]; int l = 0; if (!v) t[l++] = '0';
    while (v) { t[l++] = (char)('0' + v % 10); v /= 10; }
    char o[24]; int p = 0; while (l) o[p++] = t[--l]; o[p] = 0; app(d, o, max);
}
static void kopie(char* d, const char* s, int max) { int i = 0; while (s[i] && i < max - 1) { d[i] = s[i]; i++; } d[i] = 0; }
static int gleich(const uint8_t* a, const uint8_t* b) { return memcmp(a, b, 6) == 0; }

/* ─── Geraeteart bestimmen ─── */
static int art_aus_fund(const struct bt_fund* f) {
    if (f->le) {
        if (f->uhr_dienst) return ART_UHR;
        if (f->erscheinung == 0x03C2) return ART_MAUS;
        if (f->erscheinung == 0x03C1) return ART_TASTATUR;
        if (f->hid_dienst) return ART_HID;
        if (f->audio_dienst) return ART_AUDIO;
        return ART_ANDERE;
    }
    uint32_t major = (f->cod >> 8) & 0x1F, minor = (f->cod >> 2) & 0x3F;
    if (major == 4) return ART_AUDIO;
    if (major == 5) { if (minor & 0x20) return ART_MAUS; if (minor & 0x10) return ART_TASTATUR; return ART_HID; }
    if (f->audio_dienst) return ART_AUDIO;
    if (f->cod == 0) return ART_UNBEKANNT;
    return ART_ANDERE;
}

static const char* art_text(int a) {
    switch (a) {
    case ART_MAUS: return "Maus";
    case ART_TASTATUR: return "Tastatur";
    case ART_HID: return "Eingabegeraet";
    case ART_AUDIO: return "Audio";
    case ART_UHR: return "Uhr";
    case ART_ANDERE: return "anderes Geraet";
    default: return "Geraet";
    }
}

/* ─── Liste aus Funden + gekoppelten Geraeten zusammenstellen ─── */
static struct bu_eintrag* eintrag_suchen(const uint8_t* addr, int le) {
    for (int i = 0; i < bu_n; i++) if (bu_e[i].le == le && gleich(bu_e[i].addr, addr)) return &bu_e[i];
    return 0;
}

static void liste_bauen(void) {
    bu_n = 0;
    for (int i = 0; i < BT_BOND_MAX && bu_n < BU_MAX; i++) {
        const struct bt_bond* b = bt_bond_nr(i);
        if (!b) break;
        struct bu_eintrag* e = &bu_e[bu_n++];
        memset(e, 0, sizeof(*e));
        memcpy(e->addr, b->addr, 6); e->le = b->le; e->addr_typ = b->addr_typ; e->gekoppelt = 1;
        kopie(e->name, b->name[0] ? b->name : "(Name unbekannt)", sizeof(e->name));
        e->art = b->art == BT_ART_AUDIO ? ART_AUDIO : b->art == BT_ART_HID ? ART_HID : b->art == BT_ART_UHR ? ART_UHR : ART_UNBEKANNT;
    }
    for (int i = 0; i < bt_fund_anzahl() && bu_n < BU_MAX; i++) {
        const struct bt_fund* f = bt_fund_lesen(i);
        if (!f) continue;
        struct bu_eintrag* e = eintrag_suchen(f->addr, f->le);
        if (!e) {
            e = &bu_e[bu_n++];
            memset(e, 0, sizeof(*e));
            memcpy(e->addr, f->addr, 6); e->le = f->le; e->addr_typ = f->addr_typ;
            kopie(e->name, f->name[0] ? f->name : "(ohne Namen)", sizeof(e->name));
        } else if (f->name[0] && (e->name[0] == '(' )) kopie(e->name, f->name, sizeof(e->name));
        e->gefunden = 1; e->rssi = f->rssi; e->addr_typ = f->addr_typ;
        int a = art_aus_fund(f);
        if (a == ART_UHR) e->art = ART_UHR;
        else if (a != ART_UNBEKANNT && e->art != ART_UHR && (e->art == ART_UNBEKANNT || e->art == ART_HID)) { if (!(e->art == ART_HID && a == ART_ANDERE)) e->art = (uint8_t)a; }
    }
    /* Verbindungszustand */
    for (int i = 0; i < 8; i++) {
        char nm[24]; uint8_t ad[6]; int le = 0;
        int ph = bt_hid_info(i, nm, ad, &le);
        if (!ph) break;
        struct bu_eintrag* e = eintrag_suchen(ad, le);
        if (!e) continue;
        if (ph == BTH_LAEUFT) e->verbunden = 1; else if (ph != BTH_FEHLER) e->verbindet = 1;
        if (e->art == ART_UNBEKANNT || e->art == ART_ANDERE) e->art = ART_HID;
    }
    {
        char nm[24]; uint8_t ad[6];
        int ph = bt_a2dp_info(nm, ad);
        if (ph) {
            struct bu_eintrag* e = eintrag_suchen(ad, 0);
            if (e) {
                if (ph == BTA_BEREIT || ph == BTA_STARTET || ph == BTA_SPIELT) e->verbunden = 1;
                else if (ph == BTA_VERBINDE || ph == BTA_AUSHANDELN) e->verbindet = 1;
                e->art = ART_AUDIO;
            }
        }
    }
    for (int i = 0; i < bu_n; i++) {                       /* Freisprechen */
        struct bu_eintrag* e = &bu_e[i];
        if (e->le || !bt_hfp_ist_adresse(e->addr)) continue;
        if (bt_hfp_zustand() == HFP_VERBUNDEN) e->verbunden = 1; else e->verbindet = 1;
        e->art = ART_AUDIO;
    }
    for (int i = 0; i < bu_n; i++) {                       /* Retro Watch: Zustand der Uhr-Verbindung */
        struct bu_eintrag* e = &bu_e[i];
        if (!e->le || !uhr_ist_adresse(e->addr)) continue;
        if (uhr_zustand() == UHR_BEREIT) e->verbunden = 1; else e->verbindet = 1;
        e->art = ART_UHR;
    }
    for (int i = 0; i < bu_n; i++) {
        struct bu_eintrag* e = &bu_e[i];
        char* z = bu_zeilen[i]; z[0] = 0;
        app(z, e->name, BU_ZEILE_B);
        app(z, "  -  ", BU_ZEILE_B);
        app(z, art_text(e->art), BU_ZEILE_B);
        app(z, e->le ? " (LE)" : "", BU_ZEILE_B);
        if (e->verbunden) app(z, "  [verbunden]", BU_ZEILE_B);
        else if (e->verbindet) app(z, "  [verbindet...]", BU_ZEILE_B);
        else if (e->gekoppelt) app(z, "  [gekoppelt]", BU_ZEILE_B);
        { uint8_t a[6]; if (!e->le && bt_hfp_gemerkt(a, 0) && gleich(a, e->addr)) app(z, "  [fuer Anrufe]", BU_ZEILE_B); }
        if (!e->gefunden && !e->verbunden && !e->verbindet) app(z, "  (nicht in Reichweite gesehen)", BU_ZEILE_B);
        bu_zeiger[i] = z;
    }
    bu_liste.eintraege = bu_zeiger; bu_liste.anzahl = bu_n;
    bu_liste.ausgewaehlt = -1;
    if (bu_sel_le >= 0) {
        for (int i = 0; i < bu_n; i++) if (bu_e[i].le == bu_sel_le && gleich(bu_e[i].addr, bu_sel_addr)) bu_liste.ausgewaehlt = i;
    }
}

/* ─── Aktionen ─── */
static struct bu_eintrag* gewaehlt(void) {
    liste_bauen();
    if (bu_liste.ausgewaehlt < 0 || bu_liste.ausgewaehlt >= bu_n) return 0;
    return &bu_e[bu_liste.ausgewaehlt];
}

static void melden(const char* t) { kopie(bu_msg, t, sizeof(bu_msg)); wm_mark_dirty(); }

static void aktion_suchen(void) {
    if (!bt_bereit()) { melden("Kein Bluetooth-Adapter bereit."); return; }
    if (bt_suche_laeuft()) bt_suche_stoppen(); else bt_suche_starten();
    bu_msg[0] = 0; wm_mark_dirty();
}

static void aktion_verbinden(void) {
    struct bu_eintrag* e = gewaehlt();
    if (!e) { melden("Zuerst ein Geraet in der Liste auswaehlen."); return; }
    if (!bt_bereit()) { melden("Kein Bluetooth-Adapter bereit."); return; }
    if (e->verbunden) { melden("Dieses Geraet ist bereits verbunden."); return; }
    if (e->verbindet) { melden("Die Verbindung wird gerade aufgebaut."); return; }
    uint8_t addr[6]; memcpy(addr, e->addr, 6);
    int le = e->le, typ = e->addr_typ, art = e->art;
    char name[28]; kopie(name, e->name[0] == '(' ? "" : e->name, sizeof(name));
    if (art == ART_ANDERE || (art == ART_AUDIO && le)) {
        melden("Dieser Geraetetyp wird nicht unterstuetzt (Maus, Tastatur, Audio-Ausgabe, Retro Watch).");
        return;
    }
    if (!e->gekoppelt) bt_pair_erlauben(addr, le);
    if (art == ART_UHR) {
        bu_letzte_art = 3;
        if (!uhr_verbinden(addr, typ, name)) { melden("Verbindung konnte nicht gestartet werden (eine andere Uhr ist aktiv?)."); return; }
    } else if (art == ART_AUDIO) {
        bu_letzte_art = 2;
        if (!bt_a2dp_verbinden(addr, name)) { melden("Verbindung konnte nicht gestartet werden."); return; }
    } else {
        bu_letzte_art = 1;
        if (!bt_hid_verbinden(addr, le, typ, name)) { melden("Verbindung konnte nicht gestartet werden."); return; }
    }
    bu_msg[0] = 0; wm_mark_dirty();
}

static void aktion_trennen(void) {
    struct bu_eintrag* e = gewaehlt();
    if (!e) { melden("Zuerst ein Geraet in der Liste auswaehlen."); return; }
    if (!e->verbunden && !e->verbindet) { melden("Dieses Geraet ist nicht verbunden."); return; }
    if (bt_hfp_ist_adresse(e->addr) && !e->le) bt_hfp_trennen();
    if (e->art == ART_UHR) uhr_trennen(); else if (e->art == ART_AUDIO) bt_a2dp_trennen(); else bt_hid_trennen(e->addr, e->le);
    melden("Getrennt.");
}

static void aktion_entfernen(void) {
    struct bu_eintrag* e = gewaehlt();
    if (!e) { melden("Zuerst ein Geraet in der Liste auswaehlen."); return; }
    if (!e->gekoppelt) { melden("Dieses Geraet ist nicht gekoppelt."); return; }
    uint8_t addr[6]; memcpy(addr, e->addr, 6); int le = e->le, art = e->art;
    if (art == ART_UHR) uhr_trennen();
    else if (e->verbunden || e->verbindet) { if (art == ART_AUDIO) bt_a2dp_trennen(); else bt_hid_trennen(addr, le); }
    if (!le && bt_hfp_ist_adresse(addr)) bt_hfp_trennen();
    bt_bond_loeschen(addr, le);
    melden("Kopplung entfernt.");
}

static void aktion_uhr_zeit(void) {
    struct bu_eintrag* e = gewaehlt();
    if (!e || e->art != ART_UHR) return;
    if (uhr_zustand() != UHR_BEREIT) { melden("Die Uhr ist nicht verbunden."); return; }
    melden(uhr_zeit_abgleichen() == 0 ? "Zeit wird an die Uhr gesendet. Die Antwort zeigt das Programm Uhr." : "Eine Anfrage an die Uhr laeuft noch.");
}

static void aktion_anrufton(void) {
    struct bu_eintrag* e = gewaehlt();
    if (!e || e->art != ART_AUDIO || e->le) return;
    if (!bt_bereit()) { melden("Kein Bluetooth-Adapter bereit."); return; }
    if (bt_hfp_ist_adresse(e->addr)) { bt_hfp_vergessen(); melden("Das Geraet wird nicht mehr fuer Anrufe benutzt."); return; }
    uint8_t addr[6]; memcpy(addr, e->addr, 6);
    char name[28]; kopie(name, e->name[0] == '(' ? "" : e->name, sizeof(name));
    if (!e->gekoppelt) bt_pair_erlauben(addr, 0);
    bu_letzte_art = 4;
    if (!bt_hfp_verbinden(addr, name)) { melden("Verbindung konnte nicht gestartet werden."); return; }
    bu_msg[0] = 0; wm_mark_dirty();
}

static void pin_fertig(const char* text) {
    bu_pin_dialog = 0;
    bt_pair_pin_antwort(text && text[0] ? text : 0);
    wm_mark_dirty();
}

/* ─── Zeichnen ─── */
#define LISTE_Y   78
#define LISTE_H   (WG_ZEILE_H * 10 + 4)
#define KNOPF_Y   (LISTE_Y + LISTE_H + 8)
#define KNOPF_B   124

static const char* statuszeile(const struct bu_eintrag* sel) {
    if (!bt_bereit()) return "";
    if (sel && sel->verbindet) return sel->gekoppelt ? "Verbinde..." : "Koppeln und verbinden...";
    if (bt_pair_pin_offen(0)) return "Das Geraet verlangt eine PIN.";
    char nm[24]; uint8_t ad[6];
    if (bu_letzte_art == 3 && uhr_zustand() == UHR_FEHLER) { static struct uhr_status us; us.groesse = (int32_t)sizeof us; if (uhr_status(&us) == 0 && us.fehler[0]) return us.fehler; }
    if (bu_letzte_art == 4 && bt_hfp_zustand() == HFP_FEHLER) return bt_hfp_fehlertext();
    int ap = bt_a2dp_info(nm, ad);
    if (bu_letzte_art == 2 && ap == BTA_FEHLER) return bt_a2dp_fehlertext();
    if (bu_letzte_art == 1 && bt_hid_letzter_zustand() == BTH_FEHLER && bt_hid_fehlertext()[0]) return bt_hid_fehlertext();
    if (sel && sel->verbunden && !bu_msg[0]) return "Verbunden.";
    if (sel && !sel->verbunden && !bu_msg[0] && bt_pair_status() == 3) return "Verbindung fehlgeschlagen. Details >> zeigt mehr.";
    return bu_msg;
}

static void bu_paint(int id, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    (void)id; (void)w; (void)h;
    fb_fill_rect(x, y, w, h, WG_HINTERGRUND);
    liste_bauen();

    char z[96];
    if (!bt_bereit()) {
        wg_text(x, y, "Kein Bluetooth-Adapter bereit.", 1);
        wg_text(x, y + 18, "USB-Adapter; MediaTek und Intel brauchen Firmware (Treiber-Eintrag).", 1);
    } else {
        wg_text(x, y, "Adapter bereit", 0);
        wg_text(x, y + 18, bt_suche_laeuft() ? "Suche laeuft..." : "Zum Suchen auf \"Suchen\" klicken.", 1);
    }
    wg_text(x, y + 40, "Geraete:", 0);
    wg_liste_zeichnen(&bu_liste, x, y + LISTE_Y - 18, BU_W - 20, LISTE_H);

    int32_t ky = (int32_t)y + KNOPF_Y - 18;
    wg_knopf(x, ky, KNOPF_B, WG_KNOPF_H, bt_suche_laeuft() ? "Suche beenden" : "Suchen", 0, bt_bereit());
    struct bu_eintrag* sel = bu_liste.ausgewaehlt >= 0 && bu_liste.ausgewaehlt < bu_n ? &bu_e[bu_liste.ausgewaehlt] : 0;
    wg_knopf(x + KNOPF_B + 6, ky, KNOPF_B, WG_KNOPF_H, sel && sel->gekoppelt ? "Verbinden" : "Koppeln", 0, sel && bt_bereit() && !sel->verbunden && !sel->verbindet);
    wg_knopf(x + 2 * (KNOPF_B + 6), ky, KNOPF_B, WG_KNOPF_H, "Trennen", 0, sel && (sel->verbunden || sel->verbindet));
    wg_knopf(x + 3 * (KNOPF_B + 6), ky, KNOPF_B, WG_KNOPF_H, "Entfernen", 0, sel && sel->gekoppelt);

    const char* st = statuszeile(sel);
    if (st && st[0]) wg_text(x, ky + WG_KNOPF_H + 10, st, 0);

    int32_t dy = ky + WG_KNOPF_H + 34;
    wg_knopf(x, dy, 110, WG_KNOPF_H, bu_details ? "<< Details" : "Details >>", 0, 1);
    if (sel && sel->art == ART_UHR) {
        wg_knopf(x + KNOPF_B + 6, dy, KNOPF_B, WG_KNOPF_H, "Zeit stellen", 0, sel->verbunden);
        wg_knopf(x + 2 * (KNOPF_B + 6), dy, KNOPF_B, WG_KNOPF_H, "Uhr oeffnen", 0, 1);
    }
    if (sel && sel->art == ART_AUDIO && !sel->le)
        wg_knopf(x + KNOPF_B + 6, dy, 2 * KNOPF_B + 6, WG_KNOPF_H, bt_hfp_ist_adresse(sel->addr) ? "Nicht mehr fuer Anrufe" : "Fuer Anrufe benutzen", 0, bt_bereit());
    if (bu_details) {
        int32_t ty = dy + WG_KNOPF_H + 8;
        z[0] = 0; app(z, "Adapter: ", sizeof(z));
        if (bt_bereit()) { char a[18]; bt_adr_text(bt_adapter_adresse(), a); app(z, a, sizeof(z)); } else app(z, "-", sizeof(z));
        wg_text(x, ty, z, 1); ty += 14;
        z[0] = 0; app(z, "Gefundene Geraete: ", sizeof(z)); app_u(z, (uint64_t)bt_fund_anzahl(), sizeof(z));
        app(z, "   Gekoppelt: ", sizeof(z)); app_u(z, (uint64_t)bt_bond_anzahl(), sizeof(z));
        wg_text(x, ty, z, 1); ty += 14;
        z[0] = 0; app(z, "Kopplung: ", sizeof(z));
        int ps = bt_pair_status();
        app(z, ps == 1 ? "laeuft" : ps == 2 ? "erfolgreich" : ps == 3 ? "fehlgeschlagen" : "keine", sizeof(z));
        wg_text(x, ty, z, 1); ty += 14;
        if (sel) {
            char a[18]; bt_adr_text(sel->addr, a);
            z[0] = 0; app(z, "Auswahl: ", sizeof(z)); app(z, a, sizeof(z)); app(z, sel->le ? "  LE" : "  Classic", sizeof(z));
            if (sel->gefunden) { app(z, "  RSSI ", sizeof(z)); if (sel->rssi < 0) { app(z, "-", sizeof(z)); app_u(z, (uint64_t)(-sel->rssi), sizeof(z)); } else app_u(z, (uint64_t)sel->rssi, sizeof(z)); app(z, " dBm", sizeof(z)); }
            wg_text(x, ty, z, 1); ty += 14;
        }
        for (int i = 0; i < 3; i++) {
            char nm[24]; uint8_t ad[6]; int le = 0;
            int ph = bt_hid_info(i, nm, ad, &le);
            if (!ph) break;
            z[0] = 0; app(z, "HID ", sizeof(z)); app(z, nm, sizeof(z)); app(z, ": Phase ", sizeof(z)); app_u(z, (uint64_t)ph, sizeof(z));
            wg_text(x, ty, z, 1); ty += 14;
        }
        {
            char nm[24]; uint8_t ad[6];
            int ap = bt_a2dp_info(nm, ad);
            if (ap) { z[0] = 0; app(z, "Audio ", sizeof(z)); app(z, nm, sizeof(z)); app(z, ": Phase ", sizeof(z)); app_u(z, (uint64_t)ap, sizeof(z)); wg_text(x, ty, z, 1); ty += 14; }
        }
        for (int i = 0; i < 8; i++) {
            char sz[48];
            if (!bt_spur_zeile(i, sz, sizeof(sz))) break;
            z[0] = 0; app(z, "Spur: ", sizeof(z)); app(z, sz, sizeof(z));
            wg_text(x, ty, z, 1); ty += 14;
        }
        wg_text(x, ty, "Schluessel liegen unverschluesselt in C:\\WIN95OS\\SYSTEM\\BLUETOOTH.CFG.", 1);
    }
}

static void bu_event_ext(int id, int type, int p1, int p2);

static void bu_fenster_neu(void) {
    if (bu_win >= 0) wm_destroy_window(bu_win);
    bu_win = wm_create_window("Bluetooth", 120, 30, BU_W, bu_details ? BU_H_DET : BU_H, 0);
    if (bu_win >= 0) {
        wm_set_paint_callback(bu_win, bu_paint);
        wm_set_event_callback(bu_win, bu_event_ext);
    }
    wm_mark_dirty();
}

static void bu_event_ext(int id, int type, int p1, int p2) {
    if (type == WM_EVENT_CLOSE) { wm_destroy_window(id); bu_win = -1; return; }
    if (type != WM_EVENT_CLICK) return;
    int32_t ox, oy; wm_client_offset(id, &ox, &oy);
    int32_t rx = p1 - ox, ry = p2 - oy;
    liste_bauen();
    int i = wg_liste_klick(&bu_liste, 0, LISTE_Y - 18, BU_W - 20, LISTE_H, rx, ry);
    if (i >= 0 && i < bu_n) {
        memcpy(bu_sel_addr, bu_e[i].addr, 6); bu_sel_le = bu_e[i].le;
        bu_liste.ausgewaehlt = i; bu_msg[0] = 0;
        wm_mark_dirty();
        return;
    }
    int32_t ky = KNOPF_Y - 18;
    if (wg_knopf_getroffen(0, ky, KNOPF_B, WG_KNOPF_H, rx, ry)) aktion_suchen();
    else if (wg_knopf_getroffen(KNOPF_B + 6, ky, KNOPF_B, WG_KNOPF_H, rx, ry)) aktion_verbinden();
    else if (wg_knopf_getroffen(2 * (KNOPF_B + 6), ky, KNOPF_B, WG_KNOPF_H, rx, ry)) aktion_trennen();
    else if (wg_knopf_getroffen(3 * (KNOPF_B + 6), ky, KNOPF_B, WG_KNOPF_H, rx, ry)) aktion_entfernen();
    else if (wg_knopf_getroffen(0, ky + WG_KNOPF_H + 34, 110, WG_KNOPF_H, rx, ry)) { bu_details = !bu_details; bu_fenster_neu(); }
    else if (bu_liste.ausgewaehlt >= 0 && bu_liste.ausgewaehlt < bu_n && bu_e[bu_liste.ausgewaehlt].art == ART_AUDIO && !bu_e[bu_liste.ausgewaehlt].le &&
             wg_knopf_getroffen(KNOPF_B + 6, ky + WG_KNOPF_H + 34, 2 * KNOPF_B + 6, WG_KNOPF_H, rx, ry)) aktion_anrufton();
    else if (wg_knopf_getroffen(KNOPF_B + 6, ky + WG_KNOPF_H + 34, KNOPF_B, WG_KNOPF_H, rx, ry)) aktion_uhr_zeit();
    else if (wg_knopf_getroffen(2 * (KNOPF_B + 6), ky + WG_KNOPF_H + 34, KNOPF_B, WG_KNOPF_H, rx, ry)) { struct bu_eintrag* e = gewaehlt(); if (e && e->art == ART_UHR) programm_uhr_open(); }
    wm_mark_dirty();
}

void programm_bluetooth_open(void) {
    if (bu_win >= 0) { wm_focus_window(bu_win); return; }
    bu_details = 0; bu_msg[0] = 0; bu_sel_le = -1;
    bu_fenster_neu();
}

/* Aus der Hauptschleife (bt_core): Fenster neu zeichnen lassen, wenn sich etwas geaendert hat; PIN-Abfrage anzeigen. */
void bt_ui_tick(void) {
    if (bu_win < 0) return;
    uint32_t v = (uint32_t)bt_fund_anzahl() * 3u + (uint32_t)bt_suche_laeuft() * 7u + (uint32_t)bt_bond_anzahl() * 31u
               + (uint32_t)bt_hid_letzter_zustand() * 101u + (uint32_t)bt_a2dp_zustand() * 211u + (uint32_t)bt_pair_status() * 401u
               + (uint32_t)uhr_zustand() * 4099u + (uint32_t)bt_hfp_zustand() * 8209u + (uint32_t)bt_hid_anzahl() * 809u + (uint32_t)bt_bereit() * 1601u;
    for (int i = 0; i < 3; i++) { char nm[24]; uint8_t ad[6]; int le; int ph = bt_hid_info(i, nm, ad, &le); v = v * 31u + (uint32_t)ph; }
    if (v != bu_version_alt) { bu_version_alt = v; wm_mark_dirty(); }
    uint8_t pa[6];
    if (!bu_pin_dialog && bt_pair_pin_offen(pa)) {
        bu_pin_dialog = 1;
        programm_eingabe_open("Bluetooth", "PIN des Geraets:", "", pin_fertig, 1);
    }
}
