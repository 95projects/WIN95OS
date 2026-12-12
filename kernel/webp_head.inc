/* SPDX-License-Identifier: MPL-2.0
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifdef WEBP_HOST
#define W_TICK() ((void)0)
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdio.h>
#define W_ALLOC(n) calloc(1, (n))
#define W_FREE(p) free(p)
#else
#include "heap.h"
#include "string.h"
#include "browserbild.h"
#include "netdev.h"
#define W_TICK() netdev_bg_schritt()
static void* w_alloc(unsigned long n) {      /* grosse Puffer aus dem Seitenspeicher, kleine vom Heap; vorn 16 Byte Kopf */
    uint64_t s = 0; unsigned char* p;
    if (n >= 65536) { p = (unsigned char*)browserbild_puffer(n + 16, &s); if (!p) return 0; memset(p, 0, n + 16); *(uint64_t*)p = s; *(uint64_t*)(p + 8) = 1; }
    else { p = (unsigned char*)kmalloc(n + 16); if (!p) return 0; memset(p, 0, n + 16); *(uint64_t*)p = 0; *(uint64_t*)(p + 8) = 0; }
    return p + 16;
}
static void w_free(void* q) { if (!q) return; unsigned char* p = (unsigned char*)q - 16; if (*(uint64_t*)(p + 8)) browserbild_puffer_frei(p, *(uint64_t*)p); else kfree(p); }
#define W_ALLOC(n) w_alloc(n)
#define W_FREE(p) w_free(p)
#endif
