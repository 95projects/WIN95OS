; SPDX-License-Identifier: MPL-2.0
; Copyright (c) 2026 Quadrat
; This Source Code Form is subject to the terms of the Mozilla Public
; License, v. 2.0. If a copy of the MPL was not distributed with this
; file, You can obtain one at https://mozilla.org/MPL/2.0/.
[BITS 64]

section .text
global _start
global kernel_start_marker
extern kmain

_start:
kernel_start_marker:
    ; rdi = boot_info Pointer (vom Bootloader, System V ABI)
    ; Sofort sichern bevor wir irgendwas machen!
    mov r15, rdi               ; r15 = boot_info (callee-saved register)

    ; === Echte Framebuffer-Adresse holen ===
    ; struct boot_info { uint32 magic; uint32 memory_map_count;
    ;                    struct framebuffer_info fb; ... }
    ; fb.base_addr liegt also bei Offset 8. Fest auf 0x80000000
    ; zu schreiben war der Bug: auf echter Hardware liegt der
    ; Framebuffer oft weit ausserhalb (z. B. 0xF800000000 bei
    ; "Above 4G Decoding"), in QEMU dagegen meist darunter — die
    ; alten Debug-Pixel waren dort nie sichtbar. r14 haelt die
    ; echte Adresse fest, ueber alle drei Debug-Bloecke hinweg.
    mov r14, [r15 + 8]         ; r14 = boot_info->fb.base_addr
    xor r13, r13
    mov r13d, [r15 + 24]       ; r13 = boot_info->fb.pitch (Bytes/Zeile)

    ; === DEBUG: Rote Pixel oben links ===
    mov rdi, r14
    ; Rohwert direkt in den Framebuffer — laeuft vor fb_init,
    ; also ohne fb_color(). Bei BGRA (Byte0=B, Byte1=G, Byte2=R)
    ; ergibt 0x00FF0000 ein sattes Rot. Nur ein Lebenszeichen.
    mov eax, 0x00FF0000
    mov rcx, 30
.pixel1:
    mov dword [rdi], eax
    add rdi, 4
    dec rcx
    jnz .pixel1

    ; === Stack setzen ===
    ; ── Kernel-Stack ──
    ;
    ; GESCHICHTE: Hier stand zuerst 0xFFFFFFFF80040000 (256 KB hinter
    ; Kernelanfang), spaeter 0xFFFFFFFF80200000 (2 MB) — beide Male ein
    ; FEST einprogrammierter Wert, "gross genug fuer den Kernel von
    ; damals". Beide Male dasselbe Muster: der Kernel waechst mit jeder
    ; neuen Datei weiter, der feste Wert nicht, und irgendwann liegt
    ; der Stack-Anfang WIEDER mitten in eigenen .bss-Daten statt
    ; darueber. Beim Bughunt zum SMP-Reset (2026-09-26, siehe
    ; SMP_STATUS.md) ist genau das ein zweites Mal passiert: der Kernel
    ; belegt inzwischen ueber 4 MB (.text+.rodata+.data+.bss reichen
    ; bis _kernel_end ~0x429000), der Stack begann aber immer noch bei
    ; 0x200000 — mitten in lebenden .bss-Variablen (u.a. apic.c's
    ; lokale_apic_anzahl bei 0x1FE530, nur ~6.8 KB unter dem alten
    ; Stack-Anfang). Ein tiefer Aufruf (hier: die mbedtls-Entropie-
    ; Ersatzroutine kurz vor apic_init(), siehe mbedtls_anbindung.c)
    ; ueberschrieb diese Variable beim Hinunterwachsen mit Stack-Muell
    ; — apic_init() begann seine MADT-Kern-Zaehlung dadurch nicht bei
    ; 0, sondern bei einem Zufallswert weit ueber APIC_MAX_KERNE, und
    ; smp_init() versuchte in der Folge, dutzende nie existierende
    ; "Kerne" per INIT-SIPI-SIPI zu wecken — was in QEMUs verschachtelter
    ; Virtualisierung irgendwann einen stillen VM-Reset ausloeste.
    ;
    ; SYSTEMISCHER FIX statt drittem Magic-Wert: die Bootloader-Seite
    ; (boot/bootx64.c) rundet die Kernelgroesse ohnehin schon auf ein
    ; Vielfaches von 2 MB auf und MAPPT/ALLOKIERT genau diese gerundete
    ; Groesse (siehe dortiger Kommentar zu "total") — und reicht sie im
    ; boot_info als kernel_size durch (include/boot_info.h, Offset
    ; 0x1830 = offsetof(struct boot_info, kernel_size), MUSS mit dort
    ; uebereinstimmen). Der Stack beginnt jetzt am ECHTEN oberen Ende
    ; dieses bereits gemappten Bereichs, egal wie gross der Kernel
    ; kuenftig wird — kein erneuter fester Wert mehr, der wieder
    ; veralten kann.
    mov rax, [r15 + 0x1830]    ; boot_info->kernel_size (siehe oben)
    mov rsp, 0xFFFFFFFF80000000
    add rsp, rax

    ; === DEBUG: Grüne Pixel = Stack OK ===
    mov rdi, r14
    add rdi, r13                ; Zweite Zeile (echte pitch statt fix 4096)
    mov eax, 0x0000FF00        ; Grün
    mov rcx, 30
.pixel2:
    mov dword [rdi], eax
    add rdi, 4
    dec rcx
    jnz .pixel2

    ; === kmain aufrufen mit echtem boot_info ===
    cli
    mov rdi, r15               ; boot_info als Parameter
    call kmain

    ; === DEBUG: Weiße Pixel = kmain kehrte zurück ===
    mov rdi, r14
    mov rax, r13
    add rax, r13
    add rdi, rax                ; Dritte Zeile (2 x pitch)
    mov eax, 0x00FFFFFF        ; Weiß
    mov rcx, 30
.pixel3:
    mov dword [rdi], eax
    add rdi, 4
    dec rcx
    jnz .pixel3

    cli
.hang:
    hlt
    jmp .hang

section .note.GNU-stack noalloc noexec nowrite progbits
