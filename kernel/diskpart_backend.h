/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef DISKPART_BACKEND_H
#define DISKPART_BACKEND_H

#include <stdint.h>

/*
 * Schnittstelle zwischen dem gemeinsamen diskpart-Kern (diskpart.c) und der jeweiligen Umgebung:
 *   - Kernel-Shell:         kernel/diskpart_kernel.c   (blockdev.c, vfs.c)
 *   - Bootmanager-Shell:    boot/diskpart_efi.c        (UEFI Block-I/O)
 * Der Kern selbst benutzt nur gpt.c, mkfs_fat32.c und ata_read_sectors()/ata_write_sectors() —
 * im Bootmanager stellt boot/diskshim.c diese beiden Funktionen ueber UEFI bereit.
 */

struct dp_platte {
    char     name[24];
    uint64_t sektoren;
    uint32_t sektorgroesse;   /* Einheit von "sektoren" und aller LBAs: immer 512 */
    uint32_t nativ;           /* echte Sektorgroesse des Datentraegers (512 oder 4096) - nur zur Anzeige und fuer mkfs */
    int      drive;        /* Nummer fuer ata_read_sectors()/ata_write_sectors() */
    int      ist_system;   /* 1 = das System laeuft gerade von dieser Platte */
};

/* Aktuelle Plattenliste (neu aufgebaut bei jedem Aufruf). Rueckgabe: Anzahl. */
int  dpb_platten(struct dp_platte* out, int max);

/* ASCII-Text ausgeben (mit \n fuer Zeilenumbruch). */
void dpb_puts(const char* text);

/* 1 = Partition ist in Benutzung und darf nicht formatiert/geloescht werden; "grund" bekommt den Text. */
int  dpb_partition_belegt(const struct dp_platte* p, uint64_t start_lba, char* grund, int max);

/* Laufwerksbuchstabe zuweisen / entfernen. 1 = ok, 0 = Fehler (meld gefuellt), -1 = hier nicht moeglich. */
int  dpb_assign(const struct dp_platte* p, uint64_t start_lba, char buchstabe, char* meld, int max);
int  dpb_remove(char buchstabe, char* meld, int max);

/* 1 = vor zerstoerenden Aktionen JA abfragen (Warnstufe 5/6 aktiv), 0 = Stufe abgeschaltet.
 * Bootmanager: immer 1. */
int  dpb_bestaetigung(int stufe);

/* "list volume": eingehaengte Laufwerke bzw. Hinweis, dass es das hier nicht gibt. */
void dpb_list_volume(void);

/* Nach Aenderungen an der Partitionierung: Umgebung bekanntmachen (Bootmanager: Firmware-Treiber neu verbinden). */
void dpb_rescan(void);

#endif
