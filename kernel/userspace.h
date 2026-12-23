/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef USERSPACE_H
#define USERSPACE_H

#include <stdint.h>

/*
 * User-Space Speicherverwaltung
 *
 * Jeder Prozess bekommt sein eigenes PML4 (Page Directory).
 *
 * Adressraum-Layout:
 *   0x0000000000000000 - 0x00007FFFFFFFFFFF  User-Space (pro Prozess)
 *   0xFFFF800000000000 - 0xFFFFFFFFFFFFFFFF  Kernel-Space (in allen gleich)
 *
 * User-Space Layout:
 *   0x0000000000400000  Programm-Code (.text) — ELF-Ladeadresse
 *   0x0000000000600000  Programm-Daten (.data, .bss)
 *   0x00000000F0000000  User-Heap (wächst nach oben)
 *   0x00007FFFFFFFE000  User-Stack (wächst nach unten)
 *   0x00007FFFFFFFD000  Stack-Guard-Page (unmapped)
 */

#define USER_CODE_BASE   0x0000000000400000ULL
#define USER_DATA_BASE   0x0000000000600000ULL
#define USER_HEAP_BASE   0x00000000F0000000ULL
#define USER_STACK_TOP   0x00007FFFFFFFE000ULL
#define USER_STACK_GUARD 0x00007FFFFFFFD000ULL
#define USER_STACK_SIZE  (16 * 4096)  /* 64 KB User-Stack */

#define KERNEL_BASE      0xFFFF800000000000ULL

/* Page-Flags */
#define PAGE_PRESENT   (1ULL << 0)
#define PAGE_WRITABLE  (1ULL << 1)
#define PAGE_GEMEINSAM (1ULL << 10)  /* frei verfuegbares Bit: Seite gehoert einem gemeinsamen Speicherobjekt (nicht mit dem Adressraum freigeben, beim fork teilen) */
#define PAGE_USER      (1ULL << 2)   /* Ring 3 darf zugreifen */
#define PAGE_NX        (1ULL << 63)  /* Nicht ausführbar */
#define PAGE_KEINZUGRIFF (1ULL << 11)  /* frei verfuegbares Bit: Windows-Programm hat PAGE_NOACCESS gesetzt (nur fuer VirtualQuery gemerkt;
                                        * Ring 3 darf die Seite weiter lesen - bekannte Einschraenkung, siehe linux_abi.c PROT_NONE) */

/* Neues PML4 erstellen mit Kernel-Mappings */
uint64_t* userspace_create_address_space(void);

/* PML4 und alle zugehörigen Tabellen freigeben */
void userspace_destroy_address_space(uint64_t* pml4);

/* Seite im User-Space mappen */
void userspace_map_page(uint64_t* pml4, uint64_t virt, uint64_t phys, uint64_t flags);

/* Mehrere Seiten mappen */
void userspace_map_range(uint64_t* pml4, uint64_t virt_start,
                         uint64_t phys_start, uint64_t size, uint64_t flags);

/* Seite unmappen und physischen Speicher freigeben */
void userspace_unmap_page(uint64_t* pml4, uint64_t virt);

/* User-Stack einrichten (mit Guard Page) */
void userspace_setup_stack(uint64_t* pml4);

/* Prüfen ob eine virtuelle Adresse im User-Space liegt */
int userspace_is_user_address(uint64_t addr);

/* Pointer aus dem User-Space validieren */
int userspace_validate_pointer(uint64_t* pml4, uint64_t addr, uint64_t size, int write);

/* User-Heap (SYS_ALLOC): 'pages' genullte Seiten, 0 bei Fehler */
uint64_t userspace_heap_alloc(uint64_t* pml4, uint64_t pages);
uint64_t userspace_pte_lesen(uint64_t* pml4, uint64_t virt);
uint64_t userspace_virt_to_phys(uint64_t* pml4, uint64_t virt);   /* 0 = nicht abgebildet */

uint64_t* userspace_klonen(uint64_t* src);   /* fork: Kopie des ganzen Benutzeradressraums */
int userspace_protect_page(uint64_t* pml4, uint64_t virt, uint64_t flags);
int userspace_seite_teilen(uint64_t phys);   /* geteilte Nur-Lese-Seite: weiteren Besitzer eintragen */

/* NX-Bit-Unterstützung prüfen und aktivieren */
int userspace_init_nx(void);

#endif /* USERSPACE_H */
