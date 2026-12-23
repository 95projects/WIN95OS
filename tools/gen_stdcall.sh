#!/bin/sh
# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
# Erzeugt kernel/windows32_sd.c aus den MinGW-i686-Importbibliotheken (Paket gcc-mingw-w64-i686).
L=/usr/i686-w64-mingw32/lib
for l in kernel32 user32 gdi32 advapi32 shell32 ole32 comctl32 ws2_32 shlwapi comdlg32 oleaut32 version winmm ntdll crypt32 wsock32 mswsock wininet psapi imm32 iphlpapi dbghelp dwmapi bcrypt userenv setupapi secur32 netapi32 rpcrt4 winspool uxtheme wtsapi32 dnsapi powrprof normaliz winhttp hid dinput8 dsound avrt cfgmgr32 imagehlp urlmon mpr msimg32 opengl32 glu32 wldap32 cryptsp wintrust; do
  i686-w64-mingw32-nm $L/lib$l.a 2>/dev/null | awk '$2=="T" && $3 ~ /^_[A-Za-z0-9_]+@[0-9]+$/ {print $3}'
done | sed 's/^_//' | awk -F@ '{print $1, $2}' | LC_ALL=C sort -u | awk '{v[$1]=$2} END{for(k in v) print k, v[k]}' | LC_ALL=C sort > /tmp/sd3.txt
{ echo '/* GENERIERT (tools/gen_stdcall.sh): Argument-Bytes der stdcall-Funktionen (aus den MinGW-Importbibliotheken, Name@N). Nicht von Hand aendern. */'
  echo '#include <stdint.h>'; echo 'struct w32_sd { const char* n; uint16_t b; };'; echo 'const struct w32_sd w32_sd_tab[] = {'
  awk '{printf "{\"%s\",%d},\n",$1,$2}' /tmp/sd3.txt; echo '};'; echo 'const int w32_sd_n = sizeof w32_sd_tab / sizeof w32_sd_tab[0];'; } > "$(dirname $0)/../kernel/windows32_sd.c"
