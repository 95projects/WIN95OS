; SPDX-License-Identifier: MPL-2.0
; Copyright (c) 2026 Quadrat
; This Source Code Form is subject to the terms of the Mozilla Public
; License, v. 2.0. If a copy of the MPL was not distributed with this
; file, You can obtain one at https://mozilla.org/MPL/2.0/.
; isr_stubs.asm — 64-Bit ISR Entry Points
;
; Jeder Interrupt braucht einen ASM-Stub der:
; 1. (optional) einen Dummy Error Code pusht
; 2. Die Interrupt-Nummer pusht
; 3. Alle Register sichert
; 4. Den C-Handler aufruft
; 5. Alles wiederherstellt und IRETQ ausführt

[BITS 64]

section .text

; Macro für ISRs OHNE Error Code (CPU pusht keinen)
%macro ISR_NO_ERR 1
global isr%1
isr%1:
    push qword 0            ; Dummy Error Code
    push qword %1           ; Interrupt-Nummer
    jmp isr_common
%endmacro

; Macro für ISRs MIT Error Code (CPU pusht bereits einen)
%macro ISR_ERR 1
global isr%1
isr%1:
    push qword %1           ; Interrupt-Nummer (Error Code ist schon da)
    jmp isr_common
%endmacro

; ═══════════════════════════════════════════
; CPU Exceptions (0-31)
; ═══════════════════════════════════════════
ISR_NO_ERR 0    ; #DE  Division by Zero
ISR_NO_ERR 1    ; #DB  Debug
ISR_NO_ERR 2    ;      NMI
ISR_NO_ERR 3    ; #BP  Breakpoint
ISR_NO_ERR 4    ; #OF  Overflow
ISR_NO_ERR 5    ; #BR  Bound Range
ISR_NO_ERR 6    ; #UD  Invalid Opcode
ISR_NO_ERR 7    ; #NM  Device Not Available
ISR_ERR    8    ; #DF  Double Fault
ISR_NO_ERR 9    ;      Coprocessor Segment Overrun
ISR_ERR    10   ; #TS  Invalid TSS
ISR_ERR    11   ; #NP  Segment Not Present
ISR_ERR    12   ; #SS  Stack-Segment Fault
ISR_ERR    13   ; #GP  General Protection Fault
ISR_ERR    14   ; #PF  Page Fault
ISR_NO_ERR 15   ;      Reserved
ISR_NO_ERR 16   ; #MF  x87 Floating-Point
ISR_ERR    17   ; #AC  Alignment Check
ISR_NO_ERR 18   ; #MC  Machine Check
ISR_NO_ERR 19   ; #XF  SIMD Floating-Point
ISR_NO_ERR 20   ; #VE  Virtualization
ISR_ERR    21   ; #CP  Control Protection
ISR_NO_ERR 22
ISR_NO_ERR 23
ISR_NO_ERR 24
ISR_NO_ERR 25
ISR_NO_ERR 26
ISR_NO_ERR 27
ISR_NO_ERR 28
ISR_NO_ERR 29
ISR_NO_ERR 30
ISR_NO_ERR 31

; ═══════════════════════════════════════════
; Hardware IRQs (32-47) — nach PIC-Remap
; ═══════════════════════════════════════════
ISR_NO_ERR 32   ; IRQ0:  PIT Timer
ISR_NO_ERR 33   ; IRQ1:  Tastatur
ISR_NO_ERR 34   ; IRQ2:  Kaskade (Slave PIC)
ISR_NO_ERR 35   ; IRQ3:  COM2
ISR_NO_ERR 36   ; IRQ4:  COM1
ISR_NO_ERR 37   ; IRQ5:  LPT2
ISR_NO_ERR 38   ; IRQ6:  Floppy
ISR_NO_ERR 39   ; IRQ7:  LPT1 / Spurious
ISR_NO_ERR 40   ; IRQ8:  RTC
ISR_NO_ERR 41   ; IRQ9:  ACPI
ISR_NO_ERR 42   ; IRQ10: frei
ISR_NO_ERR 43   ; IRQ11: frei
ISR_NO_ERR 44   ; IRQ12: PS/2 Maus
ISR_NO_ERR 45   ; IRQ13: FPU
ISR_NO_ERR 46   ; IRQ14: Primary ATA
ISR_NO_ERR 47   ; IRQ15: Secondary ATA

; ═══════════════════════════════════════════
; Minimal-SMP, Schritt B: lokaler Verdraengungs-
; Timer zusaetzlicher Kerne (siehe apic.h/idt.c)
; ═══════════════════════════════════════════
ISR_NO_ERR 81

; SMP-Phase 2: IPI (Aufwecken / TLB-Shootdown), siehe smp.c
ISR_NO_ERR 82

; ═══════════════════════════════════════════
; Gemeinsamer ISR-Handler
; ═══════════════════════════════════════════
extern isr_handler

global isr_common
isr_common:
    ; Register sichern (in der Reihenfolge von struct interrupt_frame)
    push rax
    push rbx
    push rcx
    push rdx
    push rsi
    push rdi
    push rbp
    push r8
    push r9
    push r10
    push r11
    push r12
    push r13
    push r14
    push r15

    ; Pointer auf den Interrupt-Frame als Parameter
    mov rdi, rsp
    
    ; 16-Byte Stack-Alignment sicherstellen (System V ABI)
    mov rbp, rsp
    and rsp, ~0xF
    
    call isr_handler
    
    mov rsp, rbp

    ; Register wiederherstellen
    pop r15
    pop r14
    pop r13
    pop r12
    pop r11
    pop r10
    pop r9
    pop r8
    pop rbp
    pop rdi
    pop rsi
    pop rdx
    pop rcx
    pop rbx
    pop rax

    ; Error Code und Interrupt-Nummer vom Stack entfernen
    add rsp, 16

    iretq

section .note.GNU-stack noalloc noexec nowrite progbits
