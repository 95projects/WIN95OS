/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef ATA_H
#define ATA_H

#include <stdint.h>

/*
 * ATA PIO Modus Treiber
 *
 * Kommuniziert mit IDE/ATA-Festplatten über Port I/O.
 * PIO (Programmed I/O) ist langsam aber einfach — kein DMA nötig.
 *
 * Unterstützt:
 * - Erkennung von ATA-Geräten (Primary/Secondary, Master/Slave)
 * - LBA28 Adressierung (bis 128 GB)
 * - Sektorweises Lesen und Schreiben (512 Bytes pro Sektor)
 *
 * Ports:
 *   Primary:   0x1F0 - 0x1F7 (Data, Error, Count, LBA, Drive, Status/Command)
 *   Secondary: 0x170 - 0x177
 *   Control:   0x3F6 / 0x376
 */

#define ATA_SECTOR_SIZE 512

/* Laufwerks-ID */
#define ATA_PRIMARY_MASTER   0
#define ATA_PRIMARY_SLAVE    1
#define ATA_SECONDARY_MASTER 2
#define ATA_SECONDARY_SLAVE  3

/* Ab hier (4+) sind es keine echten ATA-Laufwerke mehr — ata_*_sectors()
 * reicht diese Nummern automatisch weiter: 4-7 an ahci.c, 8-11 an
 * usb_msc.c, 12-15 an nvme.c, 16+ an eigene Blockgeraete-Treiber
 * (Phase 8.6, siehe treiber_laden.c und AHCI_DRIVE_BASIS/
 * USB_MSC_DRIVE_BASIS/NVME_DRIVE_BASIS/TREIBER_BLOCK_DRIVE_BASIS).
 * fat32.c/vfs.c merken den Unterschied nicht. */

struct ata_device {
    uint16_t io_base;       /* 0x1F0 oder 0x170 */
    uint16_t ctrl_base;     /* 0x3F6 oder 0x376 */
    uint8_t  slave;         /* 0 = Master, 1 = Slave */
    uint8_t  present;       /* Gerät erkannt? */
    uint64_t sectors;       /* Gesamtzahl Sektoren */
    char     model[41];     /* Modell-String */
};

void ata_init(void);

/* Ist ein Laufwerk vorhanden? */
int ata_device_present(int drive);

/* Sektoren lesen: lba = Start-Sektor, count = Anzahl, buf = Ziel-Buffer */
int ata_read_sectors(int drive, uint64_t lba, uint32_t count, void* buf);   /* LBA 64 Bit (Nov 2026): Platten ueber 2 TB */

/* Sektoren schreiben */
int ata_write_sectors(int drive, uint64_t lba, uint32_t count, const void* buf);

/* Ohne Geraeteverschluesselung (nur geraetekrypto.c): rohe Sektoren */
#include "trim.h"
int ata_trim_unterstuetzt(int drive);
int ata_trim(int drive, const struct trim_bereich* r, int n);   /* 512-Byte-Einheiten; 0 ok, -1 Fehler, -2 nicht unterstuetzt */
int ata_read_sectors_roh(int drive, uint64_t lba, uint32_t count, void* buf);
int ata_write_sectors_roh(int drive, uint64_t lba, uint32_t count, const void* buf);

/* Device-Info holen */
struct ata_device* ata_get_device(int drive);

#endif /* ATA_H */
