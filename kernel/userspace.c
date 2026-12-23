/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "userspace.h"
#include "pmm.h"
#include "vmm.h"
#include "string.h"
#include "heap.h"

/*
 * Per-Prozess-Adressräume
 *
 * Jeder Prozess bekommt ein eigenes PML4.
 * Die obere Hälfte (Kernel-Space) wird aus dem globalen PML4 kopiert,
 * die untere Hälfte (User-Space) ist pro Prozess individuell.
 *
 * Beim Context Switch: mov cr3, neues_pml4 → kompletter Adressraumwechsel.
 */

/* Globales Kernel-PML4 (wird in vmm_init erstellt) */
extern uint64_t* vmm_get_kernel_pml4(void);

static int nx_supported = 0;

/* ═══════════════════════════════════════════
 * NX-Bit Unterstützung
 * ═══════════════════════════════════════════ */

/* CPUID aufrufen */
static void cpuid(uint32_t func, uint32_t* eax, uint32_t* ebx,
                  uint32_t* ecx, uint32_t* edx) {
    __asm__ volatile("cpuid"
        : "=a"(*eax), "=b"(*ebx), "=c"(*ecx), "=d"(*edx)
        : "a"(func));
}

/* MSR lesen */
static uint64_t rdmsr(uint32_t msr) {
    uint32_t low, high;
    __asm__ volatile("rdmsr" : "=a"(low), "=d"(high) : "c"(msr));
    return ((uint64_t)high << 32) | low;
}

/* MSR schreiben */
static void wrmsr(uint32_t msr, uint64_t value) {
    uint32_t low = value & 0xFFFFFFFF;
    uint32_t high = value >> 32;
    __asm__ volatile("wrmsr" : : "c"(msr), "a"(low), "d"(high));
}

#define MSR_IA32_EFER 0xC0000080
#define EFER_NXE      (1ULL << 11)

int userspace_init_nx(void) {
    /* CPUID Extended Function 0x80000001, Bit 20 in EDX = NX Support */
    uint32_t eax, ebx, ecx, edx;
    cpuid(0x80000001, &eax, &ebx, &ecx, &edx);

    if (edx & (1 << 20)) {
        /* NX wird unterstützt — in EFER aktivieren */
        uint64_t efer = rdmsr(MSR_IA32_EFER);
        efer |= EFER_NXE;
        wrmsr(MSR_IA32_EFER, efer);
        nx_supported = 1;
        return 1;
    }

    nx_supported = 0;
    return 0;
}

/* ═══════════════════════════════════════════
 * Page-Table Hilfsfunktionen
 * ═══════════════════════════════════════════ */

static inline uint64_t pte_addr(uint64_t entry) {
    return entry & 0x000FFFFFFFFFF000ULL;
}

static inline uint64_t pml4_idx(uint64_t virt) { return (virt >> 39) & 0x1FF; }
static inline uint64_t pdpt_idx(uint64_t virt) { return (virt >> 30) & 0x1FF; }
static inline uint64_t pd_idx(uint64_t virt)   { return (virt >> 21) & 0x1FF; }
static inline uint64_t pt_idx(uint64_t virt)   { return (virt >> 12) & 0x1FF; }

#define PAGE_HUGE (1ULL << 7)   /* PS-Bit: 2-MB- statt 4-KB-Seiten */

/*
 * Tabelle holen oder anlegen.
 *
 * Zwei Fallstricke, die hier beruecksichtigt werden muessen:
 *
 * 1. Eine vorhandene 2-MB-Seite ist KEINE Tabelle. Der Bootloader
 *    legt die Identitaetsabbildung mit 2-MB-Seiten an (PS-Bit
 *    gesetzt). Wer diesen Eintrag als Tabellenzeiger behandelt,
 *    schreibt mitten in fremden Speicher. Solche Eintraege werden
 *    deshalb durch eine echte Tabelle ersetzt.
 *
 * 2. Eine vorhandene Tabelle ohne User-Bit taugt nicht fuer
 *    Userspace. Fehlt es irgendwo auf dem Weg, darf Ring 3 die
 *    Seite nicht anfassen — auch wenn das User-Bit ganz unten
 *    gesetzt ist. Deshalb wird es hier nachgetragen.
 */
