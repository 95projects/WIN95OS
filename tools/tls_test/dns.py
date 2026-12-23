#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
import socket, struct
s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM); s.bind(('127.0.0.1', 53))
print('dns bereit', flush=True)
while True:
    d, a = s.recvfrom(512)
    try:
        pass
    except Exception: continue
    i = 12; name = []
    while d[i]: name.append(d[i+1:i+1+d[i]].decode(errors='replace')); i += d[i] + 1
    q = d[12:i+5]; qt = struct.unpack('>H', d[i+1:i+3])[0]; n = '.'.join(name)
    print('Q', n, qt, flush=True)
    hdr = d[:2] + b'\x81\x80' + b'\x00\x01' + (b'\x00\x01' if qt == 1 and n.endswith('.test') else b'\x00\x00') + b'\x00\x00\x00\x00'
    ans = b'\xc0\x0c\x00\x01\x00\x01\x00\x00\x00\x3c\x00\x04' + bytes([10, 0, 2, 2]) if qt == 1 and n.endswith('.test') else b''
    s.sendto(hdr + q + ans, a)
