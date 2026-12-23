/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "gdt.h"
#include "string.h"

/*
 * 64-Bit GDT Layout:
 *
 * Index 0: Null Descriptor (Pflicht)
 * Index 1: Kernel Code (Ring 0, 64-Bit)  — Selector 0x08
 * Index 2: Kernel Data (Ring 0)           — Selector 0x10
 * Index 3: User Code (Ring 3, 64-Bit)    — Selector 0x18 | 3
 * Index 4: User Data (Ring 3)            — Selector 0x20 | 3
 * Index 5+6: TSS (16 Bytes, braucht 2 Einträge)
 */

struct gdt_entry {
    uint16_t limit_low;
    uint16_t base_low;
    uint8_t  base_middle;
    uint8_t  access;
    uint8_t  flags_limit_high; /* Flags (4 Bit) + Limit High (4 Bit) */
    uint8_t  base_high;
} __attribute__((packed));

struct tss_entry {
    uint32_t reserved0;
    uint64_t rsp0;          /* Kernel-Stack für Ring 0 */
    uint64_t rsp1;
    uint64_t rsp2;
    uint64_t reserved1;
    uint64_t ist1;          /* Interrupt Stack Table */
    uint64_t ist2;
    uint64_t ist3;
    uint64_t ist4;
    uint64_t ist5;
    uint64_t ist6;
    uint64_t ist7;
    uint64_t reserved2;
    uint16_t reserved3;
    uint16_t iopb_offset;
} __attribute__((packed));

struct gdt_ptr {
    uint16_t limit;
    uint64_t base;
} __attribute__((packed));

#define GDT_ENTRIES 12  /* 5 normale + 2 fuer TSS (16 Bytes) + 2x 32-Bit-Linux (7,8) + 3x TLS (9..11) */

/* SMP-Erweiterung: jeder Kern braucht seine EIGENE TSS (mindestens
 * RSP0 unterscheidet sich pro Kern — Interrupts auf Kern 2 duerfen
 * nicht denselben Kernel-Stack wie Kern 1 benutzen, sonst
 * ueberschreiben sie sich gegenseitig). Die GDT-EINTRAEGE selbst
 * (Code/Data-Deskriptoren) sind ueberall identisch, deshalb reicht
 * eine gemeinsame Vorlage pro Kern-Slot statt komplett getrennter
 * Tabellen — trotzdem der Einfachheit halber ein komplettes
 * Pro-Kern-Array, um jede Verwechslungsgefahr auszuschliessen. */
#define GDT_MAX_KERNE 16

static struct gdt_entry gdt[GDT_MAX_KERNE][GDT_ENTRIES] __attribute__((aligned(16)));
static struct tss_entry tss[GDT_MAX_KERNE] __attribute__((aligned(16)));

/* Eigener Notfall-Stack (IST1) fuer den Double Fault (Vektor 8), je Kern.
 * Ohne ihn gilt: laeuft ein Kernel-Stack ueber (oder ist kaputt), schlaegt
 * schon das Ablegen des ersten Fehlers fehl -> Double Fault -> wieder kein
 * Stack -> Triple Fault -> die CPU setzt den Rechner SAUBER ZURUECK, ganz
 * ohne Meldung (genau das Bild "System startet von selbst neu"). Mit IST1
 * landet der Double Fault auf einem garantiert guten Stack und der Kern
 * kann wenigstens melden, wo es passiert ist (Bildschirm + serielle Leitung). */
#define DF_STACK_BYTES 16384
static uint8_t df_stack[GDT_MAX_KERNE][DF_STACK_BYTES] __attribute__((aligned(16)));
static struct gdt_ptr   gdtr[GDT_MAX_KERNE];

/* In gdt_flush.asm */
extern void gdt_flush(uint64_t gdtr_ptr);
extern void tss_flush(uint16_t selector);

static void gdt_set_entry(int kern, int idx, uint32_t base, uint32_t limit,
                          uint8_t access, uint8_t flags) {
    gdt[kern][idx].base_low       = base & 0xFFFF;
    gdt[kern][idx].base_middle    = (base >> 16) & 0xFF;
    gdt[kern][idx].base_high      = (base >> 24) & 0xFF;
    gdt[kern][idx].limit_low      = limit & 0xFFFF;
    gdt[kern][idx].flags_limit_high = ((limit >> 16) & 0x0F) | (flags & 0xF0);
    gdt[kern][idx].access         = access;
}

/* Baut GDT+TSS fuer EINEN Kern-Slot auf und laedt sie auf DEM KERN,
 * der diese Funktion gerade ausfuehrt — GDTR/TR sind pro-Kern-CPU-
 * Zustand, das Laden hier betrifft also nie einen anderen Kern.
 * kern_index 0 ist immer der BSP (siehe smp.c). */
