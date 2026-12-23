/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "smp.h"
#include "console.h"
#include "smp_lock.h"
#include "apic.h"
#include "gdt.h"
#include "userspace.h"
#include "idt.h"
#include "task.h"
#include "timer.h"
#include "serial.h"
#include "string.h"
#include "heap.h"
#include "io.h"
#include "s3.h"
#include "spinlock.h"
#include "haenger.h"
#include "cpuid.h"

/* Definition der in smp_lock.h deklarierten globalen Kernel-Sperre —
 * rekursiv, siehe dortige Begruendung. */
volatile unsigned char g_kernel_lock_flag = 0;
volatile unsigned int g_kernel_lock_naechste = 0;
volatile unsigned int g_kernel_lock_dran = 0;
volatile int g_kernel_lock_besitzer = -1;
volatile int g_kernel_lock_tiefe = 0;
struct smp_lock_stat g_lock_stat;
extern volatile unsigned long long g_ipi_gesendet, g_tlb_ohne_antwort;   /* Phase 2, Definition weiter unten */
volatile unsigned long long g_ap_aufwachen[SMP_MAX_KERNE];   /* hlt-Rueckkehr je Zusatzkern (Phase 0) */

/* MUSS mit AP_TRAMPOLINE_ZIEL_PHYS in ap_trampoline.asm uebereinstimmen —
 * keine automatische Pruefung, deshalb hier ausdruecklich dokumentiert. */
#define AP_TRAMPOLINE_ZIEL_PHYS 0x8000u

#define SMP_AP_STACK_GROESSE (32u * 1024u)   /* 32 KB — grosszuegig fuer Schritt A (nur ein einfacher Heartbeat-Loop) */

/* Aus ap_trampoline.asm. */
/* Aus ap_trampoline_blob.asm — siehe dort UND ap_trampoline.asm fuer
 * die Begruendung, warum das Trampolin nicht mehr direkt gelinkt wird. */
extern uint8_t ap_trampoline_start[];
extern uint8_t ap_trampoline_end[];

/* AP_PATCH_CR3_OFFSET/AP_PATCH_ENTRY_OFFSET: automatisch vom Makefile
 * per "nm" aus dem separaten Mini-Link von ap_trampoline.asm erzeugt
 * (kernel/ap_trampoline_offsets.h) — nicht von Hand pflegen, siehe
 * dort. Ersetzt die fruehere Zeiger-Subtraktion (ap_patch_cr3 -
 * ap_trampoline_start), die nicht mehr funktioniert, seit
 * ap_patch_cr3 kein direkt gelinktes Symbol im Hauptkernel mehr ist. */
#include "ap_trampoline_offsets.h"

struct smp_kern_info {
    uint8_t  apic_id;
    volatile int      lebt;
    volatile uint64_t heartbeat;
    uint64_t stack_top;

    /* Minimal-SMP, Schritt B (siehe SMP_STATUS.md): vom BSP gesetzt,
     * NACHDEM task_init() UND smp_init() beide fertig sind (der
     * Scheduler und die Kernliste muessen zuerst stehen) — signalisiert
     * diesem Kern, seine reine Heartbeat-Schleife zu verlassen und
     * echte Verdraengung mit eigenem Timer zu starten. */
    volatile int schedule_bereit;

    /* SMP-Phase 2: 1, sobald dieser Kern IDT + Local APIC eingerichtet hat und IPIs entgegennehmen kann (setzt der Kern selbst). */
    volatile int ipi_bereit;
};

static struct smp_kern_info g_kerne[SMP_MAX_KERNE];
static int g_kern_anzahl = 0;

int smp_kern_anzahl(void) {
    return g_kern_anzahl;
}

uint64_t smp_kern_heartbeat(int kern_index) {
    if (kern_index < 0 || kern_index >= g_kern_anzahl) return 0;
    return g_kerne[kern_index].heartbeat;
}

void smp_bsp_heartbeat_tick(void) {
    if (g_kern_anzahl > 0) g_kerne[0].heartbeat++;
}

/* SMP-Phase 2: Kern-Index ueber TSC_AUX (rdtscp, wenige Takte) statt ueber das LAPIC-ID-Register (uncached MMIO-Lesezugriff + lineare Suche
 * bei JEDEM kernel_lock()). TSC_AUX enthaelt Index+1; 0 = nicht gesetzt (z.B. BSP nach dem Ruhezustand) -> der alte Weg. Ohne RDTSCP-
 * Unterstuetzung der CPU bleibt es beim alten Weg. */
static int g_hat_rdtscp = 0;

static int kern_index_ueber_apic(void) {
    uint8_t meine_id = apic_eigene_id();
    for (int i = 0; i < g_kern_anzahl; i++) {
        if (g_kerne[i].apic_id == meine_id) return i;
    }
    return 0;   /* sollte nie passieren, siehe ap_long_mode_entry() fuer dieselbe Absicherung */
}

int smp_eigener_kern_index(void) {
    if (g_kern_anzahl <= 1) return 0;
    if (g_hat_rdtscp) {
        unsigned int lo, hi, aux;
        __asm__ volatile("rdtscp" : "=a"(lo), "=d"(hi), "=c"(aux));
        if (aux >= 1 && (int)aux <= g_kern_anzahl) return (int)aux - 1;
    }
    return kern_index_ueber_apic();
}

/* Haenger-Waechter: laeuft lockfrei im Leerlauf-Zweig jedes Zusatzkerns. Steht der Herzschlag der Hauptschleife (BSP) laenger als HAENGER_WARTE_S
 * Sekunden still, schreibt EIN Kern einmal einen Bericht ins Bild: wo die Hauptschleife zuletzt war, Zustand der grossen Sperre, Kern-Herzschlaege.
 * Rein beobachtend, aendert nichts am Ablauf. Nur sinnvoll mit mindestens 2 Kernen. */
#define HAENGER_WARTE_S 6
volatile unsigned long long g_sonde_rip, g_sonde_rsp, g_sonde_stapel[40]; volatile int g_sonde_gueltig, g_sonde_kern = -1, g_sonde_nmi_kern = -1;
static volatile int g_haenger_gemeldet = 0;
static volatile uint64_t g_haenger_hb_alt = ~0ull, g_haenger_hb_tsc = 0;
static void hx_an(char* z, int* p, unsigned long long v, int stellen) {
    static const char hx[] = "0123456789ABCDEF";
    for (int i = stellen - 1; i >= 0; i--) z[(*p)++] = hx[(v >> (4 * i)) & 15];
}
static void txt_an(char* z, int* p, const char* t) { while (*t && *p < 78) z[(*p)++] = *t++; }
static void dez_an(char* z, int* p, unsigned long long v) { char t[24]; int n = 0; do { t[n++] = (char)('0' + v % 10); v /= 10; } while (v && n < 22); while (n) z[(*p)++] = t[--n]; }
/* Lastbericht als roter Kasten (wie der Haenger-Bericht): Ist die Hauptschleife in mindestens 3 aufeinanderfolgenden 2-s-Fenstern zu
 * mindestens 50 % in Arbeit, zeigt ein Zusatzkern die groessten Posten direkt im Bild (die Oberflaeche selbst ist dann traege und der
 * Geraete-Manager kaum erreichbar). Danach alle 10 s neu, solange die Last anhaelt. Rein beobachtend. */
