/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "task.h"
#include "userspace.h"
#include "heap.h"
#include "string.h"
#include "gdt.h"
#include "console.h"
#include "wm.h"
#include "timer.h"
#include "smp.h"
#include "smp_lock.h"
#include "idt.h"
#include "http.h"   /* netz_diag(): Stack-Messung wird in "Details >>" gemeldet */
#include "serial.h"

/*
 * Preemptiver Round-Robin-Scheduler
 *
 * Der Timer-IRQ ruft task_schedule() auf.
 * Dort wird der CPU-Kontext der aktuellen Task gesichert
 * und der Kontext der nächsten Task wiederhergestellt.
 *
 * Context Switch passiert in ASM (context_switch.asm):
 *   1. Alle Register auf den aktuellen Stack pushen
 *   2. Stack-Pointer der alten Task speichern
 *   3. Stack-Pointer der neuen Task laden
 *   4. Alle Register vom neuen Stack poppen
 *   5. ret → springt zur neuen Task
 */

static struct task tasks[TASK_MAX] __attribute__((aligned(64)));

/* ── FPU/SSE pro Task ────────────────────────────────────────────────
 * Der Kernel selbst rechnet nie mit Gleitkomma (-mno-sse), aber
 * Programme duerfen es. Der Zustand (x87 + XMM + MXCSR) gehoert zur Task:
 * beim Wechsel wird er in task.fpu gesichert und der der naechsten Task
 * geladen — sonst wuerden sich Programme (besonders auf mehreren Kernen)
 * gegenseitig die Rechenwerte ueberschreiben. */
int g_fpu_xsave = 0, g_cpu_avx2 = 0;
static uint64_t g_xcr0 = 0;
void fpu_xsave_ins(void* b) {
    if (g_fpu_xsave) __asm__ volatile("xsave (%0)" : : "r"(b), "a"((uint32_t)g_xcr0), "d"((uint32_t)(g_xcr0 >> 32)) : "memory");
    else __asm__ volatile("fxsave (%0)" : : "r"(b) : "memory");
}
void fpu_xrstor_aus(const void* b) {
    if (g_fpu_xsave) __asm__ volatile("xrstor (%0)" : : "r"(b), "a"((uint32_t)g_xcr0), "d"((uint32_t)(g_xcr0 >> 32)) : "memory");
    else __asm__ volatile("fxrstor (%0)" : : "r"(b) : "memory");
}
static inline void fpu_sichern(struct task* t) { fpu_xsave_ins(t->fpu); }
static inline void fpu_laden(struct task* t)   { fpu_xrstor_aus(t->fpu); }
static inline void xcr0_setzen(uint64_t v) {
    __asm__ volatile("xsetbv" : : "c"(0), "a"((uint32_t)v), "d"((uint32_t)(v >> 32)));
}
void fpu_xcr0_wiederherstellen(void) {
    if (!g_fpu_xsave) return;
    uint64_t cr4; __asm__ volatile("mov %%cr4, %0" : "=r"(cr4));
    cr4 |= (1ULL << 18);
    __asm__ volatile("mov %0, %%cr4" : : "r"(cr4));
    xcr0_setzen(g_xcr0);
}
static inline void fpu_frisch(void) {
    uint32_t mxcsr = 0x1F80;   /* alle SSE-Ausnahmen maskiert (Standard) */
    __asm__ volatile("fninit; ldmxcsr %0" : : "m"(mxcsr));
}

/* Pro Kern einmal: FXSAVE/SSE im Prozessor freischalten (CR0.MP=1, EM=0,
 * TS=0; CR4.OSFXSR und OSXMMEXCPT). Aufruf auf BSP und jedem AP. */
void fpu_kern_init(void) {
    uint64_t cr0, cr4;
    __asm__ volatile("mov %%cr0, %0" : "=r"(cr0));
    cr0 &= ~((1ULL << 2) | (1ULL << 3));   /* EM, TS aus */
    cr0 |= (1ULL << 1);                    /* MP an */
    __asm__ volatile("mov %0, %%cr0" : : "r"(cr0));
    __asm__ volatile("mov %%cr4, %0" : "=r"(cr4));
    cr4 |= (1ULL << 9) | (1ULL << 10);
    __asm__ volatile("mov %0, %%cr4" : : "r"(cr4));

    /* XSAVE + AVX: nur wenn die CPU beides kann und der Bereich in TASK_FPU_BYTES passt. Alle Kerne gleich (gleiche CPU);
     * der erste Kern (BSP) entscheidet, die anderen uebernehmen g_xcr0. */
    {
        uint32_t a, b, c, d;
        __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(1), "c"(0));
        int xsave = (c >> 26) & 1, avx = (c >> 28) & 1;
        if (xsave && avx) {
            uint64_t ziel = g_xcr0;
            if (!ziel) {
                __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0xD), "c"(0));
                ziel = (uint64_t)a & 0x7;   /* x87 | SSE | AVX, nichts darueber (AVX-512 braeuchte 2,7 KB je Task) */
            }
            if ((ziel & 0x7) == 0x7) {
                cr4 |= (1ULL << 18);   /* OSXSAVE */
                __asm__ volatile("mov %0, %%cr4" : : "r"(cr4));
                xcr0_setzen(ziel);
                __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0xD), "c"(0));
                if (b <= TASK_FPU_BYTES) {
                    g_xcr0 = ziel; g_fpu_xsave = 1;
                    __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(7), "c"(0));
                    g_cpu_avx2 = (b >> 5) & 1;
                } else {
                    xcr0_setzen(0x3);   /* Bereich zu gross: zurueck auf x87+SSE */
                }
            }
        }
    }
    fpu_frisch();
}
/* Minimal-SMP, Schritt B (siehe SMP_STATUS.md): JEDER Kern hat seine
 * EIGENE "aktuell laufende Task" — ohne das wuerden sich zwei Kerne,
 * die gleichzeitig verschiedene Tasks ausfuehren, gegenseitig eine
 * einzige globale current_task ueberschreiben. Index 0 ist immer der
 * BSP (siehe smp_eigener_kern_index()). Der einzelne Kern-Fall
 * (current_task_pro_kern[0]) verhaelt sich exakt wie das alte,
 * einzelne current_task vorher — SMP_MAX_KERNE statt einer festen 1
 * kostet nichts, wenn nur ein Kern existiert. */
static int current_task_pro_kern[SMP_MAX_KERNE];
#define current_task (current_task_pro_kern[smp_eigener_kern_index()])
static int task_count = 0;
static int scheduler_enabled = 0;

/* Minimal-SMP, Schritt B: welche Task ist auf Kern N die Idle-Task,
 * auf die zurueckgefallen wird, wenn nichts anderes bereit ist —
 * siehe task_ap_idle_erstellen()/task_ap_aktuelle_setzen() und
 * task_schedule() weiter unten. */
static int idle_task_von_kern[SMP_MAX_KERNE];

/* Idle-Task — läuft wenn nichts anderes zu tun ist */
/*
 * Leerlauf-Task.
 *
 * ACHTUNG — hier lag eine Sackgasse:
 *
 * Frueher stand hier nur "while (1) hlt;". Wer dorthin wechselte,
 * kam nie wieder heraus. Das Umschalten funktioniert naemlich
 * reihum: Jede Task muss von sich aus wieder abgeben. Eine Task,
 * die das nicht tut, haelt das ganze System an — und weil die
 * Hauptschleife dann keine Ereignisse mehr verarbeitet, wirkt es,
 * als waeren Tastatur und Maus kaputt.
 *
 * Jetzt wartet sie auf einen Interrupt und gibt danach sofort
 * wieder ab.
 */
