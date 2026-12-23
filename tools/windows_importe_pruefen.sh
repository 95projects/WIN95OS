#!/bin/bash
# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
# Zeigt, welche Importe eines Windows-Programms (PE32+) die Windows-Schicht noch nicht kennt.
# Aufruf: tools/windows_importe_pruefen.sh programm.exe [weitere.exe ...]
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
cat kernel/windows_*.c | grep -oE '\b(C|CA|A|AL|CD|D)\(\s*"?[A-Za-z_0-9]+' | sed -E 's/.*\(\s*"?//' | sort -u > $tmp/bekannt
[ -f build/helfer/namen.txt ] && sed 's/^w95_//' build/helfer/namen.txt >> $tmp/bekannt
for exe in "$@"; do
  echo "== $exe"
  x86_64-w64-mingw32-objdump -p "$exe" | sed -n '/DLL Name/,$p' | grep -E "DLL Name|^\s+[0-9a-f]+\s+[0-9]+\s+\S+$" | awk '/DLL Name/{d=$3;next}{print d, $3}' | sort -u > $tmp/imps
  gesamt=$(wc -l < $tmp/imps); fehlt=0
  while read d n; do grep -qxF "$n" $tmp/bekannt || { echo "  FEHLT $d $n"; fehlt=$((fehlt+1)); }; done < $tmp/imps
  echo "  $gesamt Importe, $fehlt fehlen"
done
rm -rf $tmp
