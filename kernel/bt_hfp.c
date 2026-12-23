/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Freisprechen (Telefonseite), siehe bt_hfp.h. */
#include "bt_hfp.h"
#include "bt_l2cap.h"
#include "bt_pair.h"
#include "bt_rfcomm.h"
#include "bt_sco.h"
#include "bt_sdp.h"
#include "bt_store.h"
#include "mobilfunk.h"
#include "modem.h"
#include "anrufton.h"
#include "string.h"
#include "timer.h"
#include "serial.h"

#define UNSER_KANAL 13                 /* RFCOMM-Serverkanal unseres Dienstes */
#define AG_MERKMALE 96                 /* Anruf abweisen (32), erweiterter Anrufstatus (64) */
#define BT_PSM_SDP_ 0x0001

enum { S_NICHTS = 0, S_ACL, S_SICHER, S_SDP, S_SDP_LAEUFT, S_RFCOMM, S_DIENST };

static struct {
    int zustand, schritt;
    uint8_t addr[6];
    uint16_t handle;
    uint64_t frist;
    int cmer, clip;
    int anruf, service, signal;       /* zuletzt gemeldete Werte */
    uint64_t klingel_zeit;
    char zeile[128]; int zn;
} H;
static const char* fehler_ = "";
static uint64_t bereit_seit;
static int selbst_versucht, anruf_alt;
static struct mobil_status ms;

static int adr_gleich(const uint8_t* a, const uint8_t* b) { return memcmp(a, b, 6) == 0; }
static void an(char* d, const char* s, int max) { int n = (int)strlen(d); while (*s && n < max - 1) d[n++] = *s++; d[n] = 0; }
static void an_u(char* d, unsigned v, int max) { char t[12]; int l = 0; if (!v) t[l++] = '0'; while (v) { t[l++] = (char)('0' + v % 10); v /= 10; } char o[12]; int p = 0; while (l) o[p++] = t[--l]; o[p] = 0; an(d, o, max); }

int bt_hfp_zustand(void) { return H.zustand; }
const char* bt_hfp_fehlertext(void) { return fehler_; }
uint16_t bt_hfp_handle(void) { return H.zustand == HFP_VERBUNDEN ? H.handle : 0; }
int bt_hfp_ist_adresse(const uint8_t* addr) { return (H.zustand == HFP_VERBINDE || H.zustand == HFP_VERBUNDEN) && adr_gleich(addr, H.addr); }
int bt_hfp_gemerkt(uint8_t* addr, char* name24) { return bt_store_anruf(addr, name24); }

static void ende(const char* grund) {
    fehler_ = grund;
    bt_sco_schliessen();
    bt_rfcomm_schliessen();
    memset(&H, 0, sizeof H);
    H.zustand = grund[0] ? HFP_FEHLER : HFP_AUS;
}

/* ── AT-Antworten ── */
static void sende(const char* t) {
    char p[160]; p[0] = 0; an(p, "\r\n", sizeof p); an(p, t, sizeof p); an(p, "\r\n", sizeof p);
    bt_rfcomm_senden(p, (int)strlen(p));
}
static void ok(void) { sende("OK"); }
static void fehler(void) { sende("ERROR"); }

static int wert_call(void) { return ms.anruf == ANRUF_VERBUNDEN; }
static int wert_setup(int a) { return a == ANRUF_EINGEHEND ? 1 : a == ANRUF_WAEHLT ? 2 : a == ANRUF_KLINGELT_GEGEN ? 3 : 0; }
static int wert_signal(void) { int r = ms.rssi; if (r < 0 || r > 31 || r < 2) return 0; return r >= 20 ? 5 : r >= 15 ? 4 : r >= 10 ? 3 : r >= 5 ? 2 : 1; }

