#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
"""
erstelle_paketquelle.py — baut eine Paketquelle fuer 95get aus einem Ordner mit Programmen.

Eingang:  ein Ordner mit fertigen Paketen (*.PKG, z. B. aus dem programm-sdk) und/oder
          portablen Programmen (*.ELF). Woher sie stammen, ist egal (eigene oder fremde).
Ausgang:  ein Ordner, der so wie er ist auf einen Webserver oder nach GitHub kann:
            KATALOG.DAT   alle Programme (gleiches Format wie beim Update, kernel/manifest.h)
            KATALOG.SIG   SHA-256 jeder Datei + Signatur (nur mit Signierschluessel)
            INHALT.TXT    dieselbe Liste zum Lesen (Name, Version, Hersteller, Beschreibung,
                          Rechte, SHA-256) - wird von Win95OS nicht benutzt, nur fuer Menschen
            Pakete/<NAME>.PKG, Programme/<NAME>.ELF

Win95OS liest daraus mit "95get" (Eingabeaufforderung) bzw. Systemsteuerung > Software >
"Paketquelle..." (kernel/get95.c). Alles bleibt wie bei der Update-Quelle: geladen wird nur,
was die Quelle signiert hat (sonst nur mit ausdruecklicher Zustimmung), Pakete oeffnen den
vorhandenen Installer, der Nutzer entscheidet.

Versionsnummer: Unix-Zeit. Liegt im Ausgangsordner schon ein KATALOG.DAT, behalten unveraenderte
Dateien ihre Nummer; geaenderte und neue bekommen die Aenderungszeit der Datei im Eingang (Win95OS
zeigt sie als Datum). So gilt eine alte Datei nicht als neu. Beim Kopieren "cp -p" nehmen, ein
einfaches "cp" setzt die Zeit auf jetzt.
Dateien im Ausgangsordner (Pakete/, Programme/), die nicht mehr im Eingang liegen, werden entfernt.

Benutzung:
    python3 tools/erstelle_paketquelle.py --eingang meine-programme --ausgabe paketquelle
    python3 tools/erstelle_paketquelle.py ... --schluessel ~/.win95os-signatur/win95os_signing.key
Ohne Schluessel entsteht keine KATALOG.SIG; Win95OS laedt dann nur mit dem Zusatz "unsigniert"
bzw. mit dem Haekchen "auch ohne gueltige Signatur laden". Anleitung: PAKETQUELLE.md.
"""

import argparse
import hashlib
import os
import re
import struct
import sys
import time
import zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from erstelle_update import (EINTRAG_GROESSE, PFAD_LAENGE, manifest_bauen,  # noqa: E402
                             signatur_schreiben)

NAME_MAX = 39               # struct eintrag.name in kernel/get95.c (40 inkl. Ende)
KAT_MAX = 256               # KAT_MAX in kernel/get95.c
DATEI_MAX = 40 * 1024 * 1024   # UPDATE_QUELLE_NETZWERK_DATEI_MAX (kernel/update_quelle.c)
NAME_ZEICHEN = re.compile(r"^[A-Z0-9_-]+$")


def fehler(text):
    print("FEHLER: " + text, file=sys.stderr)
    sys.exit(1)


def pkg_pruefen(daten, name):
    """Kopf, CRC32 und (Version 2) SHA-256 wie kernel/paketfmt.h pruefen; Manifest als dict zurueck."""
    if len(daten) < 64 or daten[:8] != b"W95PKG1\x00":
        fehler(f"{name}: kein Win95OS-Paket (Kopf fehlt)")
    version, anzahl, l_man, l_tab, l_dat, crc, gesamt = struct.unpack_from("<IIIIIII", daten, 8)
    if version not in (1, 2):
        fehler(f"{name}: unbekannte Paketversion {version}")
    if gesamt != len(daten):
        fehler(f"{name}: Laenge stimmt nicht (Kopf {gesamt}, Datei {len(daten)})")
    ende = len(daten) - (32 if version == 2 else 0)
    if zlib.crc32(daten[64:ende]) & 0xFFFFFFFF != crc:
        fehler(f"{name}: CRC32 stimmt nicht")
    if version == 2 and hashlib.sha256(daten[:ende]).digest() != daten[ende:]:
        fehler(f"{name}: SHA-256 am Paketende stimmt nicht")
    text = daten[64:64 + l_man].decode("latin-1", errors="replace")
    m = {}
    for z in text.splitlines():
        z = z.strip()
        if not z or z.startswith("#") or "=" not in z:
            continue
        k, v = z.split("=", 1)
        k, v = k.strip(), v.strip()
        if k in ("Programm", "Endung"):
            m.setdefault(k, []).append(v)
        else:
            m[k] = v
    if not m.get("Name"):
        fehler(f"{name}: Paket ohne Name=")
    return m


def elf_pruefen(daten, name):
    if len(daten) < 64 or daten[:4] != b"\x7fELF" or daten[4] != 2 or struct.unpack_from("<H", daten, 18)[0] != 0x3E:
        fehler(f"{name}: keine x86-64-ELF-Datei")


