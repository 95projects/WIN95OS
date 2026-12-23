; SPDX-License-Identifier: MPL-2.0
; Copyright (c) 2026 Quadrat
; This Source Code Form is subject to the terms of the Mozilla Public
; License, v. 2.0. If a copy of the MPL was not distributed with this
; file, You can obtain one at https://mozilla.org/MPL/2.0/.
; ap_trampoline.asm — AP-Aufweck-Trampolin (Minimal-SMP, Schritt A)
;
; WICHTIG — BAUPROZESS: Diese Datei wird NICHT wie jede andere .asm-
; Datei direkt in kernel.bin gelinkt (das schlug fehl: "relocation
; truncated to fit" — 16-Bit-Realmode-Code kann keine Adresse in der
; Groessenordnung von 0xFFFFFFFF80000000 kodieren, wo der Hauptkernel
; verlinkt wird). Stattdessen bekommt sie ihren EIGENEN Mini-Link bei
; der tatsaechlichen Zieladresse 0x8000 (siehe Makefile), wird danach
; in einen reinen Byte-Block (objcopy -O binary) verwandelt und ueber
; ap_trampoline_blob.asm (incbin) in den Hauptkernel eingebettet.
; ap_patch_cr3/ap_patch_entry_addr werden dabei automatisch per "nm"
; aus dem Mini-Link ausgelesen (siehe kernel/ap_trampoline_offsets.h,
; automatisch erzeugt) — keine von Hand gepflegten Adressoffsets.
;
; Zweck: Ein per INIT-SIPI-SIPI geweckter Kern (AP) startet IMMER im
; 16-Bit-Real-Mode bei Adresse (Vektor << 12), unabhaengig davon,
; dass der Rest des Systems laengst im 64-Bit Long Mode laeuft. Dieser
; Code arbeitet sich von dort zu Long Mode hoch und springt dann in
; den C-Einstiegspunkt ap_long_mode_entry() (smp.c) — ueber einen zur
; Laufzeit gepatchten Zeiger, nicht per Linker-Referenz, aus demselben
; Grund wie oben (siehe ap_patch_entry_addr weiter unten).
;
; Wird von smp.c als reine Bytefolge kopiert (memcpy) an eine feste
; physische Adresse — siehe AP_TRAMPOLINE_ZIEL_PHYS, MUSS mit dem in
; smp.c UND kernel/ap_trampoline.ld verwendeten Wert uebereinstimmen.
;
; ADRESSIERUNG (korrigiert, siehe SMP_STATUS.md Nachtrag 4/5 fuer die
; Fehlersuche): Seit dem Mini-Link-Umbau oben sind ALLE [label]-
; Referenzen in dieser Datei ABSOLUTE physische Adressen (der Linker
; loest sie beim Mini-Link bei 0x8000 auf) — NICHT mehr kleine Datei-
; relative Offsets ab 0 wie in einer fruehen, nie assemblierten
; Fassung dieser Datei. Deshalb DS=0/SS=0 (siehe unten), NICHT DS=CS:
; mit DS=CS=0x800 wuerde die 0x8000-Segmentbasis zu einer bereits
; absoluten Labelwert-Adresse ein zweites Mal addiert.

%define AP_TRAMPOLINE_ZIEL_PHYS 0x8000

[BITS 16]

section .text

global ap_trampoline_start
global ap_trampoline_end
global ap_patch_cr3
global ap_patch_entry_addr

