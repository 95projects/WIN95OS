#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
"""
erstelle_update.py — baut ein echtes Update-Paket aus ZWEI Win95OS-
Build-Verzeichnissen (alte vs. neue Version), fuer den Wechsel von
einem Tarball zum naechsten per Online-Update (siehe update_quelle.c,
Chat-Verlauf "Online Update" + "Wie von einem Tarball zum naechsten
updaten").

Vergleicht kernel.bin, BOOTX64.EFI (Loader), BOOTMGR.EFI (Bootmanager), alle
*.elf-Programme (nur solche mit Quelle userprog/<name>.c) und alle Programmpakete
(*.PKG -> Pakete\\, z. B. LINUX.PKG, WINDOWS.PKG) zwischen --alt und --neu
per tatsaechlichem Dateiinhalt (nicht nur Name/Datum) und nimmt NUR
die wirklich GEAENDERTEN Dateien ins Update-Paket auf. Versions-
nummer = Bauzeitpunkt aus build/STAND.DAT (ohne sie: aktueller Unix-Zeitstempel) — garantiert groesser als jede
vorherige (egal ob 1 aus der Erstinstallation oder ein frueherer
Zeitstempel aus einem aelteren Update), ohne eine eigene Versions-
zaehlung pflegen zu muessen.

WICHTIG — kernel.bin, BOOTX64.EFI, BOOTMGR.EFI: werden NICHT blockiert, nur
klar benannt ("der Nutzer hat das letzte Wort, immer"). Win95OS zeigt vor dem
Einspielen dieser Dateien selbst eine Warnung. Misslingt das Schreiben, kann
das System danach nicht mehr starten. Die Pruefsummen (KERNEL.SUM, BOOTX64.SUM,
BOOTMGR.SUM) gehoeren NICHT ins Paket: das Update schreibt sie nach dem
Einspielen selbst neu, damit beim naechsten Start kein Pruefsummen-Dialog kommt.
Pfade gelten fuer ein installiertes System (EFI\\WIN95OS\\...).

Grenzen (bewusst, ehrlich):
  - Dateien bis 32 MB liegen ganz auf dem Server. Groessere (z. B. das Linux-Abbild LINUX.000 ...,
    je 256 MB) legt das Skript NUR als Teile "<name>.TEIL0000", ".TEIL0001" ... zu je 4 MB ab; der
    Update-Client laedt Teil fuer Teil, haengt an und prueft am Ende CRC und Groesse der ganzen Datei
    (UPDATE_QUELLE_TEIL_SCHWELLE / _GROESSE in kernel/update_quelle.h, gleiche Zahlen hier).
    Das Netz-Update von 700 MB dauert entsprechend (der Stapel sendet Stop-and-Wait) und blockiert
    die Oberflaeche waehrend des Ladens.
  - http:// und https:// werden vom Client unterstuetzt (python3 -m http.server liefert nur http://; fuer https
    einen beliebigen HTTPS-Server auf den Ordner zeigen lassen). Zusaetzlich gibt es seit Nov 2026 eine Signatur: neben UPDATE.DAT entsteht
    UPDATE.SIG (SHA-256 jeder Datei + Signatur mit dem Signierschluessel aus ~/.win95os-signatur,
    --schluessel). Win95OS prueft sie gegen das beim Bauen eingebaute Zertifikat (kernel/update_signatur.h)
    und nennt ein unsigniertes oder veraendertes Update vor dem Einspielen. Ohne Schluessel entsteht
    keine UPDATE.SIG; das Update laesst sich dann nur mit dieser Warnung einspielen.
  - Hoechstens 512 Dateien je UPDATE.DAT.

Benutzung:
    python3 tools/erstelle_update.py                 (Standard: neu = ./build, alt = ../win95os-alt/build)
    python3 erstelle_update.py --alt /pfad/zum/alten/build --neu /pfad/zum/neuen/build
    cd update
    python3 -m http.server 8000

Dann in Win95OS: Update-Programm > Ansicht > Nach Updates suchen.
"""

