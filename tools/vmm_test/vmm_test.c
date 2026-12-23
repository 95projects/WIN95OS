/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Rechnertest (nicht im Kernel) fuer vmm_hohes_ram_abbilden(): Seitentabellen fuer RAM ueber 4 GB.
 * Bauen und starten, im Verzeichnis win95os/:
 *   gcc -w -std=gnu11 -DVMM_TEST -Ikernel -Iinclude -o /tmp/vmmtest tools/vmm_test/vmm_test.c kernel/vmm.c && /tmp/vmmtest
 * Die "physischen" Adressen der neuen Page Directories sind hier Zeiger des Rechners (die Tabellen werden ueber sie gelesen). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "vmm.h"

void vmm_test_pml4_setzen(uint64_t* p);
void smp_tlb_shootdown(unsigned long long a) { (void)a; }   /* SMP-Phase 2: im Rechnertest ohne weitere Kerne */
#define GB (1ULL << 30)
#define MB (1ULL << 20)
#define P 1ULL
#define W 2ULL
#define H 0x80ULL

static struct { uint64_t s, e; } g_ber[8]; static int g_ber_n = 0;
static struct { uint64_t s, e; } g_frei[8]; static int g_frei_n = 0;
static int g_pd_allokiert = 0, g_alloc_limit = 1000;
int pmm_hoch_bereich(int i, uint64_t* s, uint64_t* e) { if (i >= g_ber_n) return 0; *s = g_ber[i].s; *e = g_ber[i].e; return 1; }
void pmm_hoch_seiten_freigeben(uint64_t s, uint64_t e) { g_frei[g_frei_n].s = s; g_frei[g_frei_n].e = e; g_frei_n++; }
void* pmm_alloc_page(void) { if (g_pd_allokiert >= g_alloc_limit) return 0; g_pd_allokiert++; void* p; posix_memalign(&p, 4096, 4096); memset(p, 0, 4096); return p; }

static int fehler = 0;
#define PRUEFE(x) do { if (!(x)) { printf("  FEHLER Zeile %d: %s\n", __LINE__, #x); fehler++; } } while (0)

static uint64_t* tabelle(void) { void* p; posix_memalign(&p, 4096, 4096); memset(p, 0, 4096); return p; }

/* Tabellen wie vom Bootloader: PML4[0] -> PDPT, PDPT[0..3] -> je ein PD mit 512 x 2-MB-Seiten (identisch) */
static uint64_t* boot_tabellen(uint64_t** pdpt_out) {
    uint64_t* pml4 = tabelle(); uint64_t* pdpt = tabelle();
    pml4[0] = (uint64_t)pdpt | P | W;
    for (int gb = 0; gb < 4; gb++) {
        uint64_t* pd = tabelle(); pdpt[gb] = (uint64_t)pd | P | W;
        for (int mb = 0; mb < 512; mb++) pd[mb] = ((uint64_t)gb * GB + (uint64_t)mb * 2 * MB) | P | W | H;
    }
    *pdpt_out = pdpt; return pml4;
}
static uint64_t pd_eintrag(uint64_t* pdpt, uint64_t a) {
    uint64_t gi = a >> 30; if (!(pdpt[gi] & P)) return 0;
    return ((uint64_t*)(pdpt[gi] & 0x000FFFFFFFFFF000ULL))[(a >> 21) & 0x1FF];
}

