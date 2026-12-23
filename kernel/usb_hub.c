/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "usb_hub.h"
#include "usb.h"
#include "serial.h"
#include "timer.h"

/*
 * Siehe usb_hub.h fuer die Einordnung. Reine Klassen-Kontrollanfragen
 * an den Hub selbst (bmRequestType 0x2X/0xAX = Klasse, Empfaenger
 * "Other"/Port) — das xHCI- oder UHCI-Detail dahinter sieht dieser
 * Code nie, alles laeuft ueber usb_control_transfer()/usb.h.
 */

#define USB_HUB_DESC_TYPE        0x29
#define USB_HUB_FEAT_PORT_RESET  4
#define USB_HUB_FEAT_PORT_POWER  8
#define USB_HUB_FEAT_C_PORT_RESET 20

/* Mehr Ports hat in der Praxis kein Consumer-Hub — reine
 * Sicherheitsgrenze gegen eine kaputte/boesartige Antwort, kein
 * Speicher wird dafuer reserviert (nur eine Schleifenobergrenze). */
#define USB_HUB_MAX_PORTS 16

static void seriell_hex(const char* praefix, uint32_t wert, int stellen) {
    const char* h = "0123456789ABCDEF";
    char zeile[48];
    int p = 0;
    int i = 0;
    while (praefix[i]) zeile[p++] = praefix[i++];
    for (int s = stellen - 1; s >= 0; s--) zeile[p++] = h[(wert >> (s * 4)) & 0xF];
    zeile[p] = 0;
    serial_debug_print(zeile);
}

static int hub_get_status(struct usb_geraet* hub, int port,
                          uint16_t* status, uint16_t* change) {
    uint8_t setup[8];
    uint8_t puffer[4];
    usb_setup_paket_bauen(setup, 0xA3, 0x00, 0, (uint16_t)port, 4);
    int n = usb_control_transfer(hub->adresse, hub->max_paketgroesse0, setup,
                                 puffer, 4, 1, hub->lowspeed);
    if (n < 4) return -1;
    *status = (uint16_t)(puffer[0] | (puffer[1] << 8));
    *change = (uint16_t)(puffer[2] | (puffer[3] << 8));
    return 0;
}

static int hub_set_feature(struct usb_geraet* hub, int port, uint16_t feature) {
    uint8_t setup[8];
    usb_setup_paket_bauen(setup, 0x23, 0x03, feature, (uint16_t)port, 0);
    return usb_control_transfer(hub->adresse, hub->max_paketgroesse0, setup,
                                0, 0, 0, hub->lowspeed);
}

static int hub_clear_feature(struct usb_geraet* hub, int port, uint16_t feature) {
    uint8_t setup[8];
    usb_setup_paket_bauen(setup, 0x23, 0x01, feature, (uint16_t)port, 0);
    return usb_control_transfer(hub->adresse, hub->max_paketgroesse0, setup,
                                0, 0, 0, hub->lowspeed);
}

static uint8_t hub_stand[USB_MAX_GERAETE][17];
static uint8_t hub_zaehler[USB_MAX_GERAETE][17];

/* Ein Kind an Hub-Port "port" einrichten: Reset, Adressieren, Enumerieren (fuer Start UND Hot-Plug).
 * status = zuletzt gelesener Port-Status (fuer die Geschwindigkeits-Bits wird nach dem Reset neu gelesen). */
