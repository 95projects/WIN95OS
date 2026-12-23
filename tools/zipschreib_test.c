/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Test fuer userlib/zipschreib.h am PC: packt die angegebenen Dateien in ein ZIP (Namen wie angegeben).
 *   gcc -O2 -I userlib -o /tmp/zst tools/zipschreib_test.c && /tmp/zst aus.zip datei1 datei2 ...
 * Gegenprobe z. B.: python3 -c "import zipfile;z=zipfile.ZipFile('aus.zip');print(z.testzip())" */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "zipschreib.h"
static int w(void* u, const void* d, uint32_t n) { return fwrite(d, 1, n, (FILE*)u) == n ? 0 : -1; }
static int s(void* u, uint64_t p) { return fseek((FILE*)u, (long)p, SEEK_SET); }
int main(int argc, char** argv) {
    if (argc < 3) return 2;
    FILE* f = fopen(argv[1], "wb"); if (!f) return 1;
    struct zs_speicher* sp = malloc(sizeof *sp); struct zs z;
    struct zs_ausgabe a = { w, s, f };
    zs_start(&z, sp, a);
    static uint8_t puf[200000];
    for (int i = 2; i < argc; i++) {
        int ordner = argv[i][strlen(argv[i]) - 1] == '/';
        if (ordner) { zs_eintrag(&z, argv[i], 0x5A92, 0x6000, 1, 0); zs_eintrag_ende(&z); continue; }
        FILE* e = fopen(argv[i], "rb"); if (!e) { perror(argv[i]); return 1; }
        size_t n = fread(puf, 1, sizeof puf, e);
        int packen = zs_lohnt(&z, puf, (uint32_t)n);
        zs_eintrag(&z, argv[i], 0x5A92, 0x6000, 0, packen);
        do { zs_daten(&z, puf, (uint32_t)n); n = fread(puf, 1, sizeof puf, e); } while (n > 0);
        fclose(e);
        if (zs_eintrag_ende(&z)) { printf("Fehler: %s\n", z.fehler); return 1; }
        printf("%s: %s\n", argv[i], packen ? "gepackt" : "gespeichert");
    }
    if (zs_ende(&z)) { printf("Fehler: %s\n", z.fehler); return 1; }
    fclose(f); return 0;
}
