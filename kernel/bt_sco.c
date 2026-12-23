/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Sprachkanal, siehe bt_sco.h. */
#include "bt_sco.h"
#include "dma.h"
#include "serial.h"
#include "string.h"
#include "timer.h"

#define OP_SETUP_SYNC   0x0428
#define OP_ACCEPT_SYNC  0x0429
#define OP_REJECT_SYNC  0x042A
#define OP_DISCONNECT_  0x0406
#define OP_VOICE        0x0C26

#define PAKET_DATEN 48                 /* 3 ms Ton je HCI-SCO-Paket */
#define RING 8192                      /* je Richtung; ~0,5 s */
#define VORLAUF_PAKETE 10              /* 30 ms Reserve im Sendering des Controllers */

struct ring { uint8_t d[RING]; uint32_t kopf, fuss; };
static struct ring hin, her;           /* hin = zum Headset, her = vom Headset */

static int zustand, versuch;           /* versuch: 0 = eSCO (EV3), 1 = SCO (HV3) */
static uint16_t acl, sco;
static uint64_t start;
static const char* fehler_ = "";

/* USB */
static struct usb_geraet* dev;
static uint8_t ifnr, alt, ep_in, ep_out, iv_in, iv_out;
static uint16_t mps_in, mps_out;
static int usb_an;                     /* Endpunkte laufen */
static uint8_t out_adresse;            /* der Ausgabe-Endpunkt kann je Geraet nur einmal eingerichtet werden */
static uint8_t konfig[1024];
static uint64_t ab_zeit;               /* != 0: Endpunkte erst zu diesem Zeitpunkt abbauen */
#define NACHLAUF 10                    /* 100 ms: eingereihte Ausgabepakete (hoechstens ~30 ms) vorher abfliessen lassen */

/* aus den Ereignissen nur vormerken; USB-Arbeit erledigt bt_sco_tick() (nicht mitten in der Ereignisverarbeitung) */
static int neu_steht, anfrage_offen, anfrage_erlaubt;
static uint8_t anfrage_addr[6], anfrage_art;

/* Zusammensetzen der eingehenden SCO-Pakete */
static uint8_t rx_kopf[3]; static int rx_kopf_n, rx_rest;
static int soll_senden;                /* Byte, die noch zum Controller gehen sollen (vom Empfang getaktet) */
static uint64_t rx_zeit, takt_zeit;

static uint16_t le16(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }

static uint32_t ring_n(const struct ring* r) { return r->kopf - r->fuss; }
static void ring_rein(struct ring* r, const uint8_t* d, int n) {
    for (int i = 0; i < n; i++) {
        if (r->kopf - r->fuss >= RING) r->fuss += 2;          /* voll: aeltestes Abtastpaar faellt weg */
        r->d[r->kopf++ % RING] = d[i];
    }
}
static int ring_raus(struct ring* r, uint8_t* d, int n) {
    int i = 0; while (i < n && r->fuss != r->kopf) d[i++] = r->d[r->fuss++ % RING];
    return i;
}

void bt_sco_schreiben(const void* pcm, int n) {
    if (zustand != 2) return;
    ring_rein(&hin, (const uint8_t*)pcm, n);
    while (ring_n(&hin) > 4800) hin.fuss += 2;                /* hoechstens 0,3 s Verzoegerung */
}
int bt_sco_lesen(void* pcm, int max) { return ring_raus(&her, (uint8_t*)pcm, max & ~1); }
int bt_sco_wartend(void) { return (int)ring_n(&her); }
int bt_sco_zustand(void) { return zustand; }
const char* bt_sco_fehlertext(void) { return fehler_; }

