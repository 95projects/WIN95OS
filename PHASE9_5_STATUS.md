# Win95OS — Phase 9.5: Produktivität

**Stand:** Adressbuch, Kalender, WordPad UND Drucker fertig
implementiert — Phase 9.5 damit vollständig abgeschlossen. Laptop-
Unterstützung war schon vor dieser Phase vollständig vorhanden
(PS/2-Touchpad, USB/I2C-Touchpad, Akkustand, Deckelschalter — siehe
TOUCHPAD_STATUS.md/HID_TOUCHPAD_STATUS.md).

Siehe Anhang (uploaded) `PHASE9.5_PLAN.md` für den ursprünglichen
Plan mit allen offenen Punkten.

---

## Adressbuch

Eingebautes Programm (kein eigenständiges ELF), in `kernel/programme.c`
nach dem gleichen Muster wie die anderen Zubehör-Programme (Rechner,
Editor). Erreichbar über Start → Zubehör → Adressbuch.

- Kontaktfelder: Name (Pflicht), Adresse, Telefon, E-Mail (alle drei
  optional) — genau wie im Plan vorgesehen, auch ohne funktionierendes
  E-Mail-Programm sinnvoll.
- Liste sortiert nach Name (Bubble-Sort nach jedem Speichern — bei
  max. 64 Kontakten ausreichend schnell).
- Textfilter-Suche über alle vier Felder gleichzeitig (`strstr`,
  case-sensitiv — bewusste, dokumentierte Vereinfachung, kein
  Gross-/Kleinschreibungs-Hilfsbaustein im Projekt vorhanden).
- Neu/Bearbeiten/Löschen, Löschen mit Bestätigungsschritt (Muster wie
  beim Benutzer-Applet).
- Speicherung: `C:\BENUTZER\<Name>\KONTAKTE.DAT`, eine Zeile pro
  Kontakt, Felder mit `|` getrennt. Jede Änderung wird sofort
  geschrieben (kein separates "OK" nötig, wie bei Notepad) — es gibt
  also keinen Zustand, der bei einem Absturz oder Schliessen verloren
  gehen könnte.
- "Niemand angemeldet" zeigt einen ehrlichen Hinweis statt eines
  leeren/kaputten Fensters (Design-Regel 5).

## Kalender

Ebenfalls eingebaut, erreichbar über Start → Zubehör → Kalender.

- Monatsansicht mit Wochenraster (Montag-Start, deutschsprachig
  üblich), Vor-/Zurück-Navigation, "Heute"-Knopf.
- Tage mit Terminen bekommen eine kleine rote Markierung; der
  heutige Tag einen dunkelblauen Rahmen (bewusst kein Vollton-
  Hintergrund — schwarze Schrift auf dunklem Grund wäre unleserlich
  geworden, das Widget-Set kennt keine weisse Textvariante).
- Klick auf einen Tag öffnet die Tagesansicht: Liste der Termine
  (nach Uhrzeit sortiert, "Ganztägig"-Termine zuerst), Neu/Bearbeiten/
  Löschen.
- Termin: Uhrzeit (HH:MM, validiert, leer = ganztägig), Titel
  (Pflicht), Notiz (optional).
- **Start-Hinweis wie im Plan gefordert**: keine Popup-Dialogbox,
  sondern eine einzelne, dezente Textzeile ("X Termine heute.") direkt
  in der Monatsansicht — informiert, ohne den Weg zu versperren
  ("Der Nutzer hat das letzte Wort — immer").
- Speicherung: `C:\BENUTZER\<Name>\TERMINE.DAT`, eine Zeile pro
  Termin ("JJJJ-MM-TT|HH:MM|Titel|Notiz"), gleiche Sofort-Speicher-
  Philosophie wie beim Adressbuch.
- Datumsberechnung (Wochentag, Schaltjahre, Tage pro Monat) komplett
  selbst geschrieben (Sakamoto-Algorithmus für den Wochentag), keine
  Fremdbibliothek nötig.

