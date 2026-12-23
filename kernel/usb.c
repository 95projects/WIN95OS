/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "usb.h"
#include "usb_hub.h"
#include "usb_msc.h"
#include "usb_net.h"
#include "usb_seriell.h"
#include "usb_audio.h"
#include "usb_mikro.h"
#include "uvc.h"
#include "bt.h"
#include "usb_hid.h"
#include "drucker_usb.h"
#include "serial.h"
#include "timer.h"
#include "vfs.h"
#include "string.h"

/*
 * Siehe usb.h. Laeuft, wie uhci_init() und der Boot-Zeit-Port-Reset,
 * VOR sti() (Interrupts noch aus, siehe kernel.c) — deshalb auch hier
 * dieselbe Zaehlschleife statt Timer fuer Wartezeiten, siehe
 * busy_delay()-Begruendung in uhci.c.
 */

static void busy_delay(uint32_t iterationen) {
    volatile uint32_t x = 0;
    for (uint32_t i = 0; i < iterationen; i++) x++;
    (void)x;
}

static const struct usb_hc_ops* hc = 0;

void usb_hc_registrieren(const struct usb_hc_ops* ops) {
    hc = ops;
}

const struct usb_hc_ops* usb_hc_ops_lesen(void) {
    return hc;
}

int usb_hc_ist_xhci(void) {
    extern const struct usb_hc_ops xhci_ops;
    return hc == &xhci_ops;
}

static struct usb_geraet geraete[USB_MAX_GERAETE];
static int geraete_anzahl = 0;
static int naechste_adresse = 1;   /* nur noch fuer usb_init-Ruecksetzen; Vergabe laeuft ueber adr_belegt */
static uint8_t adr_belegt[128];
#define HP_MAX_ROOT 64
static uint8_t  hp_root_stand[HP_MAX_ROOT];     /* 1 = Port war zuletzt verbunden (und behandelt) */
static uint8_t  hp_root_zaehler[HP_MAX_ROOT];
static int      hp_aktiv = 0;
static uint64_t hp_naechster = 0;
static void hub_stand_zuruecksetzen(struct usb_geraet* g);

static uint8_t adresse_frei_finden(void) {
    for (int a = 1; a < 128; a++) if (!adr_belegt[a]) return (uint8_t)a;
    return 127;   /* alle belegt (kann bei max. 16 Geraeten nicht passieren) */
}

/* TEMPORAERE DIAGNOSE (Hardware-Test ohne serielle Konsole, z.B. B850
 * Pro-A) — wie viele Ports der Controller meldet und welche davon bei
 * usb_init() als "verbunden" erkannt wurden. kernel.c zeigt das auf
 * dem Bildschirm an, damit sich auch ganz ohne Seriell-Port sehen
 * laesst, ob das Problem schon bei der Port-Erkennung liegt (kein
 * einziges Bit gesetzt) oder erst danach (Bit gesetzt, aber trotzdem
 * keine Geraete enumeriert). */
static int letzte_diagnose_anzahl_ports = 0;
static uint32_t letzte_diagnose_verbunden_maske = 0;
static uint32_t letzte_diagnose_nach_reset_maske = 0;      /* noch verbunden NACH port_reset() */
static uint32_t letzte_diagnose_enumeriert_versucht_maske = 0;  /* usb_geraet_enumerieren() aufgerufen */
static uint32_t letzte_diagnose_enumeriert_erfolg_maske = 0;    /* danach ein Geraet mehr in der Liste */

int usb_diagnose_anzahl_ports(void) { return letzte_diagnose_anzahl_ports; }
uint32_t usb_diagnose_verbunden_maske(void) { return letzte_diagnose_verbunden_maske; }
uint32_t usb_diagnose_nach_reset_maske(void) { return letzte_diagnose_nach_reset_maske; }
uint32_t usb_diagnose_enumeriert_versucht_maske(void) { return letzte_diagnose_enumeriert_versucht_maske; }
uint32_t usb_diagnose_enumeriert_erfolg_maske(void) { return letzte_diagnose_enumeriert_erfolg_maske; }


int usb_geraete_anzahl(void) { return geraete_anzahl; }

struct usb_geraet* usb_geraet_get(int index) {
    if (index < 0 || index >= geraete_anzahl) return 0;
    return &geraete[index];
}

struct usb_geraet* usb_geraet_finden(uint8_t adresse) {
    if (adresse == 0) return 0;
    for (int i = 0; i < geraete_anzahl; i++) {
        if (geraete[i].adresse == adresse) return &geraete[i];
    }
    return 0;
}

uint8_t usb_naechste_adresse_reservieren(void) {
    uint8_t a = adresse_frei_finden();
    adr_belegt[a] = 1;
    return a;
}

int usb_bericht_abholen(struct usb_geraet* g, void* puffer, uint16_t max_laenge) {
    if (!g || !g->interrupt_ep_eingerichtet) return -1;
    if (!hc || !hc->interrupt_bericht_abholen) return -1;
    int n = hc->interrupt_bericht_abholen(g->adresse, g->interrupt_ep_adresse, puffer, max_laenge);
    if (n > 0) g->berichte++;
    return n;
}

int usb_bulk_transfer(struct usb_geraet* g, uint8_t ep_adresse,
                      void* daten, uint32_t laenge, int richtung_in) {
    if (!g || !g->bulk_eps_eingerichtet) return -1;
    if (!hc || !hc->bulk_transfer) return -1;
    return hc->bulk_transfer(g->adresse, ep_adresse, daten, laenge, richtung_in);
}

int usb_control_transfer(uint8_t adresse, uint8_t max_paketgroesse,
                         const void* setup_paket, void* daten, uint16_t laenge,
                         int richtung_in, int lowspeed) {
    if (!hc) return -1;
    return hc->control_transfer(adresse, max_paketgroesse, setup_paket,
                                daten, laenge, richtung_in, lowspeed);
}

/* ─── Setup-Paket bauen (8 Byte, siehe USB-Spezifikation) ─── */
static void setup_paket_bauen(uint8_t* buf, uint8_t bmRequestType, uint8_t bRequest,
                              uint16_t wValue, uint16_t wIndex, uint16_t wLength) {
    buf[0] = bmRequestType;
    buf[1] = bRequest;
    buf[2] = (uint8_t)(wValue & 0xFF);
    buf[3] = (uint8_t)(wValue >> 8);
    buf[4] = (uint8_t)(wIndex & 0xFF);
    buf[5] = (uint8_t)(wIndex >> 8);
    buf[6] = (uint8_t)(wLength & 0xFF);
    buf[7] = (uint8_t)(wLength >> 8);
}

void usb_setup_paket_bauen(uint8_t* buf, uint8_t bmRequestType, uint8_t bRequest,
                           uint16_t wValue, uint16_t wIndex, uint16_t wLength) {
    setup_paket_bauen(buf, bmRequestType, bRequest, wValue, wIndex, wLength);
}

/* ─── Kleine Hex-Ausgabe fuer die serielle Diagnose, gleiches Muster
 * wie schon bei der PCI-Geraeteliste in kernel.c ─── */
