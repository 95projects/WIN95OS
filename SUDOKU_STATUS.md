# Sudoku (SUDOKU.ELF) — Status

Userspace-Spiel. Kern: userlib/sudokukern.h (Loeser mit Bitmasken, zaehlt Loesungen bis 2; Erzeuger entfernt Felder nur, solange die Loesung eindeutig bleibt). Am PC geprueft: 180 erzeugte Raetsel (60 je Stufe) sind gueltig, eindeutig, Raetsel passt zur Loesung; Erzeugen < 5 ms.

Stufen: leicht (40 Vorgaben), mittel (32), schwer (~26, bestmoeglich — kann 27 sein).
Funktionen: Ziffer setzen (nochmal = loeschen), Notizen (Kandidaten) je Feld, automatische Notizen, Rueckgaengig/Wiederholen (gruppiert, bis 2048 Schritte), Fehler anzeigen (rot), Tipp (deckt das gewaehlte oder ein zufaelliges falsches/leeres Feld auf), Zeit und Tippzaehler, Gewinnanzeige, Hervorhebung von Zeile/Spalte/Block und gleichen Ziffern.

Spielstand: Knoepfe Laden/Speichern (Tasten o/p oder Strg+O/Strg+S), Endung .SDK (421 Byte: Raetsel, Loesung, Eingaben, Notizen, Stufe, Tipps, bisherige Zeit; der Rueckgaengig-Verlauf wird nicht gespeichert). Beim Laden wird die Datei geprueft (gueltige Loesung, Vorgaben stimmen, Notizen plausibel) und nichts uebernommen, was nicht passt. Doppelklick auf .SDK im Explorer startet Sudoku mit dem Spielstand (in explorer_datei_oeffnen() + "Bekannt:"-Hinweis eingetragen). Neues Spiel/Laden/Schliessen fragt bei ungespeicherten Aenderungen einmal nach (dasselbe nochmal = verwerfen).

Tasten (jeweils auch als Knopf): 1-9, Entf/0/Rueckschritt = leeren, Pfeile, t Notizmodus, f Fehler, h Tipp, a Auto-Notizen, z/Strg+Z rueck, y/Strg+Y wieder, e/m/s Stufe leicht/mittel/schwer, n neues Spiel. Maus: Feld anklicken.

## Grenzen
- Nur ein Spielstand pro Datei; kein automatisches Speichern.
- Der Tipp zaehlt, hebt aber das Ergebnis nicht auf (kein Bestenlisten-System).
- Die "Schwierigkeit" ist nur die Zahl der Vorgaben, nicht eine Bewertung nach Loesungstechniken.
- Nur in QEMU getestet (Eingaben per Testcode), nicht auf echter Hardware.
