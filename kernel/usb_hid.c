/* SPDX-License-Identifier: MPL-2.0
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "usb_hid.h"
#include "usb.h"
#include "mouse.h"
#include "keyboard.h"
#include "usb_hid_touchpad.h"
#include "webgeraete.h"
#include "hid_report_parser.h"

/*
 * USB-HID (Phase 8a, letzter Baustein) — Boot-Protocol Tastatur/Maus.
 *
 * Liest die Interrupt-Berichte, die usb.c/xhci.c bereitstellen, und
 * speist sie in dieselben Einstiegspunkte ein, die PS/2 schon lange
 * benutzt (mouse_inject(), keyboard_inject_char()) — der Rest des
 * Systems (Window Manager, Cursor, Tastaturpuffer) merkt keinen
 * Unterschied. PS/2 bleibt vollstaendig unberuehrt, USB kommt nur
 * als zusaetzliche Quelle dazu (Ruecksprache mit dem Nutzer).
 *
 * Boot-Protocol statt echter HID-Report-Deskriptoren — siehe
 * usb.h/usb.c (SET_PROTOCOL wird schon bei der Enumeration
 * geschickt). Berichtsformat ist dadurch FEST genormt, kein Parser
 * noetig:
 *
 *   Maus (3-4 Byte):   [0]=Tasten [1]=dX [2]=dY [3]=Rad (optional)
 *   Tastatur (8 Byte): [0]=Modifier [1]=reserviert [2..7]=bis zu 6
 *                       gleichzeitig gedrueckte Usage-IDs
 */

/* ─── HID-Usage-ID -> Set-1-Code (0x100 = erweitert) ───
 * Die Tastenschicht (keyboard.c) arbeitet mit Set-1-Codes; PS/2, USB und Bluetooth teilen sich so
 * dieselbe Belegung, Layouts und Sondertasten. 0 = nicht belegt. */
static const uint16_t hid_zu_set1[0x66] = {
    0,0,0,0,                                                                       /* 00-03 */
    0x1E,0x30,0x2E,0x20,0x12,0x21,0x22,0x23,0x17,0x24,0x25,0x26,0x32,              /* 04-10 a-m */
    0x31,0x18,0x19,0x10,0x13,0x1F,0x14,0x16,0x2F,0x11,0x2D,0x15,0x2C,              /* 11-1D n-z */
    0x02,0x03,0x04,0x05,0x06,0x07,0x08,0x09,0x0A,0x0B,                             /* 1E-27 1-0 */
    0x1C,0x01,0x0E,0x0F,0x39,0x0C,0x0D,0x1A,0x1B,0x2B,0x2B,0x27,0x28,0x29,0x33,0x34,0x35, /* 28-38 */
    0x3A,0x3B,0x3C,0x3D,0x3E,0x3F,0x40,0x41,0x42,0x43,0x44,0x57,0x58,              /* 39-45 Caps, F1-F12 */
    0x137,0x46,0x146,0x152,0x147,0x149,0x153,0x14F,0x151,0x14D,0x14B,0x150,0x148,      /* 46-52 (48 Pause = erweitert 0x46) */
    0x45,0x135,0x37,0x4A,0x4E,0x11C,                                               /* 53-58 Ziffernblock */
    0x4F,0x50,0x51,0x4B,0x4C,0x4D,0x47,0x48,0x49,0x52,0x53,                        /* 59-63 KP1-KP0, KP. */
    0x56,0x15D                                                                     /* 64 <>-Taste, 65 Menue */
};

/* Letzter Tastatur-Bericht je Geraet — zum Erkennen NEU gedrueckter
 * Tasten (Boot-Reports wiederholen alle gerade gehaltenen Tasten bei
 * jeder Abfrage, nicht nur bei Aenderung; ohne Vergleich wuerde jede
 * gehaltene Taste bei jedem Poll erneut ausgeloest). */
static uint8_t letzte_tasten[USB_MAX_GERAETE + 4][6];   /* die letzten 4 Zeilen: Bluetooth-Tastaturen */

static int hid_taste_war_schon_gedrueckt(int geraet_idx, uint8_t usage) {
    for (int i = 0; i < 6; i++) {
        if (letzte_tasten[geraet_idx][i] == usage) return 1;
    }
    return 0;
}

