/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef TASK_H
#define TASK_H

#include <stdint.h>

/*
 * Task-Management — Preemptives Multitasking
 *
 * Jede Task hat:
 * - Eigenen Kernel-Stack (für Interrupts/Syscalls)
 * - Eigenen User-Stack (für Ring-3-Programme, Phase 4+)
 * - Gespeicherten CPU-Zustand (Register)
 * - Eigenes Page Directory (Phase 5, vorerst shared)
 *
 * Der Timer-Interrupt (IRQ0) löst den Scheduler aus,
 * der zur nächsten Task wechselt (Round Robin).
 */

#define TASK_MAX          256  /* 19.11.2026: war 64 - fuer das GANZE System (Kern, Leerlauf, jeder Thread jedes Programms). Chromium/Electron startet 5+ Prozesse mit je Dutzenden Threads; CreateThread scheiterte, Chromium meldete "Speichermangel" (create_thread_last_error). Kernel-Stapel werden nur fuer lebende Tasks angelegt; die festen Tabellen wachsen um ca. 1 MB. Davor: war 32: mit 16 Kernen belegen allein die Leerlauf-Tasks ~17 Slots, "Task 20" war schon der erste Benutzerprogramm-Slot */
#define TASK_KERNEL_STACK 131072 /* 128 KB (17.10.2026: war 64 KB; gemessen mit -fstack-usage ohne -O: Seitenabruf mit TLS mind. 12 KB statisch, dazu Funktionszeiger-Pfade der Kryptografie und die Empfangskette; mehr Luft, bis die Laufzeitmessung "Stack-Hoechststand" in Details Zahlen liefert)  64 KB (war 32 KB, davor 8 KB; Sicherheitsabstand gegen Stackueberlauf -> Double/Triple Fault -> stiller Neustart): Dateisystem-Aufrufe legen 4-KB-Puffer auf den Stack, ein Programm-Syscall (z.B. open) lief damit ueber das Stackende in den Nachbarblock im Heap -> zerschossene fremde Kernel-Stacks, Ruecksprung ins Leere */
#define TASK_STACK_MUSTER 0xA55AA55AA55AA55AULL   /* Fuellmuster fuer die Stack-Messung (task.c) */
#define TASK_USER_STACK   16384  /* 16 KB User-Stack pro Task */

/* Task-Status */
typedef enum {
    TASK_STATE_FREE = 0,
    TASK_STATE_READY,
    TASK_STATE_RUNNING,
    TASK_STATE_BLOCKED,
    TASK_STATE_ZOMBIE,
} task_state_t;

/* Task-Priorität (für später) */
typedef enum {
    TASK_PRIO_LOW = 0,
    TASK_PRIO_NORMAL = 1,
    TASK_PRIO_HIGH = 2,
} task_priority_t;

/* CPU-Kontext — wird bei Context Switch gesichert/wiederhergestellt */
struct task_context {
    uint64_t r15, r14, r13, r12;
    uint64_t r11, r10, r9, r8;
    uint64_t rbp, rdi, rsi, rdx, rcx, rbx, rax;
    uint64_t rip;
    uint64_t cs;
    uint64_t rflags;
    uint64_t rsp;
    uint64_t ss;
} __attribute__((packed));

/* Sicherungsbereich fuer FPU/SSE/AVX: XSAVE mit x87+SSE+AVX braucht 832 Byte (Standardformat), 64-Byte-ausgerichtet */
#define TASK_FPU_BYTES 1024

/* Task Control Block */
struct task {
    /* FPU/SSE-Zustand (FXSAVE-Bereich, 16-Byte-ausgerichtet) — wird beim
     * Kontextwechsel gesichert/geladen, siehe fpu_*() in task.c. Steht
     * ABSICHTLICH am Anfang, damit die Ausrichtung des Struct-Beginns
     * (aligned(16)) fuer den Bereich gilt. */
    uint8_t         fpu[TASK_FPU_BYTES] __attribute__((aligned(64)));   /* FXSAVE oder XSAVE (x87+SSE+AVX, ab Nov 2026) */
    int             id;
    task_state_t    state;
    task_priority_t priority;
    char            name[32];

    /* Stacks */
    uint64_t        kernel_stack;     /* Top des Kernel-Stacks */
    uint64_t        kernel_stack_base;/* Basis (für free) */
    uint64_t        user_stack;       /* Top des User-Stacks */
    uint64_t        user_stack_base;

    /* Gespeicherter Stack-Pointer (für Context Switch) */
    uint64_t        rsp;

    /* Page Directory (Phase 5 — vorerst alle gleich) */
    uint64_t        cr3;

    /* Einsprungfunktion. Wird ueber ein Trampolin aufgerufen,
     * damit vorher die Scheduler-Sperre geloest werden kann —
     * siehe task_entry_trampolin() in task.c. */
    void          (*entry)(void);

    /* Privilege Level */
    uint8_t         ring;             /* 0 = Kernel, 3 = User */

