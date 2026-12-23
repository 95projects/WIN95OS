/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Host-Ersatz fuer kernel/par.c: seriell, oder mit echten Threads wenn PAR=n gesetzt ist (prueft, dass parallele Ausfuehrung bitgleich ist) */
#include <pthread.h>
#include <stdlib.h>
typedef void (*par_fn)(void* ctx, int von, int bis);
struct pj { par_fn fn; void* ctx; int n, chunk; volatile int next; };
static void* pw(void* a) { struct pj* j = a; for (;;) { int s = __sync_fetch_and_add(&j->next, j->chunk); if (s >= j->n) return 0; int e = s + j->chunk; if (e > j->n) e = j->n; j->fn(j->ctx, s, e); } }
void par_fuer(int n, int chunk, long arbeit, par_fn fn, void* ctx) {
    const char* e = getenv("PAR"); int k = e ? atoi(e) : 0;
    if (k < 2 || n <= chunk) { fn(ctx, 0, n); return; }
    struct pj j = { fn, ctx, n, chunk < 1 ? 1 : chunk, 0 }; pthread_t t[16]; if (k > 16) k = 16;
    for (int i = 1; i < k; i++) pthread_create(&t[i], 0, pw, &j);
    pw(&j); for (int i = 1; i < k; i++) pthread_join(t[i], 0);
}
int par_kerne(void) { const char* e = getenv("PAR"); int k = e ? atoi(e) : 1; return k < 1 ? 1 : k > 16 ? 16 : k; }
void par_abschalten(int aus) { (void)aus; }

/* pixsimd.h: AVX2-Schalter (Kernel: task.c). Auf dem Host aus, damit die Tests die SSE2/Einzelpixel-Rechnung pruefen. */
int g_cpu_avx2 = 0;
