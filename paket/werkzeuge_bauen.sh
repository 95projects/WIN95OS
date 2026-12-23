#!/bin/sh
# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
# Baut die vorgefertigten Programme der Pakete LINUX.PKG und WINDOWS.PKG neu (die Ergebnisse liegen im Quellbaum,
# damit "make" kein statisches gcc / kein mingw braucht).
# Braucht: gcc mit glibc-static, x86_64-w64-mingw32-gcc.
set -e
cd "$(dirname "$0")"
gcc -static -O1 -DMODUS_DEB -o linuxwerk/debinst.elf linuxwerk/linuxwerk.c
gcc -static -O1 -o linuxwerk/lsh.elf linuxwerk/linuxwerk.c
strip linuxwerk/*.elf
x86_64-w64-mingw32-gcc -O1 -o windowswerk/winschicht.exe windowswerk/winschicht.c
x86_64-w64-mingw32-strip windowswerk/winschicht.exe
