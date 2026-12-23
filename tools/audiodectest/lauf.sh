#!/bin/sh
# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
# Host-Test der Audio-Dekodierung (audiodec.c + aac + mp4/webm + libopus): tools/audiodectest/lauf.sh datei [aus.raw]
set -e
D=$(cd "$(dirname "$0")/../.." && pwd); B=$D/build/audiodectest; mkdir -p $B; cd $B
O=$D/kernel/thirdparty/opus
OF="-O2 -w -DHAVE_CONFIG_H -include $O/config.h -I$O -I$O/include -I$O/celt -I$O/silk -I$O/src"
if [ ! -f opus.a ]; then for f in $O/celt/*.c $O/silk/*.c $O/src/*.c; do gcc $OF -c $f -o opus_$(basename $f .c).o 2>/dev/null || true; done; ar rcs opus.a opus_*.o; fi
gcc -O2 -w -DH264_HOST -DAAC_HOST -DAUDIODEC_HOST -DOPUSDEC_HOST ${EXTRA} -I$D/kernel -c $D/kernel/audiodec.c $D/kernel/aac.c $D/kernel/aac_tab.c $D/kernel/mp4.c $D/kernel/webm.c $D/kernel/opusdec.c $D/kernel/mpa.c $D/tools/audiodectest/main.c $EXTRAC
gcc -o ad audiodec.o aac.o aac_tab.o mp4.o webm.o opusdec.o mpa.o main.o $EXTRAO opus.a -lm
./ad "$@"