static unsigned g_last_nr = 0; static int g_last_hoch = 0; static uint64_t g_last_gezeigt = 0;
static void last_waechter(void) {
    if (g_lock_stat.tsc_pro_us == 0) return;
    unsigned nr = haenger_profil_nummer();
    unsigned alt = g_last_nr;
    if (nr == alt || !__sync_bool_compare_and_swap(&g_last_nr, alt, nr)) return;   /* nur ein Kern pro Schnappschuss */
    unsigned dl = 0, ak = 0;
    if (!haenger_profil(&dl, &ak)) return;
    if (ak >= 50) g_last_hoch++; else { g_last_hoch = 0; return; }
    if (g_last_hoch < 3) return;
    uint64_t jetzt = smp_rdtsc();
    if (g_last_gezeigt && jetzt - g_last_gezeigt < 10ull * 1000000ull * g_lock_stat.tsc_pro_us) return;
    g_last_gezeigt = jetzt;
    static char z[9][84]; static const char* zz[9]; int n = 0, p;
    for (int i = 0; i < 9; i++) { zz[i] = z[i]; for (int j = 0; j < 84; j++) z[i][j] = 0; }
    p = 0; txt_an(z[n], &p, "LAST: Kern 0 (Hauptschleife) "); dez_an(z[n], &p, ak); txt_an(z[n], &p, " % in Arbeit, "); dez_an(z[n], &p, dl); txt_an(z[n], &p, " Durchlaeufe/s"); n++;
    p = 0; txt_an(z[n], &p, "Groesste Posten (Mikrosekunden je Sekunde):"); n++;
    { const char* nm; unsigned us;
      for (int k = 0; k < 5 && haenger_profil_top(k, &nm, &us); k++) { p = 0; txt_an(z[n], &p, "  "); dez_an(z[n], &p, us); txt_an(z[n], &p, " us  "); txt_an(z[n], &p, nm ? nm : "?"); n++; } }
    p = 0; txt_an(z[n], &p, "Sperre Besitzer "); { int b = g_kernel_lock_besitzer; if (b < 0) txt_an(z[n], &p, "frei"); else dez_an(z[n], &p, (unsigned long long)b); }
    txt_an(z[n], &p, "  Ticks "); dez_an(z[n], &p, timer_get_ticks()); n++;
    /* Dez 2026: nicht mehr als roter Kasten im Bild - hohe Last ist kein Fehler, und ein Normalnutzer soll keinen "Testversion"-
     * Eindruck bekommen. Der Bericht geht nur noch auf die serielle Schnittstelle (wie der Haenger-Bericht von diesem Kern; die
     * Diagnose-Liste von "Details >>" hat keine Sperre und darf von hier aus nicht beschrieben werden). */
    for (int i = 0; i < n; i++) { serial_debug_print(zz[i]); serial_debug_print("\n"); }
}
extern struct spinlock g_heap_lock, g_pmm_lock;
static void haenger_waechter(int eigener_kern) {
    if (g_haenger_gemeldet || g_lock_stat.tsc_pro_us == 0) return;
    uint64_t jetzt = smp_rdtsc(), hb = g_kerne[0].heartbeat;
    if (hb != g_haenger_hb_alt) { g_haenger_hb_alt = hb; g_haenger_hb_tsc = jetzt; return; }
    if (jetzt - g_haenger_hb_tsc < (uint64_t)HAENGER_WARTE_S * 1000000ull * g_lock_stat.tsc_pro_us) return;
    /* Kein Fehlalarm bei "nur langsam": wird die Sperre zwischendurch immer wieder abgegeben (Halter hat sie erst kurz, z.B. YouTube-Skripte
     * im Hintergrund), steckt niemand fest - die Oberflaeche ist dann nur traege. Gemeldet wird erst, wenn ein Halter die Sperre
     * seit mindestens 3 s ununterbrochen haelt (echter Haenger/Endlosschleife) oder die Hauptschleife 30 s steht. */
    {
        uint64_t stand = jetzt - g_haenger_hb_tsc, us = g_lock_stat.tsc_pro_us;
        int frei = g_kernel_lock_besitzer < 0;
        uint64_t halt = frei ? 0 : jetzt - g_lock_stat.halte_start;
        if (stand < 30ull * 1000000ull * us && halt < 3ull * 1000000ull * us) return;
    }
    if (__sync_lock_test_and_set(&g_haenger_gemeldet, 1)) return;
    static char z[16][84]; static const char* zz[16]; int n = 0, p;
    for (int i = 0; i < 16; i++) { zz[i] = z[i]; for (int j = 0; j < 84; j++) z[i][j] = 0; }
    p = 0; txt_an(z[n], &p, "HAENGER: Hauptschleife steht seit "); dez_an(z[n], &p, HAENGER_WARTE_S); txt_an(z[n], &p, " s (gemeldet von Kern "); dez_an(z[n], &p, (unsigned long long)eigener_kern); txt_an(z[n], &p, ")"); n++;
    p = 0; txt_an(z[n], &p, "Letzte fertige Marke: "); txt_an(z[n], &p, g_haenger_letzte_marke ? g_haenger_letzte_marke : "?"); n++;
    p = 0; txt_an(z[n], &p, "Sperre naechste/dran "); dez_an(z[n], &p, g_kernel_lock_naechste); txt_an(z[n], &p, "/"); dez_an(z[n], &p, g_kernel_lock_dran);
    txt_an(z[n], &p, " Besitzer "); { int b = g_kernel_lock_besitzer; if (b < 0) txt_an(z[n], &p, "frei"); else dez_an(z[n], &p, (unsigned long long)b); }
    txt_an(z[n], &p, " Tiefe "); dez_an(z[n], &p, (unsigned long long)g_kernel_lock_tiefe); n++;
    p = 0; txt_an(z[n], &p, "Halter-RIP "); hx_an(z[n], &p, g_lock_stat.halte_rip, 16); txt_an(z[n], &p, " Bezug "); hx_an(z[n], &p, (unsigned long long)(uintptr_t)smp_bsp_heartbeat_tick, 16); n++;
    p = 0; txt_an(z[n], &p, "Sperre gehalten seit ms "); dez_an(z[n], &p, (jetzt - g_lock_stat.halte_start) / (g_lock_stat.tsc_pro_us * 1000ull)); n++;
    p = 0; txt_an(z[n], &p, "Herzschlaege "); for (int k = 0; k < g_kern_anzahl && k < 8; k++) { dez_an(z[n], &p, g_kerne[k].heartbeat); txt_an(z[n], &p, " "); } n++;
    p = 0; txt_an(z[n], &p, "Timer-IRQs je Kern "); for (int k = 0; k < g_kern_anzahl && k < 8; k++) { dez_an(z[n], &p, g_lock_stat.irq0_pro_kern[k]); txt_an(z[n], &p, " "); } n++;
    p = 0; txt_an(z[n], &p, "Ticks "); dez_an(z[n], &p, timer_get_ticks()); n++;
    p = 0; txt_an(z[n], &p, "Heap-Lock Besitzer "); dez_an(z[n], &p, (unsigned long long)(long long)g_heap_lock.besitzer + 1); txt_an(z[n], &p, " (0=frei) PMM-Lock "); dez_an(z[n], &p, (unsigned long long)(long long)g_pmm_lock.besitzer + 1);
    txt_an(z[n], &p, " TLB offen "); hx_an(z[n], &p, g_tlb_ausstehend, 4); n++;
    {   /* Sonde: Halter-Kern kurz per IPI unterbrechen und sehen, wo er gerade rechnet (braucht dort Interrupts an) */
        int b = g_kernel_lock_besitzer;
        if (b >= 0 && b != eigener_kern && b < g_kern_anzahl) {
            g_sonde_gueltig = 0; g_sonde_kern = b;
            apic_ipi_senden(g_kerne[b].apic_id, IPI_VEKTOR);
            uint64_t t0 = smp_rdtsc();
            while (!g_sonde_gueltig && smp_rdtsc() - t0 < 100000ull * g_lock_stat.tsc_pro_us) __asm__ volatile("pause");
            p = 0; txt_an(z[n], &p, "Halter-Kern "); dez_an(z[n], &p, (unsigned long long)b);
            if (!g_sonde_gueltig) {   /* kein IPI-Echo: Interrupts dort aus -> per NMI nachfassen */
                g_sonde_nmi_kern = b;
                apic_nmi_ipi_senden(g_kerne[b].apic_id);
                uint64_t t1 = smp_rdtsc();
                while (!g_sonde_gueltig && smp_rdtsc() - t1 < 100000ull * g_lock_stat.tsc_pro_us) __asm__ volatile("pause");
                g_sonde_nmi_kern = -1;
                if (g_sonde_gueltig) txt_an(z[n], &p, " (Interrupts aus) per NMI");
            }
            if (!g_sonde_gueltig) { txt_an(z[n], &p, " antwortet nicht (auch nicht per NMI)"); n++; }
            else {
                txt_an(z[n], &p, " jetzt RIP "); hx_an(z[n], &p, g_sonde_rip, 16); n++;
                int k = 0; p = 0; txt_an(z[n], &p, "Stapel ");
                for (int i = 0; i < 40 && k < 12; i++) {
                    unsigned long long v = g_sonde_stapel[i];
                    if (v >= 0xFFFFFFFF80000000ull && v < 0xFFFFFFFF80600000ull) {
                        hx_an(z[n], &p, v & 0xFFFFFFFFull, 8); txt_an(z[n], &p, " "); k++;
                        if (k % 6 == 0 && k < 12) { n++; p = 0; txt_an(z[n], &p, "       "); }
                    }
                }
                n++;
            }
        }
    }
    console_bericht_zeigen(zz, n);
    serial_debug_print("[haenger] Bericht ausgegeben: "); serial_debug_print(z[1]); serial_debug_print("\n");
}

