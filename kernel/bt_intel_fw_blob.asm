; AUTOMATISCH ERZEUGT von tools/gen_ibt_blob.sh (Makefile) -- nicht von Hand bearbeiten.
; Tabelle der eingebundenen Intel-Bluetooth-Firmware: Name, Anfang, Ende. Ende der Tabelle: Name 0.
[BITS 64]
section .rodata
align 8
global bt_intel_fw_tabelle
bt_intel_fw_tabelle:
    dq 0, 0, 0
