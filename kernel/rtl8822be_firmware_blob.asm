; SPDX-License-Identifier: MPL-2.0
; Copyright (c) 2026 Quadrat
; This Source Code Form is subject to the terms of the Mozilla Public
; License, v. 2.0. If a copy of the MPL was not distributed with this
; file, You can obtain one at https://mozilla.org/MPL/2.0/.
; rtl8822be_firmware_blob.asm — bindet die RTL8822BE-Firmware
; (firmware/rtw8822b_fw.bin) als reinen Datenblock in den Kernel ein.
;
; Gleiches Muster wie ap_trampoline_blob.asm (siehe dort fuer die
; Gesamterklaerung von "incbin fuer rohe Bytes"). Hier deutlich
; einfacher: kein separater Mini-Link noetig, die Datei liegt schon
; fertig unter firmware/ (siehe firmware/WHENCE.md fuer Herkunft,
; Lizenz und — WICHTIG — den aktuellen Platzhalter-Status).
;
; Die Datei ist aktuell ein 0-Byte-PLATZHALTER (siehe WHENCE.md) — das
; incbin funktioniert auch dann einwandfrei (Start- und Endmarke landen
; einfach auf derselben Adresse), der Kernel baut also auch OHNE echte
; Firmware. rtl8822be.c erkennt Laenge 0 und meldet das klar im
; Boot-Log, statt mit kaputten Daten weiterzumachen.

[BITS 64]

section .rodata

global rtl8822be_fw_start
global rtl8822be_fw_end

align 16
rtl8822be_fw_start:
incbin "firmware/rtw8822b_fw.bin"
rtl8822be_fw_end:

section .note.GNU-stack noalloc noexec nowrite progbits