static void tsc_aux_setzen(int index) {
    if (!g_hat_rdtscp) return;
    uint32_t v = (uint32_t)index + 1;
    __asm__ volatile("wrmsr" : : "a"(v), "d"(0), "c"(0xC0000103u) : "memory");
}

/* Laeuft auf einem AP, NACHDEM Real-Mode->Long-Mode-Uebergang und
 * der Sprung aus ap_trampoline.asm passiert sind. Bestimmt die
 * eigene Identitaet (ueber die Local-APIC-ID, siehe apic.c) und
 * wechselt auf den fuer DIESEN Kern vorgesehenen, eigenen Stack —
 * ab hier duerfen keine Werte vom gemeinsamen Boot-Stack mehr
 * gebraucht werden (siehe Kommentar bei der Inline-Assembly unten). */
/* __attribute__((used)): wird nur ueber die Inline-Assembly in
 * ap_long_mode_entry() per "jmp" angesprungen — aus GCCs Sicht sieht
 * das nicht wie eine Nutzung aus (nur der Assembler-Text referenziert
 * den Namen), das Attribut verhindert, dass die Funktion als
 * "ungenutzt" wegoptimiert wird. */
static void ap_kern_hauptschleife(int kern_index) __attribute__((used));
static void ap_kern_hauptschleife(int kern_index) {
    /* EFER.NXE ist pro Kern: der BSP setzt es in userspace_init_nx(),
     * ein AP startet ohne. Ohne NXE behandelt die CPU das NX-Bit (63) in
     * den gemeinsamen Seitentabellen als "reserviert gesetzt" -> Page
     * Fault, sobald ein Benutzerprogramm auf dem AP laeuft und seinen
     * Stack (NX) beruehrt: Task "gestartet", aber nie ein Fenster. */
    userspace_init_nx();

    outb(0x3F8, 'D');   /* CHECKPOINT 'D': Stack-Wechsel aus ap_long_mode_entry() ueberstanden, dieser Kern laeuft jetzt auf seinem EIGENEN Stack */

    /* Eigene GDT/TSS DIESES Kerns laden — siehe gdt.c. Muss vor dem
     * ersten Interrupt/Syscall auf diesem Kern passieren. */
    gdt_init_fuer_kern(kern_index);

    outb(0x3F8, 'E');   /* CHECKPOINT 'E': eigene GDT/TSS geladen, direkt vor der ersten Kernel-Sperre */

    kernel_lock();
    g_kerne[kern_index].lebt = 1;
    serial_debug_print("[smp] Kern hat sich gemeldet.\n");
    kernel_unlock();

    /* Schritt A: reine Nachweis-Schleife, bis der BSP (nach
     * task_init() UND smp_init()) per smp_scheduling_aktivieren()
     * gruenes Licht gibt — siehe schedule_bereit-Kommentar oben.
     * Jeder Kern zaehlt NUR seinen eigenen Zaehler hoch (kein
     * gemeinsam beschriebener Speicherort, deshalb keine Sperre
     * noetig), der Ressourcenmonitor liest diese Werte. */
    while (!g_kerne[kern_index].schedule_bereit) {
        g_kerne[kern_index].heartbeat++;
        __asm__ volatile("pause");
    }

    /* Schritt B: eigene IDT laden (Pro-Kern-CPU-Zustand, siehe
     * idt_load_fuer_kern()-Kommentar), eigener Verdraengungs-Timer,
     * dann Interrupts an — ab hier nimmt dieser Kern echte,
     * verdraengend geplante Tasks an. */
    idt_load_fuer_kern();
    apic_lokal_aktivieren();
    apic_timer_lokal_starten(AP_PREEMPTION_VEKTOR);
    g_kerne[kern_index].ipi_bereit = 1;   /* SMP-Phase 2: IDT und Local APIC stehen, IPIs duerfen kommen */
    __asm__ volatile("sti");

    while (1) {
        g_kerne[kern_index].heartbeat++;
        __asm__ volatile("hlt");   /* auf den naechsten Verdraengungs-Timer-Interrupt warten */
        g_ap_aufwachen[kern_index]++;
        haenger_waechter(kern_index);
        last_waechter();
        { extern void cpu_leistung_kern_pruefen(void); cpu_leistung_kern_pruefen(); }   /* neue Taktstufe uebernehmen */

        /* "Mittleres SMP", Nachtrag (siehe Chat-Verlauf und
         * SMP_STATUS.md): task_yield() HIER statt eines direkten
         * task_schedule()-Aufrufs im Interrupt-Handler selbst
         * (isr81/idt.c) — genau das kooperative Muster, das der BSP
         * ueber idle_task_entry() (task.c) schon immer nutzt.
         *
         * Grund: context_switch() (context_switch.asm) ist ein
         * einfacher, NICHT interrupt-rahmen-bewusster Wechsel (push/
         * pop + ret, kein iretq). Faende ein ECHTER Wechsel DIREKT
         * im Interrupt-Handler statt, wuerde der Rest des Handlers
         * (kernel_unlock(), iretq) fuer DIESEN Aufruf nie erreicht —
         * und liefe stattdessen VERZOEGERT nochmal, sobald die
         * gewechselte Task spaeter beendet wird und der Kontext
         * hierher zurueckspringt (verzerrt die Sperren-Tiefenzaehlung
         * in smp_lock.h, siehe dortigen Kommentar). Ein kooperativer
         * Aufruf aus normalem C-Code heraus (hier, NICHT im
         * Interrupt-Handler) hat dieses Problem nicht — passiert
         * genau das gleiche wie bei jedem SYS_YIELD/idle_task_entry(). */
        task_yield();
    }
}

