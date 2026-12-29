/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2027 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Spielkern von Ameisen 3D pruefen: gcc -O2 -Wall -o /tmp/a3t tools/a3_test.c && /tmp/a3t
 * Ein einfacher Rechner-Spieler spielt alle drei Missionen. */
#include <stdio.h>
#include <string.h>
#include "../userlib/a3kern.h"
static a3_welt W;
static int fehler;
static void pruefe(int ok, const char* was) { printf("%s %s\n", ok ? "ok   " : "FEHLT", was); if (!ok) fehler++; }

/* Weg durch die Erde zum Ziel markieren (billigster Weg: Gang 1, Erde 4) */
static void weg_markieren(int ziel) {
    static int d[A3_N], vor[A3_N], fest[A3_N];
    for (int i = 0; i < A3_N; i++) { d[i] = 1 << 29; fest[i] = 0; vor[i] = -1; }
    d[W.thron] = 0;
    for (;;) {
        int c = -1; for (int i = 0; i < A3_N; i++) if (!fest[i] && d[i] < (1 << 29) && (c < 0 || d[i] < d[c])) c = i;
        if (c < 0 || c == ziel) break;
        fest[c] = 1;
        for (int k = 0; k < 4; k++) {
            int x = c % A3_B + (k == 0) - (k == 1), y = c / A3_B + (k == 2) - (k == 3), n = y * A3_B + x;
            if (!a3_drin(x, y) || W.art[n] == A3_FELS || W.art[n] == A3_STEIN) continue;
            int w = d[c] + (W.art[n] == A3_ERDE ? 4 : 1);
            if (w < d[n]) { d[n] = w; vor[n] = c; }
        }
    }
    for (int c = ziel; c >= 0; c = vor[c]) if (W.art[c] == A3_ERDE) W.marke[c] = 1;
}
static int kammer_irgendwo(int typ) {
    for (int k = 0; k < A3_N; k++) if (a3_kammer_bauen(&W, k, typ) == A3_OK) return 1;
    return 0;
}
static void spiele(int mission, uint32_t saat, int minuten) {
    a3_neues_spiel(&W, mission, saat);
    /* Platz fuer Kammern freigraben */
    for (int y = 14; y <= 15; y++) for (int x = 11; x <= 20; x++) if (W.art[y * A3_B + x] == A3_ERDE) W.marke[y * A3_B + x] = 1;
    int brut = 0, lager = 0, angriff = 0;
    for (int t = 0; t < minuten * 60 * A3_HZ && !W.ende; t++) {
        a3_schritt(&W);
        if (t % A3_HZ) continue;
        if (brut < 2 && W.nahrung >= 60 && kammer_irgendwo(A3_BRUT)) brut++;
        if (brut >= 2 && lager < 1 && W.nahrung >= 60 && kammer_irgendwo(A3_LAGER)) lager++;
        if (a3_zahl(&W, A3_WIR, A3_ARB) < 8) a3_brut(&W, A3_ARB);
        else if (brut >= 2 && a3_zahl(&W, A3_WIR, A3_MAJOR) < 6) a3_brut(&W, A3_MAJOR);
        else a3_brut(&W, A3_SOLD);
        int ziel = mission == 3 ? W.rot_bau : -1;
        if (mission == 2) for (int i = 0; i < A3_MAXE; i++) if (W.e[i].lebt && W.e[i].art == A3_GROSSE) ziel = a3_kachel(&W.e[i]);
        if (mission > 1 && !angriff && a3_zahl(&W, A3_WIR, A3_SOLD) + 3 * a3_zahl(&W, A3_WIR, A3_MAJOR) >= (mission == 2 ? 20 : 18)) { weg_markieren(ziel); angriff = 1; }
        if (angriff && t % (10 * A3_HZ) == 0 && a3_weg(&W, ziel)[W.thron + 2 * A3_B] != 0xFFFF) {
            for (int i = 0; i < A3_MAXE; i++) W.e[i].gewaehlt = W.e[i].lebt && W.e[i].seite == A3_WIR && W.e[i].art != A3_ARB;
            a3_schicken(&W, ziel);
        }
    }
    printf("Mission %d Saat %u: ende=%d nach %d s, gesammelt=%d, Koenigin=%d, Ameisen=%d, erlegt=%d, Wellen=%d, Kammern B%d L%d\n",
           mission, saat, W.ende, W.tick / A3_HZ, W.gesammelt, W.koenigin_hp, a3_zahl(&W, A3_WIR, -1), W.kills, W.welle, a3_kammern(&W, A3_BRUT), a3_kammern(&W, A3_LAGER));
}
int main(void) {
    a3_neues_spiel(&W, 1, 1);
    pruefe(a3_zahl(&W, A3_WIR, -1) == 7, "Start: 7 Ameisen");
    pruefe(a3_brut(&W, A3_MAJOR) == A3F_STUFE, "Major erst mit zwei Brutkammern");
    pruefe(a3_brut(&W, A3_ARB) == A3_OK && W.nahrung == 50, "Brut kostet Nahrung");
    pruefe(a3_kammer_bauen(&W, W.thron, A3_BRUT) == A3F_ORT, "keine Kammer auf dem Thron");
    int k = 14 * A3_B + 14; W.marke[k] = 1; int art = W.art[k];
    for (int t = 0; t < 40 * A3_HZ; t++) a3_schritt(&W);
    pruefe(art == A3_ERDE ? W.art[k] == A3_GANG : 1, "markierte Erde wird abgegraben");
    pruefe(W.gesammelt > 0, "Arbeiterinnen bringen Nahrung");
    for (int m = 1; m <= 3; m++) {
        int gewonnen = 0;
        for (uint32_t s = 1; s <= 5; s++) { spiele(m, s * 77, 25); gewonnen += W.ende == 1; }
        char t[64]; snprintf(t, sizeof t, "Mission %d ist gewinnbar (%d von 5)", m, gewonnen);
        pruefe(gewonnen >= 3, t);
    }
    /* ohne jedes Zutun geht die Kolonie irgendwann unter */
    a3_neues_spiel(&W, 3, 5);
    for (int t = 0; t < 30 * 60 * A3_HZ && !W.ende; t++) a3_schritt(&W);
    pruefe(W.ende == 2, "wer nichts tut, verliert");
    printf(fehler ? "%d FEHLER\n" : "Alles in Ordnung\n", fehler);
    return fehler != 0;
}
