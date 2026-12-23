/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "heap.h"
#include "string.h"
#include "smp_lock.h"
#include "spinlock.h"
static void* kmalloc_roh(size_t size);
static void* kmalloc_aligned_roh(size_t size, size_t alignment);
static void kfree_roh(void* ptr);


/*
 * Free-List Heap Allocator
 *
 * Jeder Block hat einen Header:
 *   size (uint64_t) | free (uint8_t) | next, prev (physische Nachbarn)
 * Alle Bloecke sind in Adressreihenfolge doppelt verlinkt (auch belegte). Freie Bloecke stehen
 * ZUSAETZLICH in einer eigenen Freiliste (die Zeiger liegen im Datenbereich des freien Blocks).
 *
 * Warum so: Vorher suchte kmalloc() ab dem Heap-Anfang ueber ALLE Bloecke (auch belegte) und kfree()
 * lief jedes Mal die ganze Liste ab (Coalescing) - mit 100.000 kleinen Bloecken (eine Webseite im
 * DOM) wurde das quadratisch: Parsen einer 1,2-MB-Seite dauerte in QEMU ueber 100 Sekunden.
 * Jetzt: kmalloc() sucht nur in der Freiliste, kfree() verschmilzt in O(1) mit Vorgaenger und
 * Nachfolger.
 */

struct heap_block {
    uint64_t           size;    /* Größe des Datenbereichs (ohne Header) */
    uint8_t            free;    /* 1 = frei, 0 = belegt */
    uint8_t            padding[7]; /* Alignment */
    struct heap_block* next;    /* physisch naechster Block */
    struct heap_block* prev;    /* physisch vorheriger Block */
};

/* Liegt im Datenbereich eines FREIEN Blocks (MIN_BLOCK_SIZE >= 16 Byte) */
struct heap_frei {
    struct heap_block* fnext;
    struct heap_block* fprev;
};

#define BLOCK_HEADER_SIZE sizeof(struct heap_block)   /* 32: Nutzdaten damit 16-Byte-ausgerichtet */
#define MIN_BLOCK_SIZE 32       /* Minimum für Split-Reste */

static struct heap_block* heap_start;
/* Freilisten nach Groesse: Klasse 0..63 = exakt (idx+1)*16 Byte (16..1024), Klasse 64 = alles Groessere.
 * Die Bitmap merkt sich, welche kleinen Klassen nicht leer sind -> kmalloc() findet den passenden Block
 * in O(1) statt die ganze Liste abzulaufen (QuickJS fordert zigtausende kleine Bloecke an). */
#define HK_GROSS 64
#define HK_MAXKLEIN 1024
static struct heap_block* frei_kopf[HK_GROSS + 1];
static uint64_t frei_bitmap;
static uint64_t heap_total_size;

static inline struct heap_frei* frei_von(struct heap_block* b) {
    return (struct heap_frei*)((uint8_t*)b + BLOCK_HEADER_SIZE);
}

static inline int klasse_von(uint64_t sz) { return (sz <= HK_MAXKLEIN && sz >= 16) ? (int)(sz >> 4) - 1 : HK_GROSS; }

static void frei_einfuegen(struct heap_block* b) {
    int k = klasse_von(b->size);
    struct heap_frei* f = frei_von(b);
    f->fprev = (struct heap_block*)0;
    f->fnext = frei_kopf[k];
    if (frei_kopf[k]) frei_von(frei_kopf[k])->fprev = b;
    frei_kopf[k] = b;
    if (k < HK_GROSS) frei_bitmap |= 1ULL << k;
}

static void frei_entfernen(struct heap_block* b) {
    int k = klasse_von(b->size);
    struct heap_frei* f = frei_von(b);
    if (f->fprev) frei_von(f->fprev)->fnext = f->fnext;
    else frei_kopf[k] = f->fnext;
    if (f->fnext) frei_von(f->fnext)->fprev = f->fprev;
    if (k < HK_GROSS && !frei_kopf[k]) frei_bitmap &= ~(1ULL << k);
}

