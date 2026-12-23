#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
# Kleiner HTTP-Server mit (optional) Range-Unterstuetzung fuer den Streaming-Test. Protokolliert jede Anfrage in <log>.
# Aufruf: rangesrv.py port verzeichnis log [norange] [redirect]
import sys, os, http.server, re
port, root, log = int(sys.argv[1]), sys.argv[2], sys.argv[3]
modi = sys.argv[4:]
class H(http.server.BaseHTTPRequestHandler):
    protocol_version = 'HTTP/1.1'
    def log_message(self, *a): pass
    def do_GET(self):
        p = os.path.join(root, self.path.lstrip('/'))
        rg = self.headers.get('Range')
        open(log, 'a').write('%s %s\n' % (self.path, rg))
        if 'redirect' in modi and not self.path.startswith('/r/'):
            self.send_response(302); self.send_header('Location', 'http://127.0.0.1:%d/r%s' % (port, self.path)); self.send_header('Content-Length', '0'); self.send_header('Connection', 'close'); self.end_headers(); return
        if self.path.startswith('/r/'): p = os.path.join(root, self.path[3:].lstrip('/'))
        if not os.path.isfile(p): self.send_response(404); self.send_header('Content-Length', '0'); self.send_header('Connection', 'close'); self.end_headers(); return
        d = open(p, 'rb').read()
        m = re.match(r'bytes=(\d+)-(\d*)', rg or '')
        if m and 'norange' not in modi:
            a = int(m.group(1)); b = int(m.group(2)) if m.group(2) else len(d) - 1; b = min(b, len(d) - 1)
            self.send_response(206); self.send_header('Content-Range', 'bytes %d-%d/%d' % (a, b, len(d))); body = d[a:b+1]
        else:
            self.send_response(200); body = d
        self.send_header('Content-Type', 'video/mp4'); self.send_header('Content-Length', str(len(body))); self.send_header('Connection', 'close'); self.end_headers()
        try: self.wfile.write(body)
        except Exception: pass
http.server.ThreadingHTTPServer(('127.0.0.1', port), H).serve_forever()
