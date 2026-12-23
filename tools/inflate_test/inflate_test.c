/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Rechnertest: kernel/inflate.c gegen zlib/gzip.  gcc -w -Ikernel -o /tmp/inflatetest tools/inflate_test/inflate_test.c kernel/inflate.c -lz && /tmp/inflatetest */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>
#include "inflate.h"
static int fehler = 0;
#define PRUEFE(b, m) do { if (!(b)) { printf("FEHLER: %s (Zeile %d)\n", m, __LINE__); fehler++; } } while (0)
static void test(const char* name, const uint8_t* d, uint32_t n, int level, int wb, int modus) {
    uLongf cn = compressBound(n) + 64; uint8_t* c = malloc(cn);
    z_stream z; memset(&z, 0, sizeof z); deflateInit2(&z, level, Z_DEFLATED, wb, 8, Z_DEFAULT_STRATEGY);
    z.next_in = (Bytef*)d; z.avail_in = n; z.next_out = c; z.avail_out = cn; deflate(&z, Z_FINISH); cn = z.total_out; deflateEnd(&z);
    uint8_t* o = malloc(n + 16); uint32_t on = 0;
    int r = inflate_entpacken(c, (uint32_t)cn, o, n + 16, &on, modus);
    char m[160]; snprintf(m, sizeof m, "%s level %d wb %d: r=%d n=%u/%u", name, level, wb, r, on, n);
    PRUEFE(r == 0 && on == n && !memcmp(o, d, n), m);
    /* zu kleine Ausgabe: abgeschnitten, kein Absturz, Praefix stimmt */
    if (n > 10) { uint32_t kl = n / 2; int r2 = inflate_entpacken(c, (uint32_t)cn, o, kl, &on, modus); PRUEFE(r2 == 1 && on == kl && !memcmp(o, d, kl), "abgeschnitten"); }
    /* abgebrochene Eingabe: Fehler, Praefix gueltig */
    if (cn > 20) { int r3 = inflate_entpacken(c, (uint32_t)cn / 2, o, n + 16, &on, modus); PRUEFE(r3 != 0 && on <= n && !memcmp(o, d, on), "abgebrochene Eingabe"); }
    free(c); free(o);
}
int main(void) {
    srand(7);
    uint32_t sizes[] = { 0, 1, 5, 100, 1000, 65535, 65536, 300000, 5000000 };
    for (unsigned si = 0; si < sizeof sizes / sizeof sizes[0]; si++) {
        uint32_t n = sizes[si]; uint8_t* d = malloc(n + 1);
        for (int art = 0; art < 3; art++) {
            for (uint32_t i = 0; i < n; i++) d[i] = art == 0 ? (uint8_t)rand() : art == 1 ? (uint8_t)("hallo welt, dies ist ein test "[i % 30]) : (uint8_t)((i * 7 + (i >> 9)) ^ (rand() % 16 == 0 ? rand() : 0));
            for (int level = 0; level <= 9; level += 3) { test("gzip", d, n, level, 31, 0); test("zlib", d, n, level, 15, 1); test("roh", d, n, level, -15, 2); test("auto-gzip", d, n, level, 31, 2); }
        }
        free(d);
    }
    printf(fehler ? "FEHLER: %d\n" : "ALLE TESTS OK\n", fehler);
    return fehler != 0;
}
