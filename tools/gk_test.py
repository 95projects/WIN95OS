#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
"""Gegenrechnung fuer tools/gk_test.c (AES-256-XTS, SHA-256, HMAC, PBKDF2) mit Python (cryptography, hashlib).
   Aufruf: python3 tools/gk_test.py /tmp/gkt"""
import subprocess, sys, hashlib, hmac
from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes
out = subprocess.run([sys.argv[1], "nurvektoren"], capture_output=True, text=True).stdout
got = dict(l.split(" ", 1) for l in out.strip().splitlines())
ok = True
def chk(name, exp):
    global ok
    g = got[name].strip()
    print(("ok   " if g == exp else "FEHLER"), name); ok &= g == exp
key = bytes(range(32)); pt = bytes(i * 0x11 for i in range(16))
e = Cipher(algorithms.AES(key), modes.ECB()).encryptor(); chk("AES256", (e.update(pt) + e.finalize()).hex())
vmk = bytes((i * 7 + 3) & 255 for i in range(64)); data = bytes((i * 13 + (i >> 3)) & 255 for i in range(512))
tweak = (0x123456789).to_bytes(16, "little")
e = Cipher(algorithms.AES(vmk), modes.XTS(tweak)).encryptor(); chk("XTS", (e.update(data) + e.finalize()).hex())
chk("SHA", hashlib.sha256(b"abc").hexdigest())
chk("HMAC", hmac.new(b"key", b"The quick brown fox jumps over the lazy dog", hashlib.sha256).hexdigest())
chk("PBKDF2", hashlib.pbkdf2_hmac("sha256", b"password", b"saltsaltsaltsalt", 1000, 64).hex())
print("alles ok" if ok else "FEHLER"); sys.exit(0 if ok else 1)
