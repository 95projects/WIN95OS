/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef SPINLOCK_H
#define SPINLOCK_H

#include "smp.h"

/*
 * Blatt-Spinlocks (SMP-Phase 2, siehe SMP_PLAN.md).
 *
 * Eine feste Reihenfolge verhindert Deadlocks:   grosse Kernel-Sperre  ->  Heap-Lock  ->  PMM-Lock   (nie umgekehrt).
 * Ein Blatt-Lock ruft waehrend er gehalten wird NIE kernel_lock() und nimmt keinen Lock, der in dieser Kette VOR ihm steht.
 *
 * Eigenschaften:
 *  - Ticket-Sperre (fair), haelt Interrupts WAEHREND des Haltens aus (irqsave): ein Interrupt-Handler auf demselben Kern kann den
 *    Lock deshalb nicht mitten im Halten noch einmal nehmen.
 *  - WIEDEREINTRITT desselben Kerns wird erlaubt (Zaehler): die einzigen Wege dorthin sind NMI/Ausnahme-Handler, die schon vorher unter
 *    der rekursiven grossen Sperre allokieren durften -- ein Selbst-Deadlock waere eine Verschlechterung.
 *  - Waehrend des Wartens wird smp_ipi_poll() gerufen: ein wartender Kern (Interrupts aus) beantwortet so TLB-Shootdowns, sonst koennte der
 *    Sender ewig auf ihn warten (siehe smp.c).
 *  - Misst Erwerbungen und die laengste Haltezeit (TSC-Zyklen) fuer den Ressourcenmonitor.
 *
 * Zum Testen auf dem Rechner (pthreads) lassen sich die drei Hooks vor dem Einbinden ueberschreiben (tools/spinlock_test).
 */

#ifndef SPIN_FLAGS_SICHERN
#define SPIN_FLAGS_SICHERN(f)       __asm__ volatile("pushfq; pop %0; cli" : "=r"(f) : : "memory")
#define SPIN_FLAGS_ZURUECK(f)       __asm__ volatile("push %0; popfq" : : "r"(f) : "memory", "cc")
#define SPIN_KERN_INDEX()           smp_eigener_kern_index()
#define SPIN_TSC()                  smp_rdtsc_roh()
#define SPIN_WARTE_HOOK()           smp_ipi_poll()
#endif

static inline unsigned long long smp_rdtsc_roh(void) {
    unsigned int lo, hi;
    __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
    return ((unsigned long long)hi << 32) | lo;
}

struct spinlock {
    volatile unsigned int naechste, dran;
    volatile int besitzer;            /* Kern-Index, -1 = frei */
    volatile int tiefe;
    unsigned long long erwerbungen, halte_max, halte_start;
    unsigned long long halte_rip, halte_max_rip;   /* Aufrufstelle des laengsten Haltens (nm -n / addr2line) */
    const char* name;
};
#define SPINLOCK_INIT(n) { 0, 0, -1, 0, 0, 0, 0, 0, 0, n }

static inline unsigned long spin_lock_irqsave(struct spinlock* l) {
    unsigned long f;
    SPIN_FLAGS_SICHERN(f);
    int ich = SPIN_KERN_INDEX();
    if (l->besitzer == ich) { l->tiefe++; return f; }   /* Wiedereintritt (NMI/Ausnahme), siehe oben */
    unsigned int nr = __sync_fetch_and_add(&l->naechste, 1);
    while (l->dran != nr) { SPIN_WARTE_HOOK(); __asm__ volatile("pause"); }
    l->besitzer = ich;
    l->tiefe = 1;
    l->erwerbungen++;
    l->halte_start = SPIN_TSC();
    l->halte_rip = (unsigned long long)__builtin_return_address(0);
    return f;
}

static inline void spin_unlock_irqrestore(struct spinlock* l, unsigned long f) {
    if (--l->tiefe == 0) {
        unsigned long long h = SPIN_TSC() - l->halte_start;
        if (h > l->halte_max) { l->halte_max = h; l->halte_max_rip = l->halte_rip; }
        l->besitzer = -1;
        __sync_synchronize();
        l->dran = l->dran + 1;
    }
    SPIN_FLAGS_ZURUECK(f);
}

#endif /* SPINLOCK_H */
