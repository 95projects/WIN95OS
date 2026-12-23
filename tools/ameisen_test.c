/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Test des Ameisenkerns am PC: gcc -O2 -Wall -Wextra -I userlib tools/ameisen_test.c -o /tmp/ameisen_test */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ameisenkern.h"

static int fehler = 0;
#define CHECK(c, ...) do { if (!(c)) { printf("FEHLER: " __VA_ARGS__); printf("\n"); fehler++; } } while (0)

static uint32_t hash(const ak_welt_t* W) {
    uint32_t h = 2166136261u;
    for (int i = 0; i < AK_MAXE; i++) if (W->e[i].lebt) { h = (h ^ (uint32_t)W->e[i].x) * 16777619u; h = (h ^ (uint32_t)W->e[i].y) * 16777619u; h = (h ^ (uint32_t)W->e[i].hp) * 16777619u; }
    h = (h ^ (uint32_t)W->nest[0].nahrung) * 16777619u; h = (h ^ (uint32_t)W->nest[1].nahrung) * 16777619u;
    return h;
}
static void pruefen(ak_welt_t* W) {
    for (int t = 0; t < 2; t++) {
        CHECK(ak_pop(W, t) <= ak_cap(W, t), "Pop %d zu hoch: %d > %d (tick %d)", t, ak_pop(W, t), ak_cap(W, t), W->tick);
        CHECK(W->nest[t].nahrung >= 0, "Nahrung negativ");
    }
    for (int i = 0; i < AK_MAXE; i++) {
        ak_e_t* e = &W->e[i]; if (!e->lebt) continue;
        CHECK(e->x >= 0 && e->x < AK_W * 256 && e->y >= 0 && e->y < AK_H * 256, "Einheit %d ausserhalb (%d,%d)", i, e->x, e->y);
        CHECK(e->hp > 0, "lebende Einheit mit hp<=0");
        CHECK(ak_frei(W, e->x >> 8, e->y >> 8), "Einheit %d steht auf blockierter Kachel (%d,%d) typ %d tick %d", i, e->x >> 8, e->y >> 8, e->typ, W->tick);
    }
}

int main(void) {
    static ak_welt_t W, W2;
    for (int sz = 0; sz < 3; sz++) {
        int gew[2] = {0, 0}, tote = 0; long summe_t = 0;
        for (int seed = 1; seed <= 6; seed++) {
            ak_neues_spiel(&W, sz, (uint32_t)seed);
            W.ki_an[0] = 1;
            int max_t = 20 * 60 * 40;
            while (!W.ende && W.tick < max_t) { ak_schritt(&W); if ((W.tick % 100) == 0) pruefen(&W); }
            if (W.ende == 1) gew[0]++; else if (W.ende == 2) gew[1]++; else tote++;
            summe_t += W.tick;
            printf("Szen %d Seed %d: ende=%d nach %d s | gesammelt %d/%d kills %d/%d kammern %d/%d\n", sz, seed, W.ende, W.tick / 20,
                W.nest[0].gesammelt, W.nest[1].gesammelt, W.nest[0].kills, W.nest[1].kills, W.nest[0].kammern, W.nest[1].kammern);
            CHECK(W.nest[0].gesammelt > 100 && W.nest[1].gesammelt > 100, "kaum gesammelt");
        }
        printf("== Szenario %d: KI0 %d, KI1 %d, unentschieden %d, mittlere Dauer %ld s\n", sz, gew[0], gew[1], tote, summe_t / 6 / 20);
    }
    /* Determinismus */
    ak_neues_spiel(&W, 1, 42); ak_neues_spiel(&W2, 1, 42);
    for (int i = 0; i < 4000; i++) { ak_schritt(&W); ak_schritt(&W2); }
    CHECK(hash(&W) == hash(&W2), "nicht deterministisch");
    /* Befehle: Spieler bruetet, Bevoelkerungsgrenze */
    ak_neues_spiel(&W, 0, 7);
    int n = 0; while (ak_brueten(&W, 0, U_ARB) == 0) n++;
    CHECK(n >= 1 && n <= AK_Q, "Bruetschlange: %d", n);
    for (int i = 0; i < 6000; i++) { ak_schritt(&W); while (W.nest[0].nahrung >= 10 && ak_brueten(&W, 0, U_ARB) == 0) {} }
    CHECK(ak_pop(&W, 0) <= ak_cap(&W, 0), "Pop-Grenze");
    ak_kammer(&W, 0);
    printf("Ergebnis: %s (%d Fehler)\n", fehler ? "FEHLER" : "alles ok", fehler);
    return fehler != 0;
}
