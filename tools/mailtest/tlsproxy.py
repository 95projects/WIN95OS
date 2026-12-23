# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
import socket, ssl, threading, sys
ctx=ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER); ctx.load_cert_chain('./c.pem','/tmp/em/srv/k.pem')
def pipe(a,b):
    try:
        while True:
            d=a.recv(65536)
            if not d: break
            b.sendall(d)
    except Exception: pass
    try: b.shutdown(socket.SHUT_WR)
    except Exception: pass
def handle(c,port):
    try:
        t=ctx.wrap_socket(c,server_side=True)
    except Exception as e:
        print('tls fail',e,flush=True); return
    u=socket.create_connection(('127.0.0.1',port))
    th=threading.Thread(target=pipe,args=(u,t),daemon=True); th.start()
    pipe(t,u); th.join(2)
    for s in (t,u):
        try: s.close()
        except Exception: pass
def serve(lp,tp):
    s=socket.socket(); s.setsockopt(socket.SOL_SOCKET,socket.SO_REUSEADDR,1); s.bind(('0.0.0.0',lp)); s.listen(8)
    while True:
        c,_=s.accept(); print('conn',lp,flush=True); threading.Thread(target=handle,args=(c,tp),daemon=True).start()
threading.Thread(target=serve,args=(993,14300),daemon=True).start()
serve(465,14250)