static void status_lesen(void) {
    ms.groesse = (int32_t)sizeof ms;
    if (mobilfunk_status(&ms) != 0 || !ms.vorhanden) { ms.anruf = ANRUF_KEINER; ms.im_netz = 0; ms.rssi = 99; ms.anruf_nr[0] = 0; ms.netz[0] = 0; }
}

static void ciev(int nr, int wert) {
    char z[24]; z[0] = 0; an(z, "+CIEV: ", sizeof z); an_u(z, (unsigned)nr, sizeof z); an(z, ",", sizeof z); an_u(z, (unsigned)wert, sizeof z);
    sende(z);
}

static int nummer_ok(const char* s) {
    int n = 0; for (; s[n]; n++) if (!((s[n] >= '0' && s[n] <= '9') || s[n] == '*' || s[n] == '#' || (s[n] == '+' && !n))) return 0;
    return n > 0 && n < 30;
}

static void befehl(char* c) {
    for (char* p = c; *p && *p != '='; p++) if (*p >= 'a' && *p <= 'z') *p = (char)(*p - 32);
    char z[160]; z[0] = 0;
    status_lesen();
    if (mat_beginnt(c, "AT+BRSF=")) { an(z, "+BRSF: ", sizeof z); an_u(z, AG_MERKMALE, sizeof z); sende(z); ok(); }
    else if (mat_gleich(c, "AT+CIND=?")) { sende("+CIND: (\"service\",(0,1)),(\"call\",(0,1)),(\"callsetup\",(0-3)),(\"callheld\",(0-2)),(\"signal\",(0-5)),(\"roam\",(0,1)),(\"battchg\",(0-5))"); ok(); }
    else if (mat_gleich(c, "AT+CIND?")) {
        H.service = ms.im_netz ? 1 : 0; H.signal = wert_signal(); H.anruf = ms.anruf;
        an(z, "+CIND: ", sizeof z); an_u(z, (unsigned)H.service, sizeof z); an(z, ",", sizeof z); an_u(z, (unsigned)wert_call(), sizeof z); an(z, ",", sizeof z);
        an_u(z, (unsigned)wert_setup(ms.anruf), sizeof z); an(z, ",0,", sizeof z); an_u(z, (unsigned)H.signal, sizeof z); an(z, ",0,5", sizeof z);
        sende(z); ok();
    }
    else if (mat_beginnt(c, "AT+CMER=")) {
        ok();
        H.cmer = 1;
        if (H.zustand != HFP_VERBUNDEN) { H.zustand = HFP_VERBUNDEN; H.schritt = S_DIENST; fehler_ = ""; serial_debug_print("[bt] Freisprechen verbunden.\n"); }
    }
    else if (mat_beginnt(c, "AT+CLIP=")) { H.clip = c[8] == '1'; ok(); }
    else if (mat_beginnt(c, "AT+CCWA=") || mat_beginnt(c, "AT+CMEE=") || mat_beginnt(c, "AT+NREC=") || mat_beginnt(c, "AT+VGS=") ||
             mat_beginnt(c, "AT+VGM=") || mat_beginnt(c, "AT+BIA=") || mat_beginnt(c, "AT+COPS=3")) ok();
    else if (mat_gleich(c, "ATA")) { if (ms.anruf == ANRUF_EINGEHEND && mobilfunk_anruf(1, 0) == 0) ok(); else fehler(); }
    else if (mat_gleich(c, "AT+CHUP")) { if (ms.anruf != ANRUF_KEINER && mobilfunk_anruf(2, 0) == 0) ok(); else fehler(); }
    else if (mat_beginnt(c, "ATD")) {
        char nr[40]; int n = 0; for (const char* p = c + 3; *p && *p != ';' && n < 39; p++) nr[n++] = *p;
        nr[n] = 0;
        if (nummer_ok(nr) && mobilfunk_anruf(0, nr) == 0) ok(); else fehler();
    }
    else if (mat_gleich(c, "AT+CLCC")) {
        if (ms.anruf != ANRUF_KEINER) {
            int st = ms.anruf == ANRUF_VERBUNDEN ? 0 : ms.anruf == ANRUF_WAEHLT ? 2 : ms.anruf == ANRUF_KLINGELT_GEGEN ? 3 : 4;
            an(z, "+CLCC: 1,", sizeof z); an_u(z, ms.anruf_eingehend ? 1 : 0, sizeof z); an(z, ",", sizeof z); an_u(z, (unsigned)st, sizeof z); an(z, ",0,0", sizeof z);
            if (ms.anruf_nr[0]) { an(z, ",\"", sizeof z); an(z, ms.anruf_nr, sizeof z); an(z, ms.anruf_nr[0] == '+' ? "\",145" : "\",129", sizeof z); }
            sende(z);
        }
        ok();
    }
    else if (mat_gleich(c, "AT+COPS?")) { an(z, "+COPS: 0,0,\"", sizeof z); an(z, ms.netz, sizeof z); an(z, "\"", sizeof z); sende(z); ok(); }
    else if (mat_gleich(c, "AT+CNUM")) ok();
    else if (mat_beginnt(c, "AT+VTS=") && ms.anruf == ANRUF_VERBUNDEN) {
        char t = c[7];
        if ((t >= '0' && t <= '9') || t == '*' || t == '#') { anrufton_dtmf(t); ok(); } else fehler();
    }
    else fehler();
}

