#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
"""Erzeugt kernel/audio_tab.h: Filtertabellen fuer den Audio-Mischer (kernel/audio_mix.c) und die Lautstaerkekurve.

SINC1: Umrechnung auf eine hoehere oder gleiche Rate (Quelle <= Ausgang): gefenstertes Sinc (Kaiser), Durchlass bis 0,45 der Quellrate,
       gesperrt ab 0,55 (Spiegelanteile), 56 Stuetzstellen, 256 Phasen (+1 fuer die lineare Zwischenrechnung).
SINC2: Umrechnung auf eine niedrigere Rate (Quelle bis 2x Ausgang): Durchlass bis 0,225 / gesperrt ab 0,275 der Quellrate, 112 Stuetzstellen.
LAUT:  Lautstaerke 0..100 % -> Verstaerkung Q15, 0,6 dB je Prozent unter 100 % (0 % = 0), wie bisher beim Verstaerker im Chip.
Aufruf: python3 tools/audio_tabellen.py   (schreibt kernel/audio_tab.h)
"""
import numpy as np, math

PH = 256
def kaiser_sinc(taps, fc, A):
    beta = 0.1102 * (A - 8.7)
    tab = np.zeros((PH + 1, taps))
    for p in range(PH + 1):
        frac = p / PH
        for k in range(taps):
            m = k - (taps // 2 - 1)            # Abtastversatz relativ zu ip
            d = m - frac                       # Abstand zur wahren Stelle
            x = 2 * fc * d
            s = 1.0 if abs(x) < 1e-12 else math.sin(math.pi * x) / (math.pi * x)
            r = d / (taps / 2.0)               # -1..1 ueber die Fensterbreite
            w = np.i0(beta * math.sqrt(max(0.0, 1 - r * r))) / np.i0(beta) if abs(r) <= 1 else 0.0
            tab[p, k] = 2 * fc * s * w
    # je Phase auf Gleichanteil 1,0 normieren
    tab /= tab.sum(axis=1, keepdims=True)
    return tab

def q15(t): return np.clip(np.round(t * 32768), -32768, 32767).astype(int)

def ausgeben(f, name, tab):
    f.write("static const int16_t %s[%d][%d] = {\n" % (name, tab.shape[0], tab.shape[1]))
    for row in tab:
        f.write("  {" + ",".join(str(int(v)) for v in row) + "},\n")
    f.write("};\n\n")

if __name__ == "__main__":
    t1 = kaiser_sinc(56, 0.5 * (0.45 + 0.55) , 85)       # Uebergang 0,45 .. 0,55 -> Mitte 0,5
    t2 = kaiser_sinc(112, 0.5 * (0.225 + 0.275), 85)     # Uebergang 0,225 .. 0,275 -> Mitte 0,25
    with open("kernel/audio_tab.h", "w") as f:
        f.write("/* ERZEUGT von tools/audio_tabellen.py - nicht von Hand aendern. */\n#include <stdint.h>\n")
        f.write("#define AMX_PH 256\n#define AMX_T1 56\n#define AMX_T2 112\n")
        ausgeben(f, "amx_sinc1", q15(t1))
        ausgeben(f, "amx_sinc2", q15(t2))
        f.write("static const uint16_t amx_laut[101] = {")
        werte = []
        for p in range(101):
            if p == 0: werte.append(0)
            else:
                att = (100 - p) * 0.6
                werte.append(int(round(32768 * 10 ** (-att / 20))))
        f.write(",".join(str(v) for v in werte)); f.write("};\n")
    print("ok")