void heap_init(uint64_t start_addr, uint64_t size) {
    /* Start-Adresse auf 16 Bytes ausrichten */
    start_addr = (start_addr + 15) & ~15ULL;

    heap_start = (struct heap_block*)start_addr;
    heap_total_size = size;

    /* Einen großen freien Block erstellen */
    heap_start->size = size - BLOCK_HEADER_SIZE;
    heap_start->free = 1;
    heap_start->next = (struct heap_block*)0;
    heap_start->prev = (struct heap_block*)0;
    for (int k = 0; k <= HK_GROSS; k++) frei_kopf[k] = (struct heap_block*)0;
    frei_bitmap = 0;
    frei_einfuegen(heap_start);
}

/*
 * Block splitten wenn genug Platz für einen neuen freien Block übrig ist
 * (der Aufrufer hat "block" schon aus der Freiliste genommen)
 */
static void split_block(struct heap_block* block, uint64_t size) {
    /* Nur splitten, wenn nach Abzug von Nutzgroesse UND Header fuer
     * den neuen Block noch mindestens MIN_BLOCK_SIZE Nutzdaten uebrig
     * bleiben — die Pruefung MUSS VOR der Subtraktion passieren
     * (sonst unterlaeuft die vorzeichenlose Subtraktion; echter Fehler,
     * siehe Entwicklungshistorie: Heap-Liste beschaedigt, Haenger viel spaeter). */
    if (block->size < size + BLOCK_HEADER_SIZE + MIN_BLOCK_SIZE) return;

    uint64_t remaining = block->size - size - BLOCK_HEADER_SIZE;
    struct heap_block* new_block =
        (struct heap_block*)((uint8_t*)block + BLOCK_HEADER_SIZE + size);

    new_block->size = remaining;
    new_block->free = 1;
    new_block->next = block->next;
    new_block->prev = block;
    if (block->next) block->next->prev = new_block;

    block->size = size;
    block->next = new_block;
    frei_einfuegen(new_block);
}

static void* kmalloc_roh(size_t size) {
    if (size == 0) return (void*)0;

    /* Auf 16 Bytes aufrunden */
    size = (size + 15) & ~15ULL;

    /* Kleine Anforderung: kleinste nicht leere Klasse >= Wunschgroesse (O(1) per Bitmap) */
    if (size <= HK_MAXKLEIN) {
        uint64_t m = frei_bitmap & (~0ULL << ((size >> 4) - 1));
        if (m) {
            struct heap_block* current = frei_kopf[__builtin_ctzll(m)];
            frei_entfernen(current);
            split_block(current, size);
            current->free = 0;
            return (void*)((uint8_t*)current + BLOCK_HEADER_SIZE);
        }
    }
    /* Sonst First-Fit in der Liste der grossen Bloecke */
    for (struct heap_block* current = frei_kopf[HK_GROSS]; current; current = frei_von(current)->fnext) {
        if (current->size >= size) {
            frei_entfernen(current);
            split_block(current, size);
            current->free = 0;
            return (void*)((uint8_t*)current + BLOCK_HEADER_SIZE);
        }
    }

    /* Kein passender Block gefunden */
    return (void*)0;
}

static void* kmalloc_aligned_roh(size_t size, size_t alignment) {
    /* Einfache Variante: mehr allokieren und Adresse anpassen */
    void* ptr = kmalloc(size + alignment);
    if (!ptr) return (void*)0;

    uint64_t addr = (uint64_t)ptr;
    uint64_t aligned = (addr + alignment - 1) & ~(alignment - 1);

    /* Für Phase 1 reicht das — der "verschwendete" Bereich wird
     * beim nächsten kfree mit freigegeben */
    return (void*)aligned;
}

