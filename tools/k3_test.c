/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2027 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* k3_test.c — PC-Test der Forschung (Kommandant 3D) im Spielkern userlib/rtskern.h.
 *   gcc -O2 -o /tmp/k3t tools/k3_test.c -Iuserlib && /tmp/k3t */
#include <stdio.h>
#include "rtskern.h"

static rk_welt_t W;
static int fehler;
#define PRUEFE(b, t) do { if (b) printf("ok    %s\n", t); else { printf("FEHL  %s\n", t); fehler++; } } while (0)

int main(void) {
    rk_neues_spiel(&W, 1);
    PRUEFE(!rk_forsche(&W, 0, RF_WAFFEN), "ohne Forschung (alter Kommandant) geht nichts");
    W.forschen = 1;
    PRUEFE(!rk_forsche(&W, 0, RF_WAFFEN), "ohne Punkte keine Forschung");
    W.fpunkte[0] = 100;
    PRUEFE(rk_forsche(&W, 0, RF_SCHILD) && W.schild[0] == RF_SCHILD_JE && W.fpunkte[0] == 90, "Schild Stufe 1 kostet 10");
    PRUEFE(rk_forsche(&W, 0, RF_SCHILD) && W.fpunkte[0] == 68 && !rk_forsche(&W, 0, RF_SCHILD), "Stufe 2 kostet 22, mehr gibt es nicht");
    int a = rk_acu(&W, 0), hp = W.e[a].hp;
    rk_schaden(&W, a, 500);
    PRUEFE(W.e[a].hp == hp && W.schild[0] == 2 * RF_SCHILD_JE - 500, "Schild faengt Schaden ab");
    W.schild[0] = 0; rk_forsche(&W, 0, RF_PANZERUNG); rk_schaden(&W, a, 100);
    PRUEFE(W.e[a].hp == hp - 85, "Panzerung: 15 % weniger Schaden");
    for (int i = 0; i < 200; i++) rk_schritt(&W);
    PRUEFE(W.schild[0] == 100, "Schild laedt nach (10 je Sekunde)");
    for (int s = 0; s < 3; s++) {
        rk_neues_spiel(&W, s); W.forschen = 1;
        while (!W.ende && W.t < 25 * 60 * RK_HZ) rk_schritt(&W);
        int n = 0; for (int i = 0; i < RF_N; i++) n += W.stufe[1][i];
        printf("      Szenario %d: ende=%d nach %u s, KI-Stufen %d, KI-Punkte %d\n", s, W.ende, W.t / RK_HZ, n, W.fpunkte[1]);
        PRUEFE(W.ende == 2 && n >= 2, "untaetiger Spieler verliert, KI hat geforscht");
    }
    printf(fehler ? "%d FEHLER\n" : "Alles in Ordnung\n", fehler);
    return fehler != 0;
}
