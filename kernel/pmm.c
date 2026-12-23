/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "pmm.h"
#include "string.h"
#include "console.h"
#include "smp_lock.h"
#include "spinlock.h"
static void* pmm_alloc_page_roh(void);
static void pmm_free_page_roh(void* addr);
static void* pmm_alloc_pages_roh(uint64_t anzahl);
static void* pmm_alloc_pages_ab_roh(uint64_t anzahl, uint64_t min_addr);
static void pmm_free_pages_range_roh(void* addr, uint64_t anzahl);


/*
 * Bitmap-basierter Physical Memory Manager
 *
 * Die Bitmap wird direkt hinter dem Kernel platziert.
 * Die EFI Memory Map sagt uns welcher Speicher frei ist.
 */

static uint64_t* bitmap;
static uint64_t  bitmap_size;      /* In uint64_t-Einheiten */
static uint64_t  total_page_count;
static uint64_t  free_page_count;
/* Echter Arbeitsspeicher in Seiten: Summe der RAM-Eintraege der EFI-Speicherkarte (ohne Loecher). total_page_count ist dagegen die
 * Ausdehnung des Adressraums bis zur hoechsten nutzbaren Adresse (Bitmap-Groesse) und zaehlt das PCI-Loch unter 4 GB mit --
 * als "Gesamt" angezeigt war das bei 8 GB RAM 10 GB. */
static uint64_t  ram_page_count;

/* Zugriff auf physischen Speicher: im Kernel die Identitaetsabbildung. Der Rechnertest (tools/pmm_test) ersetzt das Makro. */
#ifndef PMM_PHYS_ZEIGER
#define PMM_PHYS_ZEIGER(a) ((void*)(uintptr_t)(a))
#endif

/* RAM ueber 4 GB (17.10.2026): Bis dahin war alles auf 3,5 GB begrenzt, weil nur die ersten 4 GB abgebildet sind (siehe
 * RAM_ERKENNUNG.md). Jetzt verwaltet die PMM bis PMM_OBERGRENZE_HOCH (64 GB). Sicherheitsregeln:
 *  - Der NORMALE Allokator (pmm_alloc_page/_pages/_pages_ab) vergibt weiterhin NUR Seiten unterhalb von 4 GB. Treiber geben
 *    Geraeten (DMA) oft nur 32-Bit-Adressen; ein Puffer oberhalb von 4 GB wuerde still falsche Speicherstellen treffen.
 *  - Nur pmm_alloc_page_hoch() (Programmspeicher) darf nach oben ausweichen, und erst NACHDEM der Kernel das RAM abgebildet hat
 *    (vmm_hohes_ram_abbilden() -> pmm_hoch_seiten_freigeben()). Vorher bleiben die Hochseiten in der Bitmap "belegt".
 *  - Hochbereiche werden auf ganze 2-MB-Seiten nach innen gerundet (Abbildung mit 2-MB-Seiten); Raender gehen verloren, nie
 *    wird eine nicht abgebildete Seite vergeben.
 *  - Abgesicherter/Offline-Modus (boot_modus != 0): alles wie frueher, nur bis 3,5 GB. */
#define PMM_VIER_GB          0x100000000ULL
#define PMM_NIEDRIG_GRENZE   (3584ULL * 1024 * 1024)
#define PMM_OBERGRENZE_HOCH  (64ULL * 1024 * 1024 * 1024)
#define PMM_BITMAP_HINTER_KERNEL_MAX (128u * 1024u)   /* bis 4 GB reicht der Platz direkt hinter dem Kernel (wie bisher) */
#define PMM_HOCH_MAX 64

static struct pmm_bereich g_hoch[PMM_HOCH_MAX];
static int      g_hoch_anzahl = 0;
static int      g_hoch_aktiv = 0;
static uint64_t g_hoch_hinweis = 0;       /* Wortindex: darunter ist im Hochbereich alles belegt (macht die Suche O(1) im Mittel) */
static uint64_t g_niedrig_ende_page = 0;  /* erste Seite, die der normale Allokator NICHT mehr vergibt */

