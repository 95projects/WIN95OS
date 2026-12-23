; SPDX-License-Identifier: MPL-2.0
; Copyright (c) 2026 Quadrat
; This Source Code Form is subject to the terms of the Mozilla Public
; License, v. 2.0. If a copy of the MPL was not distributed with this
; file, You can obtain one at https://mozilla.org/MPL/2.0/.
bits 16
org 0x1000
start:
    xor ax, ax
    mov ds, ax
    mov word [4], handler       ; int 1 vector
    mov word [6], 0
    mov dword [0x4000], 0
    mov dword [0x4004], 0
    ; 1) Daten-Haltepunkt (Schreiben, 4 Byte) auf 0x2000
    mov eax, 0x2000
    mov dr0, eax
    mov eax, 0x00D0001          ; L0, RW=1, LEN=3 (4 Byte)
    mov dr7, eax
    mov dword [0x2000], 5       ; Falle nach diesem Befehl
    mov eax, [0x2000]           ; Lesen: kein Treffer
    nop
    ; 2) Befehlshaltepunkt auf Marke "bp2"
    mov eax, bp2
    mov dr1, eax
    mov eax, 0x0004             ; L1, RW=0 LEN=0
    mov dr7, eax
    xor ebx, ebx
    mov dr6, ebx
bp2:
    mov dword [0x4008], 0x77    ; wird nach dem Fehler (mit RF) ausgefuehrt
    mov eax, dr6
    mov [0x400C], eax
    ; 3) DR4 -> DR6 alias, DR7 lesen
    mov eax, dr7
    mov [0x4010], eax
    xor eax, eax
    mov dr7, eax
    mov dword [0x2000], 9       ; kein Haltepunkt mehr
    mov dword [0x4014], 0xD0D0
    hlt
handler:
    inc dword [cs:cnt]
    mov ebx, dr6
    mov eax, [cs:cnt]
    mov [0x4004], eax
    mov [0x4020], ebx
    test bl, 2
    jz .w
    xor eax, eax
    mov dr7, eax
.w:
    xor ebx, ebx
    mov dr6, ebx
    iret
cnt: dd 0
