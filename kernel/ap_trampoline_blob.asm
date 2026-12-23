; SPDX-License-Identifier: MPL-2.0
; Copyright (c) 2026 Quadrat
; This Source Code Form is subject to the terms of the Mozilla Public
; License, v. 2.0. If a copy of the MPL was not distributed with this
; file, You can obtain one at https://mozilla.org/MPL/2.0/.
; ap_trampoline_blob.asm — bindet den separat (bei Adresse 0x8000)
; gelinkten und zu Rohbytes konvertierten Inhalt von ap_trampoline.asm
; als reinen Datenblock in den Hauptkernel ein.
;
; Warum ueberhaupt eine eigene Datei: ap_trampoline.asm selbst darf
; NICHT direkt in den Hauptkernel gelinkt werden (siehe deren
; Kopfkommentar — "relocation truncated to fit"). Diese Datei hier
; enthaelt dagegen NUR zwei einfache 64-Bit-Datenmarken um einen
; per "incbin" eingefuegten Byte-Block — das ist voellig unproblema-
; tisch bei der hohen Kernel-Adresse zu linken, weil hier keinerlei
; 16-/32-Bit-Realmode-Adressierung mehr vorkommt, nur noch rohe Bytes.
;
; build/ap_trampoline.bin wird vom Makefile VOR dieser Datei erzeugt
; (eigener Mini-Link bei 0x8000 + objcopy -O binary, siehe dort).

[BITS 64]

section .rodata

global ap_trampoline_start
global ap_trampoline_end

align 16
ap_trampoline_start:
incbin "build/ap_trampoline.bin"
ap_trampoline_end:

section .note.GNU-stack noalloc noexec nowrite progbits
