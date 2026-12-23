# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
import sys; from mk import *
def first_cluster(name, path):
    im = Img(name); want = path.strip("/").replace(".", "").upper()
    base = path.strip("/").split(".")[0].upper().ljust(8) + path.strip("/").split(".")[1].upper().ljust(3)
    rootoff = (im.data + (2 - 2) * im.spc) * 512
    im.f.seek(rootoff); d = im.f.read(im.spc * 512 * 4)
    for i in range(0, len(d), 32):
        if d[i:i+11] == base.encode():
            return (struct.unpack_from("<H", d, i + 20)[0] << 16) | struct.unpack_from("<H", d, i + 26)[0]
    raise SystemExit("nicht gefunden " + path)
sc = sys.argv[1]; n = f"img_{sc}.img"
make(n); im = Img(n)
if sc == "lost":
    f = im.freec(3); im.set(f[0], f[1]); im.set(f[1], f[2]); im.set(f[2], 0x0FFFFFFF)
    g = im.freec(1)[0]; im.set(g, 0x0FFFFFFF)
elif sc == "invalid":
    c = first_cluster(n, "/F3.BIN"); ch = im.chain(c); print("F3 chain", ch[:5]); im.set(ch[1], im.nclus + 50)
elif sc == "cross":
    a = im.chain(first_cluster(n, "/F4.BIN")); b = im.chain(first_cluster(n, "/F5.BIN")); print("A", a[:4], "B", b[:4])
    im.set(b[1], a[2])
elif sc == "fatdiff":
    c = im.chain(first_cluster(n, "/F2.BIN"))[1]; im.set(c, 0x0FFFFFFF, copies=(1,)); print("diff at", c)
elif sc == "invfirst":
    # Startcluster der Datei F3 zeigt ausserhalb: Eintrag im Wurzelverzeichnis umbiegen
    im.f.seek(0)
    import struct
    base = b"F3      BIN"; rootoff = im.data * 512; im.f.seek(rootoff); d = bytearray(im.f.read(2048))
    i = d.index(base); struct.pack_into("<H", d, i + 20, 0x0FFF); struct.pack_into("<H", d, i + 26, 0xFFFF)
    im.f.seek(rootoff); im.f.write(bytes(d)); im.f.flush()
elif sc == "crossfirst":
    # Datei F5 zeigt auf denselben Startcluster wie F4
    base4 = b"F4      BIN"; base5 = b"F5      BIN"; rootoff = im.data * 512; im.f.seek(rootoff); d = bytearray(im.f.read(2048))
    i4 = d.index(base4); i5 = d.index(base5); d[i5+20:i5+22] = d[i4+20:i4+22]; d[i5+26:i5+28] = d[i4+26:i4+28]
    im.f.seek(rootoff); im.f.write(bytes(d)); im.f.flush()
elif sc == "badmark":
    c = im.chain(first_cluster(n, "/F2.BIN")); im.set(c[2], 0x0FFFFFF7)
elif sc == "multi":
    a = im.chain(first_cluster(n, "/F4.BIN")); b = im.chain(first_cluster(n, "/F5.BIN")); c = im.chain(first_cluster(n, "/F3.BIN"))
    im.set(b[1], a[2]); im.set(c[2], im.nclus + 9); f = im.freec(2); im.set(f[0], f[1]); im.set(f[1], 0x0FFFFFFF); im.set(a[1], 0x0FFFFFFF, copies=(1,))
elif sc == "clean": pass
