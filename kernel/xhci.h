/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef XHCI_H
#define XHCI_H

#include <stdint.h>
#include "pci.h"
#include "usb.h"

/*
 * xHCI-Treiber (Phase 8a, Plan-Abschnitt 8 — "die zweite Stufe")
 *
 * Komplett anderes Programmiermodell als UHCI: MMIO statt I/O-Ports,
 * Command-/Event-/Transfer-Ringe aus TRBs (Transfer Request Blocks,
 * je 16 Byte) statt Frame-Liste/TD/QH, Geraete ueber Slots statt
 * direkter Adressierung. Bedient denselben usb_hc_ops-Satz wie UHCI
 * (siehe usb.h) — usb.c merkt den Unterschied nicht.
 *
 * Bewusste Vereinfachung: Polling statt echtem Interrupt (MSI/MSI-X/
 * Legacy-IRQ) — genau wie UHCI. Kein IRQ-Handler wird registriert,
 * Command-/Event-Ring werden direkt abgefragt. Passt zum bisherigen
 * Muster in diesem Projekt fuer beide USB-Controller.
 *
 * Bewusste Vereinfachung 2: Bis zu 3 Geraete gleichzeitig aktiv
 * (XHCI_MAX_GERAETE in xhci.c) — reicht fuer Maus + Tastatur + ein
 * weiteres Geraet, das eigentliche Ziel dieser Phase. Mehr Geraete
 * brauchen nur eine geaenderte Konstante, keinen Umbau (Array-
 * basiert). Root-Hubs mit mehr als 3 gleichzeitig genutzten Ports
 * werden entsprechend limitiert.
 */

/* Findet den ersten xHCI-Controller (PCI-Klasse 0x0C, Subklasse 0x03,
 * Prog-IF 0x30) und initialisiert ihn: BIOS-Handoff, Reset, Ringe
 * anlegen, Controller starten. Gibt 1 bei Erfolg zurueck. */
int xhci_init(void);

/* Mehr-Controller-Unterstuetzung (24.09.) — siehe xhci.c. Fuer die
 * Diagnose: Controller waehlen, danach liefern die xhci_diagnose_*()-
 * Funktionen die Werte GENAU dieses Controllers. */
int xhci_controller_anzahl(void);
void xhci_controller_waehlen(int index);
uint32_t xhci_diagnose_ccs_maske(void);
int xhci_diagnose_port_basis(void);
int xhci_diagnose_port_anzahl_lokal(void);

/* TEMPORAERE DIAGNOSE (Hardware-Test ohne serielle Konsole) — siehe
 * Kommentar bei den zugehoerigen statischen Variablen in xhci.c. */
int xhci_diagnose_kandidaten(void);
uint64_t xhci_diagnose_mmio_phys(void);
uint32_t xhci_diagnose_rtsoff(void);
int xhci_diagnose_msix_aktiviert(void);
int xhci_diagnose_power_cycle(void);

/* Auf Tastendruck ODER ~6s Timeout warten, Hinweistext davor
 * ausgeben — siehe Implementierung in xhci.c. Fuer Debug-Ausgaben,
 * die sonst vom Bildschirm rausscrollen koennten. */
void xhci_debug_pause(const char* hinweis);
extern int xhci_diagnose_modus;
void xhci_diagnose_gewaehlter_controller(uint8_t* bus, uint8_t* device, uint8_t* function,
                                         uint16_t* vendor_id, uint16_t* device_id);
uint32_t xhci_diagnose_superspeed_port_maske(void);
uint32_t xhci_diagnose_max_scratchpad(void);
uint32_t xhci_diagnose_mfindex_1(void);
uint32_t xhci_diagnose_mfindex_2(void);
uint32_t xhci_diagnose_mfindex_roh(void);
uint32_t xhci_diagnose_reg_usbcmd(void);
uint32_t xhci_diagnose_reg_usbsts(void);
uint32_t xhci_diagnose_reg_config(void);
uint32_t xhci_diagnose_reg_iman(void);
int xhci_diagnose_reset_fertig(void);
int xhci_diagnose_bios_handoff_timeout(void);
uint32_t xhci_diagnose_reset_abschluss_gesehen_maske(void);
uint32_t xhci_diagnose_reset_portsc(int port);
int xhci_diagnose_bringup_code(int port);
uint32_t xhci_diagnose_bringup_status(int port);
int xhci_diagnose_bsr_code(int port);
int xhci_diagnose_sonde_ergebnis(int port);
int xhci_diagnose_sonde_completion(int port);
uint32_t xhci_diagnose_portsc_nach_versuch(int port);