static void gdt_init_kern(int kern_index) {
    memset(&gdt[kern_index], 0, sizeof(gdt[kern_index]));
    memset(&tss[kern_index], 0, sizeof(tss[kern_index]));

    gdt_set_entry(kern_index, 0, 0, 0, 0, 0);
    gdt_set_entry(kern_index, 1, 0, 0xFFFFF, 0x9A, 0x20);   /* Kernel Code */
    gdt_set_entry(kern_index, 2, 0, 0xFFFFF, 0x92, 0x00);   /* Kernel Data */
    gdt_set_entry(kern_index, 3, 0, 0xFFFFF, 0xFA, 0x20);   /* User Code */
    gdt_set_entry(kern_index, 4, 0, 0xFFFFF, 0xF2, 0x00);   /* User Data */

    gdt_set_entry(kern_index, 7, 0, 0xFFFFF, 0xFA, 0xC0);   /* 32-Bit-Linux: Code, Ring 3, D=1, G=1 (Selektor 0x3B) */
    gdt_set_entry(kern_index, 8, 0, 0xFFFFF, 0xF2, 0xC0);   /* 32-Bit-Linux: Daten, Ring 3 (Selektor 0x43) */

    uint64_t tss_base = (uint64_t)&tss[kern_index];
    uint32_t tss_limit = sizeof(struct tss_entry) - 1;

    gdt[kern_index][5].limit_low      = tss_limit & 0xFFFF;
    gdt[kern_index][5].base_low       = tss_base & 0xFFFF;
    gdt[kern_index][5].base_middle    = (tss_base >> 16) & 0xFF;
    gdt[kern_index][5].access         = 0x89;
    gdt[kern_index][5].flags_limit_high = ((tss_limit >> 16) & 0x0F);
    gdt[kern_index][5].base_high      = (tss_base >> 24) & 0xFF;

    *((uint64_t*)&gdt[kern_index][6]) = (tss_base >> 32);

    tss[kern_index].ist1 = (uint64_t)&df_stack[kern_index][DF_STACK_BYTES];
    tss[kern_index].iopb_offset = sizeof(struct tss_entry);

    gdtr[kern_index].limit = sizeof(gdt[kern_index]) - 1;
    gdtr[kern_index].base  = (uint64_t)&gdt[kern_index];

    gdt_flush((uint64_t)&gdtr[kern_index]);
    tss_flush(0x28);   /* Selector ist auf jedem Kern gleich (Index 5 der jeweils EIGENEN GDT) */
}

void gdt_init(void) {
    gdt_init_kern(0);   /* BSP ist immer Kern-Slot 0 */
}

void gdt_init_fuer_kern(int kern_index) {
    gdt_init_kern(kern_index);
}

/*
 * Kernel-Stack fuer Ring-0-Uebergaenge eintragen.
 *
 * Warum das lebenswichtig ist:
 *
 * Laeuft eine Task in Ring 3 und es kommt ein Interrupt, muss die
 * CPU nach Ring 0 wechseln. Den Stack dafuer holt sie sich aus
 * TSS.RSP0 — der User-Stack taugt dafuer nicht.
 *
 * Steht dort eine Null, versucht die CPU den Interrupt-Rahmen an
 * Adresse 0 abzulegen. Das schlaegt fehl, der Fehlerbehandler
 * braucht selbst einen Stack, und das System steht.
 *
 * Deshalb muss vor jedem Wechsel zu einer Task deren eigener
 * Kernel-Stack eingetragen werden.
 *
 * SMP-Erweiterung: jeder Kern hat seine EIGENE TSS (siehe oben),
 * deshalb jetzt mit Kern-Index — ohne den wuerde Kern 2 versehentlich
 * die RSP0 von Kern 1 ueberschreiben.
 */
void gdt_set_kernel_stack(uint64_t rsp0) {
    gdt_set_kernel_stack_fuer_kern(0, rsp0);   /* Rueckwaertskompatibel: BSP-Pfad unveraendert */
}

/* 32-Bit-Linux: die drei TLS-Deskriptoren (GDT 9..11) dieses Kerns setzen. d = rohe 8-Byte-Deskriptoren (0 = leer). */
void gdt_tls32_laden(int kern_index, const uint64_t* d) {
    for (int i = 0; i < 3; i++) *((volatile uint64_t*)&gdt[kern_index][9 + i]) = d ? d[i] : 0;
}

void gdt_set_kernel_stack_fuer_kern(int kern_index, uint64_t rsp0) {
    tss[kern_index].rsp0 = rsp0;
}
