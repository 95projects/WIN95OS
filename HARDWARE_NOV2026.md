# Hardware-Erweiterungen November 2026

Alles hier wurde in QEMU gebaut und, soweit QEMU das Geraet nachbildet, getestet. Was QEMU nicht kann, ist ausdruecklich
als "auf echter Hardware ungetestet" markiert.

## Prozessortakt (CPPC / HWP) - `cpu_leistung.c`
Bisher stellte Win95OS den Takt nicht ein; es galt, was die Firmware hinterliess (oft Grundtakt ohne Boost).
Jetzt dieselben Schnittstellen wie Linux (amd-pstate, intel_pstate) und Windows:

| Prozessor | Weg | Register |
|---|---|---|
| AMD Zen 2+ mit CPPC (CPUID 8000_0008 EBX27) | Prozessor waehlt selbst, OS setzt Grenzen + EPP | 0xC00102B0/B1/B3 |
| Intel ab Skylake mit HWP (CPUID 6 EAX7) | ebenso | 0x770/0x771/0x774 (EPB 0x1B0 ohne EPP) |
| Intel Sandy Bridge .. Comet Lake ohne HWP | fester Multiplikator | 0x199, Grenzen aus 0xCE/0x1AD |
| AMD aelter mit Hardware-P-States | fester P-State | 0xC0010061/62 |

Stufen in **Energieoptionen > Prozessorleistung**, getrennt fuer Netz/Akku (Vorgabe: Netz Hoechstleistung, Akku Ausbalanciert):
Hoechstleistung (EPP 0x00, Untergrenze Nennleistung), Ausbalanciert (EPP 0x80), Energiesparen (EPP 0xC0, ohne Boost).
Jeder Kern hat eigene Register: Startkern sofort, weitere Kerne beim Hochfahren und in ihrer Leerlaufschleife (Generationszaehler),
nach dem Ruhezustand neu. Grenzen werden je Kern gelesen (Hybrid-CPUs). In einer VM wird nichts geschrieben.
Details >> in den Energieoptionen und Hardware.log zeigen Art, Stufenbereich und wie viele Kerne die Stufe uebernommen haben.
**Auf echter Hardware ungetestet** (QEMU bildet die Register nicht nach). Es werden nur Register benutzt, die CPUID zusagt.

## Realtek RTL8126 / RTL8127 / Killer E3000 - `rtl8125.c`
Gleiche Registerbelegung wie RTL8125 (Linux r8169 faehrt sie mit demselben Grundablauf). Erkannt werden die IDs 8125, 3000, 8126,
8127; Chip-Name aus der XID in TxConfig (z. B. RTL8126A) in Netzwerk > Details und im Geraete-Manager. **RTL8126/8127 auf echter
Hardware ungetestet.**

## Intel VMD: Domaene selbst einrichten - `pci.c`
VMD-Erkennung gab es schon (Platten hinter VMD, wenn die Firmware sie eingerichtet hatte). Neu: Hat die Firmware die Domaene roh
gelassen (kein Root-Port mit Busnummer - typisch, wenn nicht von dieser Platte gebootet wird), vergibt Win95OS wie Linux (vmd.c)
selbst Busnummern und Speicherfenster aus MEMBAR1 (ueber 4 GB ueber das 64-Bit-Prefetch-Fenster der Bruecken). Mischzustaende
werden nicht angefasst. Hardware.log: "[hinter VMD n]" je Geraet und eine VMD-Zeile. **Auf echter Hardware ungetestet** (QEMU hat kein VMD).

## USB Attached SCSI (UAS) mit xHCI-Streams - `usb_msc.c`, `xhci.c`, `usb.c`
- usb.c merkt sich die UAS-Einstellung (Interface-Protokoll 0x62, Pipe-Usage- und SuperSpeed-Companion-Deskriptoren), auch bei
  Geraeten, die nur UAS haben.
- xhci.c (neu, rein zusaetzlich): bis zu vier Bulk-Endpunkte in einem Configure-Endpoint-Kommando, optional mit Streams
  (Primary Stream Array mit 8 Eintraegen, LSA, je Stream ein Ring), Mehrfach-Transfers mit gemeinsamem Warten, Zuruecksetzen
  per Stop Endpoint/Reset Endpoint/Set TR Dequeue je Stream. Keine Streams, wenn HCCPARAMS1.MaxPSASize = 0. Die alten
  Bulk-Wege sind unveraendert.
