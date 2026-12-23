; SPDX-License-Identifier: MPL-2.0
; Copyright (c) 2026 Quadrat
; This Source Code Form is subject to the terms of the Mozilla Public
; License, v. 2.0. If a copy of the MPL was not distributed with this
; file, You can obtain one at https://mozilla.org/MPL/2.0/.
; uhr_blob.asm — bindet das fertig gebaute Programm Uhr (build/uhr.elf) fest in KERNEL.BIN ein.
; Gestartet wird es aus dem Speicher (kernel/uhr_einbau.c, elf_load_and_run_speicher), nicht von einer Datei.
[BITS 64]

section .rodata

global uhr_elf_start
global uhr_elf_ende

align 16
uhr_elf_start:
incbin "build/uhr.elf"
uhr_elf_ende:

section .note.GNU-stack noalloc noexec nowrite progbits
