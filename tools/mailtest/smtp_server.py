# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
import socketserver, sys, base64
class H(socketserver.StreamRequestHandler):
    def w(self,s): self.wfile.write(s.encode()); self.wfile.flush()
    def handle(self):
        self.w("220 test ESMTP\r\n"); auth=False; mf=None; rc=[]
        while True:
            l=self.rfile.readline()
            if not l: return
            l=l.decode('latin-1').rstrip('\r\n'); u=l.upper()
            if u.startswith('EHLO'): self.w("250-test\r\n250-SIZE 35882577\r\n250-AUTH LOGIN PLAIN\r\n250 8BITMIME\r\n")
            elif u.startswith('AUTH PLAIN'):
                p=base64.b64decode(l.split()[2]).split(b'\0')
                if p[1:] in ([b'user@x.de',b'geheim\xc3\xa4'],[b'user@x.de',b'geheim']): auth=True; self.w("235 2.7.0 ok\r\n")
                else: self.w("535 5.7.8 bad credentials\r\n")
            elif u.startswith('MAIL FROM'):
                if not auth: self.w("530 5.7.0 Authentication Required\r\n"); continue
                mf=l[10:]; self.w("250 ok\r\n")
            elif u.startswith('RCPT TO'):
                a=l[8:]
                if 'bad@' in a: self.w("550 5.1.1 no such user\r\n")
                else: rc.append(a); self.w("250 ok\r\n")
            elif u=='DATA':
                self.w("354 go\r\n"); buf=[]
                while True:
                    d=self.rfile.readline()
                    if d in (b'.\r\n',b'.\n'): break
                    if d.startswith(b'..'): d=d[1:]
                    buf.append(d)
                open('/tmp/mt/smtp_in.eml','wb').write(b''.join(buf)); open('/tmp/mt/smtp_meta.txt','w').write(mf+'\n'+'\n'.join(rc)+'\n')
                self.w("250 2.0.0 queued\r\n")
            elif u=='QUIT': self.w("221 bye\r\n"); return
            else: self.w("500 ?\r\n")
class S(socketserver.ThreadingTCPServer): allow_reuse_address=True; daemon_threads=True
S(('127.0.0.1',int(sys.argv[1])),H).serve_forever()
