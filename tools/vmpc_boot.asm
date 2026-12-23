; SPDX-License-Identifier: MPL-2.0
; Copyright (c) 2026 Quadrat
; This Source Code Form is subject to the terms of the Mozilla Public
; License, v. 2.0. If a copy of the MPL was not distributed with this
; file, You can obtain one at https://mozilla.org/MPL/2.0/.
org 0x7c00
bits 16
start:
  cli
  xor ax,ax
  mov ds,ax
  mov es,ax
  mov ss,ax
  mov sp,0x7c00
  sti
  mov si,msg
  call print
  ; read sector 2 to 0x8000
  mov bx,0x8000
  mov ah,2
  mov al,1
  mov ch,0
  mov cl,2
  mov dh,0
  mov dl,0
  int 0x13
  jc fail
  mov si,0x8000
  call print
  ; direct text memory write
  mov ax,0xb800
  mov es,ax
  mov word [es:160*10],0x1F41
  xor ax,ax
  mov es,ax
  ; timer: wait for ticks to change
  mov ah,0
  int 0x1a
  mov bx,dx
.w: mov ah,0
  int 0x1a
  cmp dx,bx
  je .w
  mov si,tick
  call print
  ; key wait
  mov si,keyp
  call print
  mov ah,0
  int 0x16
  mov ah,0x0e
  int 0x10
  mov si,done
  call print
  cli
  hlt
fail: mov si,ferr
  call print
  hlt
print: lodsb
  or al,al
  jz .r
  mov ah,0x0e
  mov bx,7
  int 0x10
  jmp print
.r: ret
msg db 'Hallo VM',13,10,0
tick db 'Tick ok',13,10,0
keyp db 'Taste: ',0
done db 13,10,'Fertig',13,10,0
ferr db 'FEHLER',0
times 510-($-$$) db 0
dw 0xaa55
db 'Sektor zwei gelesen',13,10,0
times 1440*1024-($-$$) db 0
