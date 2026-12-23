# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
import sys,os,time; sys.path.insert(0,"/tmp")
from qui import *
name=sys.argv[1]
zum_desktop(); time.sleep(8)
menue()                                   # Ressourcenmonitor
klick_auf(188,62,1); klick_auf(240,80,1) # Datei > Messwerte zuruecksetzen
browser_oeffnen()
klick_auf(430,73,1)
for _ in range(60): cmd("sendkey backspace",0.02)
tippe("http://test.local:8080/bigimg.html\n")
n0=-1; last=time.time(); t0=time.time()
while time.time()-t0<400:
    time.sleep(3)
    n=sum(1 for _ in open("/tmp/www_access.log"))
    if n!=n0: n0=n; last=time.time()
    if time.time()-last>40: break
print("Anfragen",n0,"Dauer",int(time.time()-t0)); shot(name+"_browser")
klick_auf(608,31,2); shot(name+"_resmon")
