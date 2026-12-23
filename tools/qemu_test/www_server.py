# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
import http.server,socketserver,threading,sys
class H(http.server.SimpleHTTPRequestHandler):
    def log_message(self,f,*a): open("/tmp/www_access.log","a").write(f%a+"\n")
class S(socketserver.ThreadingMixIn,http.server.HTTPServer): daemon_threads=True; allow_reuse_address=True
import os; os.chdir("/tmp/www")
S(("0.0.0.0",8080),H).serve_forever()
