/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include <stdio.h>
#include <stdlib.h>
#include <pthread.h>
#include <unistd.h>
#include <time.h>
#include <stdint.h>
#include "../../kernel/par.h"
static pthread_mutex_t M = PTHREAD_MUTEX_INITIALIZER; static pthread_cond_t C = PTHREAD_COND_INITIALIZER; static unsigned long g_wake; static __thread unsigned long snap;
int smp_kern_anzahl(void) { return 3; }
struct th { void (*e)(void); }; static void* th_main(void* p) { ((struct th*)p)->e(); return 0; }
int task_create_kernel_auf_kern(const char* n, void (*e)(void), int k) { pthread_t t; struct th* x = malloc(sizeof *x); x->e = e; pthread_create(&t, 0, th_main, x); pthread_detach(t); return k; }
void task_warten_anmelden(const void* k, uint64_t l) { pthread_mutex_lock(&M); snap = g_wake; pthread_mutex_unlock(&M); }
void task_warten_abmelden(void) {}
int task_warten_schlafen(void) { pthread_mutex_lock(&M); struct timespec ts; clock_gettime(CLOCK_REALTIME, &ts); ts.tv_sec += 1; while (g_wake == snap) if (pthread_cond_timedwait(&C, &M, &ts)) break; pthread_mutex_unlock(&M); return 1; }
void task_wecken(const void* k) { pthread_mutex_lock(&M); g_wake++; pthread_cond_broadcast(&C); pthread_mutex_unlock(&M); }
uint64_t timer_get_ticks(void) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return (uint64_t)ts.tv_sec * 100 + ts.tv_nsec / 10000000; }
static pthread_t g_main; static int g_hang_done;
static void fn(void* c, int von, int bis) { int* a = c; if (!pthread_equal(pthread_self(), g_main) && !g_hang_done) { g_hang_done = 1; for (;;) sleep(1); } if (pthread_equal(pthread_self(), g_main)) usleep(4000); for (int i = von; i < bis; i++) a[i]++; }
int main(void) {
    g_main = pthread_self(); int n = 1000; int* a = calloc(n, 4);
    time_t t0 = time(0); par_fuer(n, 8, 10000000L, fn, a);
    printf("Auftrag 1 nach %ld s zurueck (Helfer haengt)\n", (long)(time(0) - t0));
    par_fuer(n, 8, 10000000L, fn, a);
    printf("Auftrag 2 seriell, par_kerne()=%d\n", par_kerne());
    int ok = 1; for (int i = 0; i < n; i++) if (a[i] != 2 && a[i] != 1) ok = 0; printf("%s\n", ok ? "kein Haenger, abgeschaltet: ok" : "FEHLER");
    return !ok; }
