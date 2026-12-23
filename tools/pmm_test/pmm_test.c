/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Rechnertest (nicht im Kernel) fuer pmm.c: RAM-Obergrenze 64 GB, Platz der Bitmap, Hochbereiche, Allokator-Regeln.
 * Bauen und starten, im Verzeichnis win95os/:
 *   gcc -w -std=gnu11 -O1 -Ikernel -Iinclude -include tools/pmm_test/pmm_test.h '-DPMM_PHYS_ZEIGER(a)=pmm_test_phys(a)' -o /tmp/pmmtest tools/pmm_test/pmm_test.c kernel/pmm.c && /tmp/pmmtest
 * Erwartet: "ALLE TESTS OK". Der "physische Speicher" ist eine 256-MB-Arena; Adressen darueber zeigen auf eine Wegwerfseite. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "pmm.h"

#define ARENA (256ULL << 20)
static uint8_t* g_arena; static uint8_t g_scratch[4096];
void* pmm_test_phys(uint64_t a) { return a < ARENA ? (void*)(g_arena + a) : (void*)g_scratch; }

/* Stubs fuer den Kernel */
void console_printf(const char* f, ...) { (void)f; }

static struct boot_info* neue_info(int modus) {
    struct boot_info* b = calloc(1, sizeof *b);
    b->magic = BOOT_MAGIC; b->boot_modus = modus; return b;
}
static void eintrag(struct boot_info* b, uint64_t start, uint64_t bytes, uint32_t typ) {
    b->memory_map[b->memory_map_count].physical_start = start;
    b->memory_map[b->memory_map_count].num_pages = bytes / 4096;
    b->memory_map[b->memory_map_count].type = typ; b->memory_map_count++;
}
#define GB (1ULL << 30)
#define MB (1ULL << 20)
static int fehler = 0;
#define PRUEFE(x) do { if (!(x)) { printf("  FEHLER Zeile %d: %s\n", __LINE__, #x); fehler++; } } while (0)

/* Speicherkarte wie ein AM5-Board mit 32 GB: unterer RAM mit Loader-Bloecken, MMIO-Loch, RAM ab 4 GB bis 34 GB, hohes MMIO */
static struct boot_info* karte_32gb(int modus, int mit_fenster) {
    struct boot_info* b = neue_info(modus);
    eintrag(b, 0x0,          0xA0000,        7);
    eintrag(b, 0x100000,     0x700000,       7);    /* 1..8 MB */
    eintrag(b, 0x800000,     0x100000,       2);    /* Loader-Daten (Seitentabellen) */
    eintrag(b, 0x900000,     0x70000000,     7);    /* bis ca. 1,8 GB */
    eintrag(b, 0x70900000,   0x200000,       4);    /* Boot-Services-Daten */
    eintrag(b, 0x70B00000,   0x6F000000,     7);    /* bis ca. 3,7 GB */
    eintrag(b, 0xDF000000,   0x1000000,      11);   /* MMIO */
    eintrag(b, 0x100000000,  0x800000000,    7);    /* 4..36 GB (32 GB RAM) */
    if (mit_fenster) eintrag(b, 0x10000000000, 0x10000000000, 7);  /* Firmware-Fenster: 1 TB "Conventional" ab 1 TB */
    eintrag(b, 0xF800000000, 0x8000000,      11);   /* Framebuffer/BAR */
    return b;
}

