/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef IDT_H
#define IDT_H

#include <stdint.h>

/*
 * Interrupt Descriptor Table — 64-Bit
 *
 * 256 Einträge, je 16 Bytes.
 * Jeder Eintrag zeigt auf einen ISR (Interrupt Service Routine).
 */

/* 64-Bit IDT Entry */
struct idt_entry {
    uint16_t base_low;      /* Handler-Adresse Bits 0-15 */
    uint16_t selector;      /* Code-Segment Selector */
    uint8_t  ist;           /* Interrupt Stack Table Index (0 = kein IST) */
    uint8_t  flags;         /* Type + DPL + Present */
    uint16_t base_mid;      /* Handler-Adresse Bits 16-31 */
    uint32_t base_high;     /* Handler-Adresse Bits 32-63 */
    uint32_t reserved;      /* Muss 0 sein */
} __attribute__((packed));

struct idt_ptr {
    uint16_t limit;
    uint64_t base;
} __attribute__((packed));

/* Interrupt-Frame der von ISR-Stubs auf den Stack gelegt wird */
struct interrupt_frame {
    uint64_t r15, r14, r13, r12, r11, r10, r9, r8;
    uint64_t rbp, rdi, rsi, rdx, rcx, rbx, rax;
    uint64_t int_no, err_code;
    uint64_t rip, cs, rflags, rsp, ss;  /* Von der CPU gepusht */
} __attribute__((packed));

/* Minimal-SMP, Schritt B: eigener Vektor NUR fuer den lokalen
 * Verdraengungs-Timer zusaetzlicher Kerne (siehe apic.h/smp.c) —
 * bewusst ausserhalb 32-47 (ISA-IRQs) und nicht 0x80 (Syscall). Hier
 * statt in idt.c definiert, damit smp.c nicht dieselbe Zahl ein
 * zweites Mal hartkodieren muss. */
#define AP_PREEMPTION_VEKTOR 81
#define IPI_VEKTOR 82   /* SMP-Phase 2: Aufwecken / TLB-Shootdown (smp.c) */

void idt_init(void);

/* Minimal-SMP, Schritt B (siehe SMP_STATUS.md): die IDT-TABELLE ist
 * gemeinsamer Speicher (einmal von idt_init() auf dem BSP befuellt),
 * aber IDTR ist Pro-Kern-CPU-Zustand wie GDTR/CR3 — jeder zusaetzliche
 * Kern muss "lidt" fuer sich selbst ausfuehren, bevor er irgendeinen
 * Interrupt sicher entgegennehmen kann. Fuehrt NUR den lidt-Befehl
 * aus (mit der schon von idt_init() gefuellten globalen idtr) —
 * baut keine Eintraege neu auf. */
void idt_load_fuer_kern(void);

/* Einen IDT-Eintrag zurueckLESEN und melden — zur Fehlersuche */
void idt_pruefen(int vektor);
void idt_set_entry(uint8_t num, uint64_t handler, uint16_t selector, uint8_t flags);

/* Zentraler C-Handler — wird von isr_common aufgerufen */
void isr_handler(struct interrupt_frame* frame);

#endif /* IDT_H */
