/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "sermouse.h"
#include "serial.h"
#include "mouse.h"
#include "io.h"

/*
 * Serieller Maustreiber
 *
 * Siehe sermouse.h fuer die Protokollbeschreibung.
 */

static uint16_t sm_port      = 0;   /* 0 = keine Maus gefunden */
static int      sm_has_middle = 0;  /* Logitech: dritte Taste */

/* Paket-Zusammenbau */
static uint8_t sm_packet[4];
static int     sm_index = 0;

/* Bei Logitech kommt die mittlere Taste als eigenes viertes Byte
 * nachgereicht — wir merken uns ihren Zustand. */
static uint8_t sm_middle_state = 0;

int sermouse_present(void)    { return sm_port != 0; }
uint16_t sermouse_port(void)  { return sm_port; }
int sermouse_has_middle(void) { return sm_has_middle; }

static void short_delay(void) {
    for (volatile int i = 0; i < 200000; i++);
}

/*
 * Ein vollstaendiges Paket auswerten und an mouse.c weitergeben.
 */
static void sm_process_packet(void) {
    uint8_t b0 = sm_packet[0];
    uint8_t b1 = sm_packet[1];
    uint8_t b2 = sm_packet[2];

    /* Tasten: Bit 5 = links, Bit 4 = rechts */
    uint8_t buttons = 0;
    if (b0 & 0x20) buttons |= MOUSE_LEFT;
    if (b0 & 0x10) buttons |= MOUSE_RIGHT;
    if (sm_middle_state) buttons |= MOUSE_MIDDLE;

    /* Bewegung: je 2 hohe Bits aus Byte 0, 6 niedrige aus Byte 1/2 */
    int32_t dx = (int32_t)(int8_t)(((b0 & 0x03) << 6) | (b1 & 0x3F));
    int32_t dy = (int32_t)(int8_t)(((b0 & 0x0C) << 4) | (b2 & 0x3F));

    /* Bei der seriellen Maus zeigt Y bereits nach unten —
     * anders als bei PS/2, hier ist keine Umkehrung noetig. */

    mouse_inject(dx, dy, buttons);
}

/*
 * Ein einzelnes empfangenes Byte einsortieren.
 */
static void sm_feed(uint8_t byte) {
    /* Bit 6 gesetzt = Anfang eines neuen Pakets. Damit finden wir
     * auch nach einem verlorenen Byte wieder in den Takt. */
    if (byte & 0x40) {
        sm_packet[0] = byte;
        sm_index = 1;
        return;
    }

    if (sm_index == 0) {
        /* Wir sind mitten im Strom eingestiegen — warten auf
         * das naechste Startbyte. */
        return;
    }

    if (sm_index < 3) {
        sm_packet[sm_index++] = byte;
        if (sm_index == 3) {
            sm_process_packet();
            /* Nicht zuruecksetzen: Logitech kann noch ein
             * viertes Byte fuer die mittlere Taste schicken. */
        }
        return;
    }

    /* Viertes Byte: mittlere Taste (nur Logitech).
     * Bit 5 gesetzt = gedrueckt. */
    if (sm_has_middle) {
        sm_middle_state = (byte & 0x20) ? 1 : 0;
        sm_process_packet();     /* Zustand sofort melden */
    }
    sm_index = 0;
}

void sermouse_irq_handler(void) {
    if (!sm_port) return;
    int b;
    while ((b = serial_getc_nonblock(sm_port)) >= 0) {
        sm_feed((uint8_t)b);
    }
}

void sermouse_poll(void) {
    sermouse_irq_handler();      /* dieselbe Arbeit, ohne IRQ */
}

int sermouse_init(uint16_t port) {
    sm_port = 0;
    sm_has_middle = 0;
    sm_index = 0;
    sm_middle_state = 0;

    /* Serielle Maeuse sprechen 1200 Baud, 7 Datenbits, 1 Stoppbit,
     * keine Paritaet. Antwortet an diesem Port kein UART, sind wir
     * gleich fertig. */
    if (!serial_init(port, 1200, 7, 1, 0)) {
        return 0;
    }

    /* ── Maus zuruecksetzen ──
     * Die Maus haengt am Strom von DTR und RTS. Nimmt man RTS
     * kurz weg und legt es wieder an, macht sie einen Kaltstart
     * und meldet sich mit ihrer Kennung. */
    serial_set_dtr(port, 1);
    serial_set_rts(port, 0);
    short_delay();                 /* mindestens 100 ms */
    short_delay();
    serial_set_rts(port, 1);

    /* Auf die Kennung warten: 'M' (0x4D) fuer Microsoft-Protokoll,
     * danach optional '3' (0x33) fuer Logitech mit dritter Taste. */
    int found_m = 0;
    for (int attempt = 0; attempt < 40 && !found_m; attempt++) {
        short_delay();
        int b;
        while ((b = serial_getc_nonblock(port)) >= 0) {
            if (b == 'M') {
                found_m = 1;
                /* Direkt danach koennte die Logitech-Kennung kommen */
                for (int j = 0; j < 4; j++) {
                    short_delay();
                    int b2 = serial_getc_nonblock(port);
                    if (b2 == '3') { sm_has_middle = 1; break; }
                    if (b2 < 0)    continue;
                    break;
                }
                break;
            }
        }
    }

    if (!found_m) {
        return 0;                  /* keine Maus an diesem Port */
    }

    /* Restliche Bytes verwerfen, damit wir sauber im Takt starten */
    while (serial_getc_nonblock(port) >= 0);

    sm_port = port;

    /* Empfangs-Interrupt einschalten (IRQ4 bei COM1/COM3,
     * IRQ3 bei COM2/COM4) */
    serial_enable_rx_irq(port, 1);

    return 1;
}
