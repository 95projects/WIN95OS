/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include <time.h>
#include <stdint.h>
#include "../../kernel/par.h"
/* ---- Host-Ersatz ---- */
static pthread_mutex_t M = PTHREAD_MUTEX_INITIALIZER; static pthread_cond_t C = PTHREAD_COND_INITIALIZER;
static unsigned long g_wake; static __thread unsigned long snap; static __thread uint64_t lim;
static int g_kerne = 5;
int smp_kern_anzahl(void) { return g_kerne; }
struct th { void (*e)(void); };
static void* th_main(void* p) { ((struct th*)p)->e(); return 0; }
int task_create_kernel_auf_kern(const char* n, void (*e)(void), int k) { pthread_t t; struct th* x = malloc(sizeof *x); x->e = e; pthread_create(&t, 0, th_main, x); pthread_detach(t); return k; }
void task_warten_anmelden(const void* k, uint64_t l) { pthread_mutex_lock(&M); snap = g_wake; lim = l; pthread_mutex_unlock(&M); }
void task_warten_abmelden(void) {}
int task_warten_schlafen(void) { pthread_mutex_lock(&M); struct timespec ts; clock_gettime(CLOCK_REALTIME, &ts); ts.tv_nsec += (long)lim * 10000000L; ts.tv_sec += ts.tv_nsec / 1000000000L; ts.tv_nsec %= 1000000000L;
  int r = 1; while (g_wake == snap) { if (pthread_cond_timedwait(&C, &M, &ts)) { r = 0; break; } } pthread_mutex_unlock(&M); return r; }
void task_wecken(const void* k) { pthread_mutex_lock(&M); g_wake++; pthread_cond_broadcast(&C); pthread_mutex_unlock(&M); }
uint64_t timer_get_ticks(void) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return (uint64_t)ts.tv_sec * 100 + ts.tv_nsec / 10000000; }
/* ---- Tests ---- */
struct job { int* out; int rounds; };
static void inc_fn(void* c, int von, int bis) { struct job* j = c; for (int i = von; i < bis; i++) { int v = j->out[i]; for (int r = 0; r < j->rounds; r++) v = (v * 31 + 7) & 0xFFFFFF; j->out[i] = v + 1; } }
static void ref_fn(void* c, int von, int bis) { inc_fn(c, von, bis); }
int main(void) {
    srand(5); int bad = 0; long jobs = 0;
    for (int it = 0; it < 4000; it++) {
        int n = 1 + rand() % 3000, chunk = 1 + rand() % 64, rounds = rand() % 40;
        int* a = calloc(n, sizeof(int)); int* b = calloc(n, sizeof(int)); for (int i = 0; i < n; i++) a[i] = b[i] = rand() & 0xFFFF;
        struct job ja = { a, rounds }, jb = { b, rounds };
        par_fuer(n, chunk, 1000000, inc_fn, &ja); ref_fn(&jb, 0, n);
        if (memcmp(a, b, n * sizeof(int))) { bad++; printf("FEHLER it=%d n=%d chunk=%d\n", it, n, chunk); }
        free(a); free(b); jobs++;
    }
    printf("Lauf 1: %ld Auftraege, Fehler %d, Helfer+1=%d\n", jobs, bad, par_kerne());
    /* Zeitmessung: grosse Arbeit */
    int n = 4000; int* a = calloc(n, sizeof(int)); struct job j = { a, 20000 };
    struct timespec t0, t1, t2; clock_gettime(CLOCK_MONOTONIC, &t0); ref_fn(&j, 0, n); clock_gettime(CLOCK_MONOTONIC, &t1); par_fuer(n, 16, 1000000000L, inc_fn, &j); clock_gettime(CLOCK_MONOTONIC, &t2);
    double s = (t1.tv_sec - t0.tv_sec) * 1e3 + (t1.tv_nsec - t0.tv_nsec) / 1e6, p = (t2.tv_sec - t1.tv_sec) * 1e3 + (t2.tv_nsec - t1.tv_nsec) / 1e6;
    printf("seriell %.1f ms, parallel %.1f ms (Faktor %.2f)\n", s, p, s / p);
    printf("%s\n", bad ? "FEHLGESCHLAGEN" : "alles ok"); return bad != 0;
}