static void idle_task_entry(void) {
    while (1) {
        __asm__ volatile("hlt");   /* auf den naechsten Interrupt warten */
        task_yield();              /* und sofort weitergeben */
    }
}

/* Die Leerlauf-Task bekommt beim Anlegen immer die 1 —
 * Task 0 ist der Kernel selbst. */
#define TASK_IDLE_ID 1

void task_init(void) {
    memset(tasks, 0, sizeof(tasks));

    /* Task 0 = der aktuelle Kernel-Thread (wird zur "Main Task") */
    tasks[0].id = 0;
    tasks[0].state = TASK_STATE_RUNNING;
    tasks[0].priority = TASK_PRIO_NORMAL;
    tasks[0].ring = 0;

    char name[] = "kernel_main";
    int i = 0;
    while (name[i] && i < 31) { tasks[0].name[i] = name[i]; i++; }
    tasks[0].name[i] = 0;

    /* Stack ist der aktuelle Kernel-Stack — nicht allokiert, also nicht freigeben */
    tasks[0].kernel_stack = 0;
    tasks[0].kernel_stack_base = 0;

    /*
     * Adressraum des Kernels merken.
     *
     * Ohne das blieb CR3 beim Zurueckwechseln auf dem Adressraum
     * des zuletzt gelaufenen Programms stehen — der Scheduler
     * ueberspringt den Wechsel naemlich bei cr3 == 0.
     *
     * Der Kernel lief dann in fremden Seitentabellen. Bei
     * kooperativem Umschalten faellt das kaum auf, weil an genau
     * definierten Stellen gewechselt wird. Bei Verdraengung trifft
     * es beliebige Stellen — auch mitten in einer
     * Speicheroperation.
     */
    __asm__ volatile("mov %%cr3, %0" : "=r"(tasks[0].cr3));

    current_task = 0;
    task_count = 1;

    /* Idle-Task erstellen (läuft bei leerer Queue) */
    task_create_kernel("idle", idle_task_entry);
    tasks[TASK_IDLE_ID].ist_idle = 1;

    /* Alle Kerne AUSSER dem BSP zunaechst auf "ungueltig" (-1) statt
     * auf 0 (Kernel-Main!) stehen lassen — sonst wuerde
     * task_idle_id_von_kern() fuer einen Kern, der (noch) keine
     * SMP-Verdraengung aktiviert hat (siehe smp_scheduling_
     * aktivieren()), faelschlich Task 0 als "seine Idle-Task"
     * melden. Der Ressourcenmonitor (programme.c) nutzt genau diese
     * Funktion fuer die Pro-Kern-CPU-Auslastung und muss einen
     * solchen Kern sauber uebergehen koennen. */
    for (int i = 1; i < SMP_MAX_KERNE; i++) idle_task_von_kern[i] = -1;
    idle_task_von_kern[0] = TASK_IDLE_ID;   /* Kern 0 = BSP, siehe smp_eigener_kern_index() */

    scheduler_enabled = 1;
}

/*
 * Stack für eine neue Task vorbereiten.
 *
 * Wir simulieren einen "als ob die Task gerade unterbrochen wurde" Zustand:
 * Die Register werden auf den Stack gepusht, so dass context_switch()
 * sie poppen und zur Entry-Funktion springen kann.
 */
/*
 * Stack einer neuen Task so aufbauen, wie context_switch() ihn
 * beim Zurueckkehren erwartet.
 *
 * ACHTUNG — hier lag ein schwer zu findender Fehler:
 *
 * context_switch() sichert die Register mit push in dieser
 * Reihenfolge:  RFLAGS, R15, R14 ... RBX, RAX
 * RAX liegt danach also GANZ UNTEN, direkt beim Stack-Zeiger,
 * RFLAGS ganz oben, und darueber die Ruecksprungadresse.
 *
 * Beim Herstellen muss genau diese Anordnung entstehen. Da
 * *(--sp) nach unten schreibt, muss RAX ZULETZT geschrieben
 * werden — nicht zuerst.
 *
 * Frueher stand hier die Pop-Reihenfolge (RAX zuerst, RFLAGS
 * zuletzt). Damit landete der RFLAGS-Wert im RAX-Platz und
 * umgekehrt: popfq holte sich eine Null und schaltete damit das
 * Interrupt-Flag ab. Ab dem ersten Umschalten waren Tastatur,
 * Maus und Timer tot — der Einsprungpunkt stimmte nur zufaellig,
 * weil die Byte-Anzahl passte.
 */
static void task_entry_trampolin(void);   /* siehe unten */

static uint64_t setup_kernel_stack(uint64_t stack_top, void (*entry)(void)) {
    uint64_t* sp = (uint64_t*)stack_top;

    /* Zuoberst: wohin das ret am Ende springt.
     * Immer das Trampolin — es loest die Scheduler-Sperre und
     * ruft dann die eigentliche Funktion. */
    (void)entry;
    *(--sp) = (uint64_t)task_entry_trampolin;   /* RIP */

    /* Dann in der PUSH-Reihenfolge von context_switch */
    *(--sp) = 0x202;                /* RFLAGS — IF=1, Interrupts an */
    *(--sp) = 0;                    /* R15 */
    *(--sp) = 0;                    /* R14 */
    *(--sp) = 0;                    /* R13 */
    *(--sp) = 0;                    /* R12 */
    *(--sp) = 0;                    /* R11 */
    *(--sp) = 0;                    /* R10 */
    *(--sp) = 0;                    /* R9  */
    *(--sp) = 0;                    /* R8  */
    *(--sp) = 0;                    /* RBP */
    *(--sp) = 0;                    /* RDI */
    *(--sp) = 0;                    /* RSI */
    *(--sp) = 0;                    /* RDX */
    *(--sp) = 0;                    /* RCX */
    *(--sp) = 0;                    /* RBX */
    *(--sp) = 0;                    /* RAX — zuletzt, liegt unten */

    return (uint64_t)sp;
}

/* Ist Kern kern_index GERADE JETZT frei (seine aktuelle Task ist als
 * Idle markiert)? Einfaches, sofort verfuegbares Signal fuer
 * task_create_kernel() unten — bewusst KEINE feine Auslastungs-
 * Prozentzahl (die lebt in programme.c/resmon, task.c soll nicht von
 * UI-Code abhaengen), sondern nur "beschaeftigt oder nicht", zum
 * Zeitpunkt der Entscheidung. */
static int kern_ist_gerade_frei(int kern_index) {
    if (kern_index < 0 || kern_index >= SMP_MAX_KERNE) return 0;
    int tid = current_task_pro_kern[kern_index];
    if (tid < 0 || tid >= TASK_MAX) return 1;   /* kein gueltiger Eintrag, sicherheitshalber als frei behandeln */
    return tasks[tid].ist_idle;
}

/* Welcher Kern hat GERADE JETZT am wenigsten zu tun? Zusaetzliche
 * Kerne werden ZUERST geprueft (bevorzugt vor dem BSP, siehe
 * task.h) — der BSP wird nur gewaehlt, wenn wirklich jeder andere
 * Kern gerade beschaeftigt ist. Gibt -1 zurueck, wenn es keine
 * zusaetzlichen Kerne gibt ODER alle (inklusive BSP) gerade
 * beschaeftigt sind — in beiden Faellen entscheidet der normale
 * Rundlauf ohne Praeferenz, siehe task_schedule(). Wird bei JEDER
 * Task-Erstellung aufgerufen (siehe task_create_kernel()) — bei
 * Idle-Tasks (ist_idle=1) voellig folgenlos, weil task_schedule()
 * jede Idle-Task schon VOR der bevorzugter_kern-Pruefung ueberspringt
 * (siehe dort) — kein Sonderfall fuer task_ap_idle_erstellen() noetig. */
