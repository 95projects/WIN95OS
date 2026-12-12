; AUTOMATISCH ERZEUGT von tools/gen_rtlbt_blob.sh (Makefile) -- nicht von Hand bearbeiten.
; Tabelle der eingebundenen Realtek-Bluetooth-Firmware: Name, Anfang, Ende. Ende der Tabelle: Name 0.
[BITS 64]
section .rodata
align 16
rbt_fw_0_start:
incbin "firmware/rtl8723a_fw.bin"
rbt_fw_0_ende:
align 16
rbt_fw_1_start:
incbin "firmware/rtl8723b_fw.bin"
rbt_fw_1_ende:
align 16
rbt_fw_2_start:
incbin "firmware/rtl8723d_fw.bin"
rbt_fw_2_ende:
align 16
rbt_fw_3_start:
incbin "firmware/rtl8761a_fw.bin"
rbt_fw_3_ende:
align 16
rbt_fw_4_start:
incbin "firmware/rtl8821a_fw.bin"
rbt_fw_4_ende:
align 16
rbt_fw_5_start:
incbin "firmware/rtl8821c_fw.bin"
rbt_fw_5_ende:
align 16
rbt_fw_6_start:
incbin "firmware/rtl8822b_fw.bin"
rbt_fw_6_ende:
align 16
rbt_fw_7_start:
incbin "firmware/rtl8822cu_fw.bin"
rbt_fw_7_ende:
align 16
rbt_fw_8_start:
incbin "firmware/rtl8723d_config.bin"
rbt_fw_8_ende:
align 16
rbt_fw_9_start:
incbin "firmware/rtl8821c_config.bin"
rbt_fw_9_ende:
rbt_fw_0_name: db "rtl8723a_fw.bin", 0
rbt_fw_1_name: db "rtl8723b_fw.bin", 0
rbt_fw_2_name: db "rtl8723d_fw.bin", 0
rbt_fw_3_name: db "rtl8761a_fw.bin", 0
rbt_fw_4_name: db "rtl8821a_fw.bin", 0
rbt_fw_5_name: db "rtl8821c_fw.bin", 0
rbt_fw_6_name: db "rtl8822b_fw.bin", 0
rbt_fw_7_name: db "rtl8822cu_fw.bin", 0
rbt_fw_8_name: db "rtl8723d_config.bin", 0
rbt_fw_9_name: db "rtl8821c_config.bin", 0
align 8
global bt_realtek_fw_tabelle
bt_realtek_fw_tabelle:
    dq rbt_fw_0_name, rbt_fw_0_start, rbt_fw_0_ende
    dq rbt_fw_1_name, rbt_fw_1_start, rbt_fw_1_ende
    dq rbt_fw_2_name, rbt_fw_2_start, rbt_fw_2_ende
    dq rbt_fw_3_name, rbt_fw_3_start, rbt_fw_3_ende
    dq rbt_fw_4_name, rbt_fw_4_start, rbt_fw_4_ende
    dq rbt_fw_5_name, rbt_fw_5_start, rbt_fw_5_ende
    dq rbt_fw_6_name, rbt_fw_6_start, rbt_fw_6_ende
    dq rbt_fw_7_name, rbt_fw_7_start, rbt_fw_7_ende
    dq rbt_fw_8_name, rbt_fw_8_start, rbt_fw_8_ende
    dq rbt_fw_9_name, rbt_fw_9_start, rbt_fw_9_ende
    dq 0, 0, 0