import argparse
import hashlib
import os
import re
import struct
import subprocess
import sys
import tempfile
import time
import zlib

TEIL_SCHWELLE = 32 * 1024 * 1024   # UPDATE_QUELLE_TEIL_SCHWELLE (kernel/update_quelle.h)
TEIL_GROESSE = 4 * 1024 * 1024     # UPDATE_QUELLE_TEIL_GROESSE
PFAD_LAENGE = 200          # MANIFEST_PFAD_LAENGE, siehe manifest.h
MAX_EINTRAEGE = 512        # MANIFEST_MAX_EINTRAEGE
EINTRAG_GROESSE = PFAD_LAENGE + 4 + 4 + 4   # sizeof(struct manifest_eintrag) == 212


def win95os_pfad_fuer(dateiname: str):
    """Bildet einen Dateinamen aus build/ auf den Pfad ab, unter dem
    Win95OS die Datei als C:\\... kennt — siehe Makefile: kernel.bin
    liegt an der ESP-Wurzel, ELF-Programme in Programme\\, in
    GROSSBUCHSTABEN (FAT32-8.3-Kurznamen-Grund, siehe dortiger
    Kommentar). Gibt None fuer unbekannte Dateitypen zurueck."""
    if dateiname == "kernel.bin":
        return "kernel.bin"
    if dateiname == "BOOTX64.EFI":
        return "EFI\\WIN95OS\\BOOTX64.EFI"
    if dateiname == "BOOTMGR.EFI":
        return "EFI\\WIN95OS\\BOOTMGR.EFI"
    if dateiname.endswith(".elf"):
        return "Programme\\" + os.path.splitext(dateiname)[0].upper() + ".ELF"
    if dateiname.upper().endswith(".PKG"):
        return "Pakete\\" + dateiname.upper()   # Programmpakete (Makefile: ::/Pakete/)
    return None


# Mitgelieferte Daten: liegen im Projektordner, Ziel C:\\WIN95OS\\... (siehe Makefile)
DATEN_ORDNER = (("klaenge", "WIN95OS\\KLAENGE"), ("schriften", "WIN95OS\\SCHRIFTEN"),
                ("lizenzen", "WIN95OS\\Lizenzen"), (os.path.join("lizenzen", "LINUX"), "WIN95OS\\Lizenzen\\LINUX"),
                (os.path.join("opengl", "win64"), "WIN95OS\\OPENGL\\64"), (os.path.join("opengl", "win32"), "WIN95OS\\OPENGL\\32"))
NUR_IM_RELEASE = "NUR_IM_RELEASE\\"    # kernel/update.h: UPDATE_NUR_IM_RELEASE


def ist_linux_teil(name):
    """LINUX.000, LINUX.001, ... (das Abbild) - nicht das Paket LINUX.PKG"""
    return len(name) == 9 and name.startswith("LINUX.") and name[6:].isdigit()


def nicht_in_programme(projekt):
    """Programme, die nicht als .ELF nach Programme\\ gehoeren (fest im Kernel oder nur als Paket): dieselbe Liste wie im
    Makefile (USER_SRC = $(filter-out userprog/x.c ...)), damit es nur eine Stelle gibt."""
    try:
        with open(os.path.join(projekt, "Makefile"), encoding="utf-8", errors="replace") as f:
            for zeile in f:
                if zeile.startswith("USER_SRC") and "filter-out" in zeile:
                    namen = re.findall(r"userprog/([A-Za-z0-9_\-]+)\.c", zeile.split(",")[0])
                    if namen:
                        return set(namen)
    except OSError:
        pass
    return {"remote", "vm", "telefon", "uhr"}