static int wenigsten_ausgelasteten_kern_ermitteln(int ausser_id) {
    int kerne = smp_kern_anzahl();
    if (kerne <= 1) return -1;

    /* Phase 1 (SMP_PLAN.md): Vorher entschied "laeuft dort gerade die Idle-Task?". Zwei kurz nacheinander erzeugte Tasks sahen denselben
     * Kern als frei (die erste lief ja noch nicht) und landeten beide dort, waehrend andere Kerne leer blieben. Jetzt zaehlt die Zahl der
     * schon DORTHIN GELEGTEN Tasks (bevorzugter_kern), unabhaengig davon, ob sie schon liefen -- die Zuweisung sieht sich also selbst.
     * Es kommen nur Kerne in Frage, die wirklich schedulen (smp_kern_parkbar: gestartet UND Idle-Task eingetragen); bei Gleichstand
     * gewinnt ein Zusatzkern vor dem BSP (wie bisher). Die neue Task selbst (ausser_id) zaehlt nicht mit. */
    int bester = -1, beste_last = 0x7FFFFFFF;
    for (int n = 0; n < kerne; n++) {
        int k = (n + 1) % kerne;   /* 1, 2, ..., kerne-1, dann 0 (BSP) */
        if (k != 0 && !smp_kern_parkbar(k)) continue;
        int last = 0;
        for (int i = 0; i < TASK_MAX; i++) {
            if (i == ausser_id) continue;
            if (tasks[i].state == TASK_STATE_FREE || tasks[i].state == TASK_STATE_ZOMBIE) continue;
            if (tasks[i].ist_idle) continue;
            if (tasks[i].bevorzugter_kern == k) last++;
        }
        if (last < beste_last) { beste_last = last; bester = k; }
    }
    return bester;
}

/* -2 = normale Kernwahl (siehe unten); sonst: genau dieser Kern, gesetzt
 * von task_create_kernel_auf_kern() — VOR dem Veroeffentlichen der Task
 * (state READY), damit kein anderer Kern sie in der Zwischenzeit greift. */
static int erzwungener_kern = -2;

static int neu_ruhend = 0;

int task_create_kernel_auf_kern(const char* name, void (*entry)(void), int kern) {
    kernel_lock();
    erzwungener_kern = kern;
    int id = task_create_kernel(name, entry);
    erzwungener_kern = -2;
    kernel_unlock();
    return id;
}

/* Wie task_create_kernel_auf_kern() (kern == -2: normale Kernwahl), aber
 * die Task startet BLOCKED und wird erst mit task_freigeben() lauffaehig.
 * Noetig fuer elf.c: Startdaten (Einsprung, Adressraum) muessen VOR dem
 * ersten Lauf stehen — auf SMP kann ein anderer Kern eine frisch
 * erzeugte READY-Task sofort greifen. */
int task_create_ruhend(const char* name, void (*entry)(void), int kern) {
    kernel_lock();
    neu_ruhend = 1;
    int id = task_create_kernel_auf_kern(name, entry, kern);
    neu_ruhend = 0;
    kernel_unlock();
    return id;
}

/* Kernel-Task, die bewusst im Adressraum des KERNELS laeuft (nicht im cr3 des Aufrufers). task_create_kernel() uebernimmt
 * das gerade geladene cr3 - aus einem Syscall heraus waere das der Adressraum des Programms: die neue Task zaehlte dann als
 * Thread dieses Programms (sein Adressraum wird nie freigegeben, Aufraeumen beim Programmende greift nicht). Fuer
 * Dienst-Aufgaben, die nur Kernel-Speicher anfassen (Tonmischer, Tonkanaele), ist das hier der richtige Weg. */
int task_create_kernel_systemraum(const char* name, void (*entry)(void), int kern) {
    int id = task_create_ruhend(name, entry, kern);
    if (id < 0) return id;
    kernel_lock();
    tasks[id].cr3 = tasks[0].cr3;   /* Task laeuft noch nicht (BLOCKED): gefahrlos */
    kernel_unlock();
    task_freigeben(id);
    return id;
}

void task_freigeben(int id) {
    if (id < 0 || id >= TASK_MAX) return;
    kernel_lock();
    if (tasks[id].state == TASK_STATE_BLOCKED) tasks[id].state = TASK_STATE_READY;
    if (tasks[id].bevorzugter_kern > 0) smp_kern_aufwecken(tasks[id].bevorzugter_kern);   /* SMP-Phase 2: schlafenden Zielkern sofort wecken */
    kernel_unlock();
}

int task_create_kernel(const char* name, void (*entry)(void)) {
    /* Minimal-SMP, Schritt B, Weg 2: schuetzt sowohl die Slot-Suche
     * (zwei Kerne duerften nie denselben freien Slot waehlen) als
     * auch kmalloc() — rekursiv (smp_lock.h), kein Deadlock falls der
     * Aufrufer schon sperrt. */
    kernel_lock();

    /* Freien Slot finden */
    int id = -1;
    for (int i = 0; i < TASK_MAX; i++) {
        if (tasks[i].state == TASK_STATE_FREE) {
            id = i;
            break;
        }
    }
    if (id < 0) { kernel_unlock(); return -1; }

    struct task* t = &tasks[id];
    memset(t, 0, sizeof(struct task));

    t->id = id;
    /* Die Task bleibt BLOCKED, bis ALLES eingerichtet ist (Stack, rsp, cr3, entry). Fruehere Fassung setzte hier gleich READY: task_schedule()
     * nimmt die Kernel-Sperre NICHT, ein anderer Kern konnte die halbfertige Task waehlen und mit rsp=0 anspringen -> context_switch poppt Nullen,
     * ret springt nach 0x8000 (AP-Trampolin), #GP, Triple Fault. Im QEMU-Test beim Laden einer Webseite (browser_bild wird erzeugt) gefunden;
     * auf echter Hardware vermutlich die Ursache fuer "Einfrieren/Absturz beim Seitenladen". */
    t->state = TASK_STATE_BLOCKED;
    t->priority = TASK_PRIO_NORMAL;
    t->ring = 0;

    /* "Nicht mehr nur zwei Sonderfaelle" (siehe Chat-Verlauf): JEDE
     * neue Task bekommt hier automatisch den gerade freiesten Kern
     * zugewiesen — nicht mehr nur ScanDisk/Defrag ueber eine eigene
     * Funktion. Betrifft damit auch jedes kuenftige, ganz normale
     * ueber elf.c gestartete Programm, ohne dass es davon wissen
     * muss. Fuer Idle-Tasks (task_ap_idle_erstellen()) folgenlos,
     * siehe Kommentar bei wenigsten_ausgelasteten_kern_ermitteln(). */
    t->bevorzugter_kern = (erzwungener_kern != -2) ? erzwungener_kern
                                                  : wenigsten_ausgelasteten_kern_ermitteln(id);

    int i = 0;
    while (name[i] && i < 31) { t->name[i] = name[i]; i++; }
    t->name[i] = 0;

    /* Kernel-Stack allokieren */
    t->kernel_stack_base = (uint64_t)kmalloc(TASK_KERNEL_STACK);
    if (!t->kernel_stack_base) {
        t->state = TASK_STATE_FREE;
        kernel_unlock();
        return -1;
    }
    t->kernel_stack = t->kernel_stack_base + TASK_KERNEL_STACK;
    /* Stack-Messung: Muster einfuellen; beim Freigeben zeigt die erste nicht mehr gleiche Stelle von unten, wie tief der Stack
     * wirklich benutzt wurde (siehe task_ressourcen_freigeben). Der Stack hat keinen Waechter: ein Ueberlauf schreibt still in
     * den Nachbarblock im Heap. */
    for (uint64_t* w = (uint64_t*)t->kernel_stack_base; w < (uint64_t*)t->kernel_stack; w++) *w = TASK_STACK_MUSTER;

    /* Einsprungfunktion merken — das Trampolin ruft sie auf */
    t->entry = entry;

    /* Stack vorbereiten */
    t->rsp = setup_kernel_stack(t->kernel_stack, entry);

    /* CR3 = aktuelles Page Directory (shared in Phase 4) */
    __asm__ volatile("mov %%cr3, %0" : "=r"(t->cr3));

    if (id >= task_count) task_count = id + 1;

    /* JETZT erst veroeffentlichen: alle Felder muessen fuer andere Kerne sichtbar sein, bevor der Zustand READY wird. */
    __sync_synchronize();
    t->state = neu_ruhend ? TASK_STATE_BLOCKED : TASK_STATE_READY;
    __sync_synchronize();

    if (t->state == TASK_STATE_READY && t->bevorzugter_kern > 0) smp_kern_aufwecken(t->bevorzugter_kern);   /* SMP-Phase 2: Zielkern sofort aus hlt wecken statt auf seinen naechsten Timer zu warten */
    kernel_unlock();
    return id;
}

