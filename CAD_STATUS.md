# 3D-CAD (CAD.ELF) — Stand

## Stufe 1 (fertig, QEMU-getestet)
- Software-Rasterisierer (Z-Puffer, Flat-Shading, Kanten mit Tiefentest, Drahtmodell),
  Orbit-Kamera (perspektivisch/orthogonal), Ansichten Vorne/Rechts/Oben,
  Objektauswahl ueber Id-Puffer, Primitive Quader/Zylinder/Kugel/Kegel,
  Verschieben/Drehen/Groesse per Taste (+/-) oder Maus-Ziehen auf der Grundflaeche.
- Kernel-Bausteine: SYS_GFX_BLIT (117) und SYS_ALLOC (150, genullte Seiten ab 512 GB
  virtuell, Frames >= 16 MB, mit dem Adressraum beim Beenden freigegeben).

## Stufe 2 (fertig, QEMU-getestet; Hardware ungeprueft)
- Boolesche Operationen (Vereinigung, Differenz, Schnitt) per BSP-CSG in double
  (userlib/cadcsg.h). Ergebnis: eigenes Netz (Ecken verschweisst, T-Verbindungen
  repariert, Merkmalskanten ab ca. 22 Grad, Ohrenschnitt-Dreiecke).
  Ergebnisse sind normale Objekte: Verschieben/Drehen/Groesse/weitere Operationen gehen.
- Extrusion aus 2D-Skizzen (beliebig, auch konkav, bis 64 Punkte, Selbstschnitt wird
  abgewiesen), Vorschau mit Hoehe per +/-, auch nach unten (negative Hoehe).
- Rueckgaengig (16 Schritte) fuer Einfuegen, Loeschen, Werkzeug, Farbe, Operationen.
- Speicher: 8 MB Netz-Arena (dauerhaft) + 24 MB Arbeitsspeicher fuer CSG (bei Bedarf).
  Ueberlauf -> Operation abgebrochen, Szene bleibt unveraendert.

### Bekannte Grenzen (bewusst, ehrlich)
- CSG rechnet mit fester Toleranz 1e-5. Koerper, deren Flaechen exakt tangential
  aufeinander liegen (z. B. Zylinder genau so breit wie der Quader), ergeben
  entartete Reste — das ist ein Grundproblem von BSP-CSG ohne exakte Arithmetik.
- Skizzen liegen auf der Ebene z = 0 (danach mit Verschieben/Drehen platzieren).
- Mausbedienung (Klicks in Skizze, Ziehen) in QEMU nicht automatisierbar -> nur Tasten getestet.
- Netzspeicher wird nicht wiederverwendet (geloeschte Netze bleiben bis zum Beenden liegen).

## Stufe 3 (fertig, QEMU-getestet; Hardware ungeprueft)
- Zahleneingabe (T): Position/Drehung/Groesse des gewaehlten Objekts absolut; mit Achse X/Y/Z
  eine Zahl fuer diese Achse, mit U bis drei Zahlen (eine Zahl = alle Achsen). In der Skizze:
  T = Punkt (x y) bzw. Hoehe.
- Raster-Fang (5 an/aus) fuer Maus-Ziehen und Skizze; Schrittweite (N) 0.1 .. 5,
  Winkelschritt (I) 1/5/15/45/90 Grad.
- Bemassung (O an/aus): Ausdehnung des gewaehlten Objekts (Umgebungsbox in Weltachsen) mit
  Masslinien und Zahlen; in der Skizze Laengen der Strecken und der Gummiband-Strecke.
  Im Panel: Abstand der Mitten A-B, wenn A gemerkt und B gewaehlt ist.
- Ansichten direkt: 6 Persp, 7 Vorne, 8 Rechts, 9 Oben (V schaltet weiter). Hilfe: ? wechselt Seite.
- Grenze: Die Bemassung zeigt die Box in Weltachsen — bei gedrehten Objekten ist das die
  umschliessende Box, nicht die Kantenlaenge des Objekts.

## Stufe 4 (fertig, QEMU-getestet; Hardware ungeprueft)
- Datei-Menue (Taste 0): S speichern, O oeffnen, T STL-Export, B OBJ-Export, N neue Szene
  (mit Q rueckgaengig), A schaltet den Export zwischen "alle Objekte" und "nur gewaehltes".
  Dateien liegen in C:\WIN95OS\CAD\NAME.CAD / .STL / .OBJ (Name bis 12 Zeichen: A-Z, 0-9, _ -).
- .CAD: eigenes Binaerformat (Aufbau im Kopfkommentar von cad.c, Block "Dateien"): Objekte,
  eigene Netze, Kamera. Beim Oeffnen wird alles geprueft (Magic, Versionen, Zaehler, Indizes);
  eine kaputte Datei aendert die Szene nicht.
- STL (binaer) und OBJ (Text): Weltkoordinaten, Z oben, Einheit = Szeneneinheit.
  Geprueft: STL-Dreieckszahl stimmt mit der Dateilaenge, das aus dem STL berechnete Volumen
  (Quader minus Kugelhaelfte) passt, die Flaechen sind nach aussen orientiert.
- Neuer Syscall SYS_UNLINK (15) / file_delete(): noetig zum Ueberschreiben (Schreiben kuerzt
  Dateien nicht). Er loescht Dateien und leere Verzeichnisse.
- Grenzen: Dateien bis 20 MB; OBJ ohne Normalen/Materialien; Netzspeicher geoeffneter Dateien
  wird erst beim Beenden frei; kein Dateiauswahl-Dialog (Name wird getippt).

## Geplant
- (nichts offen aus dem urspruenglichen CAD-Plan)

## Knoepfe
Werkzeugleiste oben (bis 4 Zeilen), wechselt mit dem Modus; alle Tasten auch als Knoepfe, Zahlen- und Dateinameneingabe per Ziffern-/Buchstabenfeld. Siehe UI_KONVENTION.md. Nur in QEMU getestet (Klicks per Testcode).