def daten_dateien(projekt):
    """[(Ziel-Pfad, Quelldatei)] aller mitgelieferten Daten eines Projektordners"""
    daten = []
    for quell, ziel in DATEN_ORDNER:
        ordner = os.path.join(projekt, quell)
        if not os.path.isdir(ordner):
            continue
        for f in sorted(os.listdir(ordner)):
            if os.path.isfile(os.path.join(ordner, f)):
                daten.append((ziel + "\\" + f, os.path.join(ordner, f)))
    return daten


def stand_lesen(build):
    """build/STAND.DAT -> {Pfad: Version}"""
    pfad = os.path.join(build, "STAND.DAT")
    if not os.path.isfile(pfad):
        return {}
    with open(pfad, "rb") as f:
        d = f.read()
    stand = {}
    for i in range(struct.unpack_from("<I", d, 0)[0]):
        o = 8 + i * EINTRAG_GROESSE
        stand[d[o:o + PFAD_LAENGE].split(b"\x00", 1)[0].decode("ascii")] = struct.unpack_from("<I", d, o + PFAD_LAENGE + 8)[0]
    return stand


def datei_hash(pfad: str) -> str:
    with open(pfad, "rb") as f:
        return hashlib.sha256(f.read()).hexdigest()


def ohne_signatur(daten: bytes):
    """EFI-Datei ohne Secure-Boot-Signatur: (Inhalt, war_signiert). Die Signatur aendert sich bei jedem Signieren,
    auch wenn das Programm gleich bleibt. Ausgeblendet werden Zeitstempel, Pruefsumme, Verweis und Signaturblock."""
    try:
        pe = struct.unpack_from("<I", daten, 0x3C)[0]
        if daten[:2] != b"MZ" or daten[pe:pe + 4] != b"PE\0\0":
            return daten, False
        opt = pe + 24
        verweis = opt + (112 if struct.unpack_from("<H", daten, opt)[0] == 0x20B else 96) + 4 * 8
        ort, laenge = struct.unpack_from("<II", daten, verweis)
        b = bytearray(daten)
        b[pe + 8:pe + 12] = bytes(4)
        b[opt + 64:opt + 68] = bytes(4)
        b[verweis:verweis + 8] = bytes(8)
        if ort and laenge and ort + laenge <= len(b):
            del b[ort:ort + laenge]
        return bytes(b).rstrip(b"\0"), bool(ort and laenge)
    except struct.error:
        return daten, False


def unveraendert(name: str, alt_pfad: str, neu_pfad: str) -> bool:
    if datei_hash(alt_pfad) == datei_hash(neu_pfad):
        return True
    if not name.upper().endswith(".EFI"):
        return False
    with open(alt_pfad, "rb") as a, open(neu_pfad, "rb") as n:
        # gleich nur, wenn beide signiert oder beide unsigniert sind
        return ohne_signatur(a.read()) == ohne_signatur(n.read())


def manifest_eintrag_packen(pfad: str, groesse: int, crc32: int, version: int) -> bytes:
    pfad_bytes = pfad.encode("ascii")
    if len(pfad_bytes) >= PFAD_LAENGE:
        raise ValueError(f"Pfad zu lang fuer MANIFEST_PFAD_LAENGE: {pfad}")
    pfad_bytes = pfad_bytes + b"\x00" * (PFAD_LAENGE - len(pfad_bytes))
    return pfad_bytes + struct.pack("<III", groesse, crc32, version)


def manifest_bauen(eintraege: list) -> bytes:
    if len(eintraege) > MAX_EINTRAEGE:
        raise ValueError("Zu viele Eintraege fuer MANIFEST_MAX_EINTRAEGE")

    eintraege_bytes = b"".join(
        manifest_eintrag_packen(pfad, groesse, crc, version)
        for (pfad, groesse, crc, version) in eintraege
    )
    fehlende = MAX_EINTRAEGE - len(eintraege)
    eintraege_bytes += b"\x00" * (fehlende * EINTRAG_GROESSE)

    # eigener_hash: CRC32 NUR ueber die BENUTZTEN Eintraege (siehe
    # manifest_eigenen_hash_berechnen() in manifest.c).
    benutzter_teil = eintraege_bytes[: len(eintraege) * EINTRAG_GROESSE]
    eigener_hash = zlib.crc32(benutzter_teil) & 0xFFFFFFFF

    return struct.pack("<II", len(eintraege), eigener_hash) + eintraege_bytes


