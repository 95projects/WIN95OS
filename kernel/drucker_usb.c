/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "drucker_usb.h"
#include "usb.h"
#include "serial.h"

/* Siehe drucker_usb.h fuer den Gesamtplan. Nur EIN Drucker
 * gleichzeitig (siehe dort). */

#define DRUCKER_USB_TEXT_MAX   4096   /* passt zu Notepads/WordPads eigener Obergrenze */
#define DRUCKER_USB_PUFFER_MAX (DRUCKER_USB_TEXT_MAX * 2 + 16)   /* CRLF verdoppelt im schlechtesten Fall */
#define DRUCKER_USB_CHUNK      4096   /* pro Bulk-Transfer gesendete Byte, sichere, kleine Groesse */

static struct usb_geraet* usb_drucker_geraet = 0;

void usb_drucker_geraet_gefunden(struct usb_geraet* g) {
    usb_drucker_geraet = g;
    serial_debug_print("[drucker_usb] USB-Drucker erkannt (Klasse 0x07).\n");
}

void usb_drucker_geraet_entfernt(struct usb_geraet* g) {
    if (usb_drucker_geraet == g) usb_drucker_geraet = 0;
}

int usb_drucker_verfuegbar(void) {
    return usb_drucker_geraet != 0 && usb_drucker_geraet->bulk_eps_eingerichtet;
}

int usb_drucker_senden(const char* text, int text_len, char* fehler_out, int fehler_max) {
    if (fehler_out && fehler_max > 0) fehler_out[0] = 0;

    if (!usb_drucker_verfuegbar()) {
        if (fehler_out) {
            int i = 0;
            const char* msg = "Kein USB-Drucker angeschlossen.";
            while (msg[i] && i < fehler_max - 1) { fehler_out[i] = msg[i]; i++; }
            fehler_out[i] = 0;
        }
        return -1;
    }

    static uint8_t puffer[DRUCKER_USB_PUFFER_MAX];
    int pos = 0;

    /* PCL-Reset (ESC E) — bringt den Drucker in einen bekannten
     * Ausgangszustand, bevor der eigentliche Text kommt. Wird von
     * PostScript-Druckern im "PJL-Auto-Switch"-Modus i.d.R. ignoriert
     * oder toleriert; ein reiner PostScript-only-Drucker ohne
     * Auto-Switch wuerde diesen Auftrag NICHT korrekt drucken —
     * dokumentierte Grenze (siehe drucker_usb.h: PCL/PS-Drucker sind
     * ohnehin schon eine Untermenge aller Drucker). */
    puffer[pos++] = 0x1B; puffer[pos++] = 'E';

    for (int i = 0; i < text_len && pos < DRUCKER_USB_PUFFER_MAX - 2; i++) {
        if (text[i] == '\n') {
            puffer[pos++] = '\r';
            puffer[pos++] = '\n';
        } else {
            puffer[pos++] = (uint8_t)text[i];
        }
    }

    /* Seitenvorschub (Form Feed) — ohne den bliebe die letzte Seite
     * im Drucker-Puffer stecken, bis der naechste Auftrag sie
     * herausschiebt (bekanntes PCL-Verhalten). */
    if (pos < DRUCKER_USB_PUFFER_MAX) puffer[pos++] = 0x0C;

    return usb_drucker_roh_senden(puffer, pos, fehler_out, fehler_max);
}

/* Nov 2026: beliebige fertige Druckdaten (z. B. PCL-Rasterseiten aus dem Browser) ueber Bulk-OUT senden */
int usb_drucker_roh_senden(const uint8_t* puffer, int pos, char* fehler_out, int fehler_max) {
    if (fehler_out && fehler_max > 0) fehler_out[0] = 0;
    if (!usb_drucker_verfuegbar()) {
        if (fehler_out) { int i = 0; const char* msg = "Kein USB-Drucker angeschlossen."; while (msg[i] && i < fehler_max - 1) { fehler_out[i] = msg[i]; i++; } fehler_out[i] = 0; }
        return -1;
    }
    int gesendet = 0;
    while (gesendet < pos) {
        int rest = pos - gesendet;
        int stueck = (rest > DRUCKER_USB_CHUNK) ? DRUCKER_USB_CHUNK : rest;
        int n = usb_bulk_transfer(usb_drucker_geraet, usb_drucker_geraet->bulk_out_ep_adresse,
                                  (void*)(puffer + gesendet), (uint32_t)stueck, 0);
        if (n < 0 || n != stueck) {
            if (fehler_out) {
                int i = 0;
                const char* msg = "Uebertragung zum USB-Drucker fehlgeschlagen.";
                while (msg[i] && i < fehler_max - 1) { fehler_out[i] = msg[i]; i++; }
                fehler_out[i] = 0;
            }
            return -1;
        }
        gesendet += stueck;
    }

    return 0;
}
