#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
"""Erzeugt die mitgelieferten Systemklaenge (klaenge/*.WAV).

ALLE Klaenge sind hier selbst synthetisiert (Sinus-/Rauschsynthese) —
keine Aufnahme und NICHT die urheberrechtlich geschuetzten Windows-Klaenge.
Format: 44100 Hz, Mono, 16 Bit PCM (wie wav.c es erwartet), mit leichtem TPDF-Dither
(gegen Quantisierungsverzerrung in den ausklingenden Glockenenden).
Aufruf: python3 tools/klaenge_erzeugen.py   (Ausgabe in klaenge/)
"""
import math, random, struct, wave, os

SR = 44100   # 44,1 kHz: von jedem HDA-Codec nativ unterstuetzt (22,05 kHz musste der Treiber hochrechnen)

def sinus(f, t): return math.sin(2 * math.pi * f * t)

def glocke(f, dauer, zerfall, anteile=((1, 1.0), (2.0, 0.35), (3.01, 0.18), (4.2, 0.08))):
    """Glockenartiger Ton: Teiltoene mit exponentiellem Abklingen."""
    n = int(dauer * SR)
    out = []
    for i in range(n):
        t = i / SR
        env = math.exp(-t * zerfall)
        v = 0.0
        for mult, amp in anteile:
            v += amp * sinus(f * mult, t) * math.exp(-t * zerfall * (0.6 + 0.4 * mult))
        att = min(1.0, t / 0.004)           # 4 ms Anschwellen gegen Knacken
        out.append(v * env * att)
    return out

def mischen(laenge_s, teile):
    n = int(laenge_s * SR)
    buf = [0.0] * n
    for start_s, samples, gain in teile:
        o = int(start_s * SR)
        for i, v in enumerate(samples):
            if o + i < n: buf[o + i] += v * gain
    return buf

def tiefpass(x, k):
    out, acc = [], 0.0
    for v in x:
        acc += (v - acc) / k
        out.append(acc)
    return out

def normieren(x, spitze=0.6, aus_s=0.05):
    m = max(abs(v) for v in x) or 1.0
    n = len(x); fade = int(aus_s * SR)
    res = []
    for i, v in enumerate(x):
        g = spitze / m
        if i >= n - fade: g *= (n - i) / fade
        res.append(max(-1.0, min(1.0, v * g)))
    return res

def speichern(name, x):
    os.makedirs('klaenge', exist_ok=True)
    pfad = os.path.join('klaenge', name)
    with wave.open(pfad, 'wb') as w:
        w.setnchannels(1); w.setsampwidth(2); w.setframerate(SR)
        # TPDF-Dither (+/-1 LSB): ohne ihn klingen die leisen Ausklaenge nach
        # 16-Bit-Abrundung koernig/rauschend.
        def q(v): return max(-32768, min(32767, int(round(v * 32767 + random.random() - random.random()))))
        w.writeframes(b''.join(struct.pack('<h', q(v)) for v in x))
    print(pfad, '%.2f s' % (len(x) / SR))

# Frequenzen (gleichschwebend)
G4, C5, E5, G5, B5, D6 = 392.00, 523.25, 659.25, 783.99, 987.77, 1174.66
A3, E4 = 220.00, 329.63

# START: aufsteigendes, helles Arpeggio (C-Dur-Septakkord) mit langem Ausklang
start = mischen(2.6, [(0.00, glocke(G4, 2.2, 2.2), 0.8),
                      (0.16, glocke(C5, 2.2, 2.2), 0.8),
                      (0.32, glocke(E5, 2.2, 2.2), 0.8),
                      (0.48, glocke(G5, 2.2, 2.0), 0.8),
                      (0.66, glocke(B5, 1.9, 2.0), 0.7),
                      (0.90, glocke(D6, 1.6, 2.4), 0.45)])
speichern('START.WAV', normieren(start, 0.6, 0.2))

# ENDE: absteigendes Gegenstueck, ruhiger, endet auf tiefem Zweiklang
ende = mischen(2.2, [(0.00, glocke(D6, 1.4, 3.0), 0.5),
                     (0.18, glocke(B5, 1.4, 3.0), 0.6),
                     (0.36, glocke(G5, 1.5, 2.8), 0.7),
                     (0.56, glocke(E5, 1.6, 2.6), 0.8),
                     (0.80, glocke(C5, 1.4, 2.4), 0.9),
                     (0.80, glocke(G4 / 2, 1.4, 2.0), 0.9)])
speichern('ENDE.WAV', normieren(ende, 0.55, 0.2))

# FEHLER: kurzer, tiefer, leicht rauer "Bonk" mit fallender Tonhoehe
def fehlerton():
    n = int(0.55 * SR); out = []; ph = 0.0
    for i in range(n):
        t = i / SR
        f = 330 - 150 * min(1.0, t / 0.35)            # 330 -> 180 Hz
        ph += 2 * math.pi * f / SR
        v = math.tanh(2.2 * math.sin(ph)) * 0.8 + 0.3 * math.sin(2.01 * ph)
        out.append(v * math.exp(-t * 4.0) * min(1.0, t / 0.003))
    return out
speichern('FEHLER.WAV', normieren(fehlerton(), 0.6, 0.06))

# WARNUNG: zwei helle "Ding"-Toene (fallende Terz), freundlich aber deutlich
warn = mischen(0.9, [(0.00, glocke(E5 * 1.5, 0.6, 6.0, ((1, 1.0), (2.0, 0.25))), 0.9),
                     (0.22, glocke(E5 * 1.2, 0.7, 5.0, ((1, 1.0), (2.0, 0.25))), 1.0)])
speichern('WARNUNG.WAV', normieren(warn, 0.6, 0.06))

# PAPIERKORB: raschelndes Knuellen — gefiltertes Rauschen mit Knackimpulsen
random.seed(95)
def papier():
    n = int(0.85 * SR); out = []
    rausch = tiefpass([random.uniform(-1, 1) for _ in range(n)], 6.0)   # k=3 bei 22,05 kHz -> 6 bei 44,1 kHz (gleiche Grenzfrequenz)
    for i in range(n):
        t = i / SR
        env = (math.exp(-((t - 0.25) ** 2) / 0.02) * 0.9 + math.exp(-t * 3.0) * 0.4)
        out.append(rausch[i] * env)
    for _ in range(14):                                  # einzelne Knister-Impulse
        p = random.randint(int(0.02 * SR), n - 800)
        a = random.uniform(0.4, 1.0) * (1.0 - p / n)
        for j in range(random.randint(60, 240)):
            out[p + j] += a * random.uniform(-1, 1) * math.exp(-j / 50.0)
    return out
speichern('PAPIER.WAV', normieren(papier(), 0.55, 0.1))

# TONTEST: reiner 440-Hz-Sinus, 1,5 s, zum Pruefen der Audio-Hardware ohne Shell
# (48 kHz wie der Shell-Befehl "tontest", der C:\\TONTEST.WAV bei jedem Aufruf neu schreibt).
def tontest():
    sr = 48000
    n = int(1.5 * sr)
    with wave.open(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'klaenge', 'TONTEST.WAV'), 'wb') as w:
        w.setnchannels(1); w.setsampwidth(2); w.setframerate(sr)
        data = bytearray()
        for i in range(n):
            t = i / sr
            att = min(1.0, t / 0.01, (1.5 - t) / 0.05)
            data += struct.pack('<h', int(0.35 * 32767 * att * math.sin(2 * math.pi * 440 * t)))
        w.writeframes(bytes(data))
tontest()
