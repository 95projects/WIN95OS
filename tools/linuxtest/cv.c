/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include <pthread.h>
#include <stdio.h>
#include <time.h>
#include <unistd.h>
static pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER; static pthread_cond_t c; static int fertig;
static double jetzt(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }
static void* th(void* a) { usleep(300000); pthread_mutex_lock(&m); fertig = 1; pthread_cond_signal(&c); pthread_mutex_unlock(&m); return 0; }
static int warte(int clk, int sek, int* to) {
    struct timespec t; clock_gettime(clk, &t); t.tv_sec += sek; int r = 0;
    pthread_mutex_lock(&m); while (!fertig && r == 0) r = pthread_cond_timedwait(&c, &m, &t); pthread_mutex_unlock(&m); *to = r; return 0;
}
int main(void) {
    int ok = 0, r;
    for (int clk = 0; clk < 2; clk++) {
        pthread_condattr_t a; pthread_condattr_init(&a); pthread_condattr_setclock(&a, clk ? CLOCK_MONOTONIC : CLOCK_REALTIME); pthread_cond_init(&c, &a);
        fertig = 1; fertig = 0; double t0 = jetzt(); warte(clk ? CLOCK_MONOTONIC : CLOCK_REALTIME, 1, &r); double d = jetzt() - t0;
        printf("uhr %d ohne Signal: r=%d %.2fs %s\n", clk, r, d, (r && d > 0.8 && d < 2) ? "ok" : "FEHLER"); ok += (r && d > 0.8 && d < 2);
        pthread_t p; fertig = 0; pthread_create(&p, 0, th, 0); t0 = jetzt(); warte(clk ? CLOCK_MONOTONIC : CLOCK_REALTIME, 60, &r); d = jetzt() - t0; pthread_join(p, 0);
        printf("uhr %d mit Signal: r=%d %.2fs %s\n", clk, r, d, (!r && d < 5) ? "ok" : "FEHLER"); ok += (!r && d < 5);
    }
    struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); t.tv_nsec += 500000000; if (t.tv_nsec >= 1000000000) { t.tv_sec++; t.tv_nsec -= 1000000000; }
    double t0 = jetzt(); clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &t, 0); double d = jetzt() - t0;
    printf("clock_nanosleep abs mono: %.2fs %s\n", d, (d > 0.4 && d < 1.5) ? "ok" : "FEHLER"); ok += (d > 0.4 && d < 1.5);
    printf("CV %d/5\n", ok); return 0;
}
