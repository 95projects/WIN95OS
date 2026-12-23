; SPDX-License-Identifier: MPL-2.0
; Copyright (c) 2026 Quadrat
; This Source Code Form is subject to the terms of the Mozilla Public
; License, v. 2.0. If a copy of the MPL was not distributed with this
; file, You can obtain one at https://mozilla.org/MPL/2.0/.
; mt7922_firmware_blob.asm — bindet die BEIDEN MT7922-Firmwaredateien
; (firmware/WIFI_MT7922_patch_mcu_1_1_hdr.bin, firmware/WIFI_RAM_CODE_MT7922_1.bin)
; als rohe Datenbloecke in den Kernel ein.
;
; Gleiches Muster wie rtl8822be_firmware_blob.asm/ap_trampoline_blob.asm
; (siehe dort fuer die Gesamterklaerung von "incbin fuer rohe Bytes").
; Anders als bei RTL8822BE (eine einzige Firmwaredatei) braucht MT7922
; laut mt76-Referenztreiber ZWEI separate Dateien -- einen "ROM Patch"
; (klein, korrigiert/ergaenzt die im Chip-ROM eingebrannte Boot-Firmware)
; und den eigentlichen "RAM Code" (das grosse Haupt-Firmwareimage,
; laeuft komplett aus RAM) -- beide werden nacheinander geladen, siehe
; mt7922.h fuer den Gesamtueberblick.
;
; Beide Dateien sind aktuell 0-Byte-PLATZHALTER (siehe firmware/WHENCE.md)
; -- das incbin funktioniert auch dann einwandfrei (Start- und Endmarke
; landen einfach auf derselben Adresse), der Kernel baut also auch OHNE
; echte Firmware. mt7922.c erkennt Laenge 0 je Datei einzeln und meldet
; das klar im Boot-Log, statt mit kaputten/fehlenden Daten weiterzumachen.

[BITS 64]

section .rodata

global mt7922_patch_fw_start
global mt7922_patch_fw_end
global mt7922_ram_fw_start
global mt7922_ram_fw_end

align 16
mt7922_patch_fw_start:
incbin "firmware/WIFI_MT7922_patch_mcu_1_1_hdr.bin"
mt7922_patch_fw_end:

align 16
mt7922_ram_fw_start:
incbin "firmware/WIFI_RAM_CODE_MT7922_1.bin"
mt7922_ram_fw_end:

section .note.GNU-stack noalloc noexec nowrite progbits