ap_trampoline_start:
    cli

    ; ─── DEBUG-CHECKPOINT 1: sofort beim Start, noch vor jeder
    ; Registeraenderung. DX/AL werden nirgends sonst in dieser Datei
    ; gebraucht, deshalb ueberall gefahrlos ueberschreibbar — kein
    ; Sichern/Wiederherstellen noetig. Alle Checkpoints zusammen sollen
    ; beim naechsten Testlauf zeigen, WO genau es haengt/abstuerzt,
    ; falls "[smp] Kern hat sich gemeldet." (smp.c) nie erscheint.
    mov dx, 0x3F8
    mov al, '1'
    out dx, al

    ; DS/SS auf 0 setzen — NICHT auf CS! Seit dem Mini-Link-Umbau
    ; (siehe Kopfkommentar oben) sind alle [label]-Referenzen in
    ; dieser Datei ABSOLUTE physische Adressen (der Linker loest sie
    ; beim Mini-Link bei 0x8000 auf, siehe kernel/ap_trampoline.ld) —
    ; NICHT mehr kleine Datei-relative Offsets ab 0 wie in der
    ; urspruenglichen (nie assemblierten) Version dieser Datei.
    ;
    ; GEFUNDENER BUG (erster echter Testlauf, siehe SMP_STATUS.md
    ; Nachtrag 4/5): Mit DS=CS=0x800 (Segmentbasis 0x8000) UND einem
    ; bereits ABSOLUTEN Label-Wert (z.B. ap_patch_cr3=0x80b8) addiert
    ; die CPU die 0x8000-Basis EIN ZWEITES MAL — effektive Adresse
    ; 0x8000+0x80b8=0x101b8 statt der beabsichtigten 0x80b8. Die
    ; smp.c-Ruecklese-Diagnose zeigte: der BSP schreibt CR3 nachweislich
    ; korrekt (geschrieben=zurueckgelesen=echte PML4-Adresse) — der
    ; geweckte Kern las aber von der falschen, doppelt verschobenen
    ; Adresse und bekam dort zufaellig 0 vor.
    xor ax, ax
    mov ds, ax
    mov ss, ax
    mov sp, ap_boot_stack_top

    mov dx, 0x3F8   ; CHECKPOINT 2: eigener Stack steht
    mov al, '2'
    out dx, al

    ; PAE aktivieren (CR4, Bit 5) — Voraussetzung fuer Long Mode.
    mov eax, cr4
    or eax, 1 << 5
    mov cr4, eax

    mov dx, 0x3F8   ; CHECKPOINT 3: PAE an
    mov al, '3'
    out dx, al

    ; CR3 auf dieselben Seitentabellen wie der BSP setzen — Wert wird
    ; von smp.c in ap_patch_cr3 hineingeschrieben (siehe dort), NICHT
    ; als Immediate im Code (das wuerde die Instruktion selbst
    ; ueberschreiben statt nur einen Datenwert zu patchen).
    mov eax, [ap_patch_cr3]

    ; ─── DIAGNOSE (temporaer): den geladenen Wert als 8 Hex-Ziffern
    ; ausgeben, BEVOR er tatsaechlich ins CR3-Register geschrieben
    ; wird. Grund: der Absturz zwischen Checkpoint 6 und 7 (genau die
    ; Stelle, an der Paging aktiviert wird) deutet stark darauf hin,
    ; dass hier ein Muellwert (z.B. 0, falls AP_PATCH_CR3_OFFSET aus
    ; kernel/ap_trampoline_offsets.h falsch ist) geladen wird — beim
    ; reinen Registerschreiben faellt das nicht auf, erst sobald
    ; Paging aktiv wird und die CPU ueber diesen Wert Seitentabellen
    ; nachschlagen will. Zeigt die Ausgabe hier z.B. "00000000" oder
    ; sonst irgendetwas Unplausibles (nicht die tatsaechliche PML4-
    ; Adresse aus dem Boot-Log, "PML4 @ 0x...") — Offset-Berechnung im
    ; Makefile pruefen. EBX/CX/AL werden hier gebraucht, aber nirgends
    ; sonst in dieser Datei ausserhalb dieses Blocks, deshalb ohne
    ; Sichern ueberschreibbar; EAX selbst wird per push/pop erhalten,
    ; weil es direkt danach fuer "mov cr3, eax" gebraucht wird.
    push eax
    mov ebx, eax
    mov cx, 8
.cr3_hexloop:
    rol ebx, 4
    mov al, bl
    and al, 0x0F
    cmp al, 10
    jl .cr3_digit
    add al, 'A' - 10 - '0'
