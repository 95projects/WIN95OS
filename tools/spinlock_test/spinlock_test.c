/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Rechnertest (nicht im Kernel): Blatt-Spinlock aus kernel/spinlock.h mit echten Threads.
 *   gcc -w -std=gnu11 -O1 -pthread -Ikernel -o /tmp/spintest tools/spinlock_test/spinlock_test.c && /tmp/spintest
 * "Kerne" = Threads; cli/popfq und rdtsc werden durch Rechner-Aequivalente ersetzt (Hooks am Anfang von spinlock.h).
 * Geprueft: gegenseitiger Ausschluss (Zaehler ohne Verlust), Wiedereintritt desselben "Kerns", Warte-Hook wird beim Warten gerufen,
 * Besitzer/Zaehler stimmen nach dem Freigeben. Erwartet: "ALLE TESTS OK". */
#include <stdio.h>
#include <pthread.h>
#include <stdint.h>
#include <x86intrin.h>

static __thread int t_kern;
static volatile long g_poll_aufrufe;
#define SPIN_FLAGS_SICHERN(f)  do { (f) = 0; } while (0)
#define SPIN_FLAGS_ZURUECK(f)  do { (void)(f); } while (0)
#define SPIN_KERN_INDEX()      (t_kern)
#define SPIN_TSC()             __rdtsc()
#define SPIN_WARTE_HOOK()      __sync_fetch_and_add(&g_poll_aufrufe, 1)
#define SMP_H   /* kernel/smp.h nicht noetig */
int smp_eigener_kern_index(void);
void smp_ipi_poll(void);
#include "spinlock.h"

static struct spinlock L = SPINLOCK_INIT("test");
static long zaehler;          /* bewusst NICHT atomar: nur der Lock schuetzt ihn */
static volatile int im_kritischen;
static volatile int verletzung;

static void* arbeiter(void* arg) {
    t_kern = (int)(intptr_t)arg;
    for (int i = 0; i < 20000; i++) {
        unsigned long f = spin_lock_irqsave(&L);
        if (im_kritischen) verletzung = 1;
        im_kritischen = 1;
        zaehler++;
        if ((i & 1023) == 0) {   /* Wiedereintritt desselben "Kerns" */
            unsigned long f2 = spin_lock_irqsave(&L);
            zaehler++;
            spin_unlock_irqrestore(&L, f2);
        }
        im_kritischen = 0;
        spin_unlock_irqrestore(&L, f);
    }
    return 0;
}

int main(void) {
    enum { N = 4 };
    pthread_t th[N];
    for (int i = 0; i < N; i++) pthread_create(&th[i], 0, arbeiter, (void*)(intptr_t)i);
    for (int i = 0; i < N; i++) pthread_join(th[i], 0);

    long erwartet = (long)N * 20000 + (long)N * ((19999 / 1024) + 1);
    int ok = 1;
    printf("Zaehler %ld (erwartet %ld)\n", zaehler, erwartet);                         ok &= (zaehler == erwartet);
    printf("Verletzung des gegenseitigen Ausschlusses: %s\n", verletzung ? "JA" : "nein"); ok &= !verletzung;
    printf("Besitzer nach Freigabe %d (erwartet -1), Tiefe %d (erwartet 0)\n", L.besitzer, L.tiefe); ok &= (L.besitzer == -1 && L.tiefe == 0);
    printf("Erwerbungen %llu (Wiedereintritte zaehlen nicht mit), Warte-Hook %ld mal gerufen (erwartet > 0 bei %d Threads)\n", L.erwerbungen, g_poll_aufrufe, N);
    ok &= (L.erwerbungen == (unsigned long long)N * 20000 && g_poll_aufrufe > 0);
    printf(ok ? "ALLE TESTS OK\n" : "TESTS FEHLGESCHLAGEN\n");
    return !ok;
}