void ap_long_mode_entry(void) {
    /* DEBUG-CHECKPOINT 'A': erste C-Zeile ueberhaupt auf diesem Kern
     * — direktes outb() statt serial_debug_print() (noch keine
     * Kernel-Sperre gehalten, dieselbe rohe Technik wie an mehreren
     * Stellen in timer.c). Erscheinen die Checkpoints '1'-'9' aus
     * ap_trampoline.asm, aber 'A' NIE, liegt der Fehler zwischen dem
     * "jmp rax" dort und hier — z.B. eine falsche gepatchte Adresse
     * in ap_patch_entry_addr. */
    outb(0x3F8, 'A');

    { extern void fpu_kern_init(void); fpu_kern_init(); }
    { extern void cpu_leistung_kern_init(void); cpu_leistung_kern_init(); }   /* Taktstufe wie der Startkern (cpu_leistung.c) */
    { extern void fb_wc_kern_anwenden(void); fb_wc_kern_anwenden(); }   /* gleicher Framebuffer-Speichertyp wie der Startkern */
    uint8_t meine_apic_id = apic_eigene_id();
    int mein_index = -1;
    for (int i = 0; i < g_kern_anzahl; i++) {
        if (g_kerne[i].apic_id == meine_apic_id) { mein_index = i; break; }
    }

    outb(0x3F8, 'B');   /* CHECKPOINT 'B': apic_eigene_id() + Suche ueberstanden */
    if (mein_index >= 0) tsc_aux_setzen(mein_index);   /* SMP-Phase 2: ab jetzt liefert rdtscp den Kern-Index */

    if (mein_index < 0) {
        outb(0x3F8, '?');   /* CHECKPOINT '?': eigene APIC-ID nicht in der Kernliste gefunden */
        /* Sollte nie passieren — wir wecken ausschliesslich APIC-IDs,
         * die aus derselben MADT-Liste stammen, die auch g_kerne
         * befuellt hat. Sicherheitshalber anhalten statt mit
         * unbekannter Identitaet weiterzumachen. */
        for (;;) { __asm__ volatile("hlt"); }
    }

    /* Ruhezustand: dieser Kern wird nach dem Aufwachen neu gestartet und macht dort weiter,
     * wo er per NMI geparkt wurde (s3.c). */
    if (g_s3_ap_wake) s3_ap_aufwachen(mein_index);

    uint64_t neuer_rsp = g_kerne[mein_index].stack_top;

    outb(0x3F8, 'C');   /* CHECKPOINT 'C': eigener Stack-Top bekannt, direkt vor dem Stack-Wechsel */

    /* Stack-Wechsel per Hand: ab dem "mov rsp"-Befehl ist der ALTE
     * (gemeinsame) Boot-Stack aus ap_trampoline.asm nicht mehr
     * gueltig — deshalb werden beide Werte VORHER als Compiler-
     * Operanden in Register geladen (das erledigt GCC fuer diese
     * Inline-Assembly automatisch, bevor der Assembler-Text
     * ausgefuehrt wird), und direkt im Anschluss per jmp (nicht call)
     * in eine Funktion gesprungen, die nie zurueckkehrt. */
    __asm__ volatile(
        "mov %0, %%rsp\n\t"
        "mov %1, %%edi\n\t"
        "jmp ap_kern_hauptschleife\n\t"
        :
        : "r"(neuer_rsp), "r"((uint32_t)mein_index)
        : "memory"
    );
    __builtin_unreachable();
}

/* Diagnose-Hilfsfunktion (temporaer, siehe SMP_STATUS.md Nachtrag 4):
 * einen 32-Bit-Wert als 8 Hex-Ziffern ausgeben — fuer den CR3-
 * Ruecklese-Check in smp_init() unten. Bewusst kein sprintf-artiges
 * Format (das Projekt hat keins, das in diesem sehr fruehen Boot-
 * Kontext sicher nutzbar waere) — reiner Zeichen-fuer-Zeichen-Aufbau,
 * wie an mehreren anderen Stellen im Projekt (z.B. ip.c) ueblich. */
static void smp_debug_hex32(uint32_t wert) {
    static const char hex[] = "0123456789ABCDEF";
    char puffer[9];
    for (int i = 0; i < 8; i++) {
        puffer[i] = hex[(wert >> ((7 - i) * 4)) & 0xF];
    }
    puffer[8] = 0;
    serial_debug_print(puffer);
}

