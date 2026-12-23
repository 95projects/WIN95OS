/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef SMP_LOCK_H
#define SMP_LOCK_H

#include "smp.h"

/*
 * Globale Kernel-Sperre (Minimal-SMP, siehe smp.h fuer die
 * Gesamteinordnung).
 *
 * Prinzip: IMMER nur ein Kern gleichzeitig im Kernel-Code (Syscall,
 * Interrupt-Handler, Hauptschleife). Userspace-Programme laufen
 * ausserhalb der Sperre auf jedem Kern unabhaengig parallel — sobald
 * ein Kern einen Syscall/Interrupt macht, wartet er kurz, falls ein
 * anderer Kern gerade drin ist, dann geht's normal weiter wie bisher
 * (Single-Core-Verhalten). Deshalb muessen Heap/VFS/Scheduler/
 * Treiber NICHT einzeln abgesichert werden.
 *
 * REKURSIV (Schritt B, siehe SMP_STATUS.md): syscall_handler() haelt
 * die Sperre schon fuer SYS_YIELD, das ueber task_yield() intern
 * NOCHMAL sperrt (task_ressourcen_freigeben() schuetzt seinen
 * kfree()-Zugriff selbst, unabhaengig vom Aufrufer — siehe task.c).
 * Ein einfacher Spinlock wuerde sich hier selbst blockieren
 * (Deadlock). Deshalb: derselbe Kern darf beliebig oft verschachtelt
 * sperren (nur ein Zaehler steigt), ein ANDERER Kern wartet
 * weiterhin echt.
 *
 * __sync_lock_test_and_set()/__sync_lock_release() sind GCC-
 * Builtins, die zu echten atomaren x86-Instruktionen uebersetzt
 * werden (kein externer Code, funktioniert in -ffreestanding).
 */

extern volatile unsigned char g_kernel_lock_flag;   /* (nur noch Altlast, siehe Ticket-Sperre) */
/* TICKET-SPERRE: fair (FIFO). Mit dem frueheren einfachen test-and-set
 * konnten Zusatzkerne, die in engen Schleifen Syscalls machen, die
 * Sperre immer wieder sofort zurueckholen und den BSP (Hauptschleife,
 * Fenster, Maus) praktisch aussperren -> "alles friert ein". Jetzt kommt
 * jeder Kern der Reihe nach dran. */
extern volatile unsigned int g_kernel_lock_naechste;   /* naechste auszugebende Nummer */
extern volatile unsigned int g_kernel_lock_dran;       /* Nummer, die gerade dran ist */
extern volatile int g_kernel_lock_besitzer;   /* -1 = frei, sonst Kern-Index des aktuellen Halters */
extern volatile int g_kernel_lock_tiefe;      /* Wiedereintritts-Zaehler, nur vom Besitzer gelesen/geschrieben */

/* ─── Sperren-Statistik (Phase 0 des SMP-Plans, siehe SMP_PLAN.md) ───
 * Misst nur, aendert nichts am Verhalten. Alle Felder werden ausschliesslich vom jeweiligen Besitzer der Sperre geschrieben
 * (Wartezeit direkt nach dem Erwerb, Haltezeit direkt vor der Freigabe) -- keine eigene Synchronisation noetig.
 * Einheit: TSC-Zyklen (smp_lock_stat_us() rechnet um). "_f" = laufendes Ein-Sekunden-Fenster (wird vom Ressourcenmonitor
 * gerollt), ohne "_f" = seit dem Start. rip = Rueckkehradresse der Funktion, die die Sperre genommen hat (nm -n build/kernel.elf). */
struct smp_lock_stat {
    unsigned long long erwerbungen;
    unsigned long long warte_summe, halte_summe;
    unsigned long long warte_max, halte_max, warte_max_f, halte_max_f, warte_max_letzt, halte_max_letzt;
    unsigned long long halte_max_rip, halte_max_rip_f, halte_max_rip_letzt;
    unsigned long long warte_max_rip;
    unsigned long long halte_start, halte_rip;   /* des AKTUELLEN Besitzers */
    unsigned long long tsc_pro_us;               /* 0 = noch nicht kalibriert */
    /* Unterbrechungen: ... */
    unsigned long long irq_warte_max, irq_warte_max_f, irq_warte_max_letzt;       /* so lange wartete ein IRQ-Handler auf die Sperre */
    unsigned long long irq0_abstand_max, irq0_abstand_max_f, irq0_abstand_max_letzt;   /* Abstand zweier Timer-IRQ-Eintritte (Soll: 10 ms) */
    unsigned long long irq0_letzter;
    unsigned long long irq0_pro_kern[16];       /* Zahl der Timer-IRQ-Handler-Aufrufe je Kern (Soll: nur der BSP) */
};
extern struct smp_lock_stat g_lock_stat;

static inline unsigned long long smp_rdtsc(void) {
    unsigned int lo, hi;
    __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
    return ((unsigned long long)hi << 32) | lo;
}