/* Bit-Operationen */
static inline void bitmap_set(uint64_t page) {
    bitmap[page / 64] |= (1ULL << (page % 64));
}

static inline void bitmap_clear(uint64_t page) {
    bitmap[page / 64] &= ~(1ULL << (page % 64));
}

static inline int bitmap_test(uint64_t page) {
    return (bitmap[page / 64] >> (page % 64)) & 1;
}

static int pmm_typ_nutzbar(uint32_t type) {
    return type == EFI_CONVENTIONAL_MEMORY || type == EFI_BOOT_SERVICES_CODE || type == EFI_BOOT_SERVICES_DATA;
}

/* Summe der echten RAM-Seiten bis zur Obergrenze: Loader, Boot-/Runtime-Dienste, freier Speicher, ACPI. Nicht dazu: MMIO, reservierte
 * Fenster, als defekt gemeldeter Speicher ("Unusable"). */
static uint64_t pmm_ram_summe(const struct boot_info* b, uint64_t obergrenze) {
    uint64_t summe = 0;
    for (uint32_t i = 0; i < b->memory_map_count; i++) {
        uint32_t t = b->memory_map[i].type;
        if (!((t >= 1 && t <= 7) || t == 9 || t == 10)) continue;
        uint64_t s = b->memory_map[i].physical_start;
        if (s >= obergrenze) continue;
        uint64_t e = s + b->memory_map[i].num_pages * PAGE_SIZE;
        if (e > obergrenze) e = obergrenze;
        summe += (e - s) / PAGE_SIZE;
    }
    return summe;
}

/* Platz fuer die Bitmap bei grossem RAM: ein freier (EFI_CONVENTIONAL_MEMORY) Bereich unterhalb von 4 GB, oberhalb von 16 MB,
 * ausserhalb des Kernel-Abbilds. Frueher lag sie "direkt hinter dem Kernel" -- dort ist nur wenig Platz (hoechstens der Rest der
 * 2-MB-Ausrichtung); eine 2-MB-Bitmap (64 GB) hat dort die Seitentabellen des Bootloaders ueberschrieben. Rueckgabe 1 = gefunden. */
int pmm_bitmap_platz_suchen(const struct boot_info* b, uint64_t bytes, uint64_t kernel_start, uint64_t kernel_end, uint64_t* out) {
    for (uint32_t i = 0; i < b->memory_map_count; i++) {
        if (b->memory_map[i].type != EFI_CONVENTIONAL_MEMORY) continue;
        uint64_t s = b->memory_map[i].physical_start;
        uint64_t e = s + b->memory_map[i].num_pages * PAGE_SIZE;
        if (s < 0x1000000ULL) s = 0x1000000ULL;                 /* nicht im untersten Bereich (Programmfenster, Legacy) */
        if (e > PMM_VIER_GB) e = PMM_VIER_GB;                    /* muss in der Bootloader-Abbildung liegen */
        s = (s + PAGE_SIZE - 1) & ~(uint64_t)(PAGE_SIZE - 1);
        if (e <= s || e - s < bytes) continue;
        if (s < kernel_end && e > kernel_start) continue;        /* Kernel-Abbild (normalerweise ohnehin kein "freier" Typ) */
        *out = s;
        return 1;
    }
    return 0;
}

/* Bereiche oberhalb von 4 GB, die die PMM verwalten und der Kernel abbilden darf: nutzbare Typen, bis zur Obergrenze, sortiert,
 * zusammengefasst, auf ganze 2-MB-Seiten nach innen gerundet. Rueckgabe: Anzahl. */