int smp_init(void) {
    if (!apic_aktiv()) {
        serial_debug_print("[smp] Kein APIC aktiv (siehe apic.c) - bleibe bei einem Kern.\n");
        return 0;
    }

    uint8_t apic_ids[SMP_MAX_KERNE];
    int gefundene_kerne = apic_lokale_kerne(apic_ids, SMP_MAX_KERNE);
    if (gefundene_kerne <= 1) {
        serial_debug_print("[smp] MADT meldet nur einen Kern.\n");
        return 0;
    }

    uint32_t blob_groesse = (uint32_t)(ap_trampoline_end - ap_trampoline_start);
    if (blob_groesse == 0 || blob_groesse > 0x1000) {
        serial_debug_print("[smp] AP-Trampolin unplausibel gross, SMP uebersprungen.\n");
        return 0;
    }

    uint64_t cr3;
    __asm__ volatile("mov %%cr3, %0" : "=r"(cr3));

    uint8_t eigene_id = apic_eigene_id();

    {   /* RDTSCP (CPUID 0x80000001 EDX Bit 27) fuer den schnellen Kern-Index, siehe smp_eigener_kern_index() */
        uint32_t ea, eb, ec, ed;
        __asm__ volatile("cpuid" : "=a"(ea), "=b"(eb), "=c"(ec), "=d"(ed) : "a"(0x80000001u), "c"(0));
        g_hat_rdtscp = (ed >> 27) & 1;
    }
    memset(g_kerne, 0, sizeof(g_kerne));
    g_kerne[0].apic_id = eigene_id;
    g_kerne[0].lebt = 1;   /* BSP — laeuft per Definition bereits */
    g_kern_anzahl = 1;
    tsc_aux_setzen(0);

    int gestartet = 0;
    for (int i = 0; i < gefundene_kerne && g_kern_anzahl < SMP_MAX_KERNE; i++) {
        if (apic_ids[i] == eigene_id) continue;   /* BSP, schon eingetragen */

        int index = g_kern_anzahl;
        g_kerne[index].apic_id = apic_ids[i];
        g_kerne[index].lebt = 0;
        g_kerne[index].heartbeat = 0;

        uint8_t* stack = (uint8_t*)kmalloc(SMP_AP_STACK_GROESSE);
        if (!stack) {
            serial_debug_print("[smp] Kein Speicher fuer AP-Stack, weitere Kerne uebersprungen.\n");
            break;
        }
        /* Stack waechst nach unten — Startwert ist Basis+Groesse. */
        g_kerne[index].stack_top = (uint64_t)(uintptr_t)stack + SMP_AP_STACK_GROESSE;
        g_kern_anzahl++;

        /* Trampolin-Bytes an die feste physische Adresse kopieren
         * (siehe AP_TRAMPOLINE_ZIEL_PHYS-Kommentar oben), dann CR3
         * UND die Adresse von ap_long_mode_entry hineinpatchen —
         * beides Platzhalter im Trampolin, siehe ap_trampoline.asm.
         * ap_long_mode_entry ist erst seit dem Mini-Link-Umbau ein
         * Laufzeit-Patch statt einer Linker-Referenz (siehe dort). */
        uint8_t* ziel = (uint8_t*)(uintptr_t)AP_TRAMPOLINE_ZIEL_PHYS;
        memcpy(ziel, ap_trampoline_start, blob_groesse);

        *(uint64_t*)(ziel + AP_PATCH_ENTRY_OFFSET) = (uint64_t)(uintptr_t)ap_long_mode_entry;

        *(uint32_t*)(ziel + AP_PATCH_CR3_OFFSET) = (uint32_t)(cr3 & 0xFFFFFFFFu);

        /* ─── DIAGNOSE (temporaer, siehe SMP_STATUS.md Nachtrag 4):
         * unmittelbar zuruecklesen, was gerade geschrieben wurde —
         * NOCH auf dem BSP, VOR dem Wecken des Kerns. Der bisherige
         * Test zeigte: der geweckte Kern liest an dieser Stelle 0
         * statt der echten CR3. Diese Ausgabe grenzt ein, OB das
         * Schreiben selbst schon fehlschlaegt (dann steht hier schon
         * nicht der erwartete Wert) oder ob das Schreiben auf dem BSP
         * korrekt ankommt und das Problem erst beim Lesen durch den
         * AP entsteht (dann steht hier der richtige Wert). */
        serial_debug_print("[smp] Trampolin kopiert (");
        smp_debug_hex32(blob_groesse);
        serial_debug_print(" Byte), CR3 gepatcht: geschrieben=");
        smp_debug_hex32((uint32_t)(cr3 & 0xFFFFFFFFu));
        serial_debug_print(" zurueckgelesen=");
        smp_debug_hex32(*(uint32_t*)(ziel + AP_PATCH_CR3_OFFSET));
        serial_debug_print("\n");
        /* ─── ENDE DIAGNOSE ─── */

        apic_init_ipi_senden(apic_ids[i]);
        timer_busy_delay_ms(10);   /* MUSS busy_delay sein, laeuft vor sti(), siehe timer.h */
        apic_startup_ipi_senden(apic_ids[i], (uint8_t)(AP_TRAMPOLINE_ZIEL_PHYS >> 12));
        timer_busy_delay_ms(1);
        /* Zweites SIPI — beim echten Hardware-Verhalten (nicht nur
         * Emulatoren) laut Intel-Handbuch ueblich, manche Kerne
         * reagieren erst darauf. */
        apic_startup_ipi_senden(apic_ids[i], (uint8_t)(AP_TRAMPOLINE_ZIEL_PHYS >> 12));

        /* ECHTER FEHLER (gefunden beim Laptop-Freeze-Bughunt, siehe
         * Chat-Verlauf/SMP_STATUS.md): dieser Timeout stand bisher auf
         * timer_get_ticks() (interrupt-getriebener Zaehler, siehe
         * timer.c) — der aber HIER NIE hochzaehlt, weil das globale
         * sti() erst viel spaeter in kernel.c passiert (smp_init()
         * laeuft laut Kommentar oben bewusst noch VOR sti()). Antwortet
         * ein Kern nicht (INIT-SIPI-SIPI schlaegt fehl oder braucht
         * laenger als auf echter Hardware ueblich — ein Timing, das
         * QEMUs virtuelle APs offenbar nie zeigen, deshalb nie
         * aufgefallen), spinnt diese Schleife BISHER ENDLOS statt nach
         * 1s aufzugeben — ein kompletter, unerklaerlicher Boot-Stillstand
         * ohne jede Fehlermeldung. Fix: derselbe interrupt-unabhaengige
         * PIT-Kanal-2-Busy-Wait wie oben fuer die SIPI-Verzoegerungen
         * (timer_busy_delay_ms(), siehe timer.c) — in kleinen 1ms-
         * Haeppchen, damit "lebt" zwischendurch immer wieder geprueft
         * wird, statt eine volle Sekunde blind zu warten. */
        for (int wartezyklus = 0; wartezyklus < 1000 && !g_kerne[index].lebt; wartezyklus++) {   /* 1000 x 1ms = 1s */
            timer_busy_delay_ms(1);
        }

        if (g_kerne[index].lebt) {
            gestartet++;
        } else {
            serial_debug_print("[smp] Kern antwortet nicht (Timeout) - siehe SMP_STATUS.md.\n");
            g_kern_anzahl--;   /* Slot wieder freigeben, nicht als lebender Kern zaehlen */
        }
    }

    return gestartet;
}

