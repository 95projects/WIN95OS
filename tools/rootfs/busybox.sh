#!/bin/sh
# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
# Kleine Linux-Umgebung (Shell + ~270 Befehle: ls, cp, tar, grep, sed, awk, wget, vi ...) als Image bauen.
#   tools/rootfs/busybox.sh <Ziel-Basis> [Groesse]      z. B.  tools/rootfs/busybox.sh LINUX 16M
# Braucht (Debian/Ubuntu/WSL): apt-get download busybox-static  (kein Root noetig).
# BusyBox steht unter GPLv2; den Quelltext liefert das Ubuntu-Paket busybox (apt-get source busybox).
set -e
BASIS=${1:?Ziel-Basis}; GR=${2:-16M}
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
( cd "$T" && apt-get download busybox-static >/dev/null && dpkg-deb -x busybox-static*.deb x )
R=$T/root; mkdir -p "$R/bin" "$R/usr/bin" "$R/tmp" "$R/etc" "$R/dev/shm" "$R/root" "$R/proc" "$R/sys"
cp "$T/x/usr/bin/busybox" "$R/bin/busybox" 2>/dev/null || cp "$T/x/bin/busybox" "$R/bin/busybox"
( cd "$R/bin" && for a in $("$T/x/usr/bin/busybox" --list 2>/dev/null || ./busybox --list); do [ -e "$a" ] || ln -s busybox "$a"; done )
[ -e "$R/usr/bin/env" ] || ln -s ../../bin/busybox "$R/usr/bin/env"
# BusyBox-readlink kennt kein -e (Steam: bin_steam.sh ermittelt damit sein Datenverzeichnis) -> coreutils-readlink
# des Bausystems (braucht nur libc; die liegt im vollen Linux-Abbild bei)
[ -x /usr/bin/readlink ] && /usr/bin/readlink -e / >/dev/null 2>&1 && { rm -f "$R/bin/readlink"; cp /usr/bin/readlink "$R/bin/readlink"; }
chmod 1777 "$R/tmp"
"$(dirname "$0")/bauen.sh" "$R" "$BASIS" "$GR"
