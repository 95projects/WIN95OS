/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef MKFS_FAT32_H
#define MKFS_FAT32_H

#include <stdint.h>

/*
 * FAT32 formatieren — Phase 9 (Installer), Schritt 4 (PHASE9_PLAN.md,
 * Abschnitt 5).
 *
 * Erzeugt ein leeres, spezifikationskonformes FAT32-Dateisystem in
 * einer bereits vorhandenen Partition (Partitionierung selbst macht
 * gpt.c, siehe dort — dieses Modul weiss nichts von GPT). Verwendet
 * dieselbe struct fat32_bpb wie fat32.c (siehe fat32.h) — der
 * bestehende Treiber muss also nichts anderes lesen als jedes andere
 * FAT32-Tool auch.
 *
 * Absichtlich NICHT hier: Verzeichnisse/Dateien anlegen (das macht
 * Schritt 6, "Dateikopie"), Partitionstabelle schreiben (Schritt 5).
 * Dieses Modul liefert nur ein leeres, aber komplett gueltiges
 * Dateisystem ab.
 */

/* Sektorgroesse: wie im Rest des Projekts (siehe gpt.h) durchgehend
 * 512 Byte angenommen. */
#define MKFS_FAT32_SEKTORGROESSE 512u

/* Formatiert "sektoren_anzahl" Sektoren ab "partition_start_lba" auf
 * "drive" (dieselbe Nummer wie ata_read_sectors()/ata_write_sectors(),
 * ueber blockdev.c abgedeckt fuer alle Controller) als FAT32.
 *
 * volume_label: bis zu 11 Zeichen (wird rechts mit Leerzeichen
 * aufgefuellt/abgeschnitten, wie es der FAT32-Standard verlangt —
 * kein NUL-Terminator im Feld selbst). Darf NULL sein (dann "NO NAME").
 *
 * Gibt 0 bei Erfolg zurueck, -1 bei einem Fehler (siehe serielle
 * Konsole fuer den genauen Grund — zu wenige Sektoren fuer FAT32,
 * ungueltige Clustergroesse, oder ein Schreibfehler). Schreibt bei
 * einem Fehler ggf. bereits einen Teil der Partition — ein
 * abgebrochener Formatierungsversuch hinterlaesst kein gueltiges
 * Dateisystem, das ist bei jedem mkfs-Werkzeug so. */
int mkfs_fat32_formatieren(int drive, uint64_t partition_start_lba,
                           uint32_t sektoren_anzahl, const char* volume_label);

/* Nov 2026: Formatieren mit Wahl des Dateisystems (Festplattenverwaltung, diskpart, Win32-Formatieren).
 * FAT32 nutzt hoechstens 0xFFFFFFFF Sektoren (2 TB); der Rest einer groesseren Partition bleibt frei.
 * exFAT: Clustergroesse wie Windows (0 = nach Groesse). 0 = ok. */
enum { MKFS_FS_FAT32 = 0, MKFS_FS_EXFAT = 1 };
int mkfs_formatieren(int drive, uint64_t start_lba, uint64_t sektoren, const char* volume_label, int fs);
/* Dateisystem am Anfang der Partition erkennen: "FAT32", "exFAT", "NTFS", "FAT16", "FAT12" oder "" (keins/unbekannt).
 * 0 = gelesen, -1 = Lesefehler. */
int mkfs_dateisystem_erkennen(int drive, uint64_t start_lba, char* name, int max);

#endif /* MKFS_FAT32_H */