static void test_32gb(void) {
    printf("== 32-GB-Board\n");
    g_arena = calloc(1, ARENA);
    struct boot_info* b = karte_32gb(0, 1);
    uint64_t platz = 0;
    PRUEFE(pmm_bitmap_platz_suchen(b, 1 << 20, 0x7E000000, 0x7E800000, &platz));
    PRUEFE(platz >= 0x1000000 && platz < 4 * GB);
    struct pmm_bereich h[64];
    int n = pmm_hoch_bereiche_bilden(b, 64 * GB, h, 64);
    printf("  Hochbereiche: %d, [0x%llx .. 0x%llx)\n", n, (unsigned long long)h[0].start, (unsigned long long)h[0].ende);
    PRUEFE(n == 1);
    PRUEFE(h[0].start == 4 * GB);
    PRUEFE(h[0].ende == 36 * GB);                       /* Fenster ab 1 TB ist durch die 64-GB-Obergrenze draussen */
    PRUEFE((h[0].start & 0x1FFFFF) == 0 && (h[0].ende & 0x1FFFFF) == 0);

    pmm_init(b, 0x7E000000, 0x7E800000);
    uint64_t total = pmm_total_pages(), frei_vorher = pmm_free_pages();
    printf("  total %llu MB, frei vor Freigabe %llu MB\n", (unsigned long long)(total * 4 / 1024), (unsigned long long)(frei_vorher * 4 / 1024));
    PRUEFE(total * 4096 == 36 * GB);                    /* das 1-TB-Fenster zaehlt nicht mit */
    PRUEFE(pmm_ram_pages() < total);                    /* echtes RAM: ohne das MMIO-Loch unter 4 GB */
    PRUEFE(pmm_ram_pages() * 4096 > 35 * GB);
    PRUEFE(frei_vorher * 4096 < 4 * GB);                /* noch nichts oberhalb 4 GB frei */

    /* normaler Allokator: nie ueber 4 GB, auch wenn man viel holt */
    for (int i = 0; i < 1000; i++) { uint64_t p = (uint64_t)pmm_alloc_page(); PRUEFE(p != 0 && p < 4 * GB); if (fehler) break; }
    /* vor der Freigabe liefert pmm_alloc_page_hoch den Rueckfall unter 4 GB */
    uint64_t r = (uint64_t)pmm_alloc_page_hoch(0x1000000);
    PRUEFE(r >= 0x1000000 && r < 4 * GB);

    pmm_hoch_seiten_freigeben(h[0].start, h[0].ende);
    uint64_t frei_nachher = pmm_free_pages();
    PRUEFE(frei_nachher - frei_vorher >= (32 * GB / 4096) - 1100);   /* minus die 1001 unten geholten Seiten */
    uint64_t p1 = (uint64_t)pmm_alloc_page_hoch(0x1000000), p2 = (uint64_t)pmm_alloc_page_hoch(0x1000000);
    PRUEFE(p1 >= 4 * GB && p1 < 36 * GB && p2 == p1 + 4096);
    PRUEFE(g_scratch[0] == 0 && g_scratch[4095] == 0);
    /* normaler Allokator bleibt unten */
    for (int i = 0; i < 2000; i++) { uint64_t p = (uint64_t)pmm_alloc_page(); PRUEFE(p != 0 && p < 4 * GB); if (fehler) break; }
    uint64_t seiten4 = (uint64_t)pmm_alloc_pages_ab(4, 0x1000000);
    PRUEFE(seiten4 != 0 && seiten4 < 4 * GB);
    /* Freigeben setzt den Hinweis zurueck: die freigegebene Hochseite kommt wieder */
    pmm_free_page((void*)p1);
    uint64_t p3 = (uint64_t)pmm_alloc_page_hoch(0x1000000);
    PRUEFE(p3 == p1);
    /* Hochbereich leerraeumen: danach Rueckfall nach unten */
    uint64_t hoch_frei = pmm_free_pages();
    for (uint64_t i = 0; i < 100000; i++) { uint64_t p = (uint64_t)pmm_alloc_page_hoch(0x1000000); PRUEFE(p != 0); }
    PRUEFE(pmm_free_pages() == hoch_frei - 100000);
    free(g_arena); free(b);
}

static void test_abgesichert(void) {
    printf("== Abgesicherter Modus (boot_modus 1): wie frueher nur bis 3,5 GB\n");
    g_arena = calloc(1, ARENA);
    struct boot_info* b = karte_32gb(1, 0);
    pmm_init(b, 0x2000000, 0x2800000);   /* Kernel (und damit die Bitmap dahinter) liegt in der Test-Arena */
    PRUEFE(pmm_total_pages() * 4096 <= 3584ULL * MB);
    uint64_t s, e;
    PRUEFE(!pmm_hoch_bereich(0, &s, &e));
    uint64_t p = (uint64_t)pmm_alloc_page_hoch(0x1000000);
    PRUEFE(p != 0 && p < 4 * GB);
    free(g_arena); free(b);
}

