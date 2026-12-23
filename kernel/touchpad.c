/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "touchpad.h"
#include "mouse.h"
#include "timer.h"

/* ─── PS/2-Grundbefehle (siehe touchpad.h fuer Quellen) ─── */
#define PSMOUSE_CMD_SETSCALE11 0xE6
#define PSMOUSE_CMD_SETRES     0xE8
#define PSMOUSE_CMD_GETINFO    0xE9
#define PSMOUSE_CMD_SETRATE    0xF3

#define SYN_QUE_IDENTIFY   0x00
#define SYN_PS_SET_MODE2   0x14

/* Absolut-Modus + hohe Rate + Gesten aus + "Four Byte Client" — exakt
 * die Kombination, mit der auch die untenstehenden Bit-Formeln zur
 * Paketauswertung im Original-Treiber zusammen benutzt werden. */
#define SYN_MODE_BYTE ((uint8_t)(0x80 | 0x40 | 0x04 | 0x02))

/* Nominale Koordinatengrenzen aus dem Synaptics Interfacing Guide —
 * gelten laut Guide "unabhaengig von der tatsaechlichen Sensorgroesse"
 * als grober Richtwert. Reicht fuer die Kanten-Scroll-Zone unten;
 * fuer echte Cursor-Bewegung werten wir ohnehin nur DELTAS zwischen
 * aufeinanderfolgenden Paketen aus, keine absoluten Bildschirm-
 * koordinaten — die genaue Kalibrierung ist deshalb unkritisch. */
#define TP_X_MIN_NOMINAL 1472
#define TP_X_MAX_NOMINAL 5472
#define TP_Y_MIN_NOMINAL 1408
#define TP_Y_MAX_NOMINAL 4448

/* Rechte 12% der Breite = Scroll-Zone, klassischer Wert vieler
 * aelterer Synaptics-Treiber (etwas grosszuegiger als die oft
 * genutzten 10%, damit die Zone auch bei ungenauer Kalibrierung
 * zuverlaessig getroffen wird). */
#define TP_SCROLL_ZONE_ANTEIL_ZEHNTEL 9   /* 9/10 = ab 90% der Breite */

/* Tippen-als-Klick: Beruehrung kuerzer als das hier UND Bewegung
 * unter TP_TAP_MAX_BEWEGUNG waehrenddessen = Klick. 100 ticks bei
 * 100 Hz PIT (siehe timer.h) = 100 ms, ein in Touchpad-Treibern
 * ueblicher Schwellwert (Windows/Linux nutzen typischerweise
 * 100-180 ms). */
#define TP_TAP_MAX_TICKS 10
#define TP_TAP_MAX_BEWEGUNG 40   /* in denselben rohen Sensor-Einheiten wie X/Y */

static int touchpad_erkannt = 0;

static uint8_t touchpad_bytes[6];
static int touchpad_cycle = 0;

static int touchpad_letzte_x = -1;
static int touchpad_letzte_y = -1;
static int touchpad_finger_war_unten = 0;
static uint64_t touchpad_beruehrung_start = 0;
static int touchpad_beruehrung_max_versatz = 0;   /* groesste Bewegung seit Beruehrungsbeginn, fuer die Tap-Erkennung */

/* Tippen-als-Klick braucht eine ueber MEHRERE Hauptschleifen-
 * Durchlaeufe hinweg sichtbare Druecken-dann-Loslassen-Flanke —
 * wm_handle_mouse() (wm.c) prueft "buttons JETZT gedrueckt UND
 * vorher nicht", das direkt danach wieder aufzuheben waere fuer den
 * Fenstermanager unsichtbar (er sieht nur den EINEN Zustand, der zum
 * Zeitpunkt seiner naechsten Abfrage gerade aktuell ist). Deshalb
 * hier ueber echte Ticks gestreckt, siehe touchpad_tick(). */
