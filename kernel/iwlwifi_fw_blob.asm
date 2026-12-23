; SPDX-License-Identifier: MPL-2.0
; Copyright (c) 2026 Quadrat
; This Source Code Form is subject to the terms of the Mozilla Public
; License, v. 2.0. If a copy of the MPL was not distributed with this
; file, You can obtain one at https://mozilla.org/MPL/2.0/.
; iwlwifi_fw_blob.asm -- bindet die Intel-WLAN-Firmwaredateien als rohe Datenbloecke ein
; (Muster wie mt7922_firmware_blob.asm). Seit 26.11.2026 echte, unveraenderte Dateien aus
; linux-firmware (intel/iwlwifi/), siehe firmware/WHENCE.md. Eine 0-Byte-Datei geht weiterhin:
; iwlwifi.c erkennt Laenge 0 und meldet "Firmware-Datei nicht eingebunden".
; Die Dateinamen hier tragen KEINE Versionsnummer (-77/-89): die vorhandene Version wird
; beim Einkopieren auf diesen Namen umbenannt.

[BITS 64]
section .rodata

global iwl_fw_cc_a0_start
global iwl_fw_cc_a0_end
align 16
iwl_fw_cc_a0_start:
incbin "firmware/iwlwifi-cc-a0.ucode"
iwl_fw_cc_a0_end:

global iwl_fw_qu_b0_hr_start
global iwl_fw_qu_b0_hr_end
align 16
iwl_fw_qu_b0_hr_start:
incbin "firmware/iwlwifi-Qu-b0-hr-b0.ucode"
iwl_fw_qu_b0_hr_end:

global iwl_fw_qu_c0_hr_start
global iwl_fw_qu_c0_hr_end
align 16
iwl_fw_qu_c0_hr_start:
incbin "firmware/iwlwifi-Qu-c0-hr-b0.ucode"
iwl_fw_qu_c0_hr_end:

global iwl_fw_quz_a0_hr_start
global iwl_fw_quz_a0_hr_end
align 16
iwl_fw_quz_a0_hr_start:
incbin "firmware/iwlwifi-QuZ-a0-hr-b0.ucode"
iwl_fw_quz_a0_hr_end:

global iwl_fw_ty_a0_gf_start
global iwl_fw_ty_a0_gf_end
align 16
iwl_fw_ty_a0_gf_start:
incbin "firmware/iwlwifi-ty-a0-gf-a0.ucode"
iwl_fw_ty_a0_gf_end:

global iwl_pnvm_ty_a0_gf_start
global iwl_pnvm_ty_a0_gf_end
align 16
iwl_pnvm_ty_a0_gf_start:
incbin "firmware/iwlwifi-ty-a0-gf-a0.pnvm"
iwl_pnvm_ty_a0_gf_end:

global iwl_fw_so_a0_gf_start
global iwl_fw_so_a0_gf_end
align 16
iwl_fw_so_a0_gf_start:
incbin "firmware/iwlwifi-so-a0-gf-a0.ucode"
iwl_fw_so_a0_gf_end:

global iwl_pnvm_so_a0_gf_start
global iwl_pnvm_so_a0_gf_end
align 16
iwl_pnvm_so_a0_gf_start:
incbin "firmware/iwlwifi-so-a0-gf-a0.pnvm"
iwl_pnvm_so_a0_gf_end:

global iwl_fw_so_a0_hr_start
global iwl_fw_so_a0_hr_end
align 16
iwl_fw_so_a0_hr_start:
incbin "firmware/iwlwifi-so-a0-hr-b0.ucode"
iwl_fw_so_a0_hr_end:

global iwl_fw_ma_b0_gf_start
global iwl_fw_ma_b0_gf_end
align 16
iwl_fw_ma_b0_gf_start:
incbin "firmware/iwlwifi-ma-b0-gf-a0.ucode"
iwl_fw_ma_b0_gf_end:

global iwl_pnvm_ma_b0_gf_start
global iwl_pnvm_ma_b0_gf_end
align 16
iwl_pnvm_ma_b0_gf_start:
incbin "firmware/iwlwifi-ma-b0-gf-a0.pnvm"
iwl_pnvm_ma_b0_gf_end:

global iwl_fw_ma_b0_hr_start
global iwl_fw_ma_b0_hr_end
align 16
iwl_fw_ma_b0_hr_start:
incbin "firmware/iwlwifi-ma-b0-hr-b0.ucode"
iwl_fw_ma_b0_hr_end:

section .note.GNU-stack noalloc noexec nowrite progbits
