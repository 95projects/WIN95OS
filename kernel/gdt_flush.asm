; SPDX-License-Identifier: MPL-2.0
; Copyright (c) 2026 Quadrat
; This Source Code Form is subject to the terms of the Mozilla Public
; License, v. 2.0. If a copy of the MPL was not distributed with this
; file, You can obtain one at https://mozilla.org/MPL/2.0/.
; gdt_flush.asm — 64-Bit GDT laden und Segmente neu setzen

[BITS 64]

section .text

; void gdt_flush(uint64_t gdtr_ptr)
; rdi = Pointer auf GDT-Descriptor
global gdt_flush
gdt_flush:
    lgdt [rdi]

    ; Daten-Segmente neu laden (Kernel Data = 0x10)
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax

    ; Code-Segment per Far Return neu laden
    ; Wir pushen das neue CS und die Rücksprungadresse
    pop rdi             ; Rücksprungadresse sichern
    push 0x08           ; Kernel Code Segment
    push rdi            ; Rücksprungadresse
    retfq               ; Far Return → lädt CS mit 0x08

; void tss_flush(uint16_t selector)
; di = TSS Selector
global tss_flush
tss_flush:
    ltr di
    ret

section .note.GNU-stack noalloc noexec nowrite progbits