## WordPad

Ebenfalls eingebaut, erreichbar über Start → Zubehör → WordPad.
Eigenes Dateiformat (`*.WPD`) statt RTF — ausdrückliche Entscheidung
("Ja, eigenes Format").

**Vorgeschichte — Schriftproblem entdeckt und mit dem Nutzer geklärt:**
Vor Beginn stellte sich heraus, dass das Projekt nur einen einzigen
echten Bitmap-Zeichensatz besitzt (8x16, `font.c`) — ohne Fett/
Kursiv/zweite Größe wäre WordPads Kernanforderung (Fett, Kursiv,
Schriftgröße) nicht ehrlich umsetzbar gewesen (dasselbe, bisher
ungelöste Problem steht auch im Phase-10-Browser-Plan). Statt das
still zu vereinfachen, wurden dem Nutzer die echten Alternativen
vorgelegt; er hat sich für den aufwendigeren, saubereren Weg
entschieden:
- Fett/Kursiv werden aus der vorhandenen Bitmap **synthetisiert**
  (Fett: Dilation — jede Zeile mit sich selbst um 1 Bit verschoben
  verodert; Kursiv: Zeilen-Scherung — obere Zeilen staerker nach
  rechts verschoben als untere) statt grob hochskaliert. Das ist
  dieselbe Technik ("Faux Bold"/"Oblique"), die auch reale
  Schriftsysteme nutzen, wenn ein Schriftschnitt fehlt.
- Eine echte zweite Schriftgröße ("Gross", 16x24 Pixel) wurde eigens
  aus DejaVu Sans Mono gerastert (`kernel/font_gross.c`/`.h`) statt
  die 8x16-Schrift grob zu vergrößern.
- Beide Techniken wurden vor dem Einbau visuell gegen die echten
  Projekt-Zeichensätze geprüft (Vorschaubilder mit Normal/Fett/
  Kursiv/beides sowie der neuen Gross-Schrift) — sauber lesbar in
  allen Kombinationen.

**Funktionsumfang:**
- Werkzeugleiste mit Fett/Kursiv/Gross (Häkchen) und Links/Mitte/
  Rechts (Auswahlpunkte). Wie bei Notepad gibt es keine Cursor-
  Bewegung und keine Textauswahl in der Mitte des Texts (nur
  Anhängen am Ende/Backspace) — Formatierung wirkt daher auf neu
  getippten Text ab der aktuellen Position, nicht rückwirkend.
  Ausrichtung gilt für den Absatz, in dem gerade getippt wird, kann
  aber jederzeit während des Tippens umgeschaltet werden.
- Jede Bildschirmzeile entspricht einem Absatz (kein automatischer
  Wortumbruch — bei gemischten Zeichenbreiten durch Fett/Kursiv/
  Gross wäre reiner Spaltenumbruch wie bei Notepad nicht mehr
  sinnvoll möglich); zu lange Absätze werden am rechten Rand
  abgeschnitten. Bewusste, dokumentierte Vereinfachung.
- Eigenes Dateiformat: Kennungszeile `WPAD1`, danach eine Zeile pro
  Absatz (`L`/`M`/`R` + `:` + Text mit eingestreuten Marken `~F~`/
  `~K~`/`~G~` zum Umschalten von Fett/Kursiv/Gross). Formatierung
  wird nicht über Absatzgrenzen hinweg übernommen (jeder Absatz
  startet unformatiert).
- Speichern/Öffnen/Speichern unter/Neu über Dialoge (wie Notepad),
  eigene Ungespeichert-Abfrage (Ja/Nein/Abbrechen) — bewusst als
  eigene Kopie von Notepads Muster statt Verallgemeinerung (siehe
  Code-Kommentar; mit jetzt zwei Konsumenten wäre eine
  Verallgemeinerung überlegenswert, aber nicht ohne Not an
  getestetem Notepad-Code geändert).

## Drucker