/* Haltezeit des laufenden Besitzers abschliessen -- nur aufrufen, wenn die Sperre gleich wirklich frei wird. */
static inline void smp_lock_stat_halte_ende(void) {
    unsigned long long h = smp_rdtsc() - g_lock_stat.halte_start;
    g_lock_stat.halte_summe += h;
    if (h > g_lock_stat.halte_max)   { g_lock_stat.halte_max = h;   g_lock_stat.halte_max_rip = g_lock_stat.halte_rip; }
    if (h > g_lock_stat.halte_max_f) { g_lock_stat.halte_max_f = h; g_lock_stat.halte_max_rip_f = g_lock_stat.halte_rip; }
}

static inline void kernel_lock(void) {
    int mein_kern = smp_eigener_kern_index();

    /* Schon meins? Dann nur den Zaehler erhoehen — siehe
     * Rekursions-Begruendung oben. Sicher lesbar ohne den Flag zu
     * pruefen: g_kernel_lock_besitzer wird NUR vom jeweiligen Halter
     * selbst auf dessen EIGENEN Kern-Index gesetzt (nie von einem
     * anderen Kern auf einen fremden Index) — ein falsches
     * "das bin ja ich" kann deshalb nicht vorkommen. Trotzdem ist
     * "tiefe++" selbst kein Ein-Schritt-Vorgang (Laden, Erhoehen,
     * Speichern) — ein Interrupt genau dazwischen, dessen Handler
     * ebenfalls rekursiv sperrt/entsperrt, wuerde eine der beiden
     * Erhoehungen verlieren (verlorene Aktualisierung) und den
     * Zaehler verfaelschen. Deshalb auch hier kurz Interrupts
     * sperren, obwohl dieser Zweig sonst keine Schleife enthaelt. */
    if (g_kernel_lock_besitzer == mein_kern) {
        unsigned long flags2;
        __asm__ volatile("pushfq; pop %0; cli" : "=r"(flags2) : : "memory");
        g_kernel_lock_tiefe++;
        __asm__ volatile("push %0; popfq" : : "r"(flags2) : "memory", "cc");
        return;
    }

    /* ECHTER FEHLER, gefunden nach einem Komplett-Einfrieren auf
     * echter Laptop-Hardware (siehe Chat-Verlauf) — hier fehlten
     * urspruenglich die naechsten zwei Zeilen (Interrupts sperren).
     * Ohne sie klafft zwischen "Flag gewonnen" und "als Besitzer
     * eingetragen" eine Luecke, in der EIN INTERRUPT AUF DEMSELBEN
     * KERN reinkommen kann. Ruft dessen Handler seinerseits
     * kernel_lock() auf, sieht der sich noch NICHT als Besitzer
     * (g_kernel_lock_besitzer ist ja noch nicht gesetzt), findet das
     * Flag aber schon belegt (von sich selbst!) und wartet in der
     * Schleife unten auf dessen Freigabe — die nie kommt, weil der
     * unterbrochene AEUSSERE Aufruf erst nach Rueckkehr aus dem
     * Interrupt weiterlaeuft. Ein Selbst-Deadlock auf einem einzigen
     * Kern, ganz ohne einen zweiten Kern noetig — und auf echter
     * Hardware mit ihrem viel unregelmaessigeren Interrupt-Timing
     * (echter Timer-Jitter, ein echtes Touchpad, das eigene
     * Interrupts ausloest) ungleich wahrscheinlicher zu treffen als
     * im ruhigeren QEMU-Testbetrieb, wo das nie auffiel. */
    unsigned long alte_flags;
    __asm__ volatile("pushfq; pop %0; cli" : "=r"(alte_flags) : : "memory");

    unsigned long long t_warte0 = smp_rdtsc();
    unsigned int meine_nummer = __sync_fetch_and_add(&g_kernel_lock_naechste, 1);
    while (g_kernel_lock_dran != meine_nummer) {
        /* PAUSE — signalisiert der CPU eine Spin-Wait-Schleife
         * (weniger Stromverbrauch/Buskonflikte als reines Nichtstun,
         * Standardpraxis fuer Spinlocks seit dem Pentium 4). */
        if (g_tlb_ausstehend) smp_ipi_poll();   /* Phase 2: wartend trotzdem TLB-Shootdowns beantworten (Interrupts sind hier aus) */
        __asm__ volatile("pause");
    }
    g_kernel_lock_besitzer = mein_kern;
    g_kernel_lock_tiefe = 1;
    {   /* Statistik (siehe oben) -- jetzt halten wir die Sperre, die Felder gehoeren uns */
        unsigned long long jetzt = smp_rdtsc(), w = jetzt - t_warte0;
        g_lock_stat.erwerbungen++;
        g_lock_stat.warte_summe += w;
        if (w > g_lock_stat.warte_max)   { g_lock_stat.warte_max = w; g_lock_stat.warte_max_rip = (unsigned long long)__builtin_return_address(0); }
        if (w > g_lock_stat.warte_max_f) g_lock_stat.warte_max_f = w;
        g_lock_stat.halte_start = jetzt;
        g_lock_stat.halte_rip = (unsigned long long)__builtin_return_address(0);
    }

    /* Ab hier ist dieser Kern korrekt als Besitzer eingetragen — ein
     * jetzt eintreffender Interrupt, der kernel_lock() aufruft, sieht
     * oben "das bin ja ich" und zaehlt nur den Tiefenzaehler hoch,
     * kein Deadlock mehr moeglich. Deshalb den urspruenglichen
     * Interrupt-Zustand (an oder aus, je nachdem was vorher galt)
     * jetzt wiederherstellen, statt Interrupts fuer die GESAMTE
     * Haltezeit der Sperre gesperrt zu lassen. */
    __asm__ volatile("push %0; popfq" : : "r"(alte_flags) : "memory", "cc");
}

