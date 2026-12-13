# Win95OS

A from-scratch x86-64 UEFI operating system in C and Assembly,
in the style of Windows 95.

Ein von Grund auf selbst geschriebenes x86-64-UEFI-Betriebssystem
in C und Assembler im Stil von Windows 95.

![Win95OS – German interface with Start menu, Explorer, Command Prompt and Browser](screenshots/Win95OS-Screenshot-DE.jpg)

![Win95OS – English interface on real hardware with Tetris, Device Manager and Resource Monitor](screenshots/Win95OS-Screenshot-EN.jpg)

## Download

The current image is attached to the latest release:
https://github.com/95projects/WIN95OS/releases/latest

Write `win95os.img.xz` to a USB stick with Rufus or balenaEtcher
(no need to unpack it first) and boot from it via UEFI.

Installing can delete partitions. A backup beforehand avoids
data loss if the wrong partition is chosen.

Die Installation kann Partitionen löschen. Eine Sicherung
vorher verhindert Datenverlust, falls die falsche Partition
gewählt wird.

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

The online update server is only online now and then, for a short
time – most of the time the update function will not reach it. The
update package in each release is always available – how to copy it:
[INSTALL.md, section 7](INSTALL.md#7-updating--aktualisieren).

Updates are provided as is. There is no guarantee that an
update will install or run successfully on every system.
A backup of important files before updating avoids data loss
if something goes wrong.

Ein installiertes Win95OS lässt sich auf zwei Wegen aktualisieren:
- über die Update-Funktion in der Systemsteuerung
- manuell mit dem Update-Paket aus dem Release

Der Online-Update-Server ist nur ab und zu für kurze Zeit erreichbar –
meistens findet die Update-Funktion ihn nicht. Das Update-Paket im
jeweiligen Release ist dagegen immer verfügbar – so wird es kopiert:
[INSTALL.md, Abschnitt 7](INSTALL.md#7-updating--aktualisieren).

Updates werden ohne Gewähr bereitgestellt. Es gibt keine
Garantie, dass ein Update auf jedem System installiert wird
oder danach läuft. Eine Sicherung wichtiger Dateien vor dem
Update verhindert Datenverlust, falls etwas schiefgeht.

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

Win95OS: Mozilla Public License 2.0 (MPL-2.0), Copyright (c) 2026 Quadrat.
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
