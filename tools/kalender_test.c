/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Host-Test fuer userlib/kalenderkern.h:  gcc -I userlib -o /tmp/kt tools/kalender_test.c && /tmp/kt  (vergleicht mit Python) */
#include <stdio.h>
#include "kalenderkern.h"
int main(void) {
    for (int j = 1990; j <= 2060; j++) {
        int om, od; kal_ostern(j, &om, &od);
        printf("O %d %d %d\n", j, om, od);
        for (int m = 1; m <= 12; m++) for (int d = 1; d <= kal_monatstage(j, m); d++) {
            int kj; int kw = kal_kw(j, m, d, &kj);
            const char* f = kal_feiertag(j, m, d);
            printf("D %d %d %d %d %d %d %s\n", j, m, d, kal_wochentag(j, m, d), kw, kj, f ? f : "-");
        }
    }
    int j = 2026, m = 10, d = 4; kal_addiere(&j, &m, &d, 100); printf("A %d %d %d\n", j, m, d);
    j = 2026; m = 3; d = 2; kal_addiere(&j, &m, &d, -3); printf("A %d %d %d\n", j, m, d);
    j = 2024; m = 3; d = 1; kal_addiere(&j, &m, &d, -1); printf("A %d %d %d\n", j, m, d);
    j = 2026; m = 1; d = 1; kal_addiere(&j, &m, &d, -400); printf("A %d %d %d\n", j, m, d);
    j = 2026; m = 12; d = 31; kal_addiere(&j, &m, &d, 1); printf("A %d %d %d\n", j, m, d);
    return 0;
}