def signatur_schreiben(pfad, dat_bytes, sig_zeilen, schluessel):
    """<NAME>.SIG neben <NAME>.DAT: signiert wird alles bis einschliesslich "ENDE\\n" (SHA-256, openssl dgst -sign).
    Format siehe kernel/update_signatur.h. Rueckgabe True = geschrieben."""
    if os.path.exists(pfad):
        os.remove(pfad)
    if not os.path.isfile(schluessel):
        return False
    teil = "WIN95OS-UPDATE-SIGNATUR 1\n"
    teil += f"DAT {hashlib.sha256(dat_bytes).hexdigest()}\n"
    teil += "".join(z + "\n" for z in sig_zeilen)
    teil += "ENDE\n"
    with tempfile.NamedTemporaryFile(delete=False) as t:
        t.write(teil.encode("ascii"))
        tname = t.name
    try:
        sig = subprocess.run(["openssl", "dgst", "-sha256", "-sign", schluessel, tname],
                             check=True, capture_output=True).stdout
    finally:
        os.remove(tname)
    with open(pfad, "w", newline="\n") as f:
        f.write(teil + "SIG " + sig.hex() + "\n")
    return True


def katalog_schreiben(ausgabe, neu, alt, kandidaten, version, schluessel):
    """KATALOG.DAT + KATALOG.SIG fuer 95get (kernel/get95.c): ALLE Programme (*.elf mit Quelle in userprog/) und alle Pakete
    (*.PKG) des neuen Stands, nicht nur die geaenderten, jeweils als Datei unter Programme/ bzw. Pakete/ im Ausgabeordner.
    Version: Bauzeitpunkt des neuen Stands (build/STAND.DAT), damit 95get einen aelteren Katalog nie als neuer anbietet.
    Ohne STAND.DAT (aelterer Stand): geaendert gegenueber --alt = Version dieses Updates, sonst 1. Win95OS vergleicht
    zuerst Groesse und CRC32, die Version nur, wenn der Inhalt verschieden ist."""
    stand = stand_lesen(neu)
    eintraege, sig_zeilen = [], []
    for name in kandidaten:
        pfad = win95os_pfad_fuer(name)
        if pfad is None or not (pfad.startswith("Programme\\") or pfad.startswith("Pakete\\")):
            continue
        with open(os.path.join(neu, name), "rb") as f:
            inhalt = f.read()
        alt_pfad = os.path.join(alt, name) if alt else None
        geaendert = not (alt_pfad and os.path.isfile(alt_pfad) and datei_hash(alt_pfad) == hashlib.sha256(inhalt).hexdigest())
        crc = zlib.crc32(inhalt) & 0xFFFFFFFF
        eintraege.append((pfad, len(inhalt), crc, stand.get(pfad) or (version if geaendert else 1)))
        sig_zeilen.append(f"D {hashlib.sha256(inhalt).hexdigest()} {len(inhalt)} {pfad}")
        ziel = os.path.join(ausgabe, pfad.replace("\\", "/"))
        os.makedirs(os.path.dirname(ziel), exist_ok=True)
        with open(ziel, "wb") as f:
            f.write(inhalt)
    if not eintraege:
        return
    dat = manifest_bauen(eintraege)
    os.makedirs(ausgabe, exist_ok=True)
    with open(os.path.join(ausgabe, "KATALOG.DAT"), "wb") as f:
        f.write(dat)
    signiert = signatur_schreiben(os.path.join(ausgabe, "KATALOG.SIG"), dat, sig_zeilen, schluessel)
    print(f"KATALOG.DAT geschrieben ({len(eintraege)} Programme und Pakete fuer 95get)" + (", KATALOG.SIG signiert" if signiert else ", OHNE Signatur"))