static inline void kernel_unlock(void) {
    /* SPIEGELBILDLICHER FEHLER zu kernel_lock() oben, genauso ernst:
     * zwischen "Tiefenzaehler auf 0" und "als frei eintragen" darf
     * kein Interrupt auf demselben Kern reinkommen, der seinerseits
     * kernel_lock()/kernel_unlock() aufruft — der saehe (faelschlich
     * korrekt) "das bin ja ich" (Besitzer ist ja noch nicht auf -1
     * zurueckgesetzt), erhoeht/erniedrigt den Zaehler selbst wieder
     * auf 0 und gibt DABEI SCHON die Sperre frei — moeglicherweise an
     * einen dritten Kern, der sie in der Zwischenzeit ergreift. Kehrt
     * dann der urspruengliche, unterbrochene Aufruf hierher zurueck,
     * findet er tiefe==0 (stimmt zufaellig noch) und gibt die Sperre
     * ein ZWEITES MAL frei — while ein anderer Kern sie inzwischen
     * legitim haelt. Zwei Kerne glauben dann beide, die Sperre zu
     * besitzen. */
    unsigned long alte_flags;
    __asm__ volatile("pushfq; pop %0; cli" : "=r"(alte_flags) : : "memory");

    /* Nur der BESITZER darf freigeben. task_entry_trampolin() (task.c)
     * ruft kernel_unlock() fuer jede frische Task — auch wenn sie von
     * einem Zusatzkern aus der Leerlaufschleife gestartet wurde, der die
     * Sperre gar nicht haelt. Ohne diese Pruefung loeste ein solcher Aufruf
     * die Sperre eines ANDEREN Kerns (Tiefe 1 -> 0): zwei Kerne gleichzeitig
     * im Kernel, zufaellige Abstuerze/Triple Faults. */
    if (g_kernel_lock_besitzer != smp_eigener_kern_index()) {
        __asm__ volatile("push %0; popfq" : : "r"(alte_flags) : "memory", "cc");
        return;
    }

    g_kernel_lock_tiefe--;
    if (g_kernel_lock_tiefe == 0) {
        smp_lock_stat_halte_ende();
        g_kernel_lock_besitzer = -1;
        __sync_synchronize(); g_kernel_lock_dran = g_kernel_lock_dran + 1;
    }

    __asm__ volatile("push %0; popfq" : : "r"(alte_flags) : "memory", "cc");
}

/*
 * Blockierende Syscalls (SYS_EVT_WAIT, SYS_YIELD, SYS_SLEEP) duerfen die
 * Kernel-Sperre NICHT festhalten, waehrend sie warten bzw. zu einer
 * anderen Task wechseln: syscall_handler() haelt sie fuer den gesamten
 * Syscall. Laeuft das Programm auf einem Zusatzkern, bliebe die Sperre
 * dort besitzerlos "belegt" (der Kern wechselt in seine Idle-Task) und
 * der BSP — Hauptschleife, Fenstersystem, Timer-IRQ — wuerde in
 * kernel_lock() fuer immer spinnen: Task "gestartet", Bildschirm steht.
 * Auf einem einzelnen Kern fiel das nie auf (kein anderer Kern, der
 * warten muesste).
 *
 * kernel_lock_ganz_freigeben() gibt die Sperre unabhaengig von der
 * Wiedereintrittstiefe frei und liefert die Tiefe zurueck;
 * kernel_lock_wieder_holen() stellt sie danach wieder her.
 */
static inline int kernel_lock_ganz_freigeben(void) {
    int tiefe = 0;
    unsigned long alte_flags;
    __asm__ volatile("pushfq; pop %0; cli" : "=r"(alte_flags) : : "memory");
    if (g_kernel_lock_besitzer == smp_eigener_kern_index()) {
        tiefe = g_kernel_lock_tiefe;
        smp_lock_stat_halte_ende();
        g_kernel_lock_tiefe = 0;
        g_kernel_lock_besitzer = -1;
        __sync_synchronize(); g_kernel_lock_dran = g_kernel_lock_dran + 1;
    }
    __asm__ volatile("push %0; popfq" : : "r"(alte_flags) : "memory", "cc");
    return tiefe;
}

static inline void kernel_lock_wieder_holen(int tiefe) {
    if (tiefe <= 0) return;
    kernel_lock();
    g_kernel_lock_tiefe = tiefe;
}

#endif /* SMP_LOCK_H */
