/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef IGC_H
#define IGC_H

/*
 * Intel I225 / I226 (2,5-Gigabit, "igc") -- Netzwerkkarte fuer neuere
 * Desktop-/Mainboard-Chipsaetze. Die Register liegen im MMIO-BAR0, die
 * Deskriptorringe nutzen (anders als e1000.c) das Advanced-Format; der
 * Treiber folgt dem Linux-Referenztreiber (drivers/net/ethernet/intel/igc).
 *
 * Bewusste Einschraenkungen: eine Warteschlange je Richtung, Polling statt
 * Interrupts, keine Offloads, keine Flusskontrolle, keine Jumbo-Frames,
 * Geschwindigkeit/Duplex nur per Autonegotiation (bis 2,5 Gbit/s).
 * Nicht in QEMU testbar (QEMU emuliert keine I225/I226) -- auf echter
 * Hardware ueber die Diagnosezeilen (igc_diagnose_zeile) nachzuziehen.
 */

int igc_init(void);
void igc_s3_wecken(void);

/* Diagnosezeile n (0..3) fuer den Netzwerk-Dialog. 1 = Zeile geschrieben, 0 = keine. */
int igc_diagnose_zeile(int n, char* buf, int max);

#endif /* IGC_H */
