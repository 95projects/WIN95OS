#!/bin/bash
# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
# Baut userlib/windows_helfer (32-Bit-Fassung) zu w95crt32.dll und bettet sie in kernel/windows_helfer32.c ein.
# Gegenstueck zu windows_helfer_bauen.sh (x64). Braucht gcc-mingw-w64-i686. d3d und seh (x64-SEH) sind nicht dabei.
set -e
cd "$(dirname "$0")/.."
D=userlib/windows_helfer; B=build/helfer32; mkdir -p $B
CC=i686-w64-mingw32-gcc
MODS="helfer gui controls controls2 dialogs menus extra extra2 controls3 icons controls4 seh32 ucrt2 kompat ntdatei faser dateidlg ton ton2"
# 32-Bit-Symbole tragen einen Unterstrich: die Alias-Zeilen (.globl/.set) in helfer.c entsprechend anpassen
sed 's/\.globl \([A-Za-z_0-9]*\)\\n\.set \1, \(w95_[A-Za-z_0-9]*\)/.globl _\1\\n.set _\1, _\2/' $D/helfer.c > $B/helfer_32.c
OBJS=""
for q in $MODS; do
  src=$D/$q.c; [ $q = helfer ] && src=$B/helfer_32.c
  X=""; case $q in ton|ton2) X="-msse2 -mfpmath=sse";; esac   # Ton-Mischer: SSE2 statt x87 (jede x86-64-CPU hat SSE2)
  $CC -O2 $X -c -ffreestanding -fno-builtin-printf -fno-stack-protector -mno-stack-arg-probe -fno-omit-frame-pointer -fno-strict-aliasing -I$D -o $B/$q.o $src -Wno-attributes
  OBJS="$OBJS $B/$q.o"
done
i686-w64-mingw32-nm $OBJS | awk '$2=="T" && $3 ~ /^_w95_/ && $3 !~ /dummy|cbrt_/ {print $3}' | sed 's/^_//' | sort -u > $B/namen.txt
{ echo "LIBRARY w95crt32.dll"; echo "EXPORTS"; while read n; do b=${n%%@*}; echo "  ${b#w95_}=$n"; done < $B/namen.txt; } > $B/helfer32.def
# nicht aufgeloeste Namen sammeln -> minimale msvcrt-Importbibliothek
$CC -shared -nostartfiles -nostdlib -o $B/t.dll $OBJS -Wl,--entry=_DllMain@12 -Wl,--warn-unresolved-symbols -lkernel32 -luser32 -lgdi32 -lole32 -lmingwex -lgcc 2>&1 | grep -oE "undefined reference to .[^']+'" | sed "s/.*to .//; s/'$//" | sort -u > $B/undef.txt || true
{ echo "LIBRARY msvcrt.dll"; echo EXPORTS; grep -vE '^_imp_|w95|@' $B/undef.txt; echo "_aligned_malloc _aligned_free _msize free realloc malloc memcpy memcmp memmove memset strlen strcmp strchr strcpy wcslen wcscmp wcsncmp atexit _hypot" | tr ' ' '\n'; } | awk 'NF && (NR<3 || !s[$0]++)' > $B/m2.def
i686-w64-mingw32-dlltool -m i386 -d $B/m2.def -l $B/libmsvcrt_min.a
{ echo 'LIBRARY user32.dll'; echo EXPORTS; for n in CreateWindowRaw DestroyRaw WndProc ChildList PaintPending SetWndProc DefProc BeginPaint Tick SetMenuBar PopupOpen PopupPoll ClassMenu BlitARGB ShowWindow GetMessage PeekMessage Datentraeger Formatieren Volume Ton; do echo "w95k_$n"; done; } > $B/w95k.def
i686-w64-mingw32-dlltool -m i386 -d $B/w95k.def -l $B/libw95kimp.a
{ echo "LIBRARY msimg32.dll"; echo EXPORTS; echo TransparentBlt@44; } > $B/msimg.def; i686-w64-mingw32-dlltool -m i386 -k -d $B/msimg.def -l $B/libmsimg32.a
$CC -shared -nostartfiles -nostdlib -o $B/w95crt32.dll $OBJS $B/helfer32.def -Wl,--entry=_DllMain@12 -Wl,--kill-at -Wl,--disable-runtime-pseudo-reloc -Wl,--image-base=0x60000000 -L$B -Wl,--start-group -lmingwex -lmsvcrt_min -lw95kimp -lmsimg32 -luser32 -lgdi32 -ladvapi32 -lole32 -lkernel32 -lgcc -Wl,--end-group -s
python3 - <<PY
d=open("$B/w95crt32.dll","rb").read()
o="/* AUTOMATISCH ERZEUGT von tools/windows_helfer32_bauen.sh */\n#include <stdint.h>\nconst uint8_t w_helfer32_dll[] = {\n"
o+=",".join(str(b) for b in d)+"\n};\nconst uint32_t w_helfer32_dll_n = %d;\n"%len(d)
open("kernel/windows_helfer32.c","w").write(o)
print("w95crt32.dll", len(d), "Bytes,", len(open("$B/namen.txt").read().split()), "Exporte")
PY