static void usb_hid_maus_verarbeiten(const uint8_t* bericht, int n) {
    uint8_t knoepfe_roh = bericht[0];
    int8_t dx = (int8_t)bericht[1];
    int8_t dy = (int8_t)bericht[2];

    uint8_t knoepfe = 0;
    if (knoepfe_roh & 0x01) knoepfe |= MOUSE_LEFT;
    if (knoepfe_roh & 0x02) knoepfe |= MOUSE_RIGHT;
    if (knoepfe_roh & 0x04) knoepfe |= MOUSE_MIDDLE;
    if (knoepfe_roh & 0x08) knoepfe |= MOUSE_BACK;      /* Seitentasten: bei den meisten Maeusen Bit 3/4 */
    if (knoepfe_roh & 0x10) knoepfe |= MOUSE_FORWARD;

    /* USB-HID: Y positiv = Bildschirm nach unten (moderne Konvention,
     * anders als das historische PS/2-Format, das mouse.c extra
     * umdreht — siehe dortigen Kommentar "PS/2: Y nach oben =
     * positiv"). Hier keine Umkehr noetig. Falls sich beim Testen
     * zeigt, dass sich der Zeiger vertikal spiegelverkehrt bewegt,
     * waere ein Minus vor dy der Fix. */
    mouse_inject(dx, dy, knoepfe);

    /* Mausrad: viele Mäuse haengen es als 4. Byte an den Boot-Bericht
     * (vorzeichenbehaftet). HID: positiv = Rad vom Nutzer weg (nach
     * oben) — mouse_wheel_inject() zaehlt nach UNTEN positiv, daher
     * Vorzeichen umkehren. */
    if (n >= 4 && (int8_t)bericht[3] != 0) {
        int z = (int8_t)bericht[3];
        if (z > 7 || z < -8) z = (z < 0) ? -1 : 1;
        mouse_wheel_inject(-z);
    }
}

static void usb_hid_tastatur_verarbeiten(int geraet_idx, const uint8_t* bericht) {
    keyboard_usb_modifier_byte(bericht[0]);

    /* Neu gedrueckt = im neuen Bericht, aber nicht im vorigen. Boot-Berichte wiederholen alle gehaltenen
     * Tasten bei jeder Abfrage; die Selbstwiederholung macht keyboard.c. */
    for (int i = 0; i < 6; i++) {
        uint8_t usage = bericht[2 + i];
        if (usage < 4 || usage >= sizeof(hid_zu_set1) / sizeof(hid_zu_set1[0])) continue;   /* 0 = leer, 1 = Rollover-Fehler */
        if (hid_taste_war_schon_gedrueckt(geraet_idx, usage)) continue;
        if (hid_zu_set1[usage]) keyboard_usb_taste(hid_zu_set1[usage], 1);
    }
    /* Losgelassen = im vorigen Bericht, aber nicht im neuen. */
    for (int i = 0; i < 6; i++) {
        uint8_t usage = letzte_tasten[geraet_idx][i];
        if (usage < 4 || usage >= sizeof(hid_zu_set1) / sizeof(hid_zu_set1[0])) continue;
        int noch = 0;
        for (int j = 0; j < 6; j++) if (bericht[2 + j] == usage) noch = 1;
        if (!noch && hid_zu_set1[usage]) keyboard_usb_taste(hid_zu_set1[usage], 0);
    }

    for (int i = 0; i < 6; i++) letzte_tasten[geraet_idx][i] = bericht[2 + i];
}

/* USB-Tastatur-LEDs: EIN. Der Steuertransfer (SET_REPORT) laeuft ueber control_transfer_kern() in xhci.c;
 * fremde Interrupt-Ereignisse waehrend des Transfers werden dort jetzt an fremdes_event_weiterleiten()
 * gegeben (frueher verworfen -> Interrupt-Ring aus dem Takt, Tastatur stumm nach Feststelltaste). */
#define USB_LEDS_SENDEN 1

