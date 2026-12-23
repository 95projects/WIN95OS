# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
import os,gzip,stat
root='/tmp/claude-0/lx/rd'
out=bytearray(); ino=1
def add(path,name):
    global ino
    st=os.lstat(path); mode=st.st_mode; data=b''
    if stat.S_ISLNK(mode): data=os.readlink(path).encode()
    elif stat.S_ISREG(mode): data=open(path,'rb').read()
    nm=name.encode()+b'\0'
    out.extend(('070701'+''.join('%08X'%v for v in (ino,mode,0,0,1,0,len(data),0,0,0,0,len(nm),0))).encode()+nm); ino+=1
    while len(out)%4: out.append(0)
    out.extend(data)
    while len(out)%4: out.append(0)
for d,ds,fs in os.walk(root):
    for n in sorted(ds+fs):
        p=os.path.join(d,n); add(p,os.path.relpath(p,root))
nm=b'TRAILER!!!\0'
out.extend(('070701'+''.join('%08X'%v for v in (0,0,0,0,1,0,0,0,0,0,0,len(nm),0))).encode()+nm)
while len(out)%4: out.append(0)
open('/tmp/claude-0/lx/initrd.gz','wb').write(gzip.compress(bytes(out),1))
