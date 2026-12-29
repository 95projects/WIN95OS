#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
"""
lizenzkopf_setzen.py — Lizenzkopf (MPL-2.0, "Exhibit A") in den eigenen Quelldateien.

1. Dateien MIT MPL-Kopf (SPDX-License-Identifier: MPL-2.0) bekommen direkt darunter die Zeile
   "Copyright (c) 2027 Quadrat" (im Kommentarstil der Datei), falls noch keine Zeile da ist.
   Vorhandene Zeilen mit 2026, 2027 oder 2026-2027 gelten und bleiben unveraendert.
2. Eigene Dateien OHNE Kopf bekommen den ganzen Kopf - aber nur, wenn sie nicht auf der Ausnahmeliste stehen.
   Ausnahmen (siehe HERKUNFT.md): Fremdcode, erzeugte Dateien, Schrift-/Zertifikatsdaten, und die Treiber, deren
   Herkunft noch geprueft werden muss (ath5k, rtl8125, rtl8168, rtl8822be). Dateien unter fremder Lizenz
   (anderer SPDX-Eintrag) werden nie angefasst.

Aufruf (im Quellbaum):
    python3 tools/lizenzkopf_setzen.py            nur anzeigen, was sich aendern wuerde
    python3 tools/lizenzkopf_setzen.py --schreiben
Mehrfach ausfuehren schadet nicht: was schon stimmt, bleibt unveraendert.
"""
import os
import re
import sys

COPYRIGHT = "Copyright (c) 2027 Quadrat"                      # fuer neue Dateien
VORHANDEN = re.compile(r"Copyright \(c\) (2026-2027|2026|2027) Quadrat")   # zaehlt als schon gesetzt
ENDUNGEN = (".c", ".h", ".asm", ".S", ".s", ".py", ".sh", ".js", ".ld")
ORDNER_AUSLASSEN = ("build", ".git", "thirdparty", "gnu-efi", "linux", "firmware", "rtw88_src", "wayland")

# Eigene Dateien ohne Kopf, die bewusst keinen bekommen (Begruendung in HERKUNFT.md)
AUSNAHMEN = {
    # Herkunft noch zu pruefen (Registeroffsets aus GPL-Linux-Treibern)
    "kernel/ath5k.c", "kernel/rtl8125.c", "kernel/rtl8125.h", "kernel/rtl8168.c", "kernel/rtl8168.h", "kernel/rtl8822be.h",
    # Schriftdaten (Unifont, DejaVu, Liberation) und Zertifikatsdaten (Mozilla, MPL-2.0 von Mozilla)
    "kernel/font.c", "kernel/font_gross.c", "userlib/pdf_fontdata.h", "kernel/mozilla_root_zertifikate.c",
    # VP9 nach libvpx (BSD-3-Clause, Hinweis steht in der Datei)
    "kernel/vp9.c", "kernel/vp9.h",
    # Automatisch erzeugt
    "kernel/windows_helfer.c", "kernel/windows_helfer32.c", "kernel/ap_trampoline_offsets.h",
    "kernel/bt_intel_fw_blob.asm", "kernel/bt_realtek_fw_blob.asm",
}


def stil(pfad):
    if pfad.endswith((".py", ".sh")):
        return "#"
    if pfad.endswith((".asm",)):
        return ";"
    return "/*"


def kopf(pfad):
    s = stil(pfad)
    zeilen = ["SPDX-License-Identifier: MPL-2.0", COPYRIGHT,
              "This Source Code Form is subject to the terms of the Mozilla Public",
              "License, v. 2.0. If a copy of the MPL was not distributed with this",
              "file, You can obtain one at https://mozilla.org/MPL/2.0/."]
    if s == "/*":
        return "/* " + zeilen[0] + "\n" + "".join(" * " + z + "\n" for z in zeilen[1:-1]) + " * " + zeilen[-1] + " */\n"
    return "".join(f"{s} {z}\n" for z in zeilen)


def dateien(wurzel):
    for d, unter, namen in os.walk(wurzel):
        unter[:] = [u for u in unter if u not in ORDNER_AUSLASSEN and not (d == wurzel and u == "tools" and False)]
        for n in namen:
            if n.endswith(ENDUNGEN):
                yield os.path.relpath(os.path.join(d, n), wurzel).replace(os.sep, "/")


def main():
    schreiben = "--schreiben" in sys.argv
    wurzel = "."
    n_copy = n_kopf = 0
    for rel in sorted(dateien(wurzel)):
        with open(rel, encoding="latin-1") as f:
            text = f.read()
        anfang = text[:800]
        if "SPDX-License-Identifier" in anfang:
            if "SPDX-License-Identifier: MPL-2.0" not in anfang or VORHANDEN.search(anfang):
                continue
            zeilen = text.split("\n")
            i = next(k for k, z in enumerate(zeilen[:15]) if "SPDX-License-Identifier: MPL-2.0" in z)
            z = zeilen[i]
            p = z.split("SPDX")[0]
            if z.rstrip().endswith("*/"):          # einzeiliger Kommentar
                neu = p + COPYRIGHT + " */"
            elif p.startswith("/*"):
                neu = " * " + COPYRIGHT
            else:
                neu = p + COPYRIGHT                  # "# ", "// ", "; "
            zeilen.insert(i + 1, neu)
            n_copy += 1
            if schreiben:
                with open(rel, "w", encoding="latin-1", newline="") as f:
                    f.write("\n".join(zeilen))
            continue
        if rel in AUSNAHMEN:
            continue
        n_kopf += 1
        print("ganzer Kopf:", rel)
        if schreiben:
            if text.startswith("#!"):
                erste, rest = text.split("\n", 1)
                neu = erste + "\n" + kopf(rel) + rest
            else:
                neu = kopf(rel) + text
            with open(rel, "w", encoding="latin-1", newline="") as f:
                f.write(neu)
    print(f"Copyright-Zeile {'ergaenzt' if schreiben else 'fehlt'}: {n_copy} Datei(en); ganzer Kopf {'gesetzt' if schreiben else 'fehlt'}: {n_kopf}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
