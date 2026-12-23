/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Host-Test fuer av1.c: liest eine IVF-Datei, schreibt alle gezeigten Bilder planar (8 Bit: Bytes, sonst 16 Bit little endian) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <time.h>
#include "av1.h"
int main(int argc, char** argv) {
    if (argc < 3) { fprintf(stderr, "av1test in.ivf out.yuv [maxpakete]\n"); return 2; }
    FILE* f = fopen(argv[1], "rb");
    FILE* o = strcmp(argv[2], "-") ? fopen(argv[2], "wb") : NULL;
    int maxp = argc > 3 ? atoi(argv[3]) : 1 << 30;
    if (!f) return 2;
    uint8_t hdr[32];
    if (fread(hdr, 1, 32, f) != 32) return 2;
    struct av1_ctx* c = av1_neu();
    int nf = 0, shown = 0, errs = 0;
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    for (; nf < maxp;) {
        uint8_t fh[12];
        if (fread(fh, 1, 12, f) != 12) break;
        uint32_t sz = fh[0] | fh[1] << 8 | fh[2] << 16 | (uint32_t)fh[3] << 24;
        uint8_t* buf = malloc(sz + 8);
        if (fread(buf, 1, sz, f) != sz) { free(buf); break; }
        int rc = av1_sample(c, buf, (int)sz);
        if (rc) { fprintf(stderr, "Paket %d: Fehler %d: %s\n", nf, rc, av1_fehlertext(c)); errs++; }
        struct av1_bild b;
        while (av1_ausgabe(c, &b)) {
            if (o) for (int p = 0; p < 3; p++) {
                int w = p ? (b.breite + b.sub_x) >> b.sub_x : b.breite, h = p ? (b.hoehe + b.sub_y) >> b.sub_y : b.hoehe;
                for (int y = 0; y < h; y++) {
                    const uint16_t* s = b.plane[p] + (size_t)y * b.stride[p];
                    if (b.bits == 8) { for (int x = 0; x < w; x++) fputc(s[x], o); }
                    else fwrite(s, 2, w, o);
                }
            }
            shown++;
        }
        free(buf); nf++;
    }
    clock_gettime(CLOCK_MONOTONIC, &t1);
    double dt = (t1.tv_sec - t0.tv_sec) + (t1.tv_nsec - t0.tv_nsec) * 1e-9;
    fprintf(stderr, "%d Pakete, %d Bilder, %d Fehler, %.3f s (%.1f Bilder/s)\n", nf, shown, errs, dt, dt > 0 ? shown / dt : 0.0);
    av1_frei(c);
    if (o) fclose(o);
    return errs ? 1 : 0;
}
