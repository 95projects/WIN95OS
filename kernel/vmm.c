/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "vmm.h"
#include "smp.h"
#include "pmm.h"
#include "string.h"

/*
 * 4-Level Paging für x86_64
 *
 * Bei der Initialisierung mappen wir:
 * 1. Identity Map der ersten 4 GB (Kernel + Hardware)
 *    Nutzt 2-MB-Pages (Huge Pages) für Effizienz
 * 2. Framebuffer identity-mapped
 *
 * Später kommen User-Space-Mappings dazu.
 */

static uint64_t* pml4;  /* Page Map Level 4 — die Root-Tabelle */

/* Rechnertest (tools/vmm_test): Haken, die im Kernel-Bau nicht existieren (kein privilegierter Befehl ausserhalb des Kernels). */
#ifdef VMM_TEST
void vmm_test_pml4_setzen(uint64_t* p) { pml4 = p; }
#define VMM_CR3_NEU_LADEN() ((void)0)
#else
#define VMM_CR3_NEU_LADEN() do { uint64_t cr3_; __asm__ volatile("mov %%cr3, %0" : "=r"(cr3_)); \
                                  __asm__ volatile("mov %0, %%cr3" : : "r"(cr3_) : "memory"); } while (0)
#endif

/* Physische Adresse aus einem PTE extrahieren */
static inline uint64_t pte_addr(uint64_t entry) {
    return entry & 0x000FFFFFFFFFF000ULL;
}

/* Indizes aus einer virtuellen Adresse extrahieren */
static inline uint64_t pml4_index(uint64_t virt) { return (virt >> 39) & 0x1FF; }
static inline uint64_t pdpt_index(uint64_t virt) { return (virt >> 30) & 0x1FF; }
static inline uint64_t pd_index(uint64_t virt)   { return (virt >> 21) & 0x1FF; }
static inline uint64_t pt_index(uint64_t virt)   { return (virt >> 12) & 0x1FF; }

/*
 * Eine Page-Table-Ebene holen oder neu allokieren.
 *
 * huge_split_size: 0 = an dieser Ebene wird kein Huge-Page-Splitting
 * unterstuetzt (bisheriges Verhalten — trifft auf PML4->PDPT und
 * PDPT->PD zu, da der Bootloader dort nie Huge Pages anlegt).
 * 0x200000 (2 MB) = falls parent[index] bereits eine 2-MB-Huge-Page
 * ist (siehe boot/bootx64.c: die ersten 4 GB werden pauschal so
 * identity-gemappt), wird sie in eine echte 4K-Page-Table mit 512
 * Eintraegen aufgespalten, die exakt dieselbe Abbildung fortsetzen.
 * Damit koennen einzelne 4K-Seiten darin (z.B. eine PCI-MMIO-BAR)
 * abweichende Flags wie PTE_NOCACHE bekommen, ohne den Rest der
 * 2-MB-Region zu veraendern. Hintergrund siehe
 * XHCI_REAL_HARDWARE_BUG.md — MFINDEX blieb vermutlich stehen, weil
 * genau so eine BAR nie aus der cacheable Bootloader-Huge-Page
 * herausgeloest werden konnte.
 *
 * Absichtliche Einschraenkung: 1-GB-Huge-Pages (PDPT-Ebene) werden
 * hier NICHT gesplittet — der Bootloader legt nie welche an, also
 * bleibt dieser Fall unbenutzt. Falls das mal noetig wird, muessen
 * die neuen Zwischen-Eintraege PTE_HUGE behalten (2-MB-Schritte),
 * statt es wie hier für die 4K-Ebene zu entfernen.
 */
