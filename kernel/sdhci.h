/* SPDX-License-Identifier: MPL-2.0
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef SDHCI_H
#define SDHCI_H

#include <stdint.h>

/*
 * SD-Kartenleser am PCI-Bus (SDHCI, PCI-Klasse 08/05) — die eingebauten
 * Leser vieler Laptops (Ricoh, O2Micro, Realtek-PCI, Intel/AMD-Chipsaetze,
 * Genesys, JMicron ...), soweit sie dem SD-Host-Controller-Standard folgen.
 *
 * Unterstuetzt: SD/SDHC/SDXC im Standardtakt (bis 25 MHz, 3,3 V, 4 Bit),
 * PIO-Transfer (kein DMA), Einlegen/Entnehmen im Betrieb.
 * Nicht unterstuetzt: MMC/eMMC, UHS-Modi (1,8 V), SDIO, DMA, Leser
 * hinter proprietaeren Bruecken (z.B. Realtek RTS5xxx, die kein SDHCI sprechen).
 *
 * Laufwerksnummern 32..35 (siehe ata.c).
 */
#define SD_DRIVE_BASIS 32
#define SD_MAX_LAUFWERKE 4

void sdhci_init(void);
void sdhci_tick(void);   /* aus der Hauptschleife: Karte eingelegt/entfernt? */

int  sdhci_device_present(int drive);
int  sdhci_read_sectors(int drive, uint32_t lba, uint32_t count, void* buf);
int  sdhci_write_sectors(int drive, uint32_t lba, uint32_t count, const void* buf);

#endif
