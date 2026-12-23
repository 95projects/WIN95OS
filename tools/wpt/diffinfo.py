# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
import sys,os,numpy as np
sys.path.insert(0,os.path.dirname(os.path.abspath(__file__))); import wpt as W, re
n=sys.argv[1]; p=os.path.join(W.WPT,n); t=W.lies(p)
tag=re.findall(r'<link\b[^>]*rel\s*=\s*["\']?(?:match|mismatch)["\']?[^>]*>', t, re.I)[0]
z=W.aufloesen(p,re.search(r'href\s*=\s*["\']([^"\']+)',tag).group(1))
def r(f):
    h,s=W.vorbereiten(f); rc,px,e=W.harness(h,s,xml=W.ist_xml(f)); return np.frombuffer(px,np.uint8).reshape(600,800,3).astype(int)
a=r(p); b=r(z); d=np.abs(a-b).max(axis=2)>0
ys,xs=np.nonzero(d)
print('diff pixels',d.sum(), 'bbox', (xs.min(),ys.min(),xs.max(),ys.max()) if len(xs) else None)
def runs(img,x):
    col=img[:,x]; out=[]; prev=None
    for y in range(600):
        c=tuple(col[y]); 
        if c!=prev: out.append((y,c)); prev=c
    return out
if len(xs): x=int(np.median(xs)); print('x',x); print('test',runs(a,x)[:12]); print('ref ',runs(b,x)[:12])