static uint64_t* get_or_create_table(uint64_t* parent, uint64_t index,
                                      uint64_t flags, uint64_t huge_split_size) {
    if (parent[index] & PTE_PRESENT) {
        if (huge_split_size != 0 && (parent[index] & PTE_HUGE)) {
            uint64_t alte_phys_basis = pte_addr(parent[index]);
            /* Untere Flag-Bits (0-11) plus NX (Bit 63) uebernehmen, HUGE raus */
            uint64_t alte_flags = (parent[index] & (0xFFFULL | (1ULL << 63))) & ~PTE_HUGE;

            uint64_t* neue_tabelle = (uint64_t*)pmm_alloc_page();
            if (!neue_tabelle) return (uint64_t*)0;

            uint64_t eintrag_groesse = huge_split_size / 512;
            for (uint64_t i = 0; i < 512; i++) {
                neue_tabelle[i] = (alte_phys_basis + i * eintrag_groesse) | alte_flags | PTE_PRESENT;
            }

            parent[index] = (uint64_t)neue_tabelle | flags | PTE_PRESENT;

            /* Volle CR3-Neuladung statt invlpg pro 4K-Seite — das
             * Splitting passiert selten (einmalig pro BAR), ein
             * kompletter TLB-Flush ist hier guenstiger und sicherer. */
            uint64_t cr3;
            __asm__ volatile("mov %%cr3, %0" : "=r"(cr3));
            __asm__ volatile("mov %0, %%cr3" : : "r"(cr3) : "memory");
            smp_tlb_shootdown(~0ull);   /* SMP-Phase 2: auch die anderen Kerne kennen die alte Huge-Page-Uebersetzung noch */

            /* WICHTIG: CR3-Neuladung spuelt nur die TLB (Adressuebersetzung),
             * NICHT den Daten-Cache. Falls fuer diese physische Region
             * bereits vor dem Splitting (also unter dem alten WB-Attribut)
             * eine Cache-Line gefuellt wurde, kann sie ohne explizite
             * Invalidierung bestehen bleiben — das Aendern eines Page-
             * Attributs allein garantiert laut SDM NICHT, dass bereits
             * gecachte Daten fuer diese Adresse verworfen werden. WBINVD
             * ist hier vertretbar teuer, weil das Splitting nur einmalig
             * beim allerersten MMIO-Zugriff auf eine neue BAR passiert. */
            __asm__ volatile("wbinvd" ::: "memory");

            return neue_tabelle;
        }
        return (uint64_t*)pte_addr(parent[index]);
    }

    /* Neue Tabelle allokieren */
    uint64_t* table = (uint64_t*)pmm_alloc_page();
    if (!table) return (uint64_t*)0;

    memset(table, 0, PAGE_SIZE);

    parent[index] = (uint64_t)table | flags | PTE_PRESENT;
    return table;
}

void vmm_map_page(uint64_t virt, uint64_t phys, uint64_t flags) {
    uint64_t* pdpt = get_or_create_table(pml4, pml4_index(virt),
                                          PTE_WRITABLE | PTE_PRESENT, 0);
    if (!pdpt) return;

    uint64_t* pd = get_or_create_table(pdpt, pdpt_index(virt),
                                        PTE_WRITABLE | PTE_PRESENT, 0);
    if (!pd) return;

    uint64_t* pt = get_or_create_table(pd, pd_index(virt),
                                        PTE_WRITABLE | PTE_PRESENT, 0x200000ULL);
    if (!pt) return;

    pt[pt_index(virt)] = (phys & 0x000FFFFFFFFFF000ULL) | flags | PTE_PRESENT;

    /* TLB für diese Adresse invalidieren -- auf allen Kernen (SMP-Phase 2); lokal zuerst */
    __asm__ volatile("invlpg (%0)" : : "r"(virt) : "memory");
    smp_tlb_shootdown((unsigned long long)virt);
}

void vmm_unmap_page(uint64_t virt) {
    uint64_t pml4_i = pml4_index(virt);
    if (!(pml4[pml4_i] & PTE_PRESENT)) return;

    uint64_t* pdpt = (uint64_t*)pte_addr(pml4[pml4_i]);
    uint64_t pdpt_i = pdpt_index(virt);
    if (!(pdpt[pdpt_i] & PTE_PRESENT)) return;

    uint64_t* pd = (uint64_t*)pte_addr(pdpt[pdpt_i]);
    uint64_t pd_i = pd_index(virt);
    if (!(pd[pd_i] & PTE_PRESENT)) return;

    uint64_t* pt = (uint64_t*)pte_addr(pd[pd_i]);
    uint64_t pt_i = pt_index(virt);

    pt[pt_i] = 0;

    __asm__ volatile("invlpg (%0)" : : "r"(virt) : "memory");
    smp_tlb_shootdown((unsigned long long)virt);
}

