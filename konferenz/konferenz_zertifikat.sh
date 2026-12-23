#!/bin/sh
# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
# Erzeugt das eigene Zertifikat fuer den Konferenz-Server (selbst signiert, kein Dritter beteiligt).
# Aufruf:  ./konferenz_zertifikat.sh [Adresse ...]     z.B.  ./konferenz_zertifikat.sh 192.168.1.20 konferenz.meinhaus.example
# Ergebnis: zertifikat.pem + schluessel.pem im aktuellen Ordner; der Fingerabdruck wird ausgegeben.
set -e
SAN="DNS:localhost,IP:127.0.0.1"
for a in "$@"; do
  case "$a" in
    *[!0-9.]*) SAN="$SAN,DNS:$a" ;;
    *)         SAN="$SAN,IP:$a" ;;
  esac
done
openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:prime256v1 -nodes \
  -keyout schluessel.pem -out zertifikat.pem -days 3650 \
  -subj "/CN=Win95OS-Konferenz" -addext "subjectAltName=$SAN" 2>/dev/null
chmod 600 schluessel.pem
echo "Zertifikat erzeugt (gueltig 10 Jahre), Adressen: $SAN"
echo "SHA-256-Fingerabdruck:"
openssl x509 -in zertifikat.pem -noout -fingerprint -sha256 | sed 's/.*=//'