/* Alternative der Schnittstelle 1 suchen: die kleinste mit mindestens 17 Byte je Frame (ein 16-Bit-Kanal), sonst die groesste */
static int endpunkte_suchen(struct usb_geraet* g) {
    uint8_t setup[8];
    usb_setup_paket_bauen(setup, 0x80, 0x06, 0x0200, 0, 9);
    if (usb_control_transfer(g->adresse, g->max_paketgroesse0, setup, konfig, 9, 1, g->lowspeed) < 9) return 0;
    uint16_t gesamt = le16(konfig + 2);
    if (gesamt > sizeof konfig) gesamt = sizeof konfig;
    usb_setup_paket_bauen(setup, 0x80, 0x06, 0x0200, 0, gesamt);
    int n = usb_control_transfer(g->adresse, g->max_paketgroesse0, setup, konfig, gesamt, 1, g->lowspeed);
    if (n < 9) return 0;
    if (gesamt > (uint16_t)n) gesamt = (uint16_t)n;
    int bester = 0; alt = 0; mps_in = mps_out = 0;
    int cur_if = -1, cur_alt = 0;
    uint8_t ei = 0, eo = 0, ii = 0, io = 0; uint16_t mi = 0, mo = 0;
    for (int pos = konfig[0]; pos + 2 <= gesamt; ) {
        uint8_t len = konfig[pos], typ = konfig[pos + 1];
        if (!len) break;
        if (typ == 4 && pos + 9 <= gesamt) {
            cur_if = konfig[pos + 2]; cur_alt = konfig[pos + 3];
            ei = eo = 0; mi = mo = 0;
        } else if (typ == 5 && pos + 7 <= gesamt && (konfig[pos + 3] & 3) == 1 && cur_if == 1 && cur_alt > 0) {
            uint8_t a = konfig[pos + 2]; uint16_t mp = le16(konfig + pos + 4) & 0x7FF;
            if (a & 0x80) { ei = a; mi = mp; ii = konfig[pos + 6]; } else { eo = a; mo = mp; io = konfig[pos + 6]; }
            if (ei && eo && mi && mo) {
                int wert = mo >= 17 ? 10000 - mo : mo;
                if (wert > bester) { bester = wert; ifnr = 1; alt = (uint8_t)cur_alt; ep_in = ei; ep_out = eo; mps_in = mi; mps_out = mo; iv_in = ii; iv_out = io; }
            }
        }
        pos += len;
    }
    return alt != 0;
}

static int usb_alternative(uint8_t a) {
    uint8_t setup[8];
    usb_setup_paket_bauen(setup, 0x01, 0x0B, a, 1, 0);
    return usb_control_transfer(dev->adresse, dev->max_paketgroesse0, setup, 0, 0, 0, dev->lowspeed) >= 0;
}

static void usb_abbauen(void) {
    if (!ab_zeit || !dev) return;
    const struct usb_hc_ops* hc = usb_hc_ops_lesen();
    ab_zeit = 0;
    if (hc && hc->iso_in_stoppen) hc->iso_in_stoppen(dev->adresse, ep_in);
    usb_alternative(0);
}

/* Nur vormerken: Die Alternative 0 darf erst kommen, wenn keine isochronen Ausgaben mehr unterwegs sind */
static void usb_stoppen(void) {
    if (!usb_an) return;
    usb_an = 0;
    ab_zeit = timer_get_ticks() + NACHLAUF;
}

static int usb_starten(void) {
    const struct usb_hc_ops* hc = usb_hc_ops_lesen();
    if (!dev || !hc || !hc->iso_out_einrichten || !hc->iso_in_einrichten) return 0;
    usb_abbauen();                                   /* noch offener Abbau vom vorigen Gespraech */
    if (out_adresse != dev->adresse) {
        if (!hc->iso_out_einrichten(dev->adresse, ep_out, mps_out, iv_out)) return 0;
        out_adresse = dev->adresse;
    }
    if (!hc->iso_in_einrichten(dev->adresse, ep_in, mps_in, 0, mps_in, iv_in)) return 0;
    if (!usb_alternative(alt)) { hc->iso_in_stoppen(dev->adresse, ep_in); return 0; }
    if (!hc->iso_in_starten(dev->adresse, ep_in)) { hc->iso_in_stoppen(dev->adresse, ep_in); return 0; }
    usb_an = 1;
    return 1;
}

static void aus(const char* grund) {
    fehler_ = grund;
    zustand = 0;
    usb_stoppen();
}

/* Parameter nach Bluetooth Core: 8000 Byte/s je Richtung, 16 Bit linear hinein, CVSD ueber Funk */
static void parameter(uint8_t* d, int v) {
    static const uint8_t esco[13] = { 0x40, 0x1F, 0, 0, 0x40, 0x1F, 0, 0, 0x0A, 0x00, 0x60, 0x00, 0x01 };
    static const uint8_t sco_[13] = { 0x40, 0x1F, 0, 0, 0x40, 0x1F, 0, 0, 0xFF, 0xFF, 0x60, 0x00, 0xFF };
    memcpy(d, v ? sco_ : esco, 13);
    d[13] = v ? 0xC4 : 0xC8; d[14] = 0x03;        /* HV3 bzw. EV3, keine EDR-Pakettypen */
}

