#!/bin/bash
# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
# usage: overlay.sh <name> <quelle-tree> <datei>...   (v12 + einzelne Dateien aus <quelle-tree>)
S=/tmp/claude-0/-home-user/fee0571a-0ab0-56bf-a83d-44133bde3696/scratchpad
N=$1; SRC=$2; shift 2
rm -rf $S/q_$N && mkdir $S/q_$N && cp -a $S/qv12/win95os $S/q_$N/ && cd $S/q_$N/win95os
for f in "$@"; do cp $S/$SRC/win95os/$f $f; done
make -j4 2>&1 | grep -E "error:|Error " | head -5
: > /tmp/www_access.log
WIN95DIR=$S/q_$N/win95os /tmp/qstart.sh 4 2048 -netdev user,id=n0 -device e1000,netdev=n0
cd $S/qtest && python3 /tmp/browse_test.py "http://test.local:8080/index.html" 100
echo "$N: Anfragen $(wc -l < /tmp/www_access.log)"