Nutzer wollte ausdrücklich einen ECHTEN Treiber statt nur eines
virtuellen — Rückfrage ergab zwei grundverschiedene Wege mit
unterschiedlicher Hardware-Abdeckung, beide wurden gebaut:

**Netzwerk-Treiber (IPP/AirPrint), `kernel/drucker_ipp.c`/`.h`:**
- Grund für diesen Weg: praktisch jeder Drucker der letzten ~10-15
  Jahre unterstützt "IPP Everywhere"/AirPrint — einen offenen,
  treiberlosen Standard. Das ist der Weg, der auf den MEISTEN echten
  Druckern tatsächlich funktioniert (der klassische USB-Kabel-Weg
  funktioniert nur bei PCL/PostScript-fähigen Geräten, siehe unten).
- Baut auf dem vorhandenen HTTP-Client (`http.c`) auf — IPP ist
  eine HTTP-POST-Anfrage mit Content-Type `application/ipp` und
  einem binär kodierten Anfragekörper (RFC 8010/8011), hier von Hand
  kodiert (Print-Job-Operation, operation-attributes-Gruppe mit
  attributes-charset/attributes-natural-language/printer-uri/
  requesting-user-name/job-name/document-format, end-of-attributes-
  tag, danach das Dokument als Rohbytes).
- Da IPP-Everywhere-Drucker rohen Text i.d.R. nicht akzeptieren
  (nur PDF/JPEG/PWG-Raster), wurde dafür ein minimaler,
  eigenständiger PDF-Erzeuger gebaut (`kernel/pdf_schreiben.c`/`.h`):
  Klartext (Notepad/WordPad-Puffer) → gültiges PDF mit Courier-
  Schrift, automatischem Seitenumbruch (60 Zeilen/Seite, bis zu 400
  Zeilen/~7 Seiten), korrekt aufgebauter xref-Tabelle. Kein echtes
  Layout (keine WordPad-Formatierung, siehe unten).
- Konfiguration (Drucker-IP/Port/Pfad) im neuen Systemsteuerung-
  Applet "Drucker" — Textfelder + "Speichern"/"Testseite drucken",
  Speicherung unter `C:\WIN95OS\SYSTEM\DRUCKER.DAT` im vorhandenen
  SCHLUESSEL=WERT-Format (config.h), da ein Drucker eine
  Maschinen- statt Benutzer-Einstellung ist.
- Kein automatisches Auffinden (kein mDNS/Bonjour) — die IP wird von
  Hand eingetragen (bewusste, dokumentierte Vereinfachung).

**USB-Treiber (PCL/PostScript), `kernel/drucker_usb.c`/`.h`:**
- Ergänzender zweiter Weg für direkt am Kabel angeschlossene Drucker.
  Erkennt USB-Druckerklasse (Interface-Klasse 0x07, Subklasse 0x01,
  Protokoll 0x01/0x02) in `usb.c` und sendet Aufträge roh über den
  Bulk-OUT-Endpunkt — dasselbe Bulk-Transfer-Muster wie
  `usb_msc.c` (das auf echter Hardware bereits bestätigt funktioniert),
  nur ohne SCSI-Befehlssatz darüber (ein Druckauftrag ist ein reiner
  Byte-Strom, kein Kommando/Antwort-Protokoll).
- **Ehrliche Einschränkung, ausführlich im Code dokumentiert:**
  funktioniert nur bei Druckern, die PCL oder PostScript sprechen
  (praktisch nur ältere/Business-Laserdrucker) — die meisten
  Tintenstrahldrucker der letzten ~15 Jahre sprechen nur
  unveröffentlichte, proprietäre Rasterprotokolle und würden mit
  diesem Treiber nichts Sinnvolles drucken. Das ist kein Bug,
  sondern eine reale Grenze dieses Ansatzes (deshalb auch der
  Netzwerk-Weg zuerst gebaut).
- Reiner "raw text job": PCL-Reset (ESC E), CRLF-Zeilenenden, Form
  Feed am Ende — kein Seitenlayout/keine Formatierung.
