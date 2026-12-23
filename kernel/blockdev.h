/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef BLOCKDEV_H
#define BLOCKDEV_H

#include <stdint.h>

/*
 * Blockgeraete-Zwischenschicht (Phase 8c, Plan-Abschnitt 18.5)
 *
 * Damit fat32.c/vfs.c nicht wissen muessen, ob darunter ATA, AHCI,
 * NVMe oder ein USB-Stick liegt — fuer die Aufzaehlung in der
 * Systemsteuerung/im Installer (Phase 9), NICHT als Ersatz fuer den
 * bestehenden nummerischen "Drive"-Dispatch (ata_read_sectors()/
 * ata_write_sectors() in ata.c, das fat32.c tatsaechlich benutzt).
 *
 * Bewusste Design-Entscheidung, um fat32.c NICHT anfassen zu muessen
 * (105 Stellen benutzen dort den globalen fat32_fs-Zustand direkt,
 * ein Umbau auf Funktionszeiger waere riskant fuer wenig Nutzen):
 * jeder Treiber (ata.c, usb_msc.c, ahci.c, spaeter nvme.c) meldet
 * sich HIER zusaetzlich zur bestehenden Drive-Nummer an — diese
 * Registry ist rein informativ/fuer die Anzeige, nicht Teil des
 * eigentlichen Lese-/Schreibpfads.
 */

#define BLOCKDEV_MAX 16

struct blockdev {
    char     name[16];          /* "ata0", "ahci0", "nvme0n1", "usb0" */
    uint64_t sectors;
    uint32_t sector_size;       /* immer 512 (Nov 2026): die ata_*_sectors-Schicht rechnet in 512-Byte-Einheiten */
    uint32_t nativ_sektor;      /* echte Sektorgroesse des Geraets (512 oder 4096 bei "4Kn"); ata.c rechnet um */
    uint64_t gelesen_bytes;     /* seit Start: ueber ata_read_sectors() gelesen (Ressourcenmonitor) */
    uint64_t geschrieben_bytes; /* seit Start: ueber ata_write_sectors() geschrieben */
    uint64_t aktiv_tsc;         /* TSC-Zyklen, die diese Aufrufe gedauert haben ("aktive Zeit") */
    int      ata_drive;         /* zugehoerige Nummer fuer
                                 * ata_read_sectors()/ata_write_sectors()
                                 * — genau DER numerische Weg, ueber den
                                 * fat32.c tatsaechlich liest/schreibt */
};

void blockdev_registrieren(const char* name, uint64_t sectors,
                           uint32_t sector_size, int ata_drive);
/* Echte Sektorgroesse (Byte) des Geraets hinter einer Laufwerksnummer; 512, wenn unbekannt */
uint32_t blockdev_nativ_sektor(int ata_drive);
/* Eintrag(e) mit dieser ata_drive-Nummer entfernen (z.B. USB-Stick abgezogen). */
void blockdev_entfernen(int ata_drive);

/* Bucht einen Lese-/Schreibzugriff (aus ata_read_sectors/ata_write_sectors). Unbekannte Laufwerke: ignoriert. */
void blockdev_io_buchen(int ata_drive, int schreiben, uint32_t sektoren, uint64_t tsc_dauer);

int  blockdev_anzahl(void);
const struct blockdev* blockdev_get(int index);

#endif /* BLOCKDEV_H */