#define PD_IDENTITAET (1ULL << 9)   /* frei verfuegbares Bit im Verzeichniseintrag: Tabelle stammt aus einer aufgeteilten Identitaetsseite */
static uint64_t* get_or_create_table(uint64_t* parent, uint64_t index, uint64_t flags, int pt_ebene) {
    if (parent[index] & PAGE_PRESENT) {

        /* 2-MB-Seite? Die muss weichen — hier soll eine Tabelle hin. */
        if (parent[index] & PAGE_HUGE) {
            uint64_t* table = (uint64_t*)pmm_alloc_page();
            if (!table) return 0;
            /* Eine aufgeteilte 2-MB-Seite behaelt fuer den Kernel ihre Identitaetsabbildung (ohne User-Bit): Der Kernel liegt mit Heap,
             * Seitentabellen und Pufferseiten in diesem Bereich und muss sie auch dann erreichen, wenn ein Programm Teile davon fuer sich belegt.
             * Eintraege ohne User-Bit gehoeren dem Kernel: sie zaehlen nicht als Programmseiten (virt_to_phys, klonen, freigeben, unmap). */
            if (pt_ebene) {
                uint64_t base = parent[index] & 0x000FFFFFFFE00000ULL;
                for (int i = 0; i < 512; i++) table[i] = (base + (uint64_t)i * PAGE_SIZE) | PAGE_PRESENT | PAGE_WRITABLE;
                parent[index] = (uint64_t)table | flags | PAGE_PRESENT | PD_IDENTITAET;
                return table;
            } else memset(table, 0, PAGE_SIZE);
            parent[index] = (uint64_t)table | flags | PAGE_PRESENT;
            return table;
        }

        /* User-Bit nachtragen, falls es fehlt */
        if ((flags & PAGE_USER) && !(parent[index] & PAGE_USER)) {
            parent[index] |= PAGE_USER;
        }

        return (uint64_t*)pte_addr(parent[index]);
    }

    uint64_t* table = (uint64_t*)pmm_alloc_page();
    if (!table) return 0;
    memset(table, 0, PAGE_SIZE);

    parent[index] = (uint64_t)table | flags | PAGE_PRESENT;
    return table;
}

/* ═══════════════════════════════════════════
 * Adressraum-Verwaltung
 * ═══════════════════════════════════════════ */

