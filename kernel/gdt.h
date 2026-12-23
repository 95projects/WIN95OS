/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef GDT_H
#define GDT_H

#include <stdint.h>

/*
 * Global Descriptor Table — 64-Bit Long Mode
 *
 * In Long Mode sind Segmente weitgehend irrelevant (Flat Memory),
 * aber die GDT wird trotzdem benötigt für:
 * - Code/Data Segment Deskriptoren (Ring 0 + Ring 3)
 * - TSS (Task State Segment) für Interrupt-Stack-Switching
 */

void gdt_init(void);

/* Kernel-Stack fuer Ring-0-Uebergaenge setzen.
 * Muss vor jedem Wechsel zu einer Task gesetzt werden, sonst
 * stuerzt der erste Interrupt in Ring 3 das System ab. */
void gdt_set_kernel_stack(uint64_t rsp0);
void gdt_tls32_laden(int kern_index, const uint64_t* d);   /* 32-Bit-Linux-TLS (GDT 9..11) */

/* SMP-Erweiterung (siehe smp.c) — Pro-Kern-Varianten. kern_index 0
 * ist immer der BSP; gdt_init()/gdt_set_kernel_stack() bleiben als
 * duenne Wrapper fuer kern_index 0 bestehen, damit bestehender Code
 * unveraendert weiterlaeuft. */
void gdt_init_fuer_kern(int kern_index);
void gdt_set_kernel_stack_fuer_kern(int kern_index, uint64_t rsp0);

#endif /* GDT_H */
