/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Minimaler Ersatz fuer file(1): meldet nur ELF 32/64 Bit (Steam-Laufzeit, setup.sh nutzt "file -L"). Eigener Code. */
#include <stdio.h>
#include <string.h>
int main(int argc, char **argv) {
    int rc = 0;
    for (int i = 1; i < argc; i++) {
        if (argv[i][0] == '-' && argv[i][1]) continue;   /* -L, -b, ... */
        FILE *f = fopen(argv[i], "rb");
        unsigned char h[20];
        if (!f) { printf("%s: cannot open `%s' (No such file or directory)\n", argv[i], argv[i]); rc = 1; continue; }
        size_t n = fread(h, 1, sizeof h, f); fclose(f);
        if (n >= 18 && !memcmp(h, "\x7f" "ELF", 4)) {
            int t = h[16] | (h[17] << 8);
            printf("%s: ELF %s-bit %s %s\n", argv[i], h[4] == 2 ? "64" : "32", h[5] == 2 ? "MSB" : "LSB",
                   t == 3 ? "shared object" : t == 2 ? "executable" : t == 1 ? "relocatable" : "file");
        } else printf("%s: data\n", argv[i]);
    }
    return rc;
}