static void rf_rx(const uint8_t* d, int n) {
    for (int i = 0; i < n; i++) {
        if (d[i] == '\r' || d[i] == '\n') {
            if (H.zn) { H.zeile[H.zn] = 0; H.zn = 0; befehl(H.zeile); }
        } else if (H.zn < (int)sizeof H.zeile - 1) H.zeile[H.zn++] = (char)d[i];
    }
}

static void rf_ereignis(int offen) {
    if (offen) { H.schritt = S_DIENST; H.frist = timer_get_ticks() + 1500; }   /* jetzt fragt die Freisprecheinrichtung */
    else if (H.zustand == HFP_VERBUNDEN) ende("");
    else if (H.zustand == HFP_VERBINDE) ende("Die Freisprechverbindung wurde nicht angenommen.");
}

/* ── Suche nach dem Serverkanal der Freisprecheinrichtung ── */
static void sdp_fertig(int ok_, const uint8_t* daten, uint16_t laenge, void* benutzer) {
    (void)benutzer;
    if (H.zustand != HFP_VERBINDE || H.schritt != S_SDP_LAEUFT) return;
    int kanal = 0;
    uint32_t sn = 0; const uint8_t* satz = ok_ ? sdp_erster_satz(daten, laenge, &sn) : 0;
    uint32_t wn = 0; const uint8_t* w = satz ? sdp_attr(satz, sn, 0x0004, &wn) : 0;
    int t; const uint8_t* in; uint32_t il;
    if (w && sdp_element(w, wn, &t, &in, &il) && t == SDP_SEQ) {
        for (int k = 0; k < 8 && !kanal; k++) {
            uint32_t en = 0; const uint8_t* e = sdp_folge_element(in, il, k, &en);
            if (!e) break;
            int t2; const uint8_t* i2; uint32_t l2;
            if (!sdp_element(e, en, &t2, &i2, &l2) || t2 != SDP_SEQ) continue;
            uint32_t an_ = 0, bn = 0;
            const uint8_t* a = sdp_folge_element(i2, l2, 0, &an_);
            const uint8_t* b = sdp_folge_element(i2, l2, 1, &bn);
            int ta, tb; const uint8_t *ia, *ib; uint32_t la, lb;
            if (a && b && sdp_element(a, an_, &ta, &ia, &la) && ta == SDP_UUID && la == 2 && ia[0] == 0 && ia[1] == 3 &&
                sdp_element(b, bn, &tb, &ib, &lb) && tb == SDP_UINT) kanal = (int)sdp_uint(ib, lb);
        }
    }
    if (!kanal) { ende("Das Geraet bietet kein Freisprechen an."); return; }
    H.schritt = S_RFCOMM;
    if (bt_rfcomm_verbinden(H.handle, (uint8_t)kanal, rf_rx, rf_ereignis) != 0) ende("Die Freisprechverbindung liess sich nicht oeffnen.");
}

