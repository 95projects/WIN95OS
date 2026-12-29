/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Bilder der 3D-Darstellung: gcc -O2 -w -o /tmp/f3b tools/fz3_bild.c -lm && /tmp/f3b  -> /tmp/f3_*.ppm */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../userlib/fz3bild.h"
#define VW 560
#define VH 320
static f3_welt W;
static uint32_t px[VW * VH]; static float zb[VW * VH];
static void ppm(const char* n) {
    FILE* f = fopen(n, "wb"); fprintf(f, "P6\n%d %d\n255\n", VW, VH);
    for (int i = 0; i < VW * VH; i++) { fputc((px[i] >> 16) & 255, f); fputc((px[i] >> 8) & 255, f); fputc(px[i] & 255, f); }
    fclose(f);
}
static void lauf(float s) { for (int i = 0; i < (int)(s * 60); i++) { f3_schritt(&W, 1.0f / 60); b3_teilchen_erzeugen(&W); b3_teilchen_schritt(1.0f / 60); } }
static void bild(const char* n, float dist, float hoch, float gier, int gitter) {
    float x, y, z, vx, vy, vz; f3_schwerpunkt(&W, &x, &y, &z, &vx, &vy, &vz);
    f3_dir d = f3_fahrtrichtung(&W);
    float c = f3_cos(gier), s = f3_sin(gier);
    float dx = d.fx * c - d.fz * s, dz = d.fx * s + d.fz * c;
    d3_bild g = { px, zb, VW, VH };
    d3_kam k; d3_kam_setzen(&k, x - dx * dist, y + hoch, z - dz * dist, x + dx * 1.5f, y + 0.6f, z + dz * 1.5f, 480);
    b3_szene(&g, &k, &W, gitter, 0);
    ppm(n);
}
int main(int argc, char** argv) {
    memset(&W, 0, sizeof W);
    f3_strecke_bauen(&W, 0); f3_auto_bauen(&W, &F3_TYP[0], 30, 0); lauf(2); W.gas = 1; lauf(3);
    bild("/tmp/f3_a.ppm", 9, 3.2f, 0, 0);
    bild("/tmp/f3_b.ppm", 6, 1.8f, 0.9f, 0);
    bild("/tmp/f3_c.ppm", 6, 1.8f, 0.9f, 1);
    memset(&W, 0, sizeof W);
    f3_strecke_bauen(&W, 1); f3_auto_bauen(&W, &F3_TYP[0], 100, 12); lauf(1);
    for (int i = 0; i < W.nk; i++) W.k[i].vx = 25; for (int q = 0; q < 4; q++) W.r[q].om = 25 / W.r[q].r;
    lauf(1.2f); bild("/tmp/f3_d.ppm", 10, 3.5f, 0.5f, 0);
    lauf(4); bild("/tmp/f3_e.ppm", -6, 2.0f, 0.6f, 0); bild("/tmp/f3_h.ppm", -6, 2.0f, -0.6f, 1);
    memset(&W, 0, sizeof W);
    f3_strecke_bauen(&W, 3); f3_auto_bauen(&W, &F3_TYP[2], 20, f3_strasse_z(20)); lauf(1); W.gas = 1; lauf(5);
    bild("/tmp/f3_f.ppm", 9, 3.2f, 0, 0);
    memset(&W, 0, sizeof W);
    f3_strecke_bauen(&W, 2); f3_auto_bauen(&W, &F3_TYP[0], 30, 0); lauf(1); W.gas = 1; lauf(4);
    bild("/tmp/f3_g.ppm", 9, 3.2f, 0, 0);
    return 0;
}
