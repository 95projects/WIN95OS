/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "ata.h"
#include "dma.h"
#include "geraetekrypto.h"
#include "tresor.h"
#include "sdhci.h"
#include "rtsx.h"
#include "watchdog.h"
#include "ramdisk.h"
#include "io.h"
#include "string.h"
#include "usb_msc.h"
#include "blockdev.h"
#include "ahci.h"
#include "nvme.h"
#include "treiber_laden.h"

/*
 * ATA PIO Mode Treiber
 *
 * Register-Offsets (relativ zur Basis):
 *   +0: Data (16-Bit R/W)
 *   +1: Error (R) / Features (W)
 *   +2: Sector Count
 *   +3: LBA Low  (Bits 0-7)
 *   +4: LBA Mid  (Bits 8-15)
 *   +5: LBA High (Bits 16-23)
 *   +6: Drive/Head (Bits 24-27 + Drive Select)
 *   +7: Status (R) / Command (W)
 *
 * Status-Bits:
 *   Bit 0: ERR   Bit 3: DRQ   Bit 6: RDY   Bit 7: BSY
 */

#define ATA_REG_DATA       0
#define ATA_REG_ERROR      1
#define ATA_REG_SEC_COUNT  2
#define ATA_REG_LBA_LOW    3
#define ATA_REG_LBA_MID    4
#define ATA_REG_LBA_HIGH   5
#define ATA_REG_DRIVE_HEAD 6
#define ATA_REG_STATUS     7
#define ATA_REG_COMMAND    7

#define ATA_CMD_READ_PIO   0x20
#define ATA_CMD_WRITE_PIO  0x30
#define ATA_CMD_IDENTIFY   0xEC
#define ATA_CMD_FLUSH      0xE7

#define ATA_STATUS_ERR  (1 << 0)
#define ATA_STATUS_DRQ  (1 << 3)
#define ATA_STATUS_SRV  (1 << 4)
#define ATA_STATUS_DF   (1 << 5)
#define ATA_STATUS_RDY  (1 << 6)
#define ATA_STATUS_BSY  (1 << 7)

static struct ata_device devices[4];

/* 400ns Verzögerung: 4× Status-Register lesen */
static void ata_delay(uint16_t io_base) {
    inb(io_base + ATA_REG_STATUS);
    inb(io_base + ATA_REG_STATUS);
    inb(io_base + ATA_REG_STATUS);
    inb(io_base + ATA_REG_STATUS);
}

/* Warten bis BSY-Bit gelöscht ist */
static int ata_wait_ready(uint16_t io_base) {
    int timeout = 100000;
    while ((inb(io_base + ATA_REG_STATUS) & ATA_STATUS_BSY) && timeout > 0) {
        timeout--;
    }
    return timeout > 0;
}

/* Warten bei Lesen/Schreiben: nach Zeit, nicht nach Anzahl Abfragen. Eine beschaeftigte Platte (Cache leeren) braucht
 * auch mal Sekunden; eine feste Zahl von Abfragen lief dann ab und der Schreibvorgang ging verloren. 2^35 Takte sind
 * auf 2 bis 5 GHz etwa 7 bis 17 Sekunden. */
#define ATA_WARTE_TAKTE (1ull << 35)

static uint64_t ata_takte(void) {
    uint32_t lo, hi;
    __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
    return ((uint64_t)hi << 32) | lo;
}

/* BSY weg? Dann das Statusbyte, sonst -1. 0xFF = kein Laufwerk am Kanal. */
static int ata_status_abwarten(uint16_t io_base) {
    uint64_t start = ata_takte();
    for (;;) {
        uint8_t status = inb(io_base + ATA_REG_STATUS);
        if (status == 0xFF) return -1;
        if (!(status & ATA_STATUS_BSY)) return status;
        if (ata_takte() - start > ATA_WARTE_TAKTE) return -1;
        watchdog_kick();
    }
}

/* Nach einem Befehl auf die Daten warten */
static int ata_daten_abwarten(uint16_t io_base) {
    uint64_t start = ata_takte();
    for (;;) {
        int status = ata_status_abwarten(io_base);
        if (status < 0 || (status & (ATA_STATUS_ERR | ATA_STATUS_DF))) return 0;
        if (status & ATA_STATUS_DRQ) return 1;
        if (ata_takte() - start > ATA_WARTE_TAKTE) return 0;
    }
}

/* Warten auf DRQ (Data Request) */
static int ata_wait_drq(uint16_t io_base) {
    int timeout = 100000;
    uint8_t status;
    while (timeout > 0) {
        status = inb(io_base + ATA_REG_STATUS);
        if (status & ATA_STATUS_ERR) return 0;
        if (status & ATA_STATUS_DF)  return 0;
        if (status & ATA_STATUS_DRQ) return 1;
        timeout--;
    }
    return 0;
}