- Wird von Notepad/WordPads "Drucken" UND vom Systemsteuerung-Applet
  automatisch bevorzugt, wenn ein USB-Drucker erkannt wurde (sonst
  fällt es auf den konfigurierten Netzwerk-Drucker zurück).

**Anbindung an Notepad/WordPad:** neuer Menüpunkt "Drucken" in
beiden Programmen (gemeinsame Funktion `drucker_dokument_drucken()`).
WordPad druckt reinen Text — Fett/Kursiv/Gross gehen beim Drucken
verloren, da `pdf_schreiben.c` bisher nur eine Schriftvariante kennt
(dokumentierte Einschränkung, siehe unten).

## Getestet

- **Build:** `make clean && make` komplett durchgelaufen, 0 Fehler,
  keine neuen Compiler-Warnungen (weder in `programme.c` noch in
  `wm.c` — geprüft durch gezieltes Filtern des Build-Logs).
- **Datumslogik isoliert auf dem Host getestet** (eigenständiges
  C-Programm mit denselben Funktionen wie im Kernel, kompiliert mit
  `gcc` direkt in der Sandbox, ohne QEMU): Wochentagsberechnung gegen
  sechs Referenzdaten geprüft, darunter das tatsächliche heutige Datum
  (26. September 2026 → korrekt "Samstag") und ein historisches Datum
  vor 1900 (Julianisch/Gregorianisch-Grenzfall). Schaltjahrregel
  gegen sechs Fälle geprüft (inkl. 1900 = kein Schaltjahr, 2000 = doch,
  2400 = doch). Monatsraster-Hin- und Rücktransformation (wie im
  echten Klick-Handler) für alle 30 Tage im September 2026 auf
  Konsistenz geprüft. Alle Prüfungen bestanden.
- **Dateiformat isoliert auf dem Host getestet**: das exakte
  Pipe-Trennformat (Schreiben + Parsen) mit den echten Funktionen aus
  `programme.c` nachgebaut und gegen drei Testkontakte inkl. leerer
  Felder und einer leeren Datei (0 Datensätze) geprüft — alle
  Rundtrips (schreiben → lesen) lieferten exakt die Ausgangsdaten
  zurück.
- **Boot-Regressionstest**: unverändertes `win95os.img` (Live-Medium)
  weiterhin fehlerfrei bis zur Startauswahl, 0 PANIC/EXCEPTION/ERROR
  im gesamten Log. Erneut nach WordPad-Einbau wiederholt — gleiches
  Ergebnis.
- **WordPad-Dateiformat isoliert auf dem Host getestet**: exakter
  Nachbau von Speichern+Laden (gleiche Funktionen wie in
  `programme.c`) gegen sieben Fälle geprüft — leeres Dokument,
  einfache Zeile, mehrere Absätze mit gemischter Ausrichtung,
  abschließender Zeilenumbruch, mehrfach wechselnde Fett/Kursiv/
  Gross-Attribute innerhalb einer Zeile, einzelne (nicht als Marke
  erkannte) Tilden im Text, sowie ein leerer Absatz mitten im
  Dokument. Alle sieben Rundtrips (Speichern → Laden) lieferten
  exakt Text, Attribute und Ausrichtung des Ausgangszustands zurück.
- **Fett/Kursiv/Gross-Rendering visuell geprüft** (vor dem Einbau in
  den Kernel): Vorschaubilder der echten Projekt-Schriftdaten mit
  angewandter Dilation (Fett) und Zeilen-Scherung (Kursiv), einzeln
  und kombiniert, sowie der neu gerasterten Gross-Schrift — alle
  Varianten sauber lesbar.
- **PDF-Erzeugung (`pdf_schreiben.c`) mit echten, unabhängigen
  PDF-Werkzeugen geprüft** (nicht nur eigener Logik vertraut):
  `qpdf --check` bestätigt eine strukturell fehlerfreie Datei (u.a.
  korrekte xref-Tabelle) für ein leeres Dokument UND ein 130-Zeilen-
  Dokument (3 erzeugte Seiten); `pdftotext` extrahiert exakt den
  Ausgangstext zurück, inklusive korrekt escapter Klammern/
  Backslashes; `pypdf` bestätigt die richtige Seitenzahl (3) und den
  Seiteninhalt der ersten Seite.
