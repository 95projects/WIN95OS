/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Host-Werkzeug: MiniC-Quelltext -> Treiberdatei (.W95D), wie "Treiber" (Strg+T) in MINIC.ELF.
 *   gcc -O1 -I userlib -I kernel -o /tmp/mc2w95d tools/mc2w95d.c -lm && /tmp/mc2w95d quelle.mc ausgabe.W95D [Name] */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "minickern.h"
static void h_out(const char* s, int n) { (void)s; (void)n; }
static int h_gfx(int op, int a, int b, int c, int d, const char* s) { (void)op; (void)a; (void)b; (void)c; (void)d; (void)s; return MG_KEIN_FENSTER; }
static uint64_t h_ticks(void) { return 0; }
int main(int argc, char** argv) {
    if (argc < 3) { fprintf(stderr, "Aufruf: mc2w95d quelle.mc ausgabe.W95D [Name]\n"); return 2; }
    FILE* f = fopen(argv[1], "rb"); if (!f) { perror("open"); return 2; }
    static char src[200000]; int n = (int)fread(src, 1, sizeof(src) - 1, f); fclose(f);
    mc_init(calloc(1, mc_speicherbedarf()));
    mc.host.out = h_out; mc.host.gfx = h_gfx; mc.host.ticks = h_ticks;
    if (mc_compile(src, n) != 0) { printf("FEHLER Zeile %d: %s\n", mc.err_line, mc.err); return 1; }
    const char* pe = mc_treiber_pruefen();
    if (pe) { printf("TREIBER-FEHLER (Zeile %d): %s\n", mc_tr_zeile, pe); return 1; }
    static uint8_t out[400000];
    int len = mc_export_treiber(out, sizeof(out), argc > 3 ? argv[3] : "MINIC-TREIBER", "MiniC");
    if (len < 0) { printf("Treiber zu gross\n"); return 1; }
    f = fopen(argv[2], "wb"); fwrite(out, 1, (size_t)len, f); fclose(f);
    printf("%s: %d Bytes\n", argv[2], len);
    return 0;
}