/* TSC-Zyklen je Mikrosekunde fuer die Sperren-Statistik (PIT-Kanal 2, 10 ms, unabhaengig von Interrupts). Einmalig. */
static void smp_tsc_kalibrieren(void) {
    if (g_lock_stat.tsc_pro_us) return;
    unsigned long long t0 = smp_rdtsc();
    timer_busy_delay_ms(10);
    g_lock_stat.tsc_pro_us = (smp_rdtsc() - t0) / 10000ull;
}

void smp_scheduling_aktivieren(void) {
    smp_tsc_kalibrieren();
    uint32_t takt = apic_timer_kalibrieren();
    serial_debug_print(takt ? "[smp] AP-Timer kalibriert (2-ms-Takt).\n"
                            : "[smp] AP-Timer-Kalibrierung unbrauchbar, alter Festwert.\n");
    for (int i = 1; i < g_kern_anzahl; i++) {   /* Index 0 = BSP, hat schon eine Task (kernel_main) */
        int tid = task_ap_idle_erstellen();
        if (tid < 0) {
            serial_debug_print("[smp] Konnte Idle-Task fuer Kern nicht anlegen - bleibt bei Schritt A.\n");
            continue;
        }
        task_ap_aktuelle_setzen(i, tid);

        /* ERST jetzt darf der Kern seine Heartbeat-Schleife
         * verlassen — seine Idle-Task existiert und ist eingetragen. */
        g_kerne[i].schedule_bereit = 1;
    }
}

/* ─── Ruhezustand (S3, siehe s3.c) ───────────────────────────────────── */

/* 1, wenn Kern i ein laufender Zusatzkern mit geladener IDT ist (also per NMI parkbar). */
int smp_kern_parkbar(int i) {
    if (i <= 0 || i >= g_kern_anzahl) return 0;
    return g_kerne[i].lebt && g_kerne[i].schedule_bereit;
}

uint8_t smp_kern_apic_id(int i) {
    if (i < 0 || i >= g_kern_anzahl) return 0;
    return g_kerne[i].apic_id;
}

/* Einen geparkten Zusatzkern per INIT/SIPI neu starten (nach S3 ist sein Zustand weg). */
void smp_kern_neu_starten(int i) {
    if (i <= 0 || i >= g_kern_anzahl) return;
    uint32_t blob_groesse = (uint32_t)(ap_trampoline_end - ap_trampoline_start);
    if (blob_groesse == 0 || blob_groesse > 0x1000) return;
    uint64_t cr3;
    __asm__ volatile("mov %%cr3, %0" : "=r"(cr3));
    uint8_t* ziel = (uint8_t*)(uintptr_t)AP_TRAMPOLINE_ZIEL_PHYS;
    memcpy(ziel, ap_trampoline_start, blob_groesse);
    *(uint64_t*)(ziel + AP_PATCH_ENTRY_OFFSET) = (uint64_t)(uintptr_t)ap_long_mode_entry;
    *(uint32_t*)(ziel + AP_PATCH_CR3_OFFSET) = (uint32_t)(cr3 & 0xFFFFFFFFu);
    apic_init_ipi_senden(g_kerne[i].apic_id);
    timer_busy_delay_ms(10);
    apic_startup_ipi_senden(g_kerne[i].apic_id, (uint8_t)(AP_TRAMPOLINE_ZIEL_PHYS >> 12));
    timer_busy_delay_ms(1);
    apic_startup_ipi_senden(g_kerne[i].apic_id, (uint8_t)(AP_TRAMPOLINE_ZIEL_PHYS >> 12));
}

/* ─── Phase 0 (SMP_PLAN.md): Messwerte fuer den Ressourcenmonitor ─── */

/* Einmal pro Sekunde (Ressourcenmonitor-Abtastung): das laufende Fenster abschliessen und neu beginnen. */
void smp_lock_stat_fenster_rollen(void) {
    g_lock_stat.warte_max_letzt = g_lock_stat.warte_max_f;       g_lock_stat.warte_max_f = 0;
    g_lock_stat.halte_max_letzt = g_lock_stat.halte_max_f;       g_lock_stat.halte_max_f = 0;
    g_lock_stat.halte_max_rip_letzt = g_lock_stat.halte_max_rip_f;
    g_lock_stat.irq_warte_max_letzt = g_lock_stat.irq_warte_max_f;   g_lock_stat.irq_warte_max_f = 0;
    g_lock_stat.irq0_abstand_max_letzt = g_lock_stat.irq0_abstand_max_f; g_lock_stat.irq0_abstand_max_f = 0;
}

static int d_text(char* b, int p, int max, const char* t) { while (*t && p < max - 1) b[p++] = *t++; b[p] = 0; return p; }
static int d_zahl(char* b, int p, int max, unsigned long long v) {
    char r[24]; int n = 0; if (!v) r[n++] = '0';
    while (v) { r[n++] = (char)('0' + v % 10); v /= 10; }
    while (n && p < max - 1) b[p++] = r[--n];
    b[p] = 0; return p;
}
static int d_hex(char* b, int p, int max, unsigned long long v) {
    static const char hx[] = "0123456789ABCDEF";
    p = d_text(b, p, max, "0x");
    int begonnen = 0;
    for (int sh = 60; sh >= 0 && p < max - 1; sh -= 4) { int n = (int)((v >> sh) & 15); if (n || begonnen || sh == 0) { b[p++] = hx[n]; begonnen = 1; } }
    b[p] = 0; return p;
}
/* Zyklen -> Mikrosekunden ("?" solange nicht kalibriert) */
static int d_us(char* b, int p, int max, unsigned long long zyklen) {
    if (!g_lock_stat.tsc_pro_us) return d_text(b, p, max, "?");
    p = d_zahl(b, p, max, zyklen / g_lock_stat.tsc_pro_us);
    return d_text(b, p, max, " us");
}

/* Zeile n (0..8) der Kern-/Sperrenmessung; 0 = keine weitere Zeile. Nur messen und melden, keine Deutung.
 * Zeilen bewusst kurz (Ressourcenmonitor-Fenster: ca. 55 Zeichen). Zeile 10 nur, wenn Kerne nicht genutzt werden. */
