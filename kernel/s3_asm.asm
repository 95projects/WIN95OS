; SPDX-License-Identifier: MPL-2.0
; Copyright (c) 2026 Quadrat
; This Source Code Form is subject to the terms of the Mozilla Public
; License, v. 2.0. If a copy of the MPL was not distributed with this
; file, You can obtain one at https://mozilla.org/MPL/2.0/.
; s3_asm.asm — Ruhezustand (ACPI S3): CPU-Zustand sichern/zurueckholen und Aufwach-Stub
;
; Ablauf beim Aufwachen (siehe s3.c):
;   Firmware springt (Real Mode, 32-Bit-FirmwareWakingVector) an S3_WAKE_PHYS
;   -> s3_stub_start: Real Mode -> Protected Mode -> Long Mode (mit den Seitentabellen
;   des Kernels, CR3 steht in s3_patch_cr3) -> s3_ctx_restore(ctx) -> Rueckkehr aus
;   s3_ctx_save() mit Rueckgabewert 1.
;
; Der Stub wird von s3.c unveraendert an S3_WAKE_PHYS kopiert. Er referenziert sich nur
; ueber Label-Differenzen (kein Linker-Eingriff noetig, anders als ap_trampoline.asm).

%define S3_WAKE_PHYS 0x7000
%define A(x) (S3_WAKE_PHYS + ((x) - s3_stub_start))

; Offsets in struct s3_ctx (s3.c) — MUSS uebereinstimmen
%define C_RBX 0
%define C_RBP 8
%define C_R12 16
%define C_R13 24
%define C_R14 32
%define C_R15 40
%define C_RSP 48
%define C_RIP 56
%define C_CR0 64
%define C_CR3 72
%define C_CR4 80
%define C_GDT 88
%define C_IDT 104
%define C_TR  120

section .text

; ───────── int s3_ctx_save(struct s3_ctx* ctx) ─────────
; Wie setjmp: gibt 0 zurueck; nach s3_ctx_restore() "kehrt" sie ein zweites Mal mit 1 zurueck.
[BITS 64]
global s3_ctx_save
s3_ctx_save:
    mov [rdi + C_RBX], rbx
    mov [rdi + C_RBP], rbp
    mov [rdi + C_R12], r12
    mov [rdi + C_R13], r13
    mov [rdi + C_R14], r14
    mov [rdi + C_R15], r15
    mov rax, [rsp]
    mov [rdi + C_RIP], rax
    lea rax, [rsp + 8]
    mov [rdi + C_RSP], rax
    mov rax, cr0
    mov [rdi + C_CR0], rax
    mov rax, cr3
    mov [rdi + C_CR3], rax
    mov rax, cr4
    mov [rdi + C_CR4], rax
    sgdt [rdi + C_GDT]
    sidt [rdi + C_IDT]
    xor eax, eax
    str ax
    mov [rdi + C_TR], rax
    xor eax, eax
    ret

; ───────── void s3_ctx_restore(struct s3_ctx* ctx)  (kehrt nie zurueck) ─────────
; Laeuft auf einem beliebigen gueltigen Stack (Stub-Stack bzw. AP-Boot-Stack), mit
; eingeschaltetem Long Mode und den Kernel-Seitentabellen.
global s3_ctx_restore
s3_ctx_restore:
    cli
    lgdt [rdi + C_GDT]
    lidt [rdi + C_IDT]
    mov rax, [rdi + C_CR3]
    mov cr3, rax
    mov rax, [rdi + C_CR4]
    mov cr4, rax
    mov rax, [rdi + C_CR0]
    mov cr0, rax
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax
    lea rax, [rel .cs_neu]
    push qword 0x08
    push rax
    retfq
.cs_neu:
    mov rbx, [rdi + C_RBX]
    mov rbp, [rdi + C_RBP]
    mov r12, [rdi + C_R12]
    mov r13, [rdi + C_R13]
    mov r14, [rdi + C_R14]
    mov r15, [rdi + C_R15]
    mov rsp, [rdi + C_RSP]
    mov eax, 1
    jmp qword [rdi + C_RIP]

; ───────── Aufwach-Stub (wird nach S3_WAKE_PHYS kopiert) ─────────
global s3_stub_start
global s3_stub_end
global s3_patch_cr3
global s3_patch_ctx
global s3_patch_restore

s3_stub_start:
[BITS 16]
    cli
    ; OVMF (EDK2) springt nicht zwingend im echten Real Mode an, sondern kann in einem
    ; 16-Bit-Codesegment mit eingeschaltetem Schutzmodus/Paging ankommen (gesehen in QEMU:
    ; CS=0x28, #GP bei "mov ss, ax" mit Null-Selektor). Deshalb zuerst auf echten Real Mode
    ; normalisieren: erst Paging aus (beendet dabei auch den Long Mode), dann PE aus.
    mov eax, cr0
    and eax, 0x7FFFFFFF
    mov cr0, eax
    and eax, 0xFFFFFFFE
    mov cr0, eax
    jmp 0x0000:A(s3_real)
s3_real:
    cld
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov sp, S3_WAKE_PHYS + 0xF00
    mov dx, 0x3F8
    mov al, 'S'
    out dx, al
    lgdt [A(s3_gdt_desc)]
    mov eax, cr0
    or eax, 1
    mov cr0, eax
    jmp dword 0x08:A(s3_pm32)

[BITS 32]
s3_pm32:
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov esp, S3_WAKE_PHYS + 0xF00
    mov dx, 0x3F8
    mov al, '3'
    out dx, al
    mov eax, cr4
    or eax, 0x20                    ; PAE
    mov cr4, eax
    mov eax, [A(s3_patch_cr3)]
    mov cr3, eax
    mov ecx, 0xC0000080             ; EFER
    rdmsr
    or eax, (1 << 8) | (1 << 11)    ; LME + NXE
    wrmsr
    mov eax, cr0
    or eax, 0x80010001              ; PG + WP + PE
    mov cr0, eax
    jmp 0x18:A(s3_lm64)

[BITS 64]
s3_lm64:
    mov dx, 0x3F8
    mov al, '6'
    out dx, al
    mov esp, S3_WAKE_PHYS + 0xF00
    mov edi, A(s3_patch_ctx)
    mov rdi, [rdi]
    mov eax, A(s3_patch_restore)
    mov rax, [rax]
    jmp rax

align 8
s3_gdt:
    dq 0
    dq 0x00CF9A000000FFFF           ; 0x08: 32-Bit-Code
    dq 0x00CF92000000FFFF           ; 0x10: Daten
    dq 0x00AF9A000000FFFF           ; 0x18: 64-Bit-Code
s3_gdt_desc:
    dw 4 * 8 - 1
    dd A(s3_gdt)
align 8
s3_patch_cr3:     dq 0
s3_patch_ctx:     dq 0
s3_patch_restore: dq 0
s3_stub_end:

section .note.GNU-stack noalloc noexec nowrite progbits
