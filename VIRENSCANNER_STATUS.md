# Virenscanner — Systemsteuerung > "Win95OS Sicherheit" (Stand 08.10.2026)

## Was er ist (und was nicht)
Ein **Musterabgleich**: Dateiinhalte werden mit einer Liste bekannter Muster verglichen. Eingebaut sind der EICAR-Testsatz (die weltweit uebliche, harmlose Testdatei fuer Virenscanner), der GTUBE-Spam-Testsatz
(harmlos, passt zum E-Mail-Programm) und zwoelf "Verdaechtig:"-Textmuster (siehe unten). Alles andere steht in
`C:\WIN95OS\VIRENSIG.TXT` und gehoert dem Nutzer.
**Kein Treffer heisst nicht "sicher"**, nur: keines der bekannten Muster kommt vor. Er erkennt kein Verhalten
und keine unbekannte Schadsoftware, und das steht auch im Fenster.

## Grundsaetze (wie ueberall im Projekt)
- "Der Nutzer hat das letzte Wort, immer": nichts passiert von selbst. Treffer werden angezeigt und sind
  **ankreuzbar** (wie bei ScanDisk). Quarantaene und Loeschen nur fuer angekreuzte Treffer, auf Knopfdruck.
- Das System empfiehlt nichts, es sagt nur, was passiert: unter der Liste steht, was jeder Knopf tut.
- Loeschen fragt vorher und sagt offen: endgueltig, nicht im Papierkorb, nicht rueckholbar. Abbrechen ist gleichwertig.

