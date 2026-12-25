# Papierkorb — Wiederherstellen & endgueltig Loeschen — Stand 03.10.2026

## Vorher (die Luecken)
- Wiederherstellen ging nur per Ausschneiden/Einfuegen in einen selbst gewaehlten Ordner (Ursprung unbekannt).
- Endgueltig loeschen einzeln/alles: nur ueber das normale "Loeschen" im Papierkorb, ohne Rueckfrage,
  ohne klare Beschriftung; kein "Papierkorb leeren", kein "Alles wiederherstellen".

## Jetzt (kernel/explorer.c, Wurzelordner C:\PAPIERKORB)
- Knopfleiste (2x2) unter der Pfadleiste: Wiederherstellen | Alle wiederherstellen | Endgueltig loeschen |
  Papierkorb leeren. "Wiederherstellen"/"Endgueltig" sind nur mit Markierung aktiv, die "Alle"-Knoepfe nur
  bei vorhandenen Eintraegen.
- Kontextmenue auf Eintrag: Oeffnen, Wiederherstellen, Endgueltig loeschen, Eigenschaften.
  Kontextmenue auf leerer Flaeche: Alles wiederherstellen, Papierkorb leeren, Aktualisieren.
- Ursprungspfad: beim Loeschen merkt sich C:\WIN95OS\SYSTEM\PAPIERKORB.DAT je Eintrag "Name|Originalpfad"
  (Textdatei, max. 64 KB). Fehlt der Ursprung (z.B. von Hand hineinkopiert) -> Wiederherstellung nach C:\.
  Fehlt der Ursprungsordner, wird er (samt Zwischenordnern) neu angelegt. Gibt es den Namen am Ziel schon,
  heisst die Wiederherstellung "Name(1).ext" usw. — nie ueberschreiben.
- Endgueltig loeschen / leeren: Rueckfrage ueber das vorhandene Warnsystem (Stufe 0 "Benutzer", dort mit
  "Nicht mehr nachfragen" abschaltbar). Danach Papierkorb-Klang. Index wird mitbereinigt.
- In Unterordnern des Papierkorbs bleibt alles wie bisher (normales Loeschen = endgueltig).
- Nicht angeschlossen: Entf-Taste im Explorer gab es nie (kein neuer Tastaturbefehl -> keine neue Knopf-Pflicht).

## Getestet (QEMU, temporaerer Selbsttest, danach entfernt)
Loeschen merkt Ursprung (Datei + Ordner), Wiederherstellen einzeln/alle, Namenskollision (B(1)/B(2)),
fehlender Ursprungsordner, endgueltig loeschen inkl. Indexbereinigung, synthetische Klicks auf die Knoepfe
("Wiederherstellen" stellt wieder her, "Papierkorb leeren" oeffnet die Rueckfrage), Screenshot der Leiste und
der Rueckfrage. NICHT getestet: echte Mausklicks per QEMU-Monitor (Zeiger reagierte in der Testumgebung nicht).
