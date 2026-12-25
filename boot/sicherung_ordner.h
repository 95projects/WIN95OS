/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef SICHERUNG_ORDNER_H
#define SICHERUNG_ORDNER_H

/*
 * Sicherungsstaende von Kernel und Bootloader (reines C: Kernel, Loader, Bootmanager).
 *
 *   \WIN95OS\SICHERUNG\Sicherung_JJJJ-MM-TT_hh-mm-ss\ KERNEL.BIN KERNEL.SUM BOOTX64.EFI BOOTX64.SUM
 *                                                     STAND.DAT VERSION.TXT
 *
 * Bis v0.3.1 lagen die Dateien direkt in \WIN95OS\SICHERUNG\; eine solche alte Sicherung zaehlt als aeltester Stand.
 * Die Namen sortieren sich von selbst nach der Zeit.
 */
#define SG_NAME_N 29   /* Laenge von "Sicherung_JJJJ-MM-TT_hh-mm-ss" */

static inline int sg_zeichen_passt(int i, unsigned c) {
    char m = "Sicherung_####-##-##_##-##-##"[i];
    if (m == '#') return c >= '0' && c <= '9';
    if (c >= 'A' && c <= 'Z') c += 32;
    if (m >= 'A' && m <= 'Z') m += 32;
    return c == (unsigned)m;
}

/* Versionsmarke "W95VERSION:x.y.z\0" im Kernel, stueckweise suchbar. */
struct sg_vsuche { int treffer, n, fertig; char v[16]; };

static inline void sg_vsuchen(struct sg_vsuche* s, const unsigned char* d, unsigned long long len) {
    static const char marke[] = "W95VERSION:";
    for (unsigned long long i = 0; i < len && !s->fertig; i++) {
        unsigned char c = d[i];
        if (s->treffer < 11) {
            if (c == (unsigned char)marke[s->treffer]) s->treffer++;
            else s->treffer = (c == 'W');
        } else if ((c >= '0' && c <= '9') || (c == '.' && s->n > 0)) {
            if (s->n < 15) s->v[s->n++] = (char)c;
        } else if (c == 0 && s->n > 0) {
            s->v[s->n] = 0;
            s->fertig = 1;
        } else {
            s->treffer = (c == 'W');
            s->n = 0;
        }
    }
}

#endif
