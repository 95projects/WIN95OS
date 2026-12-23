#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
"""sbkeys.py - erzeugt die Secure-Boot-Schluesseldatei (W95SBK01) fuer die virtuelle Maschine.

  sbkeys.py aus.sbk PK=pk.esl KEK=kek.esl db=db.esl dbx=dbx.esl     fertige Signaturlisten (EFI_SIGNATURE_LIST) einpacken
  sbkeys.py aus.sbk PK=pk.crt KEK=kek.crt db=ms1.crt,ms2.crt        Zertifikate (PEM oder DER) werden zu Signaturlisten
  sbkeys.py --neu verzeichnis                                       Testschluessel (PK, KEK, db) erzeugen (benoetigt openssl)

Eine Angabe kann mehrere Dateien enthalten (durch Komma getrennt). Eine .auth-Datei (signierte Variable) wird mit abgeschnittenem
Kopf uebernommen. Die Datei wird in der VM unter "Secure-Boot-Schluessel" gewaehlt und beim ersten Start eingetragen (solange kein PK da ist).
"""
import sys, os, struct, subprocess, uuid, base64, re

X509 = uuid.UUID('a5c059a1-94e4-4aa7-87b5-ab155c2bf072').bytes_le
OWNER = uuid.UUID('77fa9abd-0359-4d32-bd60-28f4e78f784b').bytes_le

def esl_aus_zert(der):
    sig = OWNER + der
    return X509 + struct.pack('<III', 28 + len(sig), 0, len(sig)) + sig

def datei_lesen(p):
    d = open(p, 'rb').read()
    if b'-----BEGIN' in d[:200]:
        m = re.search(rb'-----BEGIN [A-Z ]+-----(.*?)-----END', d, re.S)
        return 'cert', base64.b64decode(m.group(1))
    if d[:1] == b'\x30':
        return 'cert', d
    if len(d) > 40 and struct.unpack('<I', d[16 + 0:16 + 4])[0] and d[20:22] == b'\x00\x02' and d[22:24] == b'\xf1\x0e':
        wl = struct.unpack('<I', d[16:20])[0]
        return 'esl', d[16 + wl:]
    return 'esl', d

def esl_pruefen(e):
    o = 0
    while o < len(e):
        if len(e) - o < 28: return False
        sz, hs, ss = struct.unpack('<III', e[o + 16:o + 28])
        if sz < 28 or sz > len(e) - o or ss < 16 or hs > sz - 28 or (sz - 28 - hs) % ss: return False
        o += sz
    return True

def neu(verz):
    os.makedirs(verz, exist_ok=True)
    for n in ('PK', 'KEK', 'db'):
        subprocess.check_call(['openssl', 'req', '-x509', '-newkey', 'rsa:2048', '-nodes', '-sha256', '-days', '3650', '-subj', '/CN=Win95OS VM Test ' + n,
                               '-keyout', f'{verz}/{n}.key', '-out', f'{verz}/{n}.crt'], stderr=subprocess.DEVNULL)
    sys.argv = ['sbkeys', f'{verz}/schluessel.sbk', f'PK={verz}/PK.crt', f'KEK={verz}/KEK.crt', f'db={verz}/db.crt']
    haupt()
    print(f'Testschluessel in {verz}: Programme signieren mit  sbsign --key {verz}/db.key --cert {verz}/db.crt --output signiert.efi programm.efi')

def haupt():
    if len(sys.argv) < 3 or sys.argv[1] == '-h':
        print(__doc__); sys.exit(1)
    out = bytearray(b'W95SBK01')
    for a in sys.argv[2:]:
        name, _, dateien = a.partition('=')
        if name not in ('PK', 'KEK', 'db', 'dbx'): sys.exit('Unbekannter Name: ' + name)
        daten = b''
        for p in dateien.split(','):
            art, d = datei_lesen(p)
            daten += esl_aus_zert(d) if art == 'cert' else d
        if not esl_pruefen(daten): sys.exit('Keine gueltige Signaturliste: ' + dateien)
        out += name.ljust(4).encode() + struct.pack('<I', len(daten)) + daten
    open(sys.argv[1], 'wb').write(out)
    print('geschrieben:', sys.argv[1], len(out), 'Bytes')

if __name__ == '__main__':
    if len(sys.argv) == 3 and sys.argv[1] == '--neu': neu(sys.argv[2])
    else: haupt()