int pmm_hoch_bereiche_bilden(const struct boot_info* b, uint64_t obergrenze, struct pmm_bereich* out, int max) {
    struct pmm_bereich roh[MAX_MEMORY_MAP_ENTRIES];
    int n = 0;
    for (uint32_t i = 0; i < b->memory_map_count && n < MAX_MEMORY_MAP_ENTRIES; i++) {
        if (!pmm_typ_nutzbar(b->memory_map[i].type)) continue;
        uint64_t s = b->memory_map[i].physical_start;
        uint64_t e = s + b->memory_map[i].num_pages * PAGE_SIZE;
        if (e <= PMM_VIER_GB) continue;
        if (s < PMM_VIER_GB) s = PMM_VIER_GB;
        if (e > obergrenze) e = obergrenze;
        if (s >= e) continue;
        roh[n].start = s; roh[n].ende = e; n++;
    }
    for (int i = 1; i < n; i++) {            /* Einfuegesortieren (n <= 256) */
        struct pmm_bereich k = roh[i]; int j = i - 1;
        while (j >= 0 && roh[j].start > k.start) { roh[j + 1] = roh[j]; j--; }
        roh[j + 1] = k;
    }
    int m = 0;
    for (int i = 0; i < n; i++) {            /* ueberlappende/angrenzende zusammenfassen */
        if (m > 0 && roh[i].start <= roh[m - 1].ende) { if (roh[i].ende > roh[m - 1].ende) roh[m - 1].ende = roh[i].ende; }
        else roh[m++] = roh[i];
    }
    int k = 0;
    for (int i = 0; i < m && k < max; i++) { /* nach innen auf 2 MB runden */
        uint64_t s = (roh[i].start + 0x1FFFFFULL) & ~0x1FFFFFULL;
        uint64_t e = roh[i].ende & ~0x1FFFFFULL;
        if (e > s) { out[k].start = s; out[k].ende = e; k++; }
    }
    return k;
}