- **IPP-Anfragekodierung (`drucker_ipp.c`) unabhängig geprüft**: die
  erzeugten Rohbytes eines Print-Job-Requests wurden mit einem
  eigens geschriebenen Python-Parser (nicht Teil des Projekts,
  interpretiert nur RFC 8010) zerlegt — Version, Operation-Id,
  Request-Id, alle sechs Operation-Attribute (Name/Wert/Tag) und die
  end-of-attributes-Markierung stimmen exakt; das eingebettete PDF
  danach besteht wiederum `qpdf --check`/`pdftotext`. Zusätzlich vier
  Fehlerpfade geprüft (Netzwerkfehler, HTTP-Fehlerstatus, IPP-
  Fehlerstatus, fehlende Drucker-Adresse) — jeder liefert eine
  eigene, verständliche Meldung statt eines stillen Fehlschlags.
- Sauberer `make clean && make` nach Netzwerk- UND USB-Treiber
  (0 neue Warnungen in `usb.c`, `drucker_ipp.c`, `drucker_usb.c`,
  `pdf_schreiben.c`, `programme.c`), Boot-Regressionstest nach jedem
  der beiden Schritte weiterhin fehlerfrei.

## Ehrlich offen

- **Kein echter GUI-Klicktest** der beiden neuen Fenster selbst
  (Adressbuch/Kalender öffnen, Kontakt/Termin per Maus anlegen) —
  aus demselben, bereits in `PHASE9_STATUS.md` und
  `BOOTMANAGER_STATUS.md` dokumentierten Grund: die QEMU-Monitor-
  Maussteuerung ist in dieser Sandbox nicht zuverlässig nutzbar
  (Klicks registrieren sich nicht, obwohl der Cursor nachweislich auf
  der Schaltfläche steht), und der Start-Menü-Weg zu Zubehör-
  Programmen hat keine reine Tastatur-Alternative (nur die
  Windows-Taste zum Öffnen ist per Tastatur gebunden, die Auswahl von
  Untermenü-Einträgen braucht einen Mausklick). Stattdessen wurden
  die beiden fehleranfälligsten Teile — Datumsberechnung und
  Dateiformat — isoliert mit denselben Funktionen wie im Kernel
  getestet (siehe oben). Der Code selbst wurde zusätzlich sorgfältig
  gegen bestehende, bereits produktiv erprobte Muster im Projekt
  abgeglichen (Benutzer-Applet für Liste+Bearbeiten+Löschen,
  Datum/Uhrzeit-Applet für RTC-Zugriff, Notepad für Datei-I/O).
- **Adressbuch-Obergrenze 64 Kontakte, Kalender-Obergrenze 200
  Termine** — statische Arrays, keine dynamische Allokation (passt
  zum Rest des Projekts, wo Kernel-Programme durchgehend feste
  Obergrenzen verwenden). Beide Obergrenzen zeigen eine ehrliche
  Meldung statt stillschweigend Daten zu verlieren, wenn sie erreicht
  werden.
- **Felder dürfen kein `|` und keinen Zeilenumbruch enthalten** —
  bewusste, dokumentierte Vereinfachung des Dateiformats (bei Namen/
  Adressen/Telefonnummern/E-Mails/Terminnotizen in der Praxis nicht
  zu erwarten, aber nicht technisch verhindert).
- **Keine Erinnerungsfunktion/Alarme** für Termine — nur der
  dezente Start-Hinweis für den aktuellen Tag, wie im Plan
  beschrieben. Keine Wiederholungstermine (täglich/wöchentlich).
