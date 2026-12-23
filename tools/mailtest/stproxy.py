# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
import socket, ssl, threading, select, re
ctx=ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER); ctx.load_cert_chain('c.pem','k.pem')
def handle(c,port,kind):
    u=socket.create_connection(('127.0.0.1',port)); buf=b''; tls=False
    try:
        while True:
            r,_,_=select.select([c,u],[],[],600)
            if not r: break
            if u in r:
                d=u.recv(65536)
                if not d: break
                c.sendall(d)
            if c in r:
                d=c.recv(65536)
                if not d: break
                if tls: u.sendall(d); continue
                buf+=d
                while b'\n' in buf:
                    line,buf=buf.split(b'\n',1)
                    m=re.match(rb'^(\S+) STARTTLS\r?$',line) if kind=='imap' else (re.match(rb'^STARTTLS\r?$',line) and [1])
                    if m and not tls:
                        c.sendall(((m.group(1).decode()+' OK Begin TLS negotiation now\r\n') if kind=='imap' else '220 Ready to start TLS\r\n').encode())
                        c=ctx.wrap_socket(c,server_side=True); tls=True; print('starttls ok',kind,flush=True)
                    else: u.sendall(line+b'\n')
    except Exception as e: print('err',e,flush=True)
    for s in (c,u):
        try: s.close()
        except Exception: pass
def serve(lp,tp,kind):
    s=socket.socket(); s.setsockopt(socket.SOL_SOCKET,socket.SO_REUSEADDR,1); s.bind(('0.0.0.0',lp)); s.listen(8)
    while True:
        c,_=s.accept(); print('conn',lp,flush=True); threading.Thread(target=handle,args=(c,tp,kind),daemon=True).start()
threading.Thread(target=serve,args=(143,14300,'imap'),daemon=True).start()
serve(587,14250,'smtp')