.cr3_digit:
    add al, '0'
    mov dx, 0x3F8
    out dx, al
    dec cx
    jnz .cr3_hexloop
    pop eax
    ; ─── ENDE DIAGNOSE ───

    mov cr3, eax

    mov dx, 0x3F8   ; CHECKPOINT 4: CR3 geladen
    mov al, '4'
    out dx, al

    ; Long Mode aktivieren (EFER.LME, Bit 8, MSR 0xC0000080).
    mov ecx, 0xC0000080
    rdmsr
    or eax, 1 << 8
    wrmsr

    mov dx, 0x3F8   ; CHECKPOINT 5: EFER.LME gesetzt
    mov al, '5'
    out dx, al

    ; Temporaere, minimale GDT laden — Basis ist ein zur Assemblierzeit
    ; berechenbarer Wert (AP_TRAMPOLINE_ZIEL_PHYS + lokaler Offset),
    ; siehe ap_gdt_ptr unten. KEIN Laufzeit-Patchen noetig, weil das
    ; Kopierziel per Konvention fest ist (muss mit smp.c uebereinstimmen).
    lgdt [ap_gdt_ptr]

    mov dx, 0x3F8   ; CHECKPOINT 6: GDT geladen
    mov al, '6'
    out dx, al

    ; Protected Mode + Paging in EINEM Schritt aktivieren (CR0.PE Bit0
    ; + CR0.PG Bit31) — Standardtechnik fuer den direkten Sprung von
    ; Real Mode in "IA-32e Paging", ohne Zwischenstopp in reinem
    ; 32-Bit-Protected-Mode.
    mov eax, cr0
    or eax, (1 << 31) | (1 << 0)
    mov cr0, eax

    mov dx, 0x3F8   ; CHECKPOINT 7: CR0.PE+PG gesetzt, direkt vor dem Far Jump —
    mov al, '7'     ; erscheint dieser Checkpoint, aber '8' unten NIE, liegt der
    out dx, al      ; Fehler genau im Sprung selbst (GDT-Eintrag, Selektor, Zieladresse).

    ; Sofortiger Far Jump zwingt die CPU, CS aus der neuen GDT zu
    ; laden — das ist der eigentliche Eintritt in 64-Bit Long Mode.
    ; Selektor 0x08 = zweiter GDT-Eintrag = 64-Bit-Code (siehe
    ; ap_gdt_tabelle). "dword", weil der Zieloffset als 32-Bit-Wert
    ; kodiert werden muss (Standardidiom fuer diesen Uebergang).
    jmp dword 0x08:ap_long_mode_stub

[BITS 64]
ap_long_mode_stub:
    ; CHECKPOINT 8: erste Instruktion NACH dem Far Jump — erscheint
    ; das hier, war der Sprung in den 64-Bit-Modus erfolgreich.
    mov dx, 0x3F8
    mov al, '8'
    out dx, al

    ; Datensegmente auf den flachen 64-Bit-Datendeskriptor setzen.
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax

    mov dx, 0x3F8   ; CHECKPOINT 9: Datensegmente gesetzt, direkt vor dem Sprung nach C
    mov al, '9'
    out dx, al

    ; In den C-Einstiegspunkt springen. FRUEHER eine normale Linker-
    ; Referenz ("mov rax, ap_long_mode_entry") — funktionierte nicht
    ; mehr, nachdem diese Datei einen EIGENEN Mini-Link bei 0x8000
    ; bekam (siehe Makefile): der Linker kannte smp.c's tatsaechliche
    ; Adresse im Hauptkernel dort gar nicht. Jetzt genau wie CR3 oben:
    ; ueber einen Platzhalter, den smp.c zur Laufzeit mit der echten
    ; Adresse ueberschreibt, BEVOR dieser Kern geweckt wird.
    ;
    ; [ap_patch_entry_addr] ohne "default rel": NASM sollte hier eine
    ; normale 32-Bit-Absolutadressierung erzeugen (die Zieladresse
    ; liegt nahe 0x8000, passt bequem in 32 Bit) statt RIP-relativ —
    ; wie bei ap_patch_cr3 oben, aber noch nicht auf echter Hardware
    ; bestaetigt, siehe SMP_STATUS.md.
    mov rax, [ap_patch_entry_addr]
    jmp rax

[BITS 16]
align 4
ap_patch_cr3:
    dd 0x00000000   ; von smp.c ueberschrieben, siehe dort

align 8
ap_patch_entry_addr:
    dq 0x0000000000000000   ; von smp.c mit der echten Adresse von ap_long_mode_entry ueberschrieben, siehe dort

align 8
ap_gdt_tabelle:
    dq 0x0000000000000000          ; Null-Deskriptor
    dq 0x00209A0000000000          ; 64-Bit-Code, Ring 0 (Access=0x9A, Flags=0x20 — dieselben Bytes wie gdt.c's Kernel-Code-Eintrag)
    dq 0x0000920000000000          ; Flache Daten, Ring 0 (Access=0x92 — dieselben Bytes wie gdt.c's Kernel-Data-Eintrag)
ap_gdt_tabelle_ende:

ap_gdt_ptr:
    dw ap_gdt_tabelle_ende - ap_gdt_tabelle - 1   ; Limit = Groesse - 1
    dd AP_TRAMPOLINE_ZIEL_PHYS + (ap_gdt_tabelle - ap_trampoline_start)   ; Basis, zur Assemblierzeit berechnet

align 16
ap_boot_stack:
    times 512 db 0
ap_boot_stack_top:

ap_trampoline_end:

section .note.GNU-stack noalloc noexec nowrite progbits
