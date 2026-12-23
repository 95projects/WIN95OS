/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* rts_test.c — PC-Test fuer Kommandant (userlib/rtskern.h).
 *   gcc -O2 -Wall -o rts_test tools/rts_test.c -Iuserlib && ./rts_test [schnell]
 * Prueft je Szenario:
 *  1. Karte: Start-Regionen verbunden, genug erreichbare Massepunkte, Karte punktsymmetrisch.
 *  2. KI gegen KI (gleiche Regeln): laeuft ohne Absturz, Invarianten (Bodeneinheiten nie in Felsen/Gebaeuden,
 *     Rohstoffe >= 0, Limits).
 *  3. Spieler untaetig: die KI muss den Kommandanten innerhalb von 25 Minuten besiegen koennen. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "rtskern.h"

static rk_welt_t W;

static int pruefe(rk_welt_t* w, const char* wo) {
    int fehler = 0;
    for (int i = 0; i < RK_MAXE; i++) {
        rk_ent_t* e = &w->e[i];
        if (!e->used) continue;
        if (e->x < 0 || e->y < 0 || e->x >= RK_W * 256 || e->y >= RK_H * 256) { printf("%s: Ent %d ausserhalb\n", wo, i); fehler++; continue; }
        if (rk_beweglich(e->kind) && !RK_ST[e->kind].luft) {
            int tx = e->x >> 8, ty = e->y >> 8;
            if (w->ter[ty][tx] != T_GRAS) { printf("%s: Bodeneinheit %d (%s) im Gelaende %d,%d\n", wo, i, RK_NAME[e->kind], tx, ty); fehler++; }
            if (w->occ[ty][tx]) { printf("%s: Bodeneinheit %d (%s) in Gebaeude %d,%d\n", wo, i, RK_NAME[e->kind], tx, ty); fehler++; }
        }
        if (e->hp > RK_ST[e->kind].hp) { printf("%s: hp zu gross\n", wo); fehler++; }
    }
    for (int t = 0; t < 2; t++) if (w->stock_m[t] < 0 || w->stock_e[t] < 0) { printf("%s: negativer Vorrat\n", wo); fehler++; }
    if (w->pop[0] > RK_LIMIT + 8 || w->pop[1] > RK_LIMIT + 8) { printf("%s: Limit ueberschritten %d/%d\n", wo, w->pop[0], w->pop[1]); fehler++; }
    return fehler;
}

static void bericht(rk_welt_t* w, const char* wann) {
    printf("  %s (t=%us): ", wann, w->t / RK_HZ);
    for (int t = 0; t < 2; t++) {
        printf("[S%d Ext %d Kr %d LF %d AF %d Tor %d Turm %d | Ing %d Bot %d Pz %d Art %d Heli %d Mech %d | M %d E %d ACU %s] ", t,
               rk_zaehle(w, t, K_MEX, 0), rk_zaehle(w, t, K_KRAFT, 0), rk_zaehle(w, t, K_LANDF, 0), rk_zaehle(w, t, K_LUFTF, 0),
               rk_zaehle(w, t, K_TOR, 0), rk_zaehle(w, t, K_TURM, 0),
               rk_zaehle(w, t, K_ING, 0), rk_zaehle(w, t, K_BOT, 0), rk_zaehle(w, t, K_PANZER, 0), rk_zaehle(w, t, K_ART, 0),
               rk_zaehle(w, t, K_GUNSHIP, 0), rk_zaehle(w, t, K_MECH, 0), w->stock_m[t] / 256, w->stock_e[t] / 256,
               rk_acu(w, t) >= 0 ? "ok" : "tot");
    }
    printf("\n");
}

int main(int argc, char** argv) {
    int schnell = argc > 1;
    int rc = 0;
    for (int sz = 0; sz < 3; sz++) {
        printf("== Szenario %d: %s ==\n", sz + 1, RK_SZEN_NAME[sz]);
        rk_neues_spiel(&W, sz);
        int sym = 1;
        for (int y = 0; y < RK_H; y++) for (int x = 0; x < RK_W; x++) if (W.ter[y][x] != W.ter[RK_H - 1 - y][RK_W - 1 - x]) sym = 0;
        int verb = W.reg[W.starty[0]][W.startx[0]] == W.reg[W.starty[1]][W.startx[1]] && W.reg[W.starty[0]][W.startx[0]] != 0;
        int nah0 = 0, nah1 = 0, erreichbar = 0;
        for (int s = 0; s < W.nspot; s++) {
            int r0 = W.reg[W.sy[s]][W.sx[s]] == W.reg[W.starty[0]][W.startx[0]];
            if (r0) erreichbar++;
            int d0 = rk_dist((W.sx[s] - W.startx[0]) * 256, (W.sy[s] - W.starty[0]) * 256) / 256;
            int d1 = rk_dist((W.sx[s] - W.startx[1]) * 256, (W.sy[s] - W.starty[1]) * 256) / 256;
            if (d0 <= 14) nah0++; if (d1 <= 14) nah1++;
        }
        printf("  Karte: symmetrisch=%d verbunden=%d Massepunkte=%d (alle erreichbar=%d) nah am Start: %d / %d\n", sym, verb, W.nspot, erreichbar == W.nspot, nah0, nah1);
        if (!sym || !verb || erreichbar != W.nspot || W.nspot < 16 || nah0 != nah1 || nah0 < 5) { printf("  FEHLER Karte\n"); rc = 1; }

        /* KI gegen KI */
        rk_neues_spiel(&W, sz);
        W.ki_an[0] = 1; W.rate[0] = 100; W.ki[0].fak = 100; W.ki[0].next = 240 * RK_HZ;   /* Referenz: kompetenter Spieler */
        int fehler = 0, maxs = (schnell ? 15 : 40) * 60 * RK_HZ;
        while (W.t < (uint32_t)maxs && !W.ende) {
            rk_schritt(&W);
            if (W.t % 200 == 0) fehler += pruefe(&W, "KIvsKI");
            if (W.t % (5 * 60 * RK_HZ) == 0) bericht(&W, "KI/KI");
            if (fehler > 5) break;
        }
        bericht(&W, "Ende KI/KI");
        printf("  Referenz-KI (100%%) gegen Gegner (%d%%): %s nach %u s, Fehler %d\n", RK_SZEN[sz].rate, W.ende == 0 ? "kein Sieger" : (W.ende == 1 ? "Referenz gewinnt" : "Gegner gewinnt"), W.t / RK_HZ, fehler);
        if (fehler) rc = 1;
        if (sz < 2 && W.ende != 1) { printf("  FEHLER: Szenario %d muss fuer einen kompetenten Spieler zu schaffen sein\n", sz + 1); rc = 1; }

        /* Spieler untaetig */
        rk_neues_spiel(&W, sz);
        fehler = 0; maxs = 25 * 60 * RK_HZ;
        while (W.t < (uint32_t)maxs && !W.ende) {
            rk_schritt(&W);
            if (W.t % 200 == 0) fehler += pruefe(&W, "passiv");
            if (fehler > 5) break;
        }
        bericht(&W, "Ende passiv");
        printf("  Spieler untaetig: %s nach %u s (Niederlage erwartet), Fehler %d\n", W.ende == 2 ? "KI gewinnt" : "KI schafft es NICHT", W.t / RK_HZ, fehler);
        if (W.ende != 2 || fehler) rc = 1;
    }
    printf(rc ? "TEST FEHLGESCHLAGEN\n" : "TEST OK\n");
    return rc;
}
