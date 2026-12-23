#!/bin/bash
# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
# .NET-Laufzeit fuer Linux-Programme (Dez 2026): Ubuntu-Pakete dotnet-host-8.0, dotnet-hostfxr-8.0 und dotnet-runtime-8.0 (MIT-Lizenz, Quelle:
# Ubuntu-Quellpaket dotnet8, siehe PAKETE.TXT) ins Linux-Abbild. Die Bibliotheken, die die Laufzeit braucht (libstdc++, libicu, libssl, zlib), liegen schon im Abbild.
#
#   tools/rootfs/dotnet_ergaenzen.sh <Ordner mit entpackten Paketen> --abbild <Basis>   fertiges Abbild <Basis>.000 ... ergaenzen (z. B. linux/LINUX)
#
# Vorbereitung (auf dem Bausystem):
#   mkdir deb && cd deb && apt-get download dotnet-host-8.0 dotnet-hostfxr-8.0 dotnet-runtime-8.0
#   for d in *.deb; do dpkg-deb -x $d ../dotnet-entpackt; done
set -e
R=${1:?Ordner mit entpackten Paketen}
[ "$2" = "--abbild" ] || { echo "Aufruf: $0 <Ordner> --abbild <Basis>"; exit 1; }
BASIS=${3:?Basis, z. B. linux/LINUX}
[ -x "$R/usr/lib/dotnet/dotnet" ] || { echo "$R/usr/lib/dotnet/dotnet fehlt"; exit 1; }
ls "$BASIS".[0-9][0-9][0-9] >/dev/null
T=$(mktemp -d)
cat "$BASIS".[0-9][0-9][0-9] > "$T/abbild.img"
K=$T/befehle.txt
(
    cd "$R"
    for d in etc etc/dotnet etc/profile.d usr usr/lib usr/bin usr/share usr/share/doc; do echo "mkdir /$d"; done
    find usr/lib/dotnet etc/dotnet etc/profile.d usr/share/doc/dotnet-host-8.0 usr/share/doc/dotnet-hostfxr-8.0 usr/share/doc/dotnet-runtime-8.0 -type d 2>/dev/null | sort | while read d; do echo "mkdir /$d"; done
    find usr/lib/dotnet etc/dotnet etc/profile.d usr/share/doc/dotnet-host-8.0 usr/share/doc/dotnet-hostfxr-8.0 usr/share/doc/dotnet-runtime-8.0 -type f 2>/dev/null | sort | while read f; do
        echo "rm /$f"; echo "write $R/$f /$f"
        if [ -x "$f" ]; then echo "set_inode_field /$f mode 0100755"; fi
    done
    find usr/lib/dotnet usr/bin usr/share/doc/dotnet-host-8.0 usr/share/doc/dotnet-hostfxr-8.0 usr/share/doc/dotnet-runtime-8.0 -type l | sort | while read l; do echo "rm /$l"; echo "symlink /$l $(readlink "$l")"; done
    if [ -e usr/bin/dotnet ] && [ ! -L usr/bin/dotnet ]; then echo "rm /usr/bin/dotnet"; echo "write $R/usr/bin/dotnet /usr/bin/dotnet"; fi
) > "$K"
debugfs -w -f "$K" "$T/abbild.img" >"$T/debugfs.log" 2>&1
e2fsck -fy "$T/abbild.img" >/dev/null 2>&1 || true   # debugfs setzt keine Zaehler nach: gleicht e2fsck an
e2fsck -fn "$T/abbild.img" >/dev/null
rm -f "$BASIS".[0-9][0-9][0-9]
split -b 268435456 -d --suffix-length=3 "$T/abbild.img" "$BASIS."
rm -rf "$T"
ls -l "$BASIS".[0-9][0-9][0-9]
