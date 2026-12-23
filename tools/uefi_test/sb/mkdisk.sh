#!/bin/bash
# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
# mkdisk.sh out.img files...   (sbtest.efi wird BOOTX64.EFI)
out=$1; shift
rm -f $out; truncate -s 64M $out
printf 'label: gpt\nstart=2048, size=126976, type=U\n' | sfdisk -q $out >/dev/null
rm -f esp.fat; truncate -s 60M esp.fat; mkfs.fat -F32 esp.fat >/dev/null
mmd -i esp.fat ::/EFI ::/EFI/BOOT
mcopy -i esp.fat ${BOOT:-sbtest.efi} ::/EFI/BOOT/BOOTX64.EFI
for f in "$@"; do mcopy -i esp.fat $f ::/$(basename $f); done
dd if=esp.fat of=$out bs=512 seek=2048 conv=notrunc status=none
