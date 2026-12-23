#!/bin/bash
# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
cd /tmp/claude-0/-home-user/fee0571a-0ab0-56bf-a83d-44133bde3696/scratchpad/qtest
pkill qemu-system 2>/dev/null; sleep 1
cp /usr/share/OVMF/OVMF_VARS_4M.fd vars.fd; cp win95os/build/win95os.img disk.img; rm -f serial.log mon.sock gdb.out
SMP=$1; MEM=$2; shift 2
nohup gdb -batch -ex run -ex bt -ex "thread apply all bt 8" --args qemu-system-x86_64 -machine q35 -cpu max -drive if=pflash,format=raw,readonly=on,file=/usr/share/OVMF/OVMF_CODE_4M.fd -drive if=pflash,format=raw,file=vars.fd -drive format=raw,file=disk.img -m $MEM -smp $SMP -serial file:serial.log -vga std -display none -monitor unix:mon.sock,server,nowait "$@" > gdb.out 2>&1 &
