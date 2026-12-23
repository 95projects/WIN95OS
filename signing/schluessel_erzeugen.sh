#!/bin/sh
# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
# Neuen Secure-Boot-Signierschluessel fuer Win95OS erzeugen -- ausserhalb des Quellbaums.
#   sh signing/schluessel_erzeugen.sh            -> ~/.win95os-signatur/
#   sh signing/schluessel_erzeugen.sh /pfad      -> /pfad/
# Ergebnis: win95os_signing.key (GEHEIM), win95os_signing.crt (PEM, fuer sbsign), win95os_signing.cer (DER, fuer die UEFI-Firmware).
# Ein vorhandener Schluessel wird nicht ueberschrieben.
set -e
ZIEL="${1:-$HOME/.win95os-signatur}"
if [ -e "$ZIEL/win95os_signing.key" ]; then
    echo "Es gibt schon einen Schluessel: $ZIEL/win95os_signing.key -- nichts geaendert."
    exit 1
fi
mkdir -p "$ZIEL"
chmod 700 "$ZIEL"
CFG=$(mktemp)
cat > "$CFG" <<'CNF'
[req]
distinguished_name = dn
x509_extensions = ext
prompt = no
[dn]
CN = Win95OS Secure Boot
O = Win95OS
[ext]
basicConstraints = critical,CA:FALSE
keyUsage = critical,digitalSignature
extendedKeyUsage = codeSigning,1.3.6.1.4.1.311.10.3.6
subjectKeyIdentifier = hash
CNF
umask 077
openssl req -new -x509 -newkey rsa:3072 -sha256 -days 7300 -nodes \
    -keyout "$ZIEL/win95os_signing.key" -out "$ZIEL/win95os_signing.crt" -config "$CFG"
rm -f "$CFG"
openssl x509 -in "$ZIEL/win95os_signing.crt" -outform DER -out "$ZIEL/win95os_signing.cer"
chmod 600 "$ZIEL/win95os_signing.key"
echo "Fertig: $ZIEL"
echo "win95os_signing.cer einmalig in die UEFI-Firmware (db) eintragen, siehe signing/README.md."
