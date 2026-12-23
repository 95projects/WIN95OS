; SPDX-License-Identifier: MPL-2.0
; Copyright (c) 2026 Quadrat
; This Source Code Form is subject to the terms of the Mozilla Public
; License, v. 2.0. If a copy of the MPL was not distributed with this
; file, You can obtain one at https://mozilla.org/MPL/2.0/.
; Boot-Sektor fuer den Soundkarten-Test: SB16-DSP, 8-Bit-DMA mit Selbstwiederholung, IRQ 5, danach OPL (AdLib-Erkennung + Ton).
; Ergebnisse (Worte): 0700 IRQ-Zaehler, 0702 Reset-Antwort, 0704 Version hoch, 0706 Version tief, 0708/070A OPL-Status vor/nach Timer,
;                     070C fertig (1)
bits 16
org 0x7C00
    cli
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov sp, 0x7000
    ; IRQ 5 = Vektor 0Dh
    mov word [0x0D*4], irq5
    mov word [0x0D*4+2], 0
    in al, 0x21
    and al, 0xDF
    out 0x21, al
    sti
    ; DSP-Reset
    mov dx, 0x226
    mov al, 1
    out dx, al
    mov cx, 100
.w1: loop .w1
    xor al, al
    out dx, al
    mov dx, 0x22E
.w2: in al, dx
    test al, 0x80
    jz .w2
    mov dx, 0x22A
    in al, dx
    xor ah, ah
    mov [0x702], ax
    ; Version
    mov dx, 0x22C
    mov al, 0xE1
    out dx, al
    mov dx, 0x22A
    in al, dx
    mov [0x704], al
    in al, dx
    mov [0x706], al
    ; Daten: 2000 Bytes ab 1000:0000 (Rechteck)
    mov ax, 0x1000
    mov es, ax
    xor di, di
    mov cx, 2000
.f: mov al, 0x40
    test cx, 8
    jz .l
    mov al, 0xC0
.l: mov [es:di], al
    inc di
    loop .f
    xor ax, ax
    mov es, ax
    ; DMA Kanal 1
    mov al, 5
    out 0x0A, al
    xor al, al
    out 0x0C, al
    mov al, 0x59
    out 0x0B, al
    xor al, al
    out 0x02, al
    out 0x02, al
    mov al, (2000-1) & 255
    out 0x03, al
    mov al, (2000-1) >> 8
    out 0x03, al
    mov al, 1
    out 0x83, al
    mov al, 1
    out 0x0A, al
    ; DSP: Rate 22050 (41h), Blockgroesse 999 (48h), Start 8 Bit Auto-Init (1Ch)
    mov dx, 0x22C
    mov al, 0x41
    out dx, al
    mov al, 22050 >> 8
    out dx, al
    mov al, 22050 & 255
    out dx, al
    mov al, 0x48
    out dx, al
    mov al, (1000-1) & 255
    out dx, al
    mov al, (1000-1) >> 8
    out dx, al
    mov al, 0x1C
    out dx, al
.wirq:
    hlt
    cmp word [0x700], 3
    jb .wirq
    ; OPL-Erkennung
    mov dx, 0x388
    mov si, 0x388+1
    mov al, 4
    out dx, al
    mov dx, si
    mov al, 0x60
    out dx, al
    mov dx, 0x388
    mov al, 4
    out dx, al
    mov dx, si
    mov al, 0x80
    out dx, al
    mov dx, 0x388
    in al, dx
    and al, 0xE0
    xor ah, ah
    mov [0x708], ax
    mov al, 2
    out dx, al
    mov dx, si
    mov al, 0xFF
    out dx, al
    mov dx, 0x388
    mov al, 4
    out dx, al
    mov dx, si
    mov al, 0x21
    out dx, al
    mov cx, 2000
.t: nop
    loop .t
    mov dx, 0x388
    in al, dx
    and al, 0xE0
    xor ah, ah
    mov [0x70A], ax
    ; Timer zuruecksetzen, dann Ton 440 Hz
    mov al, 4
    out dx, al
    mov dx, si
    mov al, 0x60
    out dx, al
    mov bx, opltab
.o: mov al, [bx]
    cmp al, 0xFF
    je .fertig
    mov dx, 0x388
    out dx, al
    mov dx, si
    mov al, [bx+1]
    out dx, al
    add bx, 2
    jmp .o
.fertig:
    mov word [0x70C], 1
.ende:
    hlt
    jmp .ende
irq5:
    push ax
    push dx
    inc word [0x700]
    mov dx, 0x22E
    in al, dx
    mov al, 0x20
    out 0x20, al
    pop dx
    pop ax
    iret
opltab:
    db 0x20,0x01, 0x23,0x01, 0x40,0x3F, 0x43,0x00, 0x60,0xF0, 0x63,0xF0, 0x80,0x00, 0x83,0x00, 0xC0,0x01
    db 0xA0, 580 & 255, 0xB0, 0x20 | (4 << 2) | (580 >> 8)
    db 0xFF
times 510-($-$$) db 0
dw 0xAA55