    /* Minimal-SMP, Schritt B (siehe SMP_STATUS.md): markiert eine
     * von potenziell MEHREREN Idle-Tasks (eine pro Kern, nicht nur
     * die eine urspruengliche TASK_IDLE_ID) — der Rundlauf-Scheduler
     * ueberspringt jede so markierte Task bei der normalen Auswahl
     * und greift nur darauf zurueck, wenn fuer DIESEN Kern wirklich
     * nichts anderes bereit ist. */
    int             ist_idle;

    /* "Nicht mehr nur zwei Sonderfaelle" (siehe Chat-Verlauf) — DYNAMISCHE
     * Kern-Zuweisung, die JEDE Task automatisch bekommt (siehe
     * task_create_kernel()), nicht nur speziell markierte Hintergrund-
     * aufgaben: -1 = keine Praeferenz (kein zusaetzlicher Kern
     * verfuegbar, oder gerade alle beschaeftigt — dann entscheidet der
     * normale Rundlauf). Sonst: Index des Kerns, der zum ZEITPUNKT DER
     * ERSTELLUNG am wenigsten zu tun hatte (siehe
     * wenigsten_ausgelasteten_kern_ermitteln(), task.c) —
     * task_schedule() laesst diese Task NUR auf genau diesem Kern
     * laufen. Betrifft dadurch automatisch auch jedes ganz normale,
     * ueber elf.c gestartete Programm — nicht nur ScanDisk/Defrag wie
     * in einer frueheren Fassung. Eine reine Momentaufnahme, kein
     * Versprechen: aendert sich die Last direkt danach, wird nicht
     * nachjustiert. */
    int             bevorzugter_kern;

    /* SMP-Phase 3 (SMP_PLAN.md): Warten auf ein Ereignis statt Poll-Schleife (task_warten_*). Solange wartet_auf != 0 und state == BLOCKED,
     * wird die Task vom Scheduler wieder bereit gesetzt, sobald aufgeweckt gesetzt ist (task_wecken) oder wecke_tick erreicht ist. */
    const void*     wartet_auf;
    uint64_t        wecke_tick;      /* 0 = kein Zeitlimit */
    volatile int    aufgeweckt;
    volatile int    angehalten;      /* SuspendThread (Windows-Schicht): wird vom Scheduler uebergangen, bis wieder 0 */

    /* Linux-Laufzeit (linux_abi.c): != 0 = Linux-Prozess; fs_base = TLS-Zeiger (MSR FS_BASE) */
    void*           linux_proz;
    void*           win_proz;        /* Windows-Laufzeit (windows_abi.c): != 0 = Windows-Prozess */
    uint64_t        gs_base;         /* Windows: TEB-Zeiger (MSR GS_BASE) */
    uint64_t        fs_base;
    uint8_t         win32;           /* 32-Bit-Windows-Task (PE32): FS = 32-Bit-TEB (windows32.c) */
    uint8_t         ist32;           /* 32-Bit-Linux-Task (Kompatibilitaetsmodus) */
    uint16_t        tls32_gs;        /* GS-Selektor fuer 32-Bit-TLS */
    uint64_t        tls32_desc[3];   /* GDT-Deskriptoren fuer set_thread_area (Eintraege 9..11) */

    /* Statistik */
    uint64_t        ticks_total;
    uint64_t        ticks_start;
};

/* ─── API ─── */

void task_init(void);

/* Neue Kernel-Task erstellen (Ring 0) */
/* Wie task_create_kernel(), aber die Task laeuft NUR auf Kern "kern"
 * (0 = BSP). Fuer Benutzerprogramme (elf.c): siehe dortigen Kommentar. */
int task_create_ruhend(const char* name, void (*entry)(void), int kern);
void task_freigeben(int id);
/* Kernel-Task im Adressraum des Kernels (nicht im cr3 des Aufrufers) - fuer Dienst-Aufgaben, die aus Syscalls gestartet werden */
int task_create_kernel_systemraum(const char* name, void (*entry)(void), int kern);
int task_create_kernel_auf_kern(const char* name, void (*entry)(void), int kern);
int task_create_kernel(const char* name, void (*entry)(void));

/* Neue User-Task erstellen (Ring 3) — Phase 4 */
int task_create_user(const char* name, void (*entry)(void));

/* Aktuelle Task holen */
struct task* task_current(void);
int task_current_id(void);

/* Task beenden */
void task_exit(void);
void task_kill(int id);

/* Scheduler — wird vom Timer-IRQ aufgerufen */
void task_schedule(void);

