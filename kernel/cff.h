/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef CFF_H
#define CFF_H
#include <stdint.h>

/* CFF-Umrisse (OpenType "CFF ", Type-2-Charstrings) -> Punkte im TrueType-Stil (quadratisch, mit An/Aus-Kurvenflag) */
#define CFF_FD_MAX 64
#define CFF_STACK 64

struct cff {
    const uint8_t* d; uint32_t n;       /* die "CFF "-Tabelle */
    uint32_t cs, gsubr, fdsel;
    int ncs, nfd, cid;
    uint32_t subr[CFF_FD_MAX];          /* lokale Subr-INDEX je Font-DICT (0 = keine) */
};
struct cff_out {
    int32_t* x; int32_t* y; uint8_t* an; int np, maxpt;
    int* ende; int nc, maxct;
};
int cff_init(struct cff* c, const uint8_t* d, uint32_t n);                 /* 1 = ok */
int cff_umriss(const struct cff* c, int glyph, struct cff_out* out);       /* haengt Punkte/Konturen an; 1 = ok (leere Glyphe auch) */
#endif