- Nicht auf echter Hardware getestet.
- **WordPad, wie Notepad, kennt keine Cursor-Bewegung oder
  Textauswahl in der Mitte des Texts** — nur Anhängen am Ende und
  Backspace. Formatierung wirkt daher nur auf neu Getipptes, nie
  rückwirkend; um bereits Getipptes umzuformatieren, muss es
  gelöscht und neu getippt werden. Kein echter GUI-Klicktest der
  Werkzeugleiste (Häkchen/Auswahlpunkte per Maus) aus demselben,
  bereits mehrfach dokumentierten Grund (QEMU-Maussteuerung in
  dieser Sandbox unzuverlässig) — stattdessen wurde das
  fehleranfälligste Teilstück (das Dateiformat mit seiner
  Zustandsmaschine für Fett/Kursiv/Gross) isoliert getestet (siehe
  oben), und das Zeichnen/Formatieren selbst visuell an echten
  Schriftdaten geprüft.
- **Fett und Kursiv sind synthetisiert, keine eigenen
  Schriftschnitte** — siehe Abschnitt "WordPad" oben. Bei sehr
  kleinen Zeichen (Normal-Schrift, 8x16) kann die Kursiv-Scherung
  einzelne sehr schmale Zeichen (z. B. "!", "l") etwas stauchen —
  bei der Gross-Schrift (16x24) fällt das durch die höhere Auflösung
  kaum auf.
- Absatz-Obergrenze 200, Textpuffer-Obergrenze 4096 Zeichen (wie bei
  Notepads Textgrenze, statische Arrays statt dynamischer
  Allokation, passend zum Rest des Projekts).
- **Zeichenfolgen `~F~`, `~K~`, `~G~` dürfen im WordPad-Text nicht
  vorkommen** (werden sonst als Formatierungsmarke gelesen) — ein
  einzelnes `~` ist unproblematisch. Bewusste, dokumentierte
  Einschränkung wie das `|` bei Adressbuch/Kalender.
- Kein automatischer Wortumbruch — zu lange Absätze werden am
  rechten Rand abgeschnitten statt umgebrochen (siehe oben).

**Drucker — ehrlich offen:**
- **Kein echter End-zu-Ende-Test mit echter/simulierter Drucker-
  Hardware.** QEMU bietet kein emuliertes USB-Druckergerät (anders
  als `usb-storage`/`usb-mouse`), daher konnte der USB-Treiber nicht
  gegen ein tatsächliches Gerät getestet werden — nur Code-Review
  gegen das bereits auf echter Hardware bestätigte `usb_msc.c`-Muster
  und ein sauberer Build. Für den Netzwerk-Treiber wurde ebenfalls
  kein echter IPP-Server kontaktiert (kein Testdrucker in dieser
  Sandbox erreichbar) — stattdessen wurde die Anfrage selbst
  (Binärformat + eingebettetes PDF) unabhängig geprüft (siehe oben),
  was das eigentliche Risiko (falsch kodierte Bytes) abdeckt, nicht
  aber Dinge wie Netzwerk-Erreichbarkeit oder wie ein bestimmtes
  reales Druckermodell auf die Anfrage reagiert.
- **USB-Treiber funktioniert nur mit PCL/PostScript-fähigen
  Druckern** (praktisch nur ältere/Business-Laserdrucker) — bei den
  meisten Tintenstrahldruckern der letzten ~15 Jahre (proprietäre
  Rasterprotokolle) würde er nichts Sinnvolles drucken. Das ist eine
  reale Grenze des Ansatzes, kein Bug — deshalb auch zwei Wege
  gebaut statt nur einer.
- **Kein automatisches Auffinden von Netzwerkdruckern** (kein
  mDNS/Bonjour) — die IP muss von Hand eingetragen werden.
- **Nur "Print-Job", keine Job-Attribute** (Duplex, Papierformat,
  Kopienzahl, Farbe/Graustufen) — immer die Werkseinstellung des
  Druckers.
