#!/bin/bash
# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
# Secure-Boot-Test der UEFI-Firmware. Benoetigt: mingw-w64, openssl, sbsigntool, efitools, mtools, sfdisk, gcc.
# Aufruf im Ordner tools/uefi_test/sb:   ./test_sb.sh
set -e
S=../../../userlib
gcc -O1 -w -I$S -o efit_sb ../efit_sb.c
CF="-ffreestanding -fno-stack-protector -nostdlib -mno-red-zone -O1 -w -shared -Wl,--subsystem,10 -Wl,-e,efi_main -Wl,--image-base,0x400000"
x86_64-w64-mingw32-gcc $CF -o sbtest.efi sbtest.c
x86_64-w64-mingw32-gcc $CF -o ok.efi ok.c
python3 ../../sbkeys.py --neu keys >/dev/null
cp ok.efi unsigned.efi
sbsign --key keys/db.key --cert keys/db.crt --output signed.efi ok.efi >/dev/null 2>&1
sbsign --key keys/db.key --cert keys/db.crt --output sbtest.signed.efi sbtest.efi >/dev/null 2>&1
openssl req -x509 -newkey rsa:2048 -nodes -keyout bad.key -out bad.crt -subj /CN=bad -days 30 2>/dev/null
sbsign --key bad.key --cert bad.crt --output badsigned.efi ok.efi >/dev/null 2>&1
python3 -c "d=bytearray(open('signed.efi','rb').read()); d[0x300]^=1; open('tampered.efi','wb').write(d)"
cd keys
for n in PK KEK db; do cert-to-efi-sig-list -g 77fa9abd-0359-4d32-bd60-28f4e78f784b $n.crt $n.esl; done
T="2026-10-25 12:00:00"
sign-efi-sig-list -t "$T" -k PK.key -c PK.crt PK PK.esl PK.auth >/dev/null
sign-efi-sig-list -t "$T" -k PK.key -c PK.crt KEK KEK.esl KEK.auth >/dev/null
sign-efi-sig-list -t "$T" -k KEK.key -c KEK.crt db db.esl db.auth >/dev/null
openssl req -x509 -newkey rsa:2048 -nodes -keyout db2.key -out db2.crt -subj /CN=db2 -days 30 2>/dev/null
cert-to-efi-sig-list db2.crt db2.esl
sign-efi-sig-list -a -t "2026-10-25 12:01:00" -k KEK.key -c KEK.crt db db2.esl db2add.auth >/dev/null
sign-efi-sig-list -a -t "2026-10-25 12:02:00" -k db.key -c db.crt db db2.esl db2bad.auth >/dev/null
: > empty.esl; sign-efi-sig-list -t "2026-10-25 12:03:00" -k PK.key -c PK.crt PK empty.esl PKdel.auth >/dev/null
cd ..
sbsign --key keys/db2.key --cert keys/db2.crt --output signed2.efi ok.efi >/dev/null 2>&1
run() { DBG=1 ./efit_sb "$@" 2>&1 | tr -d '\r' | grep -v '^\[fw\]' | grep -v '^$' | grep -v 'Mio Befehle'; }
BOOT=sbtest.signed.efi ./mkdisk.sh d_sbk.img signed.efi unsigned.efi badsigned.efi tampered.efi ok.efi
BOOT=sbtest.efi ./mkdisk.sh d_auth.img signed.efi signed2.efi unsigned.efi ok.efi keys/PK.auth keys/KEK.auth keys/db.auth keys/db2add.auth keys/db2bad.auth keys/PKdel.auth
echo "=== Teil 1: Schluesseldatei, Secure Boot an (erwartet: nur signed.efi laedt) ==="
SBK=keys/schluessel.sbk CMD="load:unsigned.efi load:signed.efi load:badsigned.efi load:tampered.efi load:ok.efi" run 150 d_sbk.img | tee t1.txt
grep -q "LoadImage signed.efi = 0000000000000000" t1.txt && grep -q "LoadImage unsigned.efi = 800000000000001a" t1.txt && grep -q "LoadImage badsigned.efi = 800000000000001a" t1.txt && grep -q "LoadImage tampered.efi = 800000000000001a" t1.txt
echo "=== Teil 2: beglaubigte Schreibzugriffe vom Setup-Modus aus ==="
CMD="load:unsigned.efi db:db.auth KEK:KEK.auth PK:PK.auth load:signed.efi load:unsigned.efi load:signed2.efi +db:db2bad.auth +db:db2add.auth load:signed2.efi PK:PKdel.auth load:unsigned.efi" run 200 d_auth.img | grep -E '^(LoadImage|SetVariable)' | tee t2.txt
EXPECT="LoadImage unsigned.efi = 0000000000000000
SetVariable db = 0000000000000000
SetVariable KEK = 0000000000000000
SetVariable PK = 0000000000000000
LoadImage signed.efi = 0000000000000000
LoadImage unsigned.efi = 800000000000001a
LoadImage signed2.efi = 800000000000001a
SetVariable +db = 800000000000001a
SetVariable +db = 0000000000000000
LoadImage signed2.efi = 0000000000000000
SetVariable PK = 0000000000000000
LoadImage unsigned.efi = 0000000000000000"
diff <(echo "$EXPECT") t2.txt && echo "Secure-Boot-Tests bestanden"