static int touchpad_klick_status = 0;         /* 0=nichts, 1=Druecken noch faellig, 2=Loslassen noch faellig */
static uint64_t touchpad_klick_loslassen_bei = 0;
#define TOUCHPAD_KLICK_HALTEDAUER_TICKS 3

/* Sliced Command: 0xE6, dann viermal (0xE8 + 2-Bit-Ausschnitt von
 * `command`, MSB zuerst) — siehe touchpad.h/psmouse_sliced_command. */
static void touchpad_sliced_command(uint8_t command) {
    mouse_write(PSMOUSE_CMD_SETSCALE11);
    mouse_read();   /* ACK */

    for (int verschiebung = 6; verschiebung >= 0; verschiebung -= 2) {
        uint8_t teil = (command >> verschiebung) & 3;
        mouse_write(PSMOUSE_CMD_SETRES);
        mouse_read();   /* ACK */
        mouse_write(teil);
        mouse_read();   /* ACK */
    }
}

/* Identify Touchpad — siehe touchpad.h fuer die Unsicherheit beim
 * ACK-Byte vor den drei Antwortbytes. */
static int touchpad_identifizieren(void) {
    touchpad_sliced_command(SYN_QUE_IDENTIFY);

    mouse_write(PSMOUSE_CMD_GETINFO);
    mouse_read();               /* ACK fuer den Befehl selbst (siehe Unsicherheit in touchpad.h) */
    uint8_t b0 = mouse_read();
    uint8_t b1 = mouse_read();
    uint8_t b2 = mouse_read();
    (void)b0; (void)b2;

    /* Die Mitte der drei Antwortbytes ist die Konstante 0x47 — das
     * einzige verlaessliche Erkennungsmerkmal, siehe touchpad.h. */
    return (b1 == 0x47);
}

int touchpad_erkennen_und_einrichten(void) {
    touchpad_erkannt = touchpad_identifizieren();
    if (!touchpad_erkannt) return 0;

    /* In den erweiterten Absolut-Modus schalten. */
    touchpad_sliced_command(SYN_MODE_BYTE);
    mouse_write(PSMOUSE_CMD_SETRATE);
    mouse_read();   /* ACK */
    mouse_write(SYN_PS_SET_MODE2);
    mouse_read();   /* ACK */

    touchpad_cycle = 0;
    touchpad_letzte_x = -1;
    touchpad_letzte_y = -1;
    touchpad_finger_war_unten = 0;

    return 1;
}

int touchpad_aktiv(void) {
    return touchpad_erkannt;
}

