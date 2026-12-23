/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef ROFS_H
#define ROFS_H
/*
 * Nur-Lese-Dateisysteme fremder Betriebssysteme (Dez 2026): NTFS (Windows) und ext2/3/4 (Linux).
 * Eigene Umsetzung nach den oeffentlich beschriebenen Datentraegerformaten; kein Fremdcode.
 * Schreiben ist absichtlich nicht vorgesehen ("lieber nichts beschaedigen"). Namen: Latin-1 wie im restlichen VFS
 * (Zeichen ab 256 erscheinen als '_').
 */
#include <stdint.h>

struct rofs_obj {
    uint64_t id;        /* NTFS: MFT-Nummer, ext: Inode-Nummer */
    uint64_t size;      /* Dateigroesse in Byte (Ordner: 0) */
    uint32_t ist_ordner;
    uint32_t unix_zeit; /* letzte Aenderung, Sekunden seit 1970 (0 = unbekannt) */
    uint32_t attr;      /* FAT-artige Attribute (0x10 Ordner, 0x01 schreibgeschuetzt, 0x02 versteckt) */
};

struct rofs_vol;
struct rofs_ops {
    const char* name;   /* "NTFS", "ext4" ... */
    int  (*suchen)(struct rofs_vol* v, const char* pfad, struct rofs_obj* o);                 /* Pfad ohne Laufwerk; leer = Stamm; 0 = gefunden */
    int  (*lesen)(struct rofs_vol* v, const struct rofs_obj* o, uint64_t pos, void* buf, uint32_t n);   /* Byte, -1 Fehler */
    int  (*naechster)(struct rofs_vol* v, const struct rofs_obj* ordner, uint32_t* zustand, char* name, int max, struct rofs_obj* o); /* 0 = Eintrag, -1 Ende */
    int  (*platz)(struct rofs_vol* v, uint64_t* gesamt, uint64_t* frei);
    int  (*bezeichnung)(struct rofs_vol* v, char* out, int max);
    uint32_t (*cluster_bytes)(struct rofs_vol* v);
    void (*freigeben)(struct rofs_vol* v);
};
struct rofs_vol { const struct rofs_ops* ops; };

/* Erkennen + Einhaengen: 0 = Dateisystem erkannt und eingehaengt (*out gesetzt), -1 = anderes Dateisystem / Fehler */
int rofs_mounten(int drive, uint64_t lba, struct rofs_vol** out);

/* die beiden Treiber (rofs.c ruft sie nacheinander) */
int ntfs_ro_mounten(int drive, uint64_t lba, struct rofs_vol** out);
int ext_ro_mounten(int drive, uint64_t lba, struct rofs_vol** out);

/* kleine gemeinsame Hilfen */
int  rofs_namen_gleich(const char* a, const char* b);   /* ohne Gross-/Kleinschreibung, '_' passt auf jedes Zeichen */
#endif
