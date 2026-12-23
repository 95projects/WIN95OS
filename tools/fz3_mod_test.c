/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* PC-Test Fahrzeug-Mods: gcc -O2 -w -I userlib -o /tmp/fzm tools/fz3_mod_test.c -lm && /tmp/fzm */
#include <stdio.h>
#include <string.h>
#include "../userlib/fz3mod.h"
static f3_welt W; static int fehler = 0;
static void pruefe(const char* titel, const f3_typ* t, int strecke) {
    memset(&W, 0, sizeof W);
    f3_strecke_bauen(&W, strecke); f3_auto_bauen(&W, t, 20, strecke == 3 ? f3_strasse_z(20) : 0);
    for (int i = 0; i < 180; i++) f3_schritt(&W, 1.0f / 60);
    float d0 = W.dmg_prozent;
    W.gas = 1; for (int i = 0; i < 60 * 12; i++) { f3_schritt(&W, 1.0f / 60); if (W.nan_reset) break; }
    float x, y, z, vx, vy, vz; f3_schwerpunkt(&W, &x, &y, &z, &vx, &vy, &vz);
    int ok = !W.nan_reset && x == x && y > -30 && y < 60 && d0 < 1.0f;
    printf("%-12s s%d: ruhe-schaden %.2f%% nach 12s x=%.0f y=%.2f v=%.0f km/h nan=%d %s\n", titel, strecke, d0, x, y,
           f3_sqrt(vx*vx+vy*vy+vz*vz)*3.6f, W.nan_reset, ok ? "ok" : "FEHLER");
    if (!ok) fehler++;
}
int main(void) {
    FILE* f = fopen("paket/mod/BEISPIEL.FZG", "r"); char tx[2048]; int n = fread(tx, 1, 2047, f); fclose(f);
    f3_typ t; char nm[F3_MOD_NAME]; int hw;
    int r = f3_mod_lesen(tx, n, &t, nm, &hw);
    printf("Beispiel: r=%d name=%s hinweise=%d masse=%.0f vmax=%.1f farbe=%06X uh2=%.2f allrad=%d gl=%d,%d,%d\n", r, nm, hw, t.masse, t.vmax, t.lack, t.uh[2], t.allrad, t.gl_seite, t.gl_front, t.gl_heck);
    if (r || hw || strcmp(nm, "Buggy") || t.allrad != 1 || t.lack != 0xE07818 || t.gl_seite != -1) { printf("FEHLER Beispiel\n"); fehler++; }
    f = fopen("paket/mod/VORLAGE.TXT", "r"); n = fread(tx, 1, 2047, f); fclose(f);
    r = f3_mod_lesen(tx, n, &t, nm, &hw);
    printf("Vorlage: r=%d hinweise=%d vmax=%.1f\n", r, hw, t.vmax);
    if (r || hw) { printf("FEHLER Vorlage\n"); fehler++; }
    /* kaputte Eingaben */
    const char* bad[] = { "", "# nur Kommentar\n", "Masse=abc\n", "Name=\n", "name = X\r\nmasse=99999\r\nSpitze=99,5\r\nFarbe=zz\r\nOberkante=1,2\r\nquatsch\r\n" };
    for (int i = 0; i < 5; i++) { r = f3_mod_lesen(bad[i], strlen(bad[i]), &t, nm, &hw); printf("bad%d: r=%d hw=%d masse=%.0f vmax=%.1f\n", i, r, hw, t.masse, t.vmax); }
    if (t.masse != 2500) { printf("FEHLER Klemmen\n"); fehler++; }
    /* Extreme Ecken: alles minimal / alles maximal */
    static char nb[F3_MOD_NAME];
    const char* mn = "Name=Min\nLaenge=0.1\nHoehe=0.1\nBreite=0.1\nMasse=1\nMoment=1\nRadradius=0.01\nBodenhoehe=0\nFeder=1\nDaempfung=1\nBremse=1\nSpitze=1\nSteife=0\nOberkante=0,0,0,0,0\n";
    const char* mx = "Name=Max\nLaenge=9\nHoehe=9\nBreite=9\nMasse=99999\nMoment=99999\nRadradius=9\nBodenhoehe=9\nFeder=9999999\nDaempfung=999999\nBremse=999999\nSpitze=9999\nSteife=99\nOberkante=9,9,9,9,9\nAllrad=1\n";
    const char* sw = "Name=SchwerLeicht\nMasse=4000\nFeder=20000\nDaempfung=1000\nRadradius=0.6\nBodenhoehe=0.25\nAllrad=1\nMoment=1500\nHoehe=1.6\n";
    const char* lw = "Name=Leicht\nMasse=400\nFeder=120000\nDaempfung=9000\nRadradius=0.22\nBodenhoehe=0.7\nSteife=0.6\nHoehe=0.5\nSpitze=250\n";
    const char* L[] = { mn, mx, sw, lw };
    for (int i = 0; i < 4; i++) { f3_mod_lesen(L[i], strlen(L[i]), &t, nb, &hw); for (int s = 0; s < 4; s++) pruefe(nb, &t, s); }
    { const char* li = "Name=L\nOberkante=1,05;1.5,1.5,1.0,0.9\nFenster=2,-1,3\n"; r = f3_mod_lesen(li, strlen(li), &t, nb, &hw);
      printf("Liste: hw=%d uh0=%.2f gl=%d,%d,%d\n", hw, t.uh[0], t.gl_seite, t.gl_front, t.gl_heck);
      if (hw || t.gl_seite != 2 || t.gl_front != -1 || t.gl_heck != 3) { printf("FEHLER Liste\n"); fehler++; } }
    printf(fehler ? "FEHLER: %d\n" : "alles ok\n", fehler);
    return fehler != 0;
}
