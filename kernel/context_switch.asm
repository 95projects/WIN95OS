; SPDX-License-Identifier: MPL-2.0
; Copyright (c) 2026 Quadrat
; This Source Code Form is subject to the terms of the Mozilla Public
; License, v. 2.0. If a copy of the MPL was not distributed with this
; file, You can obtain one at https://mozilla.org/MPL/2.0/.
; context_switch.asm — 64-Bit Context Switch
;
; void context_switch(uint64_t* old_rsp, uint64_t new_rsp)
;   rdi = Pointer auf old_rsp (wo der aktuelle RSP gespeichert wird)
;   rsi = new_rsp (Stack-Pointer der neuen Task)
;
; Ablauf:
;   1. RFLAGS und alle callee-saved Register auf den Stack pushen
;   2. Aktuellen RSP in *old_rsp speichern
;   3. RSP auf new_rsp setzen
;   4. Register vom neuen Stack poppen
;   5. ret → springt zum RIP der neuen Task

[BITS 64]

section .text

global context_switch
context_switch:
    ; ─── Aktuellen Kontext sichern ───
    pushfq                  ; RFLAGS
    push r15
    push r14
    push r13
    push r12
    push r11
    push r10
    push r9
    push r8
    push rbp
    push rdi
    push rsi
    push rdx
    push rcx
    push rbx
    push rax

    ; Aktuellen Stack-Pointer speichern
    mov [rdi], rsp

    ; ─── Neuen Kontext laden ───
    mov rsp, rsi            ; Stack der neuen Task

    ; Register wiederherstellen
    pop rax
    pop rbx
    pop rcx
    pop rdx
    pop rsi
    pop rdi
    pop rbp
    pop r8
    pop r9
    pop r10
    pop r11
    pop r12
    pop r13
    pop r14
    pop r15
    popfq                   ; RFLAGS

    ; ret springt zum RIP der neuen Task
    ; (liegt als nächstes auf dem Stack)
    ret

section .note.GNU-stack noalloc noexec nowrite progbits
