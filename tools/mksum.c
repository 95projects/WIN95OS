/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * mksum -- schreibt die Win95OS-Pruefsummen-Begleitdatei (siehe boot/pruefsumme.h)
 *   mksum <datei> <summendatei>     schreibt "W95SUM1 <groesse> <crc32>"
 *   mksum -p <datei> <summendatei>  prueft nur (Exit 0 = passt)
 * Host-Werkzeug, wird vom Makefile gebaut; nicht Teil von Kernel/Live-Medium.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../boot/pruefsumme.h"

static unsigned char* lies(const char* p, unsigned long long* n) {
    FILE* f = fopen(p, "rb");
    if (!f) return 0;
    fseek(f, 0, SEEK_END); long l = ftell(f); fseek(f, 0, SEEK_SET);
    if (l < 0) { fclose(f); return 0; }   /* z.B. Pipe: keine Groesse ermittelbar */
    unsigned char* b = malloc(l > 0 ? (size_t)l : 1);
    if (!b || fread(b, 1, (size_t)l, f) != (size_t)l) { fclose(f); return 0; }
    fclose(f);
    *n = (unsigned long long)l;
    return b;
}

int main(int argc, char** argv) {
    int pruefen = (argc == 4 && strcmp(argv[1], "-p") == 0);
    if (!pruefen && argc != 3) { fprintf(stderr, "usage: mksum [-p] <datei> <summendatei>\n"); return 2; }
    const char* datei = argv[pruefen ? 2 : 1];
    const char* sum = argv[pruefen ? 3 : 2];
    unsigned long long n;
    unsigned char* d = lies(datei, &n);
    if (!d) { fprintf(stderr, "mksum: %s nicht lesbar\n", datei); return 1; }
    struct ps_summe s, soll;
    ps_berechnen(d, n, &s);
    if (pruefen) {
        unsigned long long sn;
        unsigned char* t = lies(sum, &sn);
        int r = ps_pruefen(d, n, (const char*)t, t ? sn : 0, &soll, &s);
        printf("%s: %s (Datei %llu Bytes CRC %08X)\n", datei,
               r == PS_OK ? "OK" : r == PS_FEHLT ? "keine/unlesbare Summe" : "FALSCH", s.groesse, s.crc);
        return r == PS_OK ? 0 : 1;
    }
    char z[64];
    int l = ps_format(&s, z);
    FILE* f = fopen(sum, "wb");
    if (!f || fwrite(z, 1, (size_t)l, f) != (size_t)l) { fprintf(stderr, "mksum: %s nicht schreibbar\n", sum); return 1; }
    fclose(f);
    return 0;
}
