; SPDX-License-Identifier: MPL-2.0
; Copyright (c) 2026 Quadrat
; This Source Code Form is subject to the terms of the Mozilla Public
; License, v. 2.0. If a copy of the MPL was not distributed with this
; file, You can obtain one at https://mozilla.org/MPL/2.0/.
bits 16
org 0x1000
RES equ 0x600
start:
  cli
  xor ax,ax
  mov ds,ax
  mov es,ax
  mov ss,ax
  mov sp,0x7000
  lgdt [gdtr]
  mov eax,cr0
  or al,1
  mov cr0,eax
  jmp dword 0x08:pm32
bits 32
pm32:
  mov ax,0x10
  mov ds,ax
  mov es,ax
  mov ss,ax
  mov esp,0x7000
  mov edi,0x10000
  xor eax,eax
  mov ecx,0x1400
  rep stosd
  mov dword [0x10000], 0x11007
  mov dword [0x11000], 0x12007
  mov dword [0x11008], 0x13007
  mov dword [0x12000], 0x87
  mov dword [0x12008], 0x200087
  mov dword [0x13000], 0x14007
  mov dword [0x14000], 0x300007
  mov dword [0x14008], 0x301007
  mov dword [0x1400C], 0x80000000
  ; TSS
  mov dword [0x8004], 0x9000
  mov eax,cr4
  or eax,0x20
  mov cr4,eax
  mov eax,0x10000
  mov cr3,eax
  mov ecx,0xC0000080
  rdmsr
  or eax,0x901
  wrmsr
  mov eax,cr0
  or eax,0x80000000
  mov cr0,eax
  jmp dword 0x18:lm64
bits 64
%macro SETGATE 3
  mov rax, %2
  mov rdi, 0x20000 + %1*16
  mov [rdi], ax
  mov word [rdi+2], 0x18
  mov byte [rdi+4], 0
  mov byte [rdi+5], %3
  shr rax,16
  mov [rdi+6], ax
  shr rax,16
  mov [rdi+8], eax
  mov dword [rdi+12], 0
%endmacro
lm64:
  mov ax,0x20
  mov ds,ax
  mov es,ax
  mov ss,ax
  mov rsp,0x7000
  lidt [rel idtr]
  mov ax,0x38
  ltr ax
  SETGATE 0x80, h80, 0xEE
  SETGATE 14, hpf, 0x8E
  SETGATE 13, hgp, 0x8E
  mov qword [RES+0xF8], 0x6C6D          ; Long Mode erreicht
  mov rax, 0x1122334455667788
  mov [RES+0x00], rax
  mov rax, 0xFFFFFFFFFFFFFFFF
  mov rcx, rax
  mul rcx
  mov [RES+0x08], rax
  mov [RES+0x10], rdx
  mov rdx, 1
  xor eax, eax
  mov rcx, 3
  div rcx
  mov [RES+0x18], rax
  mov [RES+0x20], rdx
  mov rdx, -1
  mov rax, -7
  mov rcx, 2
  idiv rcx
  mov [RES+0x28], rax
  mov [RES+0x30], rdx
  mov r9, 0x10
  add r9, r9
  mov [RES+0x38], r9
  mov rsi, -1
  mov sil, 0x5a
  mov [RES+0x40], rsi
  mov dword [RES+0x100], 0x80000000
  movsxd rax, dword [RES+0x100]
  mov [RES+0x48], rax
  mov rax, 0x40000000
  mov rbx, 0xABCD1234ABCD1234
  mov [rax], rbx
  mov rcx, [rax]
  mov [RES+0x50], rcx
  mov rcx, [0x300000]
  mov [RES+0x58], rcx
  ; NX-Seite ausfuehren
  mov rax, 0x40001000
  mov byte [rax], 0xC3
  call rax
resume_pf:
  mov rax, [RES+0x88]
  mov [RES+0x60], rax
  mov rax, [RES+0x90]
  mov [RES+0x68], rax
  mov rax, 0x40002000
  mov rbx, [rax]
