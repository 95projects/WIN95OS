/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "oauth_fang.h"
#include <stdint.h>
#define OF_URL 2300
static char of_url[OF_URL], of_anfang[96], of_erg[OF_URL];
static volatile int of_zustand;     /* 0 aus, 1 Auftrag vorgemerkt (Browser oeffnet), 2 wartet auf Abfang, 3 abgefangen */
static volatile int of_schliessen;
static void kop(char* d, const char* s, int cap) { int i = 0; while (s[i] && i < cap - 1) { d[i] = s[i]; i++; } d[i] = 0; }
static int beginnt(const char* s, const char* p) { while (*p) { if (*s != *p) return 0; s++; p++; } return 1; }
static int laenge(const char* s) { int n = 0; while (s[n]) n++; return n; }
void oauth_fang_start(const char* url, const char* anfang) {
    kop(of_url, url, sizeof of_url); kop(of_anfang, anfang, sizeof of_anfang); of_erg[0] = 0; of_schliessen = 0; of_zustand = 1;
}
int oauth_fang_ergebnis(char* buf, int max) {
    if (of_zustand == 3) { int n = laenge(of_erg); if (n >= max) n = max - 1; for (int i = 0; i < n; i++) buf[i] = of_erg[i]; buf[n] = 0; return n; }
    return of_zustand ? -1 : -2;
}
void oauth_fang_ende(void) { of_zustand = 0; of_url[0] = of_anfang[0] = of_erg[0] = 0; }
int oauth_fang_pruefen(const char* url) {
    if (of_zustand != 2 && of_zustand != 1) return 0;
    if (!of_anfang[0] || !beginnt(url, of_anfang)) return 0;
    kop(of_erg, url, sizeof of_erg); of_zustand = 3; of_schliessen = 1; return 1;
}
int oauth_fang_auftrag(char* url, int max) {
    if (of_zustand != 1) return 0;
    kop(url, of_url, max); of_zustand = 2; return laenge(url);
}
int oauth_fang_schliessen_noetig(void) { if (of_schliessen) { of_schliessen = 0; return 1; } return 0; }
