/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "idt.h"
#include "smp.h"
#include "serial.h"
#include "pic.h"
#include "apic.h"
#include "keyboard.h"
#include "mouse.h"
#include "sermouse.h"
#include "timer.h"
#include "console.h"
#include "framebuffer.h"
#include "string.h"
#include "smp_lock.h"
#include "task.h"

#define IDT_ENTRIES 256

static struct idt_entry idt[IDT_ENTRIES] __attribute__((aligned(16)));
static struct idt_ptr   idtr;

/* ISR-Stubs aus isr_stubs.asm */
extern void isr0(void);   extern void isr1(void);
extern void isr2(void);   extern void isr3(void);
extern void isr4(void);   extern void isr5(void);
extern void isr6(void);   extern void isr7(void);
extern void isr8(void);   extern void isr9(void);
extern void isr10(void);  extern void isr11(void);
extern void isr12(void);  extern void isr13(void);
extern void isr14(void);  extern void isr15(void);
extern void isr16(void);  extern void isr17(void);
extern void isr18(void);  extern void isr19(void);
extern void isr20(void);  extern void isr21(void);
extern void isr22(void);  extern void isr23(void);
extern void isr24(void);  extern void isr25(void);
extern void isr26(void);  extern void isr27(void);
extern void isr28(void);  extern void isr29(void);
extern void isr30(void);  extern void isr31(void);

/* IRQ-Stubs (ISR 32-47) */
extern void isr32(void);  extern void isr33(void);
extern void isr34(void);  extern void isr35(void);
extern void isr36(void);  extern void isr37(void);
extern void isr38(void);  extern void isr39(void);
extern void isr40(void);  extern void isr41(void);
extern void isr42(void);  extern void isr43(void);
extern void isr44(void);  extern void isr45(void);
extern void isr46(void);  extern void isr47(void);

/* Minimal-SMP, Schritt B: eigener Vektor NUR fuer den lokalen
 * Verdraengungs-Timer zusaetzlicher Kerne (siehe apic.h) — bewusst
 * ausserhalb 32-47 (ISA-IRQs) und nicht 0x80 (Syscall). */
extern void isr81(void);
extern void isr82(void);

/* Exception-Namen für Debug-Ausgabe */
static const char* exception_names[] = {
    "Division by Zero",           /* 0 */
    "Debug",                      /* 1 */
    "NMI",                        /* 2 */
    "Breakpoint",                 /* 3 */
    "Overflow",                   /* 4 */
    "Bound Range Exceeded",       /* 5 */
    "Invalid Opcode",             /* 6 */
    "Device Not Available",       /* 7 */
    "Double Fault",               /* 8 */
    "Coprocessor Segment",        /* 9 */
    "Invalid TSS",                /* 10 */
    "Segment Not Present",        /* 11 */
    "Stack-Segment Fault",        /* 12 */
    "General Protection Fault",   /* 13 */
    "Page Fault",                 /* 14 */
    "Reserved",                   /* 15 */
    "x87 Floating Point",        /* 16 */
    "Alignment Check",            /* 17 */
    "Machine Check",              /* 18 */
    "SIMD Floating Point",       /* 19 */
    "Virtualization",             /* 20 */
    "Control Protection",         /* 21 */
};

void idt_set_entry(uint8_t num, uint64_t handler, uint16_t selector, uint8_t flags) {
    idt[num].base_low  = handler & 0xFFFF;
    idt[num].base_mid  = (handler >> 16) & 0xFFFF;
    idt[num].base_high = (handler >> 32) & 0xFFFFFFFF;
    idt[num].selector  = selector;
    idt[num].ist       = 0;
    idt[num].flags     = flags;
    idt[num].reserved  = 0;
}

