/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* USB-Seriell, siehe usb_seriell.h. */
#include "usb_seriell.h"
#include "treiber.h"
#include "dma.h"
#include "serial.h"
#include "string.h"
#include "seriell_teiler.h"

enum { ART_KEINE = 0, ART_CDC, ART_FTDI, ART_CP210X, ART_CH340, ART_VENDOR };

#define RX_PUF 512
#define RING   16384

struct usb_ser {
    int benutzt, art, offen, armiert, modem;
    uint8_t adresse, max0, lowspeed, ep_in, ep_out, comm_if, data_if, ftdi_index;
    uint16_t mps_in, mps_out, vid, pid;
    uint8_t* rx; uint8_t* tx;
    uint8_t ring[RING]; uint32_t kopf, fuss;
    uint8_t ch_version;
    int dtr, rts;
    uint32_t baud; int datenbits, paritaet, stopbits;   /* zuletzt gesetzt (fuer set_baud) */
    char name[12], art_text[48];
};
static struct usb_ser ser[USB_SER_MAX];
static uint8_t konfig[512];

static int steuer(struct usb_ser* s, uint8_t typ, uint8_t req, uint16_t wv, uint16_t wi, void* d, uint16_t len, int in) {
    uint8_t setup[8];
    usb_setup_paket_bauen(setup, typ, req, wv, wi, len);
    return usb_control_transfer(s->adresse, s->max0, setup, d, len, in, s->lowspeed);
}
static void hex4(char* o, uint16_t v) { static const char* h = "0123456789ABCDEF"; for (int i = 3; i >= 0; i--) { o[i] = h[v & 15]; v >>= 4; } }
static void text_an(char* d, const char* s, int max) { int n = (int)strlen(d); while (*s && n < max - 1) d[n++] = *s++; d[n] = 0; }

/* Konfigurationsdeskriptor durchsuchen: Bulk-IN/OUT (und bei CDC die Steuer-Schnittstelle) */
static int endpunkte_suchen(struct usb_geraet* g, struct usb_ser* s, int cdc, int vendor, int ab_if) {
    uint8_t setup[8];
    usb_setup_paket_bauen(setup, 0x80, 0x06, 0x0200, 0, 9);
    if (usb_control_transfer(g->adresse, g->max_paketgroesse0, setup, konfig, 9, 1, g->lowspeed) < 9) return 0;
    uint16_t gesamt = (uint16_t)(konfig[2] | (konfig[3] << 8));
    if (gesamt > sizeof konfig) gesamt = sizeof konfig;
    usb_setup_paket_bauen(setup, 0x80, 0x06, 0x0200, 0, gesamt);
    int n = usb_control_transfer(g->adresse, g->max_paketgroesse0, setup, konfig, gesamt, 1, g->lowspeed);
    if (n < 9) return 0;
    if (gesamt > (uint16_t)n) gesamt = (uint16_t)n;
    int pos = konfig[0], cur_if = -1, cur_alt = 0, cur_klasse = 0, cur_sub = 0, cur_proto = 0, comm = -1, daten = -1;
    s->ep_in = s->ep_out = 0;
    while (pos + 2 <= gesamt) {
        uint8_t len = konfig[pos], typ = konfig[pos + 1];
        if (!len) break;
        if (typ == 4 && pos + 9 <= gesamt) {
            cur_if = konfig[pos + 2]; cur_alt = konfig[pos + 3]; cur_klasse = konfig[pos + 5]; cur_sub = konfig[pos + 6]; cur_proto = konfig[pos + 7];
            if (cdc && cur_klasse == 0x02 && cur_sub == 0x02 && cur_proto != 0xFF && comm < 0 && cur_if > ab_if) comm = cur_if;   /* 0xFF waere RNDIS */
        } else if (typ == 5 && pos + 7 <= gesamt && (konfig[pos + 3] & 3) == 2 && cur_alt == 0) {
            int passt = cdc ? (cur_klasse == 0x0A && comm >= 0 && (daten < 0 || daten == cur_if))
                : vendor ? (cur_klasse == 0xFF && cur_if > ab_if && (daten < 0 || daten == cur_if))
                         : (daten < 0 || daten == cur_if);
            if (passt) {
                uint8_t adr = konfig[pos + 2]; uint16_t mp = (uint16_t)(konfig[pos + 4] | (konfig[pos + 5] << 8)) & 0x7FF;
                daten = cur_if;
                if ((adr & 0x80) && !s->ep_in) { s->ep_in = adr; s->mps_in = mp; }
                if (!(adr & 0x80) && !s->ep_out) { s->ep_out = adr; s->mps_out = mp; }
            }
        }
        pos += len;
    }
    if (cdc && comm < 0) return 0;
    s->comm_if = (uint8_t)(comm < 0 ? 0 : comm); s->data_if = (uint8_t)(daten < 0 ? 0 : daten);
    return s->ep_in && s->ep_out;
}