static void hub_kind_einrichten(struct usb_geraet* hub, int port) {
    const struct usb_hc_ops* hc = usb_hc_ops_lesen();
    if (!hc || !hc->hub_kind_adressieren) return;
    int multi_tt = (hub->dev_desc.bDeviceProtocol == 2);
    uint16_t status = 0, change = 0;

        /* USB-2.0-Spezifikation 7.1.7.3: Debounce-Zeit, bevor der
         * Port zurueckgesetzt wird — derselbe Grund wie bei
         * Root-Ports in usb.c. */
        timer_busy_delay_ms(100);

        hub_set_feature(hub, port, USB_HUB_FEAT_PORT_RESET);

        /* Auf Reset-Abschluss POLLEN statt eine feste Zeit zu raten —
         * mit fester Obergrenze, damit ein antwortloser Port den
         * ganzen Bring-up nicht aufhaelt. */
        int zurueckgesetzt = 0;
        for (int versuch = 0; versuch < 20; versuch++) {
            timer_busy_delay_ms(10);
            if (hub_get_status(hub, port, &status, &change) != 0) return;
            if (change & 0x0010) {   /* C_PORT_RESET */
                hub_clear_feature(hub, port, USB_HUB_FEAT_C_PORT_RESET);
                zurueckgesetzt = 1;
                break;
            }
        }
        if (!zurueckgesetzt || !(status & 0x0002)) {   /* Port Enabled? */
            serial_debug_print("[hub] Port-Reset nicht abgeschlossen oder Port "
                               "nicht enabled, ueberspringe Port.\n");
            return;
        }

        int lowspeed  = (status & 0x0200) != 0;   /* Bit 9: Low-Speed */
        int highspeed = (status & 0x0400) != 0;   /* Bit 10: High-Speed */
        /* Weder Bit 9 noch Bit 10 gesetzt = Full-Speed (Standard-
         * Fallback, kein eigenes Bit dafuer). */

        /* TT wird gebraucht, wenn DIESES Kind Full-/Low-Speed ist UND
         * der Hub selbst High-Speed laeuft (siehe usb_hub.h fuer die
         * Einschraenkung: nur die direkte Eltern-Hub-Stufe wird als
         * TT-Anbieter angenommen). */
        int tt_noetig = (!highspeed) && hub->highspeed;

        uint8_t neue_adresse = usb_naechste_adresse_reservieren();
        int ok = hc->hub_kind_adressieren(
            hub->hc_slot_intern, port, lowspeed, highspeed,
            hub->route_string, hub->route_tiefe, hub->root_hub_port,
            tt_noetig, hub->hc_slot_intern, multi_tt ? port : 1,
            neue_adresse);

        if (ok != 0) {
            serial_debug_print("[hub] Adressierung des Hub-Kinds fehlgeschlagen, "
                               "ueberspringe Port.\n");
            return;
        }

        /* Route String: eigener Route String des Hubs, plus dieser
         * Port als naechste Hex-Ziffer an Position route_tiefe*4 —
         * siehe xHCI-Spezifikation 8.9 (von der Wurzel her aufgebaut,
         * jede weitere Stufe schiebt weiter nach links). */
        uint32_t neuer_route_string =
            hub->route_string | ((uint32_t)(port & 0xF) << (hub->route_tiefe * 4));
        int neue_route_tiefe = hub->route_tiefe + 1;

        /* Ab hier geht es normal weiter, exakt wie bei einem Root-
         * Port-Geraet — BSR=1 UND BSR=0 sind in hub_kind_adressieren()
         * bereits erledigt. max_paketgroesse0 kennen wir hier noch
         * nicht exakt; xHCI hat sie beim Adressieren intern schon per
         * Sondierung ermittelt und im eigenen Slot hinterlegt — 64
         * als sicherer Wert fuer den ERSTEN GET_DESCRIPTOR-Aufruf
         * reicht, da echte Geraete ihre Antwort ohnehin auf ihre
         * wirkliche bMaxPacketSize0 begrenzen.
         * hc_slot_intern des Kinds: bei xHCI ist die USB-Adresse
         * selbst schon der Schluessel, mit dem geraet_finden() (siehe
         * xhci.c) den richtigen internen Slot wiederfindet — es gibt
         * keinen zweiten, separaten Slot-Wert, den wir hier extra
         * mitfuehren muessten. */
        usb_geraet_enumerieren_bei_adresse(neue_adresse, 64,
                                           lowspeed, highspeed,
                                           neue_adresse,
                                           neuer_route_string, neue_route_tiefe,
                                           hub->root_hub_port);
}