/* Laufwerk auswählen */
static void ata_select_drive(uint16_t io_base, uint8_t slave) {
    outb(io_base + ATA_REG_DRIVE_HEAD, 0xA0 | (slave << 4));
    ata_delay(io_base);
}

/* IDENTIFY-Befehl — Geräteinformationen lesen */
static int ata_identify(struct ata_device* dev) {
    ata_select_drive(dev->io_base, dev->slave);

    /* Zähler und LBA auf 0 setzen */
    outb(dev->io_base + ATA_REG_SEC_COUNT, 0);
    outb(dev->io_base + ATA_REG_LBA_LOW, 0);
    outb(dev->io_base + ATA_REG_LBA_MID, 0);
    outb(dev->io_base + ATA_REG_LBA_HIGH, 0);

    /* IDENTIFY senden */
    outb(dev->io_base + ATA_REG_COMMAND, ATA_CMD_IDENTIFY);
    ata_delay(dev->io_base);

    /* Prüfen ob Gerät existiert */
    uint8_t status = inb(dev->io_base + ATA_REG_STATUS);
    if (status == 0) return 0;  /* Kein Gerät */

    /* Warten bis BSY weg ist */
    if (!ata_wait_ready(dev->io_base)) return 0;

    /* Prüfen ob es wirklich ATA ist (nicht ATAPI) */
    if (inb(dev->io_base + ATA_REG_LBA_MID) != 0 ||
        inb(dev->io_base + ATA_REG_LBA_HIGH) != 0) {
        return 0;  /* ATAPI oder SATA — nicht unterstützt in Phase 3 */
    }

    /* Auf DRQ warten */
    if (!ata_wait_drq(dev->io_base)) return 0;

    /* 256 Words (512 Bytes) Identify-Daten lesen */
    uint16_t identify_data[256];
    for (int i = 0; i < 256; i++) {
        identify_data[i] = inw(dev->io_base + ATA_REG_DATA);
    }

    /* Sektorzahl (LBA28: Words 60-61) */
    dev->sectors = (uint64_t)identify_data[60] | ((uint64_t)identify_data[61] << 16);

    /* Modell-String (Words 27-46, Byte-swapped) */
    for (int i = 0; i < 20; i++) {
        dev->model[i * 2]     = (identify_data[27 + i] >> 8) & 0xFF;
        dev->model[i * 2 + 1] = identify_data[27 + i] & 0xFF;
    }
    dev->model[40] = 0;

    /* Trailing Spaces entfernen */
    for (int i = 39; i >= 0 && dev->model[i] == ' '; i--) {
        dev->model[i] = 0;
    }

    dev->present = 1;
    return 1;
}

void ata_init(void) {
    memset(devices, 0, sizeof(devices));

    /* Primary Master */
    devices[0].io_base = 0x1F0;
    devices[0].ctrl_base = 0x3F6;
    devices[0].slave = 0;
    ata_identify(&devices[0]);

    /* Primary Slave */
    devices[1].io_base = 0x1F0;
    devices[1].ctrl_base = 0x3F6;
    devices[1].slave = 1;
    ata_identify(&devices[1]);

    /* Secondary Master */
    devices[2].io_base = 0x170;
    devices[2].ctrl_base = 0x376;
    devices[2].slave = 0;
    ata_identify(&devices[2]);

    /* Secondary Slave */
    devices[3].io_base = 0x170;
    devices[3].ctrl_base = 0x376;
    devices[3].slave = 1;
    ata_identify(&devices[3]);

    /* Bei der Blockgeraete-Registry anmelden (Phase 8c, siehe
     * blockdev.h) — rein informativ, das eigentliche Lesen/Schreiben
     * laeuft weiterhin ueber ata_read_sectors()/ata_write_sectors(). */
    static const char* namen[4] = { "ata0", "ata1", "ata2", "ata3" };
    for (int i = 0; i < 4; i++) {
        if (devices[i].present) {
            blockdev_registrieren(namen[i], devices[i].sectors, ATA_SECTOR_SIZE, i);
        }
    }
}

