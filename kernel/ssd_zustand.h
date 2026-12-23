/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef SSD_ZUSTAND_H
#define SSD_ZUSTAND_H

#include <stdint.h>
#include "nvme.h"

/*
 * Win95OS - Gesundheit der NVMe-SSDs (SMART / Health Log 02h), Nov 2026
 *
 * ~15 s nach dem Start und danach alle 10 Minuten wird das Gesundheitsprotokoll jeder
 * NVMe-SSD gelesen (nvme_gesundheit_lesen). Ergebnis:
 *  - Geraete-Manager > Laufwerke: "NVMe-SSD: in Ordnung, 34 C, 3% abgenutzt" (erste SSD)
 *  - Hardware.log und Shell-Befehl "ssdzustand": alle Werte
 *  - Meldefenster, sobald die SSD eine kritische Warnung neu setzt (Reserve unter
 *    Schwelle, zu warm, Zuverlaessigkeit gesunken, nur noch lesbar ...) oder 100 %
 *    Abnutzung erreicht - je Warnung einmal, mit Fakten statt Ratschlaegen.
 */

void ssd_zustand_tick(void);
int  ssd_zustand_get(int nr, const struct nvme_gesundheit** g);   /* nr 0..3; 1 = Werte da */
void ssd_zustand_zeilen(int nr, void (*zeile)(const char*));     /* Klartext, Zeile fuer Zeile */
const char* ssd_warnung_text(uint8_t warnbits);

#endif