static void seriell_hex16(const char* praefix, uint16_t wert) {
    const char* h = "0123456789ABCDEF";
    char zeile[32];
    int p = 0;
    int i = 0;
    while (praefix[i]) zeile[p++] = praefix[i++];
    zeile[p++] = h[(wert >> 12) & 0xF];
    zeile[p++] = h[(wert >> 8) & 0xF];
    zeile[p++] = h[(wert >> 4) & 0xF];
    zeile[p++] = h[wert & 0xF];
    zeile[p] = 0;
    serial_debug_print(zeile);
}

/* Diagnose: die 8 rohen Bytes eines Setup-Pakets ausgeben — damit
 * sich schwarz auf weiss pruefen laesst, ob das, was wir zu senden
 * GLAUBEN, auch tatsaechlich das ist, was im Speicher steht. Bleibt
 * vorerst drin, siehe Kommentar bei der TD-Status-Ausgabe in uhci.c. */
static void seriell_setup_paket(const char* praefix, const uint8_t* setup) {
    const char* h = "0123456789ABCDEF";
    char zeile[96];   /* Praefix (bis zu ~48 Zeichen) + 8*3 Hex-Zeichen —
                        * 64 war zu knapp bemessen, siehe Ruecksprache. */
    int p = 0;
    int i = 0;
    while (praefix[i]) zeile[p++] = praefix[i++];
    for (int b = 0; b < 8; b++) {
        zeile[p++] = h[(setup[b] >> 4) & 0xF];
        zeile[p++] = h[setup[b] & 0xF];
        zeile[p++] = ' ';
    }
    zeile[p] = 0;
    serial_debug_print(zeile);
    serial_debug_putc('\n');
}

/* Diagnose: beliebig viele rohe Bytes ausgeben (Hex, space-getrennt) —
 * allgemeinere Version von seriell_setup_paket() fuer variable
 * Laengen. */
static void seriell_rohe_bytes(const char* praefix, const uint8_t* bytes, int anzahl) {
    const char* h = "0123456789ABCDEF";
    char zeile[128];
    int p = 0;
    int i = 0;
    while (praefix[i]) zeile[p++] = praefix[i++];
    for (int b = 0; b < anzahl && p < 120; b++) {
        zeile[p++] = h[(bytes[b] >> 4) & 0xF];
        zeile[p++] = h[bytes[b] & 0xF];
        zeile[p++] = ' ';
    }
    zeile[p] = 0;
    serial_debug_print(zeile);
    serial_debug_putc('\n');
}

/* Siehe usb.h. Deckt das ab, was fuer Root-Port- UND Hub-Geraete
 * gleichermassen gilt — der Unterschied sitzt nur VOR diesem Punkt
 * (wie die Adresse zustande kam: SET_ADDRESS bei einem Root-Port,
 * hub_kind_adressieren() bei einem Hub-Kind, siehe usb_hub.c). */