int task_create_user(const char* name, void (*entry)(void)) {
    /* Phase 4: User-Mode Tasks laufen erstmal noch in Ring 0
     * mit separatem Stack. Echter Ring-3-Übergang kommt
     * wenn Syscalls implementiert sind. */
    int id = task_create_ruhend(name, entry, -2);   /* BLOCKED, bis die Felder unten gesetzt sind (siehe task_create_kernel) */
    if (id >= 0) {
        tasks[id].ring = 3;  /* Markiert als User-Task */

        /* User-Stack allokieren — eigener kmalloc()-Aufruf, deshalb
         * eigene (rekursive) Sperre, siehe task_create_kernel(). */
        kernel_lock();
        tasks[id].user_stack_base = (uint64_t)kmalloc(TASK_USER_STACK);
        tasks[id].user_stack = tasks[id].user_stack_base + TASK_USER_STACK;
        kernel_unlock();
        task_freigeben(id);
    }
    return id;
}

struct task* task_current(void) {
    return &tasks[current_task];
}

int task_current_id(void) {
    return current_task;
}

void task_exit(void) {
    tasks[current_task].state = TASK_STATE_ZOMBIE;

    /* Die Kernel-Sperre ganz abgeben, bevor wir uns verabschieden — wir
     * kommen nie zurueck, um sie selbst freizugeben. */
    kernel_lock_ganz_freigeben();

    /* task_yield() KANN wirkungslos bleiben: ist gerade ein anderer Kern
     * mitten im Taskwechsel (schedule_laeuft belegt), kehrt task_schedule()
     * sofort zurueck, ohne zu wechseln. Frueher folgte hier ein
     * "while (1) hlt" — mit gesperrten Interrupts (wir kommen aus einem
     * Syscall) schlief der Kern fuer immer, und die Kernel-Sperre blieb
     * dabei belegt: das ganze System fror ein, sobald man ein Programm
     * schloss. Deshalb: wiederholen, bis wirklich gewechselt wurde (eine
     * Zombie-Task wird nie wieder als bereit gewaehlt). */
    for (;;) {
        task_yield();
        __asm__ volatile("pause");
    }
}

/* Gemeinsames Aufraeumen fuer eine beendete Task — von aussen
 * (task_kill, sofort) oder verzoegert fuer einen bereits als
 * TASK_STATE_ZOMBIE markierten Slot (task_zombies_reinigen).
 *
 * WICHTIG: darf NIE fuer current_task aufgerufen werden — wir wuerden
 * sonst den eigenen, gerade benutzten Kernel-Stack unter uns selbst
 * wegreissen (kfree() waehrend wir noch darauf laufen). Deshalb wird
 * eine frisch ueber task_exit() beendete Task nicht sofort befreit,
 * sondern bleibt bis zum naechsten task_yield() einer ANDEREN Task
 * als Zombie liegen — siehe task_zombies_reinigen(). */
static void task_ressourcen_freigeben(int id) {
    /* Minimal-SMP, Schritt B (siehe SMP_STATUS.md), Weg 2: schuetzt
     * sich selbst, unabhaengig davon, ob der Aufrufer (task_kill()
     * direkt, oder task_zombies_reinigen() ueber task_yield()) die
     * Sperre schon haelt — REKURSIV (smp_lock.h), deshalb kein
     * Deadlock, wenn sie es doch schon tut (z.B. SYS_YIELD, das
     * syscall_handler() schon gesperrt hat). */
    kernel_lock();

    if (tasks[id].linux_proz) { extern void linux_proz_freigeben(void* p); linux_proz_freigeben(tasks[id].linux_proz); tasks[id].linux_proz = 0; }
    if (tasks[id].win_proz) { extern void windows_task_frei(void* p, int id); windows_task_frei(tasks[id].win_proz, id); tasks[id].win_proz = 0; tasks[id].gs_base = 0; }
    { extern void spielnetz_task_ende(int); spielnetz_task_ende(id); }
    wm_destroy_windows_for_task(id);   /* Geisterfenster-Fix — schliesst
                                        * jedes Fenster, das dieser Task
                                        * noch gehoert hat */

    if (tasks[id].kernel_stack_base) {
        /* Stack-Messung auswerten: von unten das erste vom Muster abweichende Wort. Nur ein NEUER Hoechstwert oder ein
         * (fast) voller Stack wird gemeldet, damit "Details >>" nicht mit jeder beendeten Task zugeschrieben wird. */
        {
            const uint64_t* w = (const uint64_t*)tasks[id].kernel_stack_base;
            uint32_t woerter = TASK_KERNEL_STACK / 8, frei = 0;
            while (frei < woerter && w[frei] == TASK_STACK_MUSTER) frei++;
            uint32_t belegt_kb = (uint32_t)(((woerter - frei) * 8u + 1023u) / 1024u);
            static uint32_t hoechst_kb = 0;
            if (frei < 64) {   /* weniger als 512 Byte Luft: wahrscheinlich ueber den Rand gelaufen */
                netz_diag("STACK VOLL/UEBERLAUF? Task, KB belegt von 128:", tasks[id].name, (long)belegt_kb, -1);
                serial_debug_print("[task] Kernel-Stack einer Task fast oder ganz belegt: Ueberlauf moeglich.\n");
            } else if (belegt_kb > hoechst_kb) {
                netz_diag("Stack-Hoechststand Task, KB belegt von 128:", tasks[id].name, (long)belegt_kb, -1);
            }
            if (belegt_kb > hoechst_kb) hoechst_kb = belegt_kb;
        }
        kfree((void*)tasks[id].kernel_stack_base);
        tasks[id].kernel_stack_base = 0;
    }
    if (tasks[id].user_stack_base) {
        kfree((void*)tasks[id].user_stack_base);
        tasks[id].user_stack_base = 0;
    }

    /* Eigenen Adressraum eines Programms freigeben — aber nur, wenn er
     * wirklich privat ist und niemand mehr damit arbeitet: nicht der des
     * Kernels, nicht der einer anderen lebenden Task (task_create merkt
     * sich das cr3 des Erstellers) und nicht der, der auf DIESEM Kern
     * gerade geladen ist. Im Zweifel bleibt er liegen (Leck statt Absturz). */
    uint64_t cr3 = tasks[id].cr3;
    { extern void hv_aufraeumen_fuer_task(int); hv_aufraeumen_fuer_task(id); }   /* Hardware-Virtualisierung: Gast des Programms freigeben */
    /* Tonkanaele (tonkanal.c) gehoeren dem ganzen Programm: erst freigeben, wenn kein anderer Thread desselben Adressraums mehr lebt */
    if (cr3 && cr3 != tasks[0].cr3) {
        int letzter = 1;
        for (int i = 0; i < TASK_MAX && letzter; i++)
            if (i != id && tasks[i].state != TASK_STATE_FREE && tasks[i].state != TASK_STATE_ZOMBIE && tasks[i].cr3 == cr3) letzter = 0;
        if (letzter) { extern void tonkanal_prozess_ende(uint64_t); tonkanal_prozess_ende(cr3); extern void uvc_prozess_ende(uint64_t); uvc_prozess_ende(cr3); }
    }
    if (cr3 && cr3 != tasks[0].cr3) {
        uint64_t geladen;
        __asm__ volatile("mov %%cr3, %0" : "=r"(geladen));
        int geteilt = ((geladen & ~0xFFFULL) == (cr3 & ~0xFFFULL));
        for (int i = 0; i < TASK_MAX && !geteilt; i++)
            if (i != id && tasks[i].state != TASK_STATE_FREE
                && tasks[i].cr3 == cr3) geteilt = 1;
        if (!geteilt)
            userspace_destroy_address_space((uint64_t*)(uintptr_t)cr3);
    }
    tasks[id].cr3 = 0;

    tasks[id].state = TASK_STATE_FREE;

    kernel_unlock();
}

