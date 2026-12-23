/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef E1000_H
#define E1000_H

/*
 * Intel e1000 (Phase 8b, Plan-Abschnitt 11) — "in QEMU UND auf
 * echter Hardware verbreitet". Zweite unterstuetzte Netzwerkkarte
 * neben RTL8139 (die bleibt der QEMU-Testweg, siehe Makefile
 * test-net); e1000 ist der Weg fuer echte Hardware.
 *
 * Registerlayout: MMIO statt I/O-Ports (anders als RTL8139), Legacy-
 * Deskriptor-Ringe (16 Byte pro RX-/TX-Deskriptor) statt der neueren
 * Extended-/Advanced-Descriptor-Formate — bewusste Einschraenkung,
 * siehe e1000.c fuer die Geraete-ID-Liste, die dieser Treiber
 * tatsaechlich abdeckt (klassische e1000-Chips plus, seit dem
 * I219-Zweig, die PCH-integrierten Intel I219-LM/-V; 82574/I217 bleiben
 * bewusst ausgeschlossen). Der I219-Pfad ist in QEMU NICHT testbar
 * (QEMU emuliert nur den 82574L) und wird ueber die Diagnosezeilen
 * (e1000_diagnose_zeile) auf echter Hardware nachgezogen.
 */

int e1000_init(void);
void e1000_s3_wecken(void);   /* Ruhezustand: Karten neu aufsetzen */

/* Diagnosezeile n (0..3) fuer den Netzwerk-Dialog. 1 = Zeile geschrieben, 0 = keine. */
int e1000_diagnose_zeile(int n, char* buf, int max);

#endif /* E1000_H */