/* ── SDP-Server: ein Datensatz (Audio Gateway) ── */
static const uint8_t satz[] = {
    0x09, 0x00, 0x00, 0x0A, 0x00, 0x01, 0x00, 0x01,
    0x09, 0x00, 0x01, 0x35, 0x06, 0x19, 0x11, 0x1F, 0x19, 0x12, 0x03,
    0x09, 0x00, 0x04, 0x35, 0x0C, 0x35, 0x03, 0x19, 0x01, 0x00, 0x35, 0x05, 0x19, 0x00, 0x03, 0x08, UNSER_KANAL,
    0x09, 0x00, 0x05, 0x35, 0x03, 0x19, 0x10, 0x02,
    0x09, 0x00, 0x09, 0x35, 0x08, 0x35, 0x06, 0x19, 0x11, 0x1E, 0x09, 0x01, 0x07,
    0x09, 0x03, 0x01, 0x08, 0x00,
    0x09, 0x03, 0x11, 0x09, 0x00, 0x00,
};
#define SATZ_N ((int)sizeof satz)

static int uuid_bei_uns(uint32_t u) { return u == 0x111F || u == 0x1203 || u == 0x111E || u == 0x0100 || u == 0x0003 || u == 0x1002; }
static int muster_passt(const uint8_t* p, uint32_t n) {
    int t; const uint8_t* in; uint32_t il;
    if (!sdp_element(p, n, &t, &in, &il) || t != SDP_SEQ || !il) return 0;
    for (uint32_t pos = 0; pos < il; ) {
        int t2; const uint8_t* i2; uint32_t l2;
        int g = sdp_element(in + pos, il - pos, &t2, &i2, &l2);
        if (!g || t2 != SDP_UUID) return 0;
        uint32_t u = l2 == 2 ? (uint32_t)((i2[0] << 8) | i2[1]) : l2 >= 4 ? (uint32_t)((i2[2] << 8) | i2[3]) : 0;
        if (!uuid_bei_uns(u)) return 0;
        pos += (uint32_t)g;
    }
    return 1;
}

static void sdp_server_rx(struct bt_kanal* k, const uint8_t* d, uint16_t n) {
    if (n < 5) return;
    uint8_t art = d[0];
    const uint8_t* p = d + 5; uint32_t pn = (uint32_t)n - 5;
    static uint8_t r[16 + sizeof satz];
    int o = 5, passt = 0;
    if (art == 0x02 || art == 0x06) passt = muster_passt(p, pn);
    else if (art == 0x04) passt = pn >= 4 && p[0] == 0 && p[1] == 1 && p[2] == 0 && p[3] == 1;
    else return;
    if (art == 0x02) {                                   /* ServiceSearch */
        r[0] = 0x03;
        r[o++] = 0; r[o++] = (uint8_t)passt; r[o++] = 0; r[o++] = (uint8_t)passt;
        if (passt) { r[o++] = 0; r[o++] = 1; r[o++] = 0; r[o++] = 1; }
    } else {                                             /* ServiceAttribute / ServiceSearchAttribute */
        r[0] = (uint8_t)(art + 1);
        int listen = art == 0x06;
        int innen = passt ? SATZ_N + 2 : 0;
        int gesamt = listen ? innen + 2 : SATZ_N + 2;
        if (art == 0x04 && !passt) gesamt = 2;
        r[o++] = (uint8_t)(gesamt >> 8); r[o++] = (uint8_t)gesamt;
        if (listen) { r[o++] = 0x35; r[o++] = (uint8_t)innen; }
        if (passt) { r[o++] = 0x35; r[o++] = (uint8_t)SATZ_N; memcpy(r + o, satz, SATZ_N); o += SATZ_N; }
        else if (art == 0x04) { r[o++] = 0x35; r[o++] = 0; }
    }
    r[o++] = 0;                                          /* keine Fortsetzung */
    r[1] = d[1]; r[2] = d[2];
    r[3] = (uint8_t)((o - 5) >> 8); r[4] = (uint8_t)(o - 5);
    bt_l2cap_senden(k, r, (uint16_t)o);
}
static void sdp_server_ev(struct bt_kanal* k, int e) { (void)k; (void)e; }
static int sdp_annehmen(struct bt_kanal* k) { k->rx = sdp_server_rx; k->ereignis = sdp_server_ev; return 1; }