struct usb_geraet* usb_geraet_enumerieren_bei_adresse(
        uint8_t neue_adresse, uint8_t max_paket0,
        int lowspeed, int highspeed,
        int hc_slot_intern, uint32_t route_string, int route_tiefe, int root_hub_port) {
    uint8_t setup[8];
    static uint8_t puffer[256];   /* static statt Stack — 256 Byte sind
                                    * an dieser Boot-Stelle unproblematisch
                                    * fuer den Stack, static vermeidet
                                    * trotzdem unnoetigen Stack-Verbrauch
                                    * bei tiefer Verschachtelung (Hub
                                    * hinter Hub). */

    /* Vollen Device-Descriptor unter der (schon vergebenen) Adresse
     * lesen. */
    setup_paket_bauen(setup, 0x80, USB_REQ_GET_DESCRIPTOR,
                      (uint16_t)(USB_DESC_DEVICE << 8), 0,
                      sizeof(struct usb_device_descriptor));
    int n = hc->control_transfer(neue_adresse, max_paket0, setup, puffer,
                                 sizeof(struct usb_device_descriptor), 1, lowspeed);
    if (n < (int)sizeof(struct usb_device_descriptor)) {
        serial_debug_print("[usb] Device-Descriptor (neue Adresse) unvollstaendig.\n");
        return 0;
    }
    struct usb_device_descriptor dd;
    {
        uint8_t* d = (uint8_t*)&dd;
        for (uint32_t i = 0; i < sizeof(dd); i++) d[i] = puffer[i];
    }

    /* Diagnose: alle 18 rohen Bytes des Geraete-Deskriptors ausgeben —
     * damit sich pruefen laesst, ob VID=0000/PID=0000 (falls das
     * gleich wieder auftaucht) ein echtes Datenproblem ist oder nur
     * ein Anzeigefehler wie die vorherigen. */
    seriell_rohe_bytes("[usb] Rohe Device-Descriptor-Bytes: ", puffer, 18);

    /* Konfigurations-Deskriptor — zweistufig, wie es die
     * Spezifikation eigentlich vorsieht: erst nur den 9-Byte-Kopf
     * lesen (liefert wTotalLength), danach exakt so viel anfragen,
     * wie das Geraet wirklich hat. Frueher stand hier ein einziger
     * 64-Byte-Griff ins Blaue — bei UHCI hatte das einen Stall
     * ausgeloest (nie abschliessend geklaert), bei xHCI zeigte sich
     * beim genauen Nachmessen der TRB-Felder derselbe Stall exakt bei
     * der 64-Byte-Anfrage, obwohl die Felder korrekt kodiert waren.
     * Naheliegender Verdacht: das Geraet lehnt Anfragen ab, die
     * deutlich mehr verlangen, als es tatsaechlich hat (eine simple
     * HID-Maus hat oft nur ~25-34 Byte Konfiguration). Die zweistufige
     * Variante fragt nie mehr an, als wirklich da ist. */
    setup_paket_bauen(setup, 0x80, USB_REQ_GET_DESCRIPTOR,
                      (uint16_t)(USB_DESC_CONFIG << 8), 0, 9);
    n = hc->control_transfer(neue_adresse, max_paket0, setup, puffer, 9, 1, lowspeed);
    if (n < 9) {
        serial_debug_print("[usb] Konfigurations-Kopf unvollstaendig.\n");
        return 0;
    }
    uint16_t gesamt_laenge = (uint16_t)(puffer[2] | (puffer[3] << 8));
    if (gesamt_laenge > sizeof(puffer)) gesamt_laenge = sizeof(puffer);
    if (gesamt_laenge < 9) gesamt_laenge = 9;

    setup_paket_bauen(setup, 0x80, USB_REQ_GET_DESCRIPTOR,
                      (uint16_t)(USB_DESC_CONFIG << 8), 0, gesamt_laenge);
    n = hc->control_transfer(neue_adresse, max_paket0, setup, puffer,
                             gesamt_laenge, 1, lowspeed);
    if (n < 9) {
        serial_debug_print("[usb] Volle Konfiguration unvollstaendig.\n");
        return 0;
    }
    if (gesamt_laenge > (uint16_t)n) gesamt_laenge = (uint16_t)n;   /* nicht mehr auswerten als ankam */
    uint8_t konfig_wert = puffer[5];   /* bConfigurationValue */

    /* Interface- UND Endpunkt-Deskriptoren im Puffer suchen (erstes
     * Interface reicht — siehe usb.h-Kommentar zu Mehrfach-Interface-
     * Geraeten). Endpunkte stehen im Puffer IMMER nach ihrem
     * Interface, deshalb: weiterlesen bis entweder das naechste
     * Interface kommt (fertig) oder der Puffer zu Ende ist. */
    uint8_t if_klasse = 0, if_subklasse = 0, if_protokoll = 0, if_nummer = 0;
    uint8_t interrupt_ep_adr = 0;
    uint16_t interrupt_ep_max = 0;
    uint8_t interrupt_ep_intervall = 0;
    uint8_t bulk_in_ep_adr = 0, bulk_out_ep_adr = 0;
    uint16_t bulk_in_ep_max = 0, bulk_out_ep_max = 0;
    int interface_gefunden = 0;
    /* UAS: alternative Einstellung desselben Interface (08/06/62) */
    int im_uas = 0, uas_alt = 0, uas_gefunden = 0, uas_n = 0, uas_letzter = -1;
    uint8_t uas_ep[4] = {0}, uas_burst[4] = {0}, uas_str[4] = {0}, uas_pipe[4] = {0};
    uint16_t uas_mps[4] = {0};
    int pos = puffer[0];   /* config-Kopf ueberspringen (bLength) */
    while (pos + 2 <= (int)gesamt_laenge) {
        uint8_t len = puffer[pos];
        uint8_t typ = puffer[pos + 1];
        if (len == 0) break;   /* kaputte Antwort — nicht endlos weiterlaufen */

        if (typ == USB_DESC_INTERFACE && pos + 9 <= (int)gesamt_laenge) {
            if (interface_gefunden) {
                /* andere Einstellung desselben Speicher-Interface mit UAS? Dann deren Endpunkte merken. */
                if (puffer[pos + 2] == if_nummer && puffer[pos + 3] != 0 && if_klasse == 0x08 &&
                    puffer[pos + 5] == 0x08 && puffer[pos + 6] == 0x06 && puffer[pos + 7] == 0x62 && !uas_gefunden) {
                    im_uas = 1; uas_gefunden = 1; uas_alt = puffer[pos + 3]; uas_n = 0; uas_letzter = -1;
                    pos += len; continue;
                }
                if (im_uas && puffer[pos + 2] == if_nummer) { im_uas = 0; pos += len; continue; }   /* weitere Einstellung */
                break;   /* zweites Interface — fertig */
            }
            if_klasse = puffer[pos + 5];
            if_subklasse = puffer[pos + 6];
            if_protokoll = puffer[pos + 7];
            if_nummer = puffer[pos + 2];
            interface_gefunden = 1;
            /* Nur-UAS-Geraet (schon Einstellung 0 ist UAS): Endpunkte zusaetzlich als UAS merken */
            if (if_klasse == 0x08 && if_subklasse == 0x06 && if_protokoll == 0x62) {
                uas_gefunden = 1; uas_alt = puffer[pos + 3]; uas_n = 0; uas_letzter = -1;
            }
        } else if ((im_uas || (uas_gefunden && if_protokoll == 0x62)) && typ == USB_DESC_ENDPOINT && pos + 7 <= (int)gesamt_laenge) {
            uas_letzter = -1;
            if ((puffer[pos + 3] & 3) == 2 && uas_n < 4) {
                uas_letzter = uas_n;
                uas_ep[uas_n] = puffer[pos + 2];
                uas_mps[uas_n] = (uint16_t)(puffer[pos + 4] | (puffer[pos + 5] << 8));
                uas_n++;
            }
        } else if ((im_uas || if_protokoll == 0x62) && typ == 0x30 && uas_letzter >= 0 && pos + 4 <= (int)gesamt_laenge) {
            uas_burst[uas_letzter] = puffer[pos + 2];          /* SuperSpeed-Companion: bMaxBurst */
            uas_str[uas_letzter] = puffer[pos + 3] & 0x1F;     /* bmAttributes: MaxStreams (2^n) */
        } else if ((im_uas || if_protokoll == 0x62) && typ == 0x24 && uas_letzter >= 0 && pos + 3 <= (int)gesamt_laenge) {
            uas_pipe[uas_letzter] = puffer[pos + 2];           /* Pipe Usage: 1 Befehl, 2 Status, 3 Daten IN, 4 Daten OUT */
        } else if (im_uas) {
            /* anderer Deskriptor innerhalb der UAS-Einstellung */
        } else if (typ == USB_DESC_ENDPOINT && interface_gefunden &&
                  pos + 7 <= (int)gesamt_laenge) {
            uint8_t ep_adresse = puffer[pos + 2];
            uint8_t bmAttributes = puffer[pos + 3];
            uint16_t ep_max = (uint16_t)(puffer[pos + 4] | (puffer[pos + 5] << 8));
            uint8_t transfer_typ = (uint8_t)(bmAttributes & 0x03);
            int ist_in = (ep_adresse & 0x80) != 0;

            /* bmAttributes Bits 0-1: Transfer-Typ, 3 = Interrupt,
             * 2 = Bulk. bEndpointAddress Bit 7: Richtung, 1 = IN.
             * Boot-Protocol-Tastatur/Maus haben genau einen Interrupt-
             * IN-Endpunkt; Mass-Storage-Geraete (Bulk-Only Transport,
             * siehe usb_msc.c) genau ein Bulk-IN/Bulk-OUT-Paar — der
             * jeweils erste gefundene reicht. */
            if (transfer_typ == 3 && ist_in && !interrupt_ep_adr) {
                interrupt_ep_adr = ep_adresse;
                interrupt_ep_max = ep_max;
                interrupt_ep_intervall = puffer[pos + 6];
            } else if (transfer_typ == 2 && ist_in && !bulk_in_ep_adr) {
                bulk_in_ep_adr = ep_adresse;
                bulk_in_ep_max = ep_max;
            } else if (transfer_typ == 2 && !ist_in && !bulk_out_ep_adr) {
                bulk_out_ep_adr = ep_adresse;
                bulk_out_ep_max = ep_max;
            }
        }
        pos += len;
    }

    /* Konfiguration aktivieren. */
    setup_paket_bauen(setup, 0x00, USB_REQ_SET_CONFIGURATION, konfig_wert, 0, 0);
    hc->control_transfer(neue_adresse, max_paket0, setup, 0, 0, 0, lowspeed);

    /* Bei HID-Geraeten (Klasse 0x03) auf das einfache Boot-Protocol
     * umschalten, statt den (viel aufwendigeren) HID-Report-Deskriptor
     * selbst zu interpretieren — siehe Ruecksprache mit dem Nutzer.
     * bmRequestType 0x21 = Host-zu-Geraet, Klassen-Anfrage, Empfaenger
     * Interface. */
    /* Nov 2026: nur bei Boot-Schnittstellen (Subklasse 1). Andere HID-Geraete (Precision-Touchpads, Tabletts)
     * muessen SET_PROTOCOL nicht kennen und duerfen mit STALL antworten -- danach scheiterte jeder weitere
     * Steuertransfer an das Geraet (Endpunkt 0 bleibt angehalten), auch das Abholen des Report-Deskriptors. */
    if (if_klasse == 0x03 && if_subklasse == 0x01) {
        setup_paket_bauen(setup, 0x21, USB_HID_REQ_SET_PROTOCOL,
                          USB_HID_PROTOKOLL_BOOT, if_nummer, 0);
        hc->control_transfer(neue_adresse, max_paket0, setup, 0, 0, 0, lowspeed);
    }

    /* Geraet eintragen. */
    struct usb_geraet* g = 0;
    int freier_platz = -1;
    for (int i = 0; i < geraete_anzahl; i++) {
        if (geraete[i].adresse == 0) { freier_platz = i; break; }   /* abgezogenes Geraet: Platz wiederverwenden */
    }
    if (freier_platz >= 0 || geraete_anzahl < USB_MAX_GERAETE) {
        g = freier_platz >= 0 ? &geraete[freier_platz] : &geraete[geraete_anzahl++];
        hub_stand_zuruecksetzen(g);
        g->hub_ports = 0;
        g->adresse = neue_adresse;
        g->max_paketgroesse0 = max_paket0;
        g->lowspeed = (uint8_t)lowspeed;
        g->highspeed = (uint8_t)highspeed;
        g->dev_desc = dd;
        g->hc_slot_intern = hc_slot_intern;
        g->route_string = route_string;
        g->route_tiefe = route_tiefe;
        g->root_hub_port = root_hub_port;
        g->interface_klasse = if_klasse;
        g->interface_subklasse = if_subklasse;
        g->interface_protokoll = if_protokoll;
        g->interface_nummer = if_nummer;
        g->interrupt_ep_adresse = interrupt_ep_adr;
        g->interrupt_ep_max_paket = interrupt_ep_max;
        g->interrupt_ep_intervall = interrupt_ep_intervall;
        g->interrupt_ep_eingerichtet = 0;
        g->bulk_in_ep_adresse = bulk_in_ep_adr;
        g->bulk_in_ep_max_paket = bulk_in_ep_max;
        g->bulk_out_ep_adresse = bulk_out_ep_adr;
        g->bulk_out_ep_max_paket = bulk_out_ep_max;
        g->bulk_eps_eingerichtet = 0;
        g->uas_vorhanden = 0; g->uas_aktiv = 0; g->uas_alt = (uint8_t)uas_alt;
        if (uas_gefunden && uas_n == 4) {
            int ok = 1;
            for (int k = 0; k < 4; k++) {
                int pid = uas_pipe[k];
                if (pid < 1 || pid > 4) { ok = 0; break; }
                g->uas_ep[pid - 1] = uas_ep[k]; g->uas_mps[pid - 1] = uas_mps[k];
                g->uas_burst[pid - 1] = uas_burst[k]; g->uas_streams_log2[pid - 1] = uas_str[k];
            }
            /* Richtungen pruefen: Befehl OUT, Status IN, Daten IN, Daten OUT */
            if (ok && !(g->uas_ep[0] & 0x80) && (g->uas_ep[1] & 0x80) && (g->uas_ep[2] & 0x80) && !(g->uas_ep[3] & 0x80))
                g->uas_vorhanden = 1;
        }

        /* Interrupt-Endpunkt beim Host-Controller einrichten, falls
         * einer gefunden wurde UND der Controller das kann (siehe
         * usb_hc_ops-Kommentar — uhci.c aktuell nicht). */
        if (interrupt_ep_adr && hc->interrupt_endpunkt_einrichten) {
            if (hc->interrupt_endpunkt_einrichten(neue_adresse, interrupt_ep_adr,
                                                  interrupt_ep_max, interrupt_ep_intervall)) {
                g->interrupt_ep_eingerichtet = 1;
            } else {
                serial_debug_print("[usb] Interrupt-Endpunkt konnte nicht eingerichtet werden.\n");
            }
        }

        /* Bulk-Endpunkte beim Host-Controller einrichten (Mass-
         * Storage, siehe usb_msc.c) — nur wenn BEIDE gefunden wurden
         * UND der Controller das kann. */
        if (bulk_in_ep_adr && bulk_out_ep_adr && hc->bulk_endpunkt_einrichten) {
            int ok_in = hc->bulk_endpunkt_einrichten(neue_adresse, bulk_in_ep_adr,
                                                      bulk_in_ep_max, 1);
            int ok_out = hc->bulk_endpunkt_einrichten(neue_adresse, bulk_out_ep_adr,
                                                       bulk_out_ep_max, 0);
            if (ok_in && ok_out) {
                g->bulk_eps_eingerichtet = 1;
            } else {
                serial_debug_print("[usb] Bulk-Endpunkte konnten nicht eingerichtet werden.\n");
            }
        }
    } else {
        serial_debug_print("[usb] Geraeteliste voll (USB_MAX_GERAETE) - Geraet ignoriert.\n");
        return 0;
    }

    serial_debug_print("[usb] Geraet enumeriert: ");
    seriell_hex16("VID=", dd.idVendor);
    seriell_hex16(" PID=", dd.idProduct);
    seriell_hex16(" Klasse=", dd.bDeviceClass);
    seriell_hex16(" IF-Klasse=", if_klasse);
    seriell_hex16(" IF-Protokoll=", if_protokoll);
    seriell_hex16(" Interrupt-EP=", interrupt_ep_adr);
    serial_debug_putc('\n');

    /* Hub-Klassentreiber anstossen, falls dieses Geraet selbst ein Hub
     * ist (bDeviceClass 0x09) — siehe usb_hub.c. Genau dasselbe
     * Anschluss-Muster wie beim HID-Boot-Protocol oben, nur fuer eine
     * Geraeteklasse statt Interface-Klasse. */
    if (dd.bDeviceClass == 0x09) {
        usb_hub_enumerieren(g);
    }

    /* Dez 2026: Verbundgeraete. Bisher zaehlte nur die ERSTE Schnittstelle. Hier wird die volle Konfiguration (bis 512 Byte)
     * noch einmal gelesen und je Schnittstelle gepruft: eine CDC-ACM-Schnittstelle (Klasse 02/02 mit Datenschnittstelle 0A)
     * hinter einer anderen ersten Schnittstelle (Massenspeicher, HID, Drucker) geht an usb_seriell; ein Massenspeicher-Teil
     * (08/06/50) hinter einer CDC- oder Hersteller-Schnittstelle geht an usb_msc. Es wird keine Konfiguration neu gesetzt. */
    int verbund_cdc = 0, verbund_msc_nach_cdc = 0;
    if (g && dd.bDeviceClass != 0x09 && dd.bNumConfigurations >= 1) {
        static uint8_t vp[512];
        uint8_t vs[8];
        setup_paket_bauen(vs, 0x80, USB_REQ_GET_DESCRIPTOR, (uint16_t)(USB_DESC_CONFIG << 8), 0, 9);
        int vn = hc->control_transfer(neue_adresse, max_paket0, vs, vp, 9, 1, lowspeed);
        if (vn >= 9) {
            uint16_t vg = (uint16_t)(vp[2] | (vp[3] << 8));
            if (vg > sizeof(vp)) vg = sizeof(vp);
            if (vg > 9) {
                setup_paket_bauen(vs, 0x80, USB_REQ_GET_DESCRIPTOR, (uint16_t)(USB_DESC_CONFIG << 8), 0, vg);
                vn = hc->control_transfer(neue_adresse, max_paket0, vs, vp, vg, 1, lowspeed);
            } else vn = 0;
            if (vn >= 9) {
                if (vg > (uint16_t)vn) vg = (uint16_t)vn;
                int cur = -1, cur_alt = 0, cdc_comm = 0, cdc_daten = 0, msc_if = -1, anzahl_if = 0;
                int in_msc = 0; uint8_t m_in = 0, m_out = 0; uint16_t m_in_mp = 0, m_out_mp = 0;
                for (int q = vp[0]; q + 2 <= (int)vg; q += vp[q] ? vp[q] : (int)vg) {
                    if (!vp[q]) break;
                    if (vp[q + 1] == USB_DESC_INTERFACE && q + 9 <= (int)vg) {
                        cur = vp[q + 2]; cur_alt = vp[q + 3]; in_msc = 0;
                        if (cur_alt == 0) anzahl_if++;
                        if (cur_alt == 0 && vp[q + 5] == 0x02 && vp[q + 6] == 0x02 && vp[q + 7] != 0xFF) cdc_comm = 1;
                        if (cur_alt == 0 && vp[q + 5] == 0x0A) cdc_daten = 1;
                        if (cur_alt == 0 && vp[q + 5] == 0x08 && vp[q + 6] == 0x06 && vp[q + 7] == 0x50 && msc_if < 0) { msc_if = cur; in_msc = 1; }
                    } else if (vp[q + 1] == USB_DESC_ENDPOINT && in_msc && q + 7 <= (int)vg && (vp[q + 3] & 3) == 2) {
                        uint8_t a = vp[q + 2]; uint16_t mp = (uint16_t)(vp[q + 4] | (vp[q + 5] << 8)) & 0x7FF;
                        if ((a & 0x80) && !m_in) { m_in = a; m_in_mp = mp; }
                        if (!(a & 0x80) && !m_out) { m_out = a; m_out_mp = mp; }
                    }
                }
                (void)cur;
                if (anzahl_if > 1 && cdc_comm && cdc_daten && if_klasse != 0x02 && if_klasse != 0x0A) verbund_cdc = 1;
                /* Massenspeicher hinter der ersten Schnittstelle: Endpunkte nachtragen, solange die erste keine Bulk-Endpunkte hatte */
                if (anzahl_if > 1 && msc_if >= 0 && msc_if != if_nummer && if_klasse != 0x08 && !g->bulk_in_ep_adresse &&
                    m_in && m_out && hc->bulk_endpunkt_einrichten) {
                    if (hc->bulk_endpunkt_einrichten(neue_adresse, m_in, m_in_mp, 1) &&
                        hc->bulk_endpunkt_einrichten(neue_adresse, m_out, m_out_mp, 0)) {
                        g->bulk_in_ep_adresse = m_in; g->bulk_in_ep_max_paket = m_in_mp;
                        g->bulk_out_ep_adresse = m_out; g->bulk_out_ep_max_paket = m_out_mp;
                        g->bulk_eps_eingerichtet = 1;
                        g->interface_nummer = (uint8_t)msc_if;
                        serial_debug_print("[usb] Verbundgeraet: Massenspeicher-Teil gefunden.\n");
                        if (if_klasse == 0x02 || if_klasse == 0x0A) verbund_msc_nach_cdc = 1;   /* CDC ist die erste Schnittstelle: ihre Uebernahme darf die Konfiguration nicht neu setzen */
                        usb_msc_geraet_gefunden(g);
                    }
                }
            }
        }
    }

    /* Mass-Storage-Klassentreiber anstossen — Bulk-Only Transport
     * (Interface-Protokoll 0x50) mit SCSI-Transparent-Befehlssatz
     * (Interface-Subklasse 0x06), siehe usb_msc.c. Deutlich haeufiger
     * als andere Subklassen/Protokolle (z.B. CBI, RBC) bei echten
     * USB-Sticks — die werden hier bewusst nicht unterstuetzt. */
    if (g && if_klasse == 0x08 && if_subklasse == 0x06 && (if_protokoll == 0x50 || (if_protokoll == 0x62 && g->uas_vorhanden))) {
        usb_msc_geraet_gefunden(g);
    }

    /* USB-Druckertreiber anstossen — Klasse 0x07 "Printer", Subklasse
     * 0x01 "Printer", Protokoll 0x01 (Unidirectional) oder 0x02
     * (Bidirectional) — siehe drucker_usb.c. Nur diese Kombination:
     * 0x03 (1284.4/IEEE-1284.4) braucht ein eigenes Paketprotokoll
     * ueber dem reinen Bulk-Transfer und wird bewusst nicht
     * unterstuetzt. */
    if (g && if_klasse == 0x07 && if_subklasse == 0x01 &&
        (if_protokoll == 0x01 || if_protokoll == 0x02)) {
        usb_drucker_geraet_gefunden(g);
    }

    /* USB-Netzwerkadapter (CDC-ECM, auch in einer zweiten Konfiguration), siehe usb_net.c.
     * Nur fuer Geraete, die nicht schon HID/Drucker/Speicher/Hub sind. */
    int audio_belegt = 0;
    if (g && (if_klasse == 0x01 || dd.bDeviceClass == 0xEF)) {
        audio_belegt = usb_audio_geraet_pruefen(g);   /* USB-Audio, siehe usb_audio.c */
    }
    if (g && (if_klasse == 0x0E || dd.bDeviceClass == 0xEF) && uvc_geraet_pruefen(g)) {
        usb_mikro_pruefen(g);        /* Mikrofon der Kamera (Audio Class 1, Aufnahme) */
        audio_belegt = 1;            /* Kamera (UVC): nicht auch noch als Netzwerkgeraet pruefen */
    }
    if (g && if_klasse == 0xE0 && if_subklasse == 0x01 && if_protokoll == 0x01) {
        bt_hci_geraet_gefunden(g);   /* Bluetooth-Adapter (HCI ueber USB) */
        audio_belegt = 1;            /* nicht auch noch als Netzwerkgeraet pruefen */
    }
    /* Dez 2026: serielle USB-Geraete (CDC-ACM, FTDI, CP210x, CH340) fuer das Terminal, siehe usb_seriell.c */
    if (g && (verbund_cdc || verbund_msc_nach_cdc) && !audio_belegt && usb_seriell_verbund_pruefen(g)) {
        /* Dez 2026: CDC-Teil eines Verbundgeraets (z. B. Debugger mit Massenspeicher + Seriell) */
    } else
    if (g && !audio_belegt && dd.bDeviceClass != 0x09 && if_klasse != 0x03 && if_klasse != 0x07 &&
        if_klasse != 0x08 && if_klasse != 0x09 && usb_seriell_geraet_pruefen(g)) {
        /* Nicht audio_belegt setzen: ein Modem hat neben den seriellen Schnittstellen oft eine Netzwerk-Schnittstelle
         * (ECM/NCM/RNDIS); usb_net sucht sie weiter unten selbst und nimmt reine Serialgeraete nicht. */
    }
    if (g && !audio_belegt && dd.bDeviceClass != 0x09 && if_klasse != 0x03 && if_klasse != 0x07 &&
        if_klasse != 0x08 && if_klasse != 0x09) {
        usb_net_geraet_pruefen(g);
    }

    return g;
}

