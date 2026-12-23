#!/bin/sh
# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
# Erzeugt kernel/update_schluessel.inc: das Zertifikat, gegen das Win95OS die Signatur von
# Update-Paketen (UPDATE.SIG) prueft. Quelle: das Secure-Boot-Signierzertifikat
# (SIGNIER_ORDNER, Standard ~/.win95os-signatur/win95os_signing.crt). Nur der oeffentliche Teil.
# Ohne Zertifikat: leere Zeichenkette -> der Kernel meldet "kein Pruefschluessel".
CRT="$1"
echo "/* Automatisch erzeugt von tools/gen_update_schluessel.sh - nicht von Hand aendern. */"
if [ -n "$CRT" ] && [ -f "$CRT" ] && grep -q "BEGIN CERTIFICATE" "$CRT"; then
    echo "static const char update_schluessel_pem[] ="
    sed -n '/-----BEGIN CERTIFICATE-----/,/-----END CERTIFICATE-----/p' "$CRT" | tr -d '\r' | sed 's/.*/    "&\\n"/'
    echo "    ;"
else
    echo 'static const char update_schluessel_pem[] = "";'
fi
