/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef BLK_MOUNT_H
#define BLK_MOUNT_H

#include <stdint.h>

/*
 * Gemeinsames Einhaengen von Wechseldatentraegern (SD-Karten, spaeter
 * ggf. weitere): "Superfloppy" (FAT32 ab LBA 0), sonst GPT, sonst MBR
 * (FAT32-Typen 0B/0C/1B/1C und EFI-Systempartition EF). Liest ueber
 * ata_read_sectors(), kennt also nur die Drive-Nummer.
 *
 * Schreibt die vergebenen Laufwerksbuchstaben (D-Z) in "buchstaben"
 * (nullterminiert, max-1 Zeichen) und gibt deren Anzahl zurueck.
 * Bereits gemountete Partitionen (gleiche Drive-Nummer + LBA) werden
 * uebersprungen.
 */
int  blk_einhaengen(int ata_drive, char* buchstaben, int max);

/* Alle Buchstaben aus "buchstaben" aushaengen. */
void blk_aushaengen(const char* buchstaben);

#endif