static void kfree_roh(void* ptr) {
    if (!ptr) return;

    /* Header befindet sich direkt vor dem Datenbereich */
    struct heap_block* block =
        (struct heap_block*)((uint8_t*)ptr - BLOCK_HEADER_SIZE);

    if (block->free) return;   /* doppeltes kfree: wuerde die Freiliste beschaedigen */
    block->free = 1;

    /* Mit dem Nachfolger verschmelzen */
    struct heap_block* n = block->next;
    if (n && n->free) {
        frei_entfernen(n);
        block->size += BLOCK_HEADER_SIZE + n->size;
        block->next = n->next;
        if (n->next) n->next->prev = block;
    }

    /* Mit dem Vorgaenger verschmelzen (der steht schon in der Freiliste) */
    struct heap_block* p = block->prev;
    if (p && p->free) {
        frei_entfernen(p);   /* die Groesse aendert sich -> evtl. andere Klasse: neu einsortieren */
        p->size += BLOCK_HEADER_SIZE + block->size;
        p->next = block->next;
        if (block->next) block->next->prev = p;
        frei_einfuegen(p);
    } else {
        frei_einfuegen(block);
    }
}

extern struct spinlock g_heap_lock;
/* Groesster zusammenhaengender freier Block (Nutzbytes): fuer Meldungen und fuer Puffer, die sich notfalls verkleinern lassen */
uint64_t heap_groesster_frei(void) {
    unsigned long f = spin_lock_irqsave(&g_heap_lock); uint64_t m = 0;
    for (struct heap_block* b = frei_kopf[HK_GROSS]; b; b = frei_von(b)->fnext) if (b->size > m) m = b->size;
    for (int k = 0; k < HK_GROSS; k++) if (frei_kopf[k] && frei_kopf[k]->size > m) m = frei_kopf[k]->size;
    spin_unlock_irqrestore(&g_heap_lock, f); return m;
}

uint64_t heap_free_bytes(void) {
    uint64_t total = 0;
    struct heap_block* current = heap_start;
    while (current) {
        if (current->free) total += current->size;
        current = current->next;
    }
    return total;
}

uint64_t heap_used_bytes(void) {
    uint64_t total = 0;
    struct heap_block* current = heap_start;
    while (current) {
        if (!current->free) total += current->size;
        current = current->next;
    }
    return total;
}

/* SMP: Der Heap hat keine eigene Sperre. Aufrufer ausserhalb von Syscalls
 * (Hauptschleife/UI auf dem BSP) und Syscalls auf Zusatzkernen (unter
 * kernel_lock) konnten ihn GLEICHZEITIG veraendern -> beschaedigte
 * Bloecke, doppelt vergebener Speicher. Die allgemeine Kernel-Sperre ist
 * rekursiv: bereits sperrende Aufrufer sind unveraendert sicher. */
/* SMP-Phase 2: statt der grossen Kernel-Sperre ein eigener Blatt-Lock (spinlock.h). Heap-Aufrufe warten damit nicht mehr auf einen Kern,
 * der die grosse Sperre lange haelt (ScanDisk, Browser ...), und blockieren sie auch nicht. heap_free_bytes()/heap_used_bytes() lesen die
 * Liste weiter OHNE Lock (nur Anzeige; Bloecke werden nie unmapped, ein Lesen mitten im Teilen/Verschmelzen liefert hoechstens einen
 * leicht veralteten Wert). */
struct spinlock g_heap_lock = SPINLOCK_INIT("heap");
void* kmalloc(size_t size) { unsigned long f = spin_lock_irqsave(&g_heap_lock); void* r = kmalloc_roh(size); spin_unlock_irqrestore(&g_heap_lock, f); return r; }
void* kmalloc_aligned(size_t size, size_t alignment) { unsigned long f = spin_lock_irqsave(&g_heap_lock); void* r = kmalloc_aligned_roh(size, alignment); spin_unlock_irqrestore(&g_heap_lock, f); return r; }
void kfree(void* ptr) { unsigned long f = spin_lock_irqsave(&g_heap_lock); kfree_roh(ptr); spin_unlock_irqrestore(&g_heap_lock, f); }

uint64_t heap_total_bytes(void) { return heap_total_size; }
