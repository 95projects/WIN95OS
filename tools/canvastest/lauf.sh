#!/bin/sh
# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
# Host-Test <canvas>/JavaScript: HTML -> Skripte (echtes qjs_dom.c + qjs_prelude.js + canvas.c + vg.c) -> Layout -> Painter -> PNG.
# Aufruf: tools/canvastest/lauf.sh seite.html [breite hoehe ms]   (Ergebnis: build/canvastest/<name>.png, Konsole auf stderr)
set -e
D=$(cd "$(dirname "$0")/../.." && pwd)
B=${HB:-$D/build/canvastest}; Q=$D/kernel/thirdparty/quickjs
mkdir -p $B/inc
SRC=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
cd $B
for f in html css cssval cssprop css_ua layout layout_flex layout_grid layout_inline layout_table render render_gfx text font style formular js_dom canvas vg svg svgfx qjs_dom cssanim cssfilter cssclip cssneu cssmehr csstf layout_spalten wfont woff2 brotli brotli_daten inflate hoeflich glsl webgl wgsl wgpu dateizugriff; do cp $D/kernel/$f.c .; done
cp $D/kernel/*.h inc/ 2>/dev/null
for h in html css cssint style layout layoutint render renderint text font formular browserbild js_dom js_dn qjs_glue cookies webspeicher canvas vg svg glsl webgl wgsl wgpu; do cp $D/kernel/$h.h inc/; done
cp $D/tools/browsertest/*.h inc/
cp $D/tools/canvastest/main.c $D/tools/canvastest/shim.c $D/tools/canvastest/stubs2.c $D/tools/canvastest/fsastubs.c $D/tools/browsertest/parstub.c .
printf '.section .rodata\n.globl qjs_prelude_start\n.globl qjs_prelude_ende\nqjs_prelude_start:\n.incbin "%s/kernel/qjs_prelude.js"\nqjs_prelude_ende:\n.byte 0\n' $D > prelude.s
INC="-I. -Iinc -I$Q -I$D/kernel"
SAN=""; if [ -n "$ASAN" ]; then SAN="-fsanitize=address,undefined -fno-sanitize=shift,signed-integer-overflow,alignment"; rm -f *.o; fi
if [ ! -f quickjs.o ]; then gcc -O1 $SAN -w -DNDEBUG -D_GNU_SOURCE -DCONFIG_VERSION=\"ng\" $INC -c $Q/quickjs.c $Q/dtoa.c $Q/libregexp.c $Q/libunicode.c; fi
gcc -O1 -g $SAN -w -D_GNU_SOURCE $INC -c qjs_dom.c prelude.s
gcc -O1 -g $SAN -w $INC -c main.c shim.c stubs2.c fsastubs.c parstub.c html.c css.c cssval.c cssprop.c css_ua.c layout.c layout_flex.c layout_grid.c layout_inline.c layout_table.c render.c render_gfx.c text.c font.c style.c formular.c js_dom.c canvas.c vg.c svg.c svgfx.c cssanim.c cssfilter.c cssclip.c cssneu.c cssmehr.c csstf.c layout_spalten.c wfont.c woff2.c brotli.c brotli_daten.c inflate.c glsl.c webgl.c wgsl.c wgpu.c dateizugriff.c
gcc $SAN -o harness *.o -lm -lpthread
N=$(basename "$SRC"); N=${N%.*}
./harness "$SRC" $N.ppm ${2:-400} ${3:-300} ${4:-500}
python3 -c "from PIL import Image; Image.open('$N.ppm').save('$N.png')"
