/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef KBD_LAYOUTS_H
#define KBD_LAYOUTS_H

#include <stdint.h>

/*
 * Tastaturlayouts (ERZEUGT aus den xkb-Tabellen, ausserhalb des Kernels -- nicht von Hand aendern).
 *
 * Jeder Eintrag: 48 Tasten in fester Reihenfolge (kbd_tasten_scan[]) mit je 4 Ebenen:
 * normal, Umschalt, AltGr, Umschalt+AltGr. Wert: Low-Byte = Zeichen (Latin-1, 0x80 = Euro),
 * 0 = keine Belegung; Bit 8 (0x100) = Tot-Taste, Low-Byte = Akzentart (KBD_AKZ_*);
 * Bit 9 (0x200, nur Ebene 0) = Feststelltaste schaltet auf die Umschalt-Ebene.
 */

enum { KBD_AKZ_AKUT = 1, KBD_AKZ_GRAVIS, KBD_AKZ_ZIRKUMFLEX, KBD_AKZ_TREMA, KBD_AKZ_TILDE, KBD_AKZ_RING, KBD_AKZ_CEDILLE };

#define KBD_TASTEN 48
#define KBD_TOT    0x100
#define KBD_CAPS   0x200

struct kbd_layout {
    const char* kurz;           /* "DE" */
    const char* name;           /* "Deutsch" */
    uint8_t     dezimal;        /* Zeichen der Ziffernblock-Komma-Taste */
    uint16_t    k[KBD_TASTEN][4];
};

extern const uint8_t kbd_tasten_scan[KBD_TASTEN];
extern const struct kbd_layout kbd_layouts[];
extern const int kbd_layout_anzahl;

/* Tot-Taste + Grundzeichen -> Latin-1-Zeichen, 0 = keine Verbindung */
uint8_t kbd_komponieren(int akzent, uint8_t basis);

#endif
