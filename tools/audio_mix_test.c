/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Rechnertest des Mischer-Kerns: erzeugt Sinus in Quellrate, wandelt auf Ausgaberate, schreibt int16-Mono-Rohdaten. */
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <string.h>
#include "../kernel/audio_mix.h"
int main(int argc, char** argv) {
    uint32_t src = atoi(argv[1]), dst = atoi(argv[2]); double f = atof(argv[3]); int vol = atoi(argv[4]); const char* aus = argv[5];
    int art = amx_art(src, dst); if (art < 0) { printf("art -1\n"); return 2; }
    uint64_t st = amx_schritt(src, dst);
    static int16_t ring[AMX_RING * 2];
    int bloecke = 200; uint64_t pos = (uint64_t)AMX_VOR << 24;
    static int32_t L[AMX_BLK], R[AMX_BLK]; static int16_t o[AMX_BLK * 2];
    FILE* fo = fopen(aus, "wb"); uint32_t rng = 1; uint32_t g = amx_lautstaerke_q15(vol);
    uint64_t wr = AMX_VOR;   /* absolute Zaehler */
    for (int b = 0; b < bloecke; b++) {
        uint64_t ende = ((pos + (uint64_t)(AMX_BLK - 1) * st) >> 24) + amx_halb(art) + 1;
        while (wr < ende) { double t = (double)(wr - AMX_VOR) / src; int16_t v = (int16_t)lrint(0.5 * 32767 * sin(2 * M_PI * f * t));
            ring[2 * (wr & (AMX_RING - 1))] = v; ring[2 * (wr & (AMX_RING - 1)) + 1] = v; wr++; }
        memset(L, 0, sizeof L); memset(R, 0, sizeof R);
        amx_block_mischen(ring, pos, st, art, L, R);
        amx_ausgabe(L, R, 0, g, g, &rng, o);
        for (int n = 0; n < AMX_BLK; n++) fwrite(&o[2 * n], 2, 1, fo);
        pos += (uint64_t)AMX_BLK * st;
    }
    fclose(fo); return 0;
}
