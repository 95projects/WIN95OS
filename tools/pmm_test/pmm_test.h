/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* wird beim Bauen des Rechnertests mit -include vor pmm.c eingebunden */
#include <stdint.h>
void* pmm_test_phys(uint64_t a);
/* Kernel-Sperre: im Rechnertest ohne Wirkung (die echte benutzt "cli", das ausserhalb des Kernels nicht erlaubt ist) */
#define SMP_LOCK_H
static inline void kernel_lock(void) {}
static inline void kernel_unlock(void) {}
/* Blatt-Spinlock (spinlock.h) im Rechnertest ohne Wirkung */
#define SPINLOCK_H
struct spinlock { int x; };
#define SPINLOCK_INIT(n) { 0 }
static inline unsigned long spin_lock_irqsave(struct spinlock* l) { (void)l; return 0; }
static inline void spin_unlock_irqrestore(struct spinlock* l, unsigned long f) { (void)l; (void)f; }
