#!/bin/sh
# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
# Prueft kernel/qjs_prelude.js auf dem Host gegen ein Schein-DOM (fake.js): Syntax, Ereignisse, URL, Speicher, Promises ...
# Aufruf aus dem Quellbaum:  sh tools/jstest/vorspann/lauf.sh
set -e
T=$(mktemp -d); Q=kernel/thirdparty/quickjs; H=tools/jstest/vorspann
gcc -O1 -w -D_GNU_SOURCE -DCONFIG_VERSION=\"ng\" -I$Q $H/main.c $Q/quickjs.c $Q/dtoa.c $Q/libregexp.c $Q/libunicode.c -o $T/hq -lm -lpthread
python3 -c "import json;print('var P=print;var PRELUDE='+json.dumps(open('kernel/qjs_prelude.js').read())+';')" > $T/pre.js
$T/hq $T/pre.js $H/fake.js $H/run.js $H/t1.js $H/t2.js
rm -rf $T
