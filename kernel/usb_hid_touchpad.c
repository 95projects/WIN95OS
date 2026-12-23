/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "usb_hid_touchpad.h"
#include "usb.h"
#include "hid_report_parser.h"
#include "serial.h"
#include "string.h"

/* Nov 2026: bis 4096 Byte (vorher 512 -- echte Touchscreen-/Type-Cover-Deskriptoren sind 600 bis 2300 Byte lang;
 * der Rest wurde abgeschnitten, die Felder dahinter fehlten). Seitenausgerichtet: der Puffer geht direkt in einen
 * einzelnen DMA-Datenblock (xhci.c), der keine 64-KB-Grenze ueberschreiten darf. */
#define HID_REPORT_DESC_MAXLEN 4096

struct touchpad_geraet {
    int erkannt;            /* Touch-Felder gefunden */
    int berichtsmodus;      /* Geraet laeuft im Berichtsmodus (siehe usb_hid_touchpad.h) */
    int desk_laenge;
    int modus_gesetzt;      /* Eingabemodus: 1 gesetzt, -1 abgelehnt, 0 nicht vorhanden */
    struct hid_touch_felder felder;
    struct hid_touch_zustand zustand;
};

static struct touchpad_geraet g_tp[USB_MAX_GERAETE];

static int hid_report_deskriptor_holen(struct usb_geraet* g, uint8_t* puffer, uint16_t max_len) {
    uint8_t setup[8];
    /* bmRequestType 0x81 = Geraet-zu-Host, Standard, Empfaenger
     * Interface -- GET_DESCRIPTOR(Report=0x22) ist ein STANDARD-
     * Request (nicht klassenspezifisch wie SET_PROTOCOL), siehe
     * HID-Spezifikation 7.1.1. */
    usb_setup_paket_bauen(setup, 0x81, USB_REQ_GET_DESCRIPTOR,
                          (uint16_t)(0x22 << 8), g->interface_nummer, max_len);
    return usb_control_transfer(g->adresse, g->max_paketgroesse0, setup,
                                puffer, max_len, 1, g->lowspeed);
}

/* SET_REPORT(Feature): puffer[0] = Report-ID (bei ID 0 wird das Byte nicht mitgeschickt) */
static int feature_setzen(struct usb_geraet* g, uint8_t* puffer, int n) {
    if (n < 2) return -1;
    uint8_t id = puffer[0];
    uint8_t setup[8];
    usb_setup_paket_bauen(setup, 0x21, 0x09, (uint16_t)(0x0300 | id), g->interface_nummer, (uint16_t)(id ? n : n - 1));
    return usb_control_transfer(g->adresse, g->max_paketgroesse0, setup, id ? puffer : puffer + 1, (uint16_t)(id ? n : n - 1), 0, g->lowspeed);
}

void usb_hid_touchpad_pruefen(int device_index, struct usb_geraet* g) {
    if (device_index < 0 || device_index >= USB_MAX_GERAETE || !g) return;

    struct touchpad_geraet* tp = &g_tp[device_index];
    memset(tp, 0, sizeof(*tp));
    tp->zustand.letzter_x = -1;
    tp->zustand.letzter_y = -1;

    static uint8_t deskriptor_puffer[HID_REPORT_DESC_MAXLEN] __attribute__((aligned(4096)));
    memset(deskriptor_puffer, 0, sizeof deskriptor_puffer);
    int n = hid_report_deskriptor_holen(g, deskriptor_puffer, sizeof(deskriptor_puffer));
    if (n <= 0) return;
    if (n > HID_REPORT_DESC_MAXLEN) n = HID_REPORT_DESC_MAXLEN;
    tp->desk_laenge = n;

    hid_deskriptor_parsen(deskriptor_puffer, (uint32_t)n, &tp->felder);
    const struct hid_touch_felder* f = &tp->felder;

    /* Boot-Maus (Protokoll 2) bleibt im Boot-Protokoll. Boot-Tastatur (1) nur dann im Berichtsmodus, wenn in
     * derselben Schnittstelle auch ein Zeigegeraet steckt (sonst wuerde im Boot-Protokoll nur die Tastatur melden). */
    int zeiger = hid_hat_touch(f) || hid_hat_maus(f);
    if (g->interface_protokoll == 0x02) return;
    if (g->interface_protokoll == 0x01 && !zeiger) return;
    if (g->interface_protokoll == 0x00 && !zeiger && !hid_hat_tastatur(f)) {
        serial_debug_print("[usb_hid] Report-Deskriptor ohne Touch/Maus/Tastatur -- Geraet bleibt ungenutzt.\n");
        return;
    }

    tp->berichtsmodus = 1;
    tp->erkannt = hid_hat_touch(f);

    /* SET_PROTOCOL(Report): nur Boot-Schnittstellen (Subklasse 1) stehen nach der Einrichtung (usb.c) im
     * Boot-Protokoll; andere kennen die Anfrage nicht unbedingt (STALL, siehe usb.c). */
    if (g->interface_subklasse == 0x01) {
        uint8_t setup[8];
        usb_setup_paket_bauen(setup, 0x21, USB_HID_REQ_SET_PROTOCOL, 1, g->interface_nummer, 0);
        (void)usb_control_transfer(g->adresse, g->max_paketgroesse0, setup, 0, 0, 0, g->lowspeed);
    }

    /* Eingabemodus wie Windows/Linux: Touchpad 3, Touchscreen 2. Ohne ihn melden Precision-Touchpads nur als Maus. */
    if (tp->erkannt) {
        static uint8_t fb[64] __attribute__((aligned(64)));
        int m = hid_eingabemodus_bericht(f, f->touchscreen ? 2 : 3, fb, sizeof fb);
        if (m) tp->modus_gesetzt = feature_setzen(g, fb, m) >= 0 ? 1 : -1;
        int s = hid_schalter_bericht(f, fb, sizeof fb);
        if (s) (void)feature_setzen(g, fb, s);
    }

    serial_debug_print("[usb_hid] Berichtsmodus:");
    if (hid_hat_stift(f)) serial_debug_print(" Stift");
    if (tp->erkannt && f->tip.gefunden) serial_debug_print(f->touchscreen ? " Touchscreen" : " Touchpad");
    if (hid_hat_maus(f)) serial_debug_print(" Maus");
    if (hid_hat_tastatur(f)) serial_debug_print(" Tastatur");
    if (tp->modus_gesetzt == 1) serial_debug_print(", Eingabemodus gesetzt");
    else if (tp->modus_gesetzt == -1) serial_debug_print(", Eingabemodus abgelehnt");
    serial_debug_print("\n");
}

