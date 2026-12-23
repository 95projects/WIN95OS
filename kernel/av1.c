/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * Win95OS - AV1-Decoder. Eigene Umsetzung nach der AV1-Bitstrom-Spezifikation (AOMedia); Verhalten bitgenau wie die Referenz.
 * Die Tabellen (av1_tab.inc, av1_cdf.inc) sind erzeugt (tools/av1/). Siehe av1.h fuer den Umfang.
 */
#ifdef AV1_HOST
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <stddef.h>
#define A_ALLOC(n) calloc(1, (n))
#define A_FREE(p)  free(p)
#else
#include "heap.h"
#include "string.h"
#include <stddef.h>
static void* a_calloc(unsigned long n) { void* p = kmalloc(n); if (p) memset(p, 0, n); return p; }
#define A_ALLOC(n) a_calloc(n)
#define A_FREE(p)  kfree(p)
#endif
#include "av1.h"
#pragma GCC diagnostic ignored "-Wunused-function"

#include "av1_def.inc"
#include "av1_tab.inc"
#include "av1_cdf.inc"
#include "av1_ctx.inc"
#include "av1_ec.inc"
#include "av1_hdr.inc"
#include "av1_blk.inc"
#include "av1_recon.inc"
#include "av1_intra.inc"
#include "av1_inter.inc"
#include "av1_post.inc"
#include "av1_fg.inc"
#include "av1_frame.inc"