static uint64_t g_kbild_start, g_kbild_ende;
static uint8_t g_anfang_frei[32768];
int pmm_ist_kernelbild(uint64_t phys) { return phys >= g_kbild_start && phys < g_kbild_ende; }
void pmm_init(struct boot_info* binfo, uint64_t kernel_start, uint64_t kernel_end) {
    g_kbild_start = kernel_start; g_kbild_ende = kernel_end;
    /*
     * 1. Maximalen physischen Speicher bestimmen
     *
     * Nur Eintraege der EFI-Speicherkarte zaehlen, die auch als frei markiert werden (EFI_CONVENTIONAL_MEMORY/BOOT_SERVICES_*);
     * MMIO/reservierte Bereiche tragen nicht zum Maximum bei. Obergrenze: normal 64 GB (siehe Kommentar oben), im
     * Abgesicherten/Offline-Modus wie frueher 3,5 GB.
     */
    int hoch_erlaubt = (binfo->boot_modus == 0);
    uint64_t obergrenze = hoch_erlaubt ? PMM_OBERGRENZE_HOCH : PMM_NIEDRIG_GRENZE;
    uint64_t max_addr = 0;
    for (uint32_t i = 0; i < binfo->memory_map_count; i++) {
        if (!pmm_typ_nutzbar(binfo->memory_map[i].type)) continue;   /* kein echtes, nutzbares RAM */
        if (binfo->memory_map[i].physical_start >= obergrenze) continue;   /* z.B. ein Firmware-Adressfenster weit oben: zaehlt nicht */
        uint64_t end = binfo->memory_map[i].physical_start + binfo->memory_map[i].num_pages * PAGE_SIZE;
        if (end > obergrenze) end = obergrenze;
        if (end > max_addr) max_addr = end;
    }

    total_page_count = max_addr / PAGE_SIZE;
    ram_page_count = pmm_ram_summe(binfo, obergrenze);
    bitmap_size = (total_page_count + 63) / 64;  /* Aufgerundet auf uint64_t */
    uint64_t bitmap_bytes = bitmap_size * sizeof(uint64_t);

    /*
     * 2. Bitmap platzieren -- bis 4 GB wie immer direkt hinter dem Kernel, bei mehr RAM in einem freien Bereich unter 4 GB.
     *    Findet sich keiner, bleibt es bei der alten Grenze von 3,5 GB.
     */
    uint64_t bitmap_addr = (kernel_end + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);
    if (bitmap_bytes > PMM_BITMAP_HINTER_KERNEL_MAX) {
        uint64_t platz = 0;
        if (pmm_bitmap_platz_suchen(binfo, bitmap_bytes, kernel_start, kernel_end, &platz)) {
            bitmap_addr = platz;
        } else {
            console_printf("  PMM: kein freier Platz fuer die grosse Bitmap, bleibe bei 3,5 GB\n");
            hoch_erlaubt = 0;
            ram_page_count = pmm_ram_summe(binfo, PMM_NIEDRIG_GRENZE);
            if (max_addr > PMM_NIEDRIG_GRENZE) max_addr = PMM_NIEDRIG_GRENZE;
            total_page_count = max_addr / PAGE_SIZE;
            bitmap_size = (total_page_count + 63) / 64;
            bitmap_bytes = bitmap_size * sizeof(uint64_t);
        }
    }
    bitmap = (uint64_t*)PMM_PHYS_ZEIGER(bitmap_addr);

    console_printf("  PMM: max_addr=0x%x, pages=%u, bitmap=%u qwords\n",
                   (unsigned int)(max_addr >> 20), /* In MB */
                   (unsigned int)total_page_count,
                   (unsigned int)bitmap_size);

    /*
     * 3. Alles als BELEGT markieren (konservativ)
     */
    memset(bitmap, 0xFF, bitmap_bytes);
    free_page_count = 0;

    console_printf("  PMM: bitmap @ 0x%x, %u bytes, scanning...\n",
                   (unsigned int)bitmap_addr, (unsigned int)bitmap_bytes);

    /*
     * 4. Freien Speicher unterhalb von 3,5 GB aus der EFI Memory Map markieren. (RAM ueber 4 GB folgt erst, wenn der Kernel es
     *    abgebildet hat: pmm_hoch_seiten_freigeben().) Die Schleife laeuft nie mehr als niedrig_seiten-mal (Firmware-Fenster mit
     *    riesigem NumberOfPages haengten das System frueher, siehe PMM_STATUS.md).
     */
    uint64_t niedrig_seiten = total_page_count < PMM_NIEDRIG_GRENZE / PAGE_SIZE ? total_page_count : PMM_NIEDRIG_GRENZE / PAGE_SIZE;
    g_niedrig_ende_page = total_page_count < PMM_VIER_GB / PAGE_SIZE ? total_page_count : PMM_VIER_GB / PAGE_SIZE;
    for (uint32_t i = 0; i < binfo->memory_map_count; i++) {
        if (!pmm_typ_nutzbar(binfo->memory_map[i].type)) continue;
        uint64_t base_page = binfo->memory_map[i].physical_start / PAGE_SIZE;
        uint64_t pages = binfo->memory_map[i].num_pages;
        if (base_page >= niedrig_seiten) continue;
        uint64_t pages_frei = niedrig_seiten - base_page;
        uint64_t zu_scannen = (pages < pages_frei) ? pages : pages_frei;
        for (uint64_t p = 0; p < zu_scannen; p++) {
            bitmap_clear(base_page + p);
            free_page_count++;
        }
    }

    /* Hochbereiche merken (noch NICHT frei): vmm_hohes_ram_abbilden() bildet sie ab und gibt sie dann frei. */
    g_hoch_anzahl = 0; g_hoch_aktiv = 0;
    if (hoch_erlaubt && total_page_count > PMM_VIER_GB / PAGE_SIZE)
        g_hoch_anzahl = pmm_hoch_bereiche_bilden(binfo, max_addr, g_hoch, PMM_HOCH_MAX);

    /*
     * 5. Reservierte Bereiche wieder als belegt markieren:
     *    - Seite 0 (NULL-Pointer-Protection)
     *    - Kernel-Code + Daten
     *    - Die Bitmap selbst
     *    - Framebuffer
     */

    /* Seite 0 reservieren */
    if (!bitmap_test(0)) {
        bitmap_set(0);
        free_page_count--;
    }

    /* Erste 1 MB reservieren (Legacy-Hardware, BIOS-Daten, etc.) */
    for (uint64_t page = 0; page < (0x100000 / PAGE_SIZE); page++) {
        if (!bitmap_test(page)) {
            bitmap_set(page);
            free_page_count--;
        }
    }

    /* Programmfenster 0x400000-0x5FFFFF NIE vergeben.
     *
     * ECHTER FEHLER (Stresstest: zwoelf Programme gleichzeitig, danach Programme
     * schliessen/oeffnen — auf echter Hardware als "System startet nach viel
     * Benutzung ploetzlich neu"/Absturz gemeldet): Jedes Programm bekommt in
     * seinem Adressraum an 0x400000 (Programmcode/-daten) eine eigene, anfangs
     * LEERE Seitentabelle fuer genau diese 2 MB; die Identitaetsabbildung der
     * physischen Seiten 0x400000-0x5FFFFF ist dort also NICHT mehr vorhanden.
     * Der Kern greift aber waehrend eines Systemaufrufs (CR3 = Programm) auf
     * Seitentabellen/Puffer ueber ihre physische Adresse zu. Wurde dafuer eine
     * Seite aus genau diesem Fenster vergeben (z.B. eine Seitentabelle fuer den
     * Benutzer-Heap bei SYS_ALLOC, nachdem ein anderes Programm dort Seiten
     * zurueckgegeben hatte), loeste schon das Nullen der Seite einen Seitenfehler
     * im Kern aus -> Kern-Ausnahme, System steht/startet neu. Die zwei MB werden
     * deshalb nie vergeben (Verlust: 2 MB RAM). */
    /* Erweitert auf 0x400000-0xBFFFFF (8 MB): nicht-PIE-Linux-Programme (z.B. busybox, ~2 MB + bss) liegen ab 0x400000 und brauchen die gleichnamigen Seiten. */
    for (uint64_t page = 0x400000 / PAGE_SIZE; page < 0xC00000 / PAGE_SIZE && page < total_page_count; page++) {
        if (!bitmap_test(page)) {
            bitmap_set(page);
            free_page_count--;
        }
    }

    /* Kernel reservieren */
    uint64_t kern_start_page = kernel_start / PAGE_SIZE;
    uint64_t kern_end_page   = (kernel_end + PAGE_SIZE - 1) / PAGE_SIZE;
    for (uint64_t page = kern_start_page; page < kern_end_page; page++) {
        if (!bitmap_test(page)) {
            bitmap_set(page);
            free_page_count--;
        }
    }

    /* Bitmap selbst reservieren */
    uint64_t bm_start_page = bitmap_addr / PAGE_SIZE;
    uint64_t bm_end_page   = (bitmap_addr + bitmap_bytes + PAGE_SIZE - 1) / PAGE_SIZE;
    for (uint64_t page = bm_start_page; page < bm_end_page; page++) {
        if (!bitmap_test(page)) {
            bitmap_set(page);
            free_page_count--;
        }
    }

    /* Framebuffer reservieren */
    if (binfo->fb.base_addr) {
        uint64_t fb_size = (uint64_t)binfo->fb.pitch * binfo->fb.height;
        uint64_t fb_start_page = binfo->fb.base_addr / PAGE_SIZE;
        uint64_t fb_end_page = (binfo->fb.base_addr + fb_size + PAGE_SIZE - 1) / PAGE_SIZE;
        for (uint64_t page = fb_start_page; page < fb_end_page; page++) {
            if (page < total_page_count && !bitmap_test(page)) {
                bitmap_set(page);
                free_page_count--;
            }
        }
    }
    /* Linux-Laufzeit (32-Bit-Programme): 0x08000000-0x17FFFFFF (128-384 MB) wird nie vom Kern vergeben. Dort liegen die festen Adressen
     * von 32-Bit-Programmen (ab 0x08048000); die Linux-Laufzeit beansprucht die gleichnamigen Seiten (pmm_seite_beanspruchen, Klasse "nie frei").
     * Nur bei mindestens 1 GB Speicher (sonst bleibt der Speicher ganz normal nutzbar). */
    if (g_niedrig_ende_page * PAGE_SIZE >= 0x40000000ULL) {
        for (uint64_t page = 0x08000000ULL / PAGE_SIZE; page < 0x18000000ULL / PAGE_SIZE && page < total_page_count; page++) {
            if (!bitmap_test(page)) { bitmap_set(page); free_page_count--; }
        }
    }
    /* Zustand nach dem Start merken (erste 1 GB): welche Seiten waren nie frei (Firmware, Kernabbild, Geraete)? */
    for (uint64_t pg = 0; pg < 262144 && pg < total_page_count; pg++) if (!bitmap_test(pg)) g_anfang_frei[pg >> 3] |= (uint8_t)(1 << (pg & 7));
}

