/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef AHCI_H
#define AHCI_H

#include <stdint.h>

/*
 * AHCI-Treiber (Phase 8c, Plan-Abschnitt 18.3) — SATA-Festplatten/SSDs
 * ueber MMIO statt der alten ATA-PIO-Portschnittstelle.
 *
 * Register-Layout und Command-List/FIS-Mechanismus folgen der
 * offiziellen AHCI-Spezifikation (Intel) — stabiler
 * Industriestandard, wie schon bei xHCI/UHCI aus Fachwissen
 * umgesetzt statt nachgeschlagen.
 *
 * Bewusste Vereinfachungen (siehe Kommentare in ahci.c fuer Details):
 * - Nur Command-Slot 0 wird benutzt — ein Kommando nach dem anderen,
 *   kein NCQ (Native Command Queuing). Reicht fuer FAT32, das ohnehin
 *   sequenziell ueber vfs_lock() serialisiert.
 * - Polling statt Interrupt (MSI/MSI-X/Legacy-IRQ) — dasselbe Muster
 *   wie UHCI und xHCI in diesem Projekt.
 * - Nur SATA-Festplatten/SSDs (PxSIG 0x00000101). SATAPI (CD/DVD,
 *   Signatur 0xEB140101) wird erkannt, aber nicht bedient.
 * - 48-Bit-LBA (READ/WRITE DMA EXT) fuer Platten ueber 128 GB.
 */

#define AHCI_MAX_LAUFWERKE 4   /* mehr braucht kein Consumer-Board in der Praxis */
#define AHCI_DRIVE_BASIS   4   /* ata.c leitet Nummern ab hier hierher weiter
                                * (0-3 bleibt echtes ATA-PIO, siehe ata.h) */

void ahci_init(void);

int ahci_device_present(int drive);
int ahci_read_sectors(int drive, uint64_t lba, uint32_t count, void* buf);
int ahci_write_sectors(int drive, uint64_t lba, uint32_t count, const void* buf);
uint64_t ahci_sektor_anzahl(int drive);

/* Ruhezustand (S3) */
#include "trim.h"
int ahci_trim_unterstuetzt(int drive);
int ahci_trim(int drive, const struct trim_bereich* r, int n);   /* echte Sektoren; 0 ok, -1 Fehler, -2 kein TRIM */
void ahci_s3_ruhen(void);
void ahci_s3_wecken(void);

#endif /* AHCI_H */