/* LEDs (Num/Caps) an alle Boot-Protocol-USB-Tastaturen senden: SET_REPORT, Ausgabebericht, ein Byte. */
static void usb_hid_leds_senden(void) {
    uint8_t maske = (uint8_t)keyboard_led_maske();
    int anzahl = usb_geraete_anzahl();
    for (int i = 0; i < anzahl; i++) {
        struct usb_geraet* g = usb_geraet_get(i);
        if (!g || g->interface_klasse != 0x03) continue;
        const struct hid_touch_felder* bm = usb_hid_berichtsmodus(i);
        uint8_t setup[8];
        if (bm) {   /* Berichtsmodus: LED-Bericht nach Deskriptor (mit Report-ID) */
            static uint8_t lb[16];
            int n = hid_led_bericht(bm, maske, lb, sizeof lb);
            if (n < 2) continue;
            uint8_t id = lb[0];
            usb_setup_paket_bauen(setup, 0x21, 0x09, (uint16_t)(0x0200 | id), g->interface_nummer, (uint16_t)(id ? n : n - 1));
            usb_control_transfer(g->adresse, g->max_paketgroesse0, setup, id ? lb : lb + 1, (uint16_t)(id ? n : n - 1), 0, g->lowspeed);
            continue;
        }
        if (g->interface_protokoll != 0x01) continue;
        usb_setup_paket_bauen(setup, 0x21, 0x09, 0x0200, g->interface_nummer, 1);
        usb_control_transfer(g->adresse, g->max_paketgroesse0, setup, &maske, 1, 0, g->lowspeed);
    }
}

/* Index-gebundene Merker (ob als Touchpad geprueft wurde): ausserhalb von usb_hid_poll(), damit
 * usb_hid_slot_freigeben() sie zuruecksetzen kann, wenn ein Geraet abgezogen wird. */
static int touchpad_geprueft[USB_MAX_GERAETE];

void usb_hid_slot_freigeben(int geraete_index) {
    if (geraete_index < 0 || geraete_index >= USB_MAX_GERAETE) return;
    touchpad_geprueft[geraete_index] = 0;
    for (int i = 0; i < 6; i++) letzte_tasten[geraete_index][i] = 0;
    usb_hid_touchpad_vergessen(geraete_index);
}