int ata_device_present(int drive) {
    if (drive == RAMDISK_DRIVE) return ramdisk_present();
    if (drive >= RTSX_DRIVE_BASIS && drive < RTSX_DRIVE_BASIS + RTSX_MAX_LAUFWERKE) return rtsx_device_present(drive);
    if (drive >= 32) return sdhci_device_present(drive);     /* siehe sdhci.h */
    if (drive >= 16) return treiber_block_device_present(drive);   /* siehe treiber_laden.h */
    if (drive >= 12) return nvme_device_present(drive);      /* siehe nvme.h */
    if (drive >= 8) return usb_msc_device_present(drive);   /* siehe usb_msc.h */
    if (drive >= 4) return ahci_device_present(drive);       /* siehe ahci.h */
    if (drive < 0 || drive > 3) return 0;
    return devices[drive].present;
}

struct ata_device* ata_get_device(int drive) {
    if (drive < 0 || drive > 3) return 0;
    return &devices[drive];
}

/* ─── Geraete mit groesseren Sektoren ("4Kn", Nov 2026) ───
 * Alles oberhalb dieser Schicht (GPT, FAT32, exFAT, Installer, diskpart) rechnet in 512-Byte-Einheiten. AHCI, USB-
 * Massenspeicher und NVMe arbeiten in ihrer echten Sektorgroesse (blockdev_nativ_sektor); hier wird umgerechnet:
 * ausgerichtete Bereiche gehen direkt, angeschnittene Sektoren am Anfang/Ende ueber einen Zwischenpuffer (beim
 * Schreiben: lesen, aendern, schreiben). */
static int bus_nativ(int drive, uint64_t nlba, uint32_t ncount, void* buf, int schreiben) {
    if (drive >= 12) return schreiben ? nvme_write_sectors(drive, nlba, ncount, buf) : nvme_read_sectors(drive, nlba, ncount, buf);
    if (drive >= 8) return schreiben ? usb_msc_write_sectors(drive, nlba, ncount, buf) : usb_msc_read_sectors(drive, nlba, ncount, buf);
    return schreiben ? ahci_write_sectors(drive, nlba, ncount, buf) : ahci_read_sectors(drive, nlba, ncount, buf);
}
static uint8_t* g_nativ_puffer;   /* ein echter Sektor (bis 64 KB) */
static int nativ_umrechnen(int drive, uint32_t ns, uint64_t lba, uint32_t count, uint8_t* buf, int schreiben) {
    uint32_t f = ns / 512u;
    if (!g_nativ_puffer) { g_nativ_puffer = (uint8_t*)dma_alloc(65536, 4096); if (!g_nativ_puffer) return -1; }
    while (count > 0) {
        uint64_t n = lba / f; uint32_t im = (uint32_t)(lba % f);
        if (im == 0 && count >= f) {   /* ganze Sektoren am Stueck */
            uint32_t m = count / f;
            if (bus_nativ(drive, n, m, buf, schreiben) != 0) return -1;
            buf += (uint64_t)m * ns; lba += (uint64_t)m * f; count -= m * f;
            continue;
        }
        uint32_t k = f - im; if (k > count) k = count;   /* angeschnittener Sektor */
        if (bus_nativ(drive, n, 1, g_nativ_puffer, 0) != 0) return -1;
        if (schreiben) {
            memcpy(g_nativ_puffer + im * 512u, buf, (size_t)k * 512u);
            if (bus_nativ(drive, n, 1, g_nativ_puffer, 1) != 0) return -1;
        } else memcpy(buf, g_nativ_puffer + im * 512u, (size_t)k * 512u);
        buf += (uint64_t)k * 512u; lba += k; count -= k;
    }
    return 0;
}

