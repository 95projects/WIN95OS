# Paint mit Ebenen (EBENEN.ELF) — Status

Eigenes Programm (kein Kernelprogramm). Rechenkern: userlib/ebenenkern.h (am PC gegen Referenzwerte getestet), Oberflaeche: userprog/ebenen.c.

Funktionen: bis 24 Ebenen (Sichtbarkeit, Deckkraft, Mischmodus Normal/Multiply/Screen/Difference, Name, nach oben/unten, duplizieren, vereinen, loeschen),
Werkzeuge Stift, Pinsel, Radierer, Linie, Rechteck, Ellipse (auch gefuellt), Fuellen (Toleranz), Pipette, Auswahl, Verschieben, Text, Hand;
Filter, Kopieren/Ausschneiden/Einfuegen, Rueckgaengig/Wiederholen (16 Schritte), Zoom/Verschieben, Palette 40 Farben + R/G/B-Regler (Shift+Klick = Hintergrund).
Formate: .EBN (alle Ebenen, RLE) lesen/schreiben; Bilder (EBN/BMP/PNG/JPG/GIF) oeffnen oder als Ebene einfuegen; Export PNG und BMP.
Doppelklick auf .EBN im Explorer oeffnet das Programm (in explorer_datei_oeffnen() + "Bekannt:"-Hinweis registriert).

Tasten: Strg+N neu, O oeffnen, S speichern, W speichern unter, E export, L Bild als Ebene, Z/Y rueckgaengig/wiederholen, C/X/V, A alles, D abwaehlen,
J/G/H/K/B/M/F Filter; ohne Strg: Werkzeugbuchstaben (p b e l r o f i s m t y), [ ] Groesse, g gefuellt, 9/0 Toleranz, x Farben tauschen,
n/d/k/v/h/a/u Ebenenfunktionen, < > Deckkraft, , . Ebene waehlen, Bild-auf/ab Ebene schieben, +/- Zoom, 1/2, Pfeile, Entf leeren, Esc.

## Knoepfe
Alle Tastenfunktionen gibt es auch als Knoepfe (mehrzeilige Leiste oben, userlib/leiste.h); Ebenenliste, Palette und Regler sind klickbar. Siehe UI_KONVENTION.md.

## Grenzen (ehrlich)
- Max. Flaeche 1.310.720 Pixel; Ebenenzahl und Rueckgaengig-Tiefe schrumpfen mit der Leinwandgroesse (Speicher-Pool); wird ein Speicherplatz wiederverwendet, geht die Rueckgaengig-Historie verloren.
- Werkzeuge ignorieren die Auswahl (kein Clipping); Text und Umbenennen nur per Tastatur.
- PNG-Export unkomprimiert (gross, aber gueltig); JPEG-Export gibt es nicht.
- Grosse Dateien schreiben blockiert die Oberflaeche einige Sekunden (jeder Cluster geht einzeln durch den Kernel-Lock); in QEMU 1,2 MB PNG + BMP + EBN vollstaendig und gueltig geschrieben.
- Nur in QEMU getestet (Klicks per Testcode), nicht auf echter Hardware.
