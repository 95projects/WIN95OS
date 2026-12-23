#!/bin/bash
# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
# usage: nic_test.sh <name> <qemu-nic-args...>
N=$1; shift
S=/tmp/claude-0/-home-user/fee0571a-0ab0-56bf-a83d-44133bde3696/scratchpad
: > /tmp/www_access.log
/tmp/qstart.sh 4 2048 -netdev user,id=n0 "$@"
cd $S/qtest && python3 /tmp/browse_multi.py 1 > /tmp/multi_$N.out 2>&1
echo "== $N =="; tail -9 /tmp/multi_$N.out; grep -a "netdev\] Karte\|\[dhcp\]" serial.log | head -3; grep -a -c UNGUELTIGER serial.log
