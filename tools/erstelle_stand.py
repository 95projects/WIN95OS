#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
"""
erstelle_stand.py - schreibt STAND.DAT: alle mitgelieferten Dateien mit dem Bauzeitpunkt als Version
(Format wie kernel/manifest.h). Update-Programm und 95get bieten damit keine aeltere Datei als neuer an.

    python3 tools/erstelle_stand.py build/STAND.DAT build/kernel.bin build/*.elf build/*.PKG linux/LINUX.*

Zeitpunkt: SOURCE_DATE_EPOCH, sonst jetzt. Linux-Teile: die Aenderungszeit der Datei (ein unveraendertes Abbild
behaelt so seinen Stand). Daten (Klaenge, Schriften, Lizenzen, OpenGL) sammelt das Skript selbst ein.
"""
import os
import sys
import time
import zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from erstelle_update import daten_dateien, ist_linux_teil, manifest_bauen, win95os_pfad_fuer  # noqa: E402


def main():
    ziel, dateien = sys.argv[1], sys.argv[2:]
    zeit = int(os.environ.get("SOURCE_DATE_EPOCH") or time.time())
    eintraege = []
    projekt = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    liste = []
    for datei in dateien:
        name = os.path.basename(datei)
        if ist_linux_teil(name):
            liste.append((name, datei, int(os.path.getmtime(datei))))
        else:
            liste.append((win95os_pfad_fuer(name), datei, zeit))
    liste += [(pfad, quelle, zeit) for (pfad, quelle) in daten_dateien(projekt)]
    for pfad, datei, version in liste:
        crc, groesse = 0, 0
        with open(datei, "rb") as f:
            while True:
                stueck = f.read(1 << 22)
                if not stueck:
                    break
                crc = zlib.crc32(stueck, crc)
                groesse += len(stueck)
        eintraege.append((pfad, groesse, crc & 0xFFFFFFFF, version))
    with open(ziel, "wb") as f:
        f.write(manifest_bauen(eintraege))
    print(f"STAND.DAT: {len(eintraege)} Dateien, Stand {time.strftime('%Y-%m-%d %H:%M', time.gmtime(zeit))} UTC")


if __name__ == "__main__":
    main()
