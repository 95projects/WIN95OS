# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
import sys,os,time; sys.path.insert(0,"/tmp")
from qui import *
def lebt():
    try: cmd("info status",0.2); return True
    except Exception: return False
runden=int(sys.argv[1]) if len(sys.argv)>1 else 1
zum_desktop(); time.sleep(8); browser_oeffnen()
seiten=["index.html"]+[f"page{n}.html" for n in range(1,6)]+["gross.html"]
for r in range(runden):
    for s in seiten:
        klick_auf(430,73,0.5)
        for _ in range(60): cmd("sendkey backspace",0.02)
        tippe(f"http://test.local:8080/{s}\n")
        t0=time.time()
        # fertig, wenn 20 s lang keine neue Anfrage kam
        n0=sum(1 for _ in open("/tmp/www_access.log")); last=time.time()
        while time.time()-t0<150:
            time.sleep(2)
            if not lebt(): print("QEMU TOT bei",s,"Runde",r); sys.exit(1)
            n=sum(1 for _ in open("/tmp/www_access.log"))
            if n!=n0: n0=n; last=time.time()
            if time.time()-last>12: break
        print("Runde",r,s,"Anfragen gesamt",n0,"nach",int(time.time()-t0),"s",flush=True)
shot("multi_ende"); print("ALLE SEITEN OK")
