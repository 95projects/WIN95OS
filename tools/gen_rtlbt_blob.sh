#!/bin/sh
# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
# Erzeugt kernel/bt_realtek_fw_blob.asm aus allen Dateien firmware/rtl*_fw.bin und firmware/rtl*_config.bin
# (Realtek-Bluetooth-Firmware aus linux-firmware, Ordner rtl_bt/; siehe firmware/WHENCE.md).
# Aufruf (aus dem Projektordner): sh tools/gen_rtlbt_blob.sh > kernel/bt_realtek_fw_blob.asm
echo "; AUTOMATISCH ERZEUGT von tools/gen_rtlbt_blob.sh (Makefile) -- nicht von Hand bearbeiten."
echo "; Tabelle der eingebundenen Realtek-Bluetooth-Firmware: Name, Anfang, Ende. Ende der Tabelle: Name 0."
echo "[BITS 64]"
echo "section .rodata"
i=0
for f in firmware/rtl*_fw.bin firmware/rtl*_config.bin; do
    [ -f "$f" ] || continue
    echo "align 16"
    echo "rbt_fw_${i}_start:"
    echo "incbin \"$f\""
    echo "rbt_fw_${i}_ende:"
    i=$((i + 1))
done
i=0
for f in firmware/rtl*_fw.bin firmware/rtl*_config.bin; do
    [ -f "$f" ] || continue
    n=$(basename "$f")
    echo "rbt_fw_${i}_name: db \"$n\", 0"
    i=$((i + 1))
done
echo "align 8"
echo "global bt_realtek_fw_tabelle"
echo "bt_realtek_fw_tabelle:"
i=0
for f in firmware/rtl*_fw.bin firmware/rtl*_config.bin; do
    [ -f "$f" ] || continue
    echo "    dq rbt_fw_${i}_name, rbt_fw_${i}_start, rbt_fw_${i}_ende"
    i=$((i + 1))
done
echo "    dq 0, 0, 0"
