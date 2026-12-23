/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "usb_mux.h"
#include "serial.h"

#define MUX_MAX 8

static const struct usb_hc_ops* sub[MUX_MAX];
static int sub_basis[MUX_MAX];
static int sub_ports[MUX_MAX];
static int sub_anzahl = 0;
static int gesamt_ports = 0;

static int8_t adr_besitzer[128];   /* -1 = unbekannt, sonst Index in sub[] */
static int    enum_sub = 0;
static int    adr_init = 0;

static void adr_init_pruefen(void) {
    if (adr_init) return;
    for (int i = 0; i < 128; i++) adr_besitzer[i] = -1;
    adr_init = 1;
}

void usb_mux_hinzufuegen(const struct usb_hc_ops* ops) {
    if (!ops || sub_anzahl >= MUX_MAX) return;
    adr_init_pruefen();
    sub[sub_anzahl] = ops;
    sub_basis[sub_anzahl] = gesamt_ports;
    sub_ports[sub_anzahl] = ops->port_anzahl ? ops->port_anzahl() : 0;
    gesamt_ports += sub_ports[sub_anzahl];
    sub_anzahl++;
}

int usb_mux_anzahl(void) { return sub_anzahl; }

static int port_besitzer(int port, int* lokal) {
    for (int i = 0; i < sub_anzahl; i++) {
        if (port >= sub_basis[i] && port < sub_basis[i] + sub_ports[i]) {
            if (lokal) *lokal = port - sub_basis[i];
            return i;
        }
    }
    return -1;
}

static int adr_sub(uint8_t adresse) {
    adr_init_pruefen();
    if (adresse == 0) return enum_sub;
    if (adresse >= 128) return -1;
    return adr_besitzer[adresse];
}

static int mux_port_anzahl(void) { return gesamt_ports; }

static int mux_port_verbunden(int port) {
    int l; int s = port_besitzer(port, &l);
    if (s < 0 || !sub[s]->port_verbunden) return 0;
    return sub[s]->port_verbunden(l);
}
static int mux_port_lowspeed(int port) {
    int l; int s = port_besitzer(port, &l);
    if (s < 0 || !sub[s]->port_lowspeed) return 0;
    return sub[s]->port_lowspeed(l);
}
static int mux_port_highspeed(int port) {
    int l; int s = port_besitzer(port, &l);
    if (s < 0 || !sub[s]->port_highspeed) return 0;
    return sub[s]->port_highspeed(l);
}
static void mux_port_reset(int port) {
    int l; int s = port_besitzer(port, &l);
    if (s < 0 || !sub[s]->port_reset) return;
    enum_sub = s;
    sub[s]->port_reset(l);
}

static int mux_control_transfer(uint8_t adresse, uint8_t max_paket, const void* setup,
                                void* daten, uint16_t laenge, int richtung_in, int lowspeed) {
    int s = adr_sub(adresse);
    if (s < 0 || !sub[s]->control_transfer) return -1;
    int r = sub[s]->control_transfer(adresse, max_paket, setup, daten, laenge, richtung_in, lowspeed);
    if (adresse == 0 && r >= 0) {
        const uint8_t* st = (const uint8_t*)setup;
        if (st[0] == 0x00 && st[1] == 0x05 && st[2] < 128 && st[2] != 0) adr_besitzer[st[2]] = (int8_t)s;   /* SET_ADDRESS */
    }
    return r;
}

static int mux_interrupt_einrichten(uint8_t adresse, uint8_t ep, uint16_t mps, uint8_t intervall) {
    int s = adr_sub(adresse);
    if (s < 0 || !sub[s]->interrupt_endpunkt_einrichten) return 0;
    return sub[s]->interrupt_endpunkt_einrichten(adresse, ep, mps, intervall);
}
static int mux_interrupt_abholen(uint8_t adresse, uint8_t ep, void* puffer, uint16_t max) {
    int s = adr_sub(adresse);
    if (s < 0 || !sub[s]->interrupt_bericht_abholen) return -1;
    return sub[s]->interrupt_bericht_abholen(adresse, ep, puffer, max);
}
static int mux_hub_kind(int hub_slot, int hub_port, int low, int high, uint32_t route, int tiefe,
                        int root_port, int tt_noetig, int tt_hub_slot, int tt_port, uint8_t neue_adresse) {
    int l; int s = port_besitzer(root_port, &l);
    if (s < 0 || !sub[s]->hub_kind_adressieren) return -1;
    int r = sub[s]->hub_kind_adressieren(hub_slot, hub_port, low, high, route, tiefe,
                                         l, tt_noetig, tt_hub_slot, tt_port, neue_adresse);
    if (r == 0 && neue_adresse < 128) { adr_init_pruefen(); adr_besitzer[neue_adresse] = (int8_t)s; }
    return r;
}
static int mux_slot_lesen(uint8_t adresse) {
    int s = adr_sub(adresse);
    if (s < 0 || !sub[s]->hc_slot_lesen) return 0;
    return sub[s]->hc_slot_lesen(adresse);
}
static int mux_bulk_einrichten(uint8_t adresse, uint8_t ep, uint16_t mps, int richtung_in) {
    int s = adr_sub(adresse);
    if (s < 0 || !sub[s]->bulk_endpunkt_einrichten) return 0;
    return sub[s]->bulk_endpunkt_einrichten(adresse, ep, mps, richtung_in);
}
static int mux_bulk_transfer(uint8_t adresse, uint8_t ep, void* daten, uint32_t laenge, int richtung_in) {
    int s = adr_sub(adresse);
    if (s < 0 || !sub[s]->bulk_transfer) return -1;
    return sub[s]->bulk_transfer(adresse, ep, daten, laenge, richtung_in);
}
static void mux_geraet_entfernen(uint8_t adresse) {
    int s = adr_sub(adresse);
    if (s >= 0 && sub[s]->geraet_entfernen) sub[s]->geraet_entfernen(adresse);
    if (adresse != 0 && adresse < 128) adr_besitzer[adresse] = -1;
}

