# Schnellstartleiste (Quick Launch) — wie Windows 98 / 95 mit Desktop-Update

Kleine 16x16-Symbole in der Taskleiste, rechts neben dem Start-Knopf, mit Griff-Linien davor und dahinter. Ein einfacher Klick startet. Kein Anheften und keine Gruppierung wie bei neueren Windows-Versionen.

## Bedienung
- Rechtsklick auf die Taskleiste: "Schnellstartprogramm hinzufuegen" (Auswahlfenster: eingebaute Programme, .ELF aus \Programme, installierte Programme, "Desktop anzeigen"), "Schnellstart ausblenden/einblenden".
- Rechtsklick auf ein Symbol: Name (grau), Oeffnen, Entfernen (die Programmdatei bleibt).
- "Desktop anzeigen": minimiert alle Fenster; nochmal klicken stellt die so minimierten wieder her.
- Vorgabe: Explorer, Browser, Desktop anzeigen. Bis 12 Eintraege.
- Pro Benutzerprofil gespeichert: SCHNELL.DAT (profil.c). Profil ohne Datei = Vorgabe.
- Englisch: alle neuen Texte stehen in sprache_tab.c.

## Bewusst nicht enthalten
- Kein Ziehen (Drag & Drop) aus Desktop/Startmenue, kein Umordnen per Maus (Hinzufuegen laeuft ueber das Taskleisten-Menue).
- Kein Tooltip beim Daruberfahren; der Name steht im Rechtsklick-Menue.
- Keine eigenen Symbole je .ELF: allgemeines Fenstersymbol, Titelleistenfarbe nach Name.
- Nur gebaut und in QEMU gebootet; Zeichnen, Klicks und Menues in der echten Oberflaeche ungetestet.

## Linux-/Windows-Programme, Desktop-Verknuepfungen (Nov 2026)
- Pakete mit Laufzeit Linux oder Windows stehen wie alle installierten Programme in der Auswahl (Schnellstart und Neue Verknuepfung, mit Zusatz "(Ix64)") und im Startmenue unter Installierte Programme.
- Lose Dateien: Explorer, Rechtsklick auf eine .ELF- oder .EXE-Datei (egal in welchem Ordner): "Zum Schnellstart hinzufuegen" und "Verknuepfung auf dem Desktop". Start wie beim Doppelklick (Linux-/Windows-Schicht wird am Dateikopf erkannt).
- \Programme: .EXE-Dateien erscheinen jetzt auch in Startmenue > Portable Programme und in der Auswahl.
- Entfernen oder Ausblenden: die Leiste bleibt im Profil (SCHNELL.DAT) mit Reihenfolge; Einblenden stellt sie wie zuletzt her. "Entfernen" nimmt nur das eine Symbol heraus.
- Bewusst nicht in "Installierte Programme": lose Dateien sind nicht installiert; die Liste bleibt ehrlich auf Pakete beschraenkt.
