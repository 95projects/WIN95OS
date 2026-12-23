/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "blockdev.h"
#include "string.h"

/* Siehe blockdev.h fuer die Einordnung. Reine Liste, kein
 * Funktionszeiger-Dispatch — Lesen/Schreiben laeuft weiterhin ueber
 * die bestehende ata_read_sectors()/ata_write_sectors()-Nummer
 * (ata_drive-Feld), diese Registry ist nur fuer die Aufzaehlung. */

static struct blockdev geraete[BLOCKDEV_MAX];
static int anzahl = 0;

void blockdev_registrieren(const char* name, uint64_t sectors,
                           uint32_t sector_size, int ata_drive) {
    if (anzahl >= BLOCKDEV_MAX) return;

    struct blockdev* b = &geraete[anzahl++];
    int i = 0;
    while (name[i] && i < (int)sizeof(b->name) - 1) { b->name[i] = name[i]; i++; }
    b->name[i] = 0;
    /* Nov 2026: Geraete mit groesseren Sektoren (4Kn: 4096 Byte) werden nach oben als 512-Byte-Geraet derselben
     * Groesse gefuehrt; ata.c rechnet beim Zugriff um. sectors/sector_size sind damit immer 512er-Einheiten. */
    b->nativ_sektor = 512;
    if (sector_size > 512 && sector_size % 512 == 0 && sector_size <= 65536) {
        b->nativ_sektor = sector_size;
        sectors *= sector_size / 512;
    }
    b->sectors = sectors;
    b->sector_size = 512;
    b->ata_drive = ata_drive;
    b->gelesen_bytes = 0; b->geschrieben_bytes = 0; b->aktiv_tsc = 0;
}

void blockdev_io_buchen(int ata_drive, int schreiben, uint32_t sektoren, uint64_t tsc_dauer) {
    for (int i = 0; i < anzahl; i++) {
        if (geraete[i].ata_drive != ata_drive) continue;
        uint64_t bytes = (uint64_t)sektoren * 512ull;   /* die ata_*_sectors-Schicht rechnet immer in 512-Byte-Sektoren */
        if (schreiben) geraete[i].geschrieben_bytes += bytes; else geraete[i].gelesen_bytes += bytes;
        geraete[i].aktiv_tsc += tsc_dauer;
        return;
    }
}

uint32_t blockdev_nativ_sektor(int ata_drive) {
    for (int i = 0; i < anzahl; i++) if (geraete[i].ata_drive == ata_drive) return geraete[i].nativ_sektor ? geraete[i].nativ_sektor : 512;
    return 512;
}

int blockdev_anzahl(void) {
    return anzahl;
}

const struct blockdev* blockdev_get(int index) {
    if (index < 0 || index >= anzahl) return 0;
    return &geraete[index];
}

void blockdev_entfernen(int ata_drive) {
    for (int i = 0; i < anzahl; i++) {
        if (geraete[i].ata_drive != ata_drive) continue;
        for (int k = i; k < anzahl - 1; k++) geraete[k] = geraete[k + 1];
        anzahl--;
        i--;
    }
}
