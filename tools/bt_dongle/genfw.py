# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
import struct, sys
mode, out = sys.argv[1], sys.argv[2]
def stream(addr, n=300):
    s = b''.join(bytes([0x10, 0xFC, 1, i & 255]) for i in range(20))
    s += bytes([0x0E, 0xFC, 4]) + struct.pack('<I', addr) + bytes([0x11, 0xFC, 2, 0, 0])
    s += b''.join(bytes([0x12, 0xFC, 1, i & 255]) for i in range(n))
    return s
hdr = bytearray(644); hdr[8:12] = struct.pack('<I', 0x00010000)
if mode != 'legacy': hdr += bytearray(320)       # ECDSA-Teil bei TLV >= 0x17
open(out, 'wb').write(bytes(hdr) + stream(0x00A0B0C0))
