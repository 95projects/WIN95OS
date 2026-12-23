#!/bin/bash
# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
# Baut userlib/windows_helfer/helfer.c zu w95crt.dll und bettet sie in kernel/windows_helfer.c ein.
set -e
cd "$(dirname "$0")/.."
D=userlib/windows_helfer; B=build/helfer; mkdir -p $B
CC=x86_64-w64-mingw32-gcc
MODS="helfer seh gui controls controls2 dialogs menus d3d9 d3d9s d3d11 d3d11r d3d11d d3d11s extra extra2 controls3 icons controls4 ucrt2 winrt ttf dwrite kompat ntdatei kompat2 faser geraete kompat3 kompat4 fmifs dateidlg shelllink ton ton2"
OBJS=""; for q in $MODS; do OBJS="$OBJS $B/$q.o"; done
for q in $MODS; do $CC -O2 -c -ffreestanding -fno-builtin-printf -fno-stack-protector -mno-stack-arg-probe -fno-omit-frame-pointer -fno-strict-aliasing -o $B/$q.o $D/$q.c -Wno-attributes; done
# Export-Liste: alle w95_*-Funktionen unter ihrem Namen ohne Praefix
x86_64-w64-mingw32-nm $OBJS | awk '$2=="T" && $3 ~ /^w95_/ && $3 !~ /dummy|cbrt_/ {print $3}' | sort > $B/namen.txt
{ echo "LIBRARY w95crt.dll"; echo "EXPORTS"; while read n; do echo "  ${n#w95_}=$n"; done < $B/namen.txt; } > $D/helfer.def
# Minimale Import-Bibliothek fuer msvcrt.dll (die Distributions-libmsvcrt.a laesst den Linker abstuerzen)
$CC -shared -nostartfiles -nostdlib -o $B/t.dll $OBJS -Wl,--entry=DllMain -Wl,--warn-unresolved-symbols -lkernel32 -ldxguid -luuid -lmingwex -lgcc 2>&1 | grep -oE "undefined reference to .[^']+'" | sed "s/.*[\`']\(.*\)'/\1/;s/.*to .//" | sort -u > $B/undef.txt || true
{ echo "LIBRARY msvcrt.dll"; echo EXPORTS; grep -vE '^(__imp_|__mingw|__ms_)' $B/undef.txt; echo "_aligned_malloc _aligned_free _msize free realloc fputc fputwc fgetwc getc isspace iswctype isxdigit localeconv mbrlen mbrtowc strerror strtoll strtoull tolower towlower ungetc ungetwc wcrtomb wcstoul _hypot _lock_file _unlock_file atexit frexp malloc memcpy memmove memset strlen strcmp strchr strcpy wcslen wcscmp wcsncmp wcstol strtol strtoul nextafter fwrite _errno ___mb_cur_max_func ___lc_codepage_func __acrt_iob_func _wfopen _msize" | tr ' ' '\n'; } | awk 'NF && (NR<3 || !s[$0]++)' > $B/msvcrt_min.def
x86_64-w64-mingw32-dlltool -m i386:x86-64 -d $B/msvcrt_min.def -l $B/libmsvcrt_min.a
{ echo 'LIBRARY user32.dll'; echo EXPORTS; for n in CreateWindowRaw DestroyRaw WndProc ChildList PaintPending SetWndProc DefProc BeginPaint Tick SetMenuBar PopupOpen PopupPoll ClassMenu BlitARGB ShowWindow GetMessage PeekMessage Datentraeger Formatieren Volume Ton; do echo "w95k_$n"; done; } > $B/w95k.def
x86_64-w64-mingw32-dlltool -m i386:x86-64 -d $B/w95k.def -l $B/libw95kimp.a
{ echo "LIBRARY msimg32.dll"; echo EXPORTS; echo TransparentBlt; } > $B/msimg.def
x86_64-w64-mingw32-dlltool -m i386:x86-64 -d $B/msimg.def -l $B/libmsimg32.a
$CC -shared -nostartfiles -nostdlib -o $B/w95crt.dll $OBJS $D/helfer.def -Wl,--entry=DllMain -Wl,--disable-runtime-pseudo-reloc -Wl,--image-base=0x180000000 -L$B -Wl,--start-group -lmingwex -lmsvcrt_min -lw95kimp -lmsimg32 -luser32 -lgdi32 -ladvapi32 -lole32 -lkernel32 -ldxguid -luuid -lgcc -Wl,--end-group -s
python3 - <<PY
d=open("$B/w95crt.dll","rb").read()
o="/* AUTOMATISCH ERZEUGT von tools/windows_helfer_bauen.sh */\n#include <stdint.h>\nconst uint8_t w_helfer_dll[] = {\n"
o+=",".join(str(b) for b in d)+"\n};\nconst uint32_t w_helfer_dll_n = %d;\n"%len(d)
open("kernel/windows_helfer.c","w").write(o)
print("w95crt.dll", len(d), "Bytes,", len(open("$B/namen.txt").read().split()), "Exporte")
PY