static void* pmm_alloc_page_roh(void) {
    uint64_t woerter = (g_niedrig_ende_page + 63) / 64;   /* nur unterhalb von 4 GB (DMA-sicher), siehe oben */
    for (uint64_t i = 0; i < woerter; i++) {
        if (bitmap[i] != 0xFFFFFFFFFFFFFFFF) {
            /* Mindestens ein Bit ist frei */
            for (int bit = 0; bit < 64; bit++) {
                if (!(bitmap[i] & (1ULL << bit))) {
                    uint64_t page_idx = i * 64 + bit;
                    if (page_idx >= g_niedrig_ende_page) return (void*)0;

                    bitmap_set(page_idx);
                    free_page_count--;

                    /* Seite nullen */
                    void* addr = (void*)(page_idx * PAGE_SIZE);
                    memset(PMM_PHYS_ZEIGER(page_idx * PAGE_SIZE), 0, PAGE_SIZE);
                    return addr;
                }
            }
        }
    }
    return (void*)0;  /* Kein Speicher frei! */
}

static void pmm_free_page_roh(void* addr) {
    uint64_t page_idx = (uint64_t)addr / PAGE_SIZE;
    if (page_idx >= total_page_count) return;
    if (!bitmap_test(page_idx)) return;  /* Doppelt freigeben verhindern */

    bitmap_clear(page_idx);
    free_page_count++;
    if (page_idx >= PMM_VIER_GB / PAGE_SIZE && page_idx / 64 < g_hoch_hinweis) g_hoch_hinweis = page_idx / 64;
}