uint64_t* userspace_create_address_space(void) {
    /* Neues PML4 allokieren */
    uint64_t* new_pml4 = (uint64_t*)pmm_alloc_page();
    if (!new_pml4) return 0;
    memset(new_pml4, 0, PAGE_SIZE);

    /*
     * Kernel-Space kopieren (obere Hälfte: PML4-Einträge 256-511).
     * Wir kopieren nur die PML4-Einträge, nicht die darunter liegenden
     * Tabellen — die werden geteilt. Dadurch sieht jeder Prozess
     * denselben Kernel-Speicher.
     */
    uint64_t* kernel_pml4 = vmm_get_kernel_pml4();
    if (kernel_pml4) {
        for (int i = 256; i < 512; i++) {
            new_pml4[i] = kernel_pml4[i];
        }
    }

    /*
     * Die unteren 4 GB (Identitaetsabbildung) werden gebraucht:
     * Dort liegen Kernel-Heap, Task-Stacks und der Framebuffer.
     *
     * ABER: Der Eintrag darf NICHT einfach uebernommen werden.
     * Frueher stand hier "new_pml4[0] = kernel_pml4[0]" — damit
     * teilte sich jedes Programm die Seitentabellen des Kernels.
     * Zwei Folgen:
     *
     *   - Beim Einhaengen einer Programmseite wurden die Tabellen
     *     des Kernels veraendert. Alle Prozesse und der Kernel
     *     selbst waren davon betroffen.
     *   - Den Kernel-Tabellen fehlt das User-Bit. Ring 3 durfte
     *     den eigenen Code nicht ausfuehren — Schutzverletzung
     *     beim ersten Befehl.
     *
     * Deshalb bekommt jeder Prozess eigene Tabellen fuer diesen
     * Bereich. Die Eintraege werden kopiert, die Tabellen selbst
     * sind privat. Aendert ein Prozess etwas, bleibt es bei ihm.
     */
    if (kernel_pml4 && (kernel_pml4[0] & PAGE_PRESENT)) {
        uint64_t* kernel_pdpt = (uint64_t*)pte_addr(kernel_pml4[0]);

        uint64_t* neu_pdpt = (uint64_t*)pmm_alloc_page();
        if (!neu_pdpt) {
            pmm_free_page(new_pml4);
            return 0;
        }

        /* Eintraege uebernehmen — die 1-GB-Bereiche bleiben
         * zunaechst dieselben wie beim Kernel. */
        for (int i = 0; i < 512; i++) {
            neu_pdpt[i] = kernel_pdpt[i];
        }

        /* Der erste 1-GB-Bereich enthaelt den Programmcode
         * (ueblicherweise ab 0x400000). Dafuer braucht es eine
         * eigene Seitenverzeichnis-Tabelle, sonst landen die
         * Aenderungen wieder beim Kernel. */
        if (kernel_pdpt[0] & PAGE_PRESENT) {
            uint64_t* kernel_pd = (uint64_t*)pte_addr(kernel_pdpt[0]);

            uint64_t* neu_pd = (uint64_t*)pmm_alloc_page();
            if (!neu_pd) {
                pmm_free_page(neu_pdpt);
                pmm_free_page(new_pml4);
                return 0;
            }

            for (int i = 0; i < 512; i++) {
                neu_pd[i] = kernel_pd[i];
            }

            neu_pdpt[0] = (uint64_t)neu_pd | PAGE_PRESENT
                          | PAGE_WRITABLE | PAGE_USER;
        }

        /* Auch die 1-GB-Bereiche 1..3 (1-4 GB) bekommen eigene Seitenverzeichnisse: 32-Bit-Linux-Programme liegen dort, und sonst wuerden
         * ihre Seiten in die gemeinsamen Kernel-Tabellen geschrieben (alle Prozesse saehen sie). Bei Speichermangel bleibt der Bereich geteilt. */
        for (int j = 1; j < 4; j++) {
            if (!(kernel_pdpt[j] & PAGE_PRESENT) || (kernel_pdpt[j] & PAGE_HUGE)) continue;
            uint64_t* kpd = (uint64_t*)pte_addr(kernel_pdpt[j]);
            uint64_t* npd = (uint64_t*)pmm_alloc_page();
            if (!npd) continue;
            for (int i = 0; i < 512; i++) npd[i] = kpd[i];
            neu_pdpt[j] = (uint64_t)npd | PAGE_PRESENT | PAGE_WRITABLE | PAGE_USER;
        }

        new_pml4[0] = (uint64_t)neu_pdpt | PAGE_PRESENT
                      | PAGE_WRITABLE | PAGE_USER;
    }

    return new_pml4;
}

/*
 * Adressraum eines beendeten Programms freigeben.
 *
 * Frueher wurde das nie aufgerufen (Speicherleck: pro Programmstart
 * blieben Code, Daten, 64-KB-Stack und Seitentabellen belegt) und die
 * Funktion selbst liess den Eintrag 0 komplett aus. Programmcode liegt
 * aber genau dort (0x400000), also gehoerte er nie zurueck.
 *
 * Eintrag 0 ist ein Mischgebilde (siehe userspace_create_address_space):
 * PDPT und das erste PD sind privat, alles andere zeigt noch auf die
 * Tabellen des Kernels. Privat ist nur, was von den Kernel-Tabellen
 * abweicht — verglichen wird die ADRESSE (die Flags aendern sich, wenn
 * das User-Bit nachgetragen wurde). Was dem Kernel gehoert, wird nie
 * angefasst: im Zweifel lieber ein Leck als ein kaputter Kernel.
 */

/* Gemeinsam genutzte Nur-Lese-Seiten beim fork (Stand Dez 2026): Programmtext/Konstanten werden nicht mehr kopiert (spart bei grossen Eltern
 * wie Chromium/Electron Hunderte MB und Sekunden). ro_zaehler[Seitennummer] = Zahl der ZUSAETZLICHEN Besitzer; frei wird erst der letzte.
 * Wird eine geteilte Seite beschreibbar (mprotect), bekommt dieser Adressraum vorher seine eigene Kopie. */