/* Eingehend: nur das gemerkte, verschluesselte Geraet */
static int rfcomm_annehmen(struct bt_kanal* k) {
    struct bt_verb* v = bt_verb_von_handle(k->handle);
    uint8_t a[6];
    if (!v || !v->verschluesselt || !bt_store_anruf(a, 0) || !adr_gleich(a, v->addr)) return 0;
    if (H.zustand == HFP_VERBUNDEN || bt_rfcomm_zustand()) return 0;
    memset(&H, 0, sizeof H);
    H.zustand = HFP_VERBINDE; H.schritt = S_RFCOMM; H.handle = v->handle; memcpy(H.addr, v->addr, 6);
    H.frist = timer_get_ticks() + 1500; fehler_ = "";
    return bt_rfcomm_annehmen(k, UNSER_KANAL, rf_rx, rf_ereignis);
}

/* ── Verbindungsaufbau (von uns aus) ── */
static void sdp_starten(void) { H.schritt = S_SDP; }

static int verbinden(const uint8_t* addr) {
    if (!bt_bereit()) return 0;
    if (H.zustand == HFP_VERBINDE || H.zustand == HFP_VERBUNDEN) return adr_gleich(addr, H.addr);
    memset(&H, 0, sizeof H);
    H.zustand = HFP_VERBINDE; H.schritt = S_ACL; memcpy(H.addr, addr, 6); fehler_ = "";
    H.frist = timer_get_ticks() + 3000;
    struct bt_verb* v = bt_verb_von_addr(H.addr, 0);
    if (v) {
        H.handle = v->handle;
        if (v->verschluesselt) sdp_starten(); else { H.schritt = S_SICHER; bt_pair_klassisch_starten(v); }
        return 1;
    }
    if (bt_verbinden(H.addr, 0) != 0) { ende("Verbindung konnte nicht gestartet werden."); return 0; }
    return 1;
}

int bt_hfp_verbinden(const uint8_t* addr, const char* name) {
    uint8_t a[6]; memcpy(a, addr, 6);
    if (H.zustand && !adr_gleich(a, H.addr)) bt_hfp_trennen();
    bt_store_anruf_setzen(a, name ? name : "");
    return verbinden(a);
}
int bt_hfp_verbinden_gemerkt(void) { uint8_t a[6]; if (!bt_store_anruf(a, 0)) return -1; return verbinden(a) ? 0 : -1; }
void bt_hfp_trennen(void) { if (H.zustand) ende(""); fehler_ = ""; H.zustand = HFP_AUS; }
void bt_hfp_vergessen(void) { bt_hfp_trennen(); bt_store_anruf_setzen(0, 0); }

void bt_hfp_verbindung_neu(struct bt_verb* v, uint8_t status) {
    (void)status;
    if (H.zustand != HFP_VERBINDE || H.schritt != S_ACL) return;
    if (!v) { ende("Das Geraet antwortet nicht."); return; }
    if (v->le || !adr_gleich(v->addr, H.addr)) return;
    H.handle = v->handle; H.schritt = S_SICHER;
}