/* Zombies anderer Tasks einsammeln — Gegenstueck zu task_exit(), das
 * nur TASK_STATE_ZOMBIE setzt, aber nie selbst aufraeumt (waere
 * unsicher, siehe Kommentar bei task_ressourcen_freigeben). Ohne das
 * blieb jede ueber die eigene "x"-Schliessen-Taste beendete Task fuer
 * immer als Zombie im Task-Manager stehen — der Slot wurde nie wieder
 * frei, das Fenster war zwar weg, der Prozess-Eintrag aber nicht.
 *
 * Bewusst NICHT im Timer-Interrupt (task_schedule() wird auch von
 * dort gerufen) — kfree() aus einem IRQ heraus waere riskant, falls
 * der Heap gerade mitten in einer anderen Allokation unterbrochen
 * wurde. task_yield() dagegen wird immer aus normalem Programm-
 * /Syscall-Kontext gerufen, nie aus dem Timer-IRQ direkt. */
static volatile int schedule_laeuft;   /* Definition weiter unten */

static void task_zombies_reinigen(void) {
    /* SMP: Ein Zombie darf erst freigegeben werden, wenn KEIN Kern mehr
     * auf seinem Kernel-Stack laeuft. Frueher wurde nur die eigene
     * current_task ausgenommen — ein anderer Kern konnte so den Stack
     * einer Task freigeben (kfree, wiederverwendet/ueberschrieben), die
     * gerade noch ihr eigenes task_exit()/task_schedule() auf diesem Stack
     * beendete -> Ruecksprung ins Leere (RIP=0, #GP auf dem Zusatzkern,
     * roter Balken). Deshalb: (1) Scheduler-Flag halten — solange ein Kern
     * mitten im Wechsel ist, ist es gesetzt und wir tun nichts; (2) keine
     * Task freigeben, die auf irgendeinem Kern als aktuelle gefuehrt wird. */
    if (__sync_lock_test_and_set(&schedule_laeuft, 1)) return;

    for (int i = 1; i < TASK_MAX; i++) {   /* Kernel-Main (0) ueberspringen */
        if (tasks[i].state != TASK_STATE_ZOMBIE) continue;
        int laeuft_noch = 0;
        for (int k = 0; k < SMP_MAX_KERNE; k++)
            if (current_task_pro_kern[k] == i) laeuft_noch = 1;
        if (laeuft_noch) continue;
        task_ressourcen_freigeben(i);
    }

    __sync_lock_release(&schedule_laeuft);
}

void task_kill(int id) {
    if (id < 0 || id >= TASK_MAX) return;
    if (id == 0) return;  /* Kernel-Main darf nicht gekillt werden */
    if (id == current_task) return;   /* siehe task_ressourcen_freigeben */

    tasks[id].state = TASK_STATE_ZOMBIE;
    /* Laeuft die Task gerade auf einem ANDEREN Kern, nur als Zombie
     * markieren — task_zombies_reinigen() gibt sie frei, sobald dort
     * niemand mehr auf ihrem Stack ist. */
    for (int k = 0; k < SMP_MAX_KERNE; k++)
        if (current_task_pro_kern[k] == id) return;
    task_ressourcen_freigeben(id);
}

void task_block(int id) {
    if (id < 0 || id >= TASK_MAX) return;
    tasks[id].state = TASK_STATE_BLOCKED;
}

void task_unblock(int id) {
    if (id < 0 || id >= TASK_MAX) return;
    if (tasks[id].state == TASK_STATE_BLOCKED) {
        tasks[id].state = TASK_STATE_READY;
    }
}

/*
 * Scheduler — Round Robin
 *
 * Wird vom Timer-IRQ aufgerufen (alle 10ms bei 100Hz).
 * Wählt die nächste READY-Task und wechselt dorthin.
 */
/*
 * Schutz gegen Selbstunterbrechung.
 *
 * Bei verdraengendem Umschalten kann der Timer den Scheduler
 * mitten in der Auswahl unterbrechen — dann liefe er ein zweites
 * Mal, waehrend current_task und die Zustaende noch nicht
 * zusammenpassen. Das Ergebnis waere ein Sprung auf einen halb
 * gesicherten Stack.
 *
 * Die Sperre wird von derjenigen Task wieder geloest, die nach
 * dem Wechsel weiterlaeuft — deshalb steht sie hinter
 * context_switch().
 */
static volatile int schedule_laeuft = 0;
static unsigned long long g_wechsel_pro_kern[SMP_MAX_KERNE];   /* echte Taskwechsel je Kern (Phase 0) */
unsigned long long task_wechsel_zaehler(int kern) { return (kern >= 0 && kern < SMP_MAX_KERNE) ? g_wechsel_pro_kern[kern] : 0; }

/*
 * Trampolin fuer frisch erzeugte Tasks.
 *
 * ACHTUNG — hier lag ein toedlicher Fehler:
 *
 * task_schedule() setzt vor dem Umschalten eine Sperre gegen
 * Selbstunterbrechung und loest sie NACH context_switch() wieder.
 * Das klappt bei jeder Task, die schon einmal lief — sie kehrt
 * genau dorthin zurueck.
 *
 * Eine FRISCHE Task kehrt aber nicht zurueck: Ihr Stack springt
 * direkt zur Einsprungfunktion. Die Sperre blieb also fuer immer
 * gesetzt, es wurde nie wieder umgeschaltet, und die
 * Hauptschleife kam aus der Leerlauf-Task nicht mehr heraus.
 * Das ganze System stand.
 *
 * Deshalb laeuft jede neue Task ueber dieses Trampolin: Es loest
 * zuerst die Sperre und ruft dann die eigentliche Funktion.
 */
