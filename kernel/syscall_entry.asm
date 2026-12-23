; SPDX-License-Identifier: MPL-2.0
; Copyright (c) 2026 Quadrat
; This Source Code Form is subject to the terms of the Mozilla Public
; License, v. 2.0. If a copy of the MPL was not distributed with this
; file, You can obtain one at https://mozilla.org/MPL/2.0/.
; syscall_entry.asm — INT 0x80 Syscall Entry Point
;
; User-Mode-Programme rufen INT 0x80 auf mit:
;   RAX = Syscall-Nummer
;   RDI = Arg1, RSI = Arg2, RDX = Arg3
;   R10 = Arg4, R8 = Arg5, R9 = Arg6
;
; Rückgabewert in RAX.

[BITS 64]

section .text

extern syscall_handler

extern isr_common
global syscall_entry
syscall_entry:
    ; 32-Bit-Linux-Programm (CS = 0x3B)? Dann ueber den allgemeinen Interrupt-Weg (idt.c -> linux_syscall32)
    cmp qword [rsp+8], 0x3B
    jne .nativ
    push qword 0
    push qword 0x80
    jmp isr_common
.nativ:
    ; Register sichern (die nicht als Argumente gebraucht werden)
    push rbx
    push rcx
    push rbp
    push r11
    push r12
    push r13
    push r14
    push r15

    ; Syscall-Handler aufrufen (System V ABI)
    ; Argumente umordnen:
    ;   RDI = num (war in RAX)
    ;   RSI = arg1 (war in RDI)
    ;   RDX = arg2 (war in RSI)
    ;   RCX = arg3 (war in RDX)
    ;   R8  = arg4 (war in R10)
    ;   R9  = arg5 (war in R8)

    mov r15, rdi        ; arg1 sichern
    mov rdi, rax        ; num = RAX
    mov r14, rsi        ; arg2 sichern
    mov rsi, r15        ; arg1 = RDI (gesichert)
    mov r13, rdx        ; arg3 sichern
    mov rdx, r14        ; arg2 = RSI (gesichert)
    mov rcx, r13        ; arg3 = RDX (gesichert)
    mov r12, r8         ; arg5 sichern
    mov r8, r10         ; arg4 = R10
    mov r9, r12         ; arg5 = R8 (gesichert)

    ; Stack 16-Byte-aligned halten
    mov rbp, rsp
    and rsp, ~0xF
    
    call syscall_handler
    
    mov rsp, rbp

    ; RAX enthält den Rückgabewert

    ; Register wiederherstellen
    pop r15
    pop r14
    pop r13
    pop r12
    pop r11
    pop rbp
    pop rcx
    pop rbx

    iretq

section .note.GNU-stack noalloc noexec nowrite progbits
