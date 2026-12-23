#!/bin/bash
# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
# usage: bisect.sh <archiv> <name>
S=/tmp/claude-0/-home-user/fee0571a-0ab0-56bf-a83d-44133bde3696/scratchpad
rm -rf $S/q_$2 && mkdir $S/q_$2 && tar xzf $1 -C $S/q_$2 && cd $S/q_$2/win95os && make clean >/dev/null 2>&1; make -j4 >/dev/null 2>&1
: > /tmp/www_access.log
WIN95DIR=$S/q_$2/win95os /tmp/qstart.sh 4 2048 -netdev user,id=n0 -device e1000,netdev=n0
cd $S/qtest && python3 /tmp/browse_test.py "http://test.local:8080/index.html" 100
echo "$2: Anfragen $(wc -l < /tmp/www_access.log)"