static void task_entry_trampolin(void) {
    __sync_lock_release(&schedule_laeuft);
    fpu_frisch();   /* neue Task: sauberer FPU-Zustand (nicht der der Vorgaenger-Task) */
    /* Minimal-SMP, Schritt B: die ALLGEMEINE Kernel-Sperre (nicht
     * schedule_laeuft) wurde vom Aufrufer gehalten, der letztlich zu
     * dieser frischen Task gewechselt hat (Syscall-Handler oder
     * Timer-IRQ, siehe syscall.c/idt.c) — eine frische Task "kehrt"
     * aber nie normal dorthin zurueck, sie startet hier komplett neu.
     * Deshalb muss sie die Sperre HIER stellvertretend loesen, genau
     * wie schedule_laeuft direkt darueber aus demselben Grund. */
    kernel_unlock();

    struct task* t = &tasks[current_task];
    if (t->entry) {
        t->entry();
    }

    /* Kehrt die Funktion zurueck, ist die Task fertig. */
    task_exit();
}

/* SMP-Phase 3: Laeuft Task i gerade (oder noch) auf irgendeinem Kern? Dann darf sie nicht als bereit gewaehlt werden: ihr Kontext ist noch
 * nicht gesichert. */
static int task_laeuft_auf_kern(int i) {
    for (int k = 0; k < SMP_MAX_KERNE; k++) if (current_task_pro_kern[k] == i) return 1;
    return 0;
}

/* Wartende Task bereit? (Weckruf angekommen oder Zeitlimit erreicht) */
static int warter_ist_bereit(int i, uint64_t jetzt) {
    if (!tasks[i].wartet_auf) return 0;
    return tasks[i].aufgeweckt || (tasks[i].wecke_tick && jetzt >= tasks[i].wecke_tick);
}

/* Diagnose: ein Task-Wechsel auf einen ungueltigen gespeicherten rsp (z.B. 0x50) laesst context_switch Nullen aus dem niedrigen Speicher poppen und
 * per ret nach 0x8000 (AP-Trampolin) springen: Kern fuehrt es im Long Mode aus, #GP, Triple Fault (im QEMU-Test beim Seitenladen gefunden). Hier wird
 * so ein Wechsel abgefangen und beschrieben. */
static void sched_hex(const char* name, uint64_t v) {
    static const char hx[] = "0123456789ABCDEF";
    serial_debug_print(name);
    for (int i = 15; i >= 0; i--) serial_debug_putc(hx[(v >> (i * 4)) & 15]);
}
static int rsp_plausibel(int id) {
    uint64_t r = tasks[id].rsp;
    return r >= 0x100000 && (r & 7) == 0;
}
static void sched_rsp_melden(int next, int old, int kern) {
    serial_debug_print("\n[sched] UNGUELTIGER rsp, Wechsel abgebrochen. task="); sched_hex(" id=", (uint64_t)(unsigned)next);
    sched_hex(" rsp=", tasks[next].rsp); sched_hex(" state=", (uint64_t)tasks[next].state);
    sched_hex(" kstack=", tasks[next].kernel_stack_base); sched_hex(" pin=", (uint64_t)(unsigned)tasks[next].bevorzugter_kern);
    sched_hex(" entry=", (uint64_t)(uintptr_t)tasks[next].entry); sched_hex(" kern=", (uint64_t)kern); sched_hex(" alt=", (uint64_t)(unsigned)old);
    sched_hex(" count=", (uint64_t)task_count);
    serial_debug_print(" name="); serial_debug_print(tasks[next].name); serial_debug_print("\n");
}

