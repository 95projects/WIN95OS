; SPDX-License-Identifier: MPL-2.0
; Copyright (c) 2026 Quadrat
; This Source Code Form is subject to the terms of the Mozilla Public
; License, v. 2.0. If a copy of the MPL was not distributed with this
; file, You can obtain one at https://mozilla.org/MPL/2.0/.
bits 16
org 0x1000
%macro DESC 4
  dw (%2) & 0xFFFF
  dw (%1) & 0xFFFF
  db ((%1) >> 16) & 0xFF
  db %3
  db (((%2) >> 16) & 0xF) | ((%4) << 4)
  db ((%1) >> 24) & 0xFF
%endmacro
%macro GATE 2
  dw (%1)
  dw 0x08
  db 0
  db %2
  dw 0
%endmacro
res_a    equ 0x600
res_b    equ 0x604
res_pferr equ 0x608
res_cr2  equ 0x60C
res_c    equ 0x610
res_e    equ 0x614
res_f    equ 0x618
res_g    equ 0x61C
res_h    equ 0x620
res_gpn  equ 0x624
res_gpe  equ 0x628
res_vax  equ 0x62C
res_vbx  equ 0x630
res_vcs  equ 0x634
res_done equ 0x638
res_w    equ 0x63C
gp_resume equ 0x640
res_gpn_v equ 0x644
res_io   equ 0x648
res_lar  equ 0x64C
res_arpl equ 0x650
res_task equ 0x654
res_task2 equ 0x658

start:
  cli
  xor ax,ax
  mov ds,ax
  mov es,ax
  mov ss,ax
  mov sp,0x1000
  lgdt [gdtr]
  lidt [idtr]
  mov eax,cr0
  or al,1
  mov cr0,eax
  jmp 0x08:pm
bits 32
pm:
  mov ax,0x10
  mov ds,ax
  mov es,ax
  mov fs,ax
  mov gs,ax
  mov ss,ax
  mov esp,0x9000
  mov dword [res_a],0x11111111
  mov dword [0x300000],0x5A5A5A5A
  ; Seitentabellen: PT0 identisch 0..4MB (Benutzer), PT1: 0x400000 -> 0x200000
  mov edi,0x11000
  mov eax,7
  mov ecx,1024
.l1: stosd
  add eax,0x1000
  loop .l1
  mov edi,0x12000
  mov eax,0x200007
  mov ecx,1024
.l2: stosd
  add eax,0x1000
  loop .l2
  mov dword [0x10000],0x11007
  mov dword [0x10004],0x12007
  mov eax,0x10000
  mov cr3,eax
  mov eax,cr0
  or eax,0x80000000
  mov cr0,eax
  jmp short $+2
  mov dword [0x400000],0xAABBCCDD
  mov eax,[0x200000]
  mov [res_b],eax
  mov eax,[0x800000]          ; Seitenfehler -> Handler legt Seite an
  mov [res_c],eax
  ; ---- ARPL / LAR
  mov ax,0x10
  lar ecx,eax
  mov [res_lar],ecx
  mov ax,0x0008
  mov bx,0x0003
  arpl ax,bx
  mov [res_arpl],eax
  ; ---- Ring 3
  mov ax,0x28
  ltr ax
  call 0x38:0
  mov dword [res_task2],0xBACC
  mov dword [gp_resume],user_after_cli
  push dword 0x23
  push dword 0x7000
  pushfd
  push dword 0x1B
  push dword user_code
  iretd
user_code:
  mov ax,0x23
  mov ds,ax
  mov es,ax
  mov eax,0x1234
  int 0x80
  mov [res_g],eax
  push dword 0x77
  call 0x33:0
  mov dword [gp_resume],user_after_cli
  cli
user_after_cli:
  mov dword [gp_resume],user_after_in
  in al,0x60
user_after_in:
  mov eax,0xDEAD
  int 0x80
