/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef USB_NET_H
#define USB_NET_H

#include "usb.h"

/*
 * USB-Netzwerkadapter (Klassentreiber, haengt sich in den USB-Kern ein).
 *
 * Unterstuetzt wird CDC-ECM (USB-Klasse 0x02, Subklasse 0x06) - das sprechen viele USB-Ethernet-Adapter
 * (u.a. Realtek RTL8153 in seiner zweiten Konfiguration) und Handys im Tethering-Modus "Ethernet".
 * Hat ein Geraet mehrere Konfigurationen, wird die mit ECM gesucht und gewaehlt.
 * Seit Dez 2026 zusaetzlich ASIX AX88772/A/B (herstellereigen, usb_ax.h; ungetestet auf echter Hardware).
 * RTL8152 ohne ECM-Konfiguration: herstellereigener Modus (usb_rtl8152.c, ungetestet auf echter Hardware).
 * NICHT unterstuetzt: RTL8153 nur im herstellereigenen Modus (er laeuft ueber seine ECM-Konfiguration), AX88178/AX88179.
 *
 * Empfang ueber den nicht blockierenden Bulk-IN-Empfang der Host-Controller (bulk_in_starten/_ergebnis),
 * Senden blockierend. Die Karte meldet sich als netdev an und verschwindet beim Abziehen wieder.
 */

/* Fuer jedes enumerierte Geraet ausser HID/Speicher/Hub/Drucker aufgerufen. Rueckgabe 1 = uebernommen. */
int  usb_net_geraet_pruefen(struct usb_geraet* g);
/* 1 = USB-Netzwerkkarten ignorieren (Offline-Modus des Bootmanagers). */
void usb_net_abschalten(int aus);
void usb_net_geraet_entfernt(struct usb_geraet* g);

#endif
