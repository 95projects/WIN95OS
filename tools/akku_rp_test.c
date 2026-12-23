/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Host-Test fuer kernel/akku_rp.h:  gcc -O2 -Wall -Wextra -iquote kernel -o /tmp/akku_rp_test tools/akku_rp_test.c && /tmp/akku_rp_test */
#include <stdio.h>
#include <string.h>
#include "akku_rp.h"

static int fehler = 0, pruef = 0;
#define PR(b, msg) do { pruef++; if (!(b)) { fehler++; printf("FEHLER: %s\n", msg); } } while (0)

static void zeile(const char* z, int ok, int mv, int ma) {
    int v = -1, a = -1; int r = akku_rp_zeile(z, &v, &a);
    PR(r == ok, z);
    if (ok && r) { PR(v == mv, z); PR(a == ma, z); }
}

int main(void) {
    zeile("W95AKKU 1 11830 -420", 1, 11830, -420);
    zeile("W95AKKU 1 12600 1500\r", 1, 12600, 1500);
    zeile("W95AKKU 1 9000 0", 1, 9000, 0);
    zeile("W95AKKU 1 11830 +35", 1, 11830, 35);
    zeile("W95AKKU 2 11830 -420", 0, 0, 0);       /* andere Version */
    zeile("W95AKKU 1 11830", 0, 0, 0);            /* Strom fehlt */
    zeile("W95AKKU 1 11830 -420 x", 0, 0, 0);     /* Rest */
    zeile("W95AKKU 1 abc 5", 0, 0, 0);
    zeile("W95AKKU 1 2999 0", 0, 0, 0);           /* unplausibel niedrig */
    zeile("W95AKKU 1 20001 0", 0, 0, 0);
    zeile("W95AKKU 1 11830 31000", 0, 0, 0);
    zeile("W95AKKU 1 11830  5", 0, 0, 0);         /* zwei Leerzeichen */
    zeile("", 0, 0, 0);
    zeile("hello", 0, 0, 0);
    zeile("W95AKKU 1 99999999999 5", 0, 0, 0);
    /* Kennlinie: monoton steigend, Grenzen */
    PR(akku_rp_prozent(8000) == 0, "leer");
    PR(akku_rp_prozent(9000) == 0, "9.0 V = 3.0 V/Zelle");
    PR(akku_rp_prozent(12600) == 100, "voll");
    PR(akku_rp_prozent(15000) == 100, "darueber");
    PR(akku_rp_prozent(11100) == 50, "3.7 V/Zelle = 50 %");
    int letzte = -1;
    for (int mv = 8000; mv <= 13000; mv += 10) { int p = akku_rp_prozent(mv); PR(p >= letzte && p >= 0 && p <= 100, "monoton"); letzte = p; }
    printf("%d Pruefungen, %d Fehler\n", pruef, fehler);
    if (!fehler) printf("alles ok\n");
    return fehler != 0;
}
