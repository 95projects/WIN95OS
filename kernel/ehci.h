/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef EHCI_H
#define EHCI_H

#include <stdint.h>
#include "usb.h"

/*
 * EHCI-Treiber (USB 2.0, High-Speed).
 *
 * Bedient alle gefundenen EHCI-Controller (PCI 0C/03/20) als EINEN usb_hc_ops-Satz mit durchnummerierten
 * Ports. Kann: Control-, Bulk- und Interrupt-Transfers (Sticks, Hubs, HID hinter High-Speed-Hubs inkl.
 * Transaction Translator), Hot-Plug-Aufraeumen.
 *
 * GRENZE (ehrlich): Geraete mit Full-/Low-Speed direkt an einem Root-Port gehoeren per Spezifikation dem
 * Companion-Controller (UHCI/OHCI). Der EHCI-Treiber uebergibt sie dorthin; ob sie benutzbar sind, haengt
 * vom Treiber fuer diesen Companion-Controller ab (OHCI: siehe ohci.c, UHCI: nur Control-Transfers).
 */

/* Startet alle EHCI-Controller. Rueckgabe: Anzahl gestarteter Controller (0 = keiner). */
int ehci_init(void);
int ehci_controller_anzahl(void);

/* Diagnose fuer die Statuszeile im Geraete-Manager: Beschreibung des i-ten Controllers. */
const char* ehci_info(int i);

extern const struct usb_hc_ops ehci_ops;

/* Ruhezustand (S3) */
void ehci_s3_wecken(void);

#endif
