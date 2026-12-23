#!/bin/bash
# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
# Rechnertest fuer kernel/videoquelle.c (Auflöser) und kernel/werbeblocker.c (Filter): reine Funktionen, mit ASan/UBSan.
# Aufruf: bash tools/videoquelle_test/test.sh
set -e
D=$(mktemp -d); trap 'rm -rf "$D"' EXIT
cp kernel/videoquelle.c kernel/videoquelle.h kernel/werbeblocker.c kernel/werbeblocker.h tools/videoquelle_test/test.c "$D"/   # eigene Kopie: "string.h" soll das System-Header sein, nicht kernel/string.h
gcc -g -fsanitize=address,undefined -fno-sanitize-recover=undefined -Wall -Wextra -DVQ_HOST_TEST -DWB_HOST_TEST "$D/test.c" "$D/videoquelle.c" "$D/werbeblocker.c" -o "$D/t"
ASAN_OPTIONS=detect_leaks=0 "$D/t"