int smp_diag_zeile(int n, char* buf, int max) {
    smp_tsc_kalibrieren();   /* bei nur einem Kern ruft niemand smp_scheduling_aktivieren() */
    const struct smp_lock_stat* st = &g_lock_stat;
    int kerne_n = g_kern_anzahl < 1 ? 1 : g_kern_anzahl;
    extern unsigned long long task_wechsel_zaehler(int kern);
    int p = 0; buf[0] = 0;
    switch (n) {
    case 0:
        p = d_text(buf, p, max, "Sperre: Erwerbungen "); p = d_zahl(buf, p, max, st->erwerbungen);
        return 1;
    case 1:
        p = d_text(buf, p, max, "  Warten max "); p = d_us(buf, p, max, st->warte_max);
        p = d_text(buf, p, max, " (letzte s "); p = d_us(buf, p, max, st->warte_max_letzt); p = d_text(buf, p, max, ")");
        return 1;
    case 2:
        p = d_text(buf, p, max, "  Halten max "); p = d_us(buf, p, max, st->halte_max);
        p = d_text(buf, p, max, " bei "); p = d_hex(buf, p, max, st->halte_max_rip);
        return 1;
    case 3:
        p = d_text(buf, p, max, "  Halten letzte s "); p = d_us(buf, p, max, st->halte_max_letzt);
        p = d_text(buf, p, max, " bei "); p = d_hex(buf, p, max, st->halte_max_rip_letzt);
        return 1;
    case 4:
        p = d_text(buf, p, max, "IRQ wartet auf Sperre max "); p = d_us(buf, p, max, st->irq_warte_max);
        p = d_text(buf, p, max, " (s: "); p = d_us(buf, p, max, st->irq_warte_max_letzt); p = d_text(buf, p, max, ")");
        return 1;
    case 5:
        p = d_text(buf, p, max, "Timer-Abstand max "); p = d_us(buf, p, max, st->irq0_abstand_max);
        p = d_text(buf, p, max, " (s: "); p = d_us(buf, p, max, st->irq0_abstand_max_letzt); p = d_text(buf, p, max, ")");
        return 1;
    case 6:
        p = d_text(buf, p, max, "Timer-IRQ je Kern:");
        for (int i = 0; i < kerne_n && i < 8; i++) { p = d_text(buf, p, max, " "); p = d_zahl(buf, p, max, st->irq0_pro_kern[i]); }
        return 1;
    case 7:
        p = d_text(buf, p, max, "  Systemticks: "); p = d_zahl(buf, p, max, timer_get_ticks());
        return 1;
    case 15: {
        const char* nm = haenger_max_name();
        p = d_text(buf, p, max, "Schleife laengster Abschnitt: ");
        p = d_text(buf, p, max, nm ? nm : "-"); p = d_text(buf, p, max, " "); p = d_zahl(buf, p, max, haenger_max_ms()); p = d_text(buf, p, max, " ms");
        return 1;
    }
    case 14: {
        extern void task_warten_zaehler(unsigned long long*, unsigned long long*, unsigned long long*);
        unsigned long long a, b, c; task_warten_zaehler(&a, &b, &c);
        p = d_text(buf, p, max, "Schlafen: "); p = d_zahl(buf, p, max, a);
        p = d_text(buf, p, max, ", geweckt "); p = d_zahl(buf, p, max, b);
        p = d_text(buf, p, max, ", Zeitlimit "); p = d_zahl(buf, p, max, c);
        return 1;
    }
    case 11:
        p = d_text(buf, p, max, "IPI gesendet "); p = d_zahl(buf, p, max, g_ipi_gesendet);
        p = d_text(buf, p, max, ", empfangen "); p = d_zahl(buf, p, max, g_ipi_empfangen);
        p = d_text(buf, p, max, ", ohne Antwort "); p = d_zahl(buf, p, max, g_tlb_ohne_antwort);
        return 1;
    case 12: case 13: {
        extern struct spinlock g_heap_lock, g_pmm_lock;
        const struct spinlock* sl = (n == 12) ? &g_heap_lock : &g_pmm_lock;
        p = d_text(buf, p, max, n == 12 ? "Heap-Lock: " : "PMM-Lock: "); p = d_zahl(buf, p, max, sl->erwerbungen);
        p = d_text(buf, p, max, " Erw., Halten max "); p = d_us(buf, p, max, sl->halte_max);
        p = d_text(buf, p, max, " bei "); p = d_hex(buf, p, max, sl->halte_max_rip);
        return 1;
    }
    case 10: {
        int zv = 0, gr = 0; apic_kerne_nicht_genutzt(&zv, &gr);
        if (!zv && !gr) return 0;
        p = d_text(buf, p, max, "Nicht genutzt (MADT): ");
        p = d_zahl(buf, p, max, (unsigned long long)(zv + gr)); p = d_text(buf, p, max, " Kern(e); ");
        if (zv) { p = d_zahl(buf, p, max, zv); p = d_text(buf, p, max, " wegen Grenze 16 "); }
        if (gr) { p = d_zahl(buf, p, max, gr); p = d_text(buf, p, max, " wegen APIC-ID ab 255"); }
        return 1;
    }
    case 8: case 9: {
        int von = (n - 8) * 4;
        if (von >= kerne_n) return 0;
        p = d_text(buf, p, max, n == 8 ? "Aufwachen/Wechsel Kern 0-3:" : "Aufwachen/Wechsel Kern 4-7:");
        for (int i = von; i < kerne_n && i < von + 4; i++) {
            p = d_text(buf, p, max, " "); p = d_zahl(buf, p, max, i ? g_ap_aufwachen[i] : 0);
            p = d_text(buf, p, max, "/"); p = d_zahl(buf, p, max, task_wechsel_zaehler(i));
        }
        return 1;
    }
    }
    return 0;
}

/* ─── Phase 1 (SMP_PLAN.md): Ring-0-Ausnahme haelt ALLE Kerne an ─── */
volatile int g_smp_halt_alle = 0;

/* Aus dem Exception-Handler: die anderen Kerne per NMI anhalten, damit nicht ein Kern still stirbt und die anderen halbtot weiterlaufen. */
void smp_andere_kerne_anhalten(void) {
    g_smp_halt_alle = 1;
    if (g_kern_anzahl <= 1 || !apic_aktiv()) return;
    int ich = smp_eigener_kern_index();
    for (int i = 0; i < g_kern_anzahl; i++) {
        if (i == ich || !g_kerne[i].lebt) continue;
        apic_nmi_ipi_senden(g_kerne[i].apic_id);
    }
}

/* Aus dem NMI-Pfad (idt.c): 1 nie zurueckkehrend, wenn ein anderer Kern gerade angehalten werden soll; sonst 0. */
int smp_halt_nmi_behandeln(void) {
    if (!g_smp_halt_alle) return 0;
    for (;;) __asm__ volatile("cli; hlt");
}

/* ─── Phase 2 (SMP_PLAN.md): IPIs ─── */
volatile unsigned long long g_ipi_gesendet, g_ipi_empfangen, g_tlb_ohne_antwort;
volatile unsigned int g_tlb_ausstehend = 0;       /* Bitmaske der Kerne, die den laufenden Shootdown noch beantworten muessen */
static volatile unsigned long long g_tlb_addr;     /* ~0 = alles */
static volatile int g_tlb_sperre = 0;

