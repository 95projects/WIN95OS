/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef USB_MUX_H
#define USB_MUX_H

#include "usb.h"

/*
 * USB-Controller-Multiplexer.
 *
 * Der USB-Kern (usb.c) kennt genau EINEN usb_hc_ops-Satz. Auf Rechnern mit mehreren Controller-Arten
 * (z.B. xHCI + EHCI) werden die Arten hier zu einem Satz zusammengefasst:
 *  - Root-Ports werden durchnummeriert (erst xHCI, dann EHCI, ...),
 *  - Anfragen mit USB-Adresse gehen an den Controller, der diese Adresse vergeben hat,
 *  - Anfragen an Adresse 0 (Enumeration) gehen an den Controller des zuletzt zurueckgesetzten Ports.
 *
 * Mit nur einer Controller-Art wird der Multiplexer NICHT benutzt (der Satz wird direkt registriert) -
 * der bewaehrte xHCI-Weg bleibt dadurch unveraendert.
 */
void usb_mux_hinzufuegen(const struct usb_hc_ops* ops);
int  usb_mux_anzahl(void);
extern const struct usb_hc_ops usb_mux_ops;

#endif
