; SPDX-License-Identifier: MPL-2.0
; Copyright (c) 2026 Quadrat
; This Source Code Form is subject to the terms of the Mozilla Public
; License, v. 2.0. If a copy of the MPL was not distributed with this
; file, You can obtain one at https://mozilla.org/MPL/2.0/.
; qjs_stack.asm — Funktion auf einem anderen Stack aufrufen (QuickJS braucht viel Platz, Kernel-Tasks haben nur 64 KB)
;
; void qjs_stack_wechsel(void (*fn)(void*), void* arg, void* stack_oben)
;   rdi = fn, rsi = arg, rdx = oberes Ende des neuen Stacks
; Der Rueckweg (auch per __builtin_longjmp aus abort()) stellt rsp/rbp der aufrufenden Task wieder her.

[BITS 64]
section .text

global qjs_stack_wechsel
qjs_stack_wechsel:
    push rbp
    mov rbp, rsp
    mov rsp, rdx
    and rsp, -16
    mov rax, rdi
    mov rdi, rsi
    call rax
    mov rsp, rbp
    pop rbp
    ret

section .note.GNU-stack noalloc noexec nowrite progbits