static int mux_bulk_in_starten(uint8_t adresse, uint8_t ep, void* daten, uint32_t laenge) {
    int s = adr_sub(adresse);
    if (s < 0 || !sub[s]->bulk_in_starten) return 0;
    return sub[s]->bulk_in_starten(adresse, ep, daten, laenge);
}
static int mux_bulk_in_ergebnis(uint8_t adresse, uint8_t ep) {
    int s = adr_sub(adresse);
    if (s < 0 || !sub[s]->bulk_in_ergebnis) return -1;
    return sub[s]->bulk_in_ergebnis(adresse, ep);
}

static int mux_iso_einrichten(uint8_t adresse, uint8_t ep, uint16_t mps, uint8_t bi) {
    int s = adr_sub(adresse);
    if (s < 0 || !sub[s]->iso_out_einrichten) return 0;
    return sub[s]->iso_out_einrichten(adresse, ep, mps, bi);
}
static int mux_iso_queue(uint8_t adresse, uint8_t ep, const void* d, const uint16_t* l, int n) {
    int s = adr_sub(adresse);
    if (s < 0 || !sub[s]->iso_out_queue) return 0;
    return sub[s]->iso_out_queue(adresse, ep, d, l, n);
}
static int mux_iso_frei(uint8_t adresse, uint8_t ep) {
    int s = adr_sub(adresse);
    if (s < 0 || !sub[s]->iso_out_frei) return 0;
    return sub[s]->iso_out_frei(adresse, ep);
}

/* Isochrone Eingabe (Kamera, Mikrofon, Sprachkanal von Bluetooth): fehlte hier bisher, deshalb ging sie auf
 * Rechnern mit mehreren USB-Controllern nicht */
static int mux_iso_in_einrichten(uint8_t adresse, uint8_t ep, uint16_t mps, uint8_t burst, uint32_t esit, uint8_t bi) {
    int s = adr_sub(adresse);
    if (s < 0 || !sub[s]->iso_in_einrichten) return 0;
    return sub[s]->iso_in_einrichten(adresse, ep, mps, burst, esit, bi);
}
static int mux_iso_in_starten(uint8_t adresse, uint8_t ep) {
    int s = adr_sub(adresse);
    if (s < 0 || !sub[s]->iso_in_starten) return 0;
    return sub[s]->iso_in_starten(adresse, ep);
}
static int mux_iso_in_lesen(uint8_t adresse, uint8_t ep, void* ziel, uint32_t max) {
    int s = adr_sub(adresse);
    if (s < 0 || !sub[s]->iso_in_lesen) return -1;
    return sub[s]->iso_in_lesen(adresse, ep, ziel, max);
}
static int mux_iso_in_stoppen(uint8_t adresse, uint8_t ep) {
    int s = adr_sub(adresse);
    if (s < 0 || !sub[s]->iso_in_stoppen) return 0;
    return sub[s]->iso_in_stoppen(adresse, ep);
}

const struct usb_hc_ops usb_mux_ops = {
    .control_transfer = mux_control_transfer,
    .port_anzahl = mux_port_anzahl,
    .port_verbunden = mux_port_verbunden,
    .port_lowspeed = mux_port_lowspeed,
    .port_highspeed = mux_port_highspeed,
    .port_reset = mux_port_reset,
    .interrupt_endpunkt_einrichten = mux_interrupt_einrichten,
    .interrupt_bericht_abholen = mux_interrupt_abholen,
    .hub_kind_adressieren = mux_hub_kind,
    .hc_slot_lesen = mux_slot_lesen,
    .bulk_endpunkt_einrichten = mux_bulk_einrichten,
    .bulk_transfer = mux_bulk_transfer,
    .geraet_entfernen = mux_geraet_entfernen,
    .bulk_in_starten = mux_bulk_in_starten,
    .bulk_in_ergebnis = mux_bulk_in_ergebnis,
    .iso_out_einrichten = mux_iso_einrichten,
    .iso_out_queue = mux_iso_queue,
    .iso_out_frei = mux_iso_frei,
    .iso_in_einrichten = mux_iso_in_einrichten,
    .iso_in_starten = mux_iso_in_starten,
    .iso_in_lesen = mux_iso_in_lesen,
    .iso_in_stoppen = mux_iso_in_stoppen,
};