static void touchpad_paket_auswerten(void) {
    const uint8_t* buf = touchpad_bytes;

    /* Bit-Formeln direkt aus dem Linux-Treiber uebernommen (siehe
     * touchpad.h) — bewusst NICHT selbst hergeleitet, das waere bei
     * einem derart verschachtelten Bitlayout viel zu fehlertraechtig. */
    int x = (((buf[3] & 0x10) << 8) | ((buf[1] & 0x0f) << 8) | buf[4]);
    int y = (((buf[3] & 0x20) << 7) | ((buf[1] & 0xf0) << 4) | buf[5]);
    int z = buf[2];   /* Druck — 0 = kein Finger aufgelegt */
    int links  = (buf[0] & 0x01) ? 1 : 0;
    int rechts = (buf[0] & 0x02) ? 1 : 0;

    int finger_unten = (z > 0);

    if (!finger_unten) {
        /* Finger gerade abgehoben — war die Beruehrung kurz UND ohne
         * nennenswerte Bewegung? Dann als Klick werten (Tippen). */
        if (touchpad_finger_war_unten) {
            uint64_t dauer = timer_get_ticks() - touchpad_beruehrung_start;
            if (dauer <= TP_TAP_MAX_TICKS && touchpad_beruehrung_max_versatz <= TP_TAP_MAX_BEWEGUNG) {
                /* Nur ANMELDEN — das tatsaechliche Druecken/Loslassen
                 * passiert zeitlich gestreckt in touchpad_tick(),
                 * siehe Kommentar bei touchpad_klick_status oben. */
                touchpad_klick_status = 1;
            }
        }
        touchpad_finger_war_unten = 0;
        touchpad_letzte_x = -1;
        touchpad_letzte_y = -1;
        return;
    }

    if (!touchpad_finger_war_unten) {
        /* Neue Beruehrung beginnt — noch keine Vorposition zum
         * Delta-Bilden vorhanden, nur merken. */
        touchpad_finger_war_unten = 1;
        touchpad_beruehrung_start = timer_get_ticks();
        touchpad_beruehrung_max_versatz = 0;
        touchpad_letzte_x = x;
        touchpad_letzte_y = y;
        return;
    }

    int dx = x - touchpad_letzte_x;
    int dy = y - touchpad_letzte_y;
    touchpad_letzte_x = x;
    touchpad_letzte_y = y;

    int versatz = (dx < 0 ? -dx : dx) + (dy < 0 ? -dy : dy);
    if (versatz > touchpad_beruehrung_max_versatz) touchpad_beruehrung_max_versatz = versatz;

    /* Kanten-Scroll-Zone rechts: statt den Cursor zu bewegen, wird eine
     * vertikale Bewegung dort als Mausrad gewertet (siehe unten). */
    if (x >= TP_X_MIN_NOMINAL + (TP_X_MAX_NOMINAL - TP_X_MIN_NOMINAL) * TP_SCROLL_ZONE_ANTEIL_ZEHNTEL / 10) {
        /* Echtes Mausrad-Signal (mouse_wheel_inject): Finger nach unten
         * = Inhalt nach unten. Rohes dy ist "nach oben positiv", daher
         * das Minus. Eine Raste je 400 Einheiten Fingerweg. */
        static int rad_rest = 0;
        rad_rest -= dy;
        while (rad_rest >= 400)  { mouse_wheel_inject(1);  rad_rest -= 400; }
        while (rad_rest <= -400) { mouse_wheel_inject(-1); rad_rest += 400; }
        return;
    }

    /* PS/2-Konvention: Y nach oben = positiv. Bildschirm: Y nach
     * unten = positiv — dieselbe Umkehr wie in mouse_irq_handler()
     * fuer die normale Maus (siehe dort). */
    mouse_inject(dx, -dy, (uint8_t)(links | (rechts << 1)));
}

void touchpad_byte_verarbeiten(uint8_t data) {
    touchpad_bytes[touchpad_cycle] = data;

    /* Byte 0 traegt in Bit 3 immer eine 1 — dieselbe Synchronisations-
     * pruefung wie bei der normalen 3-Byte-Maus (mouse_irq_handler). */
    if (touchpad_cycle == 0 && !(data & 0x08)) {
        touchpad_cycle = 0;
        return;
    }

    touchpad_cycle++;
    if (touchpad_cycle < 6) return;

    touchpad_cycle = 0;
    touchpad_paket_auswerten();
}

void touchpad_tick(void) {
    /* Siehe Kommentar bei touchpad_klick_status: das eigentliche
     * Druecken/Loslassen laeuft hier zeitversetzt ueber echte Ticks,
     * NICHT direkt beim Erkennen des Tippens — sonst waere die
     * Druecken-Flanke fuer wm_handle_mouse() (wm.c), das nur einmal
     * pro Hauptschleifen-Durchlauf abfragt, unsichtbar. */
    if (touchpad_klick_status == 1) {
        mouse_inject(0, 0, MOUSE_LEFT);
        touchpad_klick_loslassen_bei = timer_get_ticks() + TOUCHPAD_KLICK_HALTEDAUER_TICKS;
        touchpad_klick_status = 2;
    } else if (touchpad_klick_status == 2 && timer_get_ticks() >= touchpad_klick_loslassen_bei) {
        mouse_inject(0, 0, 0);
        touchpad_klick_status = 0;
    }
}
