# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
import email, email.policy, email.message, email.utils, os, json, subprocess, sys
from email.message import EmailMessage
from email.mime.text import MIMEText
os.makedirs('eml',exist_ok=True)
cases={}
def mk(name,msg,raw=None):
    data = raw if raw is not None else msg.as_bytes()
    open(f'eml/{name}.eml','wb').write(data); cases[name]=data
def base(m,subj="Test",frm="Max Müller <max@example.de>",to="a@b.de, \"Ünal, Zé\" <u@x.de>"):
    m['From']=frm; m['To']=to; m['Subject']=subj; m['Date']='Tue, 3 Feb 2026 10:11:12 +0100'; m['Message-ID']='<abc@x>'
    return m
m=EmailMessage(); base(m,"Einfach"); m.set_content("Hallo Welt\nZeile 2\n"); mk('plain',m)
m=EmailMessage(); base(m,"Grüße aus Köln – schön ß € Ünicode Wörter, die lang sind und umbrechen müssen weil der Betreff sehr lang ist"); m.set_content("Größe: 5 € – “zitiert” … Ende\nZweite Zeile äöüß\n"); mk('utf8',m)
m=EmailMessage(); base(m,"alt"); m.set_content("Nur Text äöü\n"); m.add_alternative("<html><body><p>HTML <b>fett</b> äöü</p></body></html>",subtype='html'); mk('alt',m)
m=EmailMessage(); base(m,"htmlonly"); m.set_content("<html><head><style>p{color:red}</style><title>X</title></head><body><h1>Titel</h1><p>Absatz &amp; mehr&nbsp;Text &auml;&ouml;&#252; &euro; &#x263A;</p><ul><li>Eins</li><li>Zwei</li></ul><script>alert(1)</script>Ende<br>Zeile<div>Block</div></body></html>",subtype='html'); mk('htmlonly',m)
m=EmailMessage(); base(m,"mixed"); m.set_content("Siehe Anhang.\n"); m.add_attachment(bytes(range(256))*20,maintype='application',subtype='octet-stream',filename='Übersicht Q1.bin'); m.add_attachment(b"%PDF-1.4 test",maintype='application',subtype='pdf',filename='doc.pdf'); mk('mixed',m)
m=EmailMessage(); base(m,"qp latin1"); m.set_content("Gr\xfc\xdfe aus Berlin \xe4\xf6\xfc\n",charset='iso-8859-1',cte='quoted-printable'); mk('qp1',m)
m=EmailMessage(); base(m,"w1252"); mm=MIMEText("x",'plain'); 
raw=b"From: a@b.de\r\nSubject: =?windows-1252?Q?Preis=3A_5_=80_=96_=93Test=94?=\r\nContent-Type: text/plain; charset=windows-1252\r\nContent-Transfer-Encoding: 8bit\r\n\r\nPreis 5 \x80 \x96 \x93Test\x94 \x85\r\n"
mk('w1252',None,raw)
# nested related
m=EmailMessage(); base(m,"related"); m.set_content("Plain Teil\n"); m.add_alternative("<p>HTML <img src='cid:x'></p>",subtype='html'); m.get_payload()[1].add_related(b'GIF89a',maintype='image',subtype='gif',cid='<x>',filename='bild.gif'); mk('related',m)
# rfc822 attach
inner=EmailMessage(); inner['Subject']='Innen'; inner['From']='i@x.de'; inner.set_content("innerer text\n")
m=EmailMessage(); base(m,"fwd"); m.set_content("Weitergeleitet\n"); m.add_attachment(inner); mk('rfc822',m)
# truncated
full=cases['mixed']; mk('trunc',None,full[:len(full)//2])
# LF only + folded headers + Q-word multiple
raw=b"From: =?UTF-8?Q?J=C3=BCrgen?= =?UTF-8?Q?_M=C3=BCller?= <j@x.de>\nSubject: =?UTF-8?B?w4RwZmVs?=\n =?UTF-8?B?IHVuZCBCaXJuZW4=?=\nDate: Mon, 02 Feb 26 08:05 GMT\nContent-Type: text/plain; charset=utf-8\nContent-Transfer-Encoding: base64\n\nw6TDtsO8IEFuZ2Vib3Q=\n"
mk('lf',None,raw)
# long lines + signature
m=EmailMessage(); base(m,"sig"); m.set_content("Zeile\n-- \nSignatur\n"+("x"*1500)+"\n"); mk('long',m)
# dot at line start
m=EmailMessage(); base(m,"dots"); m.set_content(".punkt\n..zwei\nende\n"); mk('dots',m)
open('cases.json','w').write(json.dumps(list(cases)))
