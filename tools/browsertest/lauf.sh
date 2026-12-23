#!/bin/sh
# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
# Host-Test der Browser-Engine: HTML -> Layout -> Painter -> PNG (ohne Kernel, ohne QEMU).
# Aufruf: tools/browsertest/lauf.sh seite1.html 1000 700     (Ergebnis: build/browsertest/seite1.png)
# Umgebungsvariablen: HIT=x,y (Link unter dem Punkt), DUMP=1 (Boxbaum), RELAYOUT=1 (mehrfach layouten)
set -e
D=$(cd "$(dirname "$0")/../.." && pwd)
B=$D/build/browsertest
mkdir -p $B
cd $B
for f in cssanim cssfilter cssclip cssneu csstf layout_spalten html css cssval cssprop css_ua layout layout_flex layout_grid layout_inline layout_table render render_gfx text wfont woff2 brotli brotli_daten inflate font style formular svg svgfx vg; do cp $D/kernel/$f.c .; done
cp $D/kernel/*.h . 2>/dev/null; for f in html css cssint style layout layoutint render renderint text wfont woff2 brotli font formular browserbild canvas svg; do cp $D/kernel/$f.h .; done
cp $D/tools/browsertest/*.h $D/tools/browsertest/main.c $D/tools/browsertest/parstub.c .
gcc -O1 -g -w -DVG_HOST -I. -pthread -o harness main.c parstub.c cssanim.c cssfilter.c cssclip.c cssneu.c csstf.c layout_spalten.c html.c css.c cssval.c cssprop.c css_ua.c layout.c layout_flex.c layout_grid.c layout_inline.c layout_table.c render.c wfont.c woff2.c brotli.c brotli_daten.c inflate.c render_gfx.c svg.c svgfx.c vg.c text.c font.c style.c formular.c -lm
N=$(basename "$1" .html)
./harness "$D/tools/browsertest/$1" $N.ppm ${2:-1000} ${3:-700} ${4:-0}
python3 -c "from PIL import Image; Image.open('$N.ppm').save('$N.png')" 2>/dev/null || echo "($N.ppm geschrieben; PIL fehlt fuer PNG)"
