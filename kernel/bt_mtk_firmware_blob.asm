; SPDX-License-Identifier: MPL-2.0
; Copyright (c) 2026 Quadrat
; This Source Code Form is subject to the terms of the Mozilla Public
; License, v. 2.0. If a copy of the MPL was not distributed with this
; file, You can obtain one at https://mozilla.org/MPL/2.0/.
; bt_mtk_firmware_blob.asm — bindet die MediaTek-Bluetooth-Firmware
; (firmware/BT_RAM_CODE_MT7922_1_1_hdr.bin) als rohen Datenblock in den Kernel ein.
; Gleiches Muster wie mt7922_firmware_blob.asm: Ist die Datei ein 0-Byte-Platzhalter,
; liegen Start- und Endmarke auf derselben Adresse, der Kernel baut trotzdem.
; kernel/bt_mtk.c erkennt Laenge 0 und sucht dann ersatzweise C:\BT7922.BIN.

[BITS 64]

section .rodata

global bt_mtk_fw_start
global bt_mtk_fw_end

align 16
bt_mtk_fw_start:
incbin "firmware/BT_RAM_CODE_MT7922_1_1_hdr.bin"
bt_mtk_fw_end:

section .note.GNU-stack noalloc noexec nowrite progbits
