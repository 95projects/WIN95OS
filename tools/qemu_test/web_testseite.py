# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
# Erzeugt die Testseite fuer den Browser-Test (siehe QEMU_TEST_SMP.md): /tmp/www mit index.html, page0-5.html, gross.html (700 KB), 12 Bildern, CSS, JS.
# Hostnamen test.local, a/b/c.test.local -> der DNS-Server (dns_server.py) antwortet immer 10.0.2.2 (= der Host im QEMU-User-Netz), der Webserver (www_server.py) lauscht auf 8080.
import os,random
from PIL import Image
os.makedirs("/tmp/www",exist_ok=True); os.chdir("/tmp/www"); random.seed(1)
for i in range(12):
    im=Image.new("RGB",(160,100),(random.randint(0,255),random.randint(0,255),random.randint(0,255)))
    for _ in range(300): im.putpixel((random.randint(0,159),random.randint(0,99)),(random.randint(0,255),)*3)
    im.save(f"img{i}.png")
open("style.css","w").write("body{font-family:sans-serif;background:#eef} h1{color:#036} .box{border:1px solid #888;padding:6px;margin:4px;display:inline-block}")
open("app.js","w").write("document.title='geladen';")
hosts=["a.test.local","b.test.local","c.test.local"]
def seite(n,titel,extra=""):
    imgs="".join(f'<div class="box"><img src="http://{hosts[i%3]}:8080/img{i%12}.png"> Bild {i}</div>' for i in range(24))
    return f'<html><head><title>{titel}</title><link rel="stylesheet" href="http://a.test.local:8080/style.css"><script src="http://b.test.local:8080/app.js"></script></head><body><h1>{titel}</h1><p>Seite {n}. <a href="http://test.local:8080/page{(n+1)%6}.html">weiter</a> <a href="http://test.local:8080/gross.html">gross</a></p>{imgs}{extra}</body></html>'
for n in range(6): open(f"page{n}.html","w").write(seite(n,f"Testseite {n}"))
absatz="".join(f"<p>Absatz {i}: "+("Lorem ipsum dolor sit amet, consectetur adipiscing elit. "*8)+"</p>\n" for i in range(1500))
open("gross.html","w").write(seite(99,"Grosse Seite",absatz)); open("index.html","w").write(seite(0,"Startseite"))
