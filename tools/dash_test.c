/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* dash_test.c — PC-Test fuer Block Dash (userlib/dashkern.h).
 *   gcc -O2 -o dash_test tools/dash_test.c -Iuserlib && ./dash_test
 * 1. Misst Sprungweite/-hoehe je Geschwindigkeit.
 * 2. Breitensuche: ist ein Level zu schaffen, wenn der Spieler nur alle `takt` Schritte (je 20 ms)
 *    entscheiden darf (Sprung gedrueckt / nicht gedrueckt)? Alle erreichbaren Zustaende werden je
 *    Schritt verfolgt (Position y, Geschwindigkeit, Schwerkraftrichtung ...).
 * 3. Sucht fuer jedes Level einen Startwert (seed), mit dem es auch bei grobem Takt zu schaffen ist. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "dashkern.h"

#define MAXZ 60000
typedef struct { int32_t y, vy; int8_t inv, grounded, pad_cd; } kz_t;
static int kz_cmp(const void* a, const void* b) { return memcmp(a, b, sizeof(kz_t)); }

static kz_t A[MAXZ], B[MAXZ], C[MAXZ];

/* takt Schritte mit gleicher Eingabe a ab allen Zustaenden in src[n]; Ergebnis dedupliziert in dst. *gew = Ziel erreicht */
static int block(const dk_level_t* L, const kz_t* src, int n, int a, int takt, int schritt0, kz_t* dst, int* gew) {
    static kz_t t1[MAXZ], t2[MAXZ];
    int n1 = n;
    memcpy(t1, src, sizeof(kz_t) * (size_t)n);
    dk_state_t s0; dk_start(L, &s0);
    for (int t = 0; t < takt && n1 > 0; t++) {
        int n2 = 0;
        for (int i = 0; i < n1; i++) {
            dk_state_t s; memset(&s, 0, sizeof s);
            s.x = s0.x + (int32_t)(schritt0 + t) * L->speed; s.y = t1[i].y; s.vy = t1[i].vy;
            s.inv = t1[i].inv; s.grounded = t1[i].grounded; s.pad_cd = t1[i].pad_cd;
            int r = dk_schritt(L, &s, a);
            if (r == 1) continue;
            if (r == 2) { *gew = 1; continue; }
            if (n2 >= MAXZ) continue;
            memset(&t2[n2], 0, sizeof t2[0]);
            t2[n2].y = s.y; t2[n2].vy = s.vy; t2[n2].inv = s.inv; t2[n2].grounded = s.grounded; t2[n2].pad_cd = s.pad_cd;
            n2++;
        }
        qsort(t2, (size_t)n2, sizeof(kz_t), kz_cmp);
        int m = 0;
        for (int i = 0; i < n2; i++) if (m == 0 || kz_cmp(&t2[i], &t1[m - 1])) t1[m++] = t2[i];
        n1 = m;
    }
    memcpy(dst, t1, sizeof(kz_t) * (size_t)n1);
    return n1;
}

/* 1 = zu schaffen. *spitze = groesste Zustandsmenge, *tot_bei = Spalte, an der alle Zustaende ausgestorben sind (sonst -1) */
static int loesbar(const dk_level_t* L, int takt, int* spitze, int* tot_bei) {
    dk_state_t s0; dk_start(L, &s0);
    memset(&A[0], 0, sizeof A[0]);
    A[0].y = s0.y; A[0].vy = s0.vy; A[0].inv = s0.inv; A[0].grounded = s0.grounded; A[0].pad_cd = s0.pad_cd;
    int na = 1, schritt = 0, sp = 1;
    *tot_bei = -1;
    int max_schritte = (int)(((int64_t)(L->w * DK_T - dk_fl(s0.x)) * 256) / L->speed) + 8;
    while (schritt < max_schritte) {
        int gew = 0, nc = 0;
        for (int a = 0; a < 2; a++) {
            int nb = block(L, A, na, a, takt, schritt, B, &gew);
            for (int i = 0; i < nb && nc < MAXZ; i++) C[nc++] = B[i];
        }
        if (gew) { if (spitze) *spitze = sp; return 1; }
        qsort(C, (size_t)nc, sizeof(kz_t), kz_cmp);
        int m = 0;
        for (int i = 0; i < nc; i++) if (m == 0 || kz_cmp(&C[i], &A[m - 1])) A[m++] = C[i];
        na = m; schritt += takt;
        if (na > sp) sp = na;
        if (na == 0) { *tot_bei = (dk_fl(s0.x) + (int)(((int64_t)schritt * L->speed) >> 8)) / DK_T; if (spitze) *spitze = sp; return 0; }
    }
    if (spitze) *spitze = sp;
    return 1;
}

static void zeigen(const dk_level_t* L, int von, int bis) {
    for (int r = 0; r < DK_R; r++) {
        for (int c = von; c < bis && c < L->w; c++) putchar(L->g[r][c]);
        putchar('\n');
    }
}

static dk_level_t LV;

int main(int argc, char** argv) {
    int takt_fein = argc > 1 ? atoi(argv[1]) : 4;
    int speeds[3] = { 896, 1000, 1130 };
    for (int i = 0; i < 3; i++) {
        int luft, weite, hoch, pw, ph;
        dk_messen(speeds[i], &luft, &weite, &hoch, 1, &pw, &ph);
        printf("Tempo %d: Sprung %d Schritte, %d px weit (%.1f Spalten), %d px hoch | Pad: %d px weit, %d px hoch\n",
               speeds[i], luft, weite, weite / 24.0, hoch, pw, ph);
    }
    /* 0. Die ausgelieferten Level pruefen (Takt 6 = 120 ms Entscheidungsraster) */
    {
        int ok = 1;
        for (int lv = 0; lv < 3; lv++) {
            dk_erzeugen(&LV, &DK_SPECS[lv]);
            int sp, tot, r = loesbar(&LV, 6, &sp, &tot);
            printf("Ausgeliefertes Level %d: %s (Takt 6, max %d Zustaende)\n", lv + 1, r ? "zu schaffen" : "NICHT zu schaffen", sp);
            if (!r) ok = 0;
        }
        if (argc > 2 && argv[2][0] == 'p') return ok ? 0 : 1;
    }
    /* Level-Vorgaben fuer die Seed-Suche */
    dk_spec_t spec[3] = {
        { 896, 170, 0, 0, 0, 0 },
        { 1000, 230, 0, 1, 1, 0 },
        { 1130, 280, 0, 2, 1, 1 },
    };
    int ok_alle = 1;
    for (int lv = 0; lv < 3; lv++) {
        int gefunden = 0;
        for (uint32_t seed = 1; seed < 400; seed++) {
            spec[lv].seed = seed * 7919u + (uint32_t)lv;
            dk_erzeugen(&LV, &spec[lv]);
            int sp, tot;
            if (loesbar(&LV, takt_fein, &sp, &tot)) {
                printf("Level %d: seed %u loesbar bei Takt %d (max %d Zustaende)\n", lv + 1, spec[lv].seed, takt_fein, sp);
                gefunden = 1; break;
            }
            if (seed < 4) printf("  Level %d seed %u: tot bei Spalte %d\n", lv + 1, spec[lv].seed, tot);
        }
        if (!gefunden) { printf("Level %d: KEIN loesbarer seed gefunden!\n", lv + 1); ok_alle = 0; }
    }
    return ok_alle ? 0 : 1;
}
