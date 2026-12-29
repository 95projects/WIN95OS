# Win95OS

A from-scratch x86-64 UEFI operating system in C and Assembly,
in the style of Windows 95.

Ein von Grund auf selbst geschriebenes x86-64-UEFI-Betriebssystem
in C und Assembler im Stil von Windows 95.

![Win95OS – German interface with Start menu, Explorer, Command Prompt and Browser](screenshots/Win95OS-Screenshot-DE.jpg)

![Win95OS – English interface on real hardware with Tetris, Device Manager and Resource Monitor](screenshots/Win95OS-Screenshot-EN.jpg)

## Download

The current image (`win95os.img.xz`) is attached to the latest
release: https://github.com/95projects/WIN95OS/releases/latest

Write it to a USB stick (at least 4 GB) with Rufus or balenaEtcher –
no need to unpack it first – and boot from the stick via UEFI.
Writing the image erases everything on the USB stick.

Win95OS starts from the stick as a live system and on its own only
writes to the stick (settings, accounts). Your disks are changed only
by the installer: changes in its partition step are written
immediately, the installation itself at "Install now". The first
internal disk is preselected as target – check that it is the right
one. If the wrong disk or partition is chosen, data on it is lost –
a backup beforehand avoids that. Details: [INSTALL.md](INSTALL.md).

Das aktuelle Image (`win95os.img.xz`) hängt am neuesten Release:
https://github.com/95projects/WIN95OS/releases/latest

Mit Rufus oder balenaEtcher auf einen USB-Stick (mindestens 4 GB)
schreiben – vorher nicht entpacken – und per UEFI vom Stick starten.
Beim Schreiben wird alles auf dem USB-Stick gelöscht.

Win95OS startet vom Stick als Live-System und schreibt von sich aus
nur auf den Stick (Einstellungen, Konten). Die Festplatten verändert
nur der Installer: Änderungen im Partitionsschritt werden sofort
geschrieben, die Installation selbst bei „Jetzt installieren“. Als
Ziel ist die erste interne Platte vorgewählt – prüfen, ob es die
richtige ist. Wird die falsche Platte oder Partition gewählt, gehen
die Daten darauf verloren – eine Sicherung vorher verhindert das.
Details: [INSTALL.md](INSTALL.md).

## Installation

Win95OS starts from the USB stick as a live system – you can try it
without installing. Step-by-step instructions for a single system,
dual boot with Windows, Secure Boot and QEMU: [INSTALL.md](INSTALL.md)

Win95OS startet vom USB-Stick als Live-System – ausprobieren geht
auch ohne Installation. Schritt-für-Schritt-Anleitung für ein
Einzelsystem, Dual Boot mit Windows, Secure Boot und QEMU:
[INSTALL.md](INSTALL.md)

## Updates

An installed Win95OS can be updated in two ways:
- via the update function in the Control Panel (Systemsteuerung)
- manually with the update package from the release

