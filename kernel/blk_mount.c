/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "blk_mount.h"
#include "vfs.h"
#include "ata.h"
#include "gpt.h"
#include "blockdev.h"
#include "serial.h"

static struct gpt_platte gpt_puffer;
static uint8_t sektor0[512];

static uint32_t le32(const uint8_t* p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int buchstabe_frei(char* out) {
    for (char b = 'D'; b <= 'Z'; b++) if (!vfs_laufwerk_gemountet(b)) { *out = b; return 1; }
    return 0;
}

static int schon_gemountet(int ata_drive, uint64_t lba) {
    for (char b = 'C'; b <= 'Z'; b++) {
        if (!vfs_laufwerk_gemountet(b)) continue;
        if (vfs_laufwerk_ata_drive(b) == ata_drive && vfs_laufwerk_partition_lba(b) == (int64_t)lba) return 1;
    }
    return 0;
}

static void partition(int ata_drive, uint64_t lba, char* out, int max, int* n) {
    if (schon_gemountet(ata_drive, lba)) return;
    char b;
    if (!buchstabe_frei(&b)) return;
    if (vfs_laufwerk_mounten(b, ata_drive, lba) == 0) {
        if (*n < max - 1) { out[*n] = b; (*n)++; out[*n] = 0; }
        serial_debug_print("[blk] Partition als Laufwerksbuchstabe eingehaengt.\n");
    }
}

int blk_einhaengen(int ata_drive, char* buchstaben, int max) {
    int n = 0;
    if (max < 1) return 0;
    buchstaben[0] = 0;

    partition(ata_drive, 0, buchstaben, max, &n);
    if (n) return n;

    if (gpt_lesen(ata_drive, &gpt_puffer) && gpt_puffer.gueltig) {
        for (int i = 0; i < gpt_puffer.anzahl_partitionen; i++) {
            enum gpt_partitionstyp t = gpt_puffer.partitionen[i].typ;
            if (t == GPT_TYP_MS_RESERVIERT || t == GPT_TYP_WINDOWS_WIEDERHERSTELLUNG) continue;
            partition(ata_drive, gpt_puffer.partitionen[i].start_lba, buchstaben, max, &n);   /* 64 Bit: ueber 2 TB */
        }
        return n;
    }

    if (ata_read_sectors(ata_drive, 0, 1, sektor0) == 0 &&
        sektor0[510] == 0x55 && sektor0[511] == 0xAA) {
        for (int i = 0; i < 4; i++) {
            const uint8_t* e = sektor0 + 446 + i * 16;
            uint8_t typ = e[4];
            if (typ == 0x0B || typ == 0x0C || typ == 0x1B || typ == 0x1C || typ == 0xEF || typ == 0x07 || typ == 0x83) {   /* 0x07: exFAT/NTFS, 0x83: Linux (ext2/3/4) - andere scheitern beim Mounten harmlos */
                uint64_t start = le32(e + 8);   /* MBR zaehlt in Geraetesektoren (4Kn: 4096 Byte), oben gilt 512 */
                if (start) partition(ata_drive, start * (blockdev_nativ_sektor(ata_drive) / 512u), buchstaben, max, &n);
            }
        }
    }
    return n;
}

void blk_aushaengen(const char* buchstaben) {
    for (int i = 0; buchstaben[i]; i++) vfs_laufwerk_aushaengen(buchstaben[i]);
}
