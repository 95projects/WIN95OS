/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2027 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* PC-Pruefung des Verkehrs: gcc -O1 -g -fsanitize=address,undefined -I userlib -o /tmp/vkt tools/fz3_verkehr_test.c -lm && /tmp/vkt */
#include <stdio.h>
#include <string.h>
#include "fz3verkehr.h"
static int fehler;
#define PRUEF(b, t) do { if (b) printf("ok    %s\n", t); else { printf("FEHLT %s\n", t); fehler++; } } while (0)
static vk_welt V; static f3_welt P;
static void spieler(float x, float z, int typ) {
    memset(&P, 0, sizeof P); f3_strecke_bauen(&P, F3_STADT); f3_auto_bauen(&P, &F3_TYP[typ], x, z);
    for (int i = 0; i < 90; i++) f3_schritt(&P, 1.0f / 60);
}
int main(void) {
    /* Verkehr allein: 4 Minuten, Spieler steht abseits */
    spieler(40, 8.5f - 1.0f, 0); vk_start(&V, 7, 40, 7);
    float weg[VK_AUTOS] = { 0 }, lx[VK_AUTOS], lz[VK_AUTOS];
    for (int i = 0; i < VK_AUTOS; i++) { lx[i] = V.a[i].x; lz[i] = V.a[i].z; }
    int im_haus = 0, geister = 0; float laengste = 0, st[VK_AUTOS] = { 0 };
    for (int s = 0; s < 60 * 240; s++) {
        vk_schritt(&V, &P, 1.0f / 60);
        for (int i = 0; i < VK_AUTOS; i++) {
            vk_auto* a = &V.a[i];
            float dx = a->x - lx[i], dz = a->z - lz[i], d = f3_sqrt(dx * dx + dz * dz);
            if (d < 2) weg[i] += d;
            lx[i] = a->x; lz[i] = a->z;
            f3_box b[6]; int n = f3_stadt_boxen(a->x, a->z, b);
            for (int q = 0; q < n; q++) if (a->x > b[q].x0 && a->x < b[q].x1 && a->z > b[q].z0 && a->z < b[q].z1) im_haus++;
            if (a->geist > 2.98f) geister++;
            if (a->v < 0.3f) { st[i] += 1.0f / 60; if (st[i] > laengste) laengste = st[i]; } else st[i] = 0;
        }
    }
    float mittel = 0; for (int i = 0; i < VK_AUTOS; i++) mittel += weg[i]; mittel /= VK_AUTOS;
    printf("      mittlerer Weg %.0f m in 240 s, laengster Halt %.0f s, %d mal durchgefahren, %d Unfaelle\n", mittel, laengste, geister, V.unfaelle);
    PRUEF(mittel > 800, "der Verkehr kommt voran");
    PRUEF(im_haus == 0, "kein Auto im Haus");
    PRUEF(laengste < 40, "niemand steht ewig");

    /* Ampel: beide Richtungen nie gleichzeitig frei */
    int beide = 0; for (V.zeit = 0; V.zeit < 40; V.zeit += 0.1f) for (int i = 1; i < 5; i++) if (vk_ampel(&V, i, 2, 0) < 2 && vk_ampel(&V, i, 2, 1) < 2) beide++;
    PRUEF(!beide, "Ampeln geben nie beide Richtungen frei");
    /* Auffahren: stehendes Verkehrsauto direkt vor dem Spieler, Spieler mit 20 m/s (jeder spuert davon die Haelfte) */
    spieler(100, 162.5f, 0); vk_start(&V, 9, 100, 162.5f);
    for (int i = 0; i < VK_AUTOS; i++) { V.a[i].x = 300; V.a[i].z = 2.5f + i * 0.01f; V.a[i].v = 0; V.a[i].v0 = 0; }
    V.a[0].x = 125; V.a[0].z = 162.5f; V.a[0].hx = 1; V.a[0].hz = 0; V.a[0].ri = 0; V.a[0].li = 3; V.a[0].lj = 2;
    for (int i = 0; i < P.nk; i++) P.k[i].vx = 20; for (int i = 0; i < P.nr; i++) P.r[i].om = 20 / P.r[i].r;
    int weich = 0; float nah = 1e9f;
    for (int s = 0; s < 180; s++) {
        vk_schritt(&V, &P, 1.0f / 60);
        if (V.a[0].weich >= 0) { weich = 1; float x, z, hx, hz, sp; vk_lage(&V.s[V.a[0].weich].w, &x, &z, &hx, &hz, &sp);
            float px, py, pz, vx, vy, vz; f3_schwerpunkt(&P, &px, &py, &pz, &vx, &vy, &vz); if (x - px < nah) nah = x - px; }
    }
    float x, z, hx, hz, sp = 0; float gx = 0;
    if (V.a[0].weich >= 0) { vk_lage(&V.s[V.a[0].weich].w, &x, &z, &hx, &hz, &sp); gx = x; }
    printf("      Schaden Spieler %.0f %%, Gegner %.0f %%, kleinster Abstand %.1f m, Gegner steht bei x=%.1f\n",
           P.dmg_prozent, V.a[0].weich >= 0 ? V.s[V.a[0].weich].w.dmg_prozent : -1, nah, gx);
    PRUEF(weich, "nahes Auto wird zum Weichkoerper");
    PRUEF(P.dmg_prozent > 3 && V.a[0].weich >= 0 && V.s[V.a[0].weich].w.dmg_prozent > 3, "beide bekommen Beulen");
    PRUEF(nah > 2.0f, "sie fahren nicht durcheinander hindurch");
    PRUEF(gx > 126 && V.unfaelle >= 1, "der Getroffene wird weggeschoben, Unfall gezaehlt");
    PRUEF(!P.nan_reset && (V.a[0].weich < 0 || !V.s[V.a[0].weich].w.nan_reset), "keine entgleiste Rechnung");
    /* Seitenaufprall und Frontalaufprall mit allen Fahrzeugen: stabil? */
    int stabil = 1;
    for (int typ = 0; typ < 3; typ++) for (int ri = 0; ri < 4; ri++) {
        spieler(100, 162.5f, typ); vk_start(&V, 3, 100, 162.5f);
        for (int i = 0; i < VK_AUTOS; i++) { V.a[i].x = 300; V.a[i].z = 2.5f + i * 0.01f; V.a[i].v = 0; V.a[i].v0 = 0; }
        V.a[0].x = 112; V.a[0].z = 162.5f; V.a[0].ri = ri; V.a[0].hx = VK_DX[ri]; V.a[0].hz = VK_DZ[ri]; V.a[0].li = 3; V.a[0].lj = 2;
        for (int i = 0; i < P.nk; i++) P.k[i].vx = 35; for (int i = 0; i < P.nr; i++) P.r[i].om = 35 / P.r[i].r;
        for (int s = 0; s < 240; s++) vk_schritt(&V, &P, 1.0f / 60);
        if (P.nan_reset) stabil = 0;
        for (int i = 0; i < P.nk; i++) if (!f3_ok(P.k[i].x) || f3_abs(P.k[i].y) > 30) stabil = 0;
    }
    PRUEF(stabil, "Aufprall mit 126 km/h bleibt stabil (alle Fahrzeuge, alle Richtungen)");
    /* Haus: gegen die Wand fahren */
    spieler(100, 162.5f, 0);
    for (int i = 0; i < P.nk; i++) P.k[i].vz = 12;
    for (int s = 0; s < 120; s++) f3_schritt(&P, 1.0f / 60);
    float cx, cy, cz, vx, vy, vz; f3_schwerpunkt(&P, &cx, &cy, &cz, &vx, &vy, &vz);
    PRUEF(cz < 169.5f, "Hauswaende sind fest");
    printf(fehler ? "%d FEHLER\n" : "Alles in Ordnung\n", fehler);
    return fehler != 0;
}
