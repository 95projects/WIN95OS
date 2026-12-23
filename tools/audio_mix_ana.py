# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
import numpy as np, subprocess, sys
def lauf(src,dst,f,vol):
    r=subprocess.run(["./t",str(src),str(dst),str(f),str(vol),"o.raw"],capture_output=True,text=True)
    if r.returncode: return r.stdout.strip()
    x=np.fromfile("o.raw",dtype=np.int16).astype(float)[4000:4000+131072]  # Einschwingen ueberspringen
    w=np.blackman(len(x)); X=np.abs(np.fft.rfft(x*w)); fr=np.fft.rfftfreq(len(x),1/dst)
    k=np.argmax(X); mask=np.abs(fr-fr[k])>150
    sig=X[k]; rest=X[mask].max()
    return "peak %.1f Hz  Stoer-max %.1f dB rel.  Mittel-Rauschen %.1f dB rel."%(fr[k],20*np.log10(rest/sig),20*np.log10(np.sqrt((X[mask]**2).mean())/sig))
for (s,d,f,v) in [(44100,48000,1000,100),(44100,48000,15000,100),(44100,48000,20000,100),(8000,48000,1000,100),(22050,48000,5000,100),(48000,48000,1000,100),(96000,48000,1000,100),(96000,48000,23000,100),(44100,48000,1000,40),(44100,48000,1000,10)]:
    print(s,d,f,"Hz vol",v,"->",lauf(s,d,f,v))