/* ─── Warten auf Ereignisse (SMP-Phase 3) ───
 * Statt in einer Schleife mit task_yield() zu pollen, meldet sich eine Task an einem Kanal (beliebige Adresse) an und schlaeft, bis
 * task_wecken(kanal) gerufen wird oder das Zeitlimit ablaeuft. Nie ein Weckruf verloren:
 *     for (;;) {
 *         task_warten_anmelden(kanal, limit_ticks);   // zuerst anmelden ...
 *         if (bedingung_erfuellt()) { task_warten_abmelden(); break; }   // ... dann pruefen ...
 *         task_warten_schlafen();                      // ... dann schlafen (Kernel-Sperre wird dabei freigegeben)
 *     }
 * Wer die Bedingung herstellt, ruft danach task_wecken(kanal) (aus beliebigem Kontext, auch Interrupt/ohne Sperre, nur ein atomarer
 * Merker + ggf. IPI). Immer ein Zeitlimit angeben, das den Fehlerfall "Weckruf nie gesendet" begrenzt. */
void task_warten_anmelden(const void* kanal, uint64_t limit_ticks);
void task_warten_abmelden(void);
int  task_warten_schlafen(void);          /* 1 = geweckt, 0 = Zeitlimit */
void task_wecken(const void* kanal);
void task_warten_zaehler(unsigned long long* schlafen, unsigned long long* geweckt, unsigned long long* zeitlimit);   /* Ressourcenmonitor */

/* Task blockieren/aufwecken */
void task_block(int id);
void task_unblock(int id);

/* Task über Index holen (für Task-Manager) */
struct task* task_get_by_index(int index);
/* Anhalten einer Task fuer SuspendThread/GetThreadContext (Windows-Schicht). task_anhalten(id, 1) wartet bis zu 50 ms, bis
 * die Task auf keinem Kern mehr laeuft; Rueckgabe 1 = steht, 0 = laeuft noch (dann wartet sie im Kern, z. B. auf die Sperre). */
struct interrupt_frame;
void task_benutzer_verdraengen(struct interrupt_frame* f);   /* Zeitgeber-Interrupt: Ring-3-Thread gibt den Kern ab */
int task_anhalten(int id, int an);
/* Gesicherte Benutzerregister einer Task, die gerade nicht im Benutzermodus laeuft (oberster Rahmen ihres Kernstapels) */
struct interrupt_frame* task_benutzer_rahmen(int id);

/* Yield — freiwillig CPU abgeben */
void task_yield(void);

/* Notbremse: zurueck zur Hauptschleife schalten. Wird vom Timer
 * gerufen, wenn sich die Hauptschleife nicht mehr meldet. */
void task_notbremse(void);

/* Minimal-SMP, Schritt B (siehe SMP_STATUS.md) — von smp.c genutzt,
 * NICHT fuer allgemeine Verwendung gedacht:
 *
 * task_ap_idle_erstellen() legt eine neue, als ist_idle markierte
 * Idle-Task an (wie die urspruengliche, aber fuer einen ZUSAETZLICHEN
 * Kern) und gibt ihre ID zurueck, oder -1 bei Fehler.
 *
 * task_ap_aktuelle_setzen() traegt diese Task als "aktuell laufend"
 * fuer einen bestimmten Kern-Index ein — MUSS auf dem BSP aufgerufen
 * werden, WAEHREND der Zielkern noch in seiner reinen Heartbeat-
 * Schleife wartet (siehe smp_scheduling_aktivieren()), nie
 * nebenlaeufig mit einer bereits aktiven Verdraengung auf diesem Kern. */
int  task_ap_idle_erstellen(void);
void task_ap_aktuelle_setzen(int kern_index, int task_id);

/* Welche Task ist auf Kern N die Idle-Task? Fuer den Ressourcen-
 * monitor (programme.c): dessen ticks_total ist ein direktes Mass
 * dafuer, wie viel Zeit DIESER Kern im Leerlauf verbracht hat — eine
 * Idle-Task laeuft laut Scheduler-Design (siehe task_schedule())
 * garantiert nie auf einem ANDEREN Kern, deshalb ist das ein
 * verlaesslicher Pro-Kern-Wert, nicht nur ein grober Gesamtwert.
 * Gibt -1 zurueck, wenn kern_index ungueltig ist. */
int task_idle_id_von_kern(int kern_index);

/* Context Switch (in ASM) */
extern void context_switch(uint64_t* old_rsp, uint64_t new_rsp);

void fpu_kern_init(void);   /* pro Kern einmal aufrufen */
/* AVX (Nov 2026): ist XSAVE mit AVX-Zustand freigeschaltet (CR4.OSXSAVE, XCR0 = x87|SSE|AVX), sichert der Taskwechsel auch die
 * oberen YMM-Haelften. g_cpu_avx2 = AVX2-Befehle duerfen benutzt werden (CPU kann es UND der Zustand wird gesichert). */
extern int g_fpu_xsave, g_cpu_avx2;
void fpu_xsave_ins(void* bereich);    /* 64-Byte-ausgerichtet, mind. TASK_FPU_BYTES; ohne XSAVE: fxsave */
void fpu_xrstor_aus(const void* bereich);
void fpu_xcr0_wiederherstellen(void); /* nach dem Aufwachen aus S3 (XCR0 ist dann zurueckgesetzt) */

#endif /* TASK_H */
