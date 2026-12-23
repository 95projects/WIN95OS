# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
import socketserver, sys, os, re, glob, threading
MSGS={}   # folder -> list of dict(uid, flags, data)
def lade():
    files=sorted(glob.glob('/tmp/mt/eml/*.eml'))
    L=[]
    uid=10
    for f in files:
        L.append(dict(uid=uid,flags=set(),data=open(f,'rb').read())); uid+=3
    # viele Nachrichten fuer Bereichstests
    for i in range(150):
        d=("From: Sender %d <s%d@x.de>\r\nSubject: Nachricht Nr. %d\r\nDate: Tue, 3 Feb 2026 10:%02d:00 +0100\r\n\r\nInhalt %d\r\n"%(i,i,i,i%60,i)).encode()
        L.append(dict(uid=uid,flags=set(['\\Seen']) if i%2 else set(),data=d)); uid+=1
    MSGS['INBOX']=L
    MSGS['Entw&APw-rfe']=[]
    MSGS['[Gmail]/Papierkorb']=[]
    MSGS['Gesendet']=[]
lade()
LOG=open('/tmp/mt/imap.log','a')
class H(socketserver.StreamRequestHandler):
    def w(self,b):
        if isinstance(b,str): b=b.encode('latin-1')
        self.wfile.write(b); self.wfile.flush()
    def handle(self):
        self.sel=None; self.auth=False
        self.w("* OK [CAPABILITY IMAP4rev1 AUTH=PLAIN UIDPLUS] Test ready\r\n")
        while True:
            line=self.rfile.readline()
            if not line: return
            line=line.decode('latin-1').rstrip('\r\n')
            LOG.write('C: '+line[:200]+'\n'); LOG.flush()
            tag,_,rest=line.partition(' ')
            cmd,_,args=rest.partition(' ')
            c=cmd.upper()
            if c=='CAPABILITY':
                self.w("* CAPABILITY IMAP4rev1 AUTH=PLAIN UIDPLUS LITERAL+\r\n"+tag+" OK done\r\n")
            elif c=='AUTHENTICATE':
                self.w("+ \r\n"); r=self.rfile.readline().decode().strip()
                import base64
                p=base64.b64decode(r).split(b'\0')
                if len(p)==3 and p[1]==b'user@x.de' and p[2] in (b'geheim\xc3\xa4',b'geheim'):
                    self.auth=True; self.w(tag+" OK Auth ok\r\n")
                else: self.w(tag+" NO [AUTHENTICATIONFAILED] Invalid credentials\r\n")
            elif c=='LOGIN':
                self.w(tag+" NO login disabled\r\n")
            elif not self.auth: self.w(tag+" BAD not authenticated\r\n")
            elif c=='LIST':
                self.w('* LIST (\\HasNoChildren) "/" INBOX\r\n'
                       '* LIST (\\HasNoChildren \\Drafts) "/" "Entw&APw-rfe"\r\n'
                       '* LIST (\\Noselect \\HasChildren) "/" "[Gmail]"\r\n'
                       '* LIST (\\HasNoChildren \\Trash) "/" "[Gmail]/Papierkorb"\r\n'
                       '* LIST (\\HasNoChildren \\Sent) "/" {8}\r\nGesendet\r\n'
                       +tag+' OK LIST done\r\n')
            elif c=='SELECT':
                name=args.strip().strip('"')
                if name not in MSGS: self.w(tag+" NO no such folder\r\n"); continue
                self.sel=name; n=len(MSGS[name])
                self.w("* %d EXISTS\r\n* 0 RECENT\r\n* OK [UIDVALIDITY 777] ok\r\n* OK [UIDNEXT %d] ok\r\n"%(n,(MSGS[name][-1]['uid']+1) if n else 1)+tag+" OK [READ-WRITE] SELECT done\r\n")
            elif c in('FETCH','UID'):
                self.fetch_like(tag,c,args)
            elif c=='STORE': self.w(tag+" OK\r\n")
            elif c=='EXPUNGE':
                MSGS[self.sel]=[m for m in MSGS[self.sel] if '\\Deleted' not in m['flags']]; self.w(tag+" OK expunged\r\n")
            elif c=='APPEND':
                m=re.match(r'"?([^"]*)"?\s*(\(.*?\))?\s*\{(\d+)\+?\}',args)
                folder,fl,ln=m.group(1),m.group(2),int(m.group(3))
                self.w("+ go ahead\r\n"); data=self.rfile.read(ln); self.rfile.readline()
                MSGS.setdefault(folder,[]).append(dict(uid=500+len(MSGS.get(folder,[])),flags=set(),data=data))
                self.w(tag+" OK APPEND done\r\n")
            elif c=='LOGOUT': self.w("* BYE\r\n"+tag+" OK bye\r\n"); return
            else: self.w(tag+" BAD unknown\r\n")
    def items(self,m,idx,it,uidmode):
        out=[]
        data=m['data']
        parts=[]
        # Reihenfolge absichtlich gemischt
        if 'UID' in it or uidmode: parts.append("UID %d"%m['uid'])
        if 'FLAGS' in it: parts.append("FLAGS (%s)"%' '.join(sorted(m['flags'])))
        if 'RFC822.SIZE' in it: parts.append("RFC822.SIZE %d"%len(data))
        lit=None
        mm=re.search(r'BODY\.PEEK\[HEADER\.FIELDS \(([^)]*)\)\]',it)
        if mm:
            wanted=[x.lower() for x in mm.group(1).split()]
            hdr=data.split(b'\r\n\r\n',1)[0] if b'\r\n\r\n' in data else data.split(b'\n\n',1)[0]
            lines=re.sub(rb'\r?\n[ \t]+',b' ',hdr).split(b'\n')
            sel=[l.rstrip(b'\r') for l in lines if l.split(b':',1)[0].decode('latin-1').lower() in wanted]
            hb=b'\r\n'.join(sel)+b'\r\n\r\n'
            parts.append("BODY[HEADER.FIELDS (%s)] {%d}"%(mm.group(1),len(hb))); lit=hb
        mm=re.search(r'BODY\.PEEK\[\]<0\.(\d+)>',it)
        if mm:
            lim=int(mm.group(1)); d=data[:lim]
            parts.append("BODY[]<0> {%d}"%len(d)); lit=d
        head="* %d FETCH (%s"%(idx,' '.join(parts))
        if lit is not None: return head.encode('latin-1')+b"\r\n"+lit+b")\r\n"
        return (head+")\r\n").encode()
    def fetch_like(self,tag,c,args):
        uidmode=False
        if c=='UID':
            sub,_,args=args.partition(' '); sc=sub.upper()
            if sc=='SEARCH':
                m=re.search(r'TEXT "([^"]*)"',args); term=m.group(1).lower().encode('utf-8') if m else b''
                hits=[str(x['uid']) for x in MSGS[self.sel] if term in x['data'].lower()]
                self.w("* SEARCH %s\r\n"%' '.join(hits)+tag+" OK SEARCH done\r\n"); return
            if sc=='STORE':
                u,_,rest=args.partition(' '); u=int(u)
                for x in MSGS[self.sel]:
                    if x['uid']==u:
                        fl=set(re.findall(r'\\\w+',rest))
                        if '+FLAGS' in rest: x['flags']|=fl
                        else: x['flags']-=fl
                self.w(tag+" OK STORE done\r\n"); return
            if sc=='COPY':
                u,_,rest=args.partition(' '); dest=rest.strip().strip('"')
                for x in MSGS[self.sel]:
                    if x['uid']==int(u): MSGS.setdefault(dest,[]).append(dict(uid=900+len(MSGS.get(dest,[])),flags=set(),data=x['data']))
                self.w(tag+" OK [COPYUID 1 %s 1] COPY done\r\n"%u); return
            if sc=='EXPUNGE':
                u=int(args); MSGS[self.sel]=[x for x in MSGS[self.sel] if not (x['uid']==u and '\\Deleted' in x['flags'])]; self.w("* 1 EXPUNGE\r\n"+tag+" OK\r\n"); return
            if sc!='FETCH': self.w(tag+" BAD\r\n"); return
            uidmode=True
        setx,_,it=args.partition(' ')
        L=MSGS[self.sel]; sel=[]
        for part in setx.split(','):
            if ':' in part:
                a,b=part.split(':'); a=int(a); b=int(b) if b!='*' else 10**9
                for i,x in enumerate(L,1):
                    k=x['uid'] if uidmode else i
                    if a<=k<=b: sel.append((i,x))
            else:
                a=int(part)
                for i,x in enumerate(L,1):
                    k=x['uid'] if uidmode else i
                    if k==a: sel.append((i,x))
        for i,x in sel: self.w(self.items(x,i,it,uidmode))
        self.w(tag+" OK FETCH done\r\n")
class S(socketserver.ThreadingTCPServer): allow_reuse_address=True; daemon_threads=True
S(('127.0.0.1',int(sys.argv[1])),H).serve_forever()