int xhci_port_anzahl(void);
uint32_t xhci_port_status_roh(int port);
int xhci_port_geraet_verbunden(int port);
int xhci_port_ist_lowspeed(int port);   /* siehe Kommentar in xhci.c —
                                          * bei xHCI eigentlich "Port-
                                          * Geschwindigkeit", hier auf
                                          * denselben Namen wie UHCI
                                          * gebracht, damit usb_hc_ops
                                          * unveraendert passt */
int xhci_port_ist_highspeed(int port);
void xhci_port_reset_und_aktivieren(int port);

int xhci_control_transfer(uint8_t adresse, uint8_t max_paketgroesse,
                          const void* setup_paket,
                          void* daten, uint16_t laenge, int richtung_in,
                          int lowspeed);

int xhci_interrupt_endpunkt_einrichten(uint8_t adresse, uint8_t ep_adresse,
                                       uint16_t max_paketgroesse, uint8_t intervall);
int xhci_interrupt_bericht_abholen(uint8_t adresse, uint8_t ep_adresse,
                                   void* puffer, uint16_t max_laenge);

/* Bulk-Endpunkte (Plan-Abschnitt 7, usb_msc.c) */
int xhci_bulk_endpunkt_einrichten(uint8_t adresse, uint8_t ep_adresse,
                                  uint16_t max_paketgroesse, int richtung_in);
int xhci_bulk_transfer(uint8_t adresse, uint8_t ep_adresse,
                       void* daten, uint32_t laenge, int richtung_in);

/* Zusaetzliche Bulk-Endpunkte mit optionalen Streams (UAS, usb_msc.c, Nov 2026).
 * Die bestehenden Bulk-Funktionen oben bleiben davon unberuehrt. */
struct xhci_sep_auftrag {
    uint8_t  ep_adresse;   /* Bit 7 = IN */
    uint16_t stream;       /* 1..7 bei Endpunkten mit Streams, sonst egal */
    void*    daten;        /* DMA-faehig, darf keine 64-KB-Grenze kreuzen */
    uint32_t laenge;       /* <= 64 KB */
    uint8_t  muss;         /* 1 = auf diesen Abschluss warten */
    /* Ergebnis: */
    uint8_t  fertig;
    uint8_t  code;         /* xHCI-Completion-Code */
    int      ergebnis;     /* Bytes, -1 = Fehler */
    uint64_t trb_phys;
};
int  xhci_streams_moeglich(uint8_t adresse);   /* nutzbare Stream-IDs je Endpunkt, 0 = keine */
int  xhci_sep_einrichten(uint8_t adresse, int n, const uint8_t* ep_adr, const uint16_t* mps,
                         const uint8_t* burst, const uint8_t* streams_wunsch, int* streams_ist);
void xhci_sep_entfernen(uint8_t adresse);
void xhci_sep_zuruecksetzen(uint8_t adresse);
int  xhci_sep_transfers(uint8_t adresse, struct xhci_sep_auftrag* a, int n, uint32_t zeitlimit_ms);

/* Hub-Unterstuetzung (Plan-Abschnitt 6, usb_hub.c) — siehe
 * usb_hc_ops-Kommentar in usb.h fuer die Parameter-Bedeutung. */
int xhci_hc_slot_lesen(uint8_t adresse);
int xhci_hub_kind_adressieren(int hub_slot_intern, int hub_port,
                              int lowspeed, int highspeed,
                              uint32_t route_string_bisher, int route_tiefe_bisher,
                              int root_hub_port,
                              int tt_noetig, int tt_hub_slot, int tt_port,
                              uint8_t neue_adresse);

extern const struct usb_hc_ops xhci_ops;

/* Ruhezustand (S3): Controller neu aufsetzen (Geraete vorher abziehen, danach Hot-Plug-Erkennung). */
int xhci_s3_wecken(void);

/* Root-Port in U3 setzen (Aufwecken durch ein USB-Geraet, aufwachen.c). 0 = ok, bus/dev/fn = PCI-Ort des Controllers. */
int xhci_port_suspendieren(int vport, int* bus, int* dev, int* fn);

#endif /* XHCI_H */