void usb_hid_poll(void) {
    keyboard_usb_wiederholung_tick();
    if (keyboard_led_neu()) { keyboard_led_ps2_markieren(); if (USB_LEDS_SENDEN) usb_hid_leds_senden(); }
    keyboard_led_ps2_tick();

    /* Merkt sich je Geraete-Index, ob usb_hid_touchpad_pruefen()
     * (HID-Report-Deskriptor abholen + parsen) schon versucht wurde —
     * das ist ein Kontrolltransfer, den wir NICHT bei jedem
     * Hauptschleifen-Durchlauf wiederholen wollen, nur einmal beim
     * ersten Sehen dieses Geraets (dieselbe Ueberlegung wie bei
     * touchpad_erkennen_und_einrichten(), das auch nur einmal beim
     * PS/2-Start laeuft, nicht in jedem IRQ). */

    int anzahl = usb_geraete_anzahl();
    for (int i = 0; i < anzahl; i++) {
        struct usb_geraet* g = usb_geraet_get(i);
        if (!g || g->interface_klasse != 0x03) continue;   /* nur HID-Geraete */
        if (wgw_hid_belegt(g->adresse)) continue;            /* eine Web-Seite (WebHID) benutzt dieses Geraet */

        /* Boot-Protocol-Tastatur/Maus (Protokoll 1/2) laufen wie
         * bisher unten weiter. Alles andere (Protokoll 0 — "kein
         * Boot-Protocol", der Normalfall fuer moderne Precision-
         * Touchpads, siehe usb_hid_touchpad.h) wird EINMAL als
         * moegliches Touchpad geprueft. */
        /* Nov 2026: auch Boot-Tastaturen (Protokoll 1) pruefen -- beim Surface Type Cover stecken Tastatur und
         * Touchpad in derselben Schnittstelle; im Boot-Protokoll meldet dann nur die Tastatur (Hardware-Befund
         * Surface Go 2: Touchpad tot). Boot-Maeuse (2) bleiben, wie sie sind. */
        if (g->interface_protokoll != 0x02 && !touchpad_geprueft[i]) {
            usb_hid_touchpad_pruefen(i, g);
            touchpad_geprueft[i] = 1;
        }
        const struct hid_touch_felder* bm = usb_hid_berichtsmodus(i);

        /* ALLE gerade wartenden Berichte dieses Geraets abholen, nicht
         * nur einen — die Warteschlange in xhci.c kann mehrere
         * gesammelt haben, wenn seit der letzten Hauptschleifen-Runde
         * mehrere Bewegungen/Tastendruecke reinkamen. Jeden EINZELN
         * verarbeiten (wie PS/2 jedes Paket einzeln im IRQ-Handler
         * verarbeitet) — sonst wuerde bei mehreren wartenden Berichten
         * nur der aelteste zaehlen und die Maus wieder "langsamer als
         * PS/2" wirken, obwohl keine Bewegung mehr verloren geht.
         * Obergrenze = Ringtiefe (jetzt 63 statt vorher 7, siehe
         * XHCI_INTERRUPT_RING_TRBS in xhci.c -- dort auch die
         * Begruendung fuer die Vergroesserung), damit ein einzelnes
         * Geraet bei Dauerbewegung nicht die anderen aushungert. */
        for (int versuch = 0; versuch < 63; versuch++) {
            /* 64 statt 8 Byte — ein Boot-Protocol-Bericht (Tastatur/
             * Maus) ist zwar immer <= 8 Byte, aber ein HID-Touch-
             * Bericht (siehe usb_hid_touchpad.h) kann bei mehreren
             * Kontakten deutlich laenger sein; mit einem zu kleinen
             * Puffer wuerden hintere Felder abgeschnitten. Kostet
             * nichts fuer Tastatur/Maus, die einfach weniger davon
             * benutzen. */
            uint8_t bericht[64];
            int n = usb_bericht_abholen(g, bericht, sizeof(bericht));
            if (n <= 0) break;   /* nichts (mehr) Neues, oder kein
                                  * Interrupt-Endpunkt eingerichtet
                                  * (z.B. UHCI, siehe usb_hc_ops-
                                  * Kommentar in usb.h) */

            if (bm) {
                uint8_t boot[8];
                if (hid_tastatur_als_boot(bm, bericht, n, boot)) usb_hid_tastatur_verarbeiten(i, boot);
                else if (usb_hid_touchpad_erkannt(i) && (bm->tip.report_id == 0 || bericht[0] == bm->tip.report_id))
                    usb_hid_touchpad_bericht_verarbeiten(i, bericht, n);
                else (void)hid_maus_bericht_verarbeiten(bm, bericht, n);
            } else if (g->interface_protokoll == 0x02 && n >= 3) {
                usb_hid_maus_verarbeiten(bericht, n);
            } else if (g->interface_protokoll == 0x01 && n >= 8) {
                usb_hid_tastatur_verarbeiten(i, bericht);
            } else if (usb_hid_touchpad_erkannt(i)) {
                usb_hid_touchpad_bericht_verarbeiten(i, bericht, n);
            }
        }
    }
}

/* Angeschlossene USB-Tastaturen (HID-Boot-Protokoll 1), fuer keyboard_physisch_da(). */
int usb_hid_tastatur_anzahl(void) {
    int n = 0, anzahl = usb_geraete_anzahl();
    for (int i = 0; i < anzahl; i++) {
        struct usb_geraet* g = usb_geraet_get(i);
        if (!g || g->interface_klasse != 0x03) continue;
        const struct hid_touch_felder* bm = usb_hid_berichtsmodus(i);
        if (g->interface_protokoll == 0x01 || (bm && hid_hat_tastatur(bm))) n++;
    }
    return n;
}

/* Fuer Bluetooth-HID (bt_hid.c): fertige Boot-Format-Berichte einspeisen. slot 0..3 = je eine BT-Tastatur. */
void usb_hid_boot_tastatur(int slot, const uint8_t* bericht8) {
    if (slot < 0 || slot > 3) return;
    usb_hid_tastatur_verarbeiten(USB_MAX_GERAETE + slot, bericht8);
}
void usb_hid_boot_tastatur_vergessen(int slot) {
    if (slot < 0 || slot > 3) return;
    for (int i = 0; i < 6; i++) letzte_tasten[USB_MAX_GERAETE + slot][i] = 0;
}
