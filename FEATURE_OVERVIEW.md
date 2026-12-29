# Win95OS — Feature-Übersicht

**Stand:** 2026-12-18 · Von Grund auf selbst geschriebenes x86-64-UEFI-Betriebssystem in C/Assembly. Kein Linux-Unterbau, kein fremder Kernel — Bootloader, Speicherverwaltung, Dateisystem, Netzwerk-Stack, GUI, Browser-Engine, Video-Decoder, Kompatibilitaetsschichten und Anwendungen sind Eigenentwicklung. **Fremd sind vor allem drei eingebundene Bibliotheken:** mbedTLS (TLS-Kryptografie), QuickJS (JavaScript-Engine) und Opus (Audio-Decoder). **Eigener Code: rund 360.000 Zeilen** von rund 705.000 im Quellbaum; Aufteilung und Lizenzen siehe HERKUNFT.md. (Die Zahlen bei den einzelnen Abschnitten unten stammen teils vom Oktober 2026.)

Diese Datei ist die kompakte Landkarte. Für den vollen Verlauf einer Phase (Bugs, Testprotokolle, offene Rückfragen) gibt es jeweils eine eigene `*_STATUS.md`.

---


## Einstellungen unter C:\WIN95OS\SYSTEM (ab v0.3.2)

Einstellungen und die fuer alle Benutzer gemeinsamen Daten (Favoriten, Cookies, Verlauf, Papierkorb-Verzeichnis, Spielstaende)
liegen unter `C:\WIN95OS\SYSTEM\`. Beim ersten Start zieht das System aeltere Dateien dorthin um; liegt am neuen Platz
schon etwas, bleibt die alte Datei liegen. `SYSTEM.DAT` (Konten) wird kopiert, die alte bleibt fuer aeltere Kernel bestehen.

## Boot & Bootmanager
- Eigener UEFI-Bootloader (`boot/bootx64.c`), liest Kernel von der ESP, baut Speicherkarte/Grafikmodus für den Kernel auf
- **Eigener Bootmanager (`boot/bootmgr.c`)**: Textmenü, chainlädt fremde EFI-Bootloader (Windows Boot Manager, GRUB, LiberNT, FreeBSD) rein lesend, eigene Modi Normal/Abgesichert/Offline, Standard+Timeout dauerhaft gespeichert (S/T-Tasten)
- **Prüfsumme für Kernel und Loader** (`KERNEL.SUM`/`BOOTX64.SUM`, CRC-32): bei Abweichung Dialog (S trotzdem starten, A Summe erneuern, B Sicherung, Esc abbrechen) statt stiller Sperre; fehlende Summe = normaler Start (siehe BOOTMANAGER_STATUS.md)
- NVRAM-Boot-Eintrag wird vom Kernel selbst angelegt (`SETBOOT.REQ`-Marker), kein manuelles `efibootmgr` nötig
- **Bootmanager-Shell** (Rettungsmenü): Laufwerke `0:`/`1:`, `boot N:`, Platzhalter, copy/xcopy/del/ren, edit, hexdump, **diskpart**, `sum` (Prüfsumme)
- **diskpart** (Kernel-Shell und Bootmanager-Shell): Platten/Partitionen anzeigen, GPT anlegen, Partition anlegen/formatieren (FAT32)/löschen, Laufwerksbuchstaben (siehe DISKPART_STATUS.md)
- Voller Installer (siehe unten) erzeugt eine eigenständig bootfähige Zielplatte inkl. Bootmanager

*(1.612 Zeilen, 2 Dateien — boot/)*

## Kernel-Grundlagen
- GDT/IDT/PIC/APIC (Local+I/O-APIC, PIC maskiert), SMP-Erkennung (MADT)
- Physical/Virtual Memory Manager (4-Level Paging, 4 GB Identity-Map, RAM bis 64 GB verwaltet), Kernel-Heap 16–512 MB je nach freiem Speicher unter 4 GB (ab 2,5 GB: 512 MB, ab 1 GB: 256 MB; doppelt verkettete Freiliste, O(1)-Zusammenfuehren)
- Preemptives Multitasking (Task-Scheduler, Zombie-Reaper), PIT-Timer @ 100 Hz, RTC
- ACPI: eigener AML-Bytecode-Interpreter (Namespace-Parser, Operation-Region/Field-Zugriff inkl. EC-Protokoll, `_CRS`/`_BCL`/`_BCM`/`_BQC`) — treibt Akkustand, Deckelschalter, Bildschirmhelligkeit an, mit Fallback auf ältere Hacks
- PCI-Bus-Enumeration, DMA-Speicherverwaltung

*(AML allein: ~2.700 Zeilen, 4 Dateien)*

## Eingabegeräte
- PS/2-Tastatur/-Maus (Set-1-Scancodes, Extended-Scancodes für Pfeiltasten/PgUp/PgDn), serielle Maus
- USB-HID (Tastatur/Maus über eigenen HID-Report-Parser), USB-Hub-Enumeration (hierarchisch, mehrstufig)
- **Touch (immer zusaetzlich zu Maus/Tastatur, nie Touch-first)**: Zwei-Finger-Scrollen, Anzeige-Drehung nur von Hand (0/90/180/270 Grad), Tastenwiederholung der Bildschirmtastatur, I2C-Touch nach dem Ruhezustand wieder eingerichtet (ungetestet auf Hardware); siehe SKALIERUNG_STATUS.md, OSK_STATUS.md, RUHEZUSTAND_STATUS.md
- **UI-Skalierung** 100-400 % (Systemsteuerung > Anzeige, gespeichert in C:\WIN95OS\SYSTEM\SKALIERUNG.CFG): logische Aufloesung = physisch / Stufe, Nachbarwert-Vergroesserung beim Praesentieren, mindestens 640x480 logisch; siehe SKALIERUNG_STATUS.md
- **Bildschirmtastatur** (Overlay im 90er-Stil, `wg_knopf`-Tasten, siehe OSK_STATUS.md): erscheint automatisch nur ohne erkannte Tastatur (PS/2-Echo-Probe, USB-/BT-HID); Systemsteuerung > Tastatur: Knopf Anzeigen/Ausblenden, "Komplett deaktivieren" (gespeichert); Taskleistensymbol
- I2C-HID-Touchpad (Synaptics-artig, über den AML-Interpreter erkannt) + PS/2-Touchpad-Fallback
- **Eigenes Treibersystem für Klasse-1-Eingabegeräte** (siehe „Systemwerkzeuge & Sicherheit")

## Dateisystem & Datenträger
- FAT32 komplett selbst geschrieben (Lesen/Schreiben, FSInfo, gegen `fsck.vfat` verifiziert)
- VFS-Schicht mit mehreren Laufwerksbuchstaben (C/D/E/…), synthetische Laufwerksliste im Explorer
- Blockgeräte: ATA/AHCI/NVMe/USB-Massenspeicher, **eigene Blockgeräte-Treiber (Klasse 2, C:\TREIBER)** reihen sich in dieselbe Dispatch-Kette ein
- GPT lesen und schreiben (gegen echte `sfdisk`/`fdisk`-Disks geprüft), `mkfs.fat32`-Eigenbau
- ScanDisk (FAT-Struktur: verlorene Ketten, Querverweise, FAT-Kopien-Abgleich) und Defrag (Ein-Durchlauf-Verschieben, defragmentiert+kompaktiert gleichzeitig)

## Netzwerk
- Kabelgebunden: e1000, RTL8125/8168/8139, virtio-net
- **WLAN**: RTL8822BE (WiFi 5) und MT7922 (WiFi 6E) — eigene Firmware-Ladepfade, MAC/Baseband-Init, TX/RX-DMA-Ringe; **WPA2-PSK** (eigener Handshake+CCMP, Krypto über mbedTLS) — beides auf echter Hardware noch nicht verifiziert
- Voller TCP/IP-Stack von Hand: IP, TCP, UDP, ICMP, DHCP, DNS
- HTTP-Client, TLS 1.2/1.3 (mbedTLS-Anbindung, Mozilla-Root-Zertifikate mitgeliefert, eigenes Server-Zertifikat für interne Zwecke); **Keep-Alive** (bis 16 gemerkte Verbindungen) und **paralleles Laden**: Kontext je Anfrage, Vorlader mit bis zu 16 Hilfs-Tasks (je Server höchstens 8), der Browser holt Stylesheets, Skripte und Bilder gebündelt (siehe BROWSER_STATUS.md, Nachträge 23.10.2026; in QEMU gemessen, auf echter Hardware/Internet noch nicht)
- Netzwerk-Explorer-Integration (Netzwerkordner), Systemsteuerung-Netzwerk-Applet (feste IP + DHCP-Knopf); seit v13: ARP-Adresspruefung (fest und DHCP, mit DHCPDECLINE), Lease-Erneuerung, zweiter DNS-Server, Hostname

## Grafik, Fenster & Desktop
- Eigener Framebuffer-Treiber, eigener Fenstermanager (Overlapping Windows, Menüleisten, Widgets, Resize mit 8-Richtungs-Cursorformen)
- Desktop mit bis zu 24 Icons, nutzererstellte Verknüpfungen zu beliebigen Programmen/ELFs
- Startmenü mit verschachtelten Untermenüs (Zubehör/Systemprogramme, wie bei Windows 95)
- **Symbole (Dez 2026, `kernel/symbole.c/h`)**: gemeinsamer Symbol-Baustein fuer Desktop, Schnellstart, Startmenue und Explorer. `symbol_zeichnen(id, 16|32, x, y)` und `symbol_programm_zeichnen()` (eingebautes Programm -> eigenes Symbol, .EXE/Paketprogramm -> Symbol aus der Datei per pe_icon, sonst allgemeines Fenster mit Titelleistenfarbe je Name). Die alten fb-Symbole aus desktop.c/schnellstart.c sind unveraendert umgezogen; neue Symbole sind Pixel-Tabellen (je Zeile ein String, 16-Farben-Palette von Windows 95, '.' durchsichtig) mit einer Zeichenfunktion; eigene Entwuerfe, keine Microsoft-Symbole. Fehlt eine Groesse, wird eine 16er-Tabelle ohne Glaettung verdoppelt.
  - Startmenue: Hauptmenue mit 32x32-Symbolen (Zeilenhoehe 40, Breite 210; blauer Streifen mit WIN95OS und 95-Symbol bleibt), bewusst ohne Einstellung "kleine Symbole". Untermenues mit 16x16-Symbol vor jedem Eintrag, Ordnersymbol vor Eintraegen mit Untermenue; installierte/portable Programme bekommen das Symbol aus der .EXE bzw. das allgemeine Fenster.
  - Explorer: 16x16-Symbol je Eintrag (Zeilenhoehe 18). Die Zuordnung kommt aus derselben Endungskette wie das Oeffnen (`explorer_zuordnung()` in explorer.c - keine zweite Tabelle): gemerkte "Oeffnen mit"-Zuordnung -> Symbol dieses Programms, sonst Art (Text, Einstellungen .INI/.CFG/.DAT/.REG, Bild, Audio, Video, PDF, HTML, Archiv/Pakete, .BAT, Schriften .TTF/.OTF/.FON/.FNT, .ELF, .EXE mit eigenem Symbol) oder das Symbol des Programms, das die Datei oeffnet; Paket-Endungen -> Symbol des Pakets; unbekannt -> bisheriges Dokumentsymbol. Ordner (gelb wie bei Windows 95, Rand oliv), Papierkorb, Laufwerke (Festplatte, USB, Netzlaufwerk) mit eigenem Symbol. Das Symbol wird je Eintrag einmal beim ersten Zeichnen ermittelt.
  - Systemsteuerung: ihre 30 Symbole (systst_icon_*, 32x32) sind unveraendert aus programme.c nach symbole.c umgezogen; die Systemsteuerungstabelle traegt nur noch Symbol-IDs. Die 16er der Systemprogramme (Geraete-Manager, Systempruefung, Update, Sicherung, Ressourcenmonitor, ScanDisk, Defragmentierung) sind Verkleinerungen genau dieser 32er, damit ein Programm ueberall gleich aussieht.
  - Eingebaute Programme haben eigene 32er-Tabellen (Editor, Rechner, Paint, Adressbuch, Kalender, WordPad, Medienwiedergabe, Videoplayer, Task-Manager, Browser) - Desktop-Verknuepfungen zeigen sie statt einer verdoppelten 16er-Grafik.
  - UI-Skalierung: Symbole wachsen wie alles andere mit (das ganze Bild wird beim Anzeigen vergroessert, siehe SKALIERUNG_STATUS.md); bei nicht ganzzahligen Stufen sind Pixel ungleich breit. Nur in QEMU getestet.
- Zwischenablage, Standard-Dialoge (Dateiauswahl, Bestätigung)

## Anwendungen (kernel-eingebaut)
- Explorer, Shell (mit 500-Zeilen-Scrollback, Page-Up/Down), Rechner, Paint (eigenes `.W95`-Format)
- Eingabeaufforderung, neue Befehle (Nov 2026, `shell_befehle2.c`): `shutdown /s /r /l /h [/t sek]` und `/a`, `date`, `time` (`/sync` = NTP),
  `whoami`, `uptime`, `mem`, `systeminfo`, `tasklist`, `taskkill <nr|name>`, `tree`, `find "text" datei` (auch `findstr`), `start` (= `run`),
  `ssdzustand`, `netzzustand`; Befehlsnamen ohne Gross-/Kleinschreibung; `help` nach Gruppen geordnet und auf 80 Spalten gekuerzt
- Notepad, **WordPad** (eigenes `.WPD`-Format, echtes Fett/Kursiv durch Dilation/Zeilen-Scherung synthetisiert, eigene 16×24-Groß-Schrift `font_gross.c`)
- **Adressbuch & MiniC (Programmierumgebung, .MC), Kalender** (eigene Dateiformate, Kalenderlogik komplett selbst geschrieben inkl. Sakamoto-Wochentagsalgorithmus)
- **Browser** (eigener HTML-Parser, CSS-Parser/Kaskade, Layout- und Renderengine, **Formularfelder**, **JavaScript (QuickJS, ES2023; Menü Ansicht: ein/aus)**, Verlauf, Favoriten, `file://`/`http://`/VFS-Pfade, **Bilder** BMP/PNG/JPEG/GIF)
- **PDF-Betrachter** (`PDF.ELF`, siehe PDF_STATUS.md): eigene PDF-Engine mit eingebetteten Schriften (TrueType/CFF/Type1/Type3/CID), Bildern (JPEG, Flate, CCITT, JBIG2), Shadings, Patterns, Suche, Gliederung, Links, Verschluesselung (Benutzerpasswort); Doppelklick auf `.PDF` im Explorer. Nicht unterstuetzt: JPEG2000, JBIG2-Huffman, vordefinierte CJK-CMaps; nicht auf echter Hardware getestet
- **E-Mail-Programm** (`EMAIL.ELF`, siehe EMAIL_STATUS.md): IMAP + SMTP mit TLS direkt (993/465) oder STARTTLS (143/587), mehrere Konten, Ordner, Lesen, Antworten/Weiterleiten, Anhaenge senden und speichern, Suche, Loeschen in den Papierkorb, `.EML` (Doppelklick im Explorer). Nicht moeglich: OAuth2 (Outlook.com-Privatkonten); Proton nur ueber eine Bridge im Netz; Gmail/iCloud nur mit App-Kennwort. Nur gegen Test-Server geprueft, nicht gegen echte Anbieter
- Task-Manager, Geräte-Manager, Ressourcenmonitor (echte CPU-Zeit pro Task)
  - Ressourcenmonitor: Bildlauf (Rollbalken, Mausrad), Laufwerke mit Kapazität, aktiver Zeit (%), Lesen/Schreiben pro Sekunde und Verlauf (Zähler in `blockdev` über `ata_read/write_sectors`), Netzwerk mit Empfangen/Senden pro Sekunde, Summe seit Start und Verlauf (Zähler `tx_bytes/rx_bytes` in `netdev`) — nur solange eine Karte vorhanden ist; Knopf "Messwerte zuruecksetzen"