/* Uebernimmt eine Schnittstelle des Geraets (ab Schnittstelle ab_if+1). Rueckgabe: Platz oder -1. */
static int uebernehmen(struct usb_geraet* g, int art, int ab_if, int konfig_setzen) {
    const struct usb_hc_ops* hc = usb_hc_ops_lesen();
    uint16_t vid = g->dev_desc.idVendor, pid = g->dev_desc.idProduct;
    struct usb_ser* s = 0;
    /* Hersteller-Schnittstellen (Modems) kommen von hinten, damit die ersten Plaetze fuer das Terminal frei bleiben */
    if (art == ART_VENDOR) { for (int i = USB_SER_MAX - 1; i >= 0; i--) if (!ser[i].benutzt) { s = &ser[i]; break; } }
    else { for (int i = 0; i < USB_SER_MAX; i++) if (!ser[i].benutzt) { s = &ser[i]; break; } }
    if (!s) return -1;
    int slot = (int)(s - ser);
    memset(s, 0, sizeof *s);
    s->adresse = g->adresse; s->max0 = g->max_paketgroesse0; s->lowspeed = g->lowspeed; s->vid = vid; s->pid = pid;
    if (!endpunkte_suchen(g, s, art == ART_CDC, art == ART_VENDOR, ab_if)) return -1;
    /* Konfiguration waehlen (nur beim ersten Platz eines Geraets) und Endpunkte beim Controller anmelden */
    if (konfig_setzen) steuer(s, 0x00, 0x09, konfig[5], 0, 0, 0, 0);
    if (!hc->bulk_endpunkt_einrichten(s->adresse, s->ep_in, s->mps_in, 1) || !hc->bulk_endpunkt_einrichten(s->adresse, s->ep_out, s->mps_out, 0)) {
        serial_debug_print("[usbser] Bulk-Endpunkte nicht einrichtbar.\n");
        return -1;
    }
    static uint8_t* rx_puf[USB_SER_MAX]; static uint8_t* tx_puf[USB_SER_MAX];   /* DMA-Puffer bleiben je Platz bestehen */
    if (!rx_puf[slot]) rx_puf[slot] = (uint8_t*)dma_alloc(RX_PUF, 64);
    if (!tx_puf[slot]) tx_puf[slot] = (uint8_t*)dma_alloc(RX_PUF, 64);
    if (!rx_puf[slot] || !tx_puf[slot]) return -1;
    s->rx = rx_puf[slot]; s->tx = tx_puf[slot];
    s->art = art; s->ftdi_index = (uint8_t)((art == ART_FTDI && (pid == 0x6010 || pid == 0x6011)) ? 1 : 0);
    s->benutzt = 1;
    s->name[0] = 0; text_an(s->name, "USB-COM", sizeof s->name); s->name[7] = (char)('1' + slot); s->name[8] = 0;
    static const char* namen[6] = { "", "CDC-ACM", "FTDI", "CP210x", "CH340", "Seriell (Hersteller)" };
    char k[12] = " (0000:0000)"; hex4(k + 2, vid); hex4(k + 7, pid);
    s->art_text[0] = 0; text_an(s->art_text, namen[art], sizeof s->art_text); text_an(s->art_text, k, sizeof s->art_text);
    char info[80]; info[0] = 0; text_an(info, "USB-Seriell ", sizeof info); text_an(info, s->art_text, sizeof info);
    treiber_eintragen(s->name, "1.0", info, TR_LAEUFT, TK_ANSCHLUESSE);
    serial_debug_print("[usbser] "); serial_debug_print(s->name); serial_debug_print(": "); serial_debug_print(s->art_text); serial_debug_print("\n");
    return slot;
}

