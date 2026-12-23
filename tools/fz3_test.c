/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* PC-Test der 3D-Fahrzeugphysik: gcc -O2 -w -o /tmp/f3 tools/fz3_test.c -lm && /tmp/f3 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../userlib/fz3kern.h"
static f3_welt W;
static int fehler = 0;
static void neu(int strecke, int typ, float x0, float z0) {
    memset(&W, 0, sizeof W);
    f3_strecke_bauen(&W, strecke);
    f3_auto_bauen(&W, &F3_TYP[typ], x0, z0);
}
static void tempo(float v0) {
    for (int i = 0; i < W.nk; i++) W.k[i].vx = v0;
    for (int q = 0; q < W.nr; q++) W.r[q].om = v0 / W.r[q].r;
}
static void lauf(float sek) {
    int n = (int)(sek * 60);
    for (int i = 0; i < n; i++) { f3_schritt(&W, 1.0f / 60); if (W.nan_reset) { printf("  NAN bei %.2f s\n", W.zeit); fehler++; break; } }
}
static void zeige(const char* t) {
    float x, y, z, vx, vy, vz; f3_schwerpunkt(&W, &x, &y, &z, &vx, &vy, &vz);
    printf("  %s t=%.1f x=%.1f y=%.2f z=%.1f v=%.1f m/s (%.0f km/h) schaden=%.1f%% bruch=%d aufprall_max=%.1f\n",
           t, W.zeit, x, y, z, f3_sqrt(vx*vx+vy*vy+vz*vz), f3_sqrt(vx*vx+vy*vy+vz*vz)*3.6f, W.dmg_prozent, W.gebrochen_n, W.aufprall_max);
}
int main(void) {
    for (int typ = 0; typ < 3; typ++) {
        printf("== %s: Balken=%d Knoten=%d\n", F3_TYP[typ].name, 0, 0);
        neu(1, typ, 20, 0);
        printf("  Balken=%d Knoten=%d\n", W.nb, W.nk);
        lauf(3); zeige("ruhen");
        for (int q = 0; q < 4; q++) printf("   Rad %d y=%.3f\n", q, W.k[W.r[q].k].y);
        if (W.dmg_prozent > 0.5f) { printf("  FEHLER Ruhe-Schaden\n"); fehler++; }
        W.gas = 1; lauf(8); zeige("gas 8s");
        W.gas = 0; W.bremse_t = 5; lauf(6); zeige("bremsen");
        /* Lenken */
        neu(1, typ, 20, 0); lauf(1); tempo(15); W.lenk = 0.5f; lauf(3); zeige("lenken");
    }
    for (int typ = 0; typ < 3; typ++) {
        float v[3] = { 8, 15, 25 };
        for (int j = 0; j < 3; j++) {
            neu(1, typ, 100.0f, 12.0f + 0);     /* Spur frei von Pfosten (z=12 vor der Wand, Wand z bis 16) */
            lauf(1); tempo(v[j]); lauf(5); zeige("crash");
            printf("   (%s %.0f m/s)\n", F3_TYP[typ].name, v[j]);
        }
    }
    for (int s = 0; s < 4; s++) {
        neu(s, 0, 20.0f, s == 3 ? f3_strasse_z(20.0f) : 0.0f); lauf(2); W.gas = 1;
        printf("== Strecke %s: Vollgas 40 s Kleinwagen\n", F3_STRECKE_NAME[s]);
        lauf(40); zeige("ende");
        neu(s, 2, 20.0f, s == 3 ? f3_strasse_z(20.0f) : 0.0f); lauf(2); W.gas = 1;
        lauf(40); zeige("Renn ");
    }
    printf("%d FEHLER\n", fehler);
    return fehler != 0;
}