- **Würfelwerk** (ab v0.3.5, Paket `C:\Pakete\WUERFELWERK.PKG`): Welt aus 384×64×384 Würfeln in 3D (in Software gerechnet) mit Höhlen, fließendem Wasser, fallendem Sand und Kies, Bäumen; abbauen und bauen, Herstellen mit Werkbank, Ofen (Braten, Eisen, Gold, Glas), Truhen, Türen, Zäune und Gatter, Felder mit Weizen, Betten zum Schlafen und als Aufwachpunkt, Rüstung (Leder, Eisen, Diamant), Bogen und Pfeile, Kohle, Eisen, Gold und Diamant; Hühner, Schafe, Kühe und Schweine (füttern, züchten, melken, scheren; alle 5 Minuten Ei, Wolle oder Samen); Herzen und Hunger, Tag und Nacht; nachts Zombies, Skelette mit Pfeilen und explodierende „Knaller“. Mehrspieler im eigenen Netzwerk (bis zu vier; einer öffnet sein Spiel, die anderen geben seine IP-Adresse ein; ohne Kennwort, unverschlüsselt). Die Welt wird gespeichert (`.WWF`, Doppelklick öffnet sie); Welten aus früheren Fassungen werden geladen und bekommen Tiere und die neuen Erze. Ab Paket 1.3 brauchen Gastgeber und Gäste dieselbe Fassung. Eigene Texturen und Figuren. Noch nicht auf echter Hardware getestet.
- **Fahrzeug 3D** (Paket `C:\Pakete\FAHRZEUG.PKG`, ab v0.3.5 Fassung 1.1): neue Strecke „Stadt“ mit Verkehr, Kreuzungen und Ampeln; nahe Autos verbeulen sich wie das eigene. Noch nicht auf echter Hardware getestet.
- **Ameisen 3D** (ab v0.3.5, Paket `C:\Pakete\AMEISEN3D.PKG`): Ameisenkolonie unter der Erde in 3D (in Software gerechnet): Gänge graben, Brut- und Vorratskammern anlegen, Arbeiterinnen, Soldatinnen und Majore ziehen, gegen Käfer, Spinnen und rote Ameisen verteidigen; drei Missionen. Alle Befehle per Maus, Taste und Knopf. Spielstände (Speichern/Laden, Strg+S/Strg+O, Doppelklick auf `.A3S`). Erste Fassung, noch nicht auf echter Hardware getestet. Die einfache `AMEISEN.ELF` bleibt.
- **Kommandant 3D** (ab v0.3.5, Paket `C:\Pakete\KOMMANDANT3D.PKG`): Echtzeitstrategie in 3D (in Software gerechnet) auf demselben Spielkern wie `KOMMANDANT.ELF`: stufenloser Zoom von nah bis zur ganzen Karte (weit weg als Zeichen), Forschung in zwei Stufen (Waffen, Panzerung, Antrieb, Wirtschaft, Schild für den Kommandanten), drei Szenarien mit Bestzeit. Maus und Tasten, jede Taste auch als Knopf. Spielstände (Speichern/Laden, Strg+S/Strg+O, Doppelklick auf `.K3S`). Erste Fassung: kein Nebel des Krieges, noch nicht auf echter Hardware getestet.
- **CAD Werkstatt** (ab v0.3.5, Paket `C:\Pakete\CADWERKSTATT.PKG`): Teile-Konstruktion in Millimetern mit Verlauf (jedes Merkmal bleibt änderbar), bemaßten Skizzen mit Griffen, Extrusion, Drehteil, Abziehen/Schnitt, Muster, Rundung oder Fase an Skizzenecken, an Ober-/Unterkante und an angeklickten Körperkanten; Import von STL, `CAD.ELF`-Szenen und eigenen Teilen; Baugruppen aus eigenständigen Teilen; Zeichnung mit drei Ansichten und Iso, Ausgabe als Druck, BMP und STL; Dateien `.CWS`. Nicht enthalten: Kugelecken (treffen sich Rundungen, entsteht eine Gehrung), Verknüpfungen und Kollisionsprüfung in Baugruppen. In QEMU geprüft, noch nicht auf echter Hardware.
- **Laufwerk wechseln in der Eingabeaufforderung** (ab v0.3.5): `D:` wechselt wie unter Windows, jedes Laufwerk merkt sich seinen Ordner; `cd D:` wechselt ebenso, `cd D:\` in den Stammordner. `cd \` bleibt auf dem aktuellen Laufwerk.
- **Eigene Dateien** (ab v0.3.5): Textverarbeitung, Paint mit Ebenen, Sudoku, MiniC, PDF, Bild, Hex-Editor, CAD und CAD Werkstatt beginnen in `C:\BENUTZER\<Name>\EIGENE` statt in `C:\WIN95OS`.
- **Spielstände auch in den losen Spielen** (ab v0.3.5): `AMEISEN.ELF` (`.AMS`) und `KOMMANDANT.ELF` (`.KMS`) speichern nach `C:\BENUTZER\<Name>\EIGENE\SPIELSTAENDE`.
- **Systemzeiger in den 3D-Programmen** (ab v0.3.5): Ameisen 3D, Fahrzeug 3D (ab Paket 1.2), Würfelwerk (ab Paket 1.4) und die 3D-Vorlage im SDK zeigen die vorhandenen Zeiger aus Systemsteuerung → Maus.
- **3D für eigene Programme** (ab v0.3.5): das Programm-SDK enthält den 3D-Zeichner in Software (`userlib/dreid.h`) mit einer Vorlage (`programm-sdk/vorlage/dreidprobe.c`).
*(ELF-basierte Beispielprogramme in `userprog/`: Kalender (neu, siehe KALENDER_STATUS.md), Block Dash (Sprung- und Hindernisspiel, siehe SPIELE_STATUS.md), Kommandant (Echtzeitstrategie, siehe SPIELE_STATUS.md), Ameisenreich (Ameisenkolonie in Echtzeit, siehe SPIELE_STATUS.md), Fahrzeug (3D-Weichkoerper-Fahrphysik, siehe SPIELE_STATUS.md), Hello, Minesweeper, Solitaire, Rechner, Notepad, Widgettest — dienen v. a. als SDK-Beispiele für die C:\Programme-Laufzeit)*
- Taskleisten-Uhr: Sekunden wahlweise (Systemsteuerung > Datum/Uhrzeit, Vorgabe aus; ab v0.3.4, in QEMU geprueft)
- Zeitmesser (\Programme\ZEITMESSER.ELF, ab v0.3.4, in QEMU geprueft): Stoppuhr mit Runden (als TXT speicherbar), bis 6 Timer, bis 8 Wecker, Weltuhr mit bis zu 7 Orten. Laeuft minimiert weiter; nach dem Beenden sind Stoppuhr und Timer weg. Wecker wecken nicht aus dem Standby.
- Doppelklick auf die Taskleisten-Uhr oeffnet Datum/Uhrzeit (ab v0.3.4)

## Drucken
- **Netzwerk/IPP-AirPrint**: eigener minimaler PDF-Erzeuger (`pdf_schreiben.c`), RFC-8010-IPP-Request von Hand kodiert, per HTTP-POST verschickt
- **USB/PCL**: erkennt USB-Druckerklasse 0x07/0x01, sendet rohen PCL-Job über Bulk-Transfer
- Systemsteuerung-Applet „Drucker", „Drucken"-Menüpunkt in Notepad/WordPad
- Validiert gegen echte externe Werkzeuge (qpdf, pdftotext, pypdf, eigener unabhängiger Python-IPP-Parser) statt nur eigener Logik zu vertrauen

## Systemwerkzeuge & Sicherheit
- Maus-Seitentasten (Taste 4/5: Browser zurueck/vor, Explorer eine Ebene hoeher, siehe SEITENTASTEN_STATUS.md)
- Batchdateien `.BAT`/`.CMD` (Interpreter `batch.c`, siehe BATCH_STATUS.md): goto, if, for, set, call, Doppelklick im Explorer; ohne Klammerbloecke/else
- Benutzerkonten (PBKDF2-HMAC-SHA256-Kennwoerter, Kontoarten mit Rechten, siehe KONTEN_STATUS.md und WARNSTUFEN_STATUS.md; Login/Ersteinrichtungs-Assistent, Profile unter `C:\BENUTZER\<Name>\`), Sicherheitsstufen
- **Manifest & Integritätsprüfung** (`manifest.h/.c`): CRC32-gehashtes Manifest mit Selbstprüfsumme, `Systemprüfung`-Programm (zeilenweise ankreuzbare Reparatur, nie automatisch), **jetzt auch mit „Zusätzlich"-Erkennung** für nicht im Manifest gelistete Dateien (rein informativ)
- **Update-Mechanismus**: austauschbare Quelle (lokaler Ordner **und** Netzwerk/HTTP), Änderungsliste vor jeder Aktion, Re-Verifikation nach dem Kopieren, eigener „Updates"-Deaktivieren-Schalter; erneuert nach dem Einspielen von KERNEL.BIN/BOOTX64.EFI (und BOOTMGR.EFI) die Prüfsummen (.SUM) selbst, damit beim nächsten Start keine Prüfsummen-Warnung kommt; erneuert nach dem Einspielen von KERNEL.BIN/BOOTX64.EFI und BOOTMGR.EFI die Prüfsummen selbst (kein Prüfsummen-Dialog beim nächsten Start); vor dem Einspielen von Kernel/Startdateien erscheint eine Warnung (sagt nur, was passieren kann). Der Loader prüft beim Start auch BOOTMGR.EFI gegen BOOTMGR.SUM
- Sicherung/Backup: mehrere datierte Sicherungen verwaltbar, gezielte Datei-Wiederherstellung aus einer beliebigen oder der jüngsten Sicherung
- **Eigenes Treibersystem (`C:\TREIBER`)**: eigenes 80-Byte-Header-Format + CRC32 + eigene Relocation-Tabelle, Klasse 1 (Eingabe) und Klasse 2 (Blockgerät) vollständig, **jetzt mit Unterordner-Unterstützung**, Ein-Boot-Only-Sicherheitsschalter (verhindert Boot-Loop bei defektem Treiber), eigenes SDK (`treiber-sdk/`) zum Bauen/Testen außerhalb des Kernels
- Secure Boot: eigenes Zertifikat + Authenticode-Signierung als Build-Schritt (auf echter Hardware getestet)
- Bootmanager: Secure-Boot-Blockade beim Chainload wird mit Klartext erklaert (Details auf Tastendruck D)

## Installer
- Startet wie ein Live-Linux-Stick (Installieren vs. Live-System ausprobieren)
- Erkennt Zielplatten, formatiert (eigenes `mkfs.fat32`), kopiert System + Programme mit Fortschrittsanzeige, macht die Zielplatte bootfähig (inkl. Bootmanager)
- End-to-End in QEMU getestet (echte NVRAM-Bestätigung); echter GUI-Klick-Testlauf bleibt eine bekannte QEMU-Einschränkung

---

## Was fehlt / bekannte Grenzen

- **Keine reale Hardware-Bestätigung** für: WLAN (RTL8822BE/MT7922/WPA2), Drucker (weder USB noch IPP-Server in der Sandbox erreichbar), Laptop-Deckelschalter-Fix
- Kein mDNS/Auto-Erkennung für Netzwerkdrucker, kein TLS/IPPS beim Drucken
- Bildschirmfoto: Win+S, Druck-Taste oder Startmenue, Auswahlrechteck aufziehen, speichert BMP im Bilderordner des Benutzers (C:\BENUTZER\<Name>\EIGENE\BILDER) und legt es in die Zwischenablage (BILDSCHIRMFOTO_STATUS.md)
- Browser: Formularfelder (Eingabe-/Suchzeilen, Auswahl, Haekchen; GET/POST) ja; JavaScript mit QuickJS (ES2023, Klassen/Promises/async/Module/Regex/Gleitkomma, DOM und Ereignisse, externe Skripte; siehe BROWSER_STATUS.md Nachtrag 8) plus fetch/XMLHttpRequest, Cookies (dauerhaft, `HttpOnly`/`Secure`/Domain/Pfad, kein SameSite) und dauerhaftem localStorage (Nachtrag 9) - Canvas 2D und SVG (eigener Vektorkern mit Mustern, Markern, Masken, Filtern, Text auf Pfad, SMIL-Animation und foreignObject; siehe BROWSER_STATUS.md Nachtrag Canvas/SVG und SVG-Runde) - WebGL 1.0 und 2.0 (Software-Rasterizer, eigener GLSL-Interpreter; siehe BROWSER_STATUS.md Abschnitt WebGL 2.0) - WebGPU (navigator.gpu: Compute, Texturen, Sampler, Render-Pipelines mit Software-Rasterizer, Passes, Bundles, 4x MSAA, Canvas-Kontext `webgpu`, Okklusions-/Zeitstempel-Abfragen, Alpha-to-Coverage; eigener WGSL-Compiler/Interpreter ohne JIT, mehrkernig; siehe Abschnitte WebGPU Stufe A, B und C) - aber ohne Shadow DOM, WebSocket: Seiten wie Google-/Gmail-Anmeldung bleiben nicht zugesagt; keine Bilder in WebP/AVIF/progressivem JPEG (Platzhalter mit alt-Text), SVG und data:-Bilder gehen
- QEMU-GUI-Mausklicks strukturell unzuverlässig — mehrere Features (Installer-Wizard, Bootmanager-Feinheiten) daher nur per Code-Review statt echtem Klicktest geprüft
- WLAN nur WPA2-Personal (kein WEP/TKIP/Enterprise/WPA3)
- Kein Sound/Multimedia (Phase 10a) — bislang übersprungen zugunsten von Produktivität/Drucker
- Notbremse (Boot-Watchdog) architektonisch geschwächt seit Entfernen des direkten Interrupt-Context-Task-Switch (siehe Archiv) — echte Absicherung läuft über lokale Treiber-Timeouts, nicht über die Notbremse selbst

- Browser: Bilder werden im Hintergrund nachgeladen (Oberflaeche bleibt bedienbar); progressive JPEGs werden dargestellt.

- Hohe Aufloesungen: memcpy/memset per `rep movsb/stosb`, Flaechenfuellung per `rep stosl`, Fensterpuffer-Kopien zeilenweise per memcpy, Bildschirm-Vergleich in 8-Byte-Schritten (Messung PC: 1920x1080-Kopie 3,3 ms -> 0,6 ms). Weiterhin kein Dirty-Rect-Tracking im Fenstermanager (Gesamt-Neuzeichnen bei jeder Aenderung).

- MiniC: Treiber fuer C:\TREIBER schreiben (Strg+T, .W95D, Klasse 3): Bytecode laeuft in einer Ganzzahl-VM im Kernel (Eingabe- und Blockgeraete, Ports, PCI); in QEMU getestet, nicht auf echter Hardware. Neue Bit-Funktionen band/bor/bxor/shl/shr/bnot auch in normalen MiniC-Programmen.

- Festplattenverwaltung: grafisches diskpart in der Systemsteuerung (Partitionen anlegen/formatieren/loeschen, Laufwerksbuchstaben), siehe DISKPART_STATUS.md
- Geraeteverschluesselung: Festplatten-Applet > Verschluesselung... (AES-256-XTS, Kennwort/Schluesseldatei/Wiederherstellungsschluessel, absturzsicher an Ort und Stelle), siehe VERSCHLUESSELUNG_STATUS.md; Tresor (verschluesselte Container-Datei C:\TRESOR.W95) ueber Festplatten > Tresor...

- Explorer "Arbeitsplatz": je Laufwerk "x frei von y" plus Belegungsbalken (rot bei 0 frei). Netzlaufwerke/nicht lesbar: "Platz unbekannt". Einfuegen (Strg+V/Kontextmenue) prueft vorher, ob der Platz auf dem Ziellaufwerk reicht; wenn nicht, wird nichts begonnen und genau gesagt, wieviel gebraucht wird und wieviel frei ist (Ausschneiden braucht den Platz zeitweise doppelt: erst kopieren, dann Quelle loeschen). Neue API: vfs_laufwerk_platz(), vfs_platz_fuer_pfad(), vfs_baum_bedarf(). Beim Aktualisieren (F5) wird neu gelesen.

- Virenscanner: Systemsteuerung > "Win95OS Sicherheit". Musterabgleich (Bytefolgen, Groesse+CRC-32) gegen EICAR-Test + C:\WIN95OS\VIRENSIG.TXT; Treffer ankreuzbar, nichts passiert von selbst; Quarantaene (C:\QUARANTAENE, zurueckholbar) oder Loeschen nach Rueckfrage. Kein Treffer heisst nicht "sicher" (steht im Fenster). Siehe VIRENSCANNER_STATUS.md

- Bootmanager-Shell (Textmodus): Bildschirm zurueckblaettern mit Pfeil hoch / Bild hoch (500 Zeilen); letzte Befehle mit Pfeil links/rechts. GUI-Konsole unveraendert. Siehe BOOTMANAGER_STATUS.md

## 08.10.2026: Bildschirmschoner-/Toene-Einstellungen ueberlebten keinen Neustart
Ursache: bildschirmschoner_laden() und systemklaenge_laden() liefen in kernel.c VOR dem Mounten von C: (BSCHIRM.DAT/TOENE.DAT waren beim Laden nie lesbar -> Vorgaben). Speichern funktionierte. Fix: beide Aufrufe nach dem Mounten von C:.

## Reparaturmodus im Live-Medium (08.10.2026)
- Startauswahl: Knopf "Reparieren"; Systemsteuerung: "Win95OS Reparatur". Findet installierte Systeme auf anderen Platten,
  bietet Startprotokoll, Dateisystem pruefen, Systemdateien erneuern, Boot-Eintrag neu anlegen, Sicherung zurueckspielen,
  Einstellungen zuruecksetzen — jeweils mit ehrlicher Beschreibung vorab, der Nutzer entscheidet. Siehe REPARATUR_STATUS.md.
- ATA-Treiber: Datenverlust beim Kopieren zwischen zwei IDE-Platten am selben Kanal behoben.

- Explorer: Extras > "Kopien pruefen" (Haken, wird in C:\WIN95OS\SYSTEM\EXPLORER.DAT gemerkt): liest jede kopierte Datei zurueck und vergleicht sie mit dem Original; bei Abweichung wird die Kopie entfernt und Datei benannt. Standard: aus (Kopieren dauert dann laenger).
- Explorer: Arbeitsplatz zeigt "fast voll" (weniger als 10 % frei) am Laufwerk; nach dem Einfuegen nennt ein Hinweis den Stand, wenn das Ziel fast voll ist (nur Feststellung).
- Explorer: Kontextmenue/Extras "Mit Win95OS Sicherheit pruefen" prueft die markierte Datei oder den markierten Ordner (Muster aus VIRENSIG.TXT inkl. eigener Eintraege).

- Erweiterte Sicherung (Systemsteuerung > Wiederherstellung > "Erweiterte Sicherung..."): 1. nur Kernel + Bootloader, 2. ganze Platte C: (vorher Groesse + freier Platz, "Trotzdem sichern"/"Abbrechen", keine Empfehlung), 3. manuell (Haekchen im Ordnerbaum, Auswahl wird nicht gemerkt). Ablage auf derselben Platte: C:\WIN95OS\SICHERUNGEN\<JJJJMMTT_HHMMSS>\DATEN\... + STAND.TXT (zuletzt geschrieben = Vollstaendigkeitsmarke). Beliebig viele; Loeschen nur auf Klick. Zurueckspielen im Bootmanager: Wiederherstellung > "Erweiterte Sicherung zurueckspielen" (jede einzeln; alles oder Auswahl der obersten Ebene). Bootmanager-Info zeigt die Anzahl.
- Fix: fat32_mkdir erkannte bestehende Ordner mit langem Namen nicht (nur 8.3-Suche) und legte Duplikate an; jetzt fat32_find_any.

- Bootmanager: eigenes Menue "Reparatur..." (Text: Eintrag + Taste P; GUI: Knopf "Reparatur (P)"): Startprotokoll, Systemdateien pruefen (.SUM, nur lesen), Lesetest aller Dateien (nur lesen), Systemdateien aus der letzten funktionierenden Version erneuern, Boot-Eintrag neu anlegen, Ordner Programme aus einer erweiterten Sicherung wiederherstellen (Sicherung waehlen, Merge: vorhandene gleichnamige Dateien werden ersetzt, Rest bleibt).
- Live-Medium-Reparaturmodus: neue Aktion "Ordner Programme wiederherstellen" (gleiche Logik; nur Sicherungen mit Ordner Programme, "Nur Kernel + Bootloader" enthaelt ihn nicht).

- Start: Findet der Kernel den Startstick ueber USB, kann das Dateisystem aber nicht einhaengen (Intel-Befund 08.10.), wird jetzt das RAM-Abbild des Bootloaders als C: genommen (Aenderungen nur im RAM, Meldung sagt das). Vorher hatte der "echte" Stick Vorrang, auch wenn er unlesbar war.

- **Geraete-Manager: Kategorie "Unbekannt"** — alle PCI-Geraete, die kein Treiber uebernommen hat, erscheinen mit
  `[Hersteller:Geraet]`, Herstellername (kleine Tabelle) und Klasse, Status "kein Treiber" (z.B. USB-EHCI/OHCI, WLAN-Karten,
  SD-Leser, GPUs ohne eigenen Treiber). PCI-Bruecken werden zu einer Zeile zusammengefasst. Die Treiber melden ihre Geraete
  ueber `pci_beanspruchen()`; PCI-Liste 64 -> 256, Treiberverzeichnis 64 -> 128. Fenster jetzt mit Bildlaufleiste (Pfeile, Spur, Mausrad).
- **Haenger-Diagnose** (Geraete-Manager > Ansicht > "Details ein/aus"): misst, wo die Hauptschleife Zeit verbringt
  (Stockungen ab 200 ms mit Ort, z.B. "Mausklick/-bewegung"). Rein beobachtend, standardmaessig verborgen.

- **USB-Speicher robuster (usb_msc.c)** — Stick mit Partitionstabelle (MBR oder GPT) wird jetzt eingehaengt (vorher nur "FAT32 direkt ab Sektor 0",
  daher blieb ein normal partitionierter Stick ohne Laufwerksbuchstaben); doppelt vorhandene Partitionen (die Boot-Partition ist schon C:) werden nicht
  noch einmal eingehaengt. CBW/CSW/Daten laufen ueber einen 64-KB-ausgerichteten DMA-Puffer in Stuecken von hoechstens 32 KB (kein Transfer ueber eine
  64-KB-Grenze - echte xHCI-Controller vertragen das nicht immer). Bis zu 3 Versuche pro Kommando mit Entstallen und Bulk-Only-Reset-Recovery.
  Zwei Fehlschlaege in Folge: "antwortet nicht" - fuer 3 s kommt jeder Zugriff sofort mit Fehler zurueck statt jedes Mal neu zu warten.
  Geraete-Manager (Laufwerkcontroller): "usb0: 14 GB, D:E:" bzw. "antwortet nicht (n Fehler)". `usb_msc_geraet_entfernt()` fuer spaeteres Hot-Plug.

- **USB Hot-Plug + echtes Bulk-Zeitlimit** — `usb_hotplug_tick()` (Hauptschleife, alle 250 ms): erkennt Einstecken/Abziehen an Root-Ports UND Hub-Ports
  (entprellt ueber zwei Abfragen), richtet neue Geraete ein (Stick -> Laufwerksbuchstabe, Tastatur/Maus/Drucker) und raeumt abgezogene weg
  (Buchstaben aushaengen, Slot freigeben, Adresse und Listenplatz wiederverwenden). Ein Geraet, dessen Einrichtung scheitert, wird nicht endlos neu
  versucht (erst nach Abziehen/Einstecken). xhci.c: neue Operation `geraet_entfernen` (Disable Slot); der Bulk-Transfer wartet jetzt 1 s (IN) bzw. 2 s (OUT)
  nach dem Zeitstempelzaehler statt 5 Mio. Schleifendurchlaeufe (die auf schnellen CPUs nur wenige Millisekunden waren). Die DMA-Seiten abgezogener Geraete
  werden nicht zurueckgegeben (einige KB je Ein-/Ausstecken). In QEMU getestet: Root-Port und Hub-Port, Stecken/Ziehen/Wiederstecken.

- **USB 2.0 (EHCI) und USB 1.1 (OHCI)** — neue Treiber `ehci.c` und `ohci.c` neben xHCI/UHCI. EHCI: Control/Bulk/Interrupt, Hubs mit Transaction Translator,
  BIOS-Uebergabe, Full-/Low-Speed-Geraete an Root-Ports werden an den Companion-Controller abgegeben. OHCI: Control/Bulk/Interrupt fuer Full-/Low-Speed
  (Tastatur, Maus, Hubs, Sticks), Hot-Plug. `usb_mux.c` fasst mehrere Controller-Arten (xHCI/EHCI/OHCI) zu einem Satz zusammen (Ports durchnummeriert,
  Adresse -> Controller); mit nur einer Art wird er nicht benutzt. UHCI bleibt Rueckfall, wenn weder xHCI, EHCI noch OHCI da ist (nur Control).
  Grenzen: kein Interrupt-Betrieb (Abfrage), EHCI/xHCI-Port-Umschaltung (XUSB2PR) auf Intel-Boards nicht behandelt, UHCI-Companions werden nicht bedient.
  In QEMU getestet: EHCI allein, OHCI allein (inkl. Hub dahinter, Hot-Plug), xHCI+EHCI, EHCI+OHCI-Companion, xHCI allein unveraendert; auf echter Hardware nicht.

- **USB-Ethernet (CDC-ECM)** — `usb_net.c`: USB-Netzwerkadapter mit CDC-ECM (auch wenn ECM erst die 2. Konfiguration ist, z.B. Realtek RTL8153) melden sich
  als Netzwerkkarte "usb0".."usb2" an (Geraete-Manager: Netzwerkadapter, "USB-Ethernet (CDC-ECM)"), funktionieren mit DHCP/Ping/Browser wie jede andere Karte
  und verschwinden beim Abziehen wieder (netdev_entfernen; Platz wird beim erneuten Einstecken wiederverwendet). Grundlage: neue optionale Operationen
  `bulk_in_starten/bulk_in_ergebnis` (nicht blockierender Bulk-IN-Empfang) in xhci.c (rein additiv, Event-Weiterleitung um einen Zweig erweitert), ehci.c,
  ohci.c und usb_mux.c. netdev_init() ist jetzt wiederholungssicher (USB startet vor dem Netzwerk). Offline-Modus des Bootmanagers: USB-Netzwerk bleibt aus.
  Grenzen: nur ECM - NICHT RNDIS, CDC-NCM (z.B. ASIX AX88179 im NCM-Modus) und herstellereigene Protokolle (RTL8152 vendor, ASIX vendor); Linkstatus-Meldungen
  des Adapters werden nicht ausgewertet (immer "verbunden"). In QEMU getestet (usb-net an xHCI und OHCI: DHCP + Ping, Hot-Plug, Wiedereinstecken; Bulk-
  Empfang an EHCI/OHCI/xHCI zusaetzlich mit einem USB-Stick geprueft); auf echter Hardware nicht.

- **USB-Audio (Audio Class 1, Wiedergabe)** — `usb_audio.c`: USB-Lautsprecher/Headsets mit AudioStreaming (PCM 16 Bit, 1 oder 2 Kanaele, Isochron-OUT) melden sich als
  Audio-Backend "USB-Audio" an (Prioritaet 3, also vor HDA/AC'97, solange eingesteckt) und verschwinden beim Abziehen wieder; der beste verbliebene Backend
  wird automatisch aktiv (`audio_backend_entfernen()` in audio.c). Abtastraten, die das Geraet nicht kann, werden auf die naechste unterstuetzte Rate
  umgerechnet (einfach, ohne Filter); Mono<->Stereo wird angepasst; Lautstaerke wird in Software angewendet. Grundlage: neue optionale Operationen
  `iso_out_einrichten/iso_out_queue/iso_out_frei` - xhci.c (rein additiv: eigener Isoch-Ring je Geraet, Abschluss-Events im vorhandenen Event-Zweig) und ohci.c
  (Isochron-ED am Ende der Periodik-Kette, ISO-TDs mit bis zu 8 Paketen). Grenzen: nur Audio Class 1.0 (kein UAC2), nur Wiedergabe (keine Aufnahme/Mikrofon),
  kein 24/32 Bit, nicht an EHCI/UHCI (dort fehlt die Isochron-Unterstuetzung), keine Auswahl zwischen mehreren Ausgabegeraeten (Wahl per Prioritaet),
  Hardware-Lautstaerketasten des Geraets werden nicht ausgewertet. In QEMU getestet (xHCI und OHCI: 441-Hz-Testton ueber WAV-Mitschnitt, Tonhoehe und
  Lautstaerke exakt, keine Aussetzer; Hot-Plug an/ab/an); auf echter Hardware nicht.
- **SD-Kartenleser** (sdhci.c, blk_mount.c, usb_msc.c): (1) Eingebaute Leser nach SD-Host-Controller-Standard (PCI-Klasse 08/05, SDHCI 1.0-3.0, bis 4 Einschuebe,
  Laufwerksnummern 32-35): SD/SDHC/SDXC mit 4-Bit-Bus und 25 MHz, 3,3 V, PIO-Transfer (kein DMA), Kapazitaet aus CSD v1/v2, Auto-CMD12 bei Mehrblock-Zugriffen.
  Karte einlegen/entnehmen wird alle 0,5 s erkannt (Einhaengen mit Laufwerksbuchstaben bzw. Aushaengen; Geraete-Manager-Eintrag "sd0..sd3" zeigt Groesse/Buchstabe).
  Einhaengen ueber das gemeinsame Modul blk_mount.c (FAT32 ab Sektor 0, sonst GPT, sonst MBR 0B/0C/1B/1C/EF). Grenzen: kein MMC/eMMC, keine UHS-Modi (1,8 V),
  kein SDIO, kein DMA, keine Leser, die kein SDHCI sprechen (z.B. Realtek-PCIe-Leser RTS5xxx, viele aeltere Ricoh/O2-Modelle im Vendor-Modus). In QEMU getestet
  (sdhci-pci + sd-card: Erkennen, Einhaengen, Lesen, Schreiben mit Kontrolle des Abbilds); Entnehmen im Betrieb ist in QEMU nicht pruefbar (kein SD-Hot-Plug), der
  Code dafuer ist ungetestet. Auf echter Hardware nicht getestet.
  (2) USB-Kartenleser (usb_msc.c): Get-Max-LUN, je Einschub eine eigene Einheit (bCBWLUN), Laufwerke entstehen erst, wenn eine Karte steckt; leere Einschuebe und
  Wechseldatentraeger (INQUIRY "removable") werden einmal pro Sekunde per TEST UNIT READY beobachtet (Sense 3A = kein Medium, 28 = Medium gewechselt -> aushaengen,
  danach ggf. neu einhaengen). Normale Sticks werden nicht abgefragt. Alle SCSI-Kommandos teilen sich den DMA-Puffer, jetzt mit Sperre. Weiterhin nur vier
  USB-Laufwerksnummern (8-11) gleichzeitig. In QEMU getestet: Leser ohne Karte beim Start, Karte einlegen, Karte entnehmen, erneut einlegen (usb-storage removable=on);
  Multi-LUN-Geraete lassen sich in QEMU nicht nachbilden (meldet immer Max-LUN 0), dieser Zweig ist ungetestet.
- **Bluetooth (USB-Adapter, HCI-Transport)** — `bt_core.c`, `bt_hci.c`, `bt_l2cap.c`, `bt_sdp.c`, `bt_pair.c`, `bt_smp.c`, `bt_crypto.c`, `bt_gatt.c`, `bt_hid.c`, `bt_a2dp.c`, `bt_sbc.c`, `bt_store.c`, `bluetooth_ui.c`
  (Systemsteuerung > Bluetooth; Geraete-Manager-Eintraege "bluetooth", "btaudio", "bthidN"). Funktionen: Suche (Classic-Inquiry und LE-Scan), Koppeln nur auf Knopfdruck
  (60-s-Fenster), Classic: SSP "Just Works" und PIN-Dialog, HID (Maus/Tastatur, Boot- und Report-Protokoll); LE: SMP Legacy und Secure Connections (P-256), GATT-Client,
  HID over GATT (Report Map, Report Reference, Benachrichtigungen); Audio: A2DP-Quelle mit eigenem SBC-Encoder (44,1/48 kHz, Stereo/Joint, 16 Bloecke, 8 Subbaender,
  Bitpool bis 53; bitgenau gegen libsbc/ffmpeg geprueft) als Audio-Backend "Bluetooth" (Prioritaet 4). Taskleisten-Symbol (nur wenn ein Adapter bereit ist; grau = nichts verbunden, blau = Verbindung aktiv; Klick oeffnet das Bluetooth-Fenster; Tray jetzt 144 px breit). Gekoppelte Geraete: C:\SYSTEM\BLUETOOTH.CFG.
  Grenzen: nur Adapter ohne nachzuladende Firmware (Intel/Realtek/Broadcom/MediaTek-Karten, die ein Firmware-Bild brauchen, sind NICHT abgedeckt); Schluessel liegen
  unverschluesselt in der Datei; kein AVRCP (keine Tasten am Kopfhoerer), kein HFP/Headset-Mikrofon, kein SBC-Bitpool-Wechsel waehrend der Wiedergabe, nur SBC;
  LE-Geraete verbinden sich nach Neustart nur per "Verbinden" (kein Auto-Reconnect), eingehende Verbindungen gekoppelter Classic-Geraete werden angenommen;
  SDP-Pruefung der Senke vor A2DP wird uebersprungen. Aenderung an xhci.c: Interrupt-Berichtspuffer 8 -> 64 Byte, Laenge je Endpunkt (fuer HID-Berichte > 8 Byte).
  Getestet ausschliesslich in QEMU mit einem selbstgebauten USB-Dongle (usbredir) und Google Bumble als Gegenstelle: Suche, Koppeln, Classic-HID, LE-HID (SC und
  Legacy), A2DP-Datenstrom, Trennen/Entfernen, gleichzeitig Audio + LE-Maus. NICHT testbar mit diesem Aufbau: Wiederverbinden mit gespeichertem Classic-Schluessel
  (Bumbles Controller fragt nie nach dem Schluessel), echte Funkstrecke, echte Adapter. Auf echter Hardware nicht getestet.
- **Framebuffer als Write-Combining (PAT)** — `fb_wc.c`, `framebuffer.c`: Der Bootloader bildet den Framebuffer als normalen Speicher ab; der wirksame Speichertyp hing deshalb von den MTRRs der
  Firmware ab (oft UC im PCI-Fenster = jeder Schreibzugriff eine eigene Bus-Transaktion, Vollbild-Kopie in Sekunden). Jetzt wird PAT-Eintrag 4 auf WC gestellt und die Framebuffer-Seiten werden als
  4-KB-Seiten mit PAT-Bit abgebildet (vor dem Start weiterer Kerne; jeder weitere Kern setzt den PAT-MSR selbst). MTRRs werden bewusst nicht angefasst: nach Intel SDM (Tab. 11-7) ueberstimmt PAT-WC
  MTRR-UC/WB. Dazu kopiert `vram_kopieren()` jetzt mit `rep movsq` (fortlaufende Schreibzugriffe, die WC zu 64-Byte-Buendeln zusammenfasst). Der Geraete-Manager-Eintrag "display" zeigt den Typ
  ("Write-Combining (PAT), Firmware-MTRR UC") und eine Messung der Schreibgeschwindigkeit (16 Zeilen, Inhalt unveraendert zurueckgeschrieben); serielle Zeile "[fb] ...". Rueckfaelle: CPU ohne PAT,
  nicht seitenausgerichteter Framebuffer oder nicht uebernommener PAT-Wert lassen alles wie vorher (mit Rueckbau der Seiten). Grenzen: In QEMU ist der Framebuffer gewoehnlicher Speicher - dort ist nur
  Funktion (Boot, Bild, Zweitkern) pruefbar, die Messung zeigt RAM-Tempo. Ob ein echter Rechner dadurch schneller wird, zeigt nur seine Messung im Geraete-Manager. Auf echter Hardware nicht getestet.
  Keine Aenderung an xhci.c.
- **Tastaturlayouts, Sondertasten, Latin-1/Euro-Schrift** — `kbd_layouts.c` (generiert aus xkb), `keyboard.c`, `tastcfg.c`, `usb_hid.c`, `font.c`, `font_gross.c`, Systemsteuerung > Tastatur:
  Gemeinsame Tastenschicht fuer PS/2 (Set 1, E0/E1) und USB/Bluetooth-HID (Usage -> Set-1-Tabelle). 19 Layouts (Auswahl in Systemsteuerung > Tastatur, OK speichert systemweit in
  C:\WIN95OS\SYSTEM\TASTATUR.CFG "LAYOUT=..", wird vor der Anmeldung geladen; Abbrechen stellt das alte Layout wieder her; Vorgabe bleibt Deutsch - eine Aenderung wirkt auch auf die Tasten
  bereits gesetzter Kennwoerter). Je Taste 4 Ebenen (normal, Shift, AltGr, Shift+AltGr), Totzeichen mit Kompositionstabelle, Feststell-/Num-Taste, Ziffernblock-Komma, Windows-Taste oeffnet das
  Startmenue, F1-F12/Pos1/Ende/Einfg/Entf/Pfeile an Programmfenster. USB-Tastaturen: Druck/Loslassen per Berichtsvergleich, Selbstwiederholung per Software. Schrift 8x16 und 16x24 um
  Latin-1 und Euro erweitert; Texteingabe in Dialogen (widgets.c) und Paint-Textwerkzeug akzeptieren sie.
  USB-Tastatur-LEDs (Num/Feststell) werden per SET_REPORT gesetzt; dafuer wurde xhci.c geaendert: `control_transfer_kern()` verwirft fremde Ereignisse (Tastatur-/Mausberichte waehrend eines Steuertransfers) nicht mehr, sondern gibt sie an `fremdes_event_weiterleiten()` (vorher geriet der Interrupt-Ring aus dem Takt und die Tastatur blieb stumm). In QEMU mit mehrfachem Umschalten getestet; echte LEDs nicht sichtbar.
  Grenzen: Alt wird nicht
  ausgewertet (keine Alt-Codes); Tabellen stammen aus xkb und sind nicht Windows-genau; ausser Deutsch und US nicht einzeln getestet; einzelne Eingabefelder (Editor, WordPad, Shell, Konsole,
  Anmeldung) nicht systematisch auf Latin-1 geprueft. Nur in QEMU getestet, echte Tastaturen nicht.
- **Systemsprache Deutsch / English (International)** — `sprache.c`, `sprache_tab.c` (generiert, ~2.170 Eintraege), `sprache.h`, Systemsteuerung > Sprache (neues Symbol; die Systemsteuerung zeigt jetzt 4 statt 3 Spalten, damit 28 Symbole ins Fenster passen):
  Deutsch bleibt Vorgabe. Auswahl wirkt sofort als Vorschau, Abbrechen stellt zurueck, OK speichert systemweit in C:\WIN95OS\SYSTEM\SPRACHE.CFG ("SPRACHE=EN"), geladen vor der Anmeldung.
  Technik: `tr(text)` uebersetzt beim ZEICHNEN ueber eine nach Schluessel sortierte Tabelle (Deutsch -> Englisch); fehlt ein Eintrag, bleibt der deutsche Text. Eingehaengt in die Zeichen-/Textfunktionen von Fenstern,
  Menues, Knoepfen, Dialogen (widgets.c, wm.c, programme.c, paint.c, dialog.c, dateisuche.c, desktop.c, taskmgr.c, Explorer-Spalten) und in den Text-Systemaufruf der Benutzerprogramme (ELF: Spiele, Tabelle, Textverarbeitung, CAD, Hex-Editor, MiniC usw.).
  Zusammengesetzte Texte ("Punkte: 12", "5 Termine") werden ueber Vor-/Nachsatz uebersetzt (Schluessel, die auf ':' oder Leerzeichen enden bzw. mit Leerzeichen beginnen); der veraenderliche Teil bleibt.
  Grenzen: Nicht uebersetzt sind Boot-Meldungen und Diagnosezeilen, die Shell/Konsole, die Hilfe-Texte, Browser-Seiteninhalt, Beispielprogramme von MiniC, Dateinamen und Texte, die ein Programm frei zusammensetzt (nur Teile werden getroffen).
  Die Uebersetzungen stammen von mir und sind nicht von Muttersprachlern geprueft; Englisch ist teils laenger als Deutsch (manche Knoepfe/Zeilen koennen knapp werden). Nur QEMU getestet (Systemsteuerung, Startmenue, Geraete-Manager, 2048).
  Nicht jede Anwendung wurde einzeln durchgesehen. Fehlende Eintraege meldet das System bei englischer Sprache auf COM1 ("[sprache] fehlt: ...") - nicht sichtbar fuer Benutzer.
- **Mikrofon-Aufnahme (Intel HDA) und Rekorder** — `hda.c` (Abschnitt Aufnahme), `audio.c/.h` (audio_record_*), Systemaufrufe 160-163 (`syscall_gui.c`, `userlib/w95lib`), `userprog/rekorder.c` (REKORDER.ELF im Ordner Programme):
  Eigener Aufnahmepfad neben der Wiedergabe: Eingangs-Stream-Deskriptor 0, eigener Ringpuffer, Stream-Nr. 2. Beim ersten Oeffnen wird ein Eingangs-Pin gesucht (zuerst Mikrofon, dann Line-In, mit Anschluss
  und Eingabefaehigkeit), per Pfadsuche ein ADC dazu gefunden und der Pfad geschaltet (Verbindungswahl, Eingangsverstaerker ~60 %, Pin als Eingang, Mikrofon mit 80-%-Vorspannung falls der Pin sie kann).
  Hardware nimmt immer 16 Bit Stereo mit 48000 (sonst 44100/96000/...) Hz auf; Wunschrate und Mono werden in Software umgerechnet (naechster Abtastwert, Mono = Mittelwert). Lesen blockiert nie.
  Rekorder: Aufnehmen/Stopp, Pegelanzeige mit Spitzenmarke, Verlauf, Dauer/Groesse, Rate (8000/16000/22050/44100/48000), Mono/Stereo, Speichern als WAV (Dateidialog), Neu; jede Taste auch als Knopf
  (R, S/Leertaste, Strg+S, N, M, F). Aufnahme liegt im Arbeitsspeicher (bis 16 MB). Wiedergabe: gespeicherte WAV-Dateien oeffnet die Medienwiedergabe (der Rekorder spielt nicht selbst ab).
  Grenzen: nur Intel HDA mit analogem Codec (kein HDMI, kein AC'97, USB-Kamera-Mikrofon nur als Ersatz, wenn kein HDA-Eingang da ist (siehe unten), kein Bluetooth-Headset-Mikrofon); keine Verstaerkungs-/Quellenwahl in der Oberflaeche; eine Aufnahme gleichzeitig
  (ein neues Programm uebernimmt den Eingang). In QEMU getestet (intel-hda + hda-duplex): Eingang gefunden, Aufnahme laeuft in Echtzeit, WAV gueltig (Laenge/Format stimmen) - die QEMU-Quelle liefert
  nur Stille, ob echter Ton richtig ankommt (Pegel, Vorzeichen, Verstaerkung, Pin-Wahl bei Realtek-Codecs) ist NICHT geprueft. Auf echter Hardware nicht getestet.
- **USB-Kamera (UVC) und Kamera-Programm** — `uvc.c/.h` (Treiber), `xhci.c` (Isochron-IN), `usb.c/.h` (Einhaengen), `vmm.c`/`idt.c`/`userspace.c` (Hochspeicher-Nachzieher), Systemaufrufe 164-168 (`syscall_gui.c`, `userlib/w95lib`), `userprog/kamera.c` (KAMERA.ELF im Ordner Programme), `userlib/bilddec.h` (Standard-Huffman-Tabellen):
  Treiber: erkennt UVC-Geraete (Schnittstellenklasse 0x0E oder IAD-Geraet), liest Formate/Aufloesungen/Bildraten (MJPEG und unkomprimiertes YUY2), waehlt per Probe/Commit (SET_CUR/GET_CUR, Laenge nach bcdUVC 26/34/48 Byte)
  eine passende Alternativeinstellung (kleinste mit genug Nutzlast), reicht sie beim xHCI an und schaltet um. Passt die Bandbreite nicht, wird mit halber Bildrate (bis zu 3 Mal) erneut verhandelt. Pakete werden im
  Hauptschleifentakt abgeholt (`uvc_tick`), UVC-Kopf ausgewertet (FID/EOF/Fehlerbit), Bilder in zwei 4-MB-Puffern zusammengesetzt; defekte Bilder (MJPEG ohne EOI, YUY2 zu kurz) werden verworfen und mitgezaehlt.
  Auf COM1 alle 5 s "[uvc] Bilder/Pakete/verworfen". Steuern per xHCI-Isochron-IN: eigener 255-Plaetze-Ring je Geraet, Abschluss-Event je Paket, Start-ASAP-Bit (kein Frame-Zaehlen), Burst/TLBPC fuer HS-Mehrfachtransaktionen
  und SuperSpeed; Endpunkt wird vor dem Umschalten angemeldet (Drop+Add bei Wechsel), Empfang beginnt erst NACH SET_INTERFACE, Abmelden VOR dem Zurueckschalten auf Alternative 0.
  xhci.c-Aenderungen (nur additiv): Event-Ring von 64 auf 256 Eintraege (eine ganze Seite - bis zu 8000 Events/s), neue Felder `iin_*` je Geraet, neuer Zweig in `fremdes_event_weiterleiten()`, Funktionen
  `xhci_iso_in_einrichten/starten/lesen/stoppen`; Isochron-OUT (USB-Audio), Interrupt-, Bulk- und Steuerpfade unveraendert. Neue usb_hc_ops-Eintraege (nur xHCI; ehci/ohci/uhci: NULL -> Kamera dort nicht nutzbar).
  Eigener Fund beim Test: Kernelcode, der aus einem Programmprozess heraus (Systemaufruf) auf nachtraeglich abgebildete Register oberhalb 4 GB zugriff (xHCI-BAR bei 768 GB), loeste einen Seitenfehler aus, weil
  Programmprozesse nur eine Kopie der oberen Tabellenebenen haben. Neu: `vmm_kernel_abbildung_nachziehen()` (aus dem Seitenfehler-Handler, nur fuer Kernel-Zugriffe >= 4 GB) traegt GENAU EINEN PDPT-Eintrag nach
  (PML4-Eintrag 1 ist im Programm der Benutzer-Heap und wird nie ersetzt); `userspace_destroy_address_space()` gibt diese geteilten Tabellen nicht frei. Betrifft damit auch alle anderen Systemaufrufe, die aus einem
  Programm USB-/PCI-Hardware oberhalb 4 GB ansprechen (z.B. USB-Audio aus einem Spiel auf Boards mit hoher BAR).
  JPEG-Decoder (bilddec.h): fehlende DHT-Segmente werden mit den Standard-Huffman-Tabellen (T.81 Anhang K.3) ergaenzt - Kamera-MJPEG hat meist keine (mit Pillow-Bild ohne DHT gegengeprueft: identische Pixel).
  Kamera-Programm: Vorschau (skaliert, Seitenverhaeltnis erhalten), Start/Stopp (Leertaste/S), Foto (F; MJPEG-Modus -> unveraendertes JPG mit eingefuegter DHT, volle Kameraqualitaet), BMP (B; 24 Bit, auch fuer YUY2),
  Aufloesung (M) und Bildrate (R) schalten durch die vom Geraet gemeldeten Modi, Spiegeln (V); jede Taste auch als Knopf; Statuszeile mit Geraet, Modus und gemessener Vorschau-Rate. Standardmodus: kleinster Modus mit
  mind. 640 Pixel Breite (Vorschau wird im Programm dekodiert - hohe Aufloesungen geben weniger Bilder/s).
  Grenzen: nur xHCI; kein Bulk-Streaming, kein H.264/Frame-Based; keine Regler (Helligkeit, Fokus, Zoom, Weissabgleich); (Stand Kamera-Paket: Mikrofon ungenutzt, kein Video - inzwischen nachgeliefert, siehe naechster Eintrag)
  (nur Fotos); Mehrfachkameras: nur die erste. Getestet NUR in QEMU mit einer selbstgebauten virtuellen UVC-Kamera (Python-usbredir-Server `camtest/fakecam.py`: High-Speed, MJPEG 640x480/320x240 ohne DHT, YUY2 160x120,
  Isochron-IN, 3 Alternativen): erkannt, Bild fluessig (~21 Bilder/s im Treiber, 0 verworfen), Modus-/Raten-Wechsel, Stopp/Start, Foto als JPG (mit Pillow gelesen) und BMP, Abziehen im Betrieb ohne Absturz. NICHT geprueft:
  die echte Ugreen-Kamera (andere Deskriptoren, evtl. SuperSpeed/Burst, Eigenheiten), Isochron-Planung auf echten xHCI-Chips (hier QEMU-Emulation; echte Controller koennen z.B. "Missed Service"-Fehler melden),
  Bildqualitaet/Farbe, Last bei hohen Aufloesungen. Auf echter Hardware nicht getestet.
- **Kamera-Mikrofon (USB-Audio-Aufnahme) und Videoaufnahme (AVI)** — `usb_mikro.c/.h` (neu), `audio.c/.h`, `xhci.c`, `usb.c`, `kernel.c`, Systemaufrufe 170-173, `userprog/kamera.c`, `tools/fakecam_uvc.py`:
  Mikrofon: `usb_mikro_pruefen()` (aus dem Einhaengen einer UVC-Kamera) sucht in der Konfiguration eine Audio-Class-1-Streaming-Schnittstelle mit Isochron-IN-Endpunkt (PCM 16 Bit, 1 oder 2 Kanaele, diskrete Raten oder Bereich),
  oeffnet erst bei Bedarf (Endpunkt anmelden -> SET_INTERFACE -> Abtastrate setzen -> Empfang), rechnet Abtastrate und Kanalzahl in Software auf den Wunsch um (naechster Abtastwert, ohne Filter), stoppt in der Reihenfolge
  Endpunkt abmelden -> Alternative 0. Ein reiner Aufnahme-Zusatzeingang der Audio-Schicht (`audio_aufnahme_zusatz_setzen`): der Rekorder nimmt davon auf, WENN der aktive Audio-Treiber (HDA/AC'97) keinen Eingang hat
  (Quelle "USB-Kamera-Mikrofon"); das Kamera-Programm nutzt das Mikrofon direkt (Systemaufrufe `kamera_ton_info/oeffnen/lesen/schliessen`). Ein Nutzer gleichzeitig. Auf COM1 "[mikro] Pakete/Bytes" alle 5 s, solange offen.
  xhci.c-Aenderungen: Isochron-IN ist jetzt je Geraet zweifach (`struct xhci_iin iin[2]`: Bild + Ton gleichzeitig; Suche ueber die Endpunktnummer). WICHTIGER FUND im Test: mit Bild UND Ton blieben beide Datenstroeme
  nach ca. 1 s stehen. Ursache: bei Isochron-IN meldet der Controller bis zu 8000 Events/s; war der Event-Ring (256 Eintraege = 32 ms) beim Abholen voll, gingen Events verloren, und die Abholschleife wartete dann
  endlos auf ein verlorenes Event. Behoben (a) Event-Ring auf 4096 Eintraege (64 KB, 64-KB-ausgerichtet; groesstes erlaubtes Segment) und (b) verlorene Events werden erkannt: ist irgendein spaeterer Platz gemeldet, gilt der
  aktuelle als erledigt (leer) und wird neu bestueckt. Betrifft auch die reine Kamera-Vorschau (dort trat es nur seltener auf) und jeden Controller (Event-Ring ist fuer alle xHCI gross).
  Videoaufnahme (KAMERA.ELF, Knopf "Video" / Taste A): schreibt die MJPEG-Kamerabilder UNVERAENDERT (ohne Neukodierung; fehlende DHT wird je Bild eingefuegt) in eine AVI-Datei (RIFF-AVI 1.0 mit idx1-Index), dazu
  das Kamera-Mikrofon als PCM 16 Bit, 48 kHz, mono (falls vorhanden; sonst ohne Ton, Meldung sagt es). Dateikopf wird am Ende per Seek mit gemessener Bildrate/Laenge ueberschrieben. Aufnahme stoppt bei
  Stopp, Moduswechsel, Kamera stoppen, Programmende oder bei ca. 1,9 GB; Statuszeile zeigt "REC m:ss". Nur MJPEG-Modi (YUY2 braucht einen JPEG-Kodierer; Meldung). Waehrend der Aufnahme wird die Vorschau gedrosselt,
  damit Bilder nicht an der Dekodierzeit haengen bleiben.
  Grenzen: kein Abspielen von AVI in Win95OS selbst (Dateien laufen z.B. in VLC/Windows-Player; ein MJPEG-AVI-Spieler waere ein eigenes Programm); Ton-/Bildabgleich nur ueber die Gesamtdauer (kein Zeitstempel je
  Bild: schwankt die Bildrate stark, driftet der Ton leicht); keine Lautstaerke-/Stummschaltung des Geraetemikrofons (keine Regler, wie vereinbart); nur Audio Class 1 (kein UAC2), nur xHCI.
  Getestet NUR in QEMU: Test-Kamera um eine UAC1-Schnittstelle erweitert (440-Hz-Sinus, 16/48 kHz, 100-Byte-Endpunkt): Mikrofon erkannt, Bild+Ton laufen minutenlang stabil nebeneinander, Rekorder nimmt davon auf
  (WAV-Laenge/Format stimmen), AVI mit ffprobe/ffmpeg geprueft (beide Datenstroeme, Bilder dekodieren fehlerfrei, Ton exakt 440 Hz = Raten-Umrechnung stimmt). NICHT geprueft: die echte Ugreen-Kamera und ihr Mikrofon
  (Raten, Mono/Stereo, Endpunkt-Eigenheiten), Isochron-Planung auf echten xHCI-Chips, Ton-Pegel/Qualitaet, Aufnahmelast auf langsamen Rechnern. Auf echter Hardware nicht getestet.
- **Fix: lange Dateinamen ueber eine Verzeichnis-Clustergrenze** — `fat32.c` (`fat32_get_long_name`, `fat32_list_dir_ex`, die drei Suchschleifen):
  Fehler (vom Nutzer gemeldet: im Ordner Programme fehlte bei einem Programm das "f" in ".elf"): Liegen die LFN-Eintraege eines Namens teilweise (oder ganz, wenn der Kurzeintrag der erste Platz des Clusters ist) im VORHERIGEN
  Cluster des Verzeichnisses, las der Treiber nur die Teile im eigenen Cluster - der Name erschien abgeschnitten (nur 13 Zeichen: "KOMMANDANT.EL") oder als Kurzname ("komman~1.elf"). Neu: der Vorgaenger-Cluster wird von den
  Schleifen, die das Verzeichnis durchlaufen, mitgegeben und die Namensteile dort weitergelesen. Im QEMU-Test erscheint KOMMANDANT.ELF vollstaendig. Betrifft Anzeige und Namenssuche (Oeffnen, Loeschen) gleichermassen.
- **Konferenz (Video-/Tonraum) mit eigenem Server, Win95OS und Browser** — `userprog/konferenz.c` (neu, KONFERENZ.ELF), `konferenz/` (Server, Browser-Seite, Zertifikat-Skript, Anleitung, Tests), `tls.c/.h` (`tls_verbinden_pin`), Systemaufrufe 174-183, `syscall_gui.c`, `netdev.c`, `userlib/w95lib.c/.h`:
  Gedanke: alles privat, der Nutzer hat das letzte Wort, das System sagt ehrlich was passiert. Es gibt KEINEN fremden Dienst/Tunnel: `konferenz/konferenz_server.py` (nur Python-Standardbibliothek) laeuft auf einem eigenen Rechner,
  spricht WebSocket ueber TLS, sortiert Teilnehmer nach Raumname und reicht Bild (JPEG je Nachricht), Ton (PCM 16 Bit, mono, 16 kHz) und Beitritts-/Austritts-Meldungen weiter; er speichert nichts. Er liefert auf demselben
  Port die Browser-Seite (`konferenz_seite.html`: Kamera/Ton per getUserMedia, Haekchen "Bild senden"/"Ton senden", Zuschauen ohne Haekchen). Das Zertifikat erzeugt der Betreiber selbst (`konferenz_zertifikat.sh`, selbst signiert).
  Vertrauen: Win95OS prueft das selbst signierte Zertifikat nicht ueber eine Kette, sondern ueber seinen SHA-256-Fingerabdruck (`tls_verbinden_pin`: Handshake ohne Kettenpruefung, danach Fingerabdruck der Gegenstelle gemessen und
  mit dem gemerkten verglichen). Erstes Verbinden: das Programm legt den Fingerabdruck vor und fragt Ja/Nein (Tasten J/N und Knoepfe); Ja merkt ihn in `C:\KONFERENZ.DAT` (bis zu 8 Server, zusammen mit Server/Raum/Name).
  Abweichung spaeter: nicht verbunden, beide Fingerabdruecke angezeigt, erneut Ja/Nein. Die Texte sagen nur, was geschieht (verschluesselt; ob der Server der gemeinte ist, kann das Programm nicht pruefen), ohne Empfehlungen.
  Programm: Fenster mit vier Kacheln (eigenes Bild + bis zu drei weitere; Ton aller bis zu 15 Teilnehmer wird gemischt), Knoepfe Raum betreten/verlassen (Strg+R), Kamera (Strg+K), Mikrofon (Strg+M), Stumm (Strg+L); im Raum
  gelten R/K/M/L auch ohne Strg; Tab wechselt das Eingabefeld, Eingabetaste betritt den Raum. Kamerabild: kleinster MJPEG-Modus ab 320 Pixel Breite, etwa 8 Bilder/s, Huffman-Tabellen werden bei Bedarf eingefuegt (Browser
  und Win95OS-Empfaenger dekodieren es). Mikrofon: Kameramikrofon, sonst Systemmikrofon (16 kHz mono). Wiedergabe in 128-ms-Bloecken, Takt nach der Uhr, Rueckstau erkennt der Takt am blockierenden Schreiben.
  Systemaufrufe: `netz_verbinden_start/_status/senden/lesen/schliessen/aufloesen` (Lesen wartet nie; der Verbindungsaufbau - Namensaufloesung, TCP, TLS-Handshake, bis ca. 5 s - laeuft als Hintergrund-Task wie bei Browser und DHCP: Kernel-Sperre beim Warten frei, das System und das Programmfenster laufen weiter, der Knopf heisst solange "Abbrechen"; es gibt nur einen Netz-Hintergrund-Task gleichzeitig, ist er vom Browser belegt, meldet das Programm es) und `ton_aus_info/oeffnen/schreiben/schliessen` (Tonausgabe fuer Programme, Warten ohne Kernel-Sperre).
  Ohne gesetzte Netzwerk-Adresse (Systemsteuerung Netzwerk bzw. DHCP) meldet das Programm das ehrlich. Englische Texte in der Sprachtabelle.
  Grenzen: Der Handshake selbst (Rechenzeit der Kryptografie) laeuft unter der Kernel-Sperre; keine Echo-Unterdrueckung (Ton der anderen kann ins Mikrofon geraten); Bild nur aus MJPEG-Kameramodi (YUY2 braeuchte einen JPEG-Kodierer); Bild einzeln als JPEG, kein Videocodec (LAN-geeignet, keine Bandbreitenanpassung);
  keine Raumkennwoerter (der Raumname ist die einzige Zugangsbedingung); Server ohne Zugriffsbeschraenkung; kein Ping/Keepalive (Verbindungsabbruch durch NAT-Zeitlimits moeglich); Server: bis 64 Teilnehmer je Raum, Programm: 15 weitere Teilnehmer, 4 Kacheln;
  Win95OS verifiziert die Antwort-Kennung des WebSocket-Aufbaus nicht; ein abgestuerztes Programm kann einen der 4 TLS-Verbindungsplaetze belegt lassen; Browser getestet nur mit Chromium; Textnachrichten (Typ 0x30) im Protokoll vorgesehen, nicht in den Programmen.
  Getestet: Server + Browser-Seite mit Chromium (Fake-Kamera/-Mikrofon) und einem Test-Teilnehmer: Bild und Ton laufen (ca. 9 Bilder/s, 16 kHz Ton); QEMU mit Test-Kamera (inkl. Mikrofon): Win95OS verbindet mit dem Server (e1000, DHCP; Kamerabild laeuft waehrend des Verbindens weiter),
  Fingerabdruck-Abfrage zeigt den echten Fingerabdruck des Servers, gemerkter Fingerabdruck verbindet ohne Abfrage, nach neuem Server-Zertifikat erscheint die Abweichungs-Abfrage, Chromium zeigt das Win95OS-Kamerabild und
  empfaengt den Ton (gemessen 15,9 kHz), Win95OS zeigt das Chromium-Bild; Raum verlassen/Beitreten. NICHT geprueft: Tonwiedergabe hoerbar (QEMU ohne Lautsprecher; Pumpe lief ohne Haenger, aber der Klang selbst nicht), Lauf auf
  echter Hardware (Netzwerkkarte, HDA/USB-Audio, Kamera), mehr als ein Win95OS-Teilnehmer, Firefox/Safari, Verbindungen ueber das Internet/Router, Dauerbetrieb ueber Stunden, Verhalten bei Paketverlust.
- **Fix (Bootmanager): zweiter Wechsel Text -> GUI -> Text -> GUI** — `boot/bootgui.h` (`gui_gop_pruefen`, `gui_start`):
  Meldung des Nutzers (echte Hardware): Textmenue -> G (GUI) geht, zurueck mit T geht, danach G geht nicht mehr. Im QEMU (OVMF) ist der Fehler NICHT nachstellbar (GUI -> Text -> GUI klappt dort auch mehrfach), die Ursache ist
  daher eine begruendete Vermutung: die GUI merkte sich beim ersten Start Grafikprotokoll (GOP), Aufloesung und Puffergroesse und nahm sie beim zweiten Start unveraendert. Aendert die Firmware beim Wechsel in die Textkonsole
  (ClearScreen) die Grafikaufloesung oder die Protokoll-Instanz, schlaegt die Ausgabe (Blt) fehl und die GUI meldet "Bildschirmausgabe (Blt) schlug fehl - Textmodus". Neu: bei JEDEM GUI-Start wird das Grafikprotokoll neu gesucht, die aktuelle
  Aufloesung gelesen und die Puffer bei Abweichung neu angelegt; schlaegt die erste Ausgabe trotzdem fehl, wird der aktuelle Grafikmodus einmal neu gesetzt und nochmals gezeichnet, erst dann Textmodus mit Meldung.
  Getestet: QEMU, dreimal G/T hintereinander. NICHT geprueft: die echte Hardware des Nutzers; ob die Vermutung stimmt, zeigt sich dort. Wenn es weiter nicht geht: Die Statuszeile im Textmenue nennt den Grund (Text nach "GUI nicht verfuegbar").
  Der neue BOOTMGR.EFI muss auf die Startpartition gelangen (er liegt im Image unter EFI\BOOT\BOOTMGR.EFI; der installierte Bootmanager wird nicht von selbst ersetzt).


## MediaTek-Bluetooth (MT7922 / RZ616, USB 0E8D:0616) — kernel/bt_mtk.c
- MediaTek-Chips melden sich als normaler HCI-Adapter (E0/01/01), brauchen aber vor dem ersten HCI-Befehl eine Firmware. `bt_hci_geraet_gefunden()` ruft bei Hersteller-ID 0x0E8D zuerst `bt_mtk_pruefen()`; die Firmwarephase laeuft als Zustandsmaschine aus `bt_tick()`, danach startet `bt_hci_nach_firmware()` die normale HCI-Initialisierung.
- Ablauf nach Vorbild des Linux-Treibers (btmtk.c): Chip-Kennung ueber Vendor-Register, Firmwaredatei oeffnen, je Abschnitt Ankuendigung (WMT 0xFC6F, Op 1) + Daten in 250-Byte-Bloecken, 120 ms warten, Endpunkt-Reset, Bluetooth-Funktion einschalten (WMT Op 6). WMT-Antworten kommen ueber die Steuerleitung (Vendor-Request 1, wValue 48), nicht ueber den Interrupt-Endpunkt.
- Firmwaredatei: `C:\BT7922.BIN` im Hauptverzeichnis = `BT_RAM_CODE_MT7922_1_1_hdr.bin` aus dem linux-firmware-Paket (Ordner mediatek/, 517.398 Byte), unter 8.3-Namen. Nicht im System eingebaut; fehlt sie, zeigt der Geraete-Manager das ehrlich an (Pruefung alle 5 s).
- Chip-Varianten: 0x7922, 0x7961, 0x7902 werden angenommen (die Datei muss zum Chip passen); andere werden mit Meldung abgelehnt.
- Pro Durchlauf hoechstens 16 Bloecke bzw. ~20 ms; das Warten auf eine einzelne Antwort ist auf 300 ms begrenzt. Fortschritt im Geraete-Manager (Prozent), Diagnose als [bt]-Zeilen auf COM1.
- NICHT an echter Hardware getestet (QEMU hat kein MediaTek-Bluetooth). Der Standardweg fuer andere Adapter ist unveraendert; Systemstart in QEMU geprueft.

- Update MediaTek-Bluetooth: Firmware (BT_RAM_CODE_MT7922_1_1_hdr.bin, 517398 Byte) wird beim Bauen eingebunden (kernel/bt_mtk_firmware_blob.asm, firmware/WHENCE.md), wie die WLAN-Firmware. C:\BT7922.BIN ist nur noch Ersatz bei leerem Platzhalter.

## WLAN-Fenster (Systemsteuerung > WLAN) — kernel/wlan_ui.c
- Netze suchen (Liste mit Kanal und Art: offen / WPA2 / nicht unterstuetzt), Netz waehlen, Verbinden (offen oder WPA2-Personal mit Passwort-Abfrage). Details >>: Karte, Status, Access Point, Verschluesselung, IP-Adresse, Zahl gefundener Netze.
- Suchen, Verbinden und Adressvergabe laufen als Hintergrund-Task (Muster wie DHCP/Konferenz: task_create_kernel + netdev_bg_task_setzen), der Desktop bleibt bedienbar; nur ein Netz-Hintergrundvorgang gleichzeitig.
- Das Netzwerk-System kennt nur EINE Standardkarte mit EINER IP-Konfiguration. Verbinden aendert sie nicht; "WLAN verwenden" holt per DHCP eine Adresse ueber WLAN und macht die WLAN-Karte zur Standardkarte (neu: netdev_standard_waehlen()), "Kabel verwenden" geht zurueck und holt die Adresse neu ueber die Kabelkarte.
- Das Passwort wird bei der Eingabe angezeigt (die Eingabemaske kennt keine Verdeckung) und nicht gespeichert; Netze werden nicht gemerkt.
- Nicht an echter Hardware getestet (QEMU hat keine WLAN-Karte; dort zeigt das Fenster "Keine WLAN-Karte gefunden"). Der MT7922-WLAN-Treiber braucht seine Firmware in firmware/ (WIFI_MT7922_patch_mcu_1_1_hdr.bin, WIFI_RAM_CODE_MT7922_1.bin; sind derzeit Platzhalter).

## MediaTek MT7922 WLAN: echte Firmware + Regionen-Laden (kernel/mt7922.c)
- Die Firmware (WIFI_MT7922_patch_mcu_1_1_hdr.bin, WIFI_RAM_CODE_MT7922_1.bin) ist jetzt in firmware/ eingebunden (vorher Platzhalter).
- Der Treiber schickte das Image bisher als EIN Block an eine feste Adresse (im Code als Vereinfachung vermerkt). Jetzt werden die Regionen wie im Linux-Treiber geladen: Patch (96-Byte-Kopf, 64-Byte-Regionen, Verschluesselungsinfo -> Download-Modus, Semaphore, Patch-Finish mit 4 Byte) und RAM-Code (36-Byte-Trailer, 40-Byte-Regionen, "nicht laden"-Region, Startadresse).
- Weiterhin offen: kein Warten auf "Firmware bereit" (FW_N9_RDY) nach dem Start; MAC-Adresse der Karte ist ein fester Platzhalter. NICHT an echter Hardware getestet.

## WLAN-Symbol im System Tray (kernel/wm.c)
- Vier ansteigende Balken neben dem Bluetooth-Symbol, nur sichtbar, wenn eine WLAN-Karte vorhanden ist: blau = verbunden, grau = nicht verbunden. Klick oeffnet Systemsteuerung > WLAN. Der Tray ist dafuer von 144 auf 166 Pixel gewachsen (Uhr nach rechts verschoben, Klickbereiche der anderen Symbole mitgezogen).


## Intel-Kabelnetz: I225 / I226 (kernel/igc.c) und neuere I219
- Neuer Treiber `igc.c` fuer Intel I225-LM/-V/-I/-K/-IT und I226-LM/-V/-K/-IT (2,5 Gbit/s), nach dem Linux-Treiber igc: Reset, je eine Sende-/Empfangswarteschlange mit Advanced-Deskriptoren, Auto-Negotiation der eingebauten PHY, MAC aus dem NVM. Polling statt Interrupts, keine Offloads/Jumbo-Frames/Flusskontrolle.
- I219 (`e1000.c`): Geraete-IDs bis Arrow Lake ergaenzt (CMP, TGP, ADP, RPL, MTP, LNP, ARL). Vor dem Reset wird Ultra-Low-Power ueber die Management Engine beendet (Linux: disable_ulp_lpt_lp, ME-Zweig). Ohne gueltige ME-Firmware entfaellt dieser Schritt (die PHY-seitige Abfolge ist nicht umgesetzt).
- Netzwerk-Dialog > Details >>: Zeilen fuer I225/I226 (Status, Geschwindigkeit, PHY-Kennung, Zaehler) bzw. I219 (zusaetzlich "U0/U1/U!" = ULP-Ausstieg: nicht noetig / ueber ME angefordert / ME antwortet nicht).
- NICHT an echter Hardware getestet (QEMU emuliert weder I225/I226 noch I219; e1000/82540EM-Pfad unveraendert und in QEMU geprueft).

## Intel RST / VMD (kernel/pci.c, kernel/ahci.c)
- VMD-Controller (Klasse 0x0104, Intel-IDs aus dem Linux-Treiber vmd.c): Das Konfigurationsfenster (BAR0) wird als ECAM gelesen; Root-Ports und Geraete dahinter werden gesucht, Speichergeraete (Klasse 0x01, also NVMe/AHCI) erscheinen als normale Eintraege und werden von nvme.c/ahci.c bedient. Die Firmware hat die Geraete dort schon eingerichtet, es werden keine Adressen vergeben. Andere Geraete hinter VMD werden nur gezaehlt.
- SATA im RAID-Modus (Intel, Klasse 0x0104 mit AHCI-BAR5) wird wie AHCI behandelt. Es sind Einzelplatten: ein RAID-0/1-Verbund wird NICHT zusammengesetzt (die Mitgliedsplatten erscheinen einzeln).
- NVMe-Platten, die der RAID-Modus hinter dem SATA-Controller einblendet ("Remap", ab ABAR+0x4000, je 16 KB), werden als eigene NVMe-Eintraege angelegt.
- AHCI bedient jetzt mehrere Controller (bisher nur den ersten), weiterhin hoechstens 4 Laufwerke.
- Geraete-Manager: Eintraege "intel-vmd", "intel-rst", "intel-remap"; Geraete hinter VMD heissen "vmd-..." statt "pci-...".
- Der Config-Zugriff je Geraet laeuft ueber Hilfsfunktionen in pci.c (Ports, ECAM oder keiner); neue Felder in struct pci_device: ecam, eltern, vmd.
- NICHT an echter Hardware getestet (QEMU hat weder VMD noch RAID-Modus). In QEMU geprueft: AHCI-Systemplatte, NVMe, e1000 starten wie zuvor.

## MediaTek-Bluetooth: Neuversuch mit Chip-Reset (kernel/bt_mtk.c)
- Scheitert das Laden der Firmware oder das Einschalten (Chip antwortet nicht, bleibt "in Arbeit", Uebertragung bricht ab, Endpunkt-Reset/Einschalten schlaegt fehl), setzt der Treiber den Bluetooth-Teil des MT7922 zurueck (Abfolge wie Linux btmtk_usb_subsys_reset) und laedt von vorn, bis zu zweimal. Danach erst Fehlermeldung; die [bt]-Zeilen auf COM1 nennen die Neuversuche. Fehler der Datei selbst (falsches Format) loesen keinen Neuversuch aus.
- Die Meldungen im Geraete-Manager sind gekuerzt ("MediaTek-BT: ..."), weil das Textfeld nur 47 Zeichen fasst; laengere Texte wurden bisher abgeschnitten.
- NICHT an echter Hardware getestet.

## Intel-WLAN (nur Stand)
- Firmware eingebunden (26.11.2026, AX200/AX201/AX210/AX211, ca. 14 MB im Kernel): Der Treiber laedt sie beim Start, wartet auf ALIVE, fuehrt den Init-Ablauf aus und liest NVM/MAC-Adresse (Stufe 1/2a). Suchen, Verbinden und Daten (Stufe 2b) fehlen noch - die Karte ist also weiterhin nicht als WLAN nutzbar. Alles ungetestet auf echter Hardware.
- Stufe 0 (ungetestet auf echter Hardware): Die Karte wird erkannt, in den Bereit-Zustand gebracht, Hardware-Revision und RF-Kennung werden gelesen und der passende Firmware-Dateiname (iwlwifi-...ucode) wird abgeleitet. Anzeige im WLAN-Fenster unter "Details >>" und im Geraete-Manager.
- Stufe 1 (ungetestet, nur nach den Linux-Quellen geschrieben): Karten der Familien AX200/AX201 (Context-Info v1) und AX210/AX211 (Context-Info v2) laden die eingebundene Firmware (Datei, Umbenennung und Namen: firmware/WHENCE.md) bis zur ALIVE-Meldung. Ohne eingebundene Datei meldet der Treiber "Firmware-Datei nicht eingebunden"; im Fehlerfall stehen Statusregister unter "Details >>". Die Dateiauswertung, die Abschnittsaufteilung und die Empfangs-Queue wurden in einem Rechnertest mit einer nachgebauten Firmware geprueft; das Zusammenspiel mit echter Hardware ist offen. Es gibt noch keine WLAN-Funktion (Befehle, Scan, Verbinden: Stufe 2).
- Stufe 2a (ungetestet auf echter Hardware): Nach ALIVE schickt der Treiber Befehle an die Firmware (Befehls-Queue, Antworten per Sequenznummer), laedt bei AX210/AX211 die PNVM-Datei (zusammenhaengend oder zerstueckelt), fuehrt die Init-Sequenz aus (INIT_EXTENDED_CFG, NVM_ACCESS_COMPLETE, INIT_COMPLETE) und liest per NVM_GET_INFO Version, Antennen und Baender. Die MAC-Adresse kommt aus den CSR. Alles steht unter "Details >>". Befehlsaufbau, PNVM-Auswertung, Antwortzuordnung, Queue-Umlauf und MAC wurden in einem Rechnertest gegen eine nachgebaute Firmware geprueft. Scan, Verbinden und Datenverkehr fehlen noch (Stufe 2b).

## Energieoptionen (11.10.2026)
- Systemsteuerung > Energieoptionen (auch ueber den Knopf "Energieoptionen..." im Akku-Fenster). Gilt fuer Desktop-PCs und Laptops: Bildschirm ausschalten und Herunterfahren nach N Minuten Leerlauf, je einmal fuer Netzbetrieb und Akkubetrieb (Akku-Spalte nur mit erkanntem Akku). Herunterfahren nach Leerlauf laeuft als 30-Sekunden-Countdown mit "Abbrechen"; Maus oder Taste bricht ab. Einstellungen: C:\WIN95OS\SYSTEM\ENERGIE.DAT, gelten nach OK.
- Netzschalter am Rechner: nichts / Beenden-Fenster (Vorgabe) / sofort herunterfahren. Abgefragt wird der feste ACPI-Netzschalter (PM1-Statusbit); meldet das Board ihn als ACPI-Methode, ist er nicht abfragbar (steht unter "Details >>"). In QEMU getestet (system_powerdown oeffnet das Beenden-Fenster), auf echter Hardware offen.
- Bildschirmschoner (Stil, Wartezeit) ist hier ebenfalls einstellbar, derselbe Zustand wie unter Anzeige; hier gilt er nach OK.
- Nur Laptop: Helligkeit im Akkubetrieb (75/50/25 %, wird bei Netzbetrieb wiederhergestellt), Hinweis bei Warnschwelle (Vorgabe 15 %), kritische Schwelle (Vorgabe 5 %) mit Hinweis oder Countdown-Herunterfahren, Deckel-Verhalten (jetzt auch gespeichert).
- Prozessor-Temperatur (nur lesen): AMD Zen ueber SMN (wie Linux k10temp), Intel ueber den digitalen Sensor; in virtuellen Maschinen "nicht lesbar". Quelle unter "Details >>".
- Standby (Ruhezustand) siehe naechster Abschnitt. Bewusst nicht dabei: Ruhezustand auf Platte (S4) und Luefterdrehzahl. Akku-Funktionen und Temperatur auf echter Hardware ungetestet.
- Beobachtung (erledigt 18.10.2026): In QEMU lief der Systemzaehler doppelt so schnell wie 100 Hz (PIT-Mode 3 liefert dort zwei Interrupts je Periode, auch mit einem Kern). Seitdem PIT-Mode 2: genau 100 Hz, siehe QEMU_TEST_SMP.md.

## Standby / Ruhezustand (ACPI S3) (11.10.2026)
- Neu: "Standby (Ruhezustand)" im Beenden-Fenster (erste Option), als Netzschalter-Aktion, als Deckel-Aktion (nur Laptop) und als "Standby nach (Min.)" im Leerlauf (Netz/Akku). Alles nur sichtbar, wenn die Plattform S3 meldet; sonst steht der Grund unter "Details >>".
- Ablauf: Geraete in Ruhe (USB abziehen, Platten leeren, HDA stoppen), Zusatzkerne parken, CPU/APIC/PIC/Timer sichern, Aufwach-Stub einrichten, SLP_EN. Beim Aufwachen: Stub -> 64 Bit, Zustand zurueck, PCI-Konfiguration, AHCI, NVMe, xHCI/EHCI, USB-Neuerkennung, HDA, Netzwerkkarten (e1000/I219, igc, RTL8139/8168/8125, virtio), PS/2, Bildmodus (QEMU), Zusatzkerne per INIT/SIPI. Der xHCI-Treiber hat dafuer eine eigene Wiederaufsetz-Funktion; der normale Start ist unveraendert.
- Aufgeweckt wird nur per Netzschalter. Nach dem Aufwachen gibt es keinen Sperrbildschirm.
- In QEMU (OVMF, q35) getestet: mehrfaches Einschlafen/Aufwachen mit 2 und 4 Kernen, danach Plattenzugriff (AHCI, NVMe), Netz (e1000, rtl8139, virtio: DHCP/Ping), USB-Tastatur/-Maus neu erkannt, Bild wieder da. Auf echter Hardware **nicht** getestet; Grafik wird dort von der Firmware erwartet, WLAN/OHCI/UHCI/SDHCI/I2C-Touchpad werden nicht wiederhergestellt. Einzelheiten: RUHEZUSTAND_STATUS.md.

## Intel-Bluetooth (AX200/AX201/AX210/AX211, 9260/9560 u. a., USB 8087:xxxx) — kernel/bt_intel.c
- Intel-Adapter melden sich als normaler HCI-Adapter, starten aber im Bootloader. `bt_hci_geraet_gefunden()` ruft `bt_intel_pruefen()` (nach MediaTek); danach laeuft die normale HCI-Initialisierung erst, wenn die Firmware geladen ist.
- Ablauf (Linux btintel/btusb als Protokollvorlage, eigener Code): Version lesen (0xFC05, alte 10-Byte-Form oder TLV), Boot-Parameter (0xFC0D, nur alte Chips), Firmwaredatei suchen, Kopf (RSA/ECDSA/Hybrid) und Befehlsstrom per Secure Send (0xFC09, 252-Byte-Stuecke) senden, Ergebnis-Ereignis abwarten, Reset mit Startadresse (0xFC01), Bootup-Ereignis abwarten; bei Zwischenlader (Bildtyp 2) naechste Datei; optional .ddc (0xFC8B) und Ereignismaske (0xFC52).
- Chips: alt hw_variant 0x0b, 0x0c, 0x11-0x14; TLV 0x17-0x22. Aeltere ROM-Chips (7/8) nicht unterstuetzt.
- Firmware liegt nicht bei: `firmware/ibt-*` wird beim Bauen eingebunden (tools/gen_ibt_blob.sh) oder die Dateien liegen im Hauptverzeichnis von C: (langer Name). Fehlt sie, zeigt Treiber/Bluetooth den gesuchten Dateinamen.
- Bei Fehlern: Intel-Reset und Neuaufzaehlung (bis zu 2 Neuversuche). Fortschritt in Prozent im Geraete-Manager.
- Beim Test gefunden und behoben: Befehlspuffer in bt_hci.c war 1 Byte zu klein fuer 252-Byte-Stuecke (Stapelueberlauf).
- NICHT an echter Hardware getestet. In QEMU mit virtuellem Dongle (Bumble) geprueft: alt (0x12), TLV (0x19), TLV mit Zwischenlader (0x1e), Firmware aus C:, Firmware fehlt, Fehlerpfad. Siehe INTEL_BT_STATUS.md.

## HTTPS-Haertung (Browser/TLS/HTTP/Heap)
- **Hauptursache fuer „HTTPS geht nicht“**: Es wurde kein SNI gesendet. Google, Amazon & Co. lieferten daher das falsche Zertifikat (Namensfehler). Jetzt aktiv: SNI, Extended Master Secret, Encrypt-then-MAC (`mbedtls_config.h`).
- `tls.c`: `tls_letzter_fehler()` (TCP / Zertifikat mit Flags / Handshake / keine Antwort / Speicher); `http.c`: `http_letzter_fehler()`, `http_fehler_text()` (konkrete deutsche Meldung, bei abgelaufenem Zertifikat mit Hinweis auf die Uhrzeit), `http_letzte_url()` (Endadresse nach Weiterleitungen).
- Weiterleitungen: absolut, `//host`, `/pfad`, relativ, `?query`; Fragmente entfernt, `./` und `../` bereinigt; URLs bis 1600 Zeichen Pfad. Anfrage mit Accept-/Host-Port-Kopfzeilen.
- Browser: Seiten mit Status ≠ 200 und Inhalt werden angezeigt (Hinweiszeile), gekuerzte Seiten bis 1,5 MB, Adressleiste ohne Schema → `https://`, Fehlerseite mit Klartext statt leerer Meldung, Links werden gegen die Endadresse aufgeloest.
- Heap: neuer Allocator (32-Byte-Kopf, 16-Byte-Ausrichtung, Freiliste); 1,2-MB-Seite: Aufbau von 130 s auf ca. 2 s. DOM-Attribute dynamisch; Heap 64 MB bei ≥ 384 MB freiem RAM, sonst 32/16 MB.
- Zeichensatz: Webseiten (UTF-8) werden fuer die Latin-1-Schrift umgewandelt (Umlaute/Akzente korrekt; Anfuehrungszeichen, Gedankenstriche, Euro, Auslassungspunkte abgebildet; Emoji/unsichtbare Zeichen weggelassen; Kyrillisch/CJK = `?`). Mehr benannte und numerische Entities (&auml; &mdash; &#8364; ...).
- Realtest ohne eigene Test-PKI: pypi.org und registry.npmjs.org (echte Ketten, SNI) laden in QEMU.
- Grenzen: Skripte und Cookies siehe BROWSER_STATUS.md Nachtrag 8/9 (Einwilligungs-/Login-Seiten, Bot-Schutz wie bei Amazon liefern evtl. 503 oder Hinweisseite), keine Zertifikatsausnahme. Details: `HTTPS_STATUS.md`.
- Installierte Programme (.PKG, C:\PROGRAMME(Ix64)): siehe PAKETE_STATUS.md
- Schnellstartleiste in der Taskleiste: siehe SCHNELLSTART_STATUS.md
- **Remote Desktop (VNC-Client)** — installierbares Paket `REMOTE.PKG` (nicht portabel), `userprog/remote.c`, `userlib/vncdes.h`; Anzeige und Steuerung anderer Rechner per VNC (Raw/CopyRect/Hextile, Kennwort-Anmeldung), Details und Grenzen in `REMOTE_STATUS.md`.
- Bildschirmfreigabe (VNC-Server, Systemsteuerung): Gegenstueck zu Remote Desktop; siehe FREIGABE_STATUS.md.
- **Registrierung + Registrierungs-Editor** (`REGEDIT.ELF`, `kernel/registry.c`, Syscall `SYS_REG`): HKLM (System) und HKCU (je Konto), Typen SZ/DWORD/BINARY/MULTI_SZ/EXPAND_SZ/QWORD, die Einstellungsdateien des Systems erscheinen als Schluessel, .REG-Import/Export, Suche; siehe REGISTRY_STATUS.md.

## Mehrere Fenster: Notepad, Rechner, WordPad, Paint (je bis zu 4)
Je Programm ein Zustandsblock pro Fenster (Slots), alte Variablennamen sind Makros auf den aktiven Slot; jeder Rueckruf waehlt ihn ueber die Fenster-ID. Beim fuenften Oeffnen erscheint ein Hinweis. Explorer-Doppelklick auf eine schon offene Datei holt deren Fenster nach vorn. Getestet in QEMU: 4x Notepad (+Hinweis beim 5.), 2x Rechner mit getrenntem Zustand, 2x WordPad, 2x Paint oeffnen und zeichnen. Nicht getestet: Speichern/Oeffnen-Dialoge mit mehreren Fenstern, 4x Paint (je ca. 1,2 MB Heap), Schliessen in beliebiger Reihenfolge.

## E-Mail: groessere Grenzen (email.elf)
Anhaenge beim Senden zusammen 18 MB (vorher 8), Schreibtext 1 MB (vorher 120 000 Zeichen), Empfang bis 26 MB (vorher 8 MB), Puffer entsprechend (Programm belegt jetzt ca. 105 MB RAM statt 45 MB). Nur kompiliert, nicht mit einem echten Mailserver getestet.

## Gruppenrichtlinien-Editor (gpedit.elf) und englische Uebersetzungen
Siehe GRUPPENRICHTLINIEN_STATUS.md. Dazu 153 neue Eintraege in kernel/sprache_tab.c (Registry-Editor, Richtlinien-Editor, Archiv, Download-Meldungen, Mehrfenster-Hinweis).

## Browser-Tabs
- Bis zu 6 Tabs pro Browser-Fenster (Tab-Leiste unter der Werkzeugleiste, "x" schliesst, "+" neuer Tab).
- Strg+T neuer Tab, Strg+W Tab schliessen, Strg+Tab naechster Tab.
- Erneutes Oeffnen des Browsers aus dem Startmenue legt einen neuen Tab an.
- Jeder Tab merkt sich URL und Verlauf; beim Wechsel wird die Seite neu geladen (kein paralleler Seitenzustand).
- Getestet in QEMU: Tab-Leiste, "+", Schliessen. Nicht getestet: Strg-Kuerzel, Seitenwechsel mit geladener Seite, 6-Tab-Grenze.

## Browser: Origin/Referer bei Formular-POST
- Formulare, die per POST gesendet werden, tragen jetzt `Origin:` und `Referer:` der absendenden Seite (vorher fehlten beide).
- Hintergrund: Vermutung zum Gmail-Anmeldefehler "Bad Request" – noch nicht bestaetigt.
- Weiterleitungen: Obergrenze von 5 auf 20 angehoben (Google-Anmeldung braucht mehr als 5).

## Einfach-Modus (Richtlinien fuer einfache Konten)
- Neue Richtlinien: NurErlaubteProgramme + Liste ErlaubteProgramme, EinfacherDesktop, Bildschirmzeit (Minuten/Tag), Bereich Browser (NurErlaubteWebseiten, ErlaubteWebseiten, GesperrteWebseiten).
- gpedit.elf: 11 Zeilen, vier Listen-Reiter, Zahleneingabe. Einzelheiten und Teststand: EINFACH_MODUS_STATUS.md.
- Regeln pro Konto: HKLM\SOFTWARE\Policies\Win95OS\Konten\<Name>\System|Browser; im Editor dritte Spalte "Konto" mit Knopf "Konto..." (siehe EINFACH_MODUS_STATUS.md).
- Kontoauswahl im Richtlinien-Editor: neuer Systemaufruf SYS_KONTEN (211) / konto_name() liefert Kontonamen und -art.
- Weitere Richtlinien: KeineSpiele, KeineBenutzerverwaltung, KeineNetzwerkeinstellungen, KeineAnzeigeeinstellungen, KeineSoftwareinstallation, KeineSystemwerkzeuge, KeineBildschirmfotos, NutzungBisUhr (Zahl 12-23), Browser\KeineDownloads; gpedit scrollt, Kontoliste fuer 16 Konten (siehe EINFACH_MODUS_STATUS.md).
- Browser-Werkzeugleiste: Knoepfe "Neu laden" (80 px) und "Favorit" (72 px) breiter, damit sie sich auch mit den englischen Texten ("Reload", "Favorite") nicht ueberlappen; Adressleiste und Klickbereiche rechnen mit denselben Konstanten (BR_B_NEULADEN, BR_B_FAVORIT).
- Auswahlrechteck (Gummiband) im Stil von Windows 10/11 (durchscheinendes Blau, 1 Pixel Rand; ELF-Programme nutzen dafuer den Zeichenbefehl gfx_alpha_rect, Syscall-Batch-Op 118). Bewusste Ausnahme vom Windows-95/98-Stil: nur das Rechteck sieht aus wie Windows 10/11, die Markierung der Eintraege bleibt dunkelblau; nicht "zurueckbauen". auf freier Flaeche Taste druecken und ziehen, alles Beruehrte wird markiert; Strg haelt die bisherige Markierung. Desktop (Symbole, danach Gruppen-Verschieben), Explorer (inkl. Strg+A / "Alles markieren", Autoscroll) und ELF-Programme. Kern: kernel/auswahlrahmen.h (reine Geometrie, vom Kernel und von ELFs genutzt); fuer ELFs gummi_druecken/gummi_bewegen/gummi_zeichnen in userlib/w95lib (kein neuer Systemaufruf noetig: EVT_MOVE, mouse_left_held(), modifiers() gab es schon). Als erstes Programm nutzt archiv.elf es.
- Netzlaufwerke per SMB (Systemsteuerung > Netzlaufwerke, Shell `netuse`): Windows-/Samba-/NAS-Freigaben (`\\Server\Freigabe`, SMB 2.0.2/2.1, NTLMv2, Gast oder Benutzer+Kennwort) als Laufwerk in Explorer, Shell und Programmen; Lesen, Schreiben, Anlegen, Loeschen, Umbenennen. Grenzen siehe NETZLAUFWERK_STATUS.md.
- Dateifreigabe (Systemsteuerung > Dateifreigabe): gibt einen Ordner fuer ein anderes Win95OS frei (nur lesen vorgewaehlt, Selbststart, ohne Kennwort/Verschluesselung); keine SMB-Freigabe fuer Windows/Linux/macOS.

- VM: Microsoft-kompatibler Maustreiber (INT 33h inkl. Ereignisprozedur) fuer DOS-Spiele; Festplatten ueber 128 MB als Platte aus Stuecken (.HDS, bis ca. 249 GB, waechst beim Beschreiben), Knoepfe 16 MB / 128 MB / 2 / 20 / 40 / 80 GB.

- Fensterverwaltung: Klicks und Rechtsklicks gehen nicht mehr durch ein Fenster auf ein darunterliegendes (Menueleiste/Kontextmenue treffen nur das oberste Fenster unter dem Zeiger, auch nach sehr vielen Fokuswechseln); Klick auf den Desktop entzieht dem Fenster den Fokus (Titelleiste wird grau).
- Explorer: Kontextmenue "Oeffnen mit..." (Programm waehlen, optional "Immer dieses Programm fuer diese Dateiendung verwenden", gemerkt unter HKCU\Software\Win95OS\Dateizuordnung, gilt vor der eingebauten Zuordnung); bei unbekannter Endung erscheint dieses Fenster statt des Hinweises (kernel/oeffnen_mit.c). Kontextmenue fasst jetzt 16 Eintraege (vorher 10: hinten wurden Eintraege abgeschnitten).

## Audio-Mischer (2026-10-30)
Feste Ausgaberate 48 kHz mit sauberem Sinc-Resampling (Quellen 4-96 kHz), mehrere Klaenge/Streams gleichzeitig gemischt (bis 8; Systemklaenge bis 4), digitale Lautstaerke mit Dither und weichem Uebergang, weicher Begrenzer bei Mehrfachmischung. Siehe KLAENGE_STATUS.md.
- 2026-10-30 Explorer: Doppelklick auf '..' im ersten Unterordner fuehrt jetzt nach C:\ zurueck (Suchschleife in explorer_ordner_oeffnen endete bei Index 3 statt 2).
- 2026-10-30 Explorer: an der Wurzel eines Laufwerks (C:\, D:\, A:\) steht jetzt ein '..'-Eintrag (auch bei A: ohne Datentraeger), der zur Laufwerksuebersicht (Arbeitsplatz) fuehrt; die Maus-Zurueck-Taste tut dort dasselbe. QEMU: C:\ -> '..' -> Arbeitsplatz geprueft.

## VM-Soundkarte (2026-10-30)
Die virtuelle Maschine (PC-Modus) hat eine Sound Blaster 16 (DSP, 8-/16-Bit-DMA, IRQ 5, Mixer) und OPL3-FM (AdLib). Ausgabe ueber den Kernel-Audio-Mischer.
Details und Grenzen: `VM_STATUS.md`, Abschnitt "Soundkarte".

## Zeigergroesse (2026-10-30)
Systemsteuerung > Maus > Zeigergroesse: Normal, Gross (3x), Sehr gross (6x), Gigantisch (10x), Riesig (16x; Pfeil etwa 190x300 Pixel). Jedes Pixel des Zeigers wird ein Block; Abbrechen stellt die alte Groesse wieder her, OK speichert sie im Benutzerprofil (EINGABE.DAT, Schluessel MAUS_ZEIGERGROESSE). Gilt fuer alle Zeigerformen (Pfeil, Groessenzeiger).
Nicht geprueft: Speichern/Laden ueber das Benutzerprofil nach einem Neustart, Anzeige auf grossen Bildschirmen, Bildschirmfoto und Fernzugriff mit grossem Zeiger.

## Browser: :hover/:active/:focus (2026-10-30)
CSS-Pseudoklassen `:hover`, `:active`, `:focus`, `:focus-within`, `:focus-visible` greifen jetzt (vorher nie). Neu-Layout bei Zustandswechsel nur, wenn die Seite solche Regeln hat; gedrosselt. `:visited` und die JavaScript-Ereignisse mouseover/mouseout fehlen weiter. Host-getestet, nicht auf dem System. Siehe BROWSER_STATUS.md.

## Browser: eigene Bildlaufbereiche (2026-10-30)
`overflow:auto/scroll` erzeugt einen eigenen Bildlaufbereich mit Rollbalken (ueberlagert), Mausrad, Pfeil-/Spurklick und Griffziehen; verschachtelt moeglich; Treffer/Klick/Hover rechnen den Versatz ein. JS: `scrollTop/scrollLeft/scrollHeight/scrollTo/scrollIntoView` und `scroll`-Ereignis fuer Elemente, dazu `mouseover/out/enter/leave/move/down/up`. Es fehlen Tastatur-Bildlauf im Bereich, `sticky` im Bereich, Mauskoordinaten in den Ereignissen. Host-getestet, nicht auf dem System. Siehe BROWSER_STATUS.md.

## Browser: Runde 4 (2026-10-30)
CSS-Nesting, `@layer` (echte Rangfolge), `@container` (Container-Abfragen mit Messdurchlauf), `column-span:all` und Hintergruende ueber Spaltenwechsel; JS: `clientX/Y` & Co., `window.scrollTo`, `scrollTop` von html/body, `scrollend`, sanftes Scrollen; Pfeiltasten/Pos1/Ende scrollen im Bereich bzw. auf der Seite; `position:sticky` in Bildlaufbereichen. Offen: `style()`-Container-Abfragen, `cqw`-Einheiten, Bild auf/ab. Host-getestet (CSS/Layout), JS nur gebaut. Siehe BROWSER_STATUS.md.

## Dreistufige Knopf-Rueckmeldung (2026-10-30)
Alle Knoepfe (wg_knopf, im Kernel) zeigen drei Zustaende wie Windows 95: 1 normal; 2 Zeiger darueber = grauer Rahmen innen; 3 gedrueckt = versenkt, Beschriftung um 1 Pixel versetzt. Die Reaktion (WM_EVENT_CLICK) kommt erst beim Loslassen, nachdem der gedrueckte Zustand gezeichnet wurde; Loslassen ausserhalb des Knopfes bricht ab. Technik: wg_knopf meldet seine Lage beim Zeichnen (Anmeldeliste je Fenster), wm.c haelt den Druckzustand (kn_phase) und liefert den Klick in wm_knopf_tick() vor dem Zeichnen. Programme in Userspace: siehe unten (seit 2026-10-30 ebenfalls dreistufig).

Auch die Fensterschalter in der Titelleiste (Minimieren, Vollbild, Schliessen) haben die drei Zustaende: grauer Rahmen bei Zeiger darueber, versenkt mit 1 Pixel versetztem Symbol beim Druecken; die Aktion folgt beim Loslassen auf dem Schalter (wm.c: tb_phase, draw_titel_knopf, wm_knopf_tick). Loslassen ausserhalb bricht ab.

**Ergaenzt (2026-10-30, Fortsetzung):**
- **Programme (Userspace, .ELF) wie die VM, Hex-Editor, Bildbetrachter, Paint, Textverarbeitung, CAD, E-Mail ...:** jeder Knopf, der ueber `wg_knopf` gezeichnet wird (auch alle Werkzeugleisten aus `userlib/leiste.h`), hat jetzt dieselben drei Zustaende. Technik in `userlib/w95lib.c` (evt_poll/evt_wait, kn_vor/kn_nach): die Schicht merkt sich ueber die Anmeldeliste von `wg_knopf`, wo Knoepfe sind, haelt Hover- und Druckzustand, tauscht den Klick gegen ein EVT_REDRAW (gedrueckten Zustand zeichnen) und liefert ihn beim Loslassen nach, nur wenn der Zeiger noch auf dem Knopf ist. Programme brauchen dafuer keinen eigenen Code, muessen aber EVT_REDRAW auswerten (tun alle vorhandenen); wertet eines es nicht aus, kommt der Klick nach hoechstens 0,3 s trotzdem. Die Anmeldeliste verwirft bei Ueberlauf den aeltesten Eintrag (widgets.c). Folge: Knoepfe, die beim Halten wiederholen sollen, bekommen den Klick einmal beim Loslassen (wie schon im Kernel).
- **Taskleiste:** Startknopf und Fensterknoepfe (wm.c: tl_phase, tl_zustand, tl_rect, wm_knopf_tick) mit denselben drei Zustaenden; Startmenue bzw. Fensterwechsel folgen beim Loslassen auf demselben Knopf.
- **Kernel-Knoepfe, die vorher von Hand gezeichnet waren, jetzt ueber `wg_knopf`:** Taschenrechner-Tasten, Herunterfahren-Dialog (OK/Abbrechen), Hinweisfenster (OK), Programmwahl-Liste, "Task beenden" im Task-Manager.
- **Noch ohne Rueckmeldung (bekannt):** Bildschirmtastatur (muss beim Druecken tippen), Schnellstartleiste, Symbole im Infobereich, Werkzeugfelder in Paint (Kernel), von Hand gezeichnete Knoepfe in einzelnen Programmen (u. a. regedit, minesweeper, gpedit, pdf, fahrzeug, archiv, Datei-Dialog der Programme: `gfx_draw_bevel`).
- Getestet: Host-Test der Userspace-Schicht (Druecken, Zeichnen, Loslassen, Wegziehen und Abbrechen, Programm ohne Neuzeichnen, Hover); Bau fehlerfrei. **Nicht** auf dem laufenden System getestet.

## Schatten (2026-10-30)
- Zeigerschatten: Systemsteuerung > Maus > Haekchen "Zeigerschatten" (Vorgabe: ein). Schattenversatz waechst mit der Zeigergroesse (1x: 2 Pixel ... 16x: 9 Pixel); der Hintergrund unter dem Schatten wird halb so hell. Gespeichert im Benutzerprofil (EINGABE.DAT, Schluessel MAUS_ZEIGERSCHATTEN) und damit in der Registry unter HKCU\Software\Win95OS\Einstellungen\Eingabe.
- Fensterschatten: Systemsteuerung > Anzeige > Haekchen "Fensterschatten" (Vorgabe: ein), 4 Pixel rechts und unten, nicht bei maximierten Fenstern. Gespeichert in FARBEN.DAT (Schluessel FENSTER_SCHATTEN), Registry: HKCU\Software\Win95OS\Einstellungen\Farben.
- Abbrechen im jeweiligen Dialog stellt den alten Zustand wieder her; die Schluessel stehen bei jedem Speichern des Profils in der Datei, auch mit dem Vorgabewert.

## Virtuelle Maschine: Interpreter und Fehlersuche (2026-10-30)
- Interpreter: Stapellauf (bis zu 32 Befehle je Durchlauf) und Schnellweg ohne Praefixe, etwa 12 % schneller; "Hardware-Beschleunigung (Test)" (AMD-V/VT-x) bleibt der grosse Hebel, ein Block-Cache oder JIT ist nicht gebaut. Details: `VM_STATUS.md`, Abschnitt "Interpreter: Stapellauf".
- Fehlersuche: Beim Anhalten/Ausschalten schreibt die VM VM33.LOG (Maus) und VMBIOS.LOG (Laufwerkszugriffe INT 13h) in den Datenordner des Programms; nichts davon wird angezeigt.
- Bekanntes Problem: Windows-95-Setup meldet beim Formatieren "Insert your Boot Disk or CD-ROM" (Ursache offen).

### Webschriften (@font-face)
TrueType- und WOFF1-Schriften aus `@font-face` (Netz oder `data:`) werden vor dem Seitenaufbau geladen und mit Umriss-Rasterung gezeichnet (normal/fett, Latin-1). Nicht: WOFF2, CFF-OTF, Kerning, Ligaturen, kursive Schnitte, `FontFace`-API. Siehe BROWSER_STATUS.md.

### clip-path / mix-blend-mode
`clip-path` mit inset/circle/ellipse/polygon und alle `mix-blend-mode`-Modi (ausser innerhalb von Gruppen). Siehe BROWSER_STATUS.md.

### Zeichentempo
Zeichen-Zwischenspeicher (nur kopieren statt neu zeichnen, beim Bildlauf nur den neuen Streifen) und Seitenhintergrund ueber die ganze Flaeche. Siehe BROWSER_STATUS.md.

### Iframes
Inhalt von `<iframe src|srcdoc>` wird geladen und mit eigenem CSS und eigenem Bildlauf angezeigt (ohne Skripte). Plus Fehlerbehebung: beim Zeilenumbruch ging ein Wort verloren. Siehe BROWSER_STATUS.md.

### Canvas-Effekte, WOFF2, Frame-JS, :visited (2026-10-31)
Canvas `shadowBlur`/`shadow*` und `filter`; `clip-path: path()`; Container-Einheiten (`cqw` ...) und `@container style()`; `break-before/after: column`; SVG `feImage` und SMIL-Ereignisse (Klick, Maus); kursive Schriftschnitte und Kerning; WOFF2 mit eigenem Brotli-Decoder; `iframe.contentDocument/contentWindow` (gleiche Herkunft); `:visited` mit gespeichertem Verlauf. Nur im Host-Test geprueft. Siehe BROWSER_STATUS.md.

### Teilweises Neuzeichnen und 3D-Transformationen (2026-10-31)
- Animationen (CSS, SMIL, Canvas, Video) zeichnen nur noch den veraenderten Seitenbereich neu und melden dem Fenstersystem nur dieses Rechteck (Textseite mit Spinner im Host-Test 9 ms -> 0,5 ms je Bild, pixelgleich zum Vollzeichnen). Hover zeichnet weiter das ganze Bild.
- Echtes 3D in CSS: `rotateX/Y`, `translateZ`, `perspective` (+ `perspective-origin`), `matrix3d`, `rotate3d`, `transform-style: preserve-3d` (Wuerfel mit Tiefensortierung), `backface-visibility`, Treffertest auf gedrehten Flaechen. Ohne Durchdringung und ohne Nahebenen-Beschnitt. Nur im Host-Test geprueft, nicht auf dem laufenden System.

### Windows-/Linux-Schicht, Netz waehrend Rechenarbeit (2026-11-15)
- Windows: CRYPT32-Kettenpruefung (Steam laedt sein Client-Update ueber HTTPS), E/A-Abschlussports, KUSER_SHARED_DATA,
  eigenes TEB32 je Thread, viele 32-Bit-Strukturfehler (SYSTEM_INFO, MEMORY_BASIC_INFORMATION, Dateigroesse, printf),
  OVERLAPPED-Datei-E/A. jq, UPX, ninja und fzf (Go) laufen. Siehe WINDOWS_STATUS.md.
- Linux: System-V-Semaphoren und ipc(117) fuer 32 Bit (Steam-Laufzeit). Siehe LINUX_STATUS.md.
- Browser/Netz: Netzwerkkarten werden waehrend langer Skripte, Layout und Speicherbereinigung alle 10 ms geleert.
  Siehe BROWSER_STATUS.md.

### Paketverwaltung 95get, Verdraengung, Thread-Kontext (2026-11-16)
- **95get** (Eingabeaufforderung, `kernel/get95.c`): `suche`, `zeige`, `install`, `entfernen`, `liste`, `aktualisieren`,
  `quelle` (englische Woerter wie bei winget gehen auch). Quelle = die Update-Quelle (Ordner oder http(s)); darin ein Katalog
  `KATALOG.DAT` + `KATALOG.SIG` mit allen Programmen, den `tools/erstelle_update.py` mitschreibt (ohne `--alt`: nur der
  Katalog). Pakete (.PKG) landen in `C:\Pakete` und oeffnen den vorhandenen Installer (Rechte, fuer wen), portable
  Programme (.ELF) landen in `C:\Programme`. Laden, Pruefen (CRC32, signierte SHA-256), Austauschen und Systempruefungs-
  Eintrag ueber `update_anwenden()`; ohne gueltige Signatur nur mit dem Zusatz `unsigniert`.
- Benutzerprogramme werden jetzt vom Zeitgeber-Interrupt verdraengt (vorher hielt eine Rechenschleife ihren Kern fuer immer).
- Windows: GetThreadContext/SetThreadContext, sofortiges SuspendThread, benannte Pipes, bcryptprimitives.dll, LastError im
  TEB32 fuer 32-Bit-Threads. Go-Programme unterbrechen damit lange laufende Goroutinen; ninja baut echt. Siehe WINDOWS_STATUS.md.
- Windows-Programme mit Netz (Go): HTTPS mit echter Zertifikatspruefung ueber CertGetCertificateChain laeuft (E/A-Port-Pakete
  fuer WSASend/WSARecv, aufgeschobenes Schliessen von Zertifikatspeichern). ShellExecuteExW auch fuer 64 Bit mit Prozess-Handle.
- Text in Windows-1252 statt Latin-1; die Systemschrift hat die Zeichen 0x82..0x9B (... „ " ' – — • ™).
- Getestet mit Maus und echten Installern: SteamSetup.exe, Steam.exe, Claude_Setup.exe (laedt, endet an fehlendem MSIX),
  Python 3.12 (64 Bit) mit tkinter-Fenstern. Siehe WINDOWS_STATUS.md "GUI-Test mit echten Installern".

### Windows- und Linux-Schicht: Installer-Fenster, Claude Setup, 32-Bit-Speicher (2026-11-17)
- Windows: SendMessage an ein Fenster eines anderen Threads laeuft jetzt im Besitzer-Thread (wie unter Windows). Dadurch
  schliesst sich der Steam-Installer nach "Fertigstellen", und Fehlermeldungen des Claude Setup haben ihren OK-Knopf.
- Windows: `explorer.exe /select,<Pfad>` aus CreateProcess oeffnet den eingebauten Explorer im Ordner. Neue Funktionen
  fuer Steam/Claude Setup (psapi fuer den eigenen Prozess, RegDeleteTree, SHDeleteKey, ExpandEnvironmentStringsA u. a.).
  Das Claude-Programm selbst laeuft nicht (Chromium/Electron braucht DirectWrite, Direct3D 11, DXGI, DirectComposition).
- Linux: 32-Bit-mmap sucht echte Luecken (Steam-Heapfehler bei 14 % behoben), PROT_NONE-Vorbehalte, HOME=/home/win95,
  `/tmp` im Abbild ist nach jedem Start leer, Fristen mit CLOCK_MONOTONIC (futex, clock_nanosleep) stimmen, das Linux-Abbild waechst bei Bedarf (128-MB-Gruppen), Python 3.12 15/15 mit Sockets und asyncio. Siehe LINUX_STATUS.md.

### Software-Oekosystem: Programm-SDK und Paketquelle (2026-12-18)
- **Programm-SDK** (`programm-sdk/`, wie `treiber-sdk/` im Quellbaum): eigenes Makefile (`make`, `make paket`, `make neu NAME=...`),
  benutzt dieselbe Bibliothek wie die mitgelieferten Programme (`userlib/`, Teile von `kernel/`), nichts kopiert. Vorlage
  `vorlage/textanzeige.c` (Fenster, Werkzeugleiste nach UI_KONVENTION.md, Oeffnen-Dialog, Mausrad, Doppelklick, Datenordner),
  Anleitung `README.md` (Aufbau, Regeln, .inf-Schluessel, Rechte, Grenzen, Lizenz), Funktionsreferenz `REFERENZ.md` (aus den Headern
  erzeugt, `make referenz`). Getestet: Bauen aus dem SDK, Paket ueber die Paketquelle installiert und in QEMU gestartet.
- **Paketquelle fuer 95get**: `tools/erstelle_paketquelle.py` baut aus einem Ordner mit *.PKG/*.ELF eine Quelle (KATALOG.DAT/.SIG im
  Format der Update-Quelle, INHALT.TXT zum Lesen); prueft jede Datei vorher. Veroeffentlichen z. B. ueber GitHub (raw-Adresse oder
  Pages), Anleitung `PAKETQUELLE.md`. 95get-Quellen duerfen jetzt bis 95 Zeichen lang sein (vorher 63).
- **GUI-Weg zu 95get**: Systemsteuerung > Software > "Paketquelle..." (kernel/get95.c): Quelle eintragen, Liste mit Stand/Groesse/Zustand,
  Installieren (Pakete ueber den vorhandenen Installer), Entfernen, Alle aktualisieren, Haekchen "Auch ohne gueltige Signatur laden"
  (nie vorbelegt). Jeder Knopf ruft denselben Befehl wie die Eingabeaufforderung auf. Getestet in QEMU: signierte Quelle (Test-
  schluessel) ueber http, unsignierte Quelle (wird erst mit Haekchen geladen), Paket installieren, portables Programm laden und entfernen.
- Fix: Netz-Quelle (Update und 95get) legte den Katalog zum Pruefen in `C:\SYSTEM` ab - den Ordner gibt es auf dem Live-Medium nicht,
  dort schlug jede Netz-Quelle fehl. Der Ordner wird jetzt bei Bedarf angelegt.
- Lizenzkoepfe: `tools/lizenzkopf_setzen.py` ergaenzt "Copyright (c) 2026 Quadrat" unter dem MPL-Hinweis (1102 Dateien) und setzt den
  ganzen Kopf in eigenen Dateien ohne Kopf (9); Ausnahmen (Fremdcode, erzeugte Daten, noch zu pruefende Treiber) siehe HERKUNFT.md.

### Zubehoer, Spiele und Terminal (2026-12-18)
- **Archive packt ZIP**: Knopf "Packen..." (Strg+N) und Explorer-Rechtsklick "Als ZIP packen..."; eigener ZIP-Schreiber mit Deflate
  (`userlib/zipschreib.h`). Einzelheiten und Grenzen in ARCHIV_STATUS.md.
- **Medienwiedergabe mit Wiedergabeliste**: WAV, MP3, FLAC, OGG/Opus, M4A/AAC nacheinander; Datei.../Ordner... hinzufuegen, Weiter/Zurueck,
  Wiederholen, Entfernen, Leeren, Liste als .M3U laden/speichern (Doppelklick auf .M3U im Explorer oeffnet sie). Gepackte Formate werden
  im Hintergrund dekodiert; sehr lange Stuecke spielt sie nur bis ca. 7 Minuten (Speichergrenze, wird angezeigt).
- **Zeichentabelle** (Zubehoer, ZEICHEN.ELF): Zeichen 32-255 der Systemschrift mit grosser Vorschau, Unicode-Wert und Art; Zeichen in einer
  Zeile sammeln und mit Strg+C kopieren.
- **FreeCell** (FREECELL.ELF, Spielnummern wie das Original, Rueckgaengig, Mehrfachzug nach freien Zellen/Spalten) und **Herz**
  (HERZ.ELF, gegen drei Computerspieler, Weitergeben, alle ueblichen Regeln inkl. "Mond schiessen"). Kartenbild gemeinsam mit Solitaire
  (`userlib/karten.h`). Die Gruppenrichtlinie "Keine Spiele" kennt beide.
- **Terminal** (fest eingebaut, Start > Programme > Terminal): serielle Schnittstellen COM1-COM4 und USB-Seriell-Adapter (USB-COM1-4):
  CDC-ACM (Arduino Leonardo/Micro/Due, viele Mikrocontroller), FTDI, CP210x, CH340/CH341 (Arduino-Nachbauten). Baud 300-921600, 8N1/8E1/8O1/
  7E1/7O1/8N2, Zeilenende CR/LF/CR+LF, UTF-8 oder Latin-1, Echo, DTR/RTS (Arduino-Reset), Kopieren, Einfuegen-und-Senden, Mitschnitt
  speichern, 600 Zeilen Rueckblaettern, einfache ANSI-Steuerfolgen. Neuer Treiber `kernel/usb_seriell.c` (meldet sich im Geraete-Manager
  unter Anschluesse), xHCI unveraendert. Getestet in QEMU: COM2 und FTDI-USB-Seriell in beide Richtungen, Umlaute; CP210x/CH340/CDC-ACM
  noch nicht an echter Hardware.
- Ordner-Auswahl-Dialog: ein Klick auf einen Ordner uebernimmt ihn ins Namensfeld (Oeffnen waehlt ihn), Doppelklick wechselt hinein.
- Englische Texte fuer alles Neue (sprache_tab).

### Ton fuer Programme, Spielklaenge, Task-Manager (2026-12-19)
- **Tonkanaele je Programm** (`kernel/tonkanal.c`): bis zu 4 Kanaele je Programm, mehrere Programme klingen gleichzeitig, Freigabe beim
  Programmende auch nach Absturz oder Task-Manager. Neu in w95lib: Datei abspielen (WAV/MP3/FLAC/OGG/M4A im Hintergrund), fertigen Klang
  abspielen, eigener Strom mit `ton_kanal_frei`, Lautstaerke/Pause/Schleife je Kanal, Fehlertext. Gilt fuer portable und installierte
  Programme gleich; `ton_aus_*` laeuft unveraendert weiter. Einzelheiten in KLAENGE_STATUS.md.
- **Programm-SDK**: Vorlage `vorlage/tonprobe.c` (alle drei Wege, mit Knoepfen) und Abschnitt "Ton" in der README; REFERENZ.md neu erzeugt.
- **Spielklaenge** in allen 14 Spielen, selbst erzeugt, ein gemeinsamer Schalter "Ton (F9)".
- Fix: **Task-Manager "Task beenden"** traf nie (Klickpruefung rechnete mit fester Titelhoehe ohne Menue- und Knopfleiste).
- Fix: Kernel-Dienstaufgaben, die aus einem Syscall gestartet werden (Tonmischer), liefen im Adressraum des Programms und hielten ihn fest;
  jetzt laufen sie im Adressraum des Kernels (`task_create_kernel_systemraum`).

- **Ton in der Windows- und Linux-Schicht** (Dez 2026): Windows-Programme (32 und 64 Bit) nutzen WASAPI, waveOut, PlaySound/MessageBeep, DirectSound und XAudio2 (`userlib/windows_helfer/ton.c`, `ton2.c`; Kernel `windows_ton.c`); Linux-Programme (64 Bit) nutzen ALSA ueber libasound (`linux_snd.c`). Alles mischt ueber den vorhandenen Audio-Mischer. In QEMU mit Tonmitschnitt geprueft. Nicht vorhanden: Aufnahme, exklusiver WASAPI-Modus, Effekte, xWMA/ADPCM, Mehrkanal (wird auf Stereo gemischt).
- **OpenGL fuer Windows-Programme** (Dez 2026, siehe OPENGL_STATUS.md): `opengl32.dll` ist jetzt Mesa 25.2.8 (Software-Renderer softpipe, OpenGL 3.3 Compatibility) statt eines leeren Platzhalters; liegt unter `C:\WIN95OS\OPENGL\64` und `\32`. In QEMU geprueft (Dreieck im Fenster). 64 und 32 Bit, sehr langsam (Software), keine GPU. Linux-Programme haben OpenGL/Vulkan in Software schon laenger (Mesa llvmpipe/lavapipe).
- **.NET 8** (Dez 2026, siehe DOTNET_STATUS.md): laeuft in beiden Schichten (QEMU). Linux: Laufzeit im Abbild, `DOTNET_EnableWriteXorExecute=0 dotnet app.dll`. Windows: Microsoft-Laufzeit (nicht mitgeliefert, ZIP nach `C:\Program Files\dotnet` entpackt): .NET-Programme starten per Doppelklick auf die `.exe` und in der CMD; ohne Laufzeit erscheint eine Meldung mit dem Weg dorthin; Microsofts Installer laeuft nicht (kein Windows Installer).

## Stand v0.3.2 (23.12.2026): Wiederherstellung und Reparatur zusammengelegt
- Boot-Manager: ein Menue "Wiederherstellung" (Menue "Reparatur..." und Taste P entfallen).
- System: ein Programm "Wiederherstellung" mit "Dieses System" und "Andere Installation"; "Win95OS Reparatur" entfaellt.
- "EFI + exFAT": Dateien unter \EFI werden auf der EFI-Partition gelesen und geschrieben, alles andere auf exFAT.
- Sicherung in 64-KB-Bloecken; neu: Zurueckspielen im laufenden System.
- In QEMU geprueft; nicht auf echter Hardware.

## Stand v0.3.2 (23.12.2026): zwei Sicherungsstaende
- Sicherungen liegen in `C:\WIN95OS\SICHERUNG\Sicherung_JJJJ-MM-TT_hh-mm-ss\`; behalten werden die neue und die juengste mit anderem Inhalt. Die alte Einzelsicherung (Dateien direkt im Ordner) wird weiter erkannt.
- Anzeige der Version je Stand, "Sicherung pruefen" (nur lesen) im Programm und im Boot-Manager; Auswahl des Stands beim Zurueckspielen.
- `C:\SYSTEM` entfaellt: Manifest, Dateisicherung der Systempruefung und Zwischendateien liegen unter `C:\WIN95OS\SYSTEM\`, Einstellungsdateien unter `C:\WIN95OS\`. Unbekannte Dateien in `C:\SYSTEM` bleiben liegen.
- In QEMU geprueft ("EFI + exFAT" und FAT32); nicht auf echter Hardware.

## Stand v0.3.2 (23.12.2026): zwei Kameras, AVI im Videoplayer, Fenstermenues

- UVC-Treiber und Mikrofon fuer zwei Geraete, unterschieden nach USB-Anschluss; nur eine Kamera streamt.
  Einstellungen in `C:\\WIN95OS\\SYSTEM\\KAMERA.CFG`. Systemaufruf 251 (Kamera), 252 (Menueleiste fuer .ELF).
- Programme Kamera und Konferenz mit Umschalten; Systemsteuerung > Kamera fuer die Standardkamera.
- Videoaufnahme mit waehlbarer Tonquelle; der Videoplayer spielt AVI (MJPEG + PCM), Springen ueber idx1.
- Fenstermenues in der Eingabeaufforderung, im Videoplayer, in der Medienwiedergabe, im Terminal und in .ELF-Programmen.
- Speichern-Dialog der .ELF-Programme: der vorgeschlagene Name ist markiert, Tippen ersetzt ihn.
- Getestet nur in QEMU mit zwei nachgebildeten Kameras (`tools/fakecam_uvc.py`), nicht mit echter Hardware.

## Stand v0.3.2 (23.12.2026): Bootmanager-Grafik

- Eintragsbilder, Countdown-Balken, Infozeile und Sternenfeld im GUI-Modus (BOOTMANAGER_STATUS.md).

## Stand v0.3.2 (24.12.2026): Umzug nach SYSTEM abgesichert

- Eine alte Datei wird erst geloescht, wenn die Kopie zurueckgelesen wurde und gleich ist. Schlaegt das fehl, bleibt die
  alte Datei, das System liest weiter vom alten Platz und versucht es beim naechsten Start erneut (kernel/umzug.c).
- IDE-Treiber: wartet auf die Platte nach Zeit statt nach einer festen Zahl von Abfragen und meldet Schreibfehler.
- FAT32: Loeschen und Umbenennen trafen bei Namen ausserhalb von 8.3 unter Umstaenden eine andere Datei.
- exFAT: Ein Verzeichniseintrag wird je Sektor in einem Stueck geschrieben; unvollstaendige Eintraege werden uebergangen.
- `tools/erstelle_update.py` vergleicht Bootdateien ohne die Secure-Boot-Signatur.
- Der Baupfad steht nicht mehr in den Programmen (`-ffile-prefix-map`).
- Stromausfall mitten im Umzug in QEMU nachgestellt (FAT32 und exFAT); nicht auf echter Hardware geprueft.

## Stand v0.3.2 (25.12.2026): Haekchenlisten mit Rollbalken, einheitliche Bedienelemente

- Programmgroesse: alle `.elf` aus `userprog/` muessen unter 0x600000 enden (Pruefung im Makefile), der Lader lehnt groessere Programme mit einer Meldung ab. `regedit` holt seine grossen Felder mit `sys_alloc()`; Eingabefelder zeigen Werte unuebersetzt. `tools/erstelle_update.py` legt fest eingebaute und nur als Paket gedachte Programme nicht mehr nach `Programme\`.

- Update-Liste: rollt (Rollbalken, Mausrad) und zeigt alle Dateien, nicht mehr nur die ersten rund 30. Knoepfe "Alle anhaken" und
  "Alle abhaken".
- Dieselbe Liste in Systempruefung, ScanDisk und in der Dateiansicht der Sicherung.
- Systemsteuerung und Programme benutzen die gemeinsamen Bedienelemente (Knopf, Haekchen, Punkt, Rollbalken). Ausnahmen:
  Rechner, wissenschaftlicher Rechner, Notepad, Hello; Spielfelder und Kacheln bleiben eigene Zeichnungen.
- Tastatur: Nach dem Start der PS/2-Maus uebersetzt der Controller die Tasten; der Treiber rechnet jetzt damit (in QEMU kamen
  vorher falsche Zeichen an). Auf echter Hardware nicht geprueft.
- "Manifest neu erzeugen": grosse Dateien zu lesen loest die Haenger-Meldung nicht mehr aus.
- PDF-Betrachter: rund 100 KB weniger statischer Speicher; mit manchen Compiler-Versionen ragte er ueber die 2-MB-Grenze und `make` brach ab.
