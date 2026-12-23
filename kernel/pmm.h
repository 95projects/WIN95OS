/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef PMM_H
#define PMM_H

#include <stdint.h>
#include "../include/boot_info.h"

/*
 * Physical Memory Manager — Bitmap-basiert
 *
 * Verwaltet physische 4-KB-Seiten mit einer Bitmap.
 * Bit = 0 → Seite frei
 * Bit = 1 → Seite belegt
 */

#define PAGE_SIZE 4096

void     pmm_init(struct boot_info* binfo, uint64_t kernel_start, uint64_t kernel_end);
void*    pmm_alloc_page(void);
void     pmm_free_page(void* addr);

/* Mehrere ZUSAMMENHAENGENDE Seiten auf einmal — der normale
 * dma_alloc()-Bump-Pfad (dma.c) holt bei Bedarf immer nur genau eine
 * einzelne Seite nach und kann deshalb grundsaetzlich keine Anfrage
 * groesser als eine Seite bedienen (echter Bug, gefunden beim ersten
 * RTL8139-Testlauf: der ~9,8-KB-Ringpuffer liess sich nie allozieren).
 * Lineare Bitmap-Suche nach einem zusammenhaengenden freien Lauf —
 * fuer die seltenen, kleinen Mehrseiten-Anfragen dieses Projekts
 * (ein paar Handvoll pro Netzwerktreiber-Start) voellig ausreichend,
 * kein Effizienzproblem. */
void*    pmm_alloc_pages(uint64_t anzahl);
void*    pmm_alloc_pages_ab(uint64_t anzahl, uint64_t min_addr);
int      pmm_seite_beanspruchen(uint64_t phys);
uint64_t pmm_niedrig_ende_adresse(void);   /* Ende des Speichers unterhalb 4 GB (Identitaetsabbildung des Kerns) */
int      pmm_ist_kernelbild(uint64_t phys);   /* physische Seite gehoert zum Kernabbild (wird nie ueber die Identitaetsabbildung benutzt) */
void     pmm_free_pages_range(void* addr, uint64_t anzahl);

/* RAM ueber 4 GB (siehe pmm.c): Der normale Allokator oben vergibt NUR Seiten unterhalb von 4 GB (DMA-sicher). Programmspeicher
 * darf mit pmm_alloc_page_hoch() nach oben ausweichen (Rueckfall: pmm_alloc_pages_ab(1, min_addr_niedrig)). */
void*    pmm_alloc_page_hoch(uint64_t min_addr_niedrig);

/* Bausteine der Initialisierung (oeffentlich, damit der Rechnertest tools/pmm_test sie mit nachgestellten Speicherkarten pruefen kann) */
struct pmm_bereich { uint64_t start, ende; };
int pmm_bitmap_platz_suchen(const struct boot_info* b, uint64_t bytes, uint64_t kernel_start, uint64_t kernel_end, uint64_t* out);
int pmm_hoch_bereiche_bilden(const struct boot_info* b, uint64_t obergrenze, struct pmm_bereich* out, int max);
int      pmm_hoch_bereich(int i, uint64_t* start, uint64_t* ende);     /* i-ter abbildbarer Bereich ueber 4 GB (2-MB-ausgerichtet) */
void     pmm_hoch_seiten_freigeben(uint64_t start, uint64_t ende);     /* nach dem Abbilden aufrufen */

uint64_t pmm_free_pages(void);
uint64_t pmm_total_pages(void);   /* Ausdehnung des Adressraums (Bitmap), NICHT der Arbeitsspeicher: enthaelt das PCI-Loch */
uint64_t pmm_ram_pages(void);     /* echter Arbeitsspeicher laut EFI-Speicherkarte (fuer Anzeigen) */
uint64_t pmm_used_pages(void);

#endif /* PMM_H */