static uint8_t* ro_zaehler; static uint64_t ro_n;
static uint8_t* ro_tab(void) {
    if (!ro_zaehler) { uint64_t n = pmm_total_pages(); uint8_t* t = kmalloc(n); if (!t) return 0; memset(t, 0, n); ro_n = n; ro_zaehler = t; }
    return ro_zaehler;
}
int userspace_seite_teilen(uint64_t phys) {   /* einen weiteren Besitzer eintragen (0 = nicht moeglich) */
    uint64_t idx = phys >> 12;
    if (!ro_tab() || idx >= ro_n || ro_zaehler[idx] >= 250) return 0;
    ro_zaehler[idx]++; return 1;
}
static int ro_freigeben_erlaubt(uint64_t phys) {   /* 1 = Seite wirklich freigeben */
    uint64_t idx = phys >> 12;
    if (ro_zaehler && idx < ro_n && ro_zaehler[idx] > 0) { ro_zaehler[idx]--; return 0; }
    return 1;
}
void userspace_destroy_address_space(uint64_t* pml4) {
    if (!pml4) return;

    uint64_t* kpml4 = vmm_get_kernel_pml4();

    for (int i = 0; i < 256; i++) {
        if (!(pml4[i] & PAGE_PRESENT)) continue;
        if (pml4[i] & PAGE_HUGE) continue;
        uint64_t* pdpt = (uint64_t*)pte_addr(pml4[i]);
        /* Kernel-PDPT zu diesem PML4-Eintrag (fuer i == 0 die Kopie-Quelle, sonst ggf. der vom Kernel nachgezogene
         * Bereich, siehe vmm_kernel_abbildung_nachziehen): was dem Kernel gehoert, wird nie freigegeben. */
        uint64_t* kpdpt = 0;
        if (kpml4 && (kpml4[i] & PAGE_PRESENT) && !(kpml4[i] & PAGE_HUGE))
            kpdpt = (uint64_t*)pte_addr(kpml4[i]);
        if (pdpt == kpdpt) continue;                /* gehoert dem Kernel */

        for (int j = 0; j < 512; j++) {
            if (!(pdpt[j] & PAGE_PRESENT)) continue;
            if (pdpt[j] & PAGE_HUGE) continue;      /* 1-GB-Seite: nie frei */

            uint64_t* pd = (uint64_t*)pte_addr(pdpt[j]);
            uint64_t* kpd = 0;
            if (kpdpt && (kpdpt[j] & PAGE_PRESENT)
                && !(kpdpt[j] & PAGE_HUGE))
                kpd = (uint64_t*)pte_addr(kpdpt[j]);
            if (kpd == pd) continue;                /* vom Kernel geteilt */

            for (int k = 0; k < 512; k++) {
                if (!(pd[k] & PAGE_PRESENT)) continue;
                if (pd[k] & PAGE_HUGE) continue;    /* 2-MB-Seite: nie frei */
                if (kpd && pte_addr(kpd[k]) == pte_addr(pd[k])) continue;

                uint64_t* pt = (uint64_t*)pte_addr(pd[k]);
                for (int l = 0; l < 512; l++) {
                    if ((pt[l] & PAGE_PRESENT) && (pt[l] & PAGE_USER) && !(pt[l] & PAGE_GEMEINSAM) && ro_freigeben_erlaubt(pte_addr(pt[l])))
                        pmm_free_page((void*)pte_addr(pt[l]));
                }
                pmm_free_page(pt);
            }
            pmm_free_page(pd);
        }
        pmm_free_page(pdpt);
    }

    pmm_free_page(pml4);
}