Since v0.3.1 the update function uses the repository
[WIN95OS-Updates](https://github.com/95projects/WIN95OS-Updates) by
default. It searches only when you start it, and nothing is installed
without your confirmation. Older versions need the update package from
the release once – how to copy it:
[INSTALL.md, section 7](INSTALL.md#7-updating--aktualisieren).

Updates are provided as is. There is no guarantee that an
update will install or run successfully on every system.
A backup of important files before updating avoids data loss
if something goes wrong.

Ein installiertes Win95OS lässt sich auf zwei Wegen aktualisieren:
- über die Update-Funktion in der Systemsteuerung
- manuell mit dem Update-Paket aus dem Release

Seit v0.3.1 nutzt die Update-Funktion standardmäßig das Repository
[WIN95OS-Updates](https://github.com/95projects/WIN95OS-Updates).
Gesucht wird nur, wenn du es anstößt, und ohne deine Bestätigung wird
nichts eingespielt. Ältere Versionen brauchen einmal das Update-Paket
aus dem Release – so wird es kopiert:
[INSTALL.md, Abschnitt 7](INSTALL.md#7-updating--aktualisieren).

Updates werden ohne Gewähr bereitgestellt. Es gibt keine
Garantie, dass ein Update auf jedem System installiert wird
oder danach läuft. Eine Sicherung wichtiger Dateien vor dem
Update verhindert Datenverlust, falls etwas schiefgeht.

## Konferenz

The program *Konferenz* carries picture, sound and messages between
participants of a room. It needs a server of your own: a separate program for
a computer with Python 3 (OpenSSL creates the certificate). There is no public
server. The server and its guide are in the folder [konferenz](konferenz/).

Das Programm *Konferenz* überträgt Bild, Ton und Meldungen zwischen den
Teilnehmern eines Raums. Dafür braucht es einen eigenen Server: ein eigenes
Programm für einen Rechner mit Python 3 (das Zertifikat erzeugt OpenSSL).
Einen öffentlichen Server gibt es nicht. Server und Anleitung liegen im Ordner
[konferenz](konferenz/).

## Hardware

> **Note on the `*_STATUS.md` / `*_REAL_HARDWARE.md` files:** these are development
> notes and are partly older than the code. Some say "untested on real hardware"
> for things that work today. The list below is the current state.

### Real hardware (daily use)

Win95OS is installed permanently next to Windows on the developer's PC and is used
day to day: ASRock B850 Pro-A, AMD Ryzen 7 9700X, 32 GB RAM, NVMe SSD.

**Confirmed working**
- UEFI boot, all 8 cores (SMP), ACPI with own AML interpreter
- NVMe SSD (exFAT read/write, SSD health/temperature)
- USB (xHCI) with USB keyboard and mouse
- Ethernet: Realtek RTL8125 (2.5 GbE), onboard – no problems
- USB webcam (UVC)
- Bluetooth adapter (USB)
- Sound: HD Audio with Realtek codec, line out (since v0.2.3)

**Not tested on real hardware yet** (only in QEMU, some parts only as host tests)
- HDMI audio and recording (microphone)
- Mobile modem: calls, SMS, data, call audio, waking from standby
- Retro Watch over Bluetooth LE, call audio with a Bluetooth headset
- USB serial adapters (FTDI, CP210x, CH340, CDC-ACM)
- USB Ethernet adapters: ASIX AX88772, Realtek RTL8152
- eMMC, I2C touchscreens, battery level via RP2040

> **Emergency calls:** Win95OS is not a tested telephone. Emergency calls have
> not been tested and can fail.
>
> **Battery:** Win95OS controls neither charging nor cell protection. The level
> read via RP2040 is an estimate and no protection against deep discharge.
> Building with Li-ion cells is at your own risk.

**Detected, not working yet**
- Wi-Fi: MediaTek MT7922 – detected and firmware loaded, but no connection yet

**No own driver**
- Graphics cards (NVIDIA, AMD integrated graphics): run via the UEFI framebuffer
  (1920×1080), no hardware acceleration

> **Hinweis zu den `*_STATUS.md`- / `*_REAL_HARDWARE.md`-Dateien:** Das sind
> Entwicklungsnotizen, die teilweise älter als der Code sind. Manche sagen
> „auf echter Hardware ungetestet“ zu Dingen, die heute laufen. Der aktuelle
> Stand steht in der Liste unten.

### Echte Hardware (im Alltag)

Win95OS ist auf dem PC des Entwicklers dauerhaft neben Windows installiert und
wird im Alltag benutzt: ASRock B850 Pro-A, AMD Ryzen 7 9700X, 32 GB RAM, NVMe-SSD.

**Bestätigt funktionierend**
- UEFI-Start, alle 8 Kerne (SMP), ACPI mit eigenem AML-Interpreter
- NVMe-SSD (exFAT lesen/schreiben, SSD-Zustand/Temperatur)
- USB (xHCI) mit USB-Tastatur und -Maus
- Ethernet: Realtek RTL8125 (2,5 GbE), onboard – ohne Probleme
- USB-Webcam (UVC)
- Bluetooth-Adapter (USB)
- Ton: HD Audio mit Realtek-Codec, Line-Out (seit v0.2.3)

**Auf echter Hardware noch nicht getestet** (nur in QEMU, teils nur als Host-Test)
- HDMI-Ton und Aufnahme (Mikrofon)
- Mobilfunk-Modem: Anrufe, SMS, Daten, Gesprächston, Aufwachen aus dem Standby
- Retro Watch über Bluetooth LE, Gesprächston mit Bluetooth-Headset
- USB-Seriell-Adapter (FTDI, CP210x, CH340, CDC-ACM)
- USB-Ethernet-Adapter: ASIX AX88772, Realtek RTL8152
- eMMC, I2C-Touchscreens, Akkustand über RP2040

> **Notrufe:** Win95OS ist kein geprüftes Telefon. Notrufe sind nicht getestet
> und können scheitern.
>
> **Akku:** Win95OS steuert weder das Laden noch den Schutz der Zellen. Der über
> RP2040 gelesene Stand ist eine Schätzung und kein Schutz vor Tiefentladung.
> Der Selbstbau mit Li-Ion-Zellen geschieht auf eigene Gefahr.

**Erkannt, funktioniert noch nicht**
- WLAN: MediaTek MT7922 – erkannt, Firmware geladen, aber noch keine Verbindung

**Kein eigener Treiber**
- Grafikkarten (NVIDIA, integrierte AMD-Grafik): laufen über den UEFI-Framebuffer
  (1920×1080), ohne Hardwarebeschleunigung

## Building from source / Selbst bauen

Step-by-step instructions for Linux and Windows (WSL): [BUILD.md](BUILD.md)

Official releases are built and signed by the author. The signing
key is not part of this repository. A self-built Win95OS has no
certificate unless you create your own key; its updates are then
marked as "not signed", and Win95OS says so before installing them.
You decide whether to continue.

A signed image of your own always needs a rebuild: create your key
with `sh signing/schluessel_erzeugen.sh` first, then run `make`.
The key is built into the image. Without a rebuild, the unsigned
notice appears.

Schritt-für-Schritt-Anleitung für Linux und Windows (WSL): [BUILD.md](BUILD.md)

Offizielle Releases werden vom Autor gebaut und signiert. Der
Signaturschlüssel ist nicht Teil dieses Repositorys. Ein selbst
gebautes Win95OS hat ohne eigenen Schlüssel kein Zertifikat; seine
Updates gelten dann als „nicht signiert“, und Win95OS sagt das vor
dem Einspielen. Ob es weitergeht, entscheidest du selbst.

Ein eigenes signiertes Image braucht immer einen Neubau: zuerst
mit `sh signing/schluessel_erzeugen.sh` den Schlüssel erzeugen,
danach `make`. Der Schlüssel wird dabei ins Image eingebaut. Ohne
Neubau erscheint die Meldung „nicht signiert“.

## Your own programs and drivers / Eigene Programme und Treiber

Programs for Win95OS are built with the Program SDK in `programm-sdk/` – as a portable
`.ELF` or as an installable `.PKG` package, with templates for a complete program and
for sound: [programm-sdk/README.md](programm-sdk/README.md). Own drivers:
[treiber-sdk/README.md](treiber-sdk/README.md). Offering programs for `95get` from an
own package source (e.g. on GitHub): [PAKETQUELLE.md](PAKETQUELLE.md). Rules for the
user interface: [UI_KONVENTION.md](UI_KONVENTION.md).

Programme für Win95OS entstehen mit dem Programm-SDK in `programm-sdk/` – als portable
`.ELF` oder als installierbares `.PKG`-Paket, mit Vorlagen für ein vollständiges
Programm und für Ton: [programm-sdk/README.md](programm-sdk/README.md). Eigene Treiber:
[treiber-sdk/README.md](treiber-sdk/README.md). Programme für `95get` aus einer eigenen
Paketquelle anbieten (z. B. auf GitHub): [PAKETQUELLE.md](PAKETQUELLE.md). Regeln für
die Oberfläche: [UI_KONVENTION.md](UI_KONVENTION.md).

## Disclaimer

Win95OS is an independent hobby project. It is not affiliated with,
endorsed by or connected to Microsoft Corporation in any way.
"Windows" and "Windows 95" are trademarks of Microsoft Corporation
and are used here only to describe the visual style.

Win95OS is written from scratch. It contains no code, images, icons,
sounds or other assets from Microsoft Windows.

Win95OS ist ein unabhängiges Hobbyprojekt. Es steht in keiner
Verbindung zu Microsoft Corporation und wird von Microsoft weder
unterstützt noch gebilligt. „Windows“ und „Windows 95“ sind Marken
der Microsoft Corporation und werden hier nur zur Beschreibung des
optischen Stils verwendet.

Win95OS ist von Grund auf selbst geschrieben. Es enthält keinen Code,
keine Bilder, Icons, Klänge oder sonstigen Bestandteile aus Microsoft
Windows.

## License / Lizenz

Win95OS: Mozilla Public License 2.0 (MPL-2.0), Copyright (c) 2026-2027 Quadrat.
Third-party components keep their own licenses, see
C:\WIN95OS\Lizenzen in the system.

## Contributing / Mitwirken

This repository does not accept code contributions
(pull requests are disabled). Forks and modified
versions are welcome under the MPL-2.0.

Bug reports are welcome as issues. There is no
guarantee that any issue will ever be addressed –
maybe it will, maybe not.

Helpful attachments for bug reports:
- the hardware report: C:\WIN95OS\Hardware.log
- the USB report: C:\WIN95OS\USB.log
  (only if the problem is USB-related)

Please note before posting:
- Hardware.log contains the full MAC address of
  every network card (section "Netzwerk"). You can
  remove these lines before uploading.
- Hardware.log also contains SSD health data
  (temperature, wear, power-on hours, GB written).
  This is not a serial number, but it can be
  nearly unique for a single device.
- USB.log is overwritten on every plug/unplug
  and after wake-up. Copy it right after the
  problem occurs, otherwise it may already
  describe a later state.

---

Dieses Repository nimmt keine Code-Beiträge an
(Pull Requests sind deaktiviert). Forks und
geänderte Versionen sind unter der MPL-2.0 willkommen.

Fehlermeldungen sind als Issues willkommen. Es gibt
keine Garantie, dass ein Issue jemals bearbeitet
wird – vielleicht ja, vielleicht nicht.

Hilfreich als Anhang zu einer Fehlermeldung:
- der Hardwarebericht: C:\WIN95OS\Hardware.log
- der USB-Bericht: C:\WIN95OS\USB.log
  (nur wenn das Problem mit USB zu tun hat)

Gut zu wissen vor dem Hochladen:
- Hardware.log enthält die vollständige MAC-Adresse
  jeder Netzwerkkarte (Abschnitt "Netzwerk"). Diese
  Zeilen lassen sich vor dem Hochladen entfernen.
- Hardware.log enthält außerdem Zustandsdaten der SSD
  (Temperatur, Abnutzung, Betriebsstunden, geschriebene
  GB). Das ist keine Seriennummer, kann bei einem
  einzelnen Gerät aber fast eindeutig sein.
- USB.log wird bei jedem Ein-/Ausstecken und nach dem
  Aufwachen überschrieben. Direkt nach dem Auftreten
  des Problems kopiert, beschreibt sie genau diesen
  Zustand – später eventuell schon einen anderen.
