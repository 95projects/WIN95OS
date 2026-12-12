#!/bin/sh
# SPDX-License-Identifier: MPL-2.0
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
# Baut wlkomp (Compositor) und wlclient (Test) auf dem Host (Debian/Ubuntu: libwayland-dev, wayland-protocols).
# Die Programme kommen mit libwayland-server.so.0 / libwayland-client.so.0 / libffi.so.8 in die Linux-Wurzel (/usr/bin, /lib/x86_64-linux-gnu), us.xkb nach /usr/share/win95os/.
cd "$(dirname "$0")"
X=/usr/share/wayland-protocols/stable/xdg-shell/xdg-shell.xml
wayland-scanner server-header $X xdg-shell-server.h
wayland-scanner client-header $X xdg-shell-client.h
wayland-scanner private-code $X xdg-shell-code.c
gcc -O2 -o wlkomp kompositor.c xdg-shell-code.c cursor-shape-code.c tablet-v2-code.c xdg-decoration-code.c relative-pointer-code.c pointer-constraints-code.c primary-selection-code.c -lwayland-server
gcc -O2 -o wlclient wlclient.c xdg-shell-code.c -lwayland-client
