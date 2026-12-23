# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
import asyncio, ssl, os, base64, struct, sys
async def verbinden(host, port, raum, name):
    ctx = ssl.create_default_context(); ctx.check_hostname=False; ctx.verify_mode=ssl.CERT_NONE
    r, w = await asyncio.open_connection(host, port, ssl=ctx)
    key = base64.b64encode(os.urandom(16)).decode()
    w.write((f"GET /ws?raum={raum}&name={name} HTTP/1.1\r\nHost: x\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: {key}\r\nSec-WebSocket-Version: 13\r\n\r\n").encode())
    kopf = await r.readuntil(b"\r\n\r\n"); assert b"101" in kopf, kopf
    return r, w
def senden(w, daten):
    m = os.urandom(4); n=len(daten)
    k = bytes([0x82, 0x80|126]) + struct.pack(">H", n) if n>=126 else bytes([0x82, 0x80|n])
    w.write(k + m + bytes(a^m[i%4] for i,a in enumerate(daten)))
async def lesen(r):
    h = await r.readexactly(2); n=h[1]&0x7f
    if n==126: n=struct.unpack(">H", await r.readexactly(2))[0]
    elif n==127: n=struct.unpack(">Q", await r.readexactly(8))[0]
    return await r.readexactly(n)
async def main():
    r,w = await verbinden("127.0.0.1",8443,"test","pyclient")
    senden(w, b"\x21"+b"\x01\x02"*50)
    loop=asyncio.get_event_loop(); t=loop.time(); zaehler={}
    while loop.time()-t<20:
        try: d = await asyncio.wait_for(lesen(r),2)
        except asyncio.TimeoutError: continue
        k=(d[0],d[1] if d[0] in (0x20,0x21) else 0); zaehler[k] = zaehler.get(k,0)+1
        if d[0]==0x21: zaehler['bytes']=zaehler.get('bytes',0)+len(d)-2
        if d[0]==0x20 and False: open("/tmp/ktest/empf.jpg","wb").write(d[2:])
        if d[0] in (0x10,0x12): print("ctrl",d[0],d[1:])
    print(zaehler)
asyncio.run(main())