- **WordPad-Formatierung (Fett/Kursiv/Gross) geht beim Drucken
  verloren** — `pdf_schreiben.c` kennt bisher nur eine
  Schriftvariante (Courier normal). PDF-Standard-14-Schriftarten
  hätten zwar auch Courier-Bold/-Oblique, das anzubinden war für
  diese Runde nicht mehr im Rahmen.
- **Kein TLS/IPPS** — nur Klartext-HTTP auf dem konfigurierten Port
  (meist 631), wie es die meisten Heim-/Büro-IPP-Everywhere-Drucker
  ohnehin anbieten.
- Nur ein USB-Drucker gleichzeitig unterstützt (wie die meisten
  anderen Geräte-Zustände in diesem Projekt).
- Nicht auf echter Hardware getestet.

## Status

Phase 9.5 (Produktivität: WordPad, Adressbuch, Kalender; Laptop;
Drucker) ist damit vollständig abgeschlossen.

## Drucker: Formatwahl und PWG-Raster (Nov 2026)

Anlass: Ein Tintenstrahldrucker meldete beim Drucken einer Webseite "Format nicht unterstuetzt" -- Win95OS schickte per IPP
immer ein PDF, viele Drucker nehmen aber nur PWG-Raster, Apple-URF oder JPEG.

- `ipp_formate_lesen()` (drucker_ipp.c): IPP Get-Printer-Attributes (0x000B) fragt `document-format-supported`,
  `pwg-raster-document-type-supported` und `pwg-raster-document-resolution-supported` ab.
- `druck_pwg_erzeugen()` (druckauftrag.c): PWG-Raster (image/pwg-raster, PWG 5102.4) -- sRGB 8 Bit oder sGray 8 Bit, A4, 10 mm Rand,
  300 dpi (sonst die kleinste angebotene Aufloesung ab 200 dpi), bilinear skaliert, Zeilen-Wiederholung + PackBits.
- Wahl (`ipp_bilder_senden()`): PWG-Raster, wenn der Drucker es anbietet (Pflichtformat von IPP Everywhere), sonst PDF. Lehnt der Drucker mit
  0x040A ("Dokumentformat nicht unterstuetzt") ab, wird das andere Format versucht. Bietet er nur Formate an, die Win95OS nicht erzeugt
  (URF, JPEG), nennt die Meldung seine Formate. `FORMAT=PDF` oder `FORMAT=PWG` in `C:\WIN95OS\SYSTEM\DRUCKER.DAT` erzwingt eines.
- Editor/WordPad/Testseite (`druck_text_ipp()`): PDF-faehiger Drucker wie bisher; sonst wird der Text mit der 8x16-Systemschrift zu
  Seitenbildern (90 Spalten x 66 Zeilen) und als Raster geschickt (pixelige Schrift, nicht die Druckerschrift).
- Geprueft: Raster mit unabhaengigem Decoder (Header, Zeilen, Seitengroessen), Formatabfrage gegen eine nachgebaute Drucker-Antwort,
  Ende-zu-Ende im Emulator (Browser-Druck an einen Fake-Drucker, der nur PWG-Raster annimmt).
- NICHT getestet: ein echter Drucker. Nicht umgesetzt: Apple-URF und JPEG als Ausgabe, Duplex/Papierformat/Farbwahl.

## Drucker ausgebaut (Etappe "Drucker-Ausbau")

Neue/geaenderte Module: `drucker_liste.c/.h` (Druckerliste, mDNS-Suche, Hintergrundabfragen), `drucker_ui.c/.h` (Drucker-Applet, Eigenschaften,
Suche, Warteschlange, Druckdialog), `druckauftrag.c/.h` (Optionen, Seitenerzeugung PDF/PWG/URF/JPEG/PCL, Text-Satz mit TrueType),
`jpeg_schreiben.c/.h` (Baseline-JPEG, Ganzzahl-DCT), `druck_spool.c/.h` + Syscalls 222-224 (Seiten aus Benutzerprogrammen), `drucker_ipp.c`
(Get-Printer-Attributes mit Zustand/Fuellstand/Duplex, Get-Jobs, Cancel-Job, Job-Attribute, IPPS mit Zertifikats-Pinning).