static void usb_geraet_enumerieren(int port) {
    int lowspeed = hc->port_lowspeed(port);
    int highspeed = hc->port_highspeed ? hc->port_highspeed(port) : 0;
    uint8_t setup[8];
    uint8_t puffer8[8];

    serial_debug_print("[usb] Geraet gefunden, enumeriere...\n");

    /* 1. Vollen Device-Descriptor DIREKT bei Adresse 0 anfragen —
     * KEIN vorheriger 8-Byte-Probe-Aufruf mehr. Der ist laut USB-
     * Spezifikation eigentlich erlaubt und wird von echter Hardware
     * fast immer klaglos unterstuetzt, aber der allererste Test
     * dieses Treibers (QEMUs virtuelle usb-mouse) hat ihn mit einem
     * Stall abgelehnt — das Setup-Paket selbst wurde akzeptiert, nur
     * die anschliessende 8-Byte-Datenanfrage nicht. Max-Paketgroesse
     * fuer diesen allerersten Aufruf: 8 (Low-Speed hat laut
     * Spezifikation IMMER genau 8, Full-Speed mindestens 8 — sicherer
     * Standardwert, bis wir den echten Wert aus der Antwort kennen).
     * Hier reichen die ersten 8 Byte (liefern bMaxPacketSize0 an
     * Byte-Offset 7) — der volle Descriptor wird gleich unter der
     * neuen Adresse ohnehin nochmal gelesen. */
    setup_paket_bauen(setup, 0x80, USB_REQ_GET_DESCRIPTOR,
                      (uint16_t)(USB_DESC_DEVICE << 8), 0, 8);
    seriell_setup_paket("[usb] Setup-Paket (GET_DESCRIPTOR Device): ", setup);
    int n = hc->control_transfer(0, 8, setup, puffer8, 8, 1, lowspeed);
    if (n < 8) {
        serial_debug_print("[usb] Device-Descriptor (Adresse 0) unvollstaendig.\n");
        return;
    }
    uint8_t max_paket0 = puffer8[7];
    if (max_paket0 == 0) max_paket0 = 8;

    /* 2. Adresse vergeben. */
    uint8_t neue_adresse = adresse_frei_finden();
    setup_paket_bauen(setup, 0x00, USB_REQ_SET_ADDRESS, neue_adresse, 0, 0);
    n = hc->control_transfer(0, max_paket0, setup, 0, 0, 0, lowspeed);
    if (n < 0) {
        serial_debug_print("[usb] SET_ADDRESS fehlgeschlagen.\n");
        return;
    }
    adr_belegt[neue_adresse] = 1;
    busy_delay(1000000);   /* Erholzeit nach SET_ADDRESS, siehe Spezifikation */

    int hc_slot_intern = hc->hc_slot_lesen ? hc->hc_slot_lesen(neue_adresse) : 0;

    /* Ab hier identisch fuer Root-Port- und Hub-Geraete. */
    usb_geraet_enumerieren_bei_adresse(neue_adresse, max_paket0, lowspeed, highspeed,
                                       hc_slot_intern, 0 /* route_string */,
                                       0 /* route_tiefe */, port);
}

