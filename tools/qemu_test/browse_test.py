# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
import sys,os,time,subprocess; sys.path.insert(0,"/tmp")
from qui import *
def lebt():
    try: cmd("info status",0.2); return True
    except Exception: return False
zum_desktop(); time.sleep(8); browser_oeffnen()
klick_auf(430,73,1)
for _ in range(60): cmd("sendkey backspace",0.02)
tippe((sys.argv[1] if len(sys.argv)>1 else "http://test.local:8080/index.html")+"\n")
t0=time.time()
while time.time()-t0<float(sys.argv[2] if len(sys.argv)>2 else 90):
    time.sleep(3)
    if not lebt(): print("QEMU TOT nach",int(time.time()-t0),"s"); break
else: print("QEMU lebt"); shot("bt_ende")
