#!/bin/bash
# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
# Rechnertest fuer ScanDisk/FAT32 gegen echte, absichtlich beschaedigte FAT32-Abbilder (Gegenprobe: fsck.fat).
# Voraussetzung: gcc, python3, dosfstools (mkfs.fat, fsck.fat), mtools (mmd, mcopy). Aufruf aus dem Projektordner:
#   bash tools/scandisk_test/abbild_test.sh
set -e
P="$(cd "$(dirname "$0")/../.." && pwd)"
T="$(mktemp -d)"; cp "$P/tools/scandisk_test/mk.py" "$P/tools/scandisk_test/scen.py" "$T/"
gcc -w -std=gnu11 -g -DFAT32_OHNE_PORTIO -I"$P/kernel" -o "$T/abbildtest" "$P/tools/scandisk_test/abbild_test.c" "$P/kernel/fat32.c" "$P/kernel/scandisk.c"
cd "$T"; fehler=0
pruefe() {   # Name, erwartete Anzahl Probleme (>0)
  python3 scen.py "$1" >/dev/null; cp "img_$1.img" "r_$1.img"
  n=$(./abbildtest "img_$1.img" | sed -n 's/^PROBLEME: //p')
  [ "$n" -gt 0 ] || { echo "FEHLER $1: Schaden nicht erkannt"; fehler=1; }
  ./abbildtest "r_$1.img" repair >/dev/null
  nach=$(./abbildtest "r_$1.img" | sed -n 's/^PROBLEME: //p')
  fsck.fat -n "r_$1.img" >/dev/null 2>&1 && f=ok || f=BEFUND
  echo "$1: $n Problem(e) -> nach Reparatur: $nach, fsck.fat: $f"
  [ "$nach" = "0" ] && [ "$f" = "ok" ] || fehler=1
}
python3 scen.py clean >/dev/null
[ "$(./abbildtest img_clean.img | sed -n 's/^PROBLEME: //p')" = "0" ] && echo "clean: 0 Probleme" || { echo "FEHLER clean"; fehler=1; }
for s in lost invalid cross fatdiff invfirst crossfirst badmark multi; do pruefe $s; done
# Abbruch (Esc): -2 und das Abbild bleibt byte-gleich
cp img_multi.img ab.img; sum1=$(md5sum < ab.img)
./abbildtest ab.img abbruch | grep -q "PROBLEME: -2" && [ "$(md5sum < ab.img)" = "$sum1" ] && echo "abbruch: -2, nichts geschrieben" || { echo "FEHLER abbruch"; fehler=1; }
[ $fehler = 0 ] && echo "ALLE TESTS OK" || { echo "FEHLER"; exit 1; }
