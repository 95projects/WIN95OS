#!/bin/sh
# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
# Ergaenzt einen Linux-Wurzelordner (vor tools/rootfs/bauen.sh) um Teile, die Steam fuer Linux und viele
# Programme erwarten. Quelle ist das Bausystem (Ubuntu 24.04 / Debian, amd64 mit i386-Bibliotheken).
#   tools/rootfs/glibc_ergaenzen.sh <Ordner>
# Wichtig: libc im Ordner muss dieselbe glibc-Version sein wie auf dem Bausystem (wird geprueft).
#  - coreutils-readlink statt BusyBox (bin_steam.sh braucht "readlink -e")
#  - file (kleiner Ersatz: nur ELF 32/64 Bit; Steam-Laufzeit setup.sh)
#  - ldd (Steam prueft damit, ob 32-Bit-Programme laufen; ohne ldd meldet es "libc.so.6 fehlt")
#  - ldconfig + /etc/ld.so.conf + /etc/ld.so.cache (64 und 32 Bit)
#  - libdl.so.2, libpthread.so.0, librt.so.1, libutil, libresolv, libanl, libnss_* (seit glibc 2.34 nur Platzhalter,
#    aeltere Programme wie die Steam-Laufzeit verlangen sie trotzdem)
#  - libcap.so.2 (srt-bwrap)
#  - /etc/passwd und /etc/group mit Benutzer "user" (UID 1000 = was die Linux-Schicht als getuid() meldet)
set -e
R=${1:?Ordner}
L64=$R/lib/x86_64-linux-gnu; L32=$R/usr/lib/i386-linux-gnu
[ -f "$L64/libc.so.6" ] || { echo "$L64/libc.so.6 fehlt"; exit 1; }
cmp -s "$L64/libc.so.6" /lib/x86_64-linux-gnu/libc.so.6 || { echo "glibc im Ordner und auf dem Bausystem verschieden - abgebrochen"; exit 1; }
rm -f "$R/bin/readlink"; cp /usr/bin/readlink "$R/bin/readlink"
mkdir -p "$R/usr/bin" "$R/sbin" "$R/etc"
cp /usr/bin/ldd "$R/usr/bin/ldd"
# file(1)-Ersatz (eigener Code, tools/rootfs/file.c): setup.sh der Steam-Laufzeit ruft "file -L" auf und bricht ohne es bei 22 % ab
gcc -static -O2 -o "$R/usr/bin/file" "$(dirname "$0")/file.c"
if [ -x /sbin/ldconfig.real ]; then cp /sbin/ldconfig.real "$R/sbin/ldconfig"; else cp /sbin/ldconfig "$R/sbin/ldconfig"; fi
for f in libdl.so.2 libpthread.so.0 librt.so.1 libutil.so.1 libresolv.so.2 libanl.so.1 libnss_files.so.2 libnss_dns.so.2; do
    [ -e "$L64/$f" ] || cp -L "/lib/x86_64-linux-gnu/$f" "$L64/"
done
# libcap: Steams srt-bwrap (Benutzer-Namensraeume) braucht sie, auf Ubuntu/Debian immer vorhanden
for f in libcap.so.2; do [ -e "$L64/$f" ] || { [ -e "/lib/x86_64-linux-gnu/$f" ] && cp -L "/lib/x86_64-linux-gnu/$f" "$L64/"; } || true; done
if [ -d "$L32" ]; then
    for f in libdl.so.2 libpthread.so.0 librt.so.1 libutil.so.1 libresolv.so.2 libnss_files.so.2 libnss_dns.so.2; do
        [ -e "$L32/$f" ] || { [ -e "/usr/lib/i386-linux-gnu/$f" ] && cp -L "/usr/lib/i386-linux-gnu/$f" "$L32/"; } || true
    done
fi
printf '/lib/x86_64-linux-gnu\n/usr/lib/x86_64-linux-gnu\n/lib/i386-linux-gnu\n/usr/lib/i386-linux-gnu\n/lib32\n' > "$R/etc/ld.so.conf"
if [ -x /sbin/ldconfig.real ]; then /sbin/ldconfig.real -r "$R"; else /sbin/ldconfig -r "$R"; fi
[ -f "$R/etc/passwd" ] || printf 'root:x:0:0:root:/root:/bin/bash\nuser:x:1000:1000:user:/home/user:/bin/bash\n' > "$R/etc/passwd"
[ -f "$R/etc/group" ] || printf 'root:x:0:\nuser:x:1000:\n' > "$R/etc/group"
mkdir -p "$R/home/user"; chown 1000:1000 "$R/home/user" 2>/dev/null || true
echo "fertig: $R"