void userspace_map_page(uint64_t* pml4, uint64_t virt, uint64_t phys, uint64_t flags) {
    uint64_t table_flags = PAGE_PRESENT | PAGE_WRITABLE | PAGE_USER;

    uint64_t* pdpt = get_or_create_table(pml4, pml4_idx(virt), table_flags, 0);
    if (!pdpt) return;

    uint64_t* pd = get_or_create_table(pdpt, pdpt_idx(virt), table_flags, 0);
    if (!pd) return;

    uint64_t* pt = get_or_create_table(pd, pd_idx(virt), table_flags, 1);
    if (!pt) return;

    uint64_t entry = (phys & 0x000FFFFFFFFFF000ULL) | flags | PAGE_PRESENT;

    /* NX-Bit setzen wenn unterstützt und gewünscht */
    if (nx_supported && (flags & PAGE_NX)) {
        entry |= PAGE_NX;
    }

    pt[pt_idx(virt)] = entry;
}

void userspace_map_range(uint64_t* pml4, uint64_t virt_start,
                         uint64_t phys_start, uint64_t size, uint64_t flags) {
    uint64_t pages = (size + PAGE_SIZE - 1) / PAGE_SIZE;
    for (uint64_t i = 0; i < pages; i++) {
        userspace_map_page(pml4, virt_start + i * PAGE_SIZE,
                           phys_start + i * PAGE_SIZE, flags);
    }
}

void userspace_unmap_page(uint64_t* pml4, uint64_t virt) {
    if (!(pml4[pml4_idx(virt)] & PAGE_PRESENT)) return;
    uint64_t* pdpt = (uint64_t*)pte_addr(pml4[pml4_idx(virt)]);

    if (!(pdpt[pdpt_idx(virt)] & PAGE_PRESENT)) return;
    uint64_t* pd = (uint64_t*)pte_addr(pdpt[pdpt_idx(virt)]);

    if (!(pd[pd_idx(virt)] & PAGE_PRESENT)) return;
    uint64_t* pt = (uint64_t*)pte_addr(pd[pd_idx(virt)]);

    uint64_t pte = pt[pt_idx(virt)];
    if ((pte & PAGE_PRESENT) && (pte & PAGE_USER)) {
        if (!(pte & PAGE_GEMEINSAM) && ro_freigeben_erlaubt(pte_addr(pte))) pmm_free_page((void*)pte_addr(pte));
        /* im Identitaetsbereich (aufgeteilte 2-MB-Seite) bleibt dem Kernel seine Abbildung */
        pt[pt_idx(virt)] = (pd[pd_idx(virt)] & PD_IDENTITAET) ? ((virt & ~0xFFFULL) | PAGE_PRESENT | PAGE_WRITABLE) : 0;

        /* TLB invalidieren */
        __asm__ volatile("invlpg (%0)" : : "r"(virt) : "memory");
    }
}

void userspace_setup_stack(uint64_t* pml4) {
    /* Stack-Pages allokieren und mappen */
    uint64_t stack_pages = USER_STACK_SIZE / PAGE_SIZE;
    uint64_t stack_bottom = USER_STACK_TOP - USER_STACK_SIZE;

    for (uint64_t i = 0; i < stack_pages; i++) {
        uint64_t phys = (uint64_t)pmm_alloc_page();
        if (!phys) return;

        /* Frische Seiten nullen — sonst startet das Programm mit
         * dem Datenmuell des vorigen Besitzers auf dem Stack. */
        memset((void*)phys, 0, PAGE_SIZE);

        /* Stack: schreibbar, User-Zugriff, NICHT ausführbar */
        uint64_t flags = PAGE_WRITABLE | PAGE_USER;
        if (nx_supported) flags |= PAGE_NX;

        userspace_map_page(pml4, stack_bottom + i * PAGE_SIZE, phys, flags);
    }

    /* Guard Page: NICHT gemappt → Page Fault bei Stack Overflow */
    /* USER_STACK_GUARD bleibt einfach unmapped — nichts zu tun */
}

int userspace_is_user_address(uint64_t addr) {
    /* Canonical User-Space: oberstes Bit muss 0 sein */
    return (addr < 0x0000800000000000ULL);
}

