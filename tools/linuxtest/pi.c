/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#define _GNU_SOURCE
#include <pthread.h>
#include <stdio.h>
#include <stdint.h>
#include <unistd.h>
#include <sys/syscall.h>
#include <linux/futex.h>
static pthread_mutex_t m; static long z;
static void* w(void* a) { for (int i = 0; i < 20000; i++) { pthread_mutex_lock(&m); z++; pthread_mutex_unlock(&m); } return 0; }
static uint32_t fa, fb;
static void* warte(void* a) { syscall(SYS_futex, &fa, FUTEX_WAIT_PRIVATE, 0, 0, 0, 0); return (void*)1; }
int main(void) {
    int ok = 0;
    pthread_mutexattr_t at; pthread_mutexattr_init(&at); pthread_mutexattr_setprotocol(&at, PTHREAD_PRIO_INHERIT); pthread_mutex_init(&m, &at);
    pthread_t t[4]; for (int i = 0; i < 4; i++) pthread_create(&t[i], 0, w, 0); for (int i = 0; i < 4; i++) pthread_join(t[i], 0);
    printf("pi-mutex z=%ld %s\n", z, z == 80000 ? "ok" : "FEHLER"); ok += z == 80000;
    pthread_t q; pthread_create(&q, 0, warte, 0); usleep(200000);
    fb = 5;   /* WAKE_OP: fb += 1, wecke 1 an fa, wenn alt == 5 auch an fb */
    long r = syscall(SYS_futex, &fa, FUTEX_WAKE_OP_PRIVATE, 1, (void*)1, &fb, FUTEX_OP(FUTEX_OP_ADD, 1, FUTEX_OP_CMP_EQ, 5));
    void* rv; pthread_join(q, &rv);
    printf("wake_op r=%ld fb=%u %s\n", r, fb, (r == 1 && fb == 6 && rv) ? "ok" : "FEHLER"); ok += (r == 1 && fb == 6);
    printf("PI %d/2\n", ok); return 0;
}