static void* pmm_alloc_pages_ab_roh(uint64_t anzahl, uint64_t min_addr) {
    if (anzahl == 0) return (void*)0;
    
    uint64_t lauf_start = 0;
    uint64_t lauf_laenge = 0;

    for (uint64_t page = min_addr / PAGE_SIZE; page < g_niedrig_ende_page; page++) {   /* nur unterhalb von 4 GB */
        /* Schnellweg: ein ganzes, komplett belegtes 64er-Wort auf einmal
         * ueberspringen. Ohne das wird das Suchen bei vielen Einzelseiten
         * quadratisch langsam (SYS_ALLOC holt bis zu 24576 Seiten einzeln,
         * mit gehaltener Kernel-Sperre -> das ganze System ruckelt/steht). */
        if ((page & 63) == 0 && page + 64 <= g_niedrig_ende_page && bitmap[page / 64] == ~0ULL) {
            lauf_laenge = 0;
            page += 63;
            continue;
        }
        if (!bitmap_test(page)) {
            if (lauf_laenge == 0) lauf_start = page;
            lauf_laenge++;
            if (lauf_laenge == anzahl) {
                for (uint64_t p = lauf_start; p < lauf_start + anzahl; p++) {
                    bitmap_set(p);
                    free_page_count--;
                }
                void* addr = (void*)(lauf_start * PAGE_SIZE);
                memset(PMM_PHYS_ZEIGER(lauf_start * PAGE_SIZE), 0, anzahl * PAGE_SIZE);
                return addr;
            }
        } else {
            lauf_laenge = 0;
        }
    }
    return (void*)0;   /* kein zusammenhaengender Lauf dieser Laenge frei */
}

static void* pmm_alloc_pages_roh(uint64_t anzahl) {
    if (anzahl == 1) return pmm_alloc_page_roh();
    return pmm_alloc_pages_ab_roh(anzahl, 0);
}

