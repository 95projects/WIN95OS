/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef RAMDISK_H
#define RAMDISK_H

#include <stdint.h>

/*
 * RAM-Abbild des Startmediums (vom Bootloader vor ExitBootServices per
 * UEFI gelesen, siehe boot/bootx64.c:lade_bootpartition_in_ram()).
 * Notnagel fuer Live-Sticks, die der Kernel mit seinen eigenen
 * USB-Treibern nicht sieht. Eigene Laufwerksnummer, bewusst NICHT als
 * blockdev registriert -- sonst bote der Installer das Abbild als
 * Zielplatte an. Aenderungen (Konten, Einstellungen) leben nur im RAM
 * und gehen beim Ausschalten verloren.
 */
#define RAMDISK_DRIVE 200

void ramdisk_init(uint64_t phys, uint64_t bytes);
int  ramdisk_present(void);
uint64_t ramdisk_sektoren(void);
int  ramdisk_read_sectors(uint32_t lba, uint32_t count, void* buf);
int  ramdisk_write_sectors(uint32_t lba, uint32_t count, const void* buf);

#endif