/* Zaehlt Hersteller-Schnittstellen mit Bulk-Paar (ein Modem hat mehrere: Diagnose, GPS, AT ...) */
static int vendor_zaehlen(struct usb_geraet* g) {
    struct usb_ser t; int n = 0, ab = -1;
    while (n < 8) {
        memset(&t, 0, sizeof t);
        if (!endpunkte_suchen(g, &t, 0, 1, ab)) break;
        n++; ab = t.data_if;
    }
    return n;
}

static int pruefen_intern(struct usb_geraet* g, int verbund);
int usb_seriell_geraet_pruefen(struct usb_geraet* g) { return pruefen_intern(g, 0); }
/* Verbundgeraet: nur die CDC-ACM-Schnittstellen, Konfiguration bleibt wie sie ist (der Massenspeicher-Teil laeuft schon) */
int usb_seriell_verbund_pruefen(struct usb_geraet* g) { return pruefen_intern(g, 1); }
static int pruefen_intern(struct usb_geraet* g, int verbund) {
    if (!g) return 0;
    const struct usb_hc_ops* hc = usb_hc_ops_lesen();
    if (!hc || !hc->bulk_endpunkt_einrichten || !hc->bulk_transfer || !hc->bulk_in_starten || !hc->bulk_in_ergebnis) return 0;
    uint16_t vid = g->dev_desc.idVendor, pid = g->dev_desc.idProduct;
    int art = ART_KEINE;
    if (verbund) art = ART_CDC;
    else if (vid == 0x0403 && (pid == 0x6001 || pid == 0x6010 || pid == 0x6011 || pid == 0x6014 || pid == 0x6015)) art = ART_FTDI;
    else if (vid == 0x10C4 && (pid == 0xEA60 || pid == 0xEA70 || pid == 0xEA71)) art = ART_CP210X;
    else if (vid == 0x1A86 && (pid == 0x7523 || pid == 0x5523 || pid == 0x7522)) art = ART_CH340;
    else if (g->dev_desc.bNumConfigurations >= 1) art = ART_CDC;   /* wird unten am Deskriptor geprueft */
    int erster = uebernehmen(g, art, -1, verbund ? 0 : 1);
    if (erster < 0 && art == ART_CDC && !verbund) {
        /* Kein CDC-ACM: Modems mit Hersteller-Schnittstellen (Klasse FF). Nur mit mindestens zwei solchen Schnittstellen
         * mit Bulk-Paar, damit einzelne Hersteller-Geraete (Adapter, Dongles) nicht versehentlich beansprucht werden. */
        if (vendor_zaehlen(g) >= 2) { art = ART_VENDOR; erster = uebernehmen(g, art, -1, 1); }
    }
    if (erster < 0) return 0;
    if (art == ART_CDC || art == ART_VENDOR) {
        /* weitere Schnittstellen desselben Geraets (Modem: AT-Schnittstelle ist selten die erste) */
        int ab = ser[erster].data_if;
        for (int i = 0; i < 6; i++) {
            int w = uebernehmen(g, art, ab, 0);
            if (w < 0) break;
            ab = ser[w].data_if;
        }
    }
    return 1;
}