void bt_hfp_sicher(struct bt_verb* v, uint8_t status) {
    if (H.zustand != HFP_VERBINDE || H.schritt != S_SICHER || v->handle != H.handle) return;
    if (status != 0) { ende("Kopplung fehlgeschlagen oder nicht mehr gueltig."); return; }
    sdp_starten();
}

void bt_hfp_weg(struct bt_verb* v) {
    if (!H.zustand || v->handle != H.handle) return;
    ende(H.zustand == HFP_VERBUNDEN ? "" : "Verbindung wurde getrennt.");
}

static void anruf_melden(void) {
    uint64_t jetzt = timer_get_ticks();
    int neu = ms.anruf, alt = H.anruf;
    if (neu != alt) {
        H.anruf = neu;
        if ((neu == ANRUF_VERBUNDEN) != (alt == ANRUF_VERBUNDEN)) ciev(2, neu == ANRUF_VERBUNDEN);
        if (wert_setup(neu) != wert_setup(alt)) ciev(3, wert_setup(neu));
        if (neu == ANRUF_EINGEHEND) H.klingel_zeit = 0;
        /* Sprachkanal: ab dem Waehlen bzw. ab dem Annehmen; beim Klingeln laeutet die Uhr selbst */
        if (neu == ANRUF_WAEHLT || neu == ANRUF_KLINGELT_GEGEN || neu == ANRUF_VERBUNDEN) bt_sco_oeffnen(H.handle);
        else if (neu == ANRUF_KEINER) bt_sco_schliessen();
    }
    if (neu == ANRUF_EINGEHEND && jetzt >= H.klingel_zeit) {
        H.klingel_zeit = jetzt + 300;
        sende("RING");
        if (H.clip && ms.anruf_nr[0]) {
            char z[96]; z[0] = 0; an(z, "+CLIP: \"", sizeof z); an(z, ms.anruf_nr, sizeof z); an(z, ms.anruf_nr[0] == '+' ? "\",145" : "\",129", sizeof z);
            sende(z);
        }
    }
    int sv = ms.im_netz ? 1 : 0, sg = wert_signal();
    if (sv != H.service) { H.service = sv; ciev(1, sv); }
    if (sg != H.signal) { H.signal = sg; ciev(5, sg); }
}

void bt_hfp_tick(void) {
    static int angemeldet;
    if (!angemeldet) { angemeldet = 1; bt_l2cap_psm_lauschen(BT_PSM_SDP_, sdp_annehmen); bt_l2cap_psm_lauschen(BT_PSM_RFCOMM, rfcomm_annehmen); }
    if (!bt_bereit()) { bereit_seit = 0; selbst_versucht = 0; return; }
    uint64_t jetzt = timer_get_ticks();
    if (!bereit_seit) bereit_seit = jetzt;
    /* einmal nach dem Start und bei jedem neuen Anruf von uns aus verbinden */
    static uint64_t pruef;
    if (jetzt >= pruef) {
        pruef = jetzt + 20;
        status_lesen();
        uint8_t a[6];
        int neuer_anruf = ms.anruf != ANRUF_KEINER && anruf_alt == ANRUF_KEINER;
        anruf_alt = ms.anruf;
        if ((H.zustand == HFP_AUS || H.zustand == HFP_FEHLER) && bt_store_anruf(a, 0) && (neuer_anruf || (!selbst_versucht && jetzt > bereit_seit + 1000))) {
            selbst_versucht = 1; verbinden(a);
        }
        if (H.zustand == HFP_VERBUNDEN && H.cmer) anruf_melden();
    }
    if (H.zustand == HFP_VERBINDE) {
        if (jetzt > H.frist) { ende("Keine Antwort vom Geraet."); return; }
        if (H.schritt == S_SDP && !bt_sdp_beschaeftigt()) {
            H.schritt = S_SDP_LAEUFT;
            if (!bt_sdp_suchen(H.handle, 0x111E, sdp_fertig, 0)) ende("Die Dienstsuche liess sich nicht starten.");
        }
    }
}