void usb_init(void) {
    geraete_anzahl = 0;
    naechste_adresse = 1;
    for (int i = 0; i < 128; i++) adr_belegt[i] = 0;
    letzte_diagnose_anzahl_ports = 0;
    letzte_diagnose_verbunden_maske = 0;
    letzte_diagnose_nach_reset_maske = 0;
    letzte_diagnose_enumeriert_versucht_maske = 0;
    letzte_diagnose_enumeriert_erfolg_maske = 0;

    if (!hc) {
        serial_debug_print("[usb] Kein Host-Controller registriert.\n");
        return;
    }

    int anzahl_ports = hc->port_anzahl();
    letzte_diagnose_anzahl_ports = anzahl_ports;
    /* Alle Root-Ports durchgehen -- bei mehreren xHCI-Controllern (siehe
     * xhci.c) sind das die durchnummerierten Ports ALLER Controller,
     * also deutlich mehr als 32. Die Diagnose-Masken decken nur die
     * ersten 32 ab. */
    for (int port = 0; port < anzahl_ports; port++) {
        if (!hc->port_verbunden(port)) continue;
        if (port < 32) letzte_diagnose_verbunden_maske |= (1u << port);

        /* USB-2.0-Spezifikation, Abschnitt 7.1.7.3: nach der ERSTEN
         * Erkennung einer Verbindung soll die Software 100ms warten
         * ("Debounce Interval"), bevor sie den Port zuruecksetzt — das
         * gibt der Verbindung Zeit, sich elektrisch/mechanisch zu
         * stabilisieren. Fehlte bisher komplett; auf echter Hardware
         * (wo eine Verbindung tatsaechlich prellen/nachschwingen kann,
         * anders als in QEMUs verzoegerungsfreier Emulation) koennte
         * ein zu frueher Reset genau die Art von Fehler erzeugen, die
         * wir gerade jagen. */
        timer_busy_delay_ms(100);

        hc->port_reset(port);
        if (!hc->port_verbunden(port)) continue;   /* nach Reset nochmal pruefen */
        if (port < 32) letzte_diagnose_nach_reset_maske |= (1u << port);

        if (port < 32) letzte_diagnose_enumeriert_versucht_maske |= (1u << port);
        int vorher = geraete_anzahl;
        usb_geraet_enumerieren(port);
        if (geraete_anzahl > vorher) {
            if (port < 32) letzte_diagnose_enumeriert_erfolg_maske |= (1u << port);
        }
    }

    /* Hot-Plug-Ausgangszustand: was jetzt steckt, gilt als behandelt. */
    for (int port = 0; port < anzahl_ports && port < HP_MAX_ROOT; port++) {
        hp_root_stand[port] = hc->port_verbunden(port) ? 1 : 0;
        hp_root_zaehler[port] = 0;
    }
    hp_aktiv = 1;
    hp_naechster = timer_get_ticks() + 100;
}


