# Datei-Download im Browser — 25.10.2026
- Erkennung (dl.c, Pruefer in http.c): Content-Disposition "attachment" oder ein Inhaltstyp, den der Browser nicht selbst zeigt (octet-stream, Archive, ISO ...). Dann Dialog "Speichern unter" (Vorschlag aus Kopf/Adresse), Download in eigenem Task (Seite bleibt bedienbar), Fortschritt in der Statuszeile, "Abbrechen" daneben.
- Streaming direkt auf die Platte (256-KB-Puffer), 64-Bit-Laengen, keine Gesamtzeitgrenze. Ab 2 GB (2^31 Byte) Teile NAME.001, NAME.002 ... (bei unbekannter Laenge wird die erste Datei nachtraeglich zu NAME.001). Zusammensetzen: Teile in Reihenfolge hintereinanderhaengen.
- Verbindungsabbruch: Fortsetzen per Range (bis 8 Versuche ohne Fortschritt). Platzpruefung vor dem Start. Fehlschlag/Abbruch entfernt die Teile.
- Geprueft: Host-Test der Logik (inkl. 5 GB, 2-GB-Grenze); QEMU: 30 MB mit 10-MB-Teilen, Server-Abbruch bei 10 MB + Fortsetzen, Pruefsumme der zusammengesetzten Teile stimmt; Platzmangel-Meldung.
- NICHT bestaetigt: "Abbrechen"-Klick (im Emulator-Test ohne Wirkung gesehen, Ursache offen); HTTPS-Downloads; echte >2-GB-Dateien. Der Download holt die Adresse ein zweites Mal (erst Seite-Pruefung, dann Streaming).