int ata_read_sectors_roh(int drive, uint64_t lba, uint32_t count, void* buf) {
    /* Geraete mit 32-Bit-Adressen (RAM-Disk, Tresor, SD, eigene Treiber): nur bis 2 TB */
    int bis32 = lba + count <= 0x100000000ull;
    /* Laufwerksnummern ab 4 sind AHCI, ab 8 USB-Massenspeicher, ab 12
     * NVMe, ab 16 eigene Blockgeraete-Treiber (Phase 8.6, siehe
     * ahci.h/usb_msc.h/nvme.h/treiber_laden.h/ata.h) — fat32.c/vfs.c
     * kennen nur "eine Drive-Nummer", woher die Sektoren wirklich
     * kommen, entscheidet sich erst hier. */
    if (drive == RAMDISK_DRIVE) return bis32 ? ramdisk_read_sectors((uint32_t)lba, count, buf) : -1;
    if (drive == TRESOR_DRIVE) return bis32 ? tresor_read((uint32_t)lba, count, buf) : -1;
    if (drive >= RTSX_DRIVE_BASIS && drive < RTSX_DRIVE_BASIS + RTSX_MAX_LAUFWERKE) return bis32 ? rtsx_read_sectors(drive, (uint32_t)lba, count, buf) : -1;
    if (drive >= 32) return bis32 ? sdhci_read_sectors(drive, (uint32_t)lba, count, buf) : -1;
    if (drive >= 16) return bis32 ? treiber_block_read_sectors(drive, (uint32_t)lba, count, buf) : -1;
    if (drive >= 4) {   /* AHCI, USB, NVMe: echte Sektorgroesse beachten */
        uint32_t ns = blockdev_nativ_sektor(drive);
        if (ns > 512) return nativ_umrechnen(drive, ns, lba, count, (uint8_t*)buf, 0);
        return bus_nativ(drive, lba, count, buf, 0);
    }
    if (drive < 0 || drive > 3 || !devices[drive].present) return -1;
    if (lba + count > 0x10000000ull) return -1;   /* alter IDE-Kanal: LBA28 (bis 128 GB) */

    struct ata_device* dev = &devices[drive];
    uint16_t* buffer = (uint16_t*)buf;

    for (uint32_t s = 0; s < count; s++) {
        uint32_t sector = (uint32_t)(lba + s);

        if (ata_status_abwarten(dev->io_base) < 0) return -1;

        /* LBA28 Setup. Master und Slave teilen sich einen Kanal: nach dem
         * Umschalten des Laufwerks 400 ns warten und BSY des NEU gewaehlten
         * Laufwerks abwarten, bevor Register/Befehl geschrieben werden —
         * sonst geht ein Befehl beim Wechsel zwischen zwei Platten verloren
         * (Sektoren bleiben ungeschrieben bzw. werden als Nullen gelesen). */
        outb(dev->io_base + ATA_REG_DRIVE_HEAD,
             0xE0 | (dev->slave << 4) | ((sector >> 24) & 0x0F));
        ata_delay(dev->io_base);
        if (ata_status_abwarten(dev->io_base) < 0) return -1;
        outb(dev->io_base + ATA_REG_SEC_COUNT, 1);
        outb(dev->io_base + ATA_REG_LBA_LOW,  sector & 0xFF);
        outb(dev->io_base + ATA_REG_LBA_MID,  (sector >> 8) & 0xFF);
        outb(dev->io_base + ATA_REG_LBA_HIGH, (sector >> 16) & 0xFF);

        /* READ SECTORS Befehl */
        outb(dev->io_base + ATA_REG_COMMAND, ATA_CMD_READ_PIO);
        ata_delay(dev->io_base);

        if (!ata_daten_abwarten(dev->io_base)) return -1;

        /* 256 Words lesen */
        for (int i = 0; i < 256; i++) {
            buffer[s * 256 + i] = inw(dev->io_base + ATA_REG_DATA);
        }
    }

    return 0;
}

int ata_write_sectors_roh(int drive, uint64_t lba, uint32_t count, const void* buf) {
    /* Geraete mit 32-Bit-Adressen (RAM-Disk, Tresor, SD, eigene Treiber): nur bis 2 TB */
    int bis32 = lba + count <= 0x100000000ull;
    if (drive == RAMDISK_DRIVE) return bis32 ? ramdisk_write_sectors((uint32_t)lba, count, buf) : -1;
    if (drive == TRESOR_DRIVE) return bis32 ? tresor_write((uint32_t)lba, count, buf) : -1;
    if (drive >= RTSX_DRIVE_BASIS && drive < RTSX_DRIVE_BASIS + RTSX_MAX_LAUFWERKE) return bis32 ? rtsx_write_sectors(drive, (uint32_t)lba, count, buf) : -1;
    if (drive >= 32) return bis32 ? sdhci_write_sectors(drive, (uint32_t)lba, count, buf) : -1;
    if (drive >= 16) return bis32 ? treiber_block_write_sectors(drive, (uint32_t)lba, count, buf) : -1;
    if (drive >= 4) {
        uint32_t ns = blockdev_nativ_sektor(drive);
        if (ns > 512) return nativ_umrechnen(drive, ns, lba, count, (uint8_t*)buf, 1);
        return bus_nativ(drive, lba, count, (void*)buf, 1);
    }
    if (drive < 0 || drive > 3 || !devices[drive].present) return -1;
    if (lba + count > 0x10000000ull) return -1;   /* alter IDE-Kanal: LBA28 (bis 128 GB) */

    struct ata_device* dev = &devices[drive];
    const uint16_t* buffer = (const uint16_t*)buf;

    for (uint32_t s = 0; s < count; s++) {
        uint32_t sector = (uint32_t)(lba + s);

        if (ata_status_abwarten(dev->io_base) < 0) return -1;

        /* LBA28 Setup. Master und Slave teilen sich einen Kanal: nach dem
         * Umschalten des Laufwerks 400 ns warten und BSY des NEU gewaehlten
         * Laufwerks abwarten, bevor Register/Befehl geschrieben werden —
         * sonst geht ein Befehl beim Wechsel zwischen zwei Platten verloren
         * (Sektoren bleiben ungeschrieben bzw. werden als Nullen gelesen). */
        outb(dev->io_base + ATA_REG_DRIVE_HEAD,
             0xE0 | (dev->slave << 4) | ((sector >> 24) & 0x0F));
        ata_delay(dev->io_base);
        if (ata_status_abwarten(dev->io_base) < 0) return -1;
        outb(dev->io_base + ATA_REG_SEC_COUNT, 1);
        outb(dev->io_base + ATA_REG_LBA_LOW,  sector & 0xFF);
        outb(dev->io_base + ATA_REG_LBA_MID,  (sector >> 8) & 0xFF);
        outb(dev->io_base + ATA_REG_LBA_HIGH, (sector >> 16) & 0xFF);

        /* WRITE SECTORS Befehl */
        outb(dev->io_base + ATA_REG_COMMAND, ATA_CMD_WRITE_PIO);
        ata_delay(dev->io_base);

        if (!ata_daten_abwarten(dev->io_base)) return -1;

        /* 256 Words schreiben */
        for (int i = 0; i < 256; i++) {
            outw(dev->io_base + ATA_REG_DATA, buffer[s * 256 + i]);
        }

        /* Flush Cache */
        outb(dev->io_base + ATA_REG_COMMAND, ATA_CMD_FLUSH);
        ata_delay(dev->io_base);
        int status = ata_status_abwarten(dev->io_base);
        if (status < 0 || (status & (ATA_STATUS_ERR | ATA_STATUS_DF))) return -1;
    }

    return 0;
}

