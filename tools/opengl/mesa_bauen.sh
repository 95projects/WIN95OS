#!/bin/bash
# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
# OpenGL fuer Windows-Programme: baut Mesa 25.2.8 (Software-Renderer softpipe) mit mingw-w64 zu opengl32.dll + libgallium_wgl.dll
# und legt die Ergebnisse nach opengl/win64 und opengl/win32. Die fertigen Dateien liegen schon im Quellbaum; dieses Skript
# dokumentiert, wie sie entstanden sind (siehe OPENGL_STATUS.md).
# Builds the OpenGL DLLs for Windows programs from Mesa 25.2.8 (software renderer softpipe) with mingw-w64; the finished files
# are already in the source tree, this script documents how they were made.
#
# Voraussetzungen / Requirements: gcc-mingw-w64 und g++-mingw-w64 (64+32 Bit, win32-Thread-Modell), meson, ninja, python3-mako,
# pyyaml, flex, bison, curl. Netz: archive.mesa3d.org und github.com (zlib).
set -e
ARB=${1:-/tmp/mesa-bau}; HERE=$(cd "$(dirname "$0")/../.." && pwd)
mkdir -p "$ARB" && cd "$ARB"
[ -f mesa-25.2.8.tar.xz ] || curl -sLO https://archive.mesa3d.org/mesa-25.2.8.tar.xz
[ -d mesa-25.2.8 ] || tar xf mesa-25.2.8.tar.xz
[ -f zlib.tgz ] || curl -sL -o zlib.tgz https://github.com/madler/zlib/releases/download/v1.3.1/zlib-1.3.1.tar.gz
[ -d zlib-1.3.1 ] || tar xzf zlib.tgz
for ARCH in x86_64:64:x86_64:x86_64 i686:32:x86:i686; do
    IFS=: read T BITS FAM CPU <<<"$ARCH"
    P=$ARB/pre$BITS
    # zlib als statische Bibliothek fuer diese Architektur
    ( cd zlib-1.3.1 && make -f win32/Makefile.gcc PREFIX=$T-w64-mingw32- clean >/dev/null 2>&1; make -f win32/Makefile.gcc PREFIX=$T-w64-mingw32- libz.a >/dev/null
      mkdir -p $P/include $P/lib/pkgconfig && cp zlib.h zconf.h $P/include && cp libz.a $P/lib
      printf "prefix=$P\nlibdir=\${prefix}/lib\nincludedir=\${prefix}/include\nName: zlib\nDescription: zlib\nVersion: 1.3.1\nLibs: -L\${libdir} -lz\nCflags: -I\${includedir}\n" > $P/lib/pkgconfig/zlib.pc )
    cat > cross$BITS.txt <<EOF
[binaries]
c = '$T-w64-mingw32-gcc'
cpp = '$T-w64-mingw32-g++'
ar = '$T-w64-mingw32-ar'
strip = '$T-w64-mingw32-strip'
windres = '$T-w64-mingw32-windres'
pkg-config = 'pkg-config'
[host_machine]
system = 'windows'
cpu_family = '$FAM'
cpu = '$CPU'
endian = 'little'
[properties]
needs_exe_wrapper = true
pkg_config_libdir = '$P/lib/pkgconfig'
EOF
    # 32 Bit: SSE2 und neu ausgerichteter Stapel (mingw-i686 richtet den Stapel sonst nicht fuer SSE aus)
    EXTRA=""; [ $BITS = 32 ] && EXTRA="-msse2 -mfpmath=sse -mstackrealign"
    rm -rf b$BITS
    meson setup b$BITS mesa-25.2.8 --cross-file cross$BITS.txt -Dgallium-drivers=softpipe -Dvulkan-drivers= -Dllvm=disabled \
        -Dglx=disabled -Dgallium-va=disabled -Dplatforms=windows -Dbuild-tests=false -Dopengl=true -Dgles1=disabled -Dgles2=disabled \
        -Degl=disabled -Dgbm=disabled -Dbuildtype=release -Dgallium-d3d12-graphics=disabled -Dmicrosoft-clc=disabled \
        -Dgallium-rusticl=false -Dvalgrind=disabled -Dlibunwind=disabled -Dzstd=disabled -Dxmlconfig=disabled \
        "-Dc_args=-O2 $EXTRA" "-Dcpp_args=-O2 $EXTRA"
    ninja -C b$BITS
    # Beide Bitbreiten werden ausgeliefert: opengl/win64 und opengl/win32 / Both bit widths are shipped.
    if [ $BITS = 64 ]; then ZIEL="$HERE/opengl/win64"; else ZIEL="$HERE/opengl/win32"; fi
    mkdir -p "$ZIEL"
    cp b$BITS/src/gallium/targets/libgl-gdi/opengl32.dll b$BITS/src/gallium/targets/wgl/libgallium_wgl.dll "$ZIEL/"
    $T-w64-mingw32-strip --strip-unneeded "$ZIEL"/*.dll
done
