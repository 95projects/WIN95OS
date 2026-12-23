# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
import socket,sys,time
def cmd(c,wait=0.3):
    s=socket.socket(socket.AF_UNIX); s.connect("mon.sock"); s.settimeout(2)
    try: s.recv(4096)
    except: pass
    s.sendall((c+"\n").encode()); time.sleep(wait)
    try: r=s.recv(65536)
    except: r=b""
    s.close(); return r
if __name__=="__main__":
    for c in sys.argv[1:]: print(cmd(c).decode(errors="ignore"))