int userspace_validate_pointer(uint64_t* pml4, uint64_t addr, uint64_t size, int write) {
    if (!userspace_is_user_address(addr)) return 0;
    if (!userspace_is_user_address(addr + size - 1)) return 0;

    /* Prüfen ob alle Seiten gemappt sind */
    uint64_t start_page = addr & ~0xFFFULL;
    uint64_t end_page = (addr + size - 1) & ~0xFFFULL;

    for (uint64_t page = start_page; page <= end_page; page += PAGE_SIZE) {
        /* PML4 durchlaufen */
        if (!(pml4[pml4_idx(page)] & PAGE_PRESENT)) return 0;
        uint64_t* pdpt = (uint64_t*)pte_addr(pml4[pml4_idx(page)]);

        if (!(pdpt[pdpt_idx(page)] & PAGE_PRESENT)) return 0;
        uint64_t* pd = (uint64_t*)pte_addr(pdpt[pdpt_idx(page)]);

        if (!(pd[pd_idx(page)] & PAGE_PRESENT)) return 0;
        uint64_t* pt = (uint64_t*)pte_addr(pd[pd_idx(page)]);

        uint64_t pte = pt[pt_idx(page)];
        if (!(pte & PAGE_PRESENT)) return 0;
        if (!(pte & PAGE_USER)) return 0;
        if (write && !(pte & PAGE_WRITABLE)) return 0;
    }

    return 1;
}

/* ═══════════════════════════════════════════
 * User-Heap fuer grosse Puffer (SYS_ALLOC)
 * ═══════════════════════════════════════════
 *
 * Liegt bei 512 GB (PML4-Eintrag 1): voellig getrennt von der
 * Identitaetsabbildung, den Programmseiten und dem Stack. Die Seiten
 * stammen aus dem Bereich ab 16 MB (wie die Fensterpuffer) und gehoeren
 * dem Prozess; userspace_destroy_address_space() gibt sie beim Beenden
 * mit frei (alle privaten Tabellen ab Eintrag 1 werden samt Seiten
 * abgeraeumt). Gewachsen wird nur nach oben (Bump).
 */
#define UHEAP_BASE   0x0000008000000000ULL
#define UHEAP_MAX_PAGES 4194304        /* 16 GB pro Programm (VM-Gast-RAM bis 8 GB + Loch); belegt wird nur, was angefordert wird */

static int uheap_seite_da(uint64_t* pml4, uint64_t virt) {
    if (!(pml4[pml4_idx(virt)] & PAGE_PRESENT)) return 0;
    uint64_t* pdpt = (uint64_t*)pte_addr(pml4[pml4_idx(virt)]);
    if (!(pdpt[pdpt_idx(virt)] & PAGE_PRESENT)) return 0;
    uint64_t* pd = (uint64_t*)pte_addr(pdpt[pdpt_idx(virt)]);
    if (!(pd[pd_idx(virt)] & PAGE_PRESENT)) return 0;
    uint64_t* pt = (uint64_t*)pte_addr(pd[pd_idx(virt)]);
    return (pt[pt_idx(virt)] & PAGE_PRESENT) != 0;
}

/* Physische Adresse der Seite, die 'virt' im Adressraum 'pml4' abbildet; 0 = nicht abgebildet.
 * (Fuer die Hardware-Virtualisierung: Gast-RAM liegt im Benutzer-Heap des Programms.) */
/* Vollstaendiger Seitentabelleneintrag einer Benutzerseite (0 = nicht abgebildet) - fuer VirtualQuery */
uint64_t userspace_pte_lesen(uint64_t* pml4, uint64_t virt) {
    if (!pml4 || !(pml4[pml4_idx(virt)] & PAGE_PRESENT)) return 0;
    uint64_t* pdpt = (uint64_t*)pte_addr(pml4[pml4_idx(virt)]);
    if (!(pdpt[pdpt_idx(virt)] & PAGE_PRESENT)) return 0;
    uint64_t* pd = (uint64_t*)pte_addr(pdpt[pdpt_idx(virt)]);
    if (!(pd[pd_idx(virt)] & PAGE_PRESENT)) return 0;
    uint64_t* pt = (uint64_t*)pte_addr(pd[pd_idx(virt)]);
    uint64_t e = pt[pt_idx(virt)];
    return ((e & PAGE_PRESENT) && (e & PAGE_USER)) ? e : 0;
}
uint64_t userspace_virt_to_phys(uint64_t* pml4, uint64_t virt) {
    if (!pml4 || !(pml4[pml4_idx(virt)] & PAGE_PRESENT)) return 0;
    uint64_t* pdpt = (uint64_t*)pte_addr(pml4[pml4_idx(virt)]);
    if (!(pdpt[pdpt_idx(virt)] & PAGE_PRESENT)) return 0;
    uint64_t* pd = (uint64_t*)pte_addr(pdpt[pdpt_idx(virt)]);
    if (!(pd[pd_idx(virt)] & PAGE_PRESENT)) return 0;
    uint64_t* pt = (uint64_t*)pte_addr(pd[pd_idx(virt)]);
    if (!(pt[pt_idx(virt)] & PAGE_PRESENT) || !(pt[pt_idx(virt)] & PAGE_USER)) return 0;
    return pte_addr(pt[pt_idx(virt)]);
}

