/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "ramdisk.h"
#include "string.h"

/* Das Abbild liegt unter 4 GB, dort ist der Speicher identitaetsgemappt
 * (siehe boot/bootx64.c, setup_page_tables). */
static uint8_t* rd_basis = 0;
static uint64_t rd_sektoren = 0;

void ramdisk_init(uint64_t phys, uint64_t bytes) {
    rd_basis = (uint8_t*)(uintptr_t)phys;
    rd_sektoren = bytes / 512;
}

int ramdisk_present(void) { return rd_basis != 0 && rd_sektoren != 0; }
uint64_t ramdisk_sektoren(void) { return rd_sektoren; }

int ramdisk_read_sectors(uint32_t lba, uint32_t count, void* buf) {
    if (!ramdisk_present() || (uint64_t)lba + count > rd_sektoren) return -1;
    memcpy(buf, rd_basis + (uint64_t)lba * 512, (uint64_t)count * 512);
    return 0;
}

int ramdisk_write_sectors(uint32_t lba, uint32_t count, const void* buf) {
    if (!ramdisk_present() || (uint64_t)lba + count > rd_sektoren) return -1;
    memcpy(rd_basis + (uint64_t)lba * 512, buf, (uint64_t)count * 512);
    return 0;
}