void usb_seriell_geraet_entfernt(struct usb_geraet* g) {
    if (!g) return;
    for (int i = 0; i < USB_SER_MAX; i++) {
        struct usb_ser* s = &ser[i];
        if (!s->benutzt || s->adresse != g->adresse) continue;
        s->benutzt = 0; s->offen = 0; s->armiert = 0;
        treiber_eintragen(s->name, "1.0", "USB-Seriell: abgezogen", TR_KEIN_GERAET, TK_ANSCHLUESSE);
    }
}

int usb_seriell_vorhanden(int slot) { return slot >= 0 && slot < USB_SER_MAX && ser[slot].benutzt; }
int usb_seriell_belegt(int slot) { return slot >= 0 && slot < USB_SER_MAX && ser[slot].benutzt && ser[slot].modem; }
void usb_seriell_modem_markieren(int slot, int ein) { if (slot >= 0 && slot < USB_SER_MAX && ser[slot].benutzt) ser[slot].modem = ein ? 1 : 0; }
int usb_seriell_offen(int slot) { return slot >= 0 && slot < USB_SER_MAX && ser[slot].benutzt && ser[slot].offen; }
int usb_seriell_geraet_adresse(int slot) { return usb_seriell_vorhanden(slot) ? ser[slot].adresse : -1; }
int usb_seriell_vid(int slot) { return usb_seriell_vorhanden(slot) ? ser[slot].vid : 0; }
int usb_seriell_schnittstelle(int slot) { return usb_seriell_vorhanden(slot) ? ser[slot].data_if : -1; }
const char* usb_seriell_name(int slot) { return usb_seriell_vorhanden(slot) ? ser[slot].name : ""; }
const char* usb_seriell_art(int slot) { return usb_seriell_vorhanden(slot) ? ser[slot].art_text : ""; }

/* Baudraten-Teiler: kernel/seriell_teiler.h */
int usb_seriell_dtr_rts(int slot, int dtr, int rts) {
    if (!usb_seriell_vorhanden(slot)) return -1;
    struct usb_ser* s = &ser[slot];
    s->dtr = dtr; s->rts = rts;
    switch (s->art) {
        case ART_CDC:   return steuer(s, 0x21, 0x22, (uint16_t)((dtr ? 1 : 0) | (rts ? 2 : 0)), s->comm_if, 0, 0, 0) < 0 ? -1 : 0;
        case ART_FTDI:  return steuer(s, 0x40, 0x01, (uint16_t)(0x0300 | (dtr ? 1 : 0) | (rts ? 2 : 0)), s->ftdi_index, 0, 0, 0) < 0 ? -1 : 0;
        case ART_CP210X:return steuer(s, 0x41, 0x07, (uint16_t)(0x0300 | (dtr ? 1 : 0) | (rts ? 2 : 0)), s->data_if, 0, 0, 0) < 0 ? -1 : 0;
        case ART_VENDOR:return steuer(s, 0x21, 0x22, (uint16_t)((dtr ? 1 : 0) | (rts ? 2 : 0)), s->data_if, 0, 0, 0) < 0 ? -1 : 0;   /* wie der Linux-Treiber option: CDC-Steuerleitungen an die Schnittstelle */
        case ART_CH340: return steuer(s, 0x40, 0xA4, (uint16_t)(~((dtr ? 0x20 : 0) | (rts ? 0x40 : 0)) & 0xFF), 0, 0, 0, 0) < 0 ? -1 : 0;
    }
    return -1;
}