def main():
    ap = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    ap.add_argument("--alt", default=None,
                     help="alter build/-Ordner oder Projektordner (die bereits installierte Version). Standard: ../<Projektname>-alt/build, "
                          "z. B. ~/win95os-alt/build neben ~/win95os; ohne gefundenen Ordner: nur den Katalog fuer 95get schreiben")
    ap.add_argument("--neu", default=None,
                     help="neuer build/-Ordner oder Projektordner (die Version, auf die aktualisiert werden soll). Standard: build/ dieses Projekts")
    ap.add_argument("--projekt", default=None,
                     help="Projektordner mit userprog/ (Standard: Elternordner von --neu)")
    ap.add_argument("--ausgabe", default="update",
                     help="Zielordner fuer UPDATE.DAT + Dateien (Standard: update/)")
    ap.add_argument("--linux", default=None,
                     help="Ordner mit dem Linux-Abbild (LINUX.000, LINUX.001, ...). Standard: build/, dessen Elternordner und der Projektordner")
    ap.add_argument("--schluessel", default=os.path.expanduser("~/.win95os-signatur/win95os_signing.key"),
                     help="privater Signierschluessel fuer UPDATE.SIG (Standard: ~/.win95os-signatur/win95os_signing.key)")
    ap.add_argument("--ohne-linux", action="store_true",
                     help="das Linux-Abbild nicht in den Update-Ordner legen; das Update-Programm meldet dann nur, dass es eine neuere Fassung im Release gibt")
    args = ap.parse_args()

    # Standardordner: Projekt = Elternordner von tools/, alter Stand = Geschwisterordner "<Projektname>-alt" (Gross/Klein egal)
    def build_von(pfad):   # Projektordner angegeben -> dessen build/
        pfad = os.path.abspath(os.path.expanduser(pfad))
        return os.path.join(pfad, "build") if os.path.isdir(os.path.join(pfad, "build")) else pfad
    eigenes_projekt = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    args.neu = build_von(args.neu) if args.neu else os.path.join(eigenes_projekt, "build")
    if args.alt:
        args.alt = build_von(args.alt)
    else:
        oben, name = os.path.split(os.path.dirname(os.path.abspath(args.neu)))
        for kand in sorted(os.listdir(oben)) if os.path.isdir(oben) else []:
            if kand.lower() == name.lower() + "-alt" and os.path.isdir(os.path.join(oben, kand, "build")):
                args.alt = os.path.join(oben, kand, "build")
                print(f"Alter Stand (automatisch gefunden): {args.alt}")
                break
        else:
            print(f"Hinweis: kein alter Stand gefunden ({os.path.join(oben, name + '-alt', 'build')}) - ohne --alt entsteht nur der Katalog fuer 95get.")
    if args.alt and os.path.realpath(args.alt) == os.path.realpath(args.neu):
        print("Fehler: alter und neuer Stand sind derselbe Ordner - das Update waere leer.", file=sys.stderr)
        return 1

    if not os.path.isdir(args.neu):
        print(f"Fehler: --neu-Ordner nicht gefunden: {args.neu}", file=sys.stderr)
        return 1

    # Projektordner (enthaelt userprog/): Standard = Elternordner von --neu. Nur *.elf mit passender
    # Quelle userprog/<name>.c sind Programme von Win95OS; Zwischendateien im build/-Ordner
    # (z.B. ap_trampoline_mini.elf) gehoeren nicht aufs System.
    projekt = args.projekt or os.path.dirname(os.path.abspath(args.neu))
    userprog = os.path.join(projekt, "userprog")

    ausgenommen = nicht_in_programme(projekt)

    def ist_programm(name):
        if os.path.splitext(name)[0] in ausgenommen:
            return False
        if not os.path.isdir(userprog):
            return True   # kein Projektordner gefunden: nichts filtern
        return os.path.isfile(os.path.join(userprog, os.path.splitext(name)[0] + ".c"))

    kandidaten = []
    for fest in ("kernel.bin", "BOOTX64.EFI", "BOOTMGR.EFI"):
        if os.path.isfile(os.path.join(args.neu, fest)):
            kandidaten.append(fest)
    kandidaten += sorted(f for f in os.listdir(args.neu) if f.endswith(".elf") and ist_programm(f))
    kandidaten += sorted(f for f in os.listdir(args.neu) if f.upper().endswith(".PKG"))

    version = int(time.time())
    katalog_schreiben(args.ausgabe, args.neu, args.alt, kandidaten, version, args.schluessel)
    if not args.alt:
        print("Ohne --alt: nur der Katalog (KATALOG.DAT) fuer 95get, kein Update.")
        return 0
    eintraege = []
    sig_zeilen = []       # Zeilen fuer UPDATE.SIG (kernel/update_signatur.h)
    start_dabei = []      # kernel.bin / Loader / Bootmanager im Paket

    # Linux-Abbild LINUX.000, LINUX.001, ... : liegt im Projektordner, neben build/ oder in build/ (nicht als Programm gebaut)
    linux_teile = []
    for ordner in ([args.linux] if args.linux else []) + [args.neu, os.path.dirname(os.path.abspath(args.neu)), projekt, os.path.join(projekt, "linux")]:
        for k in range(10):
            pf = os.path.join(ordner, f"LINUX.{k:03d}")
            if os.path.isfile(pf) and pf not in [t[1] for t in linux_teile] and f"LINUX.{k:03d}" not in [t[0] for t in linux_teile]:
                linux_teile.append((f"LINUX.{k:03d}", pf))

    # Mitgelieferte Daten (Klaenge, Schriften, Lizenztexte, OpenGL-DLLs)
    daten = daten_dateien(projekt)
    # alter Stand: Projektordner neben dem alten build/ (Elternordner von --alt)
    alt_projekt = os.path.dirname(os.path.abspath(args.alt))
    alt_daten = dict(daten_dateien(alt_projekt))
    stand = stand_lesen(args.neu)   # Version je Datei = Bauzeitpunkt, damit ein aelterer Stand nie als neuer erscheint
    if not stand:
        print("Hinweis: keine STAND.DAT im neuen Stand (make baut sie) - als Version gilt die jetzige Zeit.")
    ohne_linux = []

    quellen = [(n, os.path.join(args.neu, n), os.path.join(args.alt, n)) for n in kandidaten]
    for n, pf in linux_teile:
        alt_orte = [os.path.join(o, n) for o in (args.alt, alt_projekt, os.path.join(alt_projekt, "linux"))]
        quellen.append((n, pf, next((o for o in alt_orte if os.path.isfile(o)), "")))
    quellen += [(pfad, quelle, alt_daten.get(pfad, "")) for (pfad, quelle) in daten]

    for name, neu_pfad, alt_pfad in quellen:
        if alt_pfad and os.path.isfile(alt_pfad) and unveraendert(name, alt_pfad, neu_pfad):
            continue   # unveraendert — nicht ins Update aufnehmen

        win95os_pfad = name if (ist_linux_teil(name) or name.startswith("WIN95OS\\")) else win95os_pfad_fuer(name)
        if win95os_pfad is None:
            continue

        with open(neu_pfad, "rb") as f:
            inhalt = f.read()
        groesse = len(inhalt)
        crc = zlib.crc32(inhalt) & 0xFFFFFFFF
        datei_version = stand.get(win95os_pfad) or (int(os.path.getmtime(neu_pfad)) if ist_linux_teil(name) else version)
        nur_release = args.ohne_linux and ist_linux_teil(name)
        if nur_release:
            win95os_pfad = NUR_IM_RELEASE + win95os_pfad   # nur der Hinweis, keine Datei
        eintraege.append((win95os_pfad, groesse, crc, datei_version))
        sig_zeilen.append(f"D {hashlib.sha256(inhalt).hexdigest()} {groesse} {win95os_pfad}")
        if nur_release:
            ohne_linux.append(name)
            continue

        ziel = os.path.join(args.ausgabe, win95os_pfad.replace("\\", "/"))
        os.makedirs(os.path.dirname(ziel) or ".", exist_ok=True)
        if groesse > TEIL_SCHWELLE:
            # nur als Teile ablegen (der Client haengt sie wieder zusammen)
            nteile = (groesse + TEIL_GROESSE - 1) // TEIL_GROESSE
            for t in range(nteile):
                with open(f"{ziel}.TEIL{t:04d}", "wb") as f:
                    f.write(inhalt[t * TEIL_GROESSE:(t + 1) * TEIL_GROESSE])
            zusatz = f", in {nteile} Teilen"
        else:
            with open(ziel, "wb") as f:
                f.write(inhalt)
            zusatz = ""

        status = "NEU" if not (alt_pfad and os.path.isfile(alt_pfad)) else "GEAENDERT"
        print(f"  [{status:9s}] {win95os_pfad}  ({groesse} Byte{zusatz})")

        if name in ("kernel.bin", "BOOTX64.EFI", "BOOTMGR.EFI"):
            start_dabei.append(name)

    if ohne_linux:
        print(f"  Linux-Abbild weggelassen ({', '.join(ohne_linux)}): im Update-Programm nur als Hinweis auf das Release")
    if not eintraege:
        print("Keine Aenderungen zwischen --alt und --neu gefunden — nichts zu aktualisieren.")
        return 0

    os.makedirs(args.ausgabe, exist_ok=True)
    manifest_bytes = manifest_bauen(eintraege)
    with open(os.path.join(args.ausgabe, "UPDATE.DAT"), "wb") as f:
        f.write(manifest_bytes)

    print()
    print(f"UPDATE.DAT geschrieben ({len(eintraege)} Eintraege, Version {version}) -> {args.ausgabe}/")

    # UPDATE.SIG (Format siehe kernel/update_signatur.h)
    if signatur_schreiben(os.path.join(args.ausgabe, "UPDATE.SIG"), manifest_bytes, sig_zeilen, args.schluessel):
        print(f"UPDATE.SIG signiert mit {args.schluessel}")
    else:
        print()
        print(f"HINWEIS: kein Signierschluessel unter {args.schluessel} - UPDATE.SIG nicht erzeugt.")
        print("Win95OS nennt das Update dann vor dem Einspielen als nicht signiert.")

    if start_dabei:
        print()
        print("=" * 70)
        print("HINWEIS: im Paket sind Start-/Systemdateien: " + ", ".join(start_dabei))
        print()
        print("Win95OS zeigt vor dem Einspielen eine Warnung. Misslingt das")
        print("Schreiben oder bricht es ab, kann das System danach nicht mehr")
        print("starten; Sicherung/Wiederherstellung laufen selbst im Kernel.")
        print("Nach dem Einspielen werden KERNEL.SUM / BOOTX64.SUM (und eine")
        print("vorhandene BOOTMGR.SUM) vom Update selbst neu geschrieben.")
        print("Andere Wege zurueck: 'make clean && make' und das Image neu")
        print("aufspielen, oder 'Letzte funktionierende Version' im Bootmanager.")
        print("=" * 70)

    print()
    print("Naechste Schritte:")
    print(f"  cd {args.ausgabe}")
    print("  python3 -m http.server 8000")
    print()
    print("In Win95OS: Update-Programm > Ansicht > Nach Updates suchen")
    return 0


if __name__ == "__main__":
    sys.exit(main())