/* Liefert die Startadresse von 'pages' frischen, genullten Seiten
 * (zusammenhaengend virtuell) oder 0. */
uint64_t userspace_heap_alloc(uint64_t* pml4, uint64_t pages) {
    if (!pml4 || pages == 0 || pages > UHEAP_MAX_PAGES) return 0;
    /* belegt = Zahl der zusammenhaengend belegten Seiten ab der Basis (die belegten bilden immer ein Anfangsstueck):
     * Halbierungssuche statt Durchzaehlen, bei Millionen Seiten sonst spuerbar langsam */
    uint64_t belegt = 0;
    if (uheap_seite_da(pml4, UHEAP_BASE)) {
        uint64_t lo = 1, hi = UHEAP_MAX_PAGES;                    /* lo: belegt; hi: Obergrenze (UHEAP_MAX_PAGES = alles belegt) */
        while (lo < hi) {
            uint64_t mitte = lo + (hi - lo) / 2;
            if (uheap_seite_da(pml4, UHEAP_BASE + mitte * PAGE_SIZE)) lo = mitte + 1; else hi = mitte;
        }
        belegt = lo;
    }
    if (belegt + pages > UHEAP_MAX_PAGES) return 0;

    uint64_t start = UHEAP_BASE + belegt * PAGE_SIZE;
    uint64_t flags = PAGE_WRITABLE | PAGE_USER;
    if (nx_supported) flags |= PAGE_NX;
    for (uint64_t i = 0; i < pages; i++) {
        void* phys = pmm_alloc_page_hoch(0x1000000);   /* Programmspeicher: bevorzugt oberhalb von 4 GB (siehe pmm.c), Rueckfall wie bisher */
        if (!phys) {
            for (uint64_t j = 0; j < i; j++)
                userspace_unmap_page(pml4, start + j * PAGE_SIZE);
            return 0;
        }
        /* (pmm_alloc_pages_ab liefert die Seite bereits genullt.) */
        userspace_map_page(pml4, start + i * PAGE_SIZE, (uint64_t)phys, flags);
    }
    return start;
}

/* Zugriffsrechte einer bereits abgebildeten Seite aendern (Linux mprotect). 0 = ok, -1 = Seite fehlt. */
int userspace_protect_page(uint64_t* pml4, uint64_t virt, uint64_t flags) {
    if (!pml4 || !(pml4[pml4_idx(virt)] & PAGE_PRESENT)) return -1;
    uint64_t* pdpt = (uint64_t*)pte_addr(pml4[pml4_idx(virt)]);
    if (!(pdpt[pdpt_idx(virt)] & PAGE_PRESENT)) return -1;
    uint64_t* pd = (uint64_t*)pte_addr(pdpt[pdpt_idx(virt)]);
    if (!(pd[pd_idx(virt)] & PAGE_PRESENT)) return -1;
    uint64_t* pt = (uint64_t*)pte_addr(pd[pd_idx(virt)]);
    uint64_t e = pt[pt_idx(virt)];
    if (!(e & PAGE_PRESENT)) return -1;
    if ((flags & PAGE_WRITABLE) && !(e & PAGE_WRITABLE) && !(e & PAGE_GEMEINSAM) && ro_zaehler) {   /* geteilte Seite wird beschreibbar: eigene Kopie */
        uint64_t idx = pte_addr(e) >> 12;
        if (idx < ro_n && ro_zaehler[idx] > 0) {
            uint64_t np = (uint64_t)pmm_alloc_page(); if (!np) return -1;
            memcpy((void*)np, (void*)pte_addr(e), PAGE_SIZE); ro_zaehler[idx]--;
            e = (e & ~0x000FFFFFFFFFF000ULL) | (np & 0x000FFFFFFFFFF000ULL);
        }
    }
    e = (e & 0x000FFFFFFFFFF000ULL) | flags | PAGE_PRESENT | (e & PAGE_GEMEINSAM);
    if (!(nx_supported && (flags & PAGE_NX))) e &= ~PAGE_NX;
    pt[pt_idx(virt)] = e;
    __asm__ volatile("invlpg (%0)" : : "r"(virt) : "memory");
    return 0;
}

