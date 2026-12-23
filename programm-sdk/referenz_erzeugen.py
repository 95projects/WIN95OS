#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# Schreibt REFERENZ.md (Funktionen fuer Programme) aus den Headern des Quellbaums.
# Aufruf: python3 referenz_erzeugen.py <pfad-zum-quellbaum> > REFERENZ.md   (oder: make referenz)
# Die Header sind die Quelle der Wahrheit; diese Datei wird nur daraus abgeleitet.
import re
import sys

wurzel = sys.argv[1] if len(sys.argv) > 1 else ".."

def lesen(p):
    with open(f"{wurzel}/{p}", encoding="utf-8", errors="replace") as f:
        return f.read()

def ohne_lizenz(t):
    return re.sub(r"\A/\* SPDX-License-Identifier.*?\*/\n", "", t, flags=re.S)

def namen(block):
    """Funktionsnamen in einem Stueck Header (Prototypen und static inline)."""
    out = []
    for m in re.finditer(r"^[A-Za-z_][\w \*]*?\b([a-z_][a-z0-9_]*)\s*\([^;{]*\)\s*[;{]", block, re.M):
        n = m.group(1)
        if n not in ("if", "while", "for", "switch", "return", "sizeof") and n not in out:
            out.append(n)
    return out

def abschnitte_w95lib(t):
    """w95lib.h ist in Abschnitte mit '═══'-Rahmen geteilt."""
    teile = re.split(r"/\* ═+\n \* (.+?)\n \* ═+ \*/\n", t)
    kopf, rest = teile[0], teile[1:]
    yield "Allgemein", kopf
    for i in range(0, len(rest), 2):
        yield rest[i].strip(), rest[i + 1]

def block(titel, text, ebene="##"):
    text = text.strip("\n")
    n = namen(text)
    s = f"{ebene} {titel}\n\n"
    if n:
        s += "Functions / Funktionen: " + ", ".join(f"`{x}`" for x in n) + "\n\n"
    s += "```c\n" + text + "\n```\n\n"
    return s

aus = []
aus.append("# Win95OS Program SDK – reference / Win95OS Programm-SDK – Referenz\n\n")
aus.append("Generated automatically from the headers (`make referenz`), do not edit by hand. "
           "The headers themselves always count: `userlib/w95lib.h`, `userlib/leiste.h`, "
           "`userlib/dateidialog.h`, `kernel/widgets.h`. Function names and comments are German, "
           "like the whole system; they are shown as they are in the headers.\n\n")
aus.append("Automatisch aus den Headern erzeugt (`make referenz`), nicht von Hand bearbeiten. "
           "Massgeblich sind immer die Header selbst: `userlib/w95lib.h`, `userlib/leiste.h`, "
           "`userlib/dateidialog.h`, `kernel/widgets.h`. Funktionsnamen und Kommentare sind deutsch "
           "wie das ganze System; sie stehen hier so, wie sie in den Headern stehen.\n\n")
aus.append("Contents / Inhalt: [w95lib.h](#w95libh) · [leiste.h](#leisteh-toolbar--werkzeugleiste) · "
           "[dateidialog.h](#dateidialogh-open-and-save--oeffnen-und-speichern) · "
           "[widgets.h](#widgetsh-controls--bedienelemente)\n\n")

aus.append("# w95lib.h\n\nSystem calls and basic functions. Every program includes `w95lib.h`.\n\n"
           "Systemaufrufe und Grundfunktionen. Jedes Programm bindet `w95lib.h` ein.\n\n")
w = ohne_lizenz(lesen("userlib/w95lib.h"))
w = re.sub(r"\A#ifndef W95LIB_H\n#define W95LIB_H\n", "", w)
w = re.sub(r"#endif /\* W95LIB_H \*/\s*\Z", "", w)
for titel, text in abschnitte_w95lib(w):
    aus.append(block(titel, text))

l = ohne_lizenz(lesen("userlib/leiste.h"))
aus.append("# leiste.h (toolbar / Werkzeugleiste)\n\nEvery key of a program is also a button "
           "(see `UI_KONVENTION.md` in the source tree).\n\nJede Taste eines Programms gibt es auch als Knopf "
           "(siehe `UI_KONVENTION.md` im Quellbaum).\n\n")
aus.append(block("Werkzeugleiste", l))

d = ohne_lizenz(lesen("userlib/dateidialog.h"))
m = re.search(r"/\*\n \* dateidialog\.h.*?\*/", d, re.S)
aus.append("# dateidialog.h (open and save / Oeffnen und Speichern)\n\nOnly the part for using it; the rest of the file "
           "is the implementation.\n\nNur der Teil zum Benutzen; der Rest der Datei ist die Umsetzung.\n\n")
aus.append("```c\n" + (m.group(0) if m else "") + "\nstatic int datei_dialog(int win, int bw, int bh, int speichern, const char* titel, const char* ext, char* pfad);\n```\n\n")

g = ohne_lizenz(lesen("kernel/widgets.h"))
aus.append("# widgets.h (controls / Bedienelemente)\n\nButtons, text fields, lists, check boxes ... the same controls as in "
           "the system. In programs, call `wg_fenster_setzen(win)` once before drawing.\n\n"
           "Knoepfe, Textfelder, Listen, Haekchen ... dieselben Elemente wie im System. "
           "In Programmen vor dem Zeichnen einmal `wg_fenster_setzen(win)` aufrufen.\n\n")
aus.append(block("Bedienelemente", g))

sys.stdout.write("".join(aus))