void task_schedule(void) {
    if (!scheduler_enabled) return;
    if (task_count <= 1) return;
    /* Minimal-SMP, Schritt B: Test-und-Setzen MUSS eine einzige
     * atomare Operation sein, sobald mehr als ein Kern hier gleich-
     * zeitig ankommen kann — vorher stand hier ein einfaches
     * "if (schedule_laeuft) return; schedule_laeuft = 1;", zwei
     * getrennte Schritte. Auf einem einzelnen Kern war das sicher
     * (Interrupts sind waehrend eines Interrupt-Gates aus), auf
     * mehreren Kernen haetten zwei Kerne beide schedule_laeuft==0
     * lesen koennen, bevor einer von ihnen es setzt, und beide
     * gleichzeitig in die Auswahllogik unten laufen. Gleiche Technik
     * wie kernel_lock() (smp_lock.h). */
    if (__sync_lock_test_and_set(&schedule_laeuft, 1)) return;   /* schon mittendrin */

    /* Nächste READY-Task finden */
    int old = current_task;
    int next = current_task;
    int mein_kern = smp_eigener_kern_index();
    int meine_idle = idle_task_von_kern[mein_kern];

    /*
     * Reihum die naechste bereite Task suchen.
     *
     * JEDE als Idle markierte Task wird uebersprungen (Minimal-SMP,
     * Schritt B: es gibt jetzt eine pro Kern, nicht mehr nur die
     * eine urspruengliche TASK_IDLE_ID) — sie ist nur der Rueckfall,
     * wenn fuer DIESEN Kern wirklich nichts anderes laeuft. Sonst
     * bekaeme sie bei jedem zweiten Wechsel Rechenzeit und wuerde
     * die Haelfte der Zeit verschenken.
     */
    int gefunden = 0;
    uint64_t jetzt_scan = timer_get_ticks();
    for (int i = 0; i < TASK_MAX; i++) {
        next = (next + 1) % TASK_MAX;
        if (next >= task_count) next = 0;

        if (tasks[next].ist_idle) continue;      /* jede Idle-Task ueberspringen, nicht nur die des BSP */

        /* "Mittleres SMP": eine Task mit gesetzter Kern-Praeferenz
         * (siehe bevorzugter_kern-Kommentar in task.h) laeuft NUR auf
         * genau diesem Kern — jeder andere Kern soll sie beim
         * Rundlauf einfach uebergehen. -1 bedeutet "keine Praeferenz",
         * betrifft also die allermeisten Tasks gar nicht. */
        if (tasks[next].bevorzugter_kern >= 0 && tasks[next].bevorzugter_kern != mein_kern) continue;

        /* SMP-Phase 3: eine auf ein Ereignis wartende Task wird hier wieder bereit, sobald ihr Weckruf da oder ihr Zeitlimit abgelaufen ist.
         * Nur unter schedule_laeuft und nur, wenn sie auf keinem Kern mehr laeuft (task_laeuft_auf_kern) -- sonst wuerde ein anderer Kern
         * ihren noch nicht gesicherten Kontext starten. */
        if (tasks[next].state == TASK_STATE_BLOCKED && warter_ist_bereit(next, jetzt_scan) && !task_laeuft_auf_kern(next))
            tasks[next].state = TASK_STATE_READY;

        if (tasks[next].angehalten) continue;   /* SuspendThread */

        if (tasks[next].state == TASK_STATE_READY) {
            gefunden = 1;
            break;
        }
    }

    /* Nichts bereit? Dann in die EIGENE Idle-Task dieses Kerns —
     * aber nur, wenn wir nicht ohnehin schon dort sind. */
    if (!gefunden) {
        if (old == meine_idle ||
            tasks[meine_idle].state != TASK_STATE_READY) {
            __sync_lock_release(&schedule_laeuft);
            return;
        }
        next = meine_idle;
    }

    /* Keine andere Task bereit? Bleib bei der aktuellen */
    if (next == old || tasks[next].state != TASK_STATE_READY) {
        __sync_lock_release(&schedule_laeuft);
        return;
    }

    if (!rsp_plausibel(next)) {
        /* Sollte seit der Korrektur in task_create_kernel() nie vorkommen. Nicht wechseln, Task NICHT veraendern (sie kann gleich gueltig sein);
         * nur einmal melden, damit das Protokoll nicht ueberflutet wird. */
        static int gemeldet = 0;
        if (!gemeldet) { gemeldet = 1; sched_rsp_melden(next, old, mein_kern); }
        __sync_lock_release(&schedule_laeuft);
        return;
    }

    /* Alten Zustand aktualisieren */
    if (tasks[old].state == TASK_STATE_RUNNING) {
        tasks[old].state = TASK_STATE_READY;
    } else if (tasks[old].state == TASK_STATE_BLOCKED && warter_ist_bereit(old, jetzt_scan)) {
        tasks[old].state = TASK_STATE_READY;   /* Weckruf kam, bevor sie hier abgegeben hat (SMP-Phase 3) */
    }

    /* CPU-Zeit-Buchhaltung — fuer den Ressourcenmonitor
     * (Systemwerkzeuge). ticks_total/ticks_start standen als Felder
     * schon in der struct, wurden aber nirgends gepflegt. Bewusst
     * genau HIER statt in einem periodischen Abtast-Hook: exakt bei
     * jedem tatsaechlichen Wechsel gemessen, kein Abtast-Fehler
     * moeglich. ticks_start wird bei JEDEM Start (nicht nur beim
     * ersten Mal) neu gesetzt — sonst wuerde die naechste Abrechnung
     * faelschlich "seit Erstellung der Task" statt "seit diesem
     * Turnus" berechnen. */
    uint64_t jetzt_ticks = timer_get_ticks();
    tasks[old].ticks_total += jetzt_ticks - tasks[old].ticks_start;

    /* Zur neuen Task wechseln */
    tasks[next].state = TASK_STATE_RUNNING;
    tasks[next].ticks_start = jetzt_ticks;
    current_task = next;
    g_wechsel_pro_kern[mein_kern]++;

    /*
     * Vor dem Wechsel zwei Dinge einstellen:
     *
     * 1. TSS.RSP0 — der Stack, den die CPU nutzt, wenn diese Task
     *    aus Ring 3 heraus einen Interrupt bekommt. Ohne das
     *    landet der Interrupt-Rahmen an Adresse 0 und das System
     *    steht.
     *
     * 2. CR3 — der Adressraum. Jede Userspace-Task hat ihren
     *    eigenen; ohne Wechsel sieht sie fremden Speicher.
     */
    if (tasks[next].kernel_stack) {
        gdt_set_kernel_stack_fuer_kern(smp_eigener_kern_index(), tasks[next].kernel_stack);
    }

    if (tasks[next].cr3) {
        uint64_t aktuell;
        __asm__ volatile("mov %%cr3, %0" : "=r"(aktuell));
        if (aktuell != tasks[next].cr3) {
            __asm__ volatile("mov %0, %%cr3"
                             : : "r"(tasks[next].cr3) : "memory");
        }
    }

    /* Context Switch (FPU/SSE-Zustand der alten Task sichern, nach der
     * Rueckkehr den der wieder laufenden laden) */
    fpu_sichern(&tasks[old]);
    if (tasks[old].win32) __asm__ volatile("xor %%eax, %%eax\n mov %%ax, %%fs" : : : "eax");   /* FS-Deskriptor des 32-Bit-Windows-Programms nicht weiterreichen (setzt die Basis auf 0) */
    if (tasks[old].fs_base || tasks[next].fs_base) {   /* Linux-TLS: FS-Basis ist pro Kern-MSR, also beim Wechsel setzen */
        uint64_t b = tasks[next].fs_base;
        __asm__ volatile("wrmsr" : : "c"(0xC0000100u), "a"((uint32_t)b), "d"((uint32_t)(b >> 32)));
    }
    if (tasks[old].gs_base || tasks[next].gs_base) {   /* Windows-TEB: GS-Basis ist pro Kern-MSR, also beim Wechsel setzen */
        uint64_t b = tasks[next].gs_base;
        __asm__ volatile("wrmsr" : : "c"(0xC0000101u), "a"((uint32_t)b), "d"((uint32_t)(b >> 32)));
    }
    context_switch(&tasks[old].rsp, tasks[next].rsp);
    fpu_laden(&tasks[current_task]);
    if (tasks[current_task].win32) {   /* 32-Bit-Windows: FS-Deskriptor dieses Kerns + FS neu laden */
        extern void gdt_tls32_laden(int, const uint64_t*);
        gdt_tls32_laden(smp_eigener_kern_index(), tasks[current_task].tls32_desc);
        __asm__ volatile("mov $0x4B, %%ax\n mov %%ax, %%fs" : : : "ax");
    }
    if (tasks[current_task].ist32) {   /* 32-Bit-Linux: TLS-Deskriptoren dieses Kerns + GS neu laden */
        extern void gdt_tls32_laden(int, const uint64_t*);
        gdt_tls32_laden(smp_eigener_kern_index(), tasks[current_task].tls32_desc);
        __asm__ volatile("mov %%ax, %%gs" : : "a"(tasks[current_task].tls32_gs) );
    }

    /* Hier laeuft die Task weiter, die zurueckgewechselt wurde.
     * Sie loest die Sperre. */
    __sync_lock_release(&schedule_laeuft);
}

void task_yield(void) {
    /* Die Kernel-Sperre gehoert dem KERN, nicht der Task (smp_lock.h).
     * Wechselt dieser Kern hier zu einer anderen Task, darf er sie
     * nicht mitnehmen: die andere Task wuerde sich sonst fuer den
     * Besitzer halten, und ihr kernel_lock_ganz_freigeben() (blockierende
     * Syscalls) gaebe die Sperre der ersten mit frei -> zwei Kerne
     * gleichzeitig im Kernel. Deshalb jeder freiwillige Wechsel:
     * Sperre ganz abgeben, wechseln, danach wieder holen. */
    int tiefe = kernel_lock_ganz_freigeben();
    task_zombies_reinigen();
    task_schedule();
    kernel_lock_wieder_holen(tiefe);
}

/* Verdraengung von Benutzerprogrammen (Nov 2026). Bisher gab ein Programm in Ring 3 seinen Kern nur bei Systemaufrufen ab: eine
 * reine Rechenschleife (Go: "for { n++ }") hielt ihn fuer immer, andere Threads desselben Kerns kamen nie dran, und SuspendThread
 * wartete vergeblich. Jetzt gibt der Zeitgeber-Interrupt (BSP: IRQ 0, Zusatzkerne: lokaler Verdraengungs-Timer) einen in Ring 3
 * unterbrochenen Thread ab. Das ist derselbe Weg wie ein blockierender Systemaufruf (Windows-Stub per #UD -> w_blockieren ->
 * task_yield aus dem Unterbrechungsrahmen): der Thread haelt keine Kernel-Sperre und steht in keinem Kerncode; sein Rahmen liegt
 * oben auf dem eigenen Kernstapel. Die alten Bedenken (Kommentare in timer.c und idt.c) betrafen Wechsel MITTEN im Kerncode mit
 * gehaltener Sperre - das kommt hier nicht vor. Abschaltbar mit "preempt off" (wie bisher der Schalter). */