static inline void tlb_lokal(unsigned long long addr) {
    if (addr == ~0ull) {
        unsigned long long cr3;
        __asm__ volatile("mov %%cr3, %0" : "=r"(cr3));
        __asm__ volatile("mov %0, %%cr3" : : "r"(cr3) : "memory");
    } else {
        __asm__ volatile("invlpg (%0)" : : "r"(addr) : "memory");
    }
}

/* Beantwortet einen offenen Shootdown fuer DIESEN Kern. Sperrenfrei und unabhaengig vom Interrupt-Flag: laeuft im IPI-Handler UND in den
 * Warteschleifen von kernel_lock()/Spinlocks (dort sind Interrupts aus; ohne das wuerde ein Sender, der die grosse Sperre haelt, ewig auf
 * einen Kern warten, der selbst in kernel_lock() wartet -- klassischer IPI-Deadlock). */
void smp_ipi_poll(void) {
    unsigned int m = g_tlb_ausstehend;
    if (!m) return;
    int ich = smp_eigener_kern_index();
    if (!(m & (1u << ich))) return;
    tlb_lokal(g_tlb_addr);
    __sync_fetch_and_and(&g_tlb_ausstehend, ~(1u << ich));
}

/* Kern k aus hlt wecken (neue Task fuer ihn). Zielkern ohne eingerichtete IDT wird uebersprungen. */
void smp_kern_aufwecken(int k) {
    if (k <= 0 || k >= g_kern_anzahl || !g_kerne[k].ipi_bereit) return;
    if (k == smp_eigener_kern_index()) return;
    apic_ipi_senden(g_kerne[k].apic_id, IPI_VEKTOR);
    g_ipi_gesendet++;
}

void smp_kern_ipi_bereit_setzen(int k, int bereit) {
    if (k > 0 && k < g_kern_anzahl) g_kerne[k].ipi_bereit = bereit;
}

/* Seitentabellen-Aenderung (addr, oder ~0 = alles) auf ALLEN Kernen wirksam machen. Wartet auf die Quittung jedes erreichbaren Kerns, aber
 * hoechstens ca. 200 ms: ein Kern, der nicht antwortet (z.B. geparkt), wird als nicht erreichbar markiert und gezaehlt -- der Aufrufer haengt
 * nie. */
void smp_tlb_shootdown(unsigned long long addr) {
    tlb_lokal(addr);
    if (g_kern_anzahl <= 1) return;
    unsigned long f;
    __asm__ volatile("pushfq; pop %0; cli" : "=r"(f) : : "memory");
    while (__sync_lock_test_and_set(&g_tlb_sperre, 1)) { smp_ipi_poll(); __asm__ volatile("pause"); }

    int ich = smp_eigener_kern_index();
    unsigned int maske = 0;
    for (int i = 0; i < g_kern_anzahl; i++) if (i != ich && g_kerne[i].ipi_bereit) maske |= 1u << i;
    if (maske) {
        g_tlb_addr = addr;
        __sync_synchronize();
        g_tlb_ausstehend = maske;
        for (int i = 0; i < g_kern_anzahl; i++) if (maske & (1u << i)) { apic_ipi_senden(g_kerne[i].apic_id, IPI_VEKTOR); g_ipi_gesendet++; }
        unsigned long long t0 = smp_rdtsc();
        unsigned long long limit = g_lock_stat.tsc_pro_us ? g_lock_stat.tsc_pro_us * 200000ull : 2000000000ull;
        while (g_tlb_ausstehend) {
            smp_ipi_poll();
            __asm__ volatile("pause");
            if (smp_rdtsc() - t0 > limit) {
                unsigned int offen = g_tlb_ausstehend;
                for (int i = 0; i < g_kern_anzahl; i++) if (offen & (1u << i)) { g_kerne[i].ipi_bereit = 0; g_tlb_ohne_antwort++; }
                g_tlb_ausstehend = 0;
                break;
            }
        }
    }
    __sync_lock_release(&g_tlb_sperre);
    __asm__ volatile("push %0; popfq" : : "r"(f) : "memory", "cc");
}

/* Ressourcenmonitor "Messwerte zuruecksetzen": nur die Hoechstwerte (und ihre Aufrufstellen) auf 0, damit man die Wirkung EINER Aktion
 * (ScanDisk, Seite laden ...) ablesen kann. Erwerbungen, Summen, TSC-Eichung, IPI- und Timer-Zaehler bleiben. */
void smp_lock_stat_zuruecksetzen(void) {
    extern struct spinlock g_heap_lock, g_pmm_lock;
    g_lock_stat.warte_max = g_lock_stat.halte_max = 0;
    g_lock_stat.warte_max_f = g_lock_stat.halte_max_f = g_lock_stat.warte_max_letzt = g_lock_stat.halte_max_letzt = 0;
    g_lock_stat.halte_max_rip = g_lock_stat.halte_max_rip_f = g_lock_stat.halte_max_rip_letzt = g_lock_stat.warte_max_rip = 0;
    g_lock_stat.irq_warte_max = g_lock_stat.irq_warte_max_f = g_lock_stat.irq_warte_max_letzt = 0;
    g_lock_stat.irq0_abstand_max = g_lock_stat.irq0_abstand_max_f = g_lock_stat.irq0_abstand_max_letzt = 0;
    haenger_max_zuruecksetzen();
    g_heap_lock.halte_max = g_pmm_lock.halte_max = 0; g_heap_lock.halte_max_rip = g_pmm_lock.halte_max_rip = 0;
}

/* Der BSP schlaeft am Ende jedes Hauptschleifen-Durchlaufs selbst per hlt (zusaetzlich zum hlt seiner Idle-Task). Dieser Schlaf laeuft im Task
 * der Hauptschleife und wurde deshalb als "ausgelastet" gezaehlt: der Ressourcenmonitor zeigte im Leerlauf dauerhaft ca. 50 %. Hier wird die
 * Schlafzeit gemessen und dem Leerlauf des Kerns gutgeschrieben. Einheit Mikrosekunden (TSC / tsc_pro_us). */
static volatile unsigned long long g_hlt_us[SMP_MAX_KERNE];
void smp_hlt_als_leerlauf(void) {
    unsigned long long z0 = smp_rdtsc();
    __asm__ volatile("hlt");
    if (g_lock_stat.tsc_pro_us) {
        int k = smp_eigener_kern_index();
        if (k >= 0 && k < SMP_MAX_KERNE) g_hlt_us[k] += (smp_rdtsc() - z0) / g_lock_stat.tsc_pro_us;
    }
}
unsigned long long smp_hlt_leerlauf_us(int k) { return (k >= 0 && k < SMP_MAX_KERNE) ? g_hlt_us[k] : 0; }
