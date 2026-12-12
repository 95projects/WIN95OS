# PDF-Betrachter (`userprog/pdf.c`, `userlib/pdf_*.h`)

Eigener, vollstaendig selbst geschriebener PDF-Betrachter als ELF-Programm
`C:\Programme\PDF.ELF`. Doppelklick auf eine `.PDF`-Datei im Explorer startet
ihn (Explorer-Kette + "Bekannt:"-Hinweis ergaenzt).

## Umfang
- **Dokument**: klassische xref-Tabellen, xref-Streams, Object-Streams, Reparatur
  bei defekter xref (Scan), Linearized, inkrementelle Updates, Seitenbaum mit Vererbung.
- **Verschluesselung**: RC4-40/128, AES-128/256 (R2-R6), **Benutzerpasswort**
  (leeres Passwort automatisch, sonst Eingabedialog).
- **Schriften**: TrueType (glyf, Composite, cmap 0/4/6/12), CFF/Type1C/OpenType-CFF
  (Type2-Charstrings, Subrs), Type1 (eexec, Charstrings, Seac), Type3 (Glyph-Streams),
  CID-Fonts (Identity-H/V, eingebettete CMaps, CIDToGIDMap), Standard-14 mit
  eingebautem Ersatz. Nicht eingebettete Fonts: Ersatzschrift.
- **Bilder**: JPEG (baseline + progressiv, CMYK/Adobe), Flate/LZW/RunLength/ASCII85/ASCIIHex,
  PNG-/TIFF-Predictor, **CCITT G3/G4**, **JBIG2** (Generic, Symbol-Dict + Text, Refinement,
  Halftone, Globals), Maske/SMask/ColorKey/Stencil, Indexed, ICCBased (nach Alternate).
- **Grafik**: Pfade, Clipping, Strichstile, Transparenz (ca/CA, SMask, Blend normal),
  Shadings Typ 1-7, Tiling-Patterns, Form-XObjects, Annotationen (Appearance Streams).
- **Bedienung**: Seitenwechsel, Zoom (+/-/Breite/Seite/100 %), Drehen, Scrollen,
  Suche (seitenuebergreifend, Markierung), Gliederung, Links (intern anspringbar, Zurueck),
  Info-Dialog, BMP-Export der Seite, Invers. Jede Taste hat einen Knopf (leiste.h).

## Verifiziert
- Host: gegen pdfium/poppler-Ausgaben verglichen; JBIG2 mit eigenem Encoder
  (Generic Templ. 0-3 +/- TPGDON, eigene AT, Symbol/Text in allen 4 Ecken, transponiert,
  Strips, Refinement, REFAGG-1, TPGRON, Halftone, MMR-Generic) -> 0 abweichende Pixel zu pdfium.
- Fuzzing (ASAN/UBSAN) fuer JBIG2-Dekoder: zwei Integer-Ueberlaeufe gefunden und behoben,
  danach ca. 360 Laeufe ohne Befund.
- QEMU-GUI: Oeffnen-Dialog, mehrere Test-PDFs (Text, Bilder, Passwort, abgeschnitten,
  Suche, JBIG2 Symbol-Text) rendern und bedienbar.

## Gefundene und behobene Fehler (relevant fuer Betrieb)
- ELF-Image muss in 0x400000-0x5FFFFF passen (privater Seitentabellenbereich). Makefile-
  Pruefung bricht den Build sonst ab.
- Syscall-Wrapper deklarierte r9 nicht als zerstoert (nur unter -O2 sichtbar) -> jetzt
  ueber Register-Variablen mit r9/rcx/r11-Clobber (betrifft alle Programme).
- 64-KB-Userstack: Rekursionswaechter (`PDF_STACK_KNAPP`), kleine Parser-Frames.

## NICHT unterstuetzt / Grenzen
- **JPEG2000 (JPXDecode)**: grauer Platzhalter, Warnung wird angezeigt.
- **JBIG2**: kein Huffman (Symbol-Dict/Text), keine eigenen Huffman-Tabellen, kein MMR in
  Halftone/Dict, keine 12-AT-Pixel-Erweiterung; REFAGG mit mehr als 1 Instanz nur
  nach Spezifikation implementiert, nur gegen selbst erzeugte Streams geprueft.
- Keine vordefinierten CJK-CMaps (nur eingebettete); Eigentuemer-Passwort wird nicht benutzt.
- CCITT max. 16384 Spalten. Dokumente > ca. 92 MB Arbeitsspeicher werden abgelehnt.
- URIs werden nur angezeigt, nicht geoeffnet. Keine Formularfelder-Bearbeitung, keine
  JavaScript, keine Mehrfach-Blendmodi ausser Normal.
- **Nicht auf echter Hardware getestet** - nur QEMU (TCG) und Host-Testwerkzeuge.
- Bekannte harmlose Compiler-Warnungen im Build.