static void test_kleines_ram(void) {
    printf("== 2-GB-Rechner (QEMU-artig): Verhalten unveraendert\n");
    g_arena = calloc(1, ARENA);
    struct boot_info* b = neue_info(0);
    eintrag(b, 0x100000, 0x7FF00000, 7);
    pmm_init(b, 0x2000000, 0x2800000);
    PRUEFE(pmm_total_pages() * 4096 == 0x80000000ULL);
    uint64_t s, e; PRUEFE(!pmm_hoch_bereich(0, &s, &e));
    PRUEFE((uint64_t)pmm_alloc_page() != 0);
    free(g_arena); free(b);
}

static void test_ram_ohne_loch(void) {
    printf("== 8-GB-Rechner mit PCI-Loch (QEMU q35): Gesamt ist 8 GB, nicht 10 GB\n");
    g_arena = calloc(1, ARENA);
    struct boot_info* b = neue_info(0);
    eintrag(b, 0x0, 0x100000, 7);                      /* unterste MB */
    eintrag(b, 0x100000, 0x2700000, 7);                /* 1..40 MB (der Kernel liegt bei 32..40 MB) */
    eintrag(b, 0x2800000, 0xD800000, 7);               /* 40..256 MB: hier findet die Bitmap Platz (in der Test-Arena) */
    eintrag(b, 0x10000000, 0x70000000, 7);             /* 256 MB..2 GB */
    eintrag(b, 4 * GB, 6 * GB, 7);                     /* 4..10 GB: Loch von 2 bis 4 GB */
    eintrag(b, 0xB0000000ULL, 0x10000000, 11);         /* MMIO im Loch */
    pmm_init(b, 0x2000000, 0x2800000);
    PRUEFE(pmm_total_pages() * 4096 == 10 * GB);       /* Adressraum */
    PRUEFE(pmm_ram_pages() * 4096 == 8 * GB);          /* echtes RAM */
    PRUEFE(pmm_used_pages() == pmm_ram_pages() - pmm_free_pages());
    free(g_arena); free(b);
}

static void test_zusammenfassen(void) {
    printf("== viele kleine Eintraege, Raender, Ueberlappung\n");
    struct boot_info* b = neue_info(0);
    eintrag(b, 4 * GB + 0x100000, 0x300000, 7);     /* beginnt unausgerichtet: 2-MB-Rundung nach innen */
    eintrag(b, 4 * GB + 0x400000, 0x1000000, 4);    /* grenzt an: wird zusammengefasst */
    eintrag(b, 8 * GB, 0x1000, 7);                  /* kleiner als 2 MB: faellt weg */
    eintrag(b, 10 * GB, 0x4000000, 7);
    eintrag(b, 10 * GB + 0x2000000, 0x4000000, 7);  /* ueberlappt */
    eintrag(b, 6 * GB, 0x2000000, 11);              /* MMIO: nie */
    struct pmm_bereich h[64];
    int n = pmm_hoch_bereiche_bilden(b, 64 * GB, h, 64);
    printf("  %d Bereiche\n", n);
    PRUEFE(n == 2);
    PRUEFE(h[0].start == 4 * GB + 0x200000 && h[0].ende == 4 * GB + 0x1400000);
    PRUEFE(h[1].start == 10 * GB && h[1].ende == 10 * GB + 0x6000000);
    free(b);
}

int main(void) {
    test_32gb(); test_abgesichert(); test_kleines_ram(); test_ram_ohne_loch(); test_zusammenfassen();
    printf(fehler ? "TESTS FEHLGESCHLAGEN (%d)\n" : "ALLE TESTS OK\n", fehler);
    return fehler ? 1 : 0;
}
