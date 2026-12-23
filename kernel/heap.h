/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef HEAP_H
#define HEAP_H

#include <stdint.h>
#include <stddef.h>

/*
 * Kernel Heap — Free-List Allocator
 *
 * Einfacher First-Fit-Allocator mit Block-Splitting und Coalescing.
 * Ausreichend für Phase 1; kann später durch einen Slab-Allocator
 * oder Buddy-System ersetzt werden.
 */

void  heap_init(uint64_t start_addr, uint64_t size);
void* kmalloc(size_t size);
void* kmalloc_aligned(size_t size, size_t alignment);
void  kfree(void* ptr);

/* Debug */
uint64_t heap_free_bytes(void);
uint64_t heap_groesster_frei(void);   /* groesster zusammenhaengender freier Block */
uint64_t heap_used_bytes(void);
uint64_t heap_total_bytes(void);   /* Gesamtgroesse des Kernel-Heaps */

#endif /* HEAP_H */