static void pmm_free_pages_range_roh(void* addr, uint64_t anzahl) {
    uint64_t start_page = (uint64_t)addr / PAGE_SIZE;
    for (uint64_t p = start_page; p < start_page + anzahl; p++) {
        if (p >= total_page_count) return;
        if (!bitmap_test(p)) continue;   /* Doppelt freigeben verhindern, wie bei pmm_free_page() */
        bitmap_clear(p);
        free_page_count++;
        if (p >= PMM_VIER_GB / PAGE_SIZE && p / 64 < g_hoch_hinweis) g_hoch_hinweis = p / 64;
    }
}

/* Einzelseite fuer PROGRAMMSPEICHER: bevorzugt oberhalb von 4 GB (erst nach vmm_hohes_ram_abbilden()), sonst wie
 * pmm_alloc_pages_ab(1, min_addr_niedrig). Die Seite ist genullt. NIE fuer Puffer verwenden, die ein Geraet per DMA beschreibt. */
static void* pmm_alloc_page_hoch_roh(uint64_t min_addr_niedrig) {
    if (g_hoch_aktiv) {
        uint64_t erstes_wort = (PMM_VIER_GB / PAGE_SIZE) / 64;
        uint64_t w = g_hoch_hinweis > erstes_wort ? g_hoch_hinweis : erstes_wort;
        for (; w < bitmap_size; w++) {
            if (bitmap[w] == ~0ULL) continue;
            for (int bit = 0; bit < 64; bit++) {
                if (bitmap[w] & (1ULL << bit)) continue;
                uint64_t page_idx = w * 64 + (uint64_t)bit;
                if (page_idx >= total_page_count) break;
                bitmap_set(page_idx);
                free_page_count--;
                g_hoch_hinweis = w;
                memset(PMM_PHYS_ZEIGER(page_idx * PAGE_SIZE), 0, PAGE_SIZE);
                return (void*)(page_idx * PAGE_SIZE);
            }
        }
        g_hoch_hinweis = bitmap_size;   /* oben ist nichts mehr frei; eine Freigabe setzt den Hinweis zurueck */
    }
    return pmm_alloc_pages_ab_roh(1, min_addr_niedrig);
}

int pmm_hoch_bereich(int i, uint64_t* start, uint64_t* ende) {
    if (i < 0 || i >= g_hoch_anzahl) return 0;
    *start = g_hoch[i].start; *ende = g_hoch[i].ende;
    return 1;
}
/* Vom Kernel NACH dem Abbilden aufgerufen: [start, ende) wird frei und fuer pmm_alloc_page_hoch() nutzbar. */
struct spinlock g_pmm_lock = SPINLOCK_INIT("pmm");   /* SMP-Phase 2: Blatt-Lock statt der grossen Sperre, Reihenfolge siehe spinlock.h */
void pmm_hoch_seiten_freigeben(uint64_t start, uint64_t ende) {
    unsigned long lf = spin_lock_irqsave(&g_pmm_lock);
    for (uint64_t p = start / PAGE_SIZE; p < ende / PAGE_SIZE && p < total_page_count; p++) {
        if (bitmap_test(p)) { bitmap_clear(p); free_page_count++; }
    }
    if (!g_hoch_aktiv) g_hoch_hinweis = (PMM_VIER_GB / PAGE_SIZE) / 64;
    else if (start / PAGE_SIZE / 64 < g_hoch_hinweis) g_hoch_hinweis = start / PAGE_SIZE / 64;
    g_hoch_aktiv = 1;
    spin_unlock_irqrestore(&g_pmm_lock, lf);
}

uint64_t pmm_free_pages(void)  { return free_page_count; }
uint64_t pmm_total_pages(void) { return total_page_count; }
uint64_t pmm_ram_pages(void)   { return ram_page_count; }
uint64_t pmm_used_pages(void)  { return ram_page_count > free_page_count ? ram_page_count - free_page_count : 0; }

/* SMP: siehe heap.c — die Seitenbelegungs-Bitmap wurde ungeschuetzt von
 * mehreren Kernen veraendert (zweimal dieselbe Seite vergeben; ELF-Laden
 * nullt dann eine Seite, die ein anderer Kern als Stack benutzt). */