int main(void) {
    uint64_t* pdpt; uint64_t* pml4 = boot_tabellen(&pdpt);
    vmm_test_pml4_setzen(pml4);
    uint64_t* alt_pd0 = (uint64_t*)(pdpt[0] & 0x000FFFFFFFFFF000ULL);

    printf("== 32 GB RAM: 4..36 GB, dazu ein kleiner Bereich bei 40 GB\n");
    g_ber[0].s = 4 * GB; g_ber[0].e = 36 * GB; g_ber[1].s = 40 * GB; g_ber[1].e = 40 * GB + 6 * MB; g_ber_n = 2;
    uint64_t r = vmm_hohes_ram_abbilden();
    PRUEFE(r == 32 * GB + 6 * MB);
    PRUEFE(g_frei_n == 2 && g_frei[0].s == 4 * GB && g_frei[0].e == 36 * GB && g_frei[1].s == 40 * GB && g_frei[1].e == 40 * GB + 6 * MB);
    PRUEFE(g_pd_allokiert == 33);                           /* 32 GB-Verzeichnisse + 1 bei 40 GB */
    for (uint64_t a = 4 * GB; a < 36 * GB; a += 2 * MB) {
        if (pd_eintrag(pdpt, a) != (a | P | W | H)) { PRUEFE(0); break; }
    }
    for (uint64_t a = 40 * GB; a < 40 * GB + 6 * MB; a += 2 * MB) PRUEFE(pd_eintrag(pdpt, a) == (a | P | W | H));
    PRUEFE(pd_eintrag(pdpt, 40 * GB + 6 * MB) == 0);          /* nichts ueber das Ende hinaus */
    PRUEFE(pd_eintrag(pdpt, 36 * GB) == 0);                   /* und nichts in der Luecke */
    PRUEFE((pdpt[0] & 0x000FFFFFFFFFF000ULL) == (uint64_t)alt_pd0);   /* die ersten 4 GB bleiben unveraendert */
    PRUEFE(pd_eintrag(pdpt, 3 * GB + 2 * MB) == ((3 * GB + 2 * MB) | P | W | H));
    PRUEFE(pml4[1] == 0);                                      /* PML4[1] (Benutzer-Heap der Programme) bleibt tabu */

    printf("== schon Abgebildetes wird nicht ueberschrieben / nicht freigegeben\n");
    uint64_t* pdpt2; uint64_t* pml4_2 = boot_tabellen(&pdpt2); vmm_test_pml4_setzen(pml4_2);
    uint64_t* pd8 = tabelle(); pdpt2[8] = (uint64_t)pd8 | P | W;
    pd8[5] = 0xABC000 | P | W | H;                             /* schon etwas anderes da (z.B. Framebuffer-Fenster) */
    uint64_t* pt = tabelle(); pd8[9] = (uint64_t)pt | P | W;   /* schon eine 4K-Tabelle (z.B. eine BAR) */
    g_ber[0].s = 8 * GB; g_ber[0].e = 8 * GB + 64 * MB; g_ber_n = 1; g_frei_n = 0;
    r = vmm_hohes_ram_abbilden();
    PRUEFE(pd8[5] == (0xABC000 | P | W | H));                  /* nicht ueberschrieben */
    PRUEFE(pd8[0] == (8 * GB | P | W | H));
    PRUEFE((pd8[9] & H) == 0 && (pd8[9] & 0x000FFFFFFFFFF000ULL) == (uint64_t)pt);   /* 4K-Tabelle unangetastet */
    PRUEFE(g_frei_n == 1 && g_frei[0].s == 8 * GB && g_frei[0].e == 8 * GB + 9 * 2 * MB);   /* frei nur bis VOR der 4K-Tabelle */
    PRUEFE(r == 9 * 2 * MB);

    printf("== kein Speicher fuer ein Page Directory: nur das Abgebildete wird freigegeben\n");
    uint64_t* pdpt3; uint64_t* pml4_3 = boot_tabellen(&pdpt3); vmm_test_pml4_setzen(pml4_3);
    g_pd_allokiert = 0; g_alloc_limit = 2; g_frei_n = 0;
    g_ber[0].s = 4 * GB; g_ber[0].e = 10 * GB; g_ber_n = 1;
    r = vmm_hohes_ram_abbilden();
    PRUEFE(r == 2 * GB && g_frei_n == 1 && g_frei[0].e == 6 * GB);
    PRUEFE(pd_eintrag(pdpt3, 6 * GB) == 0);

    printf("== ohne Tabellen / ohne Bereiche\n");
    vmm_test_pml4_setzen(0); PRUEFE(vmm_hohes_ram_abbilden() == 0);
    g_ber_n = 0; vmm_test_pml4_setzen(pml4); PRUEFE(vmm_hohes_ram_abbilden() == 0);

    printf(fehler ? "TESTS FEHLGESCHLAGEN (%d)\n" : "ALLE TESTS OK\n", fehler);
    return fehler ? 1 : 0;
}