/* Oeffentlicher Zugriff: geht durch die Geraeteverschluesselung (geraetekrypto.c), falls ein Laufwerk verschluesselt ist. */
static inline uint64_t io_tsc(void) { uint32_t lo, hi; __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi)); return ((uint64_t)hi << 32) | lo; }

/* TRIM (Dez 2026): Bereiche in 512-Byte-Einheiten. Nur ganze echte Sektoren innerhalb des Bereichs werden gemeldet (4Kn: Rand verfaellt).
 * Unterstuetzt: AHCI (SATA) und NVMe. USB/Karten/IDE: -2. */
int ata_trim_unterstuetzt(int drive) {
    if (drive >= 12 && drive < 16) return nvme_trim_unterstuetzt(drive);
    if (drive >= 4 && drive < 8) return ahci_trim_unterstuetzt(drive);
    return 0;
}
int ata_trim(int drive, const struct trim_bereich* r, int n) {
    if (!ata_trim_unterstuetzt(drive)) return -2;
    uint32_t ns = blockdev_nativ_sektor(drive); uint32_t f = ns >= 512 ? ns / 512u : 1;
    struct trim_bereich t[64]; int m = 0;
    for (int i = 0; i < n; i++) {
        uint64_t s = (r[i].lba + f - 1) / f, e = (r[i].lba + r[i].anzahl) / f;
        if (e <= s) continue;
        t[m].lba = s; t[m].anzahl = e - s; m++;
        if (m == 64 || i == n - 1) {
            int x = drive >= 12 ? nvme_trim(drive, t, m) : ahci_trim(drive, t, m);
            if (x != 0) return x;
            m = 0;
        }
    }
    if (m > 0) { int x = drive >= 12 ? nvme_trim(drive, t, m) : ahci_trim(drive, t, m); if (x != 0) return x; }
    return 0;
}

int ata_read_sectors(int drive, uint64_t lba, uint32_t count, void* buf) {
    watchdog_kick();   /* lange Kopiervorgaenge duerfen den Watchdog nicht ausloesen */
    uint64_t t0 = io_tsc();
    int r = ata_read_sectors_roh(drive, lba, count, buf);
    if (r == 0 && gk_aktiv) gk_nach_lesen(drive, lba, count, buf);
    blockdev_io_buchen(drive, 0, r == 0 ? count : 0, io_tsc() - t0);   /* Zaehler fuer den Ressourcenmonitor */
    return r;
}
int ata_write_sectors(int drive, uint64_t lba, uint32_t count, const void* buf) {
    watchdog_kick();
    uint64_t t0 = io_tsc();
    int r = gk_aktiv ? gk_vor_schreiben(drive, lba, count, buf) : ata_write_sectors_roh(drive, lba, count, buf);
    blockdev_io_buchen(drive, 1, r == 0 ? count : 0, io_tsc() - t0);
    return r;
}
