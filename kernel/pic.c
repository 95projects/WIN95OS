/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "pic.h"
#include "io.h"

/*
 * 8259 PIC (Programmable Interrupt Controller)
 *
 * Zwei PICs kaskadiert:
 *   Master (PIC1): IRQ 0-7  → remapped auf ISR 32-39
 *   Slave  (PIC2): IRQ 8-15 → remapped auf ISR 40-47
 *
 * Standard-BIOS-Mapping kollidiert mit CPU Exceptions,
 * daher MÜSSEN wir remappen.
 */

#define PIC1_CMD   0x20
#define PIC1_DATA  0x21
#define PIC2_CMD   0xA0
#define PIC2_DATA  0xA1

#define ICW1_INIT  0x11   /* Initialisierung starten + ICW4 wird gesendet */
#define ICW4_8086  0x01   /* 8086/88 Modus */

void pic_init(void) {
    /* Aktuelle Masken sichern */
    uint8_t mask1 = inb(PIC1_DATA);
    uint8_t mask2 = inb(PIC2_DATA);

    /* ICW1: Initialisierung starten */
    outb(PIC1_CMD, ICW1_INIT);
    io_wait();
    outb(PIC2_CMD, ICW1_INIT);
    io_wait();

    /* ICW2: Interrupt-Offset setzen */
    outb(PIC1_DATA, 0x20);   /* IRQ 0-7  → ISR 32-39 */
    io_wait();
    outb(PIC2_DATA, 0x28);   /* IRQ 8-15 → ISR 40-47 */
    io_wait();

    /* ICW3: Kaskadierung konfigurieren */
    outb(PIC1_DATA, 0x04);   /* Slave hängt an IRQ2 (Bit 2) */
    io_wait();
    outb(PIC2_DATA, 0x02);   /* Slave-Identität = 2 */
    io_wait();

    /* ICW4: Modus setzen */
    outb(PIC1_DATA, ICW4_8086);
    io_wait();
    outb(PIC2_DATA, ICW4_8086);
    io_wait();

    /* Alle IRQs maskieren (einzeln freischalten nach Bedarf) */
    outb(PIC1_DATA, 0xFF);
    outb(PIC2_DATA, 0xFF);

    (void)mask1;
    (void)mask2;
}

void pic_unmask(uint8_t irq) {
    uint16_t port;
    if (irq < 8) {
        port = PIC1_DATA;
    } else {
        port = PIC2_DATA;
        irq -= 8;
        /* Kaskade freischalten: IRQ2 am Master muss offen sein */
        uint8_t master_mask = inb(PIC1_DATA);
        outb(PIC1_DATA, master_mask & ~(1 << 2));
    }
    uint8_t mask = inb(port);
    outb(port, mask & ~(1 << irq));
}

void pic_mask(uint8_t irq) {
    uint16_t port;
    if (irq < 8) {
        port = PIC1_DATA;
    } else {
        port = PIC2_DATA;
        irq -= 8;
    }
    uint8_t mask = inb(port);
    outb(port, mask | (1 << irq));
}

void pic_send_eoi(uint8_t irq) {
    if (irq >= 8) {
        outb(PIC2_CMD, 0x20);  /* EOI an Slave */
    }
    outb(PIC1_CMD, 0x20);      /* EOI an Master */
}

/* Ruhezustand (S3): Masken merken, nach dem Aufwachen PIC neu aufsetzen und Masken zurueck. */
static uint8_t g_pic_s3_m1 = 0xFF, g_pic_s3_m2 = 0xFF;
void pic_s3_sichern(void) { g_pic_s3_m1 = inb(PIC1_DATA); g_pic_s3_m2 = inb(PIC2_DATA); }
void pic_s3_wiederherstellen(void) {
    pic_init();
    outb(PIC1_DATA, g_pic_s3_m1);
    outb(PIC2_DATA, g_pic_s3_m2);
}
