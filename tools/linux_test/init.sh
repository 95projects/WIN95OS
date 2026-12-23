#!/bin/sh
# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
mount -t proc proc /proc; mount -t sysfs sys /sys; mount -t devtmpfs dev /dev
echo "=== Win95OS-VM: Linux laeuft ==="
uname -a
insmod /lib/libahci.ko
insmod /lib/ahci.ko
sleep 1
ls /sys/block
mkdir /mnt
mount -t ext4 /dev/sda /mnt && cat /mnt/hallo.txt && md5sum /mnt/zufall.bin
echo "geschrieben vom Gast" > /mnt/gast.txt
umount /mnt
echo "=== Ende ==="
poweroff -f
