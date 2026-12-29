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
  Dateien liegen in C:\BENUTZER\<Name>\EIGENE\NAME.CAD / .STL / .OBJ (Name bis 12 Zeichen: A-Z, 0-9, _ -).
  Aeltere Dateien unter C:\WIN95OS\CAD findet CAD.ELF beim Oeffnen weiterhin; gespeichert wird in EIGENE.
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

## CAD Werkstatt (CADWERKSTATT.PKG, ab v0.3.5)

Eigenes Paketprogramm neben `CAD.ELF`. Kern: `userlib/werkkern.h`, Oberfläche: `userprog/cadwerkstatt.c`, Test am Entwicklungsrechner:
`gcc -O2 -w -Iuserlib -Ikernel -o cad_test tools/cad_test.c -lm && ./cad_test`

**Kann:** Verlauf mit änderbaren Merkmalen (Rechteck, Kreis, Vieleck, Freiform, Drehteil), Dazu / Abziehen / Schnitt, drei Ebenen, bemaßte Skizze,
runde oder gefaste Skizzenecken, Rundung/Fase an Ober- und Unterkante einer Extrusion, Reihen- und Kreismuster, drei Werkstoffe mit Gewicht,
Zeichnung (Vorne, Oben, Links, Iso) als Druck oder BMP, STL, Rückgängig/Wiederholen, Doppelklick auf `.CWS`.

**Körperkanten:** „Kante runden“ (Taste 6), dann eine scharfe Kante anklicken: gerade Kanten, Kreise und tangential durchlaufende Kantenzüge,
außen wie innen. Maß und Art (rund/Fase) bleiben änderbar. Die Kante wird über Lage und Richtung wiedergefunden; ändert sich das Teil so stark,
dass sie nicht mehr da ist, steht „Kante nicht gefunden“ beim Merkmal.

**Import (Taste 7):** STL (binär und ASCII), Szenen aus `CAD.ELF` (`.CAD`, Zahlen als Millimeter gelesen), eigene Teile (`.CWS`). Das Netz wird
mit dem Körper verrechnet (Dazu / Abziehen / Schnitt). Offene Netze werden gemeldet.

**Baugruppen (Taste 8):** eingefügte Teile bleiben eigenständig („Eigenes Teil“), mit eigener Farbe, verschiebbar, um drei Achsen drehbar,
skalierbar. Gewicht und STL umfassen alle Teile. Die Teile sind Kopien in der `.CWS`-Datei.

**Grenzen:** keine Kugelecken (treffen sich Rundungen in einer Ecke, entsteht eine Gehrung); Kanten eigenständiger Teile lassen sich nicht runden;
in Baugruppen keine Verknüpfungen, keine Kollisionsprüfung, ein Werkstoff für alles, keine Verbindung zur Ursprungsdatei, Überschneidungen
zählen beim Rauminhalt doppelt. Höchstens 48 Merkmale, 20000 Dreiecke je Körper oder Netz. Die Schrift der Zeichnung ist in der Vorschau
im Fenster klein. Nicht auf echter Hardware geprüft.

**Geändert in `userlib/cadcsg.h` (wirkt auch auf `CAD.ELF`):** bessere Wahl der Trennebenen und ein Fehler beim Zerlegen L-förmiger Flächen behoben.
Vergleich am Rechner mit 120 zufälligen Quader/Zylinder-Verknüpfungen: Rauminhalt alt und neu gleich; Netze mit offenen Kanten alt 110, neu 10.
In `CAD.ELF` selbst nicht durchgeklickt.

