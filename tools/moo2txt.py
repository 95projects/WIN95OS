#!/usr/bin/env python3 -I
# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
# MOO(.gz) -> kompaktes Textformat fuer tools/vmcpu_test.c (benutzt den Parser von moo2json.py)
import sys, gzip, io, contextlib, importlib.util
spec = importlib.util.spec_from_file_location("m2j", "/tmp/claude-0/vm/moo2json.py")
m = importlib.util.module_from_spec(spec); spec.loader.exec_module(m)
src, dst = sys.argv[1], sys.argv[2]
data = gzip.open(src, 'rb').read() if src.endswith('.gz') else open(src, 'rb').read()
with contextlib.redirect_stdout(io.StringIO()):
    cpu, tests = m.parse_moo_bytes(data)
revoked = set()
try:
    revoked = {l.strip() for l in open('/tmp/claude-0/vm/revocation_list.txt.dl') if l.strip() and not l.startswith('#')}
except Exception: pass
out = []
for t in tests:
    if t.get('hash') in revoked: continue
    out.append("N %d %s" % (t['idx'], t.get('name', '?').replace(' ', '_')))
    out.append("B " + " ".join(map(str, t['bytes'])))
    out.append("I " + " ".join("%s=%d" % kv for kv in t['initial']['regs'].items()))
    out.append("R " + " ".join("%d:%d" % tuple(r) for r in t['initial']['ram']))
    out.append("F " + " ".join("%s=%d" % kv for kv in t['final']['regs'].items()))
    out.append("G " + " ".join("%d:%d" % tuple(r) for r in t['final']['ram']))
    if 'exception' in t:
        out.append("X %d %d" % (t['exception']['number'], t['exception']['flag_address']))
    out.append("E")
open(dst, 'w').write("\n".join(out) + "\n")
print(len(tests))