/* ═══ Hot-Plug ═══
 *
 * Abgefragt wird der aktuelle Zustand (kein Ereignis-/Interruptpfad): alle ~250 ms je Root-Port
 * "verbunden?" und je Hub-Port GET_STATUS. Eine Aenderung gilt erst, wenn sie bei zwei
 * aufeinanderfolgenden Abfragen gleich ist (Entprellen). Ein Geraet, dessen Einrichtung
 * fehlschlaegt, wird nicht endlos neu versucht - erst nach Abziehen und erneutem Einstecken. */


int usb_geraet_index(const struct usb_geraet* g) {
    if (!g) return -1;
    long d = g - geraete;
    if (d < 0 || d >= geraete_anzahl) return -1;
    return (int)d;
}

/* Wird von usb_hub.c gebraucht, hier nur die Dummy-Version fuer die Hub-Zustaende (siehe usb_hub.c) */

static void hub_stand_zuruecksetzen(struct usb_geraet* g) {
    int i = usb_geraet_index(g);
    if (i >= 0) usb_hub_stand_loeschen(i);
}

static void geraet_wegraeumen(struct usb_geraet* g) {
    if (!g || g->adresse == 0) return;
    uint8_t adr = g->adresse;
    if (g->interface_klasse == 0x08) usb_msc_geraet_entfernt(g);
    if (g->interface_klasse == 0x07) usb_drucker_geraet_entfernt(g);
    usb_net_geraet_entfernt(g);
    usb_seriell_geraet_entfernt(g);
    bt_hci_geraet_entfernt(g);
    usb_audio_geraet_entfernt(g);
    usb_mikro_entfernt(g);
    uvc_geraet_entfernt(g);
    if (g->interface_klasse == 0x03) usb_hid_slot_freigeben(usb_geraet_index(g));
    if (hc && hc->geraet_entfernen) hc->geraet_entfernen(adr);
    adr_belegt[adr] = 0;
    int idx = usb_geraet_index(g);
    if (idx >= 0) usb_hub_stand_loeschen(idx);
    g->adresse = 0;
    g->interface_klasse = 0xFF;
    g->interrupt_ep_eingerichtet = 0;
    g->bulk_eps_eingerichtet = 0;
    g->hub_ports = 0;
    serial_debug_print("[usb] Geraet entfernt (abgezogen).\n");
}