void task_benutzer_verdraengen(struct interrupt_frame* f) {
    if (!f || (f->cs & 3) != 3) return;
    if (!timer_get_preemption()) return;
    int id = task_current_id();
    if (id <= 0) return;
    task_yield();
}

int task_anhalten(int id, int an) {
    if (id < 0 || id >= TASK_MAX || tasks[id].state == TASK_STATE_FREE) return 0;
    tasks[id].angehalten = an;
    if (!an) {   /* weiterlaufen lassen: Zielkern wecken */
        if (tasks[id].bevorzugter_kern > 0) smp_kern_aufwecken(tasks[id].bevorzugter_kern);
        return 1;
    }
    if (id == task_current_id()) return 1;
    /* Laeuft sie im Benutzermodus auf einem anderen Kern, nimmt ihr der naechste Zeitgeber-Tick (10 ms) den Kern ab */
    uint64_t t0 = timer_get_ticks();
    while (task_laeuft_auf_kern(id)) {
        if (timer_get_ticks() - t0 > 5) return 0;
        __asm__ volatile("pause");
    }
    return 1;
}
struct interrupt_frame* task_benutzer_rahmen(int id) {
    if (id < 0 || id >= TASK_MAX || tasks[id].state == TASK_STATE_FREE || !tasks[id].kernel_stack) return 0;
    struct interrupt_frame* f = (struct interrupt_frame*)((tasks[id].kernel_stack & ~15ULL) - sizeof(struct interrupt_frame));
    if ((f->cs & 3) != 3 || (f->ss & 3) != 3) return 0;   /* kein Benutzerrahmen oben (Task nie im Benutzermodus gewesen) */
    return f;
}
struct task* task_get_by_index(int index) {
    if (index < 0 || index >= TASK_MAX) return 0;
    if (tasks[index].state == TASK_STATE_FREE) return 0;
    return &tasks[index];
}

/*
 * Notbremse — zurueck zur Hauptschleife.
 *
 * Wird vom Timer gerufen, wenn sich die Hauptschleife drei
 * Sekunden nicht gemeldet hat. Das bedeutet: Es wurde zu einer
 * Task gewechselt, die nicht zurueckgibt.
 *
 * Hier wird die Scheduler-Sperre geloest, Task 0 auf "bereit"
 * gesetzt und dorthin zurueckgeschaltet. Danach laeuft das
 * System wieder, und der Nutzer kann selbst entscheiden.
 */
void task_notbremse(void) {
    /* Nur fuer einen Kern gedacht: auf mehreren Kernen waere das bedingungslose Freigeben von schedule_laeuft und das Umschalten
     * auf Task 0 falsch (ein anderer Kern kann mitten im Wechsel sein). Der Aufrufer ist ohnehin abgeschaltet (NOTBREMSE_AKTIV 0). */
    if (smp_kern_anzahl() > 1) return;
    __sync_lock_release(&schedule_laeuft);

    if (current_task == 0) return;      /* laeuft ja schon */

    int alt = current_task;

    tasks[alt].state = TASK_STATE_READY;
    tasks[0].state   = TASK_STATE_RUNNING;
    current_task     = 0;

    if (tasks[0].cr3) {
        __asm__ volatile("mov %0, %%cr3" : : "r"(tasks[0].cr3) : "memory");
    }

    context_switch(&tasks[alt].rsp, tasks[0].rsp);
}

int task_ap_idle_erstellen(void) {
    int id = task_create_kernel("ap_idle", idle_task_entry);
    if (id >= 0) tasks[id].ist_idle = 1;
    return id;
}

void task_ap_aktuelle_setzen(int kern_index, int task_id) {
    if (kern_index < 0 || kern_index >= SMP_MAX_KERNE) return;
    if (task_id < 0 || task_id >= TASK_MAX) return;

    idle_task_von_kern[kern_index] = task_id;
    current_task_pro_kern[kern_index] = task_id;
    tasks[task_id].state = TASK_STATE_RUNNING;
    tasks[task_id].ticks_start = timer_get_ticks();
}

int task_idle_id_von_kern(int kern_index) {
    if (kern_index < 0 || kern_index >= SMP_MAX_KERNE) return -1;
    return idle_task_von_kern[kern_index];
}




/* ─── Warten auf Ereignisse (SMP-Phase 3), Beschreibung in task.h ─── */
static unsigned long long g_warten_n, g_warten_geweckt, g_warten_zeitlimit;   /* Ressourcenmonitor: Zeitlimit-Austritte ohne Weckruf zeigen verlorene oder fehlende Weckrufe */
void task_warten_zaehler(unsigned long long* schlafen, unsigned long long* geweckt, unsigned long long* zeitlimit) {
    *schlafen = g_warten_n; *geweckt = g_warten_geweckt; *zeitlimit = g_warten_zeitlimit;
}
void task_warten_anmelden(const void* kanal, uint64_t limit_ticks) {
    struct task* t = &tasks[current_task];
    t->aufgeweckt = 0;
    t->wecke_tick = limit_ticks ? timer_get_ticks() + limit_ticks : 0;
    t->wartet_auf = kanal;
    __sync_synchronize();
    t->state = TASK_STATE_BLOCKED;   /* ab jetzt waehlt der Scheduler sie nicht mehr; sie laeuft aber weiter bis zum Schlafen */
}

void task_warten_abmelden(void) {
    struct task* t = &tasks[current_task];
    t->state = TASK_STATE_RUNNING;
    __sync_synchronize();
    t->wartet_auf = 0;
    t->wecke_tick = 0;
    t->aufgeweckt = 0;
}

int task_warten_schlafen(void) {
    int ich = current_task;
    struct task* t = &tasks[ich];
    int lt = kernel_lock_ganz_freigeben();
    task_yield();
    /* task_yield() kann ohne Wechsel zurueckkehren (nichts anderes bereit, anderer Kern im Taskwechsel ...). Dann sind wir noch BLOCKED und
     * laufen weiter: warten, bis Weckruf/Zeitlimit da ist (der Scheduler setzt uns nur ueber seinen Wechsel wieder auf RUNNING). */
    while (t->state == TASK_STATE_BLOCKED) {
        if (warter_ist_bereit(ich, timer_get_ticks())) { t->state = TASK_STATE_RUNNING; break; }
        task_yield();
        __asm__ volatile("pause");
    }
    int geweckt = t->aufgeweckt;
    g_warten_n++; if (geweckt) g_warten_geweckt++; else g_warten_zeitlimit++;
    t->wartet_auf = 0;
    t->wecke_tick = 0;
    t->aufgeweckt = 0;
    kernel_lock_wieder_holen(lt);
    return geweckt ? 1 : 0;
}

void task_wecken(const void* kanal) {
    for (int i = 0; i < TASK_MAX; i++) {
        if (tasks[i].wartet_auf == kanal && tasks[i].state == TASK_STATE_BLOCKED) {
            tasks[i].aufgeweckt = 1;
            __sync_synchronize();
            if (tasks[i].bevorzugter_kern > 0) smp_kern_aufwecken(tasks[i].bevorzugter_kern);   /* schlaeft der Zielkern in hlt: sofort wecken */
        }
    }
}
