#!/bin/sh
# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
# Host-Test WGSL: tools/wgsltest/lauf.sh  (PAR=n schaltet echte Threads ein)
set -e
D=$(cd "$(dirname "$0")/../.." && pwd); B=$D/build/wgsltest; mkdir -p $B
gcc -O1 -g -w -I$D/kernel -I$D/tools/browsertest -o $B/wgtest $D/tools/wgsltest/wgtest.c $D/kernel/wgsl.c $D/kernel/wgpu.c $D/kernel/glsl.c $D/tools/browsertest/parstub.c -lm -lpthread
$B/wgtest
