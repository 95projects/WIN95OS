# Textverarbeitung (TEXTVERARB.ELF) — Status

Userspace-Programm, steht neben Notepad (reiner Text) und WordPad (kleine Briefe). Rechenkern: userlib/textkern.h (am PC getestet, mit Zufallstest ueber 20000 Bearbeitungen und vollstaendigem Rueckgaengig), Oberflaeche: userprog/textverarb.c.

## Funktionen
- Seitenansicht (A4-Verhaeltnis 640x905 px), automatischer Umbruch und Seitenumbruch, Bildlaufleiste.
- Cursor, Markierung (Shift+Pfeile, Maus ziehen, Shift+Klick, Doppelklick = Wort, Strg+A), wortweise Bewegung (Strg+Pfeil), Bild hoch/runter.
- Format nachtraeglich auf Markierung oder fuer den naechsten Text: Fett, Kursiv, Unterstrichen, Gross (16x24-Schrift).
- Absatz: links, zentriert, rechts, Blocksatz, Aufzaehlung.
- Rueckgaengig/Wiederholen (Tippen, Rueckschritt, Entf werden gebuendelt), Ausschneiden/Kopieren/Einfuegen, Suchen (ohne Gross/Klein), Weitersuchen, Ersetzen (alle Treffer in einem Schritt, ein Rueckgaengig).
- Statusleiste: Seite, Woerter, Zeichen, Markierung, Dateiname.
- Dateien: .DOK (eigenes Format: Kopf "W95DOK1", Laenge, Text, Formatbytes), Import .WPD (altes WordPad, Absatzausrichtung/Fett/Kursiv/Gross) und .TXT (UTF-8 ae/oe/ue/ss), Speichern als .TXT (reiner Text).
- PDF-Export: Courier-Familie mit gleicher Zeichenbreite wie auf dem Bildschirm, Seitenaufteilung identisch zur Ansicht; Fett/Kursiv/Unterstreichen/Gross/Blocksatz/Aufzaehlung (Bild gegen pdftoppm geprueft).
- Doppelklick auf .DOK im Explorer (in explorer_datei_oeffnen() + "Bekannt:"-Hinweis eingetragen).

## Tasten (alle auch als Knopf, siehe UI_KONVENTION.md)
Strg+ N Neu, O Oeffnen, S Speichern, W Speichern unter, P PDF, Z Rueck, Y Wieder, X/C/V, A Alles, F Suchen, G Weiter, H Ersetzen, B Fett, I Kursiv, U Unterstr., T Gross, L Links, E Mitte, R Rechts, J Block, M Liste, Pos1/Ende Dokumentanfang/-ende.
Sonst: Pfeile, Pos1/Ende (Shift = markieren), Bild hoch/runter, Entf, Rueckschritt, Tab = 4 Leerzeichen, Esc hebt die Markierung auf.

## Grenzen (ehrlich)
- Nur ASCII (32-126): keine Umlaute im Dokument (die Systemschrift hat keine); Import aus .TXT wandelt ae/oe/ue/ss um.
- Dicktengleiche Schrift in zwei Groessen (normal, gross); keine Farben, Tabellen, Bilder, Kopf-/Fusszeilen, Seitenraender einstellen oder Zoom.
- Max. 300000 Zeichen; Layout wird bei jeder Aenderung komplett neu berechnet (bei sehr langen Dokumenten spuerbar langsamer, auf echter Hardware nicht gemessen).
- Zwischenablage nur innerhalb des Programms (kein Austausch mit anderen Programmen).
- Rueckgaengig-Speicher 4 MB je Richtung; ist er voll, geht der Verlauf verloren (Dokument bleibt korrekt).
- Kein Drucken direkt; PDF exportieren und anderswo drucken. PDF: max. 1500 Seiten, Zeichensatz Courier.
- Beim Speichern als .TXT geht die Formatierung verloren (Hinweis in der Statusleiste); .WPD-Import wird nur als neue .DOK gespeichert, das Original bleibt unveraendert.
- Nur in QEMU getestet (Eingaben per Testcode), nicht auf echter Hardware.

## WordPad neu (v0.3.3, 25.12.2026)

Code: `kernel/wordpad.c` (Oberflaeche), `kernel/wpdoc.c` (Dokument und Dateiformate, Test: `tools/wpdoc_test.c`).

- Bis 256 KB Zeichen und 10000 Absaetze; was nicht passt oder nicht uebernommen wird, wird gemeldet. Speichern fragt dann nach.
- Fett, Kursiv, Unterstrichen und Schriftgroesse 6 bis 96 pt, auch fuer markierten Text. Aufzaehlungen, Ausrichtung, Zeilenumbruch.
- Rueckgaengig, Zwischenablage, Suchen und Ersetzen.
- Formate: .WPD (Standard, neu `WPAD2`; `WPAD1` wird weiter gelesen), .RTF, .TXT. Eine aeltere Version zeigt bei WPAD2-Dateien die Steuerzeichen als Text.
- In QEMU geprueft, nicht auf echter Hardware. Drucken nur bis zur Vorschau.

## Drucken: Querformat und Vorschau (v0.3.3, 25.12.2026)

- PWG-Raster, Apple-URF und JPEG werden immer als hochkantes Blatt gesendet; bei Querformat dreht Win95OS den Inhalt selbst.
  Vorher ging ein quer liegendes Seitenbild an den Drucker (gemeldet: leeres Blatt aus Paint auf einem Brother).
- Die Vorschau im Druckdialog richtet sich nach Bildschirm und Fenstergroesse.
- Paint: Strg+P oeffnet den Druckdialog.
- Geprueft in QEMU mit nachgestelltem IPP-Drucker (PWG und JPEG), nicht mit echtem Drucker.

## Pfeiltasten im Editor und in Textfeldern (v0.3.3, 25.12.2026)

- Pfeile, Pos1, Ende und Entf kamen in eingebauten Fenstern nicht an (in wm_handle_key herausgefiltert). Jetzt gehen sie an den
  Editor und an jedes Fenster, dessen Textfeld die Eingabe hat. Damit geht auch der Verlauf (Pfeil hoch/runter) im Fenster "Ausfuehren".
- In QEMU im Editor und im Fenster "Ausfuehren" geprueft, nicht auf echter Hardware.