void usb_hid_touchpad_vergessen(int device_index) {
    if (device_index < 0 || device_index >= USB_MAX_GERAETE) return;
    memset(&g_tp[device_index], 0, sizeof(g_tp[device_index]));
}

/* 1 = das erkannte Geraet ist ein Touchscreen (absolute Position), nicht ein Touchpad */
int usb_hid_touchscreen_erkannt(int device_index) {
    if (device_index < 0 || device_index >= USB_MAX_GERAETE) return 0;
    return g_tp[device_index].erkannt && g_tp[device_index].felder.touchscreen;
}

int usb_hid_touchpad_erkannt(int device_index) {
    if (device_index < 0 || device_index >= USB_MAX_GERAETE) return 0;
    return g_tp[device_index].erkannt;
}

const struct hid_touch_felder* usb_hid_berichtsmodus(int device_index) {
    if (device_index < 0 || device_index >= USB_MAX_GERAETE || !g_tp[device_index].berichtsmodus) return 0;
    return &g_tp[device_index].felder;
}

void usb_hid_touchpad_bericht_verarbeiten(int device_index, const uint8_t* bericht, int laenge) {
    if (device_index < 0 || device_index >= USB_MAX_GERAETE) return;
    struct touchpad_geraet* tp = &g_tp[device_index];
    if (!tp->erkannt) return;
    hid_touch_bericht_verarbeiten(&tp->felder, &tp->zustand, bericht, laenge);
}

void usb_hid_touchpad_tick(void) {
    for (int i = 0; i < USB_MAX_GERAETE; i++) {
        if (g_tp[i].erkannt) hid_touch_tick(&g_tp[i].zustand);
    }
}

static int dz(char* b, int p, int max, uint32_t v) {
    char r[12]; int n = 0; if (!v) r[n++] = '0'; while (v) { r[n++] = (char)('0' + v % 10); v /= 10; }
    while (n && p < max - 1) b[p++] = r[--n];
    return p;
}
static int dt(char* b, int p, int max, const char* s) { while (*s && p < max - 1) b[p++] = *s++; return p; }

int usb_hid_diagnose(int device_index, char* b, int max) {
    if (device_index < 0 || device_index >= USB_MAX_GERAETE || max < 8) return 0;
    struct touchpad_geraet* tp = &g_tp[device_index];
    if (!tp->desk_laenge) return 0;
    const struct hid_touch_felder* f = &tp->felder;
    int p = dt(b, 0, max, "Report-Deskriptor ");
    p = dz(b, p, max, (uint32_t)tp->desk_laenge); p = dt(b, p, max, " Byte, ");
    p = dt(b, p, max, tp->berichtsmodus ? "Berichtsmodus:" : "Boot-Protokoll");
    if (tp->berichtsmodus) {
        if (hid_hat_stift(f)) p = dt(b, p, max, " Stift");
        if (tp->erkannt && (f->tip.gefunden)) p = dt(b, p, max, f->touchscreen ? " Touchscreen" : " Touchpad");
        if (hid_hat_maus(f)) p = dt(b, p, max, " Maus");
        if (hid_hat_tastatur(f)) p = dt(b, p, max, " Tastatur");
        if (tp->modus_gesetzt == 1) p = dt(b, p, max, ", Eingabemodus gesetzt");
        else if (tp->modus_gesetzt == -1) p = dt(b, p, max, ", Eingabemodus abgelehnt");
        else if (tp->erkannt) p = dt(b, p, max, ", kein Eingabemodus");
    }
    b[p] = 0;
    return 1;
}
