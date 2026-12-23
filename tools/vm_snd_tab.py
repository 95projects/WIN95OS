#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
# Erzeugt userlib/vmpc_snd_tab.h (Tabellen fuer die VM-Soundkarte: OPL-Sinus/Exponent, SB-Mixer-Verstaerkung)
import math,sys
o=[]
o.append("/* erzeugt von tools/vm_snd_tab.py - nicht von Hand aendern */")
o.append("static const uint16_t vm_snd_logsin[256]={"+",".join(str(int(round(-math.log2(math.sin((i+0.5)*math.pi/512))*256))) for i in range(256))+"};")
o.append("static const uint16_t vm_snd_exp[256]={"+",".join(str(int(math.floor(1024*2**((255-i)/256.0)))) for i in range(256))+"};")
# SB-Mixer: 5 Bit, 2 dB je Stufe, ab Stufe 24 volle Lautstaerke (Q15)
o.append("static const uint16_t vm_snd_sbvol[32]={"+",".join(str(int(round(32768*10**((min(v,24)-24)*2/20.0)))) for v in range(32))+"};")
open(sys.argv[1],"w").write("\n".join(o)+"\n")
