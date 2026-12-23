; SPDX-License-Identifier: MPL-2.0
; Copyright (c) 2026 Quadrat
; This Source Code Form is subject to the terms of the Mozilla Public
; License, v. 2.0. If a copy of the MPL was not distributed with this
; file, You can obtain one at https://mozilla.org/MPL/2.0/.
; 32-Bit-Flachmodus-Benchmark: gemischte ALU/Speicher/Aufruf/Sprung/String-Last, Ergebnis in EAX/Speicher
bits 32
org 0x1000
start:
    mov esp, 0x80000
    mov esi, 0x20000
    mov ecx, 0x4000
    xor eax, eax
.fill:
    mov [esi+ecx*4-4], eax
    add eax, 0x9E3779B1
    loop .fill
    mov ebp, 4000          ; Aussenschleife
.outer:
    mov ecx, 0x1000
    xor edx, edx
    mov esi, 0x20000
.inner:
    mov eax, [esi]
    add edx, eax
    rol edx, 5
    xor eax, ecx
    mov [esi+4], eax
    push edx
    call fn
    pop ebx
    add edx, ebx
    movzx ebx, byte [esi+1]
    cmp ebx, 0x80
    jb .k
    inc edx
.k: lea esi, [esi+4]
    and esi, 0x2FFFC
    or esi, 0x20000
    dec ecx
    jnz .inner
    mov edi, 0x30000
    mov esi, 0x20000
    mov ecx, 64
    rep movsd
    dec ebp
    jnz .outer
    mov [0x500], edx
    hlt
fn:
    mov eax, [esp+4]
    imul eax, eax, 33
    add eax, 7
    shr eax, 1
    mov [esp+4], eax
    ret
