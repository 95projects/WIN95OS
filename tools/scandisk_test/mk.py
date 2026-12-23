# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
import struct, subprocess, sys, os, random
def run(c): subprocess.run(c, shell=True, check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
def make(name):
    run(f"rm -f {name}; mkfs.fat -F 32 -s 1 -S 512 -n TEST -C {name} 40960")
    os.makedirs("src", exist_ok=True)
    random.seed(1)
    for i in range(6):
        open(f"src/F{i}.BIN", "wb").write(bytes(random.getrandbits(8) for _ in range(512*(5+i*3))))
    run(f"mmd -i {name} ::/SUB ::/SUB/DEEP")
    for i in range(6):
        run(f"mcopy -i {name} src/F{i}.BIN ::/F{i}.BIN")
    run(f"mcopy -i {name} src/F1.BIN ::/SUB/G1.BIN; mcopy -i {name} src/F2.BIN ::/SUB/DEEP/G2.BIN")
class Img:
    def __init__(s, n):
        s.f = open(n, "r+b"); b = s.f.read(512)
        s.rsv = struct.unpack_from("<H", b, 14)[0]; s.nf = b[16]; s.fsz = struct.unpack_from("<I", b, 36)[0]
        s.tot = struct.unpack_from("<I", b, 32)[0]; s.spc = b[13]
        s.data = s.rsv + s.nf * s.fsz; s.nclus = (s.tot - s.data) // s.spc
    def get(s, c, copy=0):
        s.f.seek((s.rsv + copy * s.fsz) * 512 + c * 4); return struct.unpack("<I", s.f.read(4))[0] & 0x0FFFFFFF
    def set(s, c, v, copies=(0, 1)):
        for k in copies:
            s.f.seek((s.rsv + k * s.fsz) * 512 + c * 4); s.f.write(struct.pack("<I", v))
        s.f.flush()
    def chain(s, c):
        r = []
        while 2 <= c < 0x0FFFFFF8: r.append(c); c = s.get(c)
        return r
    def freec(s, n):
        r = []
        for c in range(2, s.nclus + 2):
            if s.get(c) == 0: r.append(c)
            if len(r) == n: break
        return r
