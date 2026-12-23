/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef WOFF2_H
#define WOFF2_H
#include <stdint.h>
/* WOFF2 (W3C) -> sfnt. Brotli-Strom entpacken, glyf/loca/hmtx aus der transformierten Darstellung zurueckbauen.
 * Rueckgabe: kmalloc-Puffer mit der sfnt-Datei (Aufrufer gibt frei) oder 0 bei Fehler. Schriftsammlungen (ttcf) werden abgelehnt. */
uint8_t* woff2_entpacken(const uint8_t* w, uint32_t n, uint32_t* out_n);
#endif