back0:
  mov ax,0x10
  mov ds,ax
  mov es,ax
  mov ss,ax
  mov esp,0x9000
  ; ---- V86
  mov esi,v86code
  mov edi,0x20000
  mov ecx,v86end-v86code
  rep movsb
  push dword 0       ; gs
  push dword 0       ; fs
  push dword 0       ; ds
  push dword 0       ; es
  push dword 0x1000  ; ss
  push dword 0xFF00  ; esp
  push dword 0x20002 ; eflags VM
  push dword 0x2000  ; cs
  push dword 0       ; ip
  iretd
finish:
  mov dword [res_done],0xD0D0D0D0
  mov ax,0x10
  mov ss,ax
  mov esp,0x9000
  hlt

callgate_target:
  mov eax,[esp+8]
  mov [res_h],eax
  retf 4

int80:
  push eax
  mov [res_e],eax
  mov eax,[esp+8]
  mov [res_f],eax
  pop eax
  cmp eax,0xDEAD
  je back0
  inc eax
  iretd

task2:
  mov dword [res_task],0x7A57
  iretd

gp_handler:
  push ds
  push eax
  mov ax,0x10
  mov ds,ax
  pop eax
  inc dword [res_gpn]
  test dword [esp+16],0x20000
  jnz .v86
  push ebx
  mov ebx,[esp+8]
  mov [res_gpe],ebx
  mov ebx,[gp_resume]
  mov [esp+12],ebx
  pop ebx
  pop ds
  add esp,4
  iretd
.v86:
  mov [res_vax],eax
  mov [res_vbx],ebx
  push ecx
  push edx
  mov ecx,[esp+20]
  mov [res_vcs],ecx
  cmp ax,0xBEEF
  je finish
  mov ecx,[esp+20]    ; cs
  shl ecx,4
  add ecx,[esp+16]    ; + ip
  movzx edx,byte [ecx]
  cmp dl,0xCD
  jne .one
  add dword [esp+16],2
  jmp .done
.one:
  add dword [esp+16],1
.done:
  pop edx
  pop ecx
  pop ds
  add esp,4
  iretd

pf_handler:
  push eax
  mov eax,[esp+4]
  mov [res_pferr],eax
  mov eax,cr2
  mov [res_cr2],eax
  mov dword [0x10008],0x13003
  mov dword [0x13000],0x300003
  pop eax
  add esp,4
  iretd

align 8
gdt:
  dq 0
  DESC 0,0xFFFFF,0x9A,0xC
  DESC 0,0xFFFFF,0x92,0xC
  DESC 0,0xFFFFF,0xFA,0xC
  DESC 0,0xFFFFF,0xF2,0xC
  dw 0x67
  dw tss
  db 0
  db 0x89
  db 0
  db 0
  dw callgate_target
  dw 0x08
  db 1
  db 0xEC
  dw 0
  dw 0x67
  dw tss2
  db 0
  db 0x89
  db 0
  db 0
gdt_end:
gdtr: dw gdt_end-gdt-1
  dd gdt
idtr: dw 0x7FF
  dd idt
align 8
idt:
  times 13 dq 0
  GATE gp_handler,0x8E
  GATE pf_handler,0x8E
  times (0x80-15) dq 0
  GATE int80,0xEE
  times (255-0x80) dq 0
align 16
tss:
  dd 0
  dd 0x8000
  dd 0x10
  times 20 db 0
  times (0x66-0x20) db 0
  dw 0x68
align 16
tss2:
  dd 0
  times 6 dd 0
  dd 0x10000
  dd task2
  dd 2
  dd 0,0,0,0
  dd 0x8800
  dd 0,0,0
  dd 0x10,0x08,0x10,0x10,0x10,0x10
  dd 0
  dw 0,0x68
bits 16
v86code:
  mov ax,0x1234
  mov bx,0x5678
  int 0x21
  xor ax,ax
  mov ds,ax
  mov word [res_w],0x9999
  cli
  mov ax,0xBEEF
  int 0x21
v86end:
