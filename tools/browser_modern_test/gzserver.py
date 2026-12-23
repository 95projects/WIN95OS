# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
import http.server,socketserver,gzip,zlib,os
os.chdir("/tmp/www")
class H(http.server.SimpleHTTPRequestHandler):
    def log_message(self,f,*a): pass
    def do_GET(self):
        ae=self.headers.get("Accept-Encoding","")
        path=self.translate_path(self.path)
        if not os.path.isfile(path): self.send_error(404); return
        d=open(path,"rb").read(); ct=self.guess_type(path)
        enc=None
        if self.path.startswith("/deflate"): 
            enc="deflate"; body=zlib.compress(d)
        elif "gzip" in ae and not self.headers.get("Range"):
            enc="gzip"; body=gzip.compress(d)
        else: body=d
        open("/tmp/gz.log","a").write(f"{self.path} AE={ae!r} -> {enc} {len(d)}->{len(body)}\n")
        self.send_response(200); self.send_header("Content-Type",ct)
        if enc: self.send_header("Content-Encoding",enc)
        if self.path.startswith("/chunk"):
            self.send_header("Transfer-Encoding","chunked"); self.send_header("Connection","close"); self.end_headers()
            for i in range(0,len(body),4000): self.wfile.write(b"%x\r\n"%len(body[i:i+4000])+body[i:i+4000]+b"\r\n")
            self.wfile.write(b"0\r\n\r\n"); return
        self.send_header("Content-Length",str(len(body))); self.send_header("Connection","close"); self.end_headers(); self.wfile.write(body)
    def translate_path(self,p):
        for pre in ("/deflate","/chunk"):
            if p.startswith(pre): p=p[len(pre):]
        return super().translate_path(p)
class S(socketserver.ThreadingMixIn,http.server.HTTPServer): daemon_threads=True; allow_reuse_address=True
S(("0.0.0.0",8083),H).serve_forever()