void idt_init(void) {
    memset(&idt, 0, sizeof(idt));

    /* CPU Exceptions (0-31) */
    /* Flags: 0x8E = Present | DPL=0 | 64-Bit Interrupt Gate */
    idt_set_entry(0,  (uint64_t)isr0,  0x08, 0x8E);
    idt_set_entry(1,  (uint64_t)isr1,  0x08, 0x8E);
    idt_set_entry(2,  (uint64_t)isr2,  0x08, 0x8E);
    idt_set_entry(3,  (uint64_t)isr3,  0x08, 0x8E);
    idt_set_entry(4,  (uint64_t)isr4,  0x08, 0x8E);
    idt_set_entry(5,  (uint64_t)isr5,  0x08, 0x8E);
    idt_set_entry(6,  (uint64_t)isr6,  0x08, 0x8E);
    idt_set_entry(7,  (uint64_t)isr7,  0x08, 0x8E);
    idt_set_entry(8,  (uint64_t)isr8,  0x08, 0x8E);
    idt_set_entry(9,  (uint64_t)isr9,  0x08, 0x8E);
    idt_set_entry(10, (uint64_t)isr10, 0x08, 0x8E);
    idt_set_entry(11, (uint64_t)isr11, 0x08, 0x8E);
    idt_set_entry(12, (uint64_t)isr12, 0x08, 0x8E);
    idt_set_entry(13, (uint64_t)isr13, 0x08, 0x8E);
    idt_set_entry(14, (uint64_t)isr14, 0x08, 0x8E);
    idt_set_entry(15, (uint64_t)isr15, 0x08, 0x8E);
    idt_set_entry(16, (uint64_t)isr16, 0x08, 0x8E);
    idt_set_entry(17, (uint64_t)isr17, 0x08, 0x8E);
    idt_set_entry(18, (uint64_t)isr18, 0x08, 0x8E);
    idt_set_entry(19, (uint64_t)isr19, 0x08, 0x8E);
    idt_set_entry(20, (uint64_t)isr20, 0x08, 0x8E);
    idt_set_entry(21, (uint64_t)isr21, 0x08, 0x8E);
    idt_set_entry(22, (uint64_t)isr22, 0x08, 0x8E);
    idt_set_entry(23, (uint64_t)isr23, 0x08, 0x8E);
    idt_set_entry(24, (uint64_t)isr24, 0x08, 0x8E);
    idt_set_entry(25, (uint64_t)isr25, 0x08, 0x8E);
    idt_set_entry(26, (uint64_t)isr26, 0x08, 0x8E);
    idt_set_entry(27, (uint64_t)isr27, 0x08, 0x8E);
    idt_set_entry(28, (uint64_t)isr28, 0x08, 0x8E);
    idt_set_entry(29, (uint64_t)isr29, 0x08, 0x8E);
    idt_set_entry(30, (uint64_t)isr30, 0x08, 0x8E);
    idt_set_entry(31, (uint64_t)isr31, 0x08, 0x8E);
    idt[8].ist = 1;   /* Double Fault auf eigenem Notfall-Stack (gdt.c, IST1) */

    /* Hardware IRQs (32-47) */
    idt_set_entry(32, (uint64_t)isr32, 0x08, 0x8E);
    idt_set_entry(33, (uint64_t)isr33, 0x08, 0x8E);
    idt_set_entry(34, (uint64_t)isr34, 0x08, 0x8E);
    idt_set_entry(35, (uint64_t)isr35, 0x08, 0x8E);
    idt_set_entry(36, (uint64_t)isr36, 0x08, 0x8E);
    idt_set_entry(37, (uint64_t)isr37, 0x08, 0x8E);
    idt_set_entry(38, (uint64_t)isr38, 0x08, 0x8E);
    idt_set_entry(39, (uint64_t)isr39, 0x08, 0x8E);
    idt_set_entry(40, (uint64_t)isr40, 0x08, 0x8E);
    idt_set_entry(41, (uint64_t)isr41, 0x08, 0x8E);
    idt_set_entry(42, (uint64_t)isr42, 0x08, 0x8E);
    idt_set_entry(43, (uint64_t)isr43, 0x08, 0x8E);
    idt_set_entry(44, (uint64_t)isr44, 0x08, 0x8E);
    idt_set_entry(45, (uint64_t)isr45, 0x08, 0x8E);
    idt_set_entry(46, (uint64_t)isr46, 0x08, 0x8E);
    idt_set_entry(47, (uint64_t)isr47, 0x08, 0x8E);

    /* Syscall: INT 0x80
     * Flags 0xEE = Present | DPL=3 | 64-Bit Interrupt Gate
     * DPL=3 damit User-Mode-Programme INT 0x80 ausführen können */
    extern void syscall_entry(void);
    idt_set_entry(0x80, (uint64_t)syscall_entry, 0x08, 0xEE);

    /* Minimal-SMP, Schritt B: lokaler Verdraengungs-Timer (siehe
     * apic_timer_lokal_starten()) — DPL=0, nie aus Ring 3 ausloesbar. */
    idt_set_entry(AP_PREEMPTION_VEKTOR, (uint64_t)isr81, 0x08, 0x8E);
    idt_set_entry(IPI_VEKTOR, (uint64_t)isr82, 0x08, 0x8E);   /* SMP-Phase 2: IPI */

    /* IDT laden */
    idtr.limit = sizeof(idt) - 1;
    idtr.base  = (uint64_t)&idt;

    __asm__ volatile("lidt %0" : : "m"(idtr));
}

