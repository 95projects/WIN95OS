#!/bin/bash
# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
# Ton fuer Linux-Programme (Dez 2026): libasound (ALSA-Bibliothek, LGPL-2.1) und ihre Konfiguration ins Linux-Abbild.
# Die Dateien kommen vom Bausystem (Paket libasound2t64 bzw. libasound2 und libasound2-data).
#
#   tools/rootfs/ton_ergaenzen.sh <Ordner>          Rootfs-Ordner vor bauen.sh ergaenzen
#   tools/rootfs/ton_ergaenzen.sh --abbild <Basis>  fertiges Abbild <Basis>.000 ... ergaenzen (z. B. linux/LINUX)
#
# "default" ist dann plug:hw:0 (Karte "Win95OS", siehe kernel/linux_snd.c): libasound rechnet Formate und Raten um.
set -e
LIB=/usr/lib/x86_64-linux-gnu/libasound.so.2
DATEN=/usr/share/alsa
[ -e "$LIB" ] || { echo "$LIB fehlt (apt install libasound2t64)"; exit 1; }
[ -f "$DATEN/alsa.conf" ] || { echo "$DATEN/alsa.conf fehlt (apt install libasound2-data)"; exit 1; }
ECHT=$(readlink -f "$LIB"); NAME=$(basename "$ECHT")

if [ "$1" != "--abbild" ]; then
    R=${1:?Ordner}
    L64=$R/lib/x86_64-linux-gnu
    mkdir -p "$L64" "$R/usr/share"
    cp "$ECHT" "$L64/$NAME"; ln -sf "$NAME" "$L64/libasound.so.2"
    rm -rf "$R/usr/share/alsa"; cp -r "$DATEN" "$R/usr/share/alsa"
    echo "fertig: $R"
    exit 0
fi

BASIS=${2:?Basis, z. B. linux/LINUX}
ls "$BASIS".[0-9][0-9][0-9] >/dev/null
T=$(mktemp -d)
cat "$BASIS".[0-9][0-9][0-9] > "$T/abbild.img"
K=$T/befehle.txt
{
    echo "rm /lib/x86_64-linux-gnu/$NAME"
    echo "rm /lib/x86_64-linux-gnu/libasound.so.2"
    echo "write $ECHT /lib/x86_64-linux-gnu/$NAME"
    echo "symlink /lib/x86_64-linux-gnu/libasound.so.2 $NAME"
    echo "mkdir /usr/share/alsa"
    ( cd "$DATEN" && find . -mindepth 1 -type d | sort | sed 's#^\./##' | while read d; do echo "mkdir /usr/share/alsa/$d"; done )
    ( cd "$DATEN" && find . -type f | sort | sed 's#^\./##' | while read f; do echo "rm /usr/share/alsa/$f"; echo "write $DATEN/$f /usr/share/alsa/$f"; done )
} > "$K"
debugfs -w -f "$K" "$T/abbild.img" >/dev/null 2>&1
e2fsck -fy "$T/abbild.img" >/dev/null 2>&1 || true   # debugfs setzt keine Zaehler nach: gleicht e2fsck an
e2fsck -fn "$T/abbild.img" >/dev/null
rm -f "$BASIS".[0-9][0-9][0-9]
split -b 268435456 -d --suffix-length=3 "$T/abbild.img" "$BASIS."
rm -rf "$T"
ls -l "$BASIS".[0-9][0-9][0-9]