/* Adressraum kopieren (fork): alle Benutzerseiten werden eins zu eins kopiert (kein Copy-on-Write). NULL bei Speichermangel. */
uint64_t* userspace_klonen(uint64_t* src) {
    uint64_t* dst = userspace_create_address_space();
    if (!dst) return 0;
    uint64_t* kpml4 = vmm_get_kernel_pml4();
    for (int i = 0; i < 256; i++) {
        if (!(src[i] & PAGE_PRESENT) || (src[i] & PAGE_HUGE)) continue;
        uint64_t* pdpt = (uint64_t*)pte_addr(src[i]);
        uint64_t* kpdpt = 0;
        if (kpml4 && (kpml4[i] & PAGE_PRESENT) && !(kpml4[i] & PAGE_HUGE)) kpdpt = (uint64_t*)pte_addr(kpml4[i]);
        for (int j = 0; j < 512; j++) {
            if (!(pdpt[j] & PAGE_PRESENT) || (pdpt[j] & PAGE_HUGE)) continue;
            uint64_t* pd = (uint64_t*)pte_addr(pdpt[j]);
            uint64_t* kpd = 0;
            if (kpdpt && (kpdpt[j] & PAGE_PRESENT) && !(kpdpt[j] & PAGE_HUGE)) kpd = (uint64_t*)pte_addr(kpdpt[j]);
            if (kpd == pd) continue;
            for (int k = 0; k < 512; k++) {
                if (!(pd[k] & PAGE_PRESENT) || (pd[k] & PAGE_HUGE)) continue;
                if (kpd && pte_addr(kpd[k]) == pte_addr(pd[k])) continue;
                uint64_t* pt = (uint64_t*)pte_addr(pd[k]);
                for (int l = 0; l < 512; l++) {
                    uint64_t e = pt[l];
                    if (!(e & PAGE_PRESENT) || !(e & PAGE_USER)) continue;
                    uint64_t virt = ((uint64_t)i << 39) | ((uint64_t)j << 30) | ((uint64_t)k << 21) | ((uint64_t)l << 12);
                    if (e & PAGE_GEMEINSAM) {   /* gemeinsamer Speicher: dieselbe Seite */
                        userspace_map_page(dst, virt, pte_addr(e), (e & (PAGE_USER | PAGE_WRITABLE | PAGE_GEMEINSAM)) | (e & PAGE_NX));
                        continue;
                    }
                    if (!(e & PAGE_WRITABLE) && ro_tab()) {   /* Nur-Lese-Seite: gemeinsam nutzen statt kopieren */
                        uint64_t idx = pte_addr(e) >> 12;
                        if (idx < ro_n && ro_zaehler[idx] < 250) {
                            ro_zaehler[idx]++;
                            userspace_map_page(dst, virt, pte_addr(e), (e & PAGE_USER) | (e & PAGE_NX));
                            continue;
                        }
                    }
                    uint64_t ph = (uint64_t)pmm_alloc_page();
                    if (!ph) { userspace_destroy_address_space(dst); return 0; }
                    memcpy((void*)ph, (void*)pte_addr(e), PAGE_SIZE);
                    userspace_map_page(dst, virt, ph, (e & (PAGE_USER | PAGE_WRITABLE)) | (e & PAGE_NX));
                }
            }
        }
    }
    return dst;
}
