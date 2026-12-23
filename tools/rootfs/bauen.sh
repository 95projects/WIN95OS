#!/bin/sh
# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
# Baut das Linux-Dateisystem (ext2) fuer die Linux-Laufzeit von Win95OS aus einem Ordner.
#   tools/rootfs/bauen.sh <Ordner> <Ziel-Basis> [Groesse]
# Beispiel: tools/rootfs/bauen.sh rootfs LINUX 2G   ->  LINUX.000, LINUX.001, ... (je 256 MB)
# Die Teile kommen auf das Win95OS-Laufwerk neben die Wurzel, z. B. W:\LINUX.000 (Wurzel \LINUX) oder
# W:\DATEN\Name\ROOT.000 (Wurzel C:\DATEN\Name\ROOT). Gestartet wird mit:  linux /bin/sh
set -e
[ $# -ge 2 ] || { echo "Aufruf: $0 <Ordner> <Ziel-Basis> [Groesse, z. B. 512M]"; exit 1; }
SRC=$1; BASIS=$2; GR=${3:-512M}
rm -f "$BASIS.img" "$BASIS".[0-9][0-9][0-9]
mke2fs -q -t ext2 -b 4096 -O ^resize_inode -d "$SRC" "$BASIS.img" "$GR"
e2fsck -fn "$BASIS.img" >/dev/null
split -b 268435456 -d --suffix-length=3 "$BASIS.img" "$BASIS."
rm -f "$BASIS.img"
ls -l "$BASIS".[0-9][0-9][0-9]
