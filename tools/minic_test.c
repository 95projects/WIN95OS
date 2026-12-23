/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Host-Test fuer userlib/minickern.h:
 *   gcc -O1 -Wall -I userlib -I kernel -o /tmp/mct tools/minic_test.c -lm && /tmp/mct datei.mc [eingabe-zeilen...]
 * Gibt die Programmausgabe auf stdout aus; Fehler als "FEHLER Zeile N: text". */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "minickern.h"
static void h_out(const char* s, int n) { fwrite(s, 1, (size_t)n, stdout); }
static int h_gfx(int op, int a, int b, int c, int d, const char* s) {
    (void)a; (void)b; (void)c; (void)d; (void)s;
    if (op == MG_CLS) return 0;
    if (op == MG_KEY || op == MG_CLICK || op == MG_MOUSEX || op == MG_MOUSEY) return 0;
    return MG_KEIN_FENSTER;
}
static uint64_t h_ticks(void) { return (uint64_t)clock() * 1000 / CLOCKS_PER_SEC; }
int main(int argc, char** argv) {
    if (argc < 2) return 2;
    FILE* f = fopen(argv[1], "rb"); if (!f) { perror("open"); return 2; }
    static char src[200000]; int n = (int)fread(src, 1, sizeof(src) - 1, f); fclose(f);
    mc_init(calloc(1, mc_speicherbedarf()));
    mc.host.out = h_out; mc.host.gfx = h_gfx; mc.host.ticks = h_ticks;
    if (mc_compile(src, n) != 0) { printf("FEHLER Zeile %d: %s\n", mc.err_line, mc.err); return 1; }
    if (getenv("MC_ROUNDTRIP")) {     /* uebersetzen -> exportieren -> in frischem Speicher importieren -> ausfuehren */
        static uint8_t blob[400000]; int bl = mc_export(blob, sizeof(blob));
        if (bl < 0) { printf("EXPORT FEHLGESCHLAGEN\n"); return 1; }
        memset(&mc, 0, sizeof(mc)); mc_init(calloc(1, mc_speicherbedarf()));
        mc.host.out = h_out; mc.host.gfx = h_gfx; mc.host.ticks = h_ticks;
        if (mc_import(blob, bl) != 0) { printf("IMPORT FEHLGESCHLAGEN\n"); return 1; }
    }
    int ai = 2; long steps = 0;
    for (;;) {
        int st = mc_step(100000); steps += 100000;
        if (st == MC_DONE) break;
        if (st == MC_ERROR) { printf("LAUFZEITFEHLER Zeile %d: %s\n", mc.err_line, mc.err); return 1; }
        if (st == MC_WAIT_INPUT) { const char* l = ai < argc ? argv[ai++] : ""; mc_input_geben(l, (int)strlen(l)); }
        if (steps > 30000000L) { printf("ABBRUCH (zu lang)\n"); return 1; }
    }
    return 0;
}
