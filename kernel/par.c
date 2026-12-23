/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Win95OS - parallel_fuer (siehe par.h). Helfer = je ein Kern-fester Task pro Zusatzkern, schlaeft im Warte/Weck-Mechanismus (task.h). */
#include "par.h"
#include "task.h"
#include "smp.h"
#include "timer.h"
#include <stdint.h>

#define PAR_SCHWELLE   120000L     /* darunter lohnt das Wecken nicht (Pixeloperationen) */
#define PAR_FRIST_TICKS 60         /* 0,6 s auf einen schon angefangenen Bereich warten, dann Notschalter */
#define PAR_MAX_HELFER 7

static struct {
    par_fn fn; void* ctx; int n, chunk;
} g_job;
static volatile uint64_t g_stand;            /* (Zaehler << 32) | naechster freier Beginn */
static volatile int g_fertig;                /* abgeschlossene Einheiten des laufenden Auftrags */
static volatile int g_belegt;                /* 1 = ein Auftrag laeuft */
static volatile int g_aus;                   /* Notschalter */
static volatile int g_gestartet;             /* 0 nein, 1 beim Starten, 2 fertig */
static volatile int g_helfer;                /* tatsaechlich gestartete Helfer */
static int g_kanal;                          /* Adresse als Weck-Kanal */

/* Eine Zuteilung nach der anderen holen und ausfuehren, bis nichts mehr frei ist. */
static void par_mitarbeiten(void) {
    for (;;) {
        uint64_t s = g_stand;
        __sync_synchronize();
        par_fn fn = g_job.fn; void* ctx = g_job.ctx; int n = g_job.n, chunk = g_job.chunk;
        __sync_synchronize();
        int next = (int)(uint32_t)s;
        if (!fn || next >= n || chunk < 1) return;
        if (!__sync_bool_compare_and_swap(&g_stand, s, s + (uint64_t)(uint32_t)chunk)) continue;   /* jemand anderes war schneller, oder neuer Auftrag */
        int bis = next + chunk; if (bis > n) bis = n;
        fn(ctx, next, bis);
        __sync_fetch_and_add(&g_fertig, bis - next);
    }
}

static void par_helfer(void) {
    uint32_t zuletzt = 0;
    for (;;) {
        task_warten_anmelden(&g_kanal, 100);
        uint32_t zaehler = (uint32_t)(g_stand >> 32);
        if (zaehler != zuletzt) {
            task_warten_abmelden();
            zuletzt = zaehler;
            par_mitarbeiten();
            continue;
        }
        task_warten_schlafen();
    }
}

int par_kerne(void) {
    if (g_aus) return 1;
    if (g_gestartet != 2) {
        if (__sync_bool_compare_and_swap(&g_gestartet, 0, 1)) {
            int nk = smp_kern_anzahl(), h = 0;
            for (int k = 1; k < nk && h < PAR_MAX_HELFER; k++)
                if (task_create_kernel_auf_kern("parallel", par_helfer, k) >= 0) h++;
            g_helfer = h;
            __sync_synchronize();
            g_gestartet = 2;
        } else return 1;               /* ein anderer startet gerade */
    }
    return 1 + g_helfer;
}

void par_abschalten(int aus) { g_aus = aus != 0; }
int par_bereit(void) { return !g_aus && g_gestartet == 2 && g_helfer > 0; }

void par_fuer(int n, int chunk, long arbeit, par_fn fn, void* ctx) {
    if (n <= 0) return;
    if (chunk < 1) chunk = 1;
    if (n <= chunk || arbeit < PAR_SCHWELLE || par_kerne() < 2) { fn(ctx, 0, n); return; }
    if (__sync_lock_test_and_set(&g_belegt, 1)) { fn(ctx, 0, n); return; }      /* anderer Auftrag laeuft: seriell */
    g_job.fn = fn; g_job.ctx = ctx; g_job.n = n; g_job.chunk = chunk;
    g_fertig = 0;
    __sync_synchronize();
    g_stand = (((g_stand >> 32) + 1) << 32);
    __sync_synchronize();
    task_wecken(&g_kanal);
    par_mitarbeiten();
    uint64_t t0 = timer_get_ticks();
    while (g_fertig < n) {
        __asm__ volatile("pause");
        if (timer_get_ticks() - t0 > PAR_FRIST_TICKS) { g_aus = 1; break; }     /* ein Helfer antwortet nicht: ab jetzt seriell */
    }
    g_job.fn = 0;
    __sync_synchronize();
    __sync_lock_release(&g_belegt);
}