## Bedienung
Fenster "Win95OS Sicherheit": Ordner eintragen (Vorgabe `C:\`), "Jetzt scannen" (oder Eingabetaste im Feld),
"Abbrechen" waehrend des Laufs. Der Scan laeuft in kurzen Zeitscheiben aus dem Hauptloop
(`programm_virenscan_tick`), der Desktop bleibt bedienbar. Menue "Scan" hat dieselben Punkte.
- **Angehakte in Quarantaene**: Datei wird nach `C:\QUARANTAENE\Qnnnn.QUA` verschoben (erst kopieren, Groesse pruefen,
  Index schreiben, dann Original entfernen — bricht etwas ab, bleibt das Original). Herkunft steht in `INDEX.TXT`.
- **Quarantaene anzeigen** / **Angehakte zurueckholen**: legt die Datei an den alten Ort; liegt dort schon etwas, wird
  nichts ueberschrieben (Meldung).
- **Angehakte loeschen**: nach Rueckfrage, endgueltig.
- Der Ordner `C:\QUARANTAENE` wird beim Scan nicht geprueft. Nicht lesbare Dateien/Ordner und uebersprungene Ordner
  (Tiefengrenze) werden gezaehlt und angezeigt, nicht verschwiegen.

## Format von VIRENSIG.TXT
Textdatei, eine Zeile je Eintrag, `#` beginnt einen Kommentar:
```
Name  muster  4D5A9000...        Bytefolge in Hex (bis 48 Byte), Treffer wenn sie irgendwo vorkommt
Name  datei   <Groesse> <CRC32>  ganze Datei: Groesse in Byte (dezimal) und CRC-32 (hex)
```
Unlesbare Zeilen werden uebersprungen und im Fenster gezaehlt ("n Zeilen unlesbar").
CRC-32 ist kein kryptografischer Hash (absichtlich kein SHA: Erkennung von Bekanntem, kein Beweis).

## Technik
- `kernel/virenscan.c/.h`: Engine (Muster laden, Scan als Zustandsautomat mit 32-KB-Bloecken und Ueberlapp fuer
  Treffer ueber Blockgrenzen, Quarantaene). `programme.c`: Applet. CRC aus `boot/pruefsumme.h`.
- Der EICAR-Satz liegt im Kernel XOR-verschluesselt, damit der Kernel selbst keinen Treffer ausloest.
- Grenzen: 64 Treffer gelistet (weitere werden gezaehlt), 64 Dateien in der Quarantaene, 128 Muster, Ordner-Stapel 96.

## Getestet (QEMU)
Testbaum mit EICAR-Dateien (eine mit dem Satz ueber die 32768-Byte-Grenze), Bytefolge-Muster, CRC-Muster, harmloser
Datei und kaputten Zeilen in VIRENSIG.TXT: 44 Dateien, genau die 4 erwarteten Treffer, kein Treffer im Kernel.
Quarantaene -> Anzeige -> Zurueckholen: Datei danach byte-identisch, Index und Ordner sauber. Systemsteuerung zeigt
das Applet. **Nicht getestet:** Loeschen mit Rueckfrage, Mausbedienung der Haekchen/Knoepfe (QEMU nimmt Klicks
unzuverlaessig an), echte Hardware, grosse Datentraeger (Dauer).

## Nicht enthalten
Kein Echtzeitschutz, kein automatischer Scan, keine Explorer-Integration (Rechtsklick "pruefen"), keine Updates der
Musterliste. Das waeren eigene Schritte.

## Eingebaute Muster (Oktober 2026)
Zusaetzlich zu EICAR, alle im Kernel XOR-verschluesselt (damit der Kernel selbst keinen Treffer ausloest):
- GTUBE-Spam-Testsatz (harmlos).
- "Verdaechtig:" bash-Reverse-Shell, netcat-Shell (sh/bash), Forkbombe, `rm -rf --no-preserve-root /`,
  PowerShell-Downloader (`Net.WebClient).DownloadString(`), versteckter PowerShell-Start (`-WindowStyle Hidden -EncodedCommand`,
  `-NoP -W Hidden -Enc`), Mimikatz (`sekurlsa::logonpasswords`, `Invoke-Mimikatz`), PHP-Webshell (`@eval($_POST[`,
  `eval(base64_decode($_`).
Ehrlich zur Aussagekraft: Das sind Textmuster aus Skripten, keine Signaturen konkreter Schadprogramme. Sie koennen auch in
harmlosen Dateien stehen (Dokumentation, Sicherheitswerkzeuge, Lehrmaterial). Ein Treffer ist ein Hinweis, kein Urteil;
nichts wird automatisch veraendert. Die Muster sind exakte Bytefolgen (Gross-/Kleinschreibung zaehlt), erkennen also
Abwandlungen nicht. Nicht erkannt werden Muster in komprimierten Dateien (ZIP usw.). Weitere Muster: `C:\WIN95OS\VIRENSIG.TXT`.
Ungetestet: der Scan selbst mit den neuen Mustern (nur Build und Klartext-Pruefung des Kernels).

## ELF-Pruefung (Programme)
Der Scanner las .ELF-Dateien schon vorher (Muster gelten fuer jede Datei). Neu: fuer Dateien mit ELF-Kennung (ELF64, x86-64,
ausfuehrbar) zusaetzlich, in `virenscan.c`:
* Aufbau: Programmkopf ungueltig, Datei abgeschnitten (Segment reicht ueber das Dateiende / filesz > memsz), Segment ausserhalb des
  Benutzerbereichs (unter 0x1000 oder ueber 0x00007FFFFFFFFFFF), Segment gleichzeitig schreibbar und ausfuehrbar, Einstiegspunkt nicht in einem
  ausfuehrbaren Segment. Name im Treffer z.B. "ELF: Segment schreibbar+Code".
* Verweise: Programmtext nennt eine geschuetzte Systemdatei (SYSTEM.DAT, KERNEL.BIN/.SUM, BOOTX64.EFI/.SUM, BOOTMGR.EFI/.SUM, VIRENSIG.TXT) oder den
  Quarantaene-Ordner (Gross-/Kleinschreibung egal). Name: "ELF nennt <Datei>". Ein Verweis hat Vorrang vor einem Aufbau-Befund; ein Muster-Treffer vor beiden.
* KERNEL.BIN (selbst ein ELF) wird so nicht geprueft.
Grenzen, ehrlich: das sind Hinweise, kein Beweis - ein Programm darf legitim Dateien anfassen, und selbst gebaute Programme koennen z.B. einen
RWX-Abschnitt haben. Ein Programm, das den Dateinamen zur Laufzeit zusammensetzt, wird nicht erkannt. Es gibt KEINE Auswertung der Systemaufrufe (der
Aufrufer-Code ist im Maschinencode nicht verlaesslich zuzuordnen) und keine Verhaltensanalyse.
Geprueft: alle 33 mitgelieferten Programme ohne Treffer; selbst veraenderte Kopien (RWX, abgeschnitten, Einstieg verschoben, Kernel-Adresse, Dateiname im Text)
werden erkannt (Test auf dem Entwicklungsrechner mit herausgeloester Pruefroutine). Die Scanner-Oberflaeche im laufenden OS ist nicht angesehen.
