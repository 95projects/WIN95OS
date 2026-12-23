#!/bin/sh
# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
# Host-Test Render-Pipeline: tools/wgsltest/rlauf.sh
set -e
D=$(cd "$(dirname "$0")/../.." && pwd); B=$D/build/wgsltest; mkdir -p $B
gcc -O1 -g -w -fsanitize=address,undefined -I$D/kernel -I$D/tools/browsertest -o $B/rtest $D/tools/wgsltest/rtest.c $D/kernel/wgsl.c $D/kernel/wgpu.c $D/kernel/glsl.c $D/tools/browsertest/parstub.c -lm -lpthread
ASAN_OPTIONS=detect_leaks=0 $B/rtest