int usb_seriell_oeffnen(int slot, uint32_t baud, int datenbits, int paritaet, int stopbits) {
    if (!usb_seriell_vorhanden(slot) || !baud) return -1;
    struct usb_ser* s = &ser[slot];
    int r = 0;
    if (datenbits != 7) datenbits = 8;
    if (s->art == ART_CDC) {
        uint8_t lc[7] = { (uint8_t)baud, (uint8_t)(baud >> 8), (uint8_t)(baud >> 16), (uint8_t)(baud >> 24),
                          (uint8_t)(stopbits == 2 ? 2 : 0), (uint8_t)paritaet, (uint8_t)datenbits };
        r = steuer(s, 0x21, 0x20, 0, s->comm_if, lc, 7, 0);
    } else if (s->art == ART_FTDI) {
        steuer(s, 0x40, 0x00, 0, s->ftdi_index, 0, 0, 0);                                     /* Zuruecksetzen */
        uint32_t t = ftdi_teiler(baud);
        uint16_t idx = (uint16_t)(t >> 16);
        if (s->ftdi_index) idx = (uint16_t)((idx << 8) | s->ftdi_index);
        r = steuer(s, 0x40, 0x03, (uint16_t)t, idx, 0, 0, 0);
        uint16_t daten = (uint16_t)(datenbits | (paritaet == 1 ? 0x100 : paritaet == 2 ? 0x200 : 0) | (stopbits == 2 ? 0x1000 : 0));
        if (r >= 0) r = steuer(s, 0x40, 0x04, daten, s->ftdi_index, 0, 0, 0);
        steuer(s, 0x40, 0x02, 0, s->ftdi_index, 0, 0, 0);                                     /* keine Flusssteuerung */
        steuer(s, 0x40, 0x09, 4, s->ftdi_index, 0, 0, 0);                                     /* Latenz 4 ms: Zeichen kommen zuegig */
    } else if (s->art == ART_CP210X) {
        steuer(s, 0x41, 0x00, 1, s->data_if, 0, 0, 0);                                       /* Schnittstelle einschalten */
        uint8_t b[4] = { (uint8_t)baud, (uint8_t)(baud >> 8), (uint8_t)(baud >> 16), (uint8_t)(baud >> 24) };
        r = steuer(s, 0x41, 0x1E, 0, s->data_if, b, 4, 0);
        uint16_t lc = (uint16_t)((datenbits << 8) | (paritaet << 4) | (stopbits == 2 ? 2 : 0));
        if (r >= 0) r = steuer(s, 0x41, 0x03, lc, s->data_if, 0, 0, 0);
    } else if (s->art == ART_CH340) {
        uint8_t v[2] = { 0, 0 };
        steuer(s, 0xC0, 0x5F, 0, 0, v, 2, 1); s->ch_version = v[0];                          /* Version */
        steuer(s, 0x40, 0xA1, 0, 0, 0, 0, 0);                                                /* Initialisieren */
        uint16_t w;
        if (ch340_teiler(baud, &w) != 0) return -1;
        r = steuer(s, 0x40, 0x9A, 0x1312, (uint16_t)(w | 0x80), 0, 0, 0);                   /* Teiler + Vorteiler (Bit 7: nicht puffern) */
        uint8_t lcr = (uint8_t)(0xC0 | (datenbits == 7 ? 0x02 : 0x03) | (paritaet ? 0x08 : 0) | (paritaet == 2 ? 0x10 : 0) | (stopbits == 2 ? 0x04 : 0));
        if (r >= 0 && s->ch_version >= 0x30) r = steuer(s, 0x40, 0x9A, 0x2518, lcr, 0, 0, 0);
    }
    if (r < 0) return -1;
    s->baud = baud; s->datenbits = datenbits; s->paritaet = paritaet; s->stopbits = stopbits;
    s->kopf = s->fuss = 0; s->offen = 1;
    /* armiert bleibt: ein beim Schliessen noch laufender Empfang gehoert weiter diesem Anschluss. Wuerde er hier vergessen,
     * liesse sich kein neuer scharf machen, und der Anschluss empfinge nach dem Wiederoeffnen nichts mehr */
    usb_seriell_dtr_rts(slot, 1, 1);
    return 0;
}
void usb_seriell_schliessen(int slot) {
    if (!usb_seriell_vorhanden(slot)) return;
    usb_seriell_dtr_rts(slot, 0, 0);
    ser[slot].offen = 0;
}

