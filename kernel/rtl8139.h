/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef RTL8139_H
#define RTL8139_H

/*
 * RTL8139 (Phase 8b, Plan-Abschnitt 11) — erste unterstuetzte
 * Netzwerkkarte: "sehr gut dokumentiert, in QEMU, einfacher
 * Ringpuffer". PCI Vendor 0x10EC, Device 0x8139.
 *
 * QEMU-Testtarget: -device rtl8139,netdev=net0
 */

/* Sucht per PCI nach allen RTL8139-Karten und registriert jede
 * gefundene bei netdev.c. Gibt die Anzahl gefundener Karten zurueck. */
int rtl8139_init(void);
void rtl8139_s3_wecken(void);

#endif /* RTL8139_H */
