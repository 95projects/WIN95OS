; SPDX-License-Identifier: MPL-2.0
; Copyright (c) 2026 Quadrat
; This Source Code Form is subject to the terms of the Mozilla Public
; License, v. 2.0. If a copy of the MPL was not distributed with this
; file, You can obtain one at https://mozilla.org/MPL/2.0/.
bits 16
org 0x7C00
    cli
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov sp, 0x7000
    ; AP-Code nach 0x8000 kopieren
    mov si, apcode
    mov di, 0x8000
    mov cx, apend - apcode
    rep movsb
    lgdt [gdtr]
    mov eax, cr0
    or al, 1
    mov cr0, eax
    jmp 0x08:pm
bits 32
pm:
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov dword [0xFEE000F0], 0x1FF         ; LAPIC aktivieren
    mov eax, [0xFEE00020]
    shr eax, 24
    mov [0x520], eax                      ; BSP-ID
    ; INIT
    mov dword [0xFEE00310], 0x01000000
    mov dword [0xFEE00300], 0x4500
    ; SIPI Vektor 8
    mov dword [0xFEE00310], 0x01000000
    mov dword [0xFEE00300], 0x4608
.w1:
    cmp dword [0x500], 0xAA55
    jne .w1
    ; IPI an AP, Vektor 0x50
    mov dword [0xFEE00310], 0x01000000
    mov dword [0xFEE00300], 0x0050
.w2:
    cmp dword [0x504], 1
    jne .w2
    mov dword [0x508], 0xD0D0
    cli
    hlt
gdt:
    dq 0
    dq 0x00CF9A000000FFFF
    dq 0x00CF92000000FFFF
gdtr:
    dw 23
    dd gdt
bits 16
apcode:
    cli
    xor ax, ax
    mov ds, ax
    lgdt [gdtr]
    mov eax, cr0
    or al, 1
    mov cr0, eax
    jmp 0x08:0x8000 + (appm - apcode)
bits 32
appm:
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov esp, 0x6000
    mov dword [0x500], 0xAA55
    mov dword [0xFEE000F0], 0x1FF
    mov eax, [0xFEE00020]
    shr eax, 24
    mov [0x50C], eax                      ; AP-ID
    ; IDT mit Eintrag 0x50 bei 0x6800
    mov eax, 0x8000 + (aphandler - apcode)
    mov edi, 0x6800 + 0x50 * 8
    mov word [edi], ax
    mov word [edi + 2], 0x08
    mov word [edi + 4], 0x8E00
    shr eax, 16
    mov word [edi + 6], ax
    mov word [0x6700], 0x7FF
    mov dword [0x6702], 0x6800
    lidt [0x6700]
    sti
.l:
    hlt
    jmp .l
aphandler:
    mov dword [0x504], 1
    mov dword [0xFEE000B0], 0
    iretd
apend:

times 510 - ($ - $$) db 0
dw 0xAA55
