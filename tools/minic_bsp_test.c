/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Testet alle eingebauten MiniC-Beispiele am PC (Grafik als Attrappe):
 *   gcc -O1 -Wall -I userlib -I kernel -o /tmp/bspt tools/minic_bsp_test.c -lm && /tmp/bspt        */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "minickern.h"
#include "minicbeispiele.h"
static uint64_t uhr; static int win, ops, keyn;
static void h_out(const char* s, int n) { (void)s; (void)n; }
static int h_gfx(int op, int a, int b, int c, int d, const char* s) {
    (void)a; (void)b; (void)c; (void)d; (void)s;
    if (op == MG_WINDOW) { win = 1; return 0; }
    if (op == MG_KEY) { static const int k[] = { 0, 0, 31, 0, 29, 0, 30, 0, 28 }; return k[(keyn++) % 9]; }
    if (op == MG_CLICK) return 0;
    if (op == MG_MOUSEX || op == MG_MOUSEY || op == MG_CLS) return 0;
    if (!win) return MG_KEIN_FENSTER;
    ops++; return 0;
}
static uint64_t h_ticks(void) { return uhr += 7; }
int main(void) {
    void* mem = calloc(1, mc_speicherbedarf()); mc_init(mem);
    mc.host.out = h_out; mc.host.gfx = h_gfx; mc.host.ticks = h_ticks;
    int fehler = 0;
    for (int i = 0; i < MC_BEISPIELE_N; i++) {
        win = ops = keyn = 0;
        int r = mc_compile(mc_beispiele[i].text, (int)strlen(mc_beispiele[i].text));
        if (r) { printf("%-32s COMPILE-FEHLER Zeile %d: %s\n", mc_beispiele[i].name, mc.err_line, mc.err); fehler++; continue; }
        int st = MC_RUN; long n = 0;
        while (n < 400) {
            st = mc_step(5000); n++;
            if (st == MC_DONE || st == MC_ERROR) break;
            if (st == MC_WAIT_INPUT) mc_input_geben(n % 2 ? "Anna" : "42", n % 2 ? 4 : 2);
        }
        printf("%-32s %s", mc_beispiele[i].name, st == MC_DONE ? "fertig" : st == MC_ERROR ? "LAUFZEITFEHLER" : "laeuft (Abbruch nach Schritten)");
        if (st == MC_ERROR) { printf(" Zeile %d: %s", mc.err_line, mc.err); fehler++; }
        printf("  [Zeichenbefehle: %d]\n", ops);
    }
    printf("%s\n", fehler ? "FEHLER" : "alle Beispiele ok");
    return fehler != 0;
}