void idt_load_fuer_kern(void) {
    __asm__ volatile("lidt %0" : : "m"(idtr));
}

/* Zentraler Interrupt-Handler — wird aus isr_common aufgerufen */
void isr_handler(struct interrupt_frame* frame) {
    uint64_t int_no = frame->int_no;

    /* Ruhezustand: Zusatzkerne werden per NMI geparkt (s3.c) */
    if (int_no == 2) {
        /* Haenger-Sonde per NMI (smp.c, haenger_waechter): erreicht auch einen Kern, der mit gesperrten Interrupts haengt (ein IPI kommt dort nie an).
         * Nur lesen, sperrenfrei; danach normal zurueck. */
        {
            extern volatile unsigned long long g_sonde_rip, g_sonde_rsp, g_sonde_stapel[40]; extern volatile int g_sonde_gueltig, g_sonde_nmi_kern;
            if (g_sonde_nmi_kern == smp_eigener_kern_index() && !g_sonde_gueltig) {
                unsigned long long rsp = frame->rsp;
                g_sonde_rip = frame->rip; g_sonde_rsp = rsp;
                int n = 0;
                if (rsp >= 0xFFFF800000000000ull && (rsp & 7) == 0) {
                    unsigned long long rest = 4096 - (rsp & 4095);
                    for (; n < 40 && (unsigned long long)(n + 1) * 8 <= rest; n++) g_sonde_stapel[n] = ((volatile unsigned long long*)rsp)[n];
                }
                for (; n < 40; n++) g_sonde_stapel[n] = 0;
                g_sonde_nmi_kern = -1;
                g_sonde_gueltig = 1;
                return;
            }
        }
        smp_halt_nmi_behandeln();   /* ein anderer Kern hatte eine Ring-0-Ausnahme: hier anhalten (kehrt nie zurueck) */
        extern int s3_nmi_behandeln(void);
        if (s3_nmi_behandeln()) return;
    }

    if (int_no == 14) {
        /* Windows-Laufzeit: Stapel und Arena beim ersten Zugriff anlegen (auch bei Zugriffen des Kerns auf Programmspeicher) */
        extern int windows_seitenfehler(struct interrupt_frame* f, uint64_t cr2);
        uint64_t cw; __asm__ volatile("mov %%cr2, %0" : "=r"(cw));
        if (windows_seitenfehler(frame, cw)) return;
    }

    if (int_no == 14 && frame->cs == 0x08) {
        /* Kernel greift (aus einem Programmprozess heraus) auf nachtraeglich abgebildeten Hochspeicher zu: nachziehen */
        extern int vmm_kernel_abbildung_nachziehen(uint64_t addr);
        uint64_t c2; __asm__ volatile("mov %%cr2, %0" : "=r"(c2));
        if (vmm_kernel_abbildung_nachziehen(c2)) return;
    }

    if (int_no == 0x80 && frame->cs == 0x3B) {
        extern int windows32_syscall(struct interrupt_frame* f);
        if (windows32_syscall(frame)) return;   /* 32-Bit-Windows-Programm (PE32) */
        /* 32-Bit-Linux-Programm: int 0x80 */
        extern void linux_syscall32(struct interrupt_frame* f);
        linux_syscall32(frame);
        return;
    }

    if (int_no == 6 && (frame->cs & 3) == 3) {
        /* Windows-Laufzeit: Stub-Aufruf (syscall in den Einsprungseiten des Programms) */
        extern int windows_syscall_emulieren(struct interrupt_frame* f);
        if (windows_syscall_emulieren(frame)) return;
    }

    if (int_no == 6 && (frame->cs & 3) == 3) {
        /* Linux-Laufzeit: "syscall" ist nicht freigeschaltet -> #UD; hier uebersetzen */
        extern int linux_syscall_emulieren(struct interrupt_frame* f);
        if (linux_syscall_emulieren(frame)) return;
    }

    if (int_no < 32 && int_no != 2 && (frame->cs & 3) == 3) {
        /* Windows-Laufzeit: Hardware-Fehler als Ausnahme an den Programm-Dispatcher (SEH) */
        extern int windows_ausnahme(struct interrupt_frame* f, int vec, uint64_t cr2);
        uint64_t cw2 = 0; if (int_no == 14) __asm__ volatile("mov %%cr2, %0" : "=r"(cw2));
        kernel_lock();
        int wa = windows_ausnahme(frame, (int)int_no, cw2);
        kernel_unlock();
        if (wa) return;
    }
    if (int_no == 14 && (frame->cs & 3) == 3) {
        /* Linux-Laufzeit: Seiten erst beim ersten Zugriff anlegen */
        extern int linux_seitenfehler(struct interrupt_frame* f, uint64_t cr2);
        uint64_t c2; __asm__ volatile("mov %%cr2, %0" : "=r"(c2));
        if (linux_seitenfehler(frame, c2)) return;
    }
    if (int_no < 32 && (frame->cs & 3) == 3) {
        /* Linux-Laufzeit: Signal-Handler fuer SIGSEGV/SIGILL/SIGFPE/... */
        extern int linux_signal_fehler(struct interrupt_frame* f, int vec, uint64_t cr2);
        uint64_t c2 = 0; if (int_no == 14) __asm__ volatile("mov %%cr2, %0" : "=r"(c2));
        if (linux_signal_fehler(frame, (int)int_no, c2)) return;
    }

    if (int_no < 32) {
        /* CPU Exception */
        const char* name = (int_no < 22) ? exception_names[int_no] : "Unknown";

        /* SMP (Phase 1): Ring 3 -> die Ausgabe unter der Kernel-Sperre, sonst kollidiert sie mit dem Desktop auf einem anderen Kern
         * (task_exit gibt die Sperre unten wieder ganz frei). Ring 0 -> fatal: erst alle anderen Kerne anhalten (kein Sperre-Nehmen,
         * der Halter koennte selbst der Verursacher sein). */
        if ((frame->cs & 3) == 3) kernel_lock();
        else smp_andere_kerne_anhalten();

        {   /* Allererste Zeile — kurz und ohne Zugriff auf Task-Daten, damit sie auch bei Folgefehlern noch komplett herauskommt */
            const char* hx = "0123456789ABCDEF"; uint64_t c2; __asm__ volatile("mov %%cr2, %0" : "=r"(c2));
            serial_debug_print("\n[EXC] n="); serial_debug_putc(hx[(int_no >> 4) & 0xF]); serial_debug_putc(hx[int_no & 0xF]);
            serial_debug_print(" rip="); for (int i = 15; i >= 0; i--) serial_debug_putc(hx[(frame->rip >> (i*4)) & 0xF]);
            serial_debug_print(" cr2="); for (int i = 15; i >= 0; i--) serial_debug_putc(hx[(c2 >> (i*4)) & 0xF]);
            serial_debug_print(" rsp="); for (int i = 15; i >= 0; i--) serial_debug_putc(hx[(frame->rsp >> (i*4)) & 0xF]);
            serial_debug_print(" err="); for (int i = 3; i >= 0; i--) serial_debug_putc(hx[(frame->err_code >> (i*4)) & 0xF]);
            serial_debug_print(" rax="); for (int i = 15; i >= 0; i--) serial_debug_putc(hx[(frame->rax >> (i*4)) & 0xF]);
            serial_debug_print(" rbx="); for (int i = 15; i >= 0; i--) serial_debug_putc(hx[(frame->rbx >> (i*4)) & 0xF]);
            serial_debug_print(" rsi="); for (int i = 15; i >= 0; i--) serial_debug_putc(hx[(frame->rsi >> (i*4)) & 0xF]);
            serial_debug_print(" rdi="); for (int i = 15; i >= 0; i--) serial_debug_putc(hx[(frame->rdi >> (i*4)) & 0xF]);
            serial_debug_putc('\n');
        }
        console_set_color(COLOR_WHITE, COLOR_RED);
        console_printf("\n !!! EXCEPTION %d: %s !!!\n", (int)int_no, name);
        console_printf(" Error Code: %x\n", frame->err_code);
        console_printf(" RIP: %x\n", frame->rip);
        console_printf(" CS: %x  RSP: %x\n",
                       (unsigned int)frame->cs, (unsigned int)frame->rsp);

        /* Bei einer Schutzverletzung mit gesetztem IDT-Bit
         * (Fehlercode Bit 1) verweist der Fehlercode auf ein
         * Interrupt-Tor. Dann zeigen wir, was dort steht. */
        if (int_no == 13 && (frame->err_code & 0x02)) {
            int vektor = (int)(frame->err_code >> 3);
            console_printf(" Betroffenes IDT-Tor: %x\n",
                           (unsigned int)vektor);
            idt_pruefen(vektor);
        }

        /* Alles auch aufs Serial — der Bildschirm ist beim
         * Fehlersuchen oft von Fenstern verdeckt. */
        {
            const char* hex = "0123456789ABCDEF";
            serial_debug_print("\n!!! EXCEPTION ");
            serial_debug_putc(hex[(int_no >> 4) & 0xF]);
            serial_debug_putc(hex[int_no & 0xF]);
            serial_debug_print(" err=");
            for (int i = 7; i >= 0; i--)
                serial_debug_putc(hex[(frame->err_code >> (i*4)) & 0xF]);
            serial_debug_print(" rip=");
            for (int i = 15; i >= 0; i--)
                serial_debug_putc(hex[(frame->rip >> (i*4)) & 0xF]);
            serial_debug_print(" cs=");
            for (int i = 3; i >= 0; i--)
                serial_debug_putc(hex[(frame->cs >> (i*4)) & 0xF]);
            { uint64_t* sp = (uint64_t*)frame->rsp; serial_debug_print(" kern="); serial_debug_putc((char)('0' + smp_eigener_kern_index())); { struct task* tt = task_current(); serial_debug_print(" name="); serial_debug_print(tt->name); serial_debug_print(" ring="); serial_debug_putc((char)('0'+tt->ring)); serial_debug_print(" st="); serial_debug_putc((char)('0'+tt->state)); serial_debug_print(" ks="); for (int i = 15; i >= 0; i--) serial_debug_putc(hex[(tt->kernel_stack_base >> (i*4)) & 0xF]); }
              { extern volatile uint64_t g_letzter_syscall[16]; uint64_t sn = g_letzter_syscall[smp_eigener_kern_index() & 15]; serial_debug_print(" sc="); serial_debug_putc((char)('0' + (sn/100)%10)); serial_debug_putc((char)('0' + (sn/10)%10)); serial_debug_putc((char)('0' + sn%10)); }
              serial_debug_print(" task="); serial_debug_putc((char)('0' + (task_current_id()/10)%10)); serial_debug_putc((char)('0' + task_current_id()%10));
              if (frame->rsp > 0x100000 && frame->rsp < 0x100000000ULL) for (int q = 0; q < 6; q++) { serial_debug_print(" ["); for (int i = 15; i >= 0; i--) serial_debug_putc(hex[(sp[q] >> (i*4)) & 0xF]); serial_debug_putc(']'); } }
            if (frame->cs == 0x08 && frame->rsp > 0x100000 && frame->rsp < 0x100000000ULL) {   /* Rueckkehradressen im Kern-Stapel (Fehlersuche) */
                serial_debug_print(" bt=");
                for (int q = 0; q < 160; q++) { uint64_t v = ((uint64_t*)frame->rsp)[q]; if (v >= 0xFFFFFFFF80000000ULL && v < 0xFFFFFFFF81000000ULL) { for (int i = 15; i >= 0; i--) serial_debug_putc(hex[(v >> (i*4)) & 0xF]); serial_debug_putc(','); } }
            }
            serial_debug_print(" rsp=");
            for (int i = 15; i >= 0; i--)
                serial_debug_putc(hex[(frame->rsp >> (i*4)) & 0xF]);
            { uint64_t c2; __asm__ volatile("mov %%cr2, %0" : "=r"(c2)); serial_debug_print(" cr2=");
              for (int i = 15; i >= 0; i--) serial_debug_putc(hex[(c2 >> (i*4)) & 0xF]); }
            serial_debug_putc('\n');
        }
        console_printf(" CS:  %x  SS: %x\n", frame->cs, frame->ss);
        console_printf(" RSP: %x\n", frame->rsp);
        console_printf(" RFLAGS: %x\n", frame->rflags);

        if (int_no == 14) {
            /* Page Fault — CR2 enthält die fehlerhafte Adresse */
            uint64_t cr2;
            __asm__ volatile("mov %%cr2, %0" : "=r"(cr2));
            console_printf(" CR2 (Fault Address): %x\n", cr2);
        }

        /* Ausnahme in einem BENUTZERPROGRAMM (Ring 3, CS = 0x1B): nur
         * dieses Programm beenden, nicht den ganzen Kern anhalten. Ein
         * Programmfehler darf das System nie lahmlegen. */
        if ((frame->cs & 3) == 3) {
            { extern void linux_absturz_info(struct interrupt_frame* f); linux_absturz_info(frame); }
            console_printf("\n Programm wurde wegen eines Fehlers beendet.\n");
            { extern void w_api_spur_ausgeben(void); w_api_spur_ausgeben(); }
            serial_debug_print("[exc] Benutzerprogramm beendet.\n");
            task_exit();   /* kehrt nie zurueck */
        }

        /* Bei Exceptions: CPU anhalten */
        console_printf("\n System angehalten (Kern %d; alle anderen Kerne ebenfalls).\n", smp_eigener_kern_index());
        { extern void serial_leeren_warten(void); serial_leeren_warten(); }   /* Rest des seriellen Ringpuffers noch ausgeben */
        __asm__ volatile("cli; hlt");

    } else if (int_no >= 32 && int_no <= 47) {
        /* Hardware IRQ */
        uint8_t irq = int_no - 32;

        /* ═══ EOI VOR dem Handler ═══
         *
         * Das ist kein Schoenheitsfehler, sondern zwingend:
         *
         * Der Timer-Handler kann ueber task_schedule() einen
         * Kontextwechsel ausloesen. Dabei wird auf einen anderen
         * Stack gesprungen — der Handler kehrt also NIE hierher
         * zurueck. Stuende der EOI danach, wuerde er nie gesendet.
         *
         * Die Folge waere fatal: Das In-Service-Bit fuer IRQ0
         * bliebe im PIC gesetzt, und der PIC sperrt dann IRQ0
         * samt aller niedrigeren Prioritaeten — Tastatur (IRQ1)
         * und Maus (IRQ12) eingeschlossen. Das ganze System
         * steht still.
         *
         * Unbedenklich ist der frueher EOI, weil wir uns in einem
         * Interrupt-Gate befinden: Das Interrupt-Flag ist aus, die
         * CPU nimmt bis zum iretq ohnehin keinen neuen Interrupt an.
         */
        /* APIC statt PIC, falls apic_init() erfolgreich war (siehe
         * apic.c) — der PIC ist dann komplett maskiert und wuerde
         * hier ohnehin nichts mehr empfangen. Vektor-zu-IRQ-Zuordnung
         * (int_no - 32) bleibt in JEDEM Fall gleich, nur das EOI-Ziel
         * unterscheidet sich. */
        if (apic_aktiv()) {
            apic_send_eoi();
        } else {
            pic_send_eoi(irq);
        }

        /* Minimal-SMP, Schritt B (siehe SMP_STATUS.md): dieselbe
         * allgemeine Kernel-Sperre wie beim Syscall-Pfad (syscall.c)
         * und dem AP-Verdraengungs-Vektor unten — timer_irq_handler()
         * kann bei preemption_on ueber task_schedule() denselben
         * Kontextwechsel-"kehrt nie zurueck"-Fall ausloesen. Genau
         * dasselbe Muster: die Sperre wird stellvertretend von der
         * Task geloest, zu der gewechselt wird (Trampolin fuer eine
         * frische Task, sonst normal hier). keyboard_irq_handler()/
         * mouse_irq_handler()/sermouse_irq_handler() kehren immer
         * normal zurueck, werden hier nur mit umschlossen, weil sie
         * ebenfalls gemeinsamen Zustand (Tastatur-/Maus-Puffer)
         * anfassen, den ein Syscall auf einem anderen Kern gleich-
         * zeitig lesen koennte. */
        unsigned long long t_irq = smp_rdtsc();   /* Phase 0: Messung, siehe smp_lock.h */
        if (irq == 0 && !timer_ps2_probe_an()) {
            /* SMP-Phase 5: der Timer-Interrupt braucht die grosse Sperre nicht (er zaehlt nur tick_count hoch, ein einziger Schreiber:
             * der BSP). Mit Sperre konnte ein Zusatzkern, der sie lange hielt, Ticks verzoegern oder verschlucken -- die Systemzeit lief
             * dann nach. Ohne Sperre kommt der Tick immer sofort. */
            int k0 = smp_eigener_kern_index();
            if (k0 >= 0 && k0 < 16) g_lock_stat.irq0_pro_kern[k0]++;
            if (g_lock_stat.irq0_letzter) {
                unsigned long long ab = t_irq - g_lock_stat.irq0_letzter;
                if (ab > g_lock_stat.irq0_abstand_max)   g_lock_stat.irq0_abstand_max = ab;
                if (ab > g_lock_stat.irq0_abstand_max_f) g_lock_stat.irq0_abstand_max_f = ab;
            }
            g_lock_stat.irq0_letzter = t_irq;
            timer_irq_handler();
            task_benutzer_verdraengen(frame);
            return;
        }
        kernel_lock();
        {
            unsigned long long w = smp_rdtsc() - t_irq;
            if (w > g_lock_stat.irq_warte_max)   g_lock_stat.irq_warte_max = w;
            if (w > g_lock_stat.irq_warte_max_f) g_lock_stat.irq_warte_max_f = w;
            if (irq == 0) {
                int k = smp_eigener_kern_index();
                if (k >= 0 && k < 16) g_lock_stat.irq0_pro_kern[k]++;
                if (g_lock_stat.irq0_letzter) {
                    unsigned long long ab = t_irq - g_lock_stat.irq0_letzter;
                    if (ab > g_lock_stat.irq0_abstand_max)   g_lock_stat.irq0_abstand_max = ab;
                    if (ab > g_lock_stat.irq0_abstand_max_f) g_lock_stat.irq0_abstand_max_f = ab;
                }
                g_lock_stat.irq0_letzter = t_irq;
            }
        }
        switch (irq) {
            case 0:  timer_irq_handler();    break;
            case 1:  keyboard_irq_handler(); break;
            case 12: mouse_irq_handler();    break;
            case 3:  /* COM2/COM4 — serielle Maus */
            case 4:  /* COM1/COM3 — serielle Maus */
                sermouse_irq_handler();
                break;
            default: break;
        }
        kernel_unlock();
    } else if (int_no == IPI_VEKTOR) {
        /* SMP-Phase 2: IPI. Bewusst OHNE kernel_lock: die Arbeit (TLB leeren, Quittung) ist sperrenfrei; ein Kern, der in kernel_lock()
         * wartet, hat Interrupts aus und beantwortet dieselbe Anfrage per smp_ipi_poll() in seiner Warteschleife. */
        smp_ipi_poll();
        g_ipi_empfangen++;
        {   /* Haenger-Sonde (smp.c, haenger_waechter): wo rechnet dieser Kern gerade? RIP + ein Stueck Stapel merken. Nur lesen, sperrenfrei. */
            extern volatile unsigned long long g_sonde_rip, g_sonde_rsp, g_sonde_stapel[40]; extern volatile int g_sonde_gueltig, g_sonde_kern;
            int kk = smp_eigener_kern_index();
            if (g_sonde_kern == kk && !g_sonde_gueltig) {
                unsigned long long rsp = frame->rsp;
                g_sonde_rip = frame->rip; g_sonde_rsp = rsp;
                int n = 0;
                if (rsp >= 0xFFFF800000000000ull && (rsp & 7) == 0) {
                    unsigned long long rest = 4096 - (rsp & 4095);   /* nicht ueber die Seitengrenze lesen */
                    for (; n < 40 && (unsigned long long)(n + 1) * 8 <= rest; n++) g_sonde_stapel[n] = ((volatile unsigned long long*)rsp)[n];
                }
                for (; n < 40; n++) g_sonde_stapel[n] = 0;
                g_sonde_gueltig = 1;
            }
        }
        apic_send_eoi();
    } else if (int_no == AP_PREEMPTION_VEKTOR) {
        /* Minimal-SMP, Schritt B (siehe SMP_STATUS.md) — NUR fuer den
         * lokalen Verdraengungs-Timer zusaetzlicher Kerne. Bewusst
         * getrennt vom Block oben: KEIN tick_count, KEINE Notbremse
         * (beides ist Sache des BSP/der Systemuhr, siehe timer.c und
         * apic.h-Kommentar bei apic_timer_lokal_starten()).
         *
         * NACHTRAG ("mittleres SMP", siehe Chat-Verlauf/SMP_STATUS.md):
         * Hier stand frueher ein direkter task_schedule()-Aufruf,
         * mit der (auf den ersten Blick plausiblen) Begruendung, die
         * gehaltene Kernel-Sperre werde "stellvertretend von der
         * Zieltask geloest" (entweder im Trampolin fuer eine frische
         * Task, oder normal hier fuer eine bereits gelaufene). Das
         * stimmt aber nur fuer die HINFAHRT: Wechselt DIESE Task viel
         * spaeter (z.B. nach einer laenger laufenden Hintergrund-
         * aufgabe wie ScanDisk) wieder VON dieser Stelle WEG, landet
         * die Ausfuehrung ueber den symmetrischen context_switch()-
         * Ruecksprung genau HIER — und das kernel_unlock() unten
         * liefe dann ein ZWEITES Mal, obwohl das Trampolin die Sperre
         * schon laengst korrekt geloest hatte. Das verfaelscht die
         * Tiefenzaehlung in smp_lock.h dauerhaft.
         *
         * Der saubere Ausweg: hier gar nicht erst wechseln. Die
         * Aufgabe dieses Interrupts ist NUR, den Kern aus "hlt"
         * aufzuwecken — das eigentliche, SICHERE kooperative
         * Umschalten passiert direkt danach in ap_kern_hauptschleife()
         * (smp.c) per task_yield(), genau wie der BSP es ueber
         * idle_task_entry() (task.c) schon immer macht: ein normaler
         * C-Funktionsaufruf, kein Kontextwechsel MITTEN in einem
         * Interrupt-Handler. */
        apic_send_eoi();
        task_benutzer_verdraengen(frame);   /* Ausnahme: unterbrochenes Benutzerprogramm (Ring 3), siehe task.c */
    }
}