- usb_msc.c: SuperSpeed mit Streams = bis zu 7 Befehle gleichzeitig, je 64 KB; USB 2.0 ohne Streams = Read/Write-Ready-Ablauf.
  Klappt die erste Abfrage nicht, Rueckfall auf Bulk-Only (Einstellung 0). Sense-Daten kommen mit der Sense-IU.
- **Getestet in QEMU** (usb-uas an qemu-xhci): mit Streams und ohne (p3=0), 3 MB lesen und schreiben, SHA-256 gleich, fsck sauber.
- Hardware.log: "Uebertragung UAS / Bulk-Only" je Massenspeicher, UAS-Zeile mit Streams und groesstem gleichzeitigem Stapel.

## Realtek WiFi 6 (RTL8852AE/BE/CE, RTL8851BE) - `rtw89.c`, Schritt 1 von 7
Erkennung, Register erreichbar, Chip-Schnitt, Firmware-Datei gefunden. Noch **keine WLAN-Verbindung**; Geraete-Manager zeigt den
Stand ehrlich als "im Aufbau". Plan in rtw89.h (Power-On, Firmware-Download, Ringe, BB/RF-Tabellen, Anbindung an wlan80211/wpa2,
Hardwaretest) - in der Groessenordnung wie der RTL8822BE in WLAN_STATUS.md. Firmware: aus Debian `firmware-realtek`
(`/lib/firmware/rtw89/rtw8852b_fw-1.bin` usw.) nach `C:\` kopieren.

## Mehrere Kerne
Bestand (SMP_PLAN.md Phasen 0-5): Tasks auf allen Kernen, IPIs, Wait-Queues, Rechenfenster; zeilenparallel ueber `par_fuer`
laufen Bildskalierung, Komposition, CSS-Filter, Videoumwandlung, WebGL/WebGPU, Bildausgabe. Der naechste Plan-Schritt
(Run-Queue je Kern, Eingabe-IRQs ohne grosse Sperre) braucht laut Plan Messwerte von echter Hardware
(Ressourcenmonitor > Messwerte zuruecksetzen, Aktion ausfuehren, "Halten max"/"Warten max" ablesen) und ist nicht gebaut.

## Weitere sinnvolle Punkte (bei Linux/Windows vorhanden, hier nicht)
1. exFAT lesen/schreiben (Standard auf USB-Sticks ab 64 GB und SD-Karten SDXC) - heute nur FAT32.
2. NTFS lesen (Windows-Partitionen), ext4 lesen (Linux-Partitionen).
3. Laufwerke ueber 2 TB an USB: READ CAPACITY(16)/READ(16); 64-Bit-LBA durchgaengig.
4. TRIM fuer SSDs (NVMe Dataset Management, ATA DATA SET MANAGEMENT) beim Loeschen bzw. als "Laufwerk optimieren".
5. ~~SMART/NVMe-Gesundheitsprotokoll~~ - gebaut, siehe unten.
6. ~~Zeitabgleich ueber das Netz (NTP)~~ - gebaut, siehe unten.
7. Prozessor-Mikrocode beim Start laden (Sicherheits-/Stabilitaetskorrekturen, Linux: /lib/firmware/amd-ucode, intel-ucode).
8. Tiefere Leerlaufzustaende (MWAIT C-States statt `hlt`) und PCIe-ASPM: laengere Akkulaufzeit.
9. Hardware-Watchdog (AMD SP5100 TCO, Intel iTCO): automatischer Neustart bei Haenger.
10. Absturzabbild auf die Platte (wie Windows-Speicherabbild, Linux pstore) - hilft bei Haengern auf echter Hardware.
11. NVMe/AHCI mit Interrupts (MSI-X) und mehreren Warteschlangen statt Abfragen.
12. Schreiben in FAT32 ebenfalls in zusammenhaengenden Bloecken (Gegenstueck zum neuen Lesen).
13. IOMMU (VT-d/AMD-Vi) als DMA-Schutz fuer Thunderbolt/USB4.
14. Firmware-Updates per UEFI-Kapsel (fwupd/LVFS).

## Uhrzeit ueber das Netz (SNTP) - `zeitabgleich.c`
Optional, Vorgabe aus. Haekchen "Uhrzeit automatisch ueber das Internet stellen" im Uhr-Applet (Datum/Uhrzeit); darunter
der letzte Abgleich ("Abgeglichen: 2026-11-15 13:20:05 MEZ (+3 s)") und der Server. Eingeschaltet: Abgleich sofort, beim
Start sobald eine IP-Adresse da ist, danach alle 6 Stunden (nach Fehlschlag in 5 Minuten erneut). Laeuft als kurze
Hintergrund-Task, der Desktop bleibt bedienbar.
- Einstellung `C:\WIN95OS\SYSTEM\ZEIT.CFG`: `AUTOMATISCH=0/1`, `SERVER=pool.ntp.org` (auch eine IP-Adresse, z. B. der Router).
- Die CMOS-Uhr zeigt weiterhin Ortszeit. Umrechnung ueber `ZEITZONE` in SYSTEM.DAT: leer oder `MEZ` = Mitteleuropa mit
  Sommerzeit nach EU-Regel, sonst fest `UTC+1`, `UTC-5`, `UTC+5:30`.
- Antwortpruefung: Server-Modus, Stratum 1-15, nicht "unsynchronisiert", unsere Kennung kommt als Originate zurueck, Jahr
  2024-2099. Sonst bleibt die Uhr unberuehrt und das Applet sagt warum.
- Test: QEMU mit absichtlich falscher Uhr (`-rtc base=2026-01-01`) gegen einen lokalen Testserver (`qt/ntpserver.py`).

## NVMe-Gesundheit (SMART) - `ssd_zustand.c`, `nvme.c`
Get Log Page 02h (SMART / Health Information) ~15 s nach dem Start und alle 10 Minuten. Modellname aus Identify Controller.
- Geraete-Manager > Laufwerke: "NVMe-SSD: in Ordnung, 34 C, 3% abgenutzt" (bzw. "WARNUNG").
- `Hardware.log` (Abschnitt Laufwerke) und Shell-Befehl `ssdzustand`: Zustand, Temperatur, Abnutzung, Reservebereich,
  geschrieben/gelesen in GB, Betriebsstunden, Einschaltvorgaenge, unsichere Abschaltungen, Medien-/Datenfehler.
- Meldefenster "SSD-Zustand", wenn die SSD eine kritische Warnung neu setzt (Reserve unter Schwelle, Temperatur,
  Zuverlaessigkeit gesunken, nur noch lesbar, Puffer-Sicherung) oder 100 % Abnutzung meldet - je Warnung einmal,
  nur Fakten.
- Test: QEMU-NVMe mit `smart_critical_warning=1`.

## Hardware-Fehler 26.11.2026: Surface Go 2 (Touchpad, Touchscreen), Intel-PC 2018 (Neustart, Ausschalten)

### Surface Go 2: Touchpad (Type Cover) - `usb_hid.c`, `usb_hid_touchpad.c`, `hid_report_parser.c`, `usb.c`
Ursachen (aus dem Code, ohne Geraet):
- Beim Type Cover stecken Tastatur und Touchpad in EINER HID-Schnittstelle (Boot-Tastatur, Protokoll 1). Win95OS schaltete
  sie ins Boot-Protokoll - dort meldet nur die Tastatur. Das Touchpad wurde nur bei Protokoll-0-Geraeten gesucht.
- Der Report-Deskriptor wurde nur bis 512 Byte gelesen (Type Cover: ueber 1000 Byte).
- Der Parser kannte nur Felder mit Report Count 1; Precision-Touchpads legen "Confidence + Tip Switch" als ein Feld mit
  zwei Usages an - Tip Switch wurde nie gefunden. Gegen 100 echte Deskriptoren (Linux-Selbsttests,
  tools/testing/selftests/hid/tests/test_multitouch.py) geprueft: alt 72 von 100 erkannt, neu 100 von 100.
- Precision-Touchpads melden sich nach dem Einschalten als Maus; erst der Eingabemodus 3 (Feature 0x0D/0x52) schaltet
  die Fingerdaten frei - wurde nie gesetzt.
- SET_PROTOCOL ging an JEDE HID-Schnittstelle; Geraete ohne Boot-Unterstuetzung duerfen mit STALL antworten, danach
  scheiterte jeder weitere Steuertransfer (auch der Deskriptor). In QEMU nachgestellt: das USB-Tablett lieferte keinen
  Deskriptor mehr. Jetzt nur noch bei Subklasse 1.
Neu: Berichtsmodus fuer Geraete mit Touch/Maus (auch zusammen mit einer Tastatur): Tastaturberichte werden aus dem
Deskriptor gelesen und ins Boot-Format umgesetzt (auch NKRO-Bitreihen), LEDs mit Report-ID, Maeuse relativ und absolut,
Eingabemodus + Surface/Button Switch. Boot-Maeuse und reine Boot-Tastaturen laufen unveraendert.
Getestet: Rechner (Parser, Type-Cover-Deskriptor des Surface Book 2: Tastatur, Maus, Touchpad, Eingabemodus, LEDs),
QEMU (USB-Tablett jetzt im Berichtsmodus: Zeiger und Klicks; USB-Tastatur). Am Surface ungetestet.
xHCI (mit Freigabe, 26.11.): Lehnt ein Geraet eine Steueranfrage ab (STALL) oder bricht sie mit Babble/Uebertragungs-
fehler ab, setzt xhci.c Endpunkt 0 jetzt zurueck (Reset Endpoint + Set TR Dequeue Pointer); ein STALL in der Setup-Phase
wird erkannt (vorher Zeitlimit ohne Grund), ein Abbruch in der Datenphase beendet das Warten sofort. In QEMU mit
erzwungenem STALL (SET_PROTOCOL an das Tablett) geprueft: Endpunkt zurueckgesetzt, Deskriptor danach gelesen, Zeiger und
Tastatur laufen; USB-Stick unveraendert.

### Surface Go 2: Touchscreen (I2C) - `i2c_designware.c`, `i2c_hid_touchpad.c`, `aml.c/.h`
Ursachen:
- Die I2C-Controller von Skylake/Kaby Lake/Amber Lake (Intel 9D60-9D65, A160-A163, A2E0-A2E3) haben PCI-Klasse 0x1180,
  gesucht wurde nur 0x0C80: kein Controller gefunden.
- Controller im Stromsparzustand D3 / im LPSS-Reset / ohne Takt wurden nicht eingeschaltet.
- Report-Deskriptor ueber 512 Byte oder wMaxInputLength ueber 256: Geraet verworfen.
- AML-Katalog nur 64 Geraete, 160 Methoden, 192 Felder, 32 Regionen (echte Firmware hat ein Vielfaches); I2C-Adressen
  hoechstens 8; die Rohsuche lief nur, wenn der Katalog gar nichts fand (ein _CRS als Methode fehlte dann).
Neu: Klasse 0x1180 fuer bekannte Intel-I2C-Kennungen, vor jedem Schreiben Pruefung IC_COMP_TYPE = 0x44570140 (vorher
wurden auch SPI-Controller der Klasse 0x0C80 "eingerichtet"); D0, Resets loslassen, Takt an, 400-kHz-Zaehler fuer bekannte
Eingangstakte (nur wenn der Controller im Reset war); MMIO ungecacht abgebildet; ACPI-_PR0/_PS0 fuer PNP0C50-Geraete;
PNP0C50-Adressen zuerst, bis 24 Adressen, Rohsuche immer; SET_POWER + RESET fuer jedes Geraet; Eingabemodus;
je Abfrage nur die Laenge des Touch-Berichts. Hardware.log: neuer Abschnitt "Touchpad und Touchscreen ueber I2C",
USB-Geraete mit Deskriptorlaenge und Modus. Ungetestet (QEMU hat keinen DesignWare-I2C).

### Intel-PC 2018: Neustart haengt, Ausschalten nur halb - `power.c`, `acpi.c`
- Neustart: zuerst der UEFI-Laufzeitdienst ResetSystem (Kaltstart; die Systemtabelle sucht der Kernel selbst im
  Laufzeitspeicher, mit CRC-Pruefung - kein neuer Bootloader noetig), dann das Reset-Register der FADT, dann 0xCF9 als
  VOLLER Reset 0x0E (vorher 0x06, ein "harter" Reset ohne Stromunterbrechung; Linux nimmt standardmaessig 0x0E),
  Tastatur-Controller, Triple Fault.
- Ausschalten: \_PTS(5), PM1-Statusbits und GPE-Freigaben loeschen, UEFI ResetSystem(Shutdown), dann ACPI S5 mit
  Lesen-Aendern-Schreiben (vorher wurde u. a. SCI_EN mit 0 ueberschrieben), SLP_TYP und SLP_EN getrennt.
- \_S5_ nur noch an einer echten Definition (NameOp davor), WordPrefix gelesen; ohne \_S5_ auf Intel SLP_TYP 7 statt 5
  (5 ist auf Intel-Chipsaetzen S3 = Bereitschaft - passt zu "Bildschirm aus, Luefter laufen").
- Hardware.log: SLP_TYP, PM1a-Port, Reset-Register, UEFI-Dienst.
Getestet in QEMU: Neustart und Ausschalten ueber UEFI, Ausschalten ueber ACPI (UEFI abgeschaltet). Am PC ungetestet.
