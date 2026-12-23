/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* PC-Test: gcc -O2 -w -I userlib -iquote kernel -o /tmp/mcpt tools/mcpaket_test.c && /tmp/mcpt */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "mcpaket.h"
int main(void) {
    int n = 110000; uint8_t* elf = malloc(n); for (int i = 0; i < n; i++) elf[i] = (uint8_t)(i * 7 + (i >> 8));
    uint8_t* out = malloc(1 << 20); uint32_t ges; static pkg_info pin;
    const char* e = mc_paket_bauen(elf, n, "Mein Spiel", "1.2", "Ich", "Ein Test", out, 1 << 20, &ges, &pin);
    if (e) { printf("FEHLER: %s\n", e); return 1; }
    printf("Paket %u Bytes, Name=%s Ver=%s Her=%s Prog=%s|%s Rechte=%s daten=%d datei0=%u\n", ges, pin.m.name, pin.m.version, pin.m.hersteller, pin.m.prog_datei[0], pin.m.prog_titel[0], pin.m.rechte, pin.m.daten, pin.datei_len[0]);
    if (memcmp(out + pin.datei_off[0], elf, n)) { printf("FEHLER Inhalt\n"); return 1; }
    out[ges / 2] ^= 1; if (pkg_lesen(out, ges, &pin) == PKG_OK) { printf("FEHLER: Manipulation nicht erkannt\n"); return 1; }
    if (!mc_paket_bauen(elf, n, "Zu gross", "1", "a", "b", out, 1000, &ges, &pin)) { printf("FEHLER: Grenze\n"); return 1; }
    printf("alles ok\n"); return 0;
}
