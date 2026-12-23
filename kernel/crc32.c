/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "crc32.h"

/*
 * Tabellenbasiert, wie praktisch jede reale CRC32-Implementierung —
 * 256 vorberechnete 32-Bit-Werte statt 8 Einzel-Schiebe-Operationen
 * pro Byte. Bei Dateien im KB-Bereich (Treiberdateien, spaeter
 * Update-Manifeste aus Phase 8.5) macht das einen spuerbaren
 * Unterschied, ohne die Tabelle selbst muehsam von Hand aufzuschreiben
 * — sie wird einmalig beim ersten Aufruf berechnet und dann
 * wiederverwendet.
 */

static uint32_t tabelle[256];
static int tabelle_bereit = 0;

static void tabelle_aufbauen(void) {
    for (uint32_t i = 0; i < 256; i++) {
        uint32_t c = i;
        for (int bit = 0; bit < 8; bit++) {
            if (c & 1) {
                c = 0xEDB88320u ^ (c >> 1);
            } else {
                c = c >> 1;
            }
        }
        tabelle[i] = c;
    }
    tabelle_bereit = 1;
}

uint32_t crc32_weiter(uint32_t crc_alt, const void* daten, uint32_t laenge) {
    if (!tabelle_bereit) tabelle_aufbauen();
    const uint8_t* p = (const uint8_t*)daten;
    uint32_t crc = crc_alt ^ 0xFFFFFFFFu;
    for (uint32_t i = 0; i < laenge; i++) crc = tabelle[(uint8_t)((crc ^ p[i]) & 0xFFu)] ^ (crc >> 8);
    return crc ^ 0xFFFFFFFFu;
}

uint32_t crc32_berechnen(const void* daten, uint32_t laenge) {
    if (!tabelle_bereit) tabelle_aufbauen();

    const uint8_t* p = (const uint8_t*)daten;
    uint32_t crc = 0xFFFFFFFFu;

    for (uint32_t i = 0; i < laenge; i++) {
        uint8_t index = (uint8_t)((crc ^ p[i]) & 0xFFu);
        crc = tabelle[index] ^ (crc >> 8);
    }

    return crc ^ 0xFFFFFFFFu;
}