int usb_seriell_senden(int slot, const void* daten, int n) {
    if (!usb_seriell_vorhanden(slot) || !ser[slot].offen) return -1;
    struct usb_ser* s = &ser[slot];
    const struct usb_hc_ops* hc = usb_hc_ops_lesen();
    if (!hc || !hc->bulk_transfer) return -1;
    const uint8_t* d = (const uint8_t*)daten; int gesendet = 0;
    while (gesendet < n) {
        int k = n - gesendet; if (k > RX_PUF) k = RX_PUF;
        memcpy(s->tx, d + gesendet, (uint32_t)k);
        int r = hc->bulk_transfer(s->adresse, s->ep_out, s->tx, (uint32_t)k, 0);
        if (r < 0) return gesendet ? gesendet : -1;
        gesendet += k;
    }
    return gesendet;
}

/* Empfang abholen (nicht blockierend) und in den Ring legen. FTDI setzt vor jedes Paket zwei Statusbytes. */
static void abholen(struct usb_ser* s) {
    const struct usb_hc_ops* hc = usb_hc_ops_lesen();
    if (!hc) return;
    for (int runde = 0; runde < 8; runde++) {
        if (!s->armiert) { if (!hc->bulk_in_starten(s->adresse, s->ep_in, s->rx, RX_PUF)) return; s->armiert = 1; }
        int r = hc->bulk_in_ergebnis(s->adresse, s->ep_in);
        if (r == 0) return;                                  /* laeuft noch */
        s->armiert = 0;
        if (r < 0) return;                                   /* Fehler oder leeres Paket: beim naechsten Mal neu */
        uint32_t mps = s->mps_in ? s->mps_in : 64;
        for (uint32_t off = 0; off < (uint32_t)r; off += (s->art == ART_FTDI ? mps : (uint32_t)r)) {
            uint32_t a = off + (s->art == ART_FTDI ? 2u : 0u);
            uint32_t e = s->art == ART_FTDI ? (off + mps < (uint32_t)r ? off + mps : (uint32_t)r) : (uint32_t)r;
            for (uint32_t i = a; i < e; i++) {
                if (s->kopf - s->fuss >= RING) s->fuss++;    /* voll: aeltestes Zeichen faellt weg */
                s->ring[s->kopf++ % RING] = s->rx[i];
            }
        }
    }
}
int usb_seriell_lesen(int slot, void* ziel, int max) {
    if (slot < 0 || slot >= USB_SER_MAX) return -1;
    struct usb_ser* s = &ser[slot];
    if (!s->benutzt) return -1;
    if (!s->offen) return 0;
    abholen(s);
    int n = 0; uint8_t* z = (uint8_t*)ziel;
    while (n < max && s->fuss != s->kopf) z[n++] = s->ring[s->fuss++ % RING];
    return n;
}

/* Dez 2026: Baudrate eines offenen Anschlusses aendern; Zeichenformat bleibt, bereits empfangene Zeichen bleiben im Ring. 0 = ok */
int usb_seriell_baud_setzen(int slot, uint32_t baud) {
    if (!usb_seriell_vorhanden(slot) || !ser[slot].offen || !baud) return -1;
    struct usb_ser* s = &ser[slot];
    uint32_t k = s->kopf, f = s->fuss;
    int r = usb_seriell_oeffnen(slot, baud, s->datenbits, s->paritaet, s->stopbits);
    if (r == 0) { s->kopf = k; s->fuss = f; }
    return r;
}
/* Zustand: Bit0 steckt, Bit1 offen, Bit2 vom Modem-Treiber belegt. 0 = kein Geraet */
int usb_seriell_status(int slot) {
    if (!usb_seriell_vorhanden(slot)) return 0;
    return 1 | (ser[slot].offen ? 2 : 0) | (ser[slot].modem ? 4 : 0);
}
