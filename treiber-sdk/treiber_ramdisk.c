/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * Win95OS — Beispiel-Blockgeraetetreiber (Phase 8.6, Klasse 2)
 *
 * Eine kleine RAM-Disk: 256 Sektoren (128 KB) Speicher, der beim
 * Systemstart leer ist. Rein zu Demonstrationszwecken — zeigt, wie
 * ein Klasse-2-Treiber (Blockgeraet) aufgebaut ist, mit echten
 * eigenen Daten (das Sektor-Array selbst, siehe unten fuer die
 * Groessenordnung der dadurch noetigen Relocation).
 *
 * Bauen/Paketieren wie beim Klasse-1-Beispiel (siehe README.md),
 * nur mit der Klasse-2-Init-Signatur.
 */

#include "w95treiber.h"

#define RAMDISK_SEKTOREN 256u   /* 256 * 512 Byte = 128 KB */

/* Der eigentliche Speicher — eine echte, grosse globale Datenstruktur.
 * uebt die Relocation-Verarbeitung genauso wie die Funktionszeiger-
 * Tabelle im Klasse-1-Beispiel, nur diesmal ueber die Groesse statt
 * ueber eine Funktionsadresse (ein Zeiger AUF dieses Array, in einer
 * weiteren Datenstruktur abgelegt, wuerde ebenfalls eine Relocation
 * brauchen — hier reicht das Array selbst schon aus, weil sein
 * Anfang als Basis fuer die Indexrechnung dient und der Compiler das
 * ueber eine RIP-relative Adressierung im Code loest, NICHT ueber
 * eine Konstante in Daten — siehe treiber_beispiel.c fuer den Fall,
 * der wirklich eine Relocation braucht). */
static uint8_t speicher[RAMDISK_SEKTOREN][512];

static int ramdisk_lesen(uint32_t lba, void* puffer) {
    if (lba >= RAMDISK_SEKTOREN) return -1;
    uint8_t* ziel = (uint8_t*)puffer;
    for (int i = 0; i < 512; i++) ziel[i] = speicher[lba][i];
    return 0;
}

static int ramdisk_schreiben(uint32_t lba, const void* puffer) {
    if (lba >= RAMDISK_SEKTOREN) return -1;
    const uint8_t* quelle = (const uint8_t*)puffer;
    for (int i = 0; i < 512; i++) speicher[lba][i] = quelle[i];
    return 0;
}

int ramdisk_init(const struct w95treiber_block_funktionen* kernel_funktionen,
                 struct w95treiber_block_geraet* out_geraet) {
    (void)kernel_funktionen;   /* Klasse 2 braucht (bisher) keine
                               * Kernel-Rueckruffunktionen, siehe
                               * w95treiber.h */

    out_geraet->sektor_lesen = ramdisk_lesen;
    out_geraet->sektor_schreiben = ramdisk_schreiben;
    out_geraet->sektor_anzahl = RAMDISK_SEKTOREN;
    return 0;   /* "Geraet" (rein virtuell) immer gefunden */
}