- Mehrere Drucker in `C:\WIN95OS\SYSTEM\DRUCKER.LST` (alte `DRUCKER.DAT` wird uebernommen), Standarddrucker, Status, Warteschlange (Auftrag abbrechen).
- Suche per Bonjour: mDNS-Anfrage als "Legacy Unicast" (Quellport 5354) an 224.0.0.251, Antworten kommen per Unicast; nur IPv4.
- Druckdialog: Drucker, Seitenbereich, Kopien, Farbe/Grau, Papier (A4/A5/Letter/Legal), Hoch/Quer, Duplex, Qualitaet, Vorschau mit Seitenwahl.
- Druck aus Editor, WordPad, Paint, Browser, Bildbetrachter, PDF-Betrachter (Strg+P / Knopf) und Explorer (Rechtsklick: Text, Bild, PDF).
- Formate: PWG-Raster, PDF, Apple-URF, JPEG, PCL (USB und Port 9100); Reihenfolge PWG, PDF, URF, JPEG; bei 0x040A wird das naechste versucht.
- Geprueft (Emulator, nachgebauter IPP-Drucker): Liste/Status/Testseite, Dialog mit allen Optionen (Attribute kommen an), Text mit Schrift in Quer/Grau,
  PDF mit 3 Seiten (PWG und JPEG, JPEG mit PIL dekodiert), Bild aus Explorer, Paint-Dialog, Warteschlange + Abbrechen, Suche (ohne Antwort).
- NICHT getestet: echter Drucker, mDNS-Antwort, IPPS, Port 9100, USB-PCL mit neuen Optionen, URF (Header-Farbraumbyte unsicher).
- Grenzen: max. 120 Seiten je Auftrag (Rasterweg); JPEG mit eigenen Huffman-Tabellen.

### Nachtrag: Mehrfach-Dialoge, WordPad-Formatierung, PDF-Original
- Bis zu vier Druckdialoge gleichzeitig (`DD_MAX`), je mit eigenem Auftrag, eigenen Optionen und eigener Vorschau (Zustand in `struct ddi`, Auswahl ueber die Fenster-ID,
  `dd_waehlen`); jeder Dialog gibt seinen Auftrag selbst frei. Ein fuenfter meldet "Es sind schon vier Druckdialoge offen."
- WordPad: `druckdialog_text_fmt` / `druck_job_text_fmt` uebernehmen Fett, Kursiv, Gross (1,5-fach) je Zeichen und Links/Mitte/Rechts je Absatz; Zeilenhoehe richtet sich
  nach der groessten Schrift der Zeile, Seitenumbruch nach Hoehe.
- PDF: `druck_original` (Syscall 225) reicht das unveraenderte PDF an den Drucker (document-format application/pdf), mit Seitenbereich (`page-ranges`) und Kopien als
  Job-Attribute. Nimmt der Drucker PDF nicht an (0x040A) oder ist das PDF verschluesselt, wird wie bisher als 150-dpi-Bild gedruckt.
- Geprueft (Emulator, nachgebauter IPP-Drucker): WordPad-Ausdruck als PWG-Raster dekodiert (Fett/Kursiv/Gross/Rechtsbuendig stimmen); PDF-Original byte-gleich angekommen,
  `page-ranges 2-3`, `copies 3`; Rueckfall auf JPEG bei Drucker ohne PDF (3 Seiten); Browser-Druck (Dialog, Vorschau, JPEG-Seite); zwei Dialoge gleichzeitig, einer
  abgebrochen, der andere druckt weiter.
- Alle Druckfenster haben jetzt einen komplett grauen Hintergrund (Fuellung im Paint-Rueckruf), Papierblatt der Vorschau bleibt weiss.
- Build-Hinweis: das Makefile hat keine Header-Abhaengigkeiten; nach Aenderung eines Headers die betroffenen .o loeschen.
