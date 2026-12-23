/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef OHCI_H
#define OHCI_H

#include <stdint.h>
#include "usb.h"

/*
 * OHCI-Treiber (USB 1.1, Full-/Low-Speed; PCI 0C/03/10).
 *
 * Bedient alle gefundenen OHCI-Controller als EINEN usb_hc_ops-Satz mit durchnummerierten Root-Ports.
 * Kann Control-, Bulk- und Interrupt-Transfers (Tastaturen, Mäuse, Sticks, Hubs) und Hot-Plug-Aufräumen.
 * Auf Boards mit EHCI + OHCI-Companion bedient er die Full-/Low-Speed-Geräte, die EHCI abgibt.
 */
int ohci_init(void);
int ohci_controller_anzahl(void);

extern const struct usb_hc_ops ohci_ops;

#endif
