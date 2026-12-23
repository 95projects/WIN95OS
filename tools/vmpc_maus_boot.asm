; SPDX-License-Identifier: MPL-2.0
; Copyright (c) 2026 Quadrat
; This Source Code Form is subject to the terms of the Mozilla Public
; License, v. 2.0. If a copy of the MPL was not distributed with this
; file, You can obtain one at https://mozilla.org/MPL/2.0/.
; Boot-Sektor fuer den Maustreiber-Test (INT 33h): Vektor pruefen, Reset, Bereich, Ereignis-Handler, Mauslage.
; Ergebnisse (Worte): 0600 Vektor ok (1), 0602 AX nach Reset, 0604 BX nach Reset, 0614 Register erhalten (1);
; Handler: 0620 Zahl der Aufrufe, 0622 AX, 0624 BX, 0626 CX, 0628 DX, 062A SI, 062C DI
bits 16
org 0x7C00
    cli
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov sp, 0x7000
    sti
    ; Vektor 33h: gesetzt und nicht IRET?
    les bx, [0x33*4]
    mov ax, es
    or ax, bx
    jz .nein
    cmp byte [es:bx], 0xCF
    je .nein
    mov word [0x600], 1
.nein:
    xor ax, ax
    mov es, ax
    int 0x33
    mov [0x602], ax
    mov [0x604], bx
    ; Bereich 0..319 x 0..199
    mov ax, 7
    xor cx, cx
    mov dx, 319
    int 0x33
    ; Handler fuer alle Ereignisse
    mov ax, 0x0C
    mov cx, 0x7F
    mov dx, handler
    int 0x33
    mov ax, 1
    int 0x33
    mov si, 0x1234
    mov di, 0x5678
    mov bp, 0x9ABC
    mov word [0x614], 1
    mov word [0x616], 1
.warten:
    cmp si, 0x1234
    jne .kaputt
    cmp di, 0x5678
    jne .kaputt
    cmp bp, 0x9ABC
    jne .kaputt
    jmp .warten
.kaputt:
    mov word [0x614], 0
    jmp $
handler:
    push ax
    push ds
    push ax
    xor ax, ax
    mov ds, ax                  ; Der Treiber gibt DS nicht vor: selbst setzen
    inc word [0x620]
    pop ax
    mov [0x622], ax
    mov [0x624], bx
    mov [0x626], cx
    mov [0x628], dx
    mov [0x62A], si
    mov [0x62C], di
    xor si, si                  ; Register zerstoeren: der Treiber muss sie zurueckgeben
    xor di, di
    xor bp, bp
    pop ds
    pop ax
    retf
times 510-($-$$) db 0
dw 0xAA55
