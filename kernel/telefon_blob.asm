; SPDX-License-Identifier: MPL-2.0
; Copyright (c) 2026 Quadrat
; This Source Code Form is subject to the terms of the Mozilla Public
; License, v. 2.0. If a copy of the MPL was not distributed with this
; file, You can obtain one at https://mozilla.org/MPL/2.0/.
; telefon_blob.asm — bindet das fertig gebaute Programm Telefon (build/telefon.elf) fest in KERNEL.BIN ein.
; Gestartet wird es aus dem Speicher (kernel/telefon_einbau.c, elf_load_and_run_speicher), nicht von einer Datei.
[BITS 64]

section .rodata

global telefon_elf_start
global telefon_elf_ende

align 16
telefon_elf_start:
incbin "build/telefon.elf"
telefon_elf_ende:

section .note.GNU-stack noalloc noexec nowrite progbits