void* pmm_alloc_page_hoch(uint64_t min_addr_niedrig) { unsigned long f = spin_lock_irqsave(&g_pmm_lock); void* r = pmm_alloc_page_hoch_roh(min_addr_niedrig); spin_unlock_irqrestore(&g_pmm_lock, f); return r; }
/* Eine bestimmte, noch freie Seite fuer sich beanspruchen (ohne sie zu nullen). 1 = jetzt belegt, 0 = schon in Benutzung. Die Linux-Laufzeit
 * braucht das fuer Programme, die ab niedrigen Adressen (0x400000) laufen: dort liegt die Identitaetsabbildung des Kernels. */
uint64_t pmm_niedrig_ende_adresse(void) { return g_niedrig_ende_page * PAGE_SIZE; }
/* 1, wenn alle Seiten in [phys, phys+len) unterhalb der Identitaetsgrenze noch frei sind (nichts wird belegt). */
int pmm_bereich_frei(uint64_t phys, uint64_t len) {
    unsigned long f = spin_lock_irqsave(&g_pmm_lock);
    int ok = 1;
    for (uint64_t a = phys; a < phys + len && ok; a += PAGE_SIZE) {
        uint64_t idx = a / PAGE_SIZE;
        if (idx < g_niedrig_ende_page && idx < total_page_count && bitmap_test(idx)) ok = 0;
    }
    spin_unlock_irqrestore(&g_pmm_lock, f);
    return ok;
}
/* Wie pmm_seite_beanspruchen, aber ohne zu belegen: 1, wenn die Seite fuer ein Linux-Programm unter 4 GB nutzbar waere. */
int pmm_seite_nutzbar(uint64_t phys) {
    unsigned long f = spin_lock_irqsave(&g_pmm_lock);
    uint64_t idx = phys / PAGE_SIZE; int ok = 0;
    if (idx < g_niedrig_ende_page && idx < total_page_count && !bitmap_test(idx)) ok = 1;
    else if (idx < 262144 && !(g_anfang_frei[idx >> 3] & (1 << (idx & 7)))) ok = 1;
    spin_unlock_irqrestore(&g_pmm_lock, f);
    return ok;
}
int pmm_seite_beanspruchen(uint64_t phys) {
    unsigned long f = spin_lock_irqsave(&g_pmm_lock);
    uint64_t idx = phys / PAGE_SIZE; int ok = 0;
    if (idx < g_niedrig_ende_page && idx < total_page_count && !bitmap_test(idx)) { bitmap_set(idx); free_page_count--; ok = 1; }
    else if (idx < 262144 && !(g_anfang_frei[idx >> 3] & (1 << (idx & 7)))) ok = 2;   /* war nie freier Speicher: niemand benutzt sie ueber die Identitaetsabbildung */
    spin_unlock_irqrestore(&g_pmm_lock, f);
    return ok;
}
void* pmm_alloc_page(void) { unsigned long f = spin_lock_irqsave(&g_pmm_lock); void* r = pmm_alloc_page_roh(); spin_unlock_irqrestore(&g_pmm_lock, f); return r; }
void pmm_free_page(void* addr) { unsigned long f = spin_lock_irqsave(&g_pmm_lock); pmm_free_page_roh(addr); spin_unlock_irqrestore(&g_pmm_lock, f); }
void* pmm_alloc_pages(uint64_t anzahl) { unsigned long f = spin_lock_irqsave(&g_pmm_lock); void* r = pmm_alloc_pages_roh(anzahl); spin_unlock_irqrestore(&g_pmm_lock, f); return r; }
void pmm_free_pages_range(void* addr, uint64_t anzahl) { unsigned long f = spin_lock_irqsave(&g_pmm_lock); pmm_free_pages_range_roh(addr, anzahl); spin_unlock_irqrestore(&g_pmm_lock, f); }
void* pmm_alloc_pages_ab(uint64_t anzahl, uint64_t min_addr) { unsigned long f = spin_lock_irqsave(&g_pmm_lock); void* r = pmm_alloc_pages_ab_roh(anzahl, min_addr); spin_unlock_irqrestore(&g_pmm_lock, f); return r; }