def alter_katalog(pfad):
    """KATALOG.DAT lesen -> {pfad: (groesse, crc32, version)}"""
    if not os.path.isfile(pfad):
        return {}
    with open(pfad, "rb") as f:
        d = f.read()
    n = struct.unpack_from("<I", d, 0)[0]
    out = {}
    for i in range(n):
        o = 8 + i * EINTRAG_GROESSE
        p = d[o:o + PFAD_LAENGE].split(b"\x00", 1)[0].decode("ascii")
        g, c, v = struct.unpack_from("<III", d, o + PFAD_LAENGE)
        out[p] = (g, c, v)
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--eingang", required=True, help="Ordner mit *.PKG und *.ELF")
    ap.add_argument("--ausgabe", required=True, help="Ordner der Paketquelle (wird angelegt/aktualisiert)")
    ap.add_argument("--schluessel", default=os.path.expanduser("~/.win95os-signatur/win95os_signing.key"),
                    help="privater Signierschluessel (Standard: ~/.win95os-signatur/win95os_signing.key)")
    args = ap.parse_args()

    if not os.path.isdir(args.eingang):
        fehler(f"Eingang nicht gefunden: {args.eingang}")
    if os.path.abspath(args.eingang) == os.path.abspath(args.ausgabe):
        fehler("Eingang und Ausgabe muessen verschiedene Ordner sein")

    alt = alter_katalog(os.path.join(args.ausgabe, "KATALOG.DAT"))
    jetzt = int(time.time())
    eintraege, sig_zeilen, inhalt_txt, behalten = [], [], [], set()

    for datei in sorted(os.listdir(args.eingang)):
        quelle = os.path.join(args.eingang, datei)
        if not os.path.isfile(quelle):
            continue
        stamm, endung = os.path.splitext(datei)
        endung = endung.upper()
        if endung not in (".PKG", ".ELF"):
            print(f"uebersprungen (weder .PKG noch .ELF): {datei}")
            continue
        stamm = stamm.upper()
        if not NAME_ZEICHEN.match(stamm) or len(stamm) > NAME_MAX:
            fehler(f"{datei}: Dateiname nur aus A-Z, 0-9, _ und -, hoechstens {NAME_MAX} Zeichen")
        with open(quelle, "rb") as f:
            daten = f.read()
        if len(daten) > DATEI_MAX:
            fehler(f"{datei}: groesser als 40 MB (Grenze fuer eine Datei aus dem Netz)")
        art = "Pakete" if endung == ".PKG" else "Programme"
        man = pkg_pruefen(daten, datei) if art == "Pakete" else (elf_pruefen(daten, datei) or {})
        pfad = f"{art}\\{stamm}{endung}"
        if pfad in behalten:
            fehler(f"{datei}: doppelt (Gross-/Kleinschreibung)")
        behalten.add(pfad)

        crc = zlib.crc32(daten) & 0xFFFFFFFF
        a = alt.get(pfad)
        version = a[2] if a and a[0] == len(daten) and a[1] == crc else min(int(os.path.getmtime(quelle)), jetzt)
        eintraege.append((pfad, len(daten), crc, version))
        sha = hashlib.sha256(daten).hexdigest()
        sig_zeilen.append(f"D {sha} {len(daten)} {pfad}")

        ziel = os.path.join(args.ausgabe, art, stamm + endung)
        os.makedirs(os.path.dirname(ziel), exist_ok=True)
        with open(ziel, "wb") as f:
            f.write(daten)

        datum = time.strftime("%Y-%m-%d", time.gmtime(version))
        z = [f"{stamm}{endung}  ({'Paket' if art == 'Pakete' else 'portables Programm'}, {len(daten)} Bytes, Stand {datum})"]
        if man:
            z.append(f"  Name: {man.get('Name', '')}   Version: {man.get('Version', '-')}   Hersteller: {man.get('Hersteller', '-')}")
            if man.get("Beschreibung"):
                z.append(f"  {man['Beschreibung']}")
            z.append(f"  Rechte: {man.get('Rechte', 'Keine')}")
        z.append(f"  SHA-256: {sha}")
        inhalt_txt.append("\n".join(z))

    if not eintraege:
        fehler("Im Eingang liegt kein Programm (*.PKG oder *.ELF)")
    if len(eintraege) > KAT_MAX:
        fehler(f"Mehr als {KAT_MAX} Programme (Grenze von 95get)")

    # Nicht mehr enthaltene Dateien aus der Ausgabe nehmen (nur in Pakete/ und Programme/)
    for art, endung in (("Pakete", ".PKG"), ("Programme", ".ELF")):
        ordner = os.path.join(args.ausgabe, art)
        if not os.path.isdir(ordner):
            continue
        for datei in os.listdir(ordner):
            if datei.upper().endswith(endung) and f"{art}\\{datei.upper()}" not in behalten:
                os.remove(os.path.join(ordner, datei))
                print(f"entfernt (nicht mehr im Eingang): {art}/{datei}")

    dat = manifest_bauen(eintraege)
    with open(os.path.join(args.ausgabe, "KATALOG.DAT"), "wb") as f:
        f.write(dat)
    signiert = signatur_schreiben(os.path.join(args.ausgabe, "KATALOG.SIG"), dat, sig_zeilen, args.schluessel)
    with open(os.path.join(args.ausgabe, "INHALT.TXT"), "w", newline="\n", encoding="utf-8") as f:
        f.write("Win95OS-Paketquelle - Inhalt (nur zum Lesen; massgeblich sind KATALOG.DAT und KATALOG.SIG)\n\n")
        f.write("\n\n".join(inhalt_txt) + "\n")
    print(f"fertig: {len(eintraege)} Programm(e) in {args.ausgabe}, "
          + ("KATALOG.SIG signiert" if signiert else "OHNE Signatur (kein Schluessel gefunden)"))
    return 0


if __name__ == "__main__":
    sys.exit(main())
