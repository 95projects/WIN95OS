/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef RTSX_H
#define RTSX_H

#include <stdint.h>

/*
 * Realtek-PCIe-Kartenleser (RTS5xxx / RTL84xx): sehr haeufig in Laptops, spricht NICHT SDHCI (siehe sdhci.h),
 * sondern hat einen eigenen Befehlspuffer (Registerzugriffe ueber einen Kommando-Ring) und eigene DMA-Tabellen.
 *
 * Stand: SD/SDHC/SDXC im Standardtakt (25 MHz, 3,3 V, 4 Bit), DMA, Einlegen/Entnehmen im Betrieb.
 * Chips: RTS5227 (10EC:5227) und RTS522A (10EC:522A). Weitere Realtek-Leser werden im Geraete-Manager gemeldet,
 * aber noch nicht angesprochen. Nicht unterstuetzt: UHS-Modi, MMC, Memory Stick, Ueberstrom-Schutz-Einstellungen.
 *
 * Laufwerksnummern 36..37 (siehe ata.c).
 */
#define RTSX_DRIVE_BASIS 36
#define RTSX_MAX_LAUFWERKE 2

void rtsx_init(void);
void rtsx_tick(void);   /* aus der Hauptschleife: Karte eingelegt/entfernt? */

int  rtsx_device_present(int drive);
int  rtsx_read_sectors(int drive, uint32_t lba, uint32_t count, void* buf);
int  rtsx_write_sectors(int drive, uint32_t lba, uint32_t count, const void* buf);

#endif
