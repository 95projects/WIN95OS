/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef SERIELL_TEILER_H
#define SERIELL_TEILER_H
/* Baudraten-Teiler der USB-Seriell-Chips (reine Rechnung, ohne Hardware; Test: tools/seriell_teiler_test.c).
 * FTDI nach AN232B-05, CH340 nach dem Register-Aufbau des Linux-Treibers ch341.c (siehe HERKUNFT.md). */
#include <stdint.h>

static inline uint32_t ftdi_teiler(uint32_t baud) {          /* FTDI AN232B-05: 3 MHz Basis, Achtel-Schritte */
    static const uint8_t bruch[8] = { 0, 3, 2, 4, 1, 5, 6, 7 };
    uint32_t d3 = (48000000u + baud) / (2u * baud);   /* = 3 MHz * 8 / baud, gerundet */
    uint32_t t = (d3 >> 3) | ((uint32_t)bruch[d3 & 7] << 14);
    if (t == 1) t = 0; else if (t == 0x4001) t = 1;   /* Sonderfaelle 3 MBaud und 2 MBaud */
    return t;
}
static inline int ch340_teiler(uint32_t baud, uint16_t* wert) {   /* 48-MHz-Takt mit Vorteiler; Rueckgabe 0 = ok */
    if (baud < 46 || baud > 3000000) return -1;
    uint32_t min_rate[4]; for (int ps = 0; ps < 4; ps++) min_rate[ps] = 48000000u / ((1u << (12 - 3 * ps - 1)) * 512u);
    int ps; uint32_t fakt = 1;
    for (ps = 3; ps >= 0; ps--) if (baud > min_rate[ps]) break;
    if (ps < 0) return -1;
    uint32_t clk = 1u << (12 - 3 * ps - (int)fakt);
    uint32_t div = 48000000u / (clk * baud);
    if (div < 9 || div > 255) { div /= 2; clk *= 2; fakt = 0; }
    if (div < 2) return -1;
    if (16u * 48000000u / (clk * div) - 16u * baud >= 16u * baud - 16u * 48000000u / (clk * (div + 1))) div++;
    if (fakt == 1 && div % 2 == 0) { div /= 2; fakt = 0; }
    *wert = (uint16_t)(((0x100 - div) << 8) | (fakt << 2) | (uint32_t)ps);
    return 0;
}


#endif
