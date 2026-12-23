/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef NVME_H
#define NVME_H

#include <stdint.h>

/*
 * NVMe-Treiber (Phase 8c, Plan-Abschnitt 18.4) — moderne PCIe-SSDs.
 *
 * Deutlich sauberer spezifiziert als AHCI (siehe ahci.c) — Admin- und
 * I/O-Warteschlangen (Submission/Completion) statt Command-List/FIS,
 * Kommandos und Ergebnisse sind feste 64-/16-Byte-Strukturen ohne den
 * ganzen Register-FIS-Umweg von SATA.
 *
 * Bewusste Vereinfachungen (siehe Kommentare in nvme.c fuer Details):
 * - Nur EIN Namespace (NSID 1) — Consumer-SSDs haben so gut wie immer
 *   genau einen.
 * - Nur EINE I/O-Warteschlange (Queue-ID 1) — kein Multi-Queue-
 *   Parallelbetrieb, passt zum Rest dieses Projekts (seriell ueber
 *   vfs_lock()).
 * - Polling statt MSI-X — wie im Plan empfohlen ("Polling zuerst"),
 *   und passend zum Rest des Projekts (UHCI/xHCI/AHCI machen es
 *   genauso).
 * - 512-Byte-LBA angenommen (LBA-Format 0) — die allermeisten SSDs
 *   bieten das als Standardformat an.
 */

#define NVME_MAX_LAUFWERKE 4
#define NVME_DRIVE_BASIS   12   /* ata.c: 0-3 ATA, 4-7 AHCI, 8-11 USB,
                                 * NVMe ab hier (siehe ata.h) */

void nvme_init(void);

int nvme_device_present(int drive);
int nvme_read_sectors(int drive, uint64_t lba, uint32_t count, void* buf);
int nvme_write_sectors(int drive, uint64_t lba, uint32_t count, const void* buf);
uint64_t nvme_sektor_anzahl(int drive);

/* Gesundheit der SSD (SMART / Health Log 02h), siehe nvme.c. */
struct nvme_gesundheit {
    int      gueltig;
    uint8_t  warnung;            /* Bit 0 Reserve unter Schwelle, 1 Temperatur, 2 Zuverlaessigkeit gesunken,
                                  * 3 nur noch lesbar, 4 Pufferspeicher-Sicherung defekt, 5 PMR nur lesbar */
    int      temperatur_c;       /* -1000 = nicht gemeldet */
    uint8_t  reserve, reserve_schwelle, abnutzung;   /* Prozent; Abnutzung kann ueber 100 gehen */
    uint64_t gelesen_einheiten, geschrieben_einheiten;   /* je 512000 Byte */
    uint64_t einschaltvorgaenge, betriebsstunden, unsicher_aus, medienfehler;
};
int nvme_gesundheit_lesen(int drive, struct nvme_gesundheit* g);   /* 0 = ok */
const char* nvme_modell(int drive);                                 /* "" = unbekannt */

/* Ruhezustand (S3) */
#include "trim.h"
int nvme_trim_unterstuetzt(int drive);
int nvme_trim(int drive, const struct trim_bereich* r, int n);   /* echte Bloecke; 0 ok, -1 Fehler, -2 kein TRIM */
void nvme_s3_ruhen(void);
void nvme_s3_wecken(void);

#endif /* NVME_H */