/* g und alles dahinter (Hub-Kinder, rekursiv ueber den Route String) */
void usb_geraet_abziehen(struct usb_geraet* g) {
    if (!g || g->adresse == 0) return;
    uint32_t maske = (g->route_tiefe >= 8) ? 0xFFFFFFFFu : ((1u << (4 * g->route_tiefe)) - 1u);
    for (int i = 0; i < geraete_anzahl; i++) {
        struct usb_geraet* d = &geraete[i];
        if (d == g || d->adresse == 0) continue;
        if (d->root_hub_port == g->root_hub_port && d->route_tiefe > g->route_tiefe &&
            (d->route_string & maske) == g->route_string) {
            geraet_wegraeumen(d);
        }
    }
    geraet_wegraeumen(g);
}

static int root_port_geraete_abziehen(int port) {
    int n = 0;
    for (int i = 0; i < geraete_anzahl; i++) {
        struct usb_geraet* d = &geraete[i];
        if (d->adresse != 0 && d->root_hub_port == port) { geraet_wegraeumen(d); n++; }
    }
    return n;
}

/* ─── Diagnose (Nov 2026) ─── */
static uint32_t hp_n_ein = 0, hp_n_aus = 0, hp_n_ohne_geraet = 0, hp_n_wach = 0;
static uint64_t hp_letzte_abfrage = 0;
static uint64_t hp_log_faellig = 0;      /* timer-Ticks; 0 = nichts zu schreiben */
static char hp_log_anlass[48] = "";

static int dz(char* b, int p, int max, uint64_t v) {
    char r[24]; int n = 0; if (!v) r[n++] = '0';
    while (v && n < 23) { r[n++] = (char)('0' + v % 10); v /= 10; }
    while (n && p < max - 1) b[p++] = r[--n];
    b[p] = 0; return p;
}
static int dt(char* b, int p, int max, const char* s) { while (*s && p < max - 1) b[p++] = *s++; b[p] = 0; return p; }
static int dh(char* b, int p, int max, uint32_t v, int stellen) {
    static const char hx[] = "0123456789ABCDEF";
    for (int i = stellen - 1; i >= 0 && p < max - 1; i--) b[p++] = hx[(v >> (4 * i)) & 15];
    b[p] = 0; return p;
}

void usb_zustand_zeilen(void (*zeile)(const char*)) {
    char b[160]; int p;
    if (!hc) { zeile("USB: kein Host-Controller aktiv."); return; }
    int ports = hc->port_anzahl();
    p = dt(b, 0, sizeof b, "USB: "); p = dt(b, p, sizeof b, usb_hc_ist_xhci() ? "xHCI" : "anderer Controller");
    p = dt(b, p, sizeof b, ", Root-Ports "); p = dz(b, p, sizeof b, (uint64_t)ports);
    p = dt(b, p, sizeof b, ", Hot-Plug "); p = dt(b, p, sizeof b, hp_aktiv ? "an" : "AUS");
    p = dt(b, p, sizeof b, ", letzte Abfrage vor ");
    p = dz(b, p, sizeof b, hp_letzte_abfrage ? (timer_get_ticks() - hp_letzte_abfrage) * 10ULL : 0); dt(b, p, sizeof b, " ms");
    zeile(b);
    p = dt(b, 0, sizeof b, "Erkannt: eingesteckt "); p = dz(b, p, sizeof b, hp_n_ein);
    p = dt(b, p, sizeof b, ", abgezogen "); p = dz(b, p, sizeof b, hp_n_aus);
    p = dt(b, p, sizeof b, ", eingesteckt aber kein Geraet eingerichtet "); p = dz(b, p, sizeof b, hp_n_ohne_geraet);
    p = dt(b, p, sizeof b, ", Aufwachen "); dz(b, p, sizeof b, hp_n_wach);
    zeile(b);
    int belegt = 0; for (int i = 0; i < geraete_anzahl; i++) if (geraete[i].adresse) belegt++;
    p = dt(b, 0, sizeof b, "Geraeteliste: "); p = dz(b, p, sizeof b, (uint64_t)belegt);
    p = dt(b, p, sizeof b, " von "); p = dz(b, p, sizeof b, USB_MAX_GERAETE); dt(b, p, sizeof b, " Plaetzen belegt");
    zeile(b);
    for (int port = 0; port < ports && port < HP_MAX_ROOT; port++) {
        int v = hc->port_verbunden(port) ? 1 : 0;
        int hat = 0;
        for (int i = 0; i < geraete_anzahl; i++) if (geraete[i].adresse && geraete[i].root_hub_port == port) hat = 1;
        if (!v && !hat && !hp_root_stand[port]) continue;
        p = dt(b, 0, sizeof b, "Port "); p = dz(b, p, sizeof b, (uint64_t)port);
        p = dt(b, p, sizeof b, v ? ": verbunden" : ": leer");
        p = dt(b, p, sizeof b, hp_root_stand[port] ? ", gilt als behandelt" : ", noch nicht behandelt");
        if (usb_hc_ist_xhci()) { extern uint32_t xhci_port_status_roh(int); p = dt(b, p, sizeof b, ", PORTSC "); dh(b, p, sizeof b, xhci_port_status_roh(port), 8); }
        zeile(b);
        for (int i = 0; i < geraete_anzahl; i++) {
            struct usb_geraet* g = &geraete[i];
            if (!g->adresse || g->root_hub_port != port) continue;
            p = dt(b, 0, sizeof b, "   Adresse "); p = dz(b, p, sizeof b, g->adresse);
            p = dt(b, p, sizeof b, " "); p = dh(b, p, sizeof b, g->dev_desc.idVendor, 4); p = dt(b, p, sizeof b, ":"); p = dh(b, p, sizeof b, g->dev_desc.idProduct, 4);
            p = dt(b, p, sizeof b, " Klasse "); p = dh(b, p, sizeof b, g->interface_klasse, 2); p = dt(b, p, sizeof b, "/"); p = dh(b, p, sizeof b, g->interface_protokoll, 2);
            if (g->interface_klasse == 0x03) {
                p = dt(b, p, sizeof b, g->interface_protokoll == 1 ? " (Tastatur" : g->interface_protokoll == 2 ? " (Maus" : " (HID");
                p = dt(b, p, sizeof b, g->interrupt_ep_eingerichtet ? ", Endpunkt eingerichtet, Eingaben " : ", Endpunkt NICHT eingerichtet, Eingaben ");
                p = dz(b, p, sizeof b, g->berichte); p = dt(b, p, sizeof b, ")");
            }
            if (g->hub_ports) { p = dt(b, p, sizeof b, " (Hub, "); p = dz(b, p, sizeof b, g->hub_ports); p = dt(b, p, sizeof b, " Ports)"); }
            if (g->route_tiefe) { p = dt(b, p, sizeof b, " hinter Hub, Tiefe "); p = dz(b, p, sizeof b, (uint64_t)g->route_tiefe); }
            zeile(b);
        }
    }
}

