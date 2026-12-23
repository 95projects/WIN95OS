/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef AKKU_RP_H
#define AKKU_RP_H
/*
 * Akku ueber den RP2040 (Stufe 4, Dez 2026) -- reine Rechenteile, ohne Kernel-Abhaengigkeit, damit sie am PC getestet werden koennen
 * (tools/akku_rp_test.c). Die Firmware (tools/rp2040_akku/) liest den INA219 des UPS-Moduls und schickt jede Sekunde eine Textzeile
 * ueber USB (CDC-ACM):
 *
 *     W95AKKU 1 <Spannung in mV> <Strom in mA>\n
 *
 * Strom mit Vorzeichen: positiv = der Akku wird geladen, negativ = er wird entladen. Eigenes, offenes Format nach eigener Festlegung.
 */
#include <stdint.h>

#define AKKU_RP_ZELLEN 3      /* UPS Module 3S: drei Li-Ion-Zellen in Reihe */
#define AKKU_RP_STILL_MA 50   /* darunter gilt der Strom als "0" (Rauschen des Messwiderstands) */

static inline int akku_rp_zahl(const char** p, int* wert) {
    const char* s = *p; int neg = 0; long v = 0; int n = 0;
    if (*s == '-') { neg = 1; s++; } else if (*s == '+') s++;
    while (*s >= '0' && *s <= '9') { v = v * 10 + (*s - '0'); if (v > 1000000) return 0; s++; n++; }
    if (!n) return 0;
    *wert = (int)(neg ? -v : v); *p = s; return 1;
}

/* 1 = gueltige Zeile, mv/ma gesetzt. Prueft Kennung, Version 1 und plausible Bereiche (Spannung 3..20 V, Strom +-30 A). */
static inline int akku_rp_zeile(const char* z, int* mv, int* ma) {
    static const char kopf[] = "W95AKKU 1 ";
    for (int i = 0; kopf[i]; i++) if (z[i] != kopf[i]) return 0;
    const char* p = z + 10; int v, a;
    if (!akku_rp_zahl(&p, &v)) return 0;
    if (*p != ' ') return 0;
    p++;
    if (!akku_rp_zahl(&p, &a)) return 0;
    while (*p == ' ' || *p == '\r') p++;
    if (*p) return 0;
    if (v < 3000 || v > 20000 || a < -30000 || a > 30000) return 0;
    *mv = v; *ma = a; return 1;
}

/* Ladezustand in Prozent, geschaetzt aus der Gesamtspannung (Ruhespannungskennlinie einer Li-Ion-Zelle, Naeherung).
 * Unter Last sackt die Spannung ab, beim Laden steigt sie: der Wert ist eine Schaetzung und keine Messung der Ladung. */
static inline int akku_rp_prozent(int mv) {
    static const int zelle_mv[] = { 3000, 3300, 3500, 3600, 3700, 3800, 3900, 4000, 4100, 4200 };
    static const int prozent[]  = {    0,    5,   15,   30,   50,   65,   78,   88,   95,  100 };
    int z = mv / AKKU_RP_ZELLEN;
    if (z <= zelle_mv[0]) return 0;
    if (z >= zelle_mv[9]) return 100;
    for (int i = 1; i < 10; i++) {
        if (z <= zelle_mv[i]) {
            int a = zelle_mv[i - 1], b = zelle_mv[i];
            return prozent[i - 1] + (prozent[i] - prozent[i - 1]) * (z - a) / (b - a);
        }
    }
    return 100;
}

#endif
