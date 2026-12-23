/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef VMM_H
#define VMM_H

#include <stdint.h>

/*
 * Virtual Memory Manager — x86_64 4-Level Paging
 *
 * Struktur:
 *   PML4 → PDPT → PD → PT → Physische Seite
 *
 * Jede Ebene hat 512 Einträge × 8 Bytes = 4 KB pro Tabelle.
 * Jeder Eintrag bildet auf die nächste Ebene ab.
 *
 * Virtuelle Adresse (48-Bit, canonical):
 *   [47:39] PML4 Index  (9 Bit)
 *   [38:30] PDPT Index  (9 Bit)
 *   [29:21] PD Index    (9 Bit)
 *   [20:12] PT Index    (9 Bit)
 *   [11:0]  Offset      (12 Bit = 4 KB)
 */

/* Page-Table-Eintrag Flags */
#define PTE_PRESENT    (1ULL << 0)
#define PTE_WRITABLE   (1ULL << 1)
#define PTE_USER       (1ULL << 2)
#define PTE_WRITETHROUGH (1ULL << 3)
#define PTE_NOCACHE    (1ULL << 4)
#define PTE_ACCESSED   (1ULL << 5)
#define PTE_DIRTY      (1ULL << 6)
#define PTE_HUGE       (1ULL << 7)  /* 2 MB Page (in PD-Ebene) */
#define PTE_GLOBAL     (1ULL << 8)
#define PTE_NX         (1ULL << 63) /* No Execute */

void vmm_init(void);
/* RAM oberhalb von 4 GB abbilden (2-MB-Seiten, identisch virt = phys) und der PMM zur Nutzung durch Programmspeicher freigeben.
 * Bildet nur Bereiche ab, die die EFI-Speicherkarte als RAM meldet (nie MMIO-Fenster). Rueckgabe: abgebildete Bytes. */
uint64_t vmm_hohes_ram_abbilden(void);
void vmm_map_page(uint64_t virt, uint64_t phys, uint64_t flags);
void vmm_unmap_page(uint64_t virt);
uint64_t vmm_virt_to_phys(uint64_t virt);
uint64_t vmm_get_raw_pte(uint64_t virt);
uint64_t* vmm_get_kernel_pml4(void);

#endif /* VMM_H */