uint64_t vmm_virt_to_phys(uint64_t virt) {
    uint64_t pml4_i = pml4_index(virt);
    if (!(pml4[pml4_i] & PTE_PRESENT)) return 0;

    uint64_t* pdpt = (uint64_t*)pte_addr(pml4[pml4_i]);
    uint64_t pdpt_i = pdpt_index(virt);
    if (!(pdpt[pdpt_i] & PTE_PRESENT)) return 0;

    /* 1 GB Huge Page? */
    if (pdpt[pdpt_i] & PTE_HUGE) {
        return pte_addr(pdpt[pdpt_i]) + (virt & 0x3FFFFFFF);
    }

    uint64_t* pd = (uint64_t*)pte_addr(pdpt[pdpt_i]);
    uint64_t pd_i = pd_index(virt);
    if (!(pd[pd_i] & PTE_PRESENT)) return 0;

    /* 2 MB Huge Page? */
    if (pd[pd_i] & PTE_HUGE) {
        return pte_addr(pd[pd_i]) + (virt & 0x1FFFFF);
    }

    uint64_t* pt = (uint64_t*)pte_addr(pd[pd_i]);
    uint64_t pt_i = pt_index(virt);
    if (!(pt[pt_i] & PTE_PRESENT)) return 0;

    return pte_addr(pt[pt_i]) + (virt & 0xFFF);
}

/* Rohen Page-Table-Eintrag der untersten Ebene zurueckgeben, die fuer
 * "virt" tatsaechlich existiert — inklusive aller Flag-Bits (PRESENT,
 * NOCACHE, HUGE, ...). Fuer Diagnose ohne serielle Konsole: damit
 * koennen wir auf dem Boot-Screen direkt zeigen, ob z.B. eine BAR
 * wirklich als 4K-NOCACHE-Seite vorliegt oder noch in einer Huge
 * Page steckt. Gibt 0 zurueck, wenn nichts gemappt ist. */
uint64_t vmm_get_raw_pte(uint64_t virt) {
    uint64_t pml4_i = pml4_index(virt);
    if (!(pml4[pml4_i] & PTE_PRESENT)) return 0;

    uint64_t* pdpt = (uint64_t*)pte_addr(pml4[pml4_i]);
    uint64_t pdpt_i = pdpt_index(virt);
    if (!(pdpt[pdpt_i] & PTE_PRESENT)) return 0;
    if (pdpt[pdpt_i] & PTE_HUGE) return pdpt[pdpt_i];

    uint64_t* pd = (uint64_t*)pte_addr(pdpt[pdpt_i]);
    uint64_t pd_i = pd_index(virt);
    if (!(pd[pd_i] & PTE_PRESENT)) return 0;
    if (pd[pd_i] & PTE_HUGE) return pd[pd_i];

    uint64_t* pt = (uint64_t*)pte_addr(pd[pd_i]);
    uint64_t pt_i = pt_index(virt);
    return pt[pt_i];   /* 0, falls nicht PTE_PRESENT — vom Aufrufer zu pruefen */
}

void vmm_init(void) {
    /*
     * Phase 5.5: Der Bootloader hat bereits Page Tables erstellt:
     *   PML4[0]   = Identity Map (erste 4 GB, 2 MB Huge Pages)
     *   PML4[511] = Kernel Map (0xFFFFFFFF80000000 → kernel_phys)
     *
     * Wir übernehmen die existierenden Page Tables statt neue zu erstellen.
     * Einfach CR3 auslesen und damit arbeiten.
     */

    /* Aktuelle PML4 aus CR3 lesen */
    uint64_t cr3;
    __asm__ volatile("mov %%cr3, %0" : "=r"(cr3));
    pml4 = (uint64_t*)(cr3 & 0x000FFFFFFFFFF000ULL);

    /*
     * Die Bootloader-Page-Tables nutzen Huge Pages (2 MB).
     * vmm_map_page() nutzt normale 4K Pages.
     * Beide können koexistieren solange wir die Huge-Page-Bereiche
     * nicht überschreiben.
     *
     * Für zusätzliche Mappings (User-Space, Framebuffer etc.)
     * können wir vmm_map_page() normal nutzen.
     */
}

uint64_t* vmm_get_kernel_pml4(void) {
    return pml4;
}

/* RAM ueber 4 GB (17.10.2026). Der Bootloader bildet nur die ersten 4 GB ab (4 Page Directories unter PML4[0]). Hier bekommt jedes
 * weitere Gigabyte, das die PMM als RAM verwalten will (pmm_hoch_bereich), ein eigenes Page Directory mit 2-MB-Seiten
 * (identisch virt = phys, normal cachebar). Warum hier und nicht im Bootloader: der Kernel kennt die Speicherkarte schon, und die
 * Programm-Adressraeume (userspace.c) kopieren die PDPT-Eintraege erst beim Programmstart -- dieser Aufruf kommt vor jedem Programm.
 * Es wird NIE etwas ueberschrieben, was schon abgebildet ist, und nur freigegeben, was auch abgebildet wurde. */
