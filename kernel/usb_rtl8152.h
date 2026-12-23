/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef USB_RTL8152_H
#define USB_RTL8152_H
/* RTL8152 im herstellereigenen Modus (usb_rtl8152.c); eingebunden von usb_net.c, wenn es keine CDC-ECM-Konfiguration gibt */
#include "usb.h"

#define RTL8152_RX_GROESSE 16384

int  rtl8152_geraet_bekannt(uint16_t vid, uint16_t pid);
int  rtl8152_einrichten(struct usb_geraet* g, uint8_t mac[6]);
int  rtl8152_verbindung(struct usb_geraet* g);          /* 1 = Kabel verbunden, 0 = nicht, -1 = Lesefehler */
void rtl8152_nach_link(struct usb_geraet* g);
int  rtl8152_rx_weiter(const uint8_t* b, int len, int* pos, int* start, int* laenge);
void rtl8152_tx_kopf(uint8_t* p, uint16_t len);
#endif