static void aufbau_senden(void) {
    uint8_t d[17];
    d[0] = (uint8_t)acl; d[1] = (uint8_t)(acl >> 8);
    parameter(d + 2, versuch);
    bt_befehl(OP_SETUP_SYNC, d, 17);
    start = timer_get_ticks();
}

static int vorbereiten(void) {
    struct usb_geraet* g = bt_hci_usb_geraet();
    if (!g) { fehler_ = "Kein Bluetooth-Adapter."; return 0; }
    const struct usb_hc_ops* hc = usb_hc_ops_lesen();
    if (!hc || !hc->iso_out_einrichten || !hc->iso_in_einrichten) { fehler_ = "Dieser USB-Controller kann keinen Sprachkanal (nur USB 3 / xHCI)."; return 0; }
    if (g != dev || out_adresse != g->adresse) {
        dev = g;
        if (!endpunkte_suchen(g)) { dev = 0; fehler_ = "Der Adapter bietet keinen Sprachkanal ueber USB an."; return 0; }
    }
    uint8_t v[2] = { 0x60, 0x00 };
    bt_befehl(OP_VOICE, v, 2);
    return 1;
}

int bt_sco_oeffnen(uint16_t handle) {
    if (zustand) return 0;
    fehler_ = "";
    if (!vorbereiten()) return -1;
    acl = handle; versuch = 0; zustand = 1;
    aufbau_senden();
    return 0;
}

void bt_sco_schliessen(void) {
    neu_steht = 0;
    if (!zustand) return;
    if (zustand == 2) { uint8_t d[3] = { (uint8_t)sco, (uint8_t)(sco >> 8), 0x13 }; bt_befehl(OP_DISCONNECT_, d, 3); }
    aus("");
}

static void steht(void) {
    hin.kopf = hin.fuss = her.kopf = her.fuss = 0;
    rx_kopf_n = rx_rest = 0; soll_senden = VORLAUF_PAKETE * PAKET_DATEN;
    rx_zeit = takt_zeit = timer_get_ticks();
    if (!usb_starten()) {
        uint8_t d[3] = { (uint8_t)sco, (uint8_t)(sco >> 8), 0x13 }; bt_befehl(OP_DISCONNECT_, d, 3);
        aus("Der Sprachkanal des Adapters liess sich nicht einrichten.");
        return;
    }
    zustand = 2; fehler_ = "";
    serial_debug_print("[bt] Sprachkanal steht.\n");
}

int bt_sco_ereignis(uint8_t code, const uint8_t* p, uint8_t n, int erlaubt) {
    if (code == 0x04 && n >= 10 && p[9] != 1) {             /* eingehender Sprachkanal (Verbindungsart 0 SCO, 2 eSCO) */
        memcpy(anfrage_addr, p, 6); anfrage_art = p[9]; anfrage_erlaubt = erlaubt; anfrage_offen = 1;
        return 1;
    }
    if (code == 0x2C && n >= 17) {                          /* Synchronous Connection Complete */
        if (zustand != 1) return 1;
        if (p[0] == 0) { sco = le16(p + 1) & 0x0FFF; neu_steht = 1; }
        else if (versuch == 0) { versuch = 1; aufbau_senden(); }
        else aus("Das Headset hat den Sprachkanal abgelehnt.");
        return 1;
    }
    if (code == 0x05 && n >= 4 && zustand == 2 && (le16(p + 1) & 0x0FFF) == sco) { aus(""); return 1; }
    return 0;
}

void bt_sco_adapter_weg(void) { zustand = 0; usb_an = 0; ab_zeit = 0; dev = 0; out_adresse = 0; neu_steht = anfrage_offen = 0; }

