/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * sudokukern.h — Rechenkern fuer Sudoku (header-only, ohne OS-Abhaengigkeit, am PC getestet).
 * Loeser: Backtracking mit Bitmasken und "wenigste Kandidaten zuerst", zaehlt Loesungen bis 2.
 * Erzeuger: zufaellig volles Gitter, dann in zufaelliger Reihenfolge Felder entfernen, solange die
 * Loesung eindeutig bleibt, bis die Zielzahl an Vorgaben erreicht ist (schwer: bestmoeglich).
 */
#ifndef SUDOKUKERN_H
#define SUDOKUKERN_H
#include <stdint.h>

#define SK_LEICHT 0
#define SK_MITTEL 1
#define SK_SCHWER 2
static const int SK_ZIEL[3] = { 40, 32, 26 };      /* angestrebte Vorgaben */

static uint32_t sk_rs = 2463534242u;
static uint32_t sk_rnd(void) { sk_rs ^= sk_rs << 13; sk_rs ^= sk_rs >> 17; sk_rs ^= sk_rs << 5; return sk_rs; }
static void sk_seed(uint32_t s) { sk_rs = s ? s : 2463534242u; for (int i = 0; i < 8; i++) sk_rnd(); }

static int sk_pop(unsigned v) { int n = 0; while (v) { v &= v - 1; n++; } return n; }
static int sk_box(int i) { return (i / 27) * 3 + (i % 9) / 3; }

typedef struct { uint16_t z[9], s[9], b[9]; int8_t g[81]; long knoten; long limit; int zaehler; int max; } sk_st_t;

static void sk_rein(sk_st_t* st, const int8_t* g) {
    for (int i = 0; i < 9; i++) st->z[i] = st->s[i] = st->b[i] = 0;
    for (int i = 0; i < 81; i++) {
        st->g[i] = g[i];
        if (g[i]) { uint16_t m = (uint16_t)(1u << g[i]); st->z[i / 9] |= m; st->s[i % 9] |= m; st->b[sk_box(i)] |= m; }
    }
    st->knoten = 0; st->zaehler = 0;
}
/* zaehlt Loesungen bis st->max; Rueckgabe 1 = Abbruch wegen Knotenlimit */
static int sk_suche(sk_st_t* st, int zufall, int8_t* erste) {
    if (++st->knoten > st->limit) return 1;
    int best = -1, bn = 10; uint16_t bm = 0;
    for (int i = 0; i < 81; i++) if (!st->g[i]) {
        uint16_t used = st->z[i / 9] | st->s[i % 9] | st->b[sk_box(i)];
        uint16_t fr = (uint16_t)(~used & 0x3FE);
        int n = sk_pop(fr);
        if (n < bn) { bn = n; best = i; bm = fr; if (n <= 1) break; }
    }
    if (best < 0) {
        if (st->zaehler == 0 && erste) for (int i = 0; i < 81; i++) erste[i] = st->g[i];
        st->zaehler++;
        return 0;
    }
    if (bn == 0) return 0;
    int ziffern[9], n = 0;
    for (int d = 1; d <= 9; d++) if (bm & (1u << d)) ziffern[n++] = d;
    if (zufall) for (int i = n - 1; i > 0; i--) { int j = (int)(sk_rnd() % (uint32_t)(i + 1)); int t = ziffern[i]; ziffern[i] = ziffern[j]; ziffern[j] = t; }
    for (int k = 0; k < n; k++) {
        int d = ziffern[k]; uint16_t m = (uint16_t)(1u << d);
        st->g[best] = (int8_t)d; st->z[best / 9] |= m; st->s[best % 9] |= m; st->b[sk_box(best)] |= m;
        int r = sk_suche(st, zufall, erste);
        st->g[best] = 0; st->z[best / 9] &= (uint16_t)~m; st->s[best % 9] &= (uint16_t)~m; st->b[sk_box(best)] &= (uint16_t)~m;
        if (r) return r;
        if (st->zaehler >= st->max) return 0;
    }
    return 0;
}
/* Anzahl der Loesungen (max. 'max'); -1 = Limit erreicht (unklar) */
static int sk_loesungen(const int8_t* g, int max, int8_t* erste) {
    sk_st_t st; sk_rein(&st, g); st.max = max; st.limit = 300000;
    if (sk_suche(&st, 0, erste)) return -1;
    return st.zaehler;
}

/* gibt Raetsel p und Loesung l; Rueckgabe = tatsaechliche Anzahl Vorgaben */
static int sk_erzeugen(int stufe, int8_t* p, int8_t* l) {
    int8_t leer[81]; for (int i = 0; i < 81; i++) leer[i] = 0;
    sk_st_t st; sk_rein(&st, leer); st.max = 1; st.limit = 1000000;
    sk_suche(&st, 1, l);
    for (int i = 0; i < 81; i++) p[i] = l[i];
    int ord[81]; for (int i = 0; i < 81; i++) ord[i] = i;
    for (int i = 80; i > 0; i--) { int j = (int)(sk_rnd() % (uint32_t)(i + 1)); int t = ord[i]; ord[i] = ord[j]; ord[j] = t; }
    int vorgaben = 81, ziel = SK_ZIEL[stufe];
    for (int k = 0; k < 81 && vorgaben > ziel; k++) {
        int c = ord[k]; int8_t alt = p[c];
        p[c] = 0;
        if (sk_loesungen(p, 2, 0) != 1) p[c] = alt; else vorgaben--;
    }
    return vorgaben;
}
#endif