uint64_t vmm_hohes_ram_abbilden(void) {
    if (!pml4 || !(pml4[0] & PTE_PRESENT) || (pml4[0] & PTE_HUGE)) return 0;
    uint64_t* pdpt = (uint64_t*)pte_addr(pml4[0]);
    uint64_t gesamt = 0;
    for (int i = 0; ; i++) {
        uint64_t s, e;
        if (!pmm_hoch_bereich(i, &s, &e)) break;
        uint64_t a = s;
        for (; a < e; a += 0x200000ULL) {
            uint64_t gi = a >> 30;
            if (gi >= 512) break;
            if (pdpt[gi] & PTE_PRESENT) {
                if (pdpt[gi] & PTE_HUGE) continue;            /* 1-GB-Seite: schon abgebildet */
            } else {
                uint64_t* neu = (uint64_t*)pmm_alloc_page();  /* unterhalb 4 GB, genullt */
                if (!neu) break;
                pdpt[gi] = (uint64_t)(uintptr_t)neu | PTE_WRITABLE | PTE_PRESENT;
            }
            uint64_t* pd = (uint64_t*)pte_addr(pdpt[gi]);
            uint64_t idx = (a >> 21) & 0x1FF;
            if (!(pd[idx] & PTE_PRESENT)) pd[idx] = a | PTE_WRITABLE | PTE_PRESENT | PTE_HUGE;
            else if (!(pd[idx] & PTE_HUGE)) break;            /* schon eine 4K-Tabelle (andere Nutzung): hier aufhoeren */
        }
        if (a > s) { pmm_hoch_seiten_freigeben(s, a); gesamt += a - s; }
    }
    VMM_CR3_NEU_LADEN();
    return gesamt;
}

/* Kernel-Zugriff aus einem Programmprozess auf Speicher oberhalb 4 GB (z.B. xHCI-Register einer BAR bei
 * 768 GB): Programmprozesse haben nur eine KOPIE der oberen Tabellenebenen von der Zeit ihres Starts
 * (userspace.c) - was der Kernel erst danach abbildet, fehlt dort. ACHTUNG: PML4-Eintrag 1 (512-1023 GB) gehoert
 * im Programm dem Benutzer-Heap (0x80_0000_0000) und darf nie durch den des Kernels ersetzt werden. Darum wird
 * nur EIN Eintrag der PDPT-Ebene nachgetragen (die darunterliegenden Tabellen bleiben mit dem Kernel geteilt;
 * userspace_destroy_address_space() gibt sie nicht frei). Rueckgabe 1 = etwas nachgetragen, Zugriff wiederholen. */
int vmm_kernel_abbildung_nachziehen(uint64_t addr) {
    if (addr < 0x100000000ULL || addr >= 0x0000800000000000ULL || !pml4) return 0;
    uint64_t cr3;
    __asm__ volatile("mov %%cr3, %0" : "=r"(cr3));
    uint64_t* cur = (uint64_t*)(uintptr_t)(cr3 & 0x000FFFFFFFFFF000ULL);
    if (!cur || cur == pml4) return 0;
    uint64_t i4 = (addr >> 39) & 0x1FF, i3 = (addr >> 30) & 0x1FF;
    if (!(pml4[i4] & 1) || (pml4[i4] & 0x80)) return 0;
    uint64_t* kp = (uint64_t*)(uintptr_t)(pml4[i4] & 0x000FFFFFFFFFF000ULL);
    if (!(cur[i4] & 1)) {
        uint64_t* neu = (uint64_t*)pmm_alloc_page();   /* eigene (leere) PDPT fuer diesen Bereich */
        if (!neu) return 0;
        cur[i4] = (uint64_t)(uintptr_t)neu | 7;
    }
    if (cur[i4] & 0x80) return 0;
    uint64_t* cp = (uint64_t*)(uintptr_t)(cur[i4] & 0x000FFFFFFFFFF000ULL);
    if (cp == kp) return 0;
    if (!(kp[i3] & 1) || (cp[i3] & 1)) return 0;
    cp[i3] = kp[i3];
    __asm__ volatile("invlpg (%0)" : : "r"(addr) : "memory");
    return 1;
}