static void anfrage_bearbeiten(void) {
    anfrage_offen = 0;
    if (anfrage_erlaubt && !zustand && vorbereiten()) {
        struct bt_verb* v = bt_verb_von_addr(anfrage_addr, 0);
        acl = v ? v->handle : 0;
        uint8_t d[21]; memcpy(d, anfrage_addr, 6); parameter(d + 6, anfrage_art == 0);
        bt_befehl(OP_ACCEPT_SYNC, d, 21);
        zustand = 1; versuch = 1; start = timer_get_ticks();
    } else {
        uint8_t d[7]; memcpy(d, anfrage_addr, 6); d[6] = 0x0D;       /* abgelehnt */
        bt_befehl(OP_REJECT_SYNC, d, 7);
    }
}

/* Byte aus den isochronen Paketen zu HCI-SCO-Paketen (Handle, Laenge, Daten) zusammensetzen */
static void empfangen(const uint8_t* d, int n) {
    /* nach verlorenen Frames: ein Frame, das mit einem passenden Kopf beginnt, setzt neu auf */
    if (rx_rest > 0 && n >= 3 && (le16(d) & 0x0FFF) == sco && d[2] == rx_kopf[2] && rx_rest < n - 3) rx_rest = 0, rx_kopf_n = 0;
    int i = 0;
    while (i < n) {
        if (rx_rest > 0) {
            int k = n - i; if (k > rx_rest) k = rx_rest;
            ring_rein(&her, d + i, k);
            soll_senden += k; rx_rest -= k; i += k;
            if (!rx_rest) rx_kopf_n = 0;
            continue;
        }
        rx_kopf[rx_kopf_n++] = d[i++];
        if (rx_kopf_n == 2 && (le16(rx_kopf) & 0x0FFF) != sco) { rx_kopf[0] = rx_kopf[1]; rx_kopf_n = 1; }
        else if (rx_kopf_n == 3) { rx_rest = rx_kopf[2]; if (!rx_rest) rx_kopf_n = 0; }
    }
}

static void senden(void) {
    const struct usb_hc_ops* hc = usb_hc_ops_lesen();
    static uint8_t p[3 + PAKET_DATEN];
    static uint16_t teile[8];
    while (soll_senden >= PAKET_DATEN) {
        int anzahl = (3 + PAKET_DATEN + mps_out - 1) / mps_out;
        if (anzahl > 8 || hc->iso_out_frei(dev->adresse, ep_out) < anzahl) return;
        p[0] = (uint8_t)sco; p[1] = (uint8_t)(sco >> 8); p[2] = PAKET_DATEN;
        int k = ring_raus(&hin, p + 3, PAKET_DATEN);
        memset(p + 3 + k, 0, (size_t)(PAKET_DATEN - k));        /* nichts da: Stille */
        for (int i = 0, rest = 3 + PAKET_DATEN; i < anzahl; i++, rest -= mps_out) teile[i] = (uint16_t)(rest > mps_out ? mps_out : rest);
        if (hc->iso_out_queue(dev->adresse, ep_out, p, teile, anzahl) != anzahl) return;
        soll_senden -= PAKET_DATEN;
    }
}

void bt_sco_tick(void) {
    uint64_t jetzt = timer_get_ticks();
    if (ab_zeit && jetzt >= ab_zeit) usb_abbauen();
    if (anfrage_offen) anfrage_bearbeiten();
    if (neu_steht) { neu_steht = 0; if (zustand == 1) steht(); }
    if (zustand == 1 && jetzt - start > 800) { aus("Keine Antwort beim Aufbau des Sprachkanals."); return; }
    if (zustand != 2 || !usb_an) return;
    const struct usb_hc_ops* hc = usb_hc_ops_lesen();
    static uint8_t frame[1024];
    for (int i = 0; i < 300; i++) {
        int n = hc->iso_in_lesen(dev->adresse, ep_in, frame, sizeof frame);
        if (n < 0) break;
        if (n) { empfangen(frame, n); rx_zeit = jetzt; }
    }
    /* Adapter schickt nichts (Gegenstelle stumm): nach der Uhr takten, 160 Byte je 10 ms */
    if (jetzt - rx_zeit > 10) { if (jetzt != takt_zeit) soll_senden += (int)(jetzt - takt_zeit) * 160; }
    takt_zeit = jetzt;
    if (soll_senden > VORLAUF_PAKETE * PAKET_DATEN) soll_senden = VORLAUF_PAKETE * PAKET_DATEN;
    senden();
}
