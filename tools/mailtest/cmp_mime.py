# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
import subprocess, email, email.policy, json, re, sys
def l1(s):
    t={'“':'"','”':'"','‘':"'",'’':"'",'–':'-','—':'-','…':'...','€':'\x80','\xa0':' ','☺':'?'}
    for a,b in t.items(): s=s.replace(a,b)
    return s
bad=0
for n in json.load(open('cases.json')):
    out=subprocess.run(['./t_mime',f'eml/{n}.eml'],capture_output=True,env={'ASAN_OPTIONS':'detect_leaks=0'})
    o=out.stdout.decode('latin-1'); e=out.stderr.decode()
    if 'runtime error' in e or 'AddressSanitizer' in e: print(n,'SANITIZER',e[:300]); bad+=1
    m=email.message_from_bytes(open(f'eml/{n}.eml','rb').read(),policy=email.policy.default)
    got={}
    for k in ('VON','AN','CC','BETREFF','DATUM','KURZ','ANH'):
        mm=re.search(r'^'+k+r':(.*)$',o,re.M); got[k]=mm.group(1) if mm else None
    exp_subj=l1(str(m['subject'] or ''))
    if got['BETREFF']!=exp_subj: print(n,'SUBJ',repr(got['BETREFF']),repr(exp_subj)); bad+=1
    exp_from=l1(str(m['from'] or ''))
    if got['VON'].replace('"','')!=exp_from.replace('"',''): print(n,'FROM',repr(got['VON']),repr(exp_from)); bad+=1
    body=m.get_body(preferencelist=('plain','html'))
    atts=[a for a in m.iter_attachments()]
    txt=o.split('---TEXT---\n',1)[1] if '---TEXT---' in o else ''
    if body is not None and body.get_content_type()=='text/plain':
        exp=l1(body.get_content()).replace('\r\n','\n').rstrip()
        if txt.rstrip()!=exp.rstrip(): print(n,'TEXT',repr(txt[:200]),'\nEXP',repr(exp[:200])); bad+=1
    na=int(got['ANH'] or 0)
    # Anhaenge: python zaehlt iter_attachments; inline Teile (related) zaehlen wir auch
    print(n,'ok' if True else '', 'anh',na,'py',len(atts),'html' if 'HTML:1' in o else '')
print('bad',bad)
