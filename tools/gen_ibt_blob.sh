#!/bin/sh
# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
# Erzeugt kernel/bt_intel_fw_blob.asm aus allen Dateien firmware/ibt-*.sfi / *.ddc
# (Intel-Bluetooth-Firmware aus dem linux-firmware-Paket, Ordner intel/; siehe firmware/WHENCE.md).
# Aufruf (aus dem Projektordner): sh tools/gen_ibt_blob.sh > kernel/bt_intel_fw_blob.asm
echo "; AUTOMATISCH ERZEUGT von tools/gen_ibt_blob.sh (Makefile) -- nicht von Hand bearbeiten."
echo "; Tabelle der eingebundenen Intel-Bluetooth-Firmware: Name, Anfang, Ende. Ende der Tabelle: Name 0."
echo "[BITS 64]"
echo "section .rodata"
i=0
for f in firmware/ibt-*; do
    [ -f "$f" ] || continue
    echo "align 16"
    echo "ibt_fw_${i}_start:"
    echo "incbin \"$f\""
    echo "ibt_fw_${i}_ende:"
    i=$((i + 1))
done
i=0
for f in firmware/ibt-*; do
    [ -f "$f" ] || continue
    n=$(basename "$f")
    echo "ibt_fw_${i}_name: db \"$n\", 0"
    i=$((i + 1))
done
echo "align 8"
echo "global bt_intel_fw_tabelle"
echo "bt_intel_fw_tabelle:"
i=0
for f in firmware/ibt-*; do
    [ -f "$f" ] || continue
    echo "    dq ibt_fw_${i}_name, ibt_fw_${i}_start, ibt_fw_${i}_ende"
    i=$((i + 1))
done
echo "    dq 0, 0, 0"
