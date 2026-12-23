#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
# QEMU (UDP-Socket) <-> tap0, mit Verlust und Verzoegerung: VERLUST=0.01 VERZ=0.03
import os, fcntl, struct, socket, select, random, time, heapq, sys
TUNSETIFF = 0x400454ca; IFF_TAP = 0x0002; IFF_NO_PI = 0x1000
tap = os.open('/dev/net/tun', os.O_RDWR); fcntl.ioctl(tap, TUNSETIFF, struct.pack('16sH', b'tap0', IFF_TAP | IFF_NO_PI))
u = socket.socket(socket.AF_INET, socket.SOCK_DGRAM); u.bind(('127.0.0.1', 5555)); q = ('127.0.0.1', 5556)
V = float(os.environ.get('VERLUST', '0.01')); D = float(os.environ.get('VERZ', '0.02'))
warte = []; n = 0; st = {'rein': 0, 'raus': 0, 'weg': 0}
while True:
    t = time.time(); to = max(0, warte[0][0] - t) if warte else 0.5
    r, _, _ = select.select([tap, u], [], [], to)
    if tap in r:
        f = os.read(tap, 65536)
        if random.random() < V: st['weg'] += 1
        else: heapq.heappush(warte, (time.time() + D, n, 'q', f)); n += 1
    if u in r:
        f, _ = u.recvfrom(65536)
        if random.random() < V: st['weg'] += 1
        else: heapq.heappush(warte, (time.time() + D, n, 't', f)); n += 1
    t = time.time()
    while warte and warte[0][0] <= t:
        _, _, z, f = heapq.heappop(warte)
        if z == 'q': u.sendto(f, q); st['rein'] += 1
        else: os.write(tap, f); st['raus'] += 1