resume_pf2:
  mov rax, 0x1122334455667788
  bswap rax
  mov [RES+0xE0], rax
  mov rax, 0xF0F0F0F0F0F0F0F0
  popcnt rcx, rax
  mov [RES+0xE8], rcx
  mov qword [0x6100], 1
  mov qword [0x6108], 2
  mov rax, 1
  mov rdx, 2
  mov rbx, 0xAA
  mov rcx, 0xBB
  cmpxchg16b [0x6100]
  mov rax, [0x6100]
  mov [RES+0x110], rax
  mov rax, [0x6108]
  mov [RES+0x118], rax
  setz al
  movzx rax, al
  mov [RES+0x108], rax
  mov rax, [rel datum]
  mov [RES+0x120], rax
  mov rax, 0x2222222222222222
  push rax
  pop rbx
  call fn
  mov [RES+0x128], rbx
  mov rax, 5
  mov rbx, 7
  cmp rax, rbx
  cmovl rax, rbx
  mov [RES+0x130], rax
  mov rax, 1
  shl rax, 63
  shr rax, 62
  mov [RES+0x138], rax
  mov rax, -16
  sar rax, 2
  mov [RES+0x140], rax
  mov r8, 0x99
  mov rax, 0x11
  xchg r8, rax
  mov [RES+0x148], rax
  lea rdi, [RES+0x200]
  mov rax, 0x0102030405060708
  mov ecx, 4
  rep stosq
  mov rax, [RES+0x218]
  mov [RES+0x158], rax
  mov qword [0x6000], 0xFEEDFACE
  mov qword [0x6200], 0xCAFEBABE
  mov ecx, 0xC0000101
  mov eax, 0x6000
  xor edx, edx
  wrmsr
  mov ecx, 0xC0000102
  mov eax, 0x6200
  wrmsr
  mov rax, [gs:0]
  mov [RES+0x160], rax
  swapgs
  mov rax, [gs:0]
  mov [RES+0x168], rax
  swapgs
  ; SYSCALL einrichten und nach Ring 3
  mov ecx, 0xC0000081
  xor eax, eax
  mov edx, 0x00200018
  wrmsr
  mov ecx, 0xC0000082
  mov eax, sysh
  xor edx, edx
  wrmsr
  mov ecx, 0xC0000084
  mov eax, 0x200
  xor edx, edx
  wrmsr
  mov rsp, 0x7800
  mov rcx, user
  mov r11, 0x202
  db 0x48,0x0F,0x07            ; o64 sysret
datum: dq 0x0123456789ABCDEF
fn:
  add rbx, 1
  ret
user:
  mov rax, 0x1111
  syscall
  mov [RES+0xC8], rax
  mov qword [RES+0xD0], 0x3333
  int 0x80
  mov qword [RES+0xD8], 0x4444
  hlt
sysh:
  mov [RES+0xB0], rcx
  mov [RES+0xB8], r11
  mov qword [RES+0xC0], 0x5C5C
  db 0x48,0x0F,0x07
h80:
  mov rax, [rsp+8]
  mov [RES+0x70], rax
  mov rax, [rsp+24]
  mov [RES+0x78], rax
  mov qword [RES+0x80], 0x8080
  iretq
hpf:
  mov rax, [rsp]
  mov [RES+0x88], rax
  mov rax, cr2
  mov [RES+0x90], rax
  add rsp, 8
  mov rax, [pfcount]
  inc qword [pfcount]
  mov rbx, resume_pf
  test rax, rax
  jz .s
  mov rbx, resume_pf2
.s:
  mov [rsp], rbx
  iretq
pfcount: dq 0
hgp:
  mov rax, [rsp]
  mov [RES+0xA0], rax
  mov qword [RES+0xA8], 0xD0D0D0D0
  hlt
  jmp $
align 8
gdt:
  dq 0
  dq 0x00CF9A000000FFFF
  dq 0x00CF92000000FFFF
  dq 0x00AF9A000000FFFF
  dq 0x00CF92000000FFFF
  dq 0x00CFF2000000FFFF
  dq 0x00AFFA000000FFFF
  dw 0x67, 0x8000
  db 0, 0x89, 0, 0
  dd 0, 0
gdt_end:
gdtr: dw gdt_end - gdt - 1
      dd gdt
idtr: dw 256*16-1
      dq 0x20000