static int hp_fd = -1;
static void hp_log_zeile(const char* z) {
    if (hp_fd < 0) return;
    vfs_write(hp_fd, z, strlen(z));
    vfs_write(hp_fd, "\r\n", 2);
}
/* Ein schon geplanter spaeterer Termin (z.B. 20 s nach dem Aufwachen) wird nicht vorgezogen: die Neu-Einrichtungen
 * direkt nach dem Aufwachen sollen im selben Protokoll stehen. Der erste Anlass bleibt im Kopf stehen. */
static void hp_log_planen(const char* anlass, uint64_t verzoegerung_ticks) {
    uint64_t t = timer_get_ticks() + verzoegerung_ticks;
    if (!hp_log_faellig) {
        int i = 0; while (anlass[i] && i < (int)sizeof hp_log_anlass - 1) { hp_log_anlass[i] = anlass[i]; i++; } hp_log_anlass[i] = 0;
    }
    if (t > hp_log_faellig) hp_log_faellig = t;
}
static void hp_log_schreiben(void) {
    const char* pfad = "C:\\WIN95OS\\USB.log";
    if (vfs_exists(pfad)) vfs_delete(pfad);
    if (vfs_create(pfad) != 0) return;
    hp_fd = vfs_open(pfad);
    if (hp_fd < 0) return;
    char k[96]; int p = dt(k, 0, sizeof k, "Win95OS USB-Zustand, Anlass: "); p = dt(k, p, sizeof k, hp_log_anlass);
    p = dt(k, p, sizeof k, ", Laufzeit "); p = dz(k, p, sizeof k, timer_get_ticks() / 100ULL); dt(k, p, sizeof k, " s");
    hp_log_zeile(k);
    usb_zustand_zeilen(hp_log_zeile);
    vfs_close(hp_fd);
    hp_fd = -1;
}

int usb_hotplug_tick(void) {
    if (hp_log_faellig && timer_get_ticks() >= hp_log_faellig) { hp_log_faellig = 0; hp_log_schreiben(); }
    if (!hp_aktiv || !hc) return 0;
    uint64_t jetzt = timer_get_ticks();
    if (jetzt < hp_naechster) return 0;
    hp_naechster = jetzt + 25;   /* 100 Hz -> 250 ms */
    hp_letzte_abfrage = jetzt;

    int geaendert = 0;
    int ports = hc->port_anzahl();
    if (ports > HP_MAX_ROOT) ports = HP_MAX_ROOT;
    for (int port = 0; port < ports; port++) {
        int v = hc->port_verbunden(port) ? 1 : 0;
        if (v == hp_root_stand[port]) { hp_root_zaehler[port] = 0; continue; }
        if (++hp_root_zaehler[port] < 2) continue;   /* noch nicht stabil */
        hp_root_zaehler[port] = 0;
        hp_root_stand[port] = (uint8_t)v;
        geaendert = 1;
        if (!v) {
            serial_debug_print("[usb] Hot-Plug: Root-Port leer, raeume Geraete weg.\n");
            root_port_geraete_abziehen(port);
            hp_n_aus++;
            hp_log_planen("Geraet abgezogen", 300);
        } else {
            serial_debug_print("[usb] Hot-Plug: Geraet an Root-Port, richte ein...\n");
            timer_busy_delay_ms(100);   /* Entprellzeit nach USB 2.0, 7.1.7.3 */
            hc->port_reset(port);
            int vorher = 0; for (int i = 0; i < geraete_anzahl; i++) if (geraete[i].adresse) vorher++;
            if (hc->port_verbunden(port)) usb_geraet_enumerieren(port);
            int nachher = 0; for (int i = 0; i < geraete_anzahl; i++) if (geraete[i].adresse) nachher++;
            hp_n_ein++;
            if (nachher <= vorher) hp_n_ohne_geraet++;
            hp_log_planen("Geraet eingesteckt", 300);
        }
    }

    /* Hubs (Liste kann sich beim Einrichten aendern - Index statt Zeiger, Anzahl jedes Mal neu lesen) */
    for (int i = 0; i < geraete_anzahl; i++) {
        struct usb_geraet* h = &geraete[i];
        if (h->adresse != 0 && h->hub_ports > 0) {
            if (usb_hub_poll(h)) geaendert = 1;
        }
    }
    return geaendert;
}

/* ─── Ruhezustand (S3, siehe s3.c) ─────────────────────────────────────────────
 * Vor dem Schlafen werden ALLE USB-Geraete wie abgezogen behandelt (Klassentreiber raeumen auf,
 * Massenspeicher werden ausgehaengt, der Controller gibt seine Slots frei). Nach dem Aufwachen wird
 * der Controller neu aufgesetzt (xhci_s3_wecken/ehci_s3_wecken) und die Root-Ports gelten als
 * "neu eingesteckt": usb_hotplug_tick() enumeriert alles wieder. Dadurch gibt es genau einen
 * Pfad fuer Geraete -- denselben wie beim Einstecken im Betrieb. */
void usb_s3_ruhen(void) {
    for (int i = 0; i < geraete_anzahl; i++) {
        if (geraete[i].adresse != 0) usb_geraet_abziehen(&geraete[i]);
    }
}

void usb_s3_neu_erkennen(void) {
    for (int p = 0; p < HP_MAX_ROOT; p++) { hp_root_stand[p] = 0; hp_root_zaehler[p] = 0; }
    hp_naechster = timer_get_ticks() + 10;
    hp_n_wach++;
    hp_log_planen("Aufwachen aus dem Standby (20 s danach)", 2000);
}