/*
 * IDT-Eintrag pruefen und melden.
 *
 * Hintergrund: Ein "General Protection Fault" mit Fehlercode
 * 0x402 beim Aufruf von INT 0x80 bedeutet genau eines — das Tor
 * fuer Vektor 0x80 ist nicht benutzbar. Der Fehlercode setzt sich
 * zusammen aus Vektor mal acht plus zwei (das Zweierbit sagt:
 * der Index bezieht sich auf die IDT).
 *
 * Moegliche Ursachen: nicht vorhanden, falscher Rechtelevel oder
 * falscher Tortyp. Diese Funktion liest den Eintrag zurueck,
 * damit man sieht, was tatsaechlich drinsteht.
 */
void idt_pruefen(int vektor) {
    if (vektor < 0 || vektor >= IDT_ENTRIES) return;

    struct idt_entry* e = &idt[vektor];

    uint64_t ziel = (uint64_t)e->base_low
                  | ((uint64_t)e->base_mid  << 16)
                  | ((uint64_t)e->base_high << 32);

    console_printf("       IDT[%x]: Ziel=%x Sel=%x IST=%x Flags=%x\n",
                   (unsigned int)vektor,
                   (unsigned int)ziel,
                   (unsigned int)e->selector,
                   (unsigned int)e->ist,
                   (unsigned int)e->flags);

    /* Auch auf die serielle Konsole — console_printf landet nur
     * auf dem Bildschirm, und der ist beim Fehlersuchen oft
     * schon von Fenstern verdeckt. */
    {
        const char* hex = "0123456789ABCDEF";
        serial_debug_print("IDT[");
        serial_debug_putc(hex[(vektor >> 4) & 0xF]);
        serial_debug_putc(hex[vektor & 0xF]);
        serial_debug_print("] Ziel=");
        for (int i = 15; i >= 0; i--)
            serial_debug_putc(hex[(ziel >> (i * 4)) & 0xF]);
        serial_debug_print(" Sel=");
        serial_debug_putc(hex[(e->selector >> 4) & 0xF]);
        serial_debug_putc(hex[e->selector & 0xF]);
        serial_debug_print(" Flags=");
        serial_debug_putc(hex[(e->flags >> 4) & 0xF]);
        serial_debug_putc(hex[e->flags & 0xF]);
        serial_debug_putc('\n');
    }

    if (!(e->flags & 0x80)) {
        console_print("       ACHTUNG: Tor ist nicht vorhanden!\n");
    }
    if (((e->flags >> 5) & 3) != 3 && vektor == 0x80) {
        console_print("       ACHTUNG: Rechtelevel nicht 3 - "
                      "Ring 3 darf nicht aufrufen!\n");
    }
    if ((e->flags & 0x0F) != 0x0E) {
        console_print("       ACHTUNG: Falscher Tortyp!\n");
    }
}
