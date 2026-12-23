# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
import socket,struct
s=socket.socket(socket.AF_INET,socket.SOCK_DGRAM); s.bind(("127.0.0.1",53))
log=open("/tmp/dns.log","a")
while True:
    d,a=s.recvfrom(512)
    i=12; name=[]
    while d[i]: l=d[i]; name.append(d[i+1:i+1+l].decode()); i+=l+1
    qt=struct.unpack(">H",d[i+1:i+3])[0]; q=d[12:i+5]
    log.write(f"{'.'.join(name)} type={qt}\n"); log.flush()
    hdr=d[:2]+b"\x81\x80"+b"\x00\x01"+(b"\x00\x01" if qt==1 else b"\x00\x00")+b"\x00\x00\x00\x00"
    ans=b"\xc0\x0c\x00\x01\x00\x01\x00\x00\x00\x3c\x00\x04"+bytes([10,0,2,2]) if qt==1 else b""
    s.sendto(hdr+q+ans,a)
