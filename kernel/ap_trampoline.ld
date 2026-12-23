/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * Mini-Linker-Skript NUR fuer ap_trampoline.asm (Minimal-SMP,
 * Schritt A — siehe SMP_STATUS.md und den Kopfkommentar in
 * ap_trampoline.asm fuer die volle Begruendung).
 *
 * Der Hauptkernel linkt bei 0xFFFFFFFF80000000 — viel zu hoch fuer
 * die 16-/32-Bit-Adressfelder in Realmode-/Uebergangscode. Dieses
 * Skript linkt STATTDESSEN bei der tatsaechlichen Zieladresse
 * (0x8000), bei der der Local APIC diesen Code beim Aufwecken eines
 * Kerns ausfuehrt — dort passen alle internen Adressen bequem.
 *
 * 0x8000 MUSS mit AP_TRAMPOLINE_ZIEL_PHYS in ap_trampoline.asm UND
 * smp.c uebereinstimmen — keine automatische Pruefung dafuer.
 */
ENTRY(ap_trampoline_start)
OUTPUT_FORMAT(elf64-x86-64)

SECTIONS {
    . = 0x8000;
    .text : { *(.text) }
    /DISCARD/ : { *(.note.GNU-stack) }
}
