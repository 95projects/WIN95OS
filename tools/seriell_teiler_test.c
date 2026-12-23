/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Host-Test fuer kernel/seriell_teiler.h:  gcc -O2 -Ikernel -o /tmp/seriell_teiler_test tools/seriell_teiler_test.c && /tmp/seriell_teiler_test */
#include <stdio.h>
#include <stdlib.h>
#include "seriell_teiler.h"

static int fehler;
#define PRUEFE(b, ...) do { if (!(b)) { printf("FEHLER: " __VA_ARGS__); printf("\n"); fehler++; } } while (0)

/* FTDI: Teiler zurueckrechnen. Bits 13:0 ganzzahlig, Bruchcode in Bit 14 und 16:15 (hier Bits 14 und 15 des 16-Bit-Werts + Index) */
static double ftdi_zurueck(uint32_t t) {
    static const double bruch[8] = { 0, 0.5, 0.25, 0.125, 0.375, 0.625, 0.75, 0.875 };   /* Code 0..7 */
    uint32_t ganz = t & 0x3FFF, code = (t >> 14) & 7;
    if (t == 0) return 3000000.0;
    if (t == 1) return 2000000.0;
    return 3000000.0 / ((double)ganz + bruch[code]);
}

int main(void) {
    /* Bekannte Werte aus AN232B-05 */
    PRUEFE(ftdi_teiler(3000000) == 0, "3 MBaud");
    PRUEFE(ftdi_teiler(2000000) == 1, "2 MBaud");
    PRUEFE(ftdi_teiler(9600) == (312 | (1u << 14)) , "9600: %x", ftdi_teiler(9600));
    PRUEFE((ftdi_teiler(115200) & 0x3FFF) == 26, "115200 ganzzahlig %u", ftdi_teiler(115200) & 0x3FFF);
    static const uint32_t raten[] = { 300, 1200, 2400, 4800, 9600, 19200, 38400, 57600, 115200, 230400, 460800, 921600, 1000000, 1500000 };
    for (unsigned i = 0; i < sizeof raten / sizeof raten[0]; i++) {
        double b = ftdi_zurueck(ftdi_teiler(raten[i]));
        double abw = (b - raten[i]) / raten[i]; if (abw < 0) abw = -abw;
        PRUEFE(abw < 0.03, "FTDI %u -> %.1f (%.2f %%)", raten[i], b, abw * 100);
    }
    /* CH340: Abweichung der Rueckrechnung unter 2 % */
    for (unsigned i = 0; i < sizeof raten / sizeof raten[0]; i++) {
        uint16_t w;
        if (ch340_teiler(raten[i], &w) != 0) { if (raten[i] >= 300 && raten[i] <= 2000000) PRUEFE(0, "CH340 %u abgelehnt", raten[i]); continue; }
        unsigned div = 0x100 - (w >> 8), fakt = (w >> 2) & 1, ps = w & 3;
        double clk = (double)(1u << (12 - 3 * ps - fakt));
        double b = 48000000.0 / (clk * div);
        double abw = (b - raten[i]) / raten[i]; if (abw < 0) abw = -abw;
        PRUEFE(abw < 0.02, "CH340 %u -> %.1f (%.2f %%) w=%04x", raten[i], b, abw * 100, w);
    }
    PRUEFE(ch340_teiler(10, &(uint16_t){0}) != 0, "CH340 zu langsam");
    PRUEFE(ch340_teiler(4000000, &(uint16_t){0}) != 0, "CH340 zu schnell");
    printf(fehler ? "%d Fehler\n" : "OK, 0 Fehler\n", fehler);
    return fehler ? 1 : 0;
}