void usb_hub_enumerieren(struct usb_geraet* hub) {
    if (!hub) return;

    const struct usb_hc_ops* hc = usb_hc_ops_lesen();
    if (!hc || !hc->hub_kind_adressieren) {
        serial_debug_print("[hub] Host-Controller unterstuetzt keine Hub-Kinder "
                           "(hub_kind_adressieren fehlt), ueberspringe Hub.\n");
        return;
    }

    /* Route String hat nur 20 Bit Platz — 5 Stufen. Tiefer geht bei
     * xHCI ohnehin nicht (Spezifikation), und in der Praxis kommt das
     * so gut wie nie vor. */
    if (hub->route_tiefe >= 5) {
        serial_debug_print("[hub] Maximale Hub-Verschachtelungstiefe erreicht, "
                           "ueberspringe.\n");
        return;
    }

    /* Hub-Deskriptor lesen — 8 Byte reichen fuer bNbrPorts (Offset 2)
     * und bPwrOn2PwrGood (Offset 5); die variable Removable-/Power-
     * Mask am Ende brauchen wir nicht. bmRequestType 0xA0 = Geraet-zu-
     * Host, Klassen-Anfrage, Empfaenger Device. */
    uint8_t setup[8];
    uint8_t puffer[8];
    usb_setup_paket_bauen(setup, 0xA0, 0x06,
                          (uint16_t)(USB_HUB_DESC_TYPE << 8), 0, 8);
    int n = usb_control_transfer(hub->adresse, hub->max_paketgroesse0, setup,
                                 puffer, 8, 1, hub->lowspeed);
    if (n < 8) {
        serial_debug_print("[hub] Hub-Deskriptor unvollstaendig, ueberspringe.\n");
        return;
    }

    int anzahl_ports = puffer[2];
    uint8_t pwr_on_2_pwr_good = puffer[5];   /* Einheit: 2ms */
    if (anzahl_ports <= 0 || anzahl_ports > USB_HUB_MAX_PORTS) {
        serial_debug_print("[hub] Unplausible Portanzahl, ueberspringe.\n");
        return;
    }

    /* Multi-TT steht nicht im Hub-Deskriptor, sondern im Geraete-
     * Deskriptor: bDeviceProtocol 0=kein TT (Full-Speed-Hub),
     * 1=Single-TT, 2=Multi-TT (siehe usb_hub.h fuer die Einschraen-
     * kung bei verschachtelten TT-Faellen). */
    int multi_tt = (hub->dev_desc.bDeviceProtocol == 2);

    seriell_hex("[hub] Hub enumeriert, Ports=", (uint32_t)anzahl_ports, 2);
    seriell_hex(" MultiTT=", (uint32_t)multi_tt, 1);
    serial_debug_putc('\n');

    /* Alle Ports mit Strom versorgen. Bei "Ganged Power" (die meisten
     * einfachen Hubs) schaltet ein einziges SET_FEATURE technisch
     * schon alle — ein SET_FEATURE pro Port ist aber in JEDEM Power-
     * Switching-Modus korrekt, kein Grund den Modus extra
     * auszuwerten. */
    for (int port = 1; port <= anzahl_ports; port++) {
        hub_set_feature(hub, port, USB_HUB_FEAT_PORT_POWER);
    }
    timer_busy_delay_ms((uint32_t)pwr_on_2_pwr_good * 2 + 20);   /* + Sicherheitsmarge */

    hub->hub_ports = (uint8_t)anzahl_ports;
    {
        int idx = usb_geraet_index(hub);
        if (idx >= 0) for (int p = 0; p < 17; p++) hub_stand[idx][p] = 0;
    }

    for (int port = 1; port <= anzahl_ports; port++) {
        uint16_t status = 0, change = 0;
        if (hub_get_status(hub, port, &status, &change) != 0) continue;
        if (!(status & 0x0001)) continue;   /* Current Connect Status = 0 */
        {
            int idx = usb_geraet_index(hub);
            if (idx >= 0) hub_stand[idx][port] = 1;
        }
        hub_kind_einrichten(hub, port);
    }
}

/* ─── Hot-Plug an Hub-Ports ─── */

void usb_hub_stand_loeschen(int geraete_index) {
    if (geraete_index < 0 || geraete_index >= USB_MAX_GERAETE) return;
    for (int p = 0; p < 17; p++) { hub_stand[geraete_index][p] = 0; hub_zaehler[geraete_index][p] = 0; }
}

/* Das Geraet direkt an diesem Hub-Port suchen (Kind: eine Stufe tiefer, gleicher Wurzel-Port, Port-Ziffer im Route String). */
static struct usb_geraet* hub_kind_finden(struct usb_geraet* hub, int port) {
    for (int i = 0; i < usb_geraete_anzahl(); i++) {
        struct usb_geraet* d = usb_geraet_get(i);
        if (!d || d->adresse == 0) continue;
        if (d->root_hub_port != hub->root_hub_port || d->route_tiefe != hub->route_tiefe + 1) continue;
        uint32_t maske = (1u << (4 * hub->route_tiefe)) - 1u;
        if ((d->route_string & maske) != hub->route_string) continue;
        if (((d->route_string >> (hub->route_tiefe * 4)) & 0xF) == (uint32_t)port) return d;
    }
    return 0;
}

int usb_hub_poll(struct usb_geraet* hub) {
    int idx = usb_geraet_index(hub);
    if (idx < 0 || hub->hub_ports == 0) return 0;
    int geaendert = 0;
    for (int port = 1; port <= hub->hub_ports && port <= 16; port++) {
        uint16_t status = 0, change = 0;
        if (hub_get_status(hub, port, &status, &change) != 0) continue;   /* Hub antwortet nicht: Zustand beibehalten */
        if (change & 0x0001) hub_clear_feature(hub, port, 16);   /* C_PORT_CONNECTION quittieren */
        int v = (status & 0x0001) ? 1 : 0;
        if (v == hub_stand[idx][port]) { hub_zaehler[idx][port] = 0; continue; }
        if (++hub_zaehler[idx][port] < 2) continue;   /* entprellen: zwei Abfragen in Folge */
        hub_zaehler[idx][port] = 0;
        hub_stand[idx][port] = (uint8_t)v;
        geaendert = 1;
        if (!v) {
            struct usb_geraet* kind = hub_kind_finden(hub, port);
            if (kind) usb_geraet_abziehen(kind);
        } else {
            hub_kind_einrichten(hub, port);
        }
    }
    return geaendert;
}
