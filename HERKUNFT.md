# Origin, third-party code and licenses / Herkunft, Fremdcode und Lizenzen

As of 19 Dec 2026 / Stand 19.12.2026

Lines counted in C, headers, assembler, `.inc` and JavaScript (without `build/`):
about 705,000. Split:

Gezählt wurden Zeilen in C, Header, Assembler, `.inc` und JavaScript (ohne `build/`):
rund 705 000. Aufgeteilt:

| Part / Teil | Lines / Zeilen | Share / Anteil |
|---|---|---|
| Written from scratch<br>Selbst geschrieben | ~360,000 | ~51 % |
| Three third-party libraries: mbedTLS (~162,000), QuickJS (~83,000), Opus (~35,000)<br>Drei fremde Bibliotheken: mbedTLS (~162 000), QuickJS (~83 000), Opus (~35 000) | ~280,000 | ~40 % |
| Other third-party code: gnu-efi (only for building the boot programs), generated Wayland protocol code, rtw88 tables<br>Übriges Fremdes: gnu-efi (nur zum Bauen der Startprogramme), erzeugter Wayland-Protokollcode, rtw88-Tabellen | ~31,000 | ~4 % |
| Generated data (embedded helper DLLs, tables from specifications, certificates, translation table and others)<br>Erzeugte Daten (eingebettete Hilfs-DLLs, Tabellen aus Spezifikationen, Zertifikate, Übersetzungstabelle u. a.) | ~30,000 | ~4 % |

By lines it is roughly half and half. But almost all of the third-party share is in
**three general-purpose libraries**: TLS cryptography (mbedTLS), a JavaScript engine
(QuickJS) and an Opus audio decoder. By components, almost everything is written from
scratch (section 1): bootloader, boot manager, kernel, memory management, SMP,
ACPI/AML, all drivers, FAT32/exFAT, the network stack (up to HTTP/2, HTTP/3 and QUIC),
user interface and window manager, the browser engine (HTML, CSS, layout, WebGL), the
video decoders (H.264, VP9, AV1, AAC), the Windows and Linux compatibility layers and
all programs.

Nach Zeilen ist das ungefähr halb und halb. Fast der ganze Fremdanteil steckt aber in
**drei Allzweck-Bibliotheken**: TLS-Kryptografie (mbedTLS), eine JavaScript-Engine
(QuickJS) und ein Opus-Audio-Decoder. Nach Bestandteilen ist fast alles selbst
geschrieben (Abschnitt 1): Bootloader, Bootmanager, Kernel, Speicherverwaltung, SMP,
ACPI/AML, alle Treiber, FAT32/exFAT, der Netzwerk-Stack (bis HTTP/2, HTTP/3 und QUIC),
Oberfläche und Fenstermanager, die Browser-Engine (HTML, CSS, Layout, WebGL), die
Video-Decoder (H.264, VP9, AV1, AAC), die Windows- und Linux-Kompatibilitätsschicht und
alle Programme.

This is a line count, not a check of the origin of every single file; the line between
"written from scratch" and "generated" is blurry (e.g. tables that an own script
generates from a specification). In addition there is the Linux file system (binary
files, section 2). This is an inventory, not legal advice.

Das ist ein Zeilenvergleich, keine Prüfung der Herkunft jeder einzelnen Datei; die
Grenze zwischen „selbst geschrieben“ und „erzeugt“ ist unscharf (z. B. Tabellen, die ein
eigenes Skript aus einer Spezifikation erzeugt). Dazu kommt das Linux-Dateisystem
(Binärdateien, Abschnitt 2). Dies ist eine Bestandsaufnahme, keine Rechtsberatung.

**License texts on the system:** all license texts named in section 2 are in the source
under `lizenzen/` and on every medium and every installation under
`C:\WIN95OS\Lizenzen\` (overview: `LIESMICH.TXT`, Linux packages in the subfolder
`LINUX\`).

**Lizenztexte auf dem System:** Alle in Abschnitt 2 genannten Lizenztexte liegen im
Quellcode unter `lizenzen/` und auf jedem Medium und jeder Installation unter
`C:\WIN95OS\Lizenzen\` (Übersicht: `LIESMICH.TXT`, Linux-Pakete im Unterordner
`LINUX\`).

## 1. Written from scratch / Selbst geschrieben

Kernel (memory, tasks, multiple processors, FAT32, user interface), drivers (USB/xHCI,
NVMe, AHCI, network cards, Wi-Fi, Bluetooth), network (IP, TCP, DNS, DHCP, HTTP, TLS
integration), browser (HTML, CSS, layout, JavaScript integration), video/audio decoders
(H.264, VP9, AV1, AAC, MP4, WebM), PDF generation, boot manager, all programs. The
system sounds and the game sounds are synthesized by the project itself
(`tools/klaenge_erzeugen.py`, `userlib/spielton.h`), not the Windows 95 sounds. Drivers
are written from public data sheets and knowledge about Linux drivers; there was no
line-by-line origin check.

Kernel (Speicher, Tasks, mehrere Prozessoren, FAT32, Oberfläche), Treiber (USB/xHCI,
NVMe, AHCI, Netzwerkkarten, WLAN, Bluetooth), Netzwerk (IP, TCP, DNS, DHCP, HTTP,
TLS-Anbindung), Browser (HTML, CSS, Layout, JavaScript-Anbindung), Video-/Audio-Decoder
(H.264, VP9, AV1, AAC, MP4, WebM), PDF-Erzeugung, Bootmanager, alle Programme. Die
Systemklänge und die Spielklänge sind selbst synthetisiert (`tools/klaenge_erzeugen.py`,
`userlib/spielton.h`), nicht die Windows-95-Klänge. Treiber sind nach öffentlichen
Datenblättern und Wissen über Linux-Treiber geschrieben; eine
Zeile-für-Zeile-Herkunftsprüfung gab es nicht.

## 2. Third-party parts and their licenses / Fremdteile und ihre Lizenzen

| Part / Teil | Where / Wo | Extent / Umfang | License / Lizenz | Obligations when passing on / Pflichten bei Weitergabe |
|---|---|---|---|---|
| mbedTLS 4.2.0 + TF-PSA-Crypto 1.2.0 | `kernel/thirdparty/mbedtls` | ~160,000 lines / Zeilen | Apache-2.0 OR / ODER GPL-2.0-or-later; chosen here / hier gewählt: **Apache-2.0** | Include the Apache-2.0 license text, keep copyright notices, mark changes<br>Lizenztext Apache-2.0 beilegen, Urheberrechtshinweise behalten, Änderungen kenntlich machen |
| QuickJS-ng (JavaScript) | `kernel/thirdparty/quickjs` | ~83,000 lines, unchanged<br>~83 000 Zeilen, unverändert | **MIT** (`LICENSE` included / liegt bei) | Include copyright notice and license text<br>Urheberrechtshinweis und Lizenztext beilegen |
| Opus (Xiph.Org, Skype and others / u. a.) | `kernel/thirdparty/opus` | ~35,000 lines / Zeilen | **BSD-3-Clause** (notice in the source files / Hinweis in den Quelldateien) | Reproduce the notice in the documentation also when passing on without source (binary); do not use the authors' names for advertising<br>Hinweis auch bei Weitergabe ohne Quellcode (binär) in der Dokumentation wiedergeben; Namen der Urheber nicht zur Werbung verwenden |
| gnu-efi | linked only into the boot programs `BOOTX64.EFI`/`BOOTMGR.EFI`<br>nur in die Startprogramme `BOOTX64.EFI`/`BOOTMGR.EFI` gelinkt | build host library<br>Bibliothek des Bauhosts | BSD-3-Clause-HP or / bzw. BSD (Intel) | Include copyright notice<br>Urheberrechtshinweis beilegen |
| Firmware MediaTek MT7922 (Wi-Fi, Bluetooth / WLAN, Bluetooth) | `firmware/`, built into the kernel / in den Kernel eingebunden | 3 files, about 1.9 MB, unchanged<br>3 Dateien, ca. 1,9 MB, unverändert | Redistributable, **LICENCE.mediatek** (text read, included: `FIRMWARE-MEDIATEK.TXT`)<br>(Wortlaut gelesen, liegt bei) | Use/redistribution for devices with MediaTek chips; not as part of the Linux kernel or in a form that puts the files under GPL/LGPL (Win95OS is not under the GPL). The included files are older versions than linux-firmware of 26 Nov 2026 (BT 517398 instead of 517590 bytes, Wi-Fi RAM 1231252 instead of 1233748 bytes)<br>Nutzung/Weitergabe für Geräte mit MediaTek-Chips; nicht als Teil des Linux-Kernels oder in einer Form, die die Dateien unter GPL/LGPL stellt (Win95OS steht nicht unter GPL). Die eingebundenen Dateien sind ältere Fassungen als linux-firmware vom 26.11.2026 (BT 517398 statt 517590 Byte, WLAN-RAM 1231252 statt 1233748 Byte) |
| Firmware Realtek (Wi-Fi RTL8822BE, Bluetooth rtl_bt / WLAN RTL8822BE, Bluetooth rtl_bt) | `firmware/`, built into the kernel / in den Kernel eingebunden | 11 files, unchanged<br>11 Dateien, unverändert | Redistributable, **LICENCE.rtlwifi_firmware.txt** (text read, included: `FIRMWARE-REALTEK.TXT`)<br>(Wortlaut gelesen, liegt bei) | Binary form only, unchanged; copyright notice and disclaimer in the documentation; do not use the name Realtek for advertising; reverse engineering/disassembling prohibited. Checked against linux-firmware of 26 Nov 2026: rtw8822b_fw, rtl8723a/b, rtl8761a, rtl8821a, rtl8821c_config, rtl8822b bit-identical; rtl8723d_fw, rtl8821c_fw, rtl8822cu_fw older versions; **rtl8723d_config.bin (10 bytes) does not exist there** (origin: older mirror, cannot be verified)<br>Nur Binärform ohne Änderung; Copyright-Hinweis und Haftungsausschluss in der Dokumentation; Name Realtek nicht zur Werbung; Zurückentwickeln/Disassemblieren untersagt. Gegen linux-firmware vom 26.11.2026 geprüft: rtw8822b_fw, rtl8723a/b, rtl8761a, rtl8821a, rtl8821c_config, rtl8822b bitgleich; rtl8723d_fw, rtl8821c_fw, rtl8822cu_fw ältere Fassungen; **rtl8723d_config.bin (10 Byte) gibt es dort nicht** (Herkunft: älterer Spiegel, nicht nachprüfbar) |
| Firmware Intel Wi-Fi (iwlwifi) / Intel WLAN (iwlwifi) | `firmware/`, built into the kernel / in den Kernel eingebunden | 12 files (9 .ucode, 3 .pnvm), about 14 MB, unchanged; linux-firmware commit fd9c15ee (26 Nov 2026), checked bit-identical (list in `firmware/WHENCE.md`)<br>12 Dateien (9 .ucode, 3 .pnvm), ca. 14 MB, unverändert; linux-firmware Commit fd9c15ee (26.11.2026), bitgleich geprüft (Liste in `firmware/WHENCE.md`) | Redistributable, **LICENCE.iwlwifi_firmware** (text read, included: `FIRMWARE-INTEL-IWLWIFI.TXT`)<br>(Wortlaut gelesen, liegt bei) | Binary form only, unchanged; copyright notice and disclaimer in the documentation; do not use the name Intel for advertising; reverse engineering/disassembling prohibited. The **patent license** in it applies only together with an operating system under an OSI-approved open-source license – Win95OS has been under the MPL-2.0 (OSI-approved) since 9 Dec 2026, so the condition is met<br>Nur Binärform ohne Änderung; Copyright-Hinweis und Haftungsausschluss in der Dokumentation; Name Intel nicht zur Werbung; Zurückentwickeln/Disassemblieren untersagt. Die **Patentlizenz** darin gilt nur in Verbindung mit einem Betriebssystem unter einer OSI-anerkannten Open-Source-Lizenz – Win95OS steht seit 09.12.2026 unter MPL-2.0 (OSI-anerkannt), die Bedingung ist damit erfüllt |
| Firmware Intel Bluetooth (ibt) | `firmware/` | **not included** (the kernel looks for it on the disk, see `kernel/bt_intel.c`)<br>**nicht enthalten** (der Kernel sucht sie auf der Platte, siehe `kernel/bt_intel.c`) | LICENCE.ibt_firmware (text read, conditions like Realtek)<br>(Wortlaut gelesen, Bedingungen wie Realtek) | Only when included: put the license text into `lizenzen/`<br>Erst beim Einbinden: Lizenztext nach `lizenzen/` legen |
| Mozilla root certificates (subset)<br>Mozilla-Wurzelzertifikate (Teilmenge) | `kernel/mozilla_root_zertifikate.c` | data / Daten | **MPL-2.0** (Mozilla certificate list / Zertifikatsliste) | Keep the source of this file available, name the license<br>Quelltext der Datei verfügbar halten, Lizenz nennen |
| GNU Unifont (special characters of the system font / Sonderzeichen der Systemschrift) | `kernel/font.c` | subset / Teilmenge | GPL-2.0-or-later with font exception OR SIL OFL 1.1; meant here: **OFL 1.1**<br>GPL-2.0-or-later mit Schriftausnahme ODER SIL OFL 1.1; hier gemeint: **OFL 1.1** | OFL: include notice/license text; do not sell the font on its own (bundled with software is allowed)<br>OFL: Hinweis/Lizenztext beilegen; Schrift nicht allein verkaufen (mit Software gebündelt erlaubt) |
| Liberation fonts (PDF substitute fonts)<br>Liberation-Schriften (PDF-Ersatzschriften) | `userlib/pdf_fontdata.h` | subsets / Teilmengen | SIL OFL 1.1 | as above / wie oben |
| DejaVu Sans (PDF substitute font / PDF-Ersatzschrift) | `userlib/pdf_fontdata.h` | subset / Teilmenge | Bitstream Vera license (free; do not sell the font on its own; do not call a modified version "DejaVu"/"Bitstream Vera")<br>Bitstream-Vera-Lizenz (frei, Schrift nicht allein verkaufen, geänderte Fassung nicht „DejaVu“/„Bitstream Vera“ nennen) | Include license text<br>Lizenztext beilegen |
| Liberation Sans/Serif/Mono and DejaVu Sans (system fonts for DirectWrite)<br>Liberation Sans/Serif/Mono und DejaVu Sans (Systemschriften für DirectWrite) | `schriften/` → `\WIN95OS\SCHRIFTEN` | 10 TTF files unchanged (Debian packages fonts-liberation, fonts-dejavu-core)<br>10 TTF-Dateien unverändert (Debian-Pakete fonts-liberation, fonts-dejavu-core) | SIL OFL 1.1 or / bzw. Bitstream Vera license / Bitstream-Vera-Lizenz | License texts included (`schriften/LIZENZ-LIBERATION.TXT`, `schriften/LIZENZ-DEJAVU.TXT`, both also in the image); do not sell the fonts on their own<br>Lizenztexte liegen bei (beide auch im Abbild); Schriften nicht allein verkaufen |
| Droid Sans Fallback Full (CJK substitute font in the browser, Nov 2026)<br>(CJK-Ersatzschrift im Browser, Nov 2026) | `schriften/DroidSansFallbackFull.ttf` → `\WIN95OS\SCHRIFTEN` | unchanged, from / unverändert, aus https://github.com/aosp-mirror/platform_frameworks_base (data/fonts) | Apache-2.0 | Include notice + license text (`schriften/LIZENZ-DROID.TXT`, `lizenzen/DROID-APACHE-2.0.TXT`)<br>Hinweis + Lizenztext beilegen |
| Noto Emoji (monochrome emoji substitute font in the browser, Nov 2026)<br>(einfarbige Emoji-Ersatzschrift im Browser, Nov 2026) | `schriften/NotoEmoji-Regular.ttf` → `\WIN95OS\SCHRIFTEN` | unchanged (variable font `NotoEmoji[wght].ttf` from https://github.com/google/fonts, ofl/notoemoji; the default instance is used)<br>unverändert (variable Schrift aus google/fonts; benutzt wird die Standardinstanz) | SIL OFL 1.1 | Include license text (`schriften/LIZENZ-NOTOEMOJI.TXT`, `lizenzen/NOTO-EMOJI-OFL-1.1.TXT`); do not sell on its own<br>Lizenztext beilegen; nicht allein verkaufen |
| Nanum Gothic (Korean substitute font in the browser, Nov 2026)<br>(koreanische Ersatzschrift im Browser, Nov 2026) | `schriften/NanumGothic-Regular.ttf` → `\WIN95OS\SCHRIFTEN` | unchanged, from / unverändert, aus https://github.com/google/fonts (ofl/nanumgothic) | SIL OFL 1.1 | Include license text (`schriften/LIZENZ-NANUM.TXT`, `lizenzen/NANUM-OFL-1.1.TXT`); do not sell on its own<br>Lizenztext beilegen; nicht allein verkaufen |
| libvpx (VP9 tables and computations / VP9-Tabellen und Rechenwege) | `kernel/vp9*.c/.inc` | tables, logic rebuilt<br>Tabellen, Logik nachgebaut | **BSD-3-Clause** + patent grant / Patentzusage (Copyright The WebM Project Authors) | Include notice and license text (`LIBVPX-BSD.TXT`)<br>Hinweis und Lizenztext beilegen |
| rtw88 tables (Realtek RTL8822BE)<br>rtw88-Tabellen (Realtek RTL8822BE) | `kernel/rtw88_src/` | ~7,400 lines of generated tables<br>~7 400 Zeilen erzeugte Tabellen | GPL-2.0 OR / ODER BSD-3-Clause; chosen here / hier gewählt: **BSD-3-Clause** | Include notice and license text (`RTW88-TABELLEN-BSD-3-CLAUSE.TXT`)<br>Hinweis und Lizenztext beilegen |
| FreeBSD `ure` driver (Realtek RTL8152)<br>FreeBSD-Treiber `ure` (Realtek RTL8152) | `kernel/usb_rtl8152.c` | register values and start-up sequence, rewritten<br>Registerwerte und Startfolge, neu aufgeschrieben | **BSD-2-Clause** (Copyright Kevin Lo) | Include notice and license text (`RTL8152-BSD-2-CLAUSE.TXT`)<br>Hinweis und Lizenztext beilegen |
| Wayland protocol code (generated by wayland-scanner)<br>Wayland-Protokollcode (vom wayland-scanner erzeugt) | `tools/wayland/*-code.c, *-server.h, *-client.h`, in `/usr/bin/wlkomp`, `wlclient` in the Linux file system / im Linux-Dateisystem | ~9,000 lines / Zeilen | **MIT (Expat)** | Include notice and license text (`WAYLAND-MIT.TXT`)<br>Hinweis und Lizenztext beilegen |
| **Mesa 3D (OpenGL for Windows programs)**<br>**Mesa 3D (OpenGL für Windows-Programme)**, 25.2.8 | `opengl/win64/` + `opengl/win32/` (`opengl32.dll`, `libgallium_wgl.dll`), on the medium / auf dem Medium `C:\WIN95OS\OPENGL\64` + `\32`; recipe / Bauanleitung `tools/opengl/mesa_bauen.sh` | built from the unchanged Mesa source with mingw-w64 (software renderer softpipe), 64 + 32 bit; includes zlib 1.3.1 and the statically linked GCC runtime<br>aus dem unveränderten Mesa-Quellcode mit mingw-w64 gebaut (Software-Renderer softpipe), 64 + 32 Bit; enthält zlib 1.3.1 und die statisch gebundene GCC-Laufzeit | **MIT** (individual files may carry other notices, e.g. BSD-2-Clause, Apache-2.0); zlib: zlib license; GCC runtime: GPL-3.0 with Runtime Library Exception<br>**MIT** (einzelne Dateien können andere Hinweise tragen, z. B. BSD-2-Clause, Apache-2.0); zlib: zlib-Lizenz; GCC-Laufzeit: GPL-3.0 mit Runtime-Library-Ausnahme | Include notice and license text (`MESA-MIT.TXT`, `ZLIB-LIZENZ.TXT`). Source: https://archive.mesa3d.org/mesa-25.2.8.tar.xz (exactly this version / genau diese Version)<br>Hinweis und Lizenztext beilegen. Quelle: wie links |
| **.NET 8 runtime (Linux layer)**<br>**.NET 8 Laufzeit (Linux-Schicht)**, 8.0.34 | in the Linux image / im Linux-Abbild `/usr/lib/dotnet`; recipe / Rezept `tools/rootfs/dotnet_ergaenzen.sh` | unchanged Ubuntu 24.04 packages dotnet-host-8.0, dotnet-hostfxr-8.0, dotnet-runtime-8.0 (8.0.34-0ubuntu1~24.04.1); source: `apt-get source dotnet8`<br>unveränderte Ubuntu-24.04-Pakete; Quelle: `apt-get source dotnet8` | **MIT** (`lizenzen/DOTNET-MIT.TXT`) |
| **.NET 8 runtime for Windows (not shipped)**<br>**.NET 8 Laufzeit für Windows (nicht mitgeliefert)** | Win95OS only reads it from `C:\Program Files\dotnet` / liest sie nur aus diesem Ordner | not included in the source tree or the image / weder im Quellbaum noch im Abbild | MIT (Microsoft), download from dotnet.microsoft.com | nothing to pass on; the user downloads it / nichts weiterzugeben, der Nutzer lädt sie selbst |
| DejaVu Sans Mono (rasterized / gerastert) | `kernel/font_gross.h` (16×24 bitmap font / Bitmapschrift) | subset / Teilmenge | Bitstream Vera license / Bitstream-Vera-Lizenz | like DejaVu above / wie DejaVu oben (`DEJAVU.TXT`) |
| AV1 tables from the AV1 specification (AOMedia)<br>AV1-Tabellen aus der AV1-Spezifikation (AOMedia) | `kernel/av1_tab.inc` | tables / Tabellen | **not checked** (license of the specification or AOM patent license)<br>**nicht geprüft** (Lizenz der Spezifikation bzw. AOM-Patentlizenz) | check before passing on<br>vor einer Weitergabe prüfen |
| **Linux file system** (programs and libraries for the Linux runtime)<br>**Linux-Dateisystem** (Programme und Bibliotheken für die Linux-Laufzeit) | `linux/LINUX.000` … (1.5 GB, ext2), on the medium / auf dem Medium `C:\LINUX.000` … | 491 files, about 475 of them from about 115 Ubuntu 24.04 packages, checked bit-identical with the package files (incl. glibc, alsa-lib, bash, coreutils, BusyBox, curl, OpenSSL, Mesa, LLVM, ICU, X11/xcb, Vulkan), plus own helper programs (`wlkomp`, `wlclient`, `vkthree`, `x11-start`, keyboard layouts)<br>491 Dateien, davon rund 475 aus rund 115 Ubuntu-24.04-Paketen, bitgleich mit den Paketdateien geprüft, sowie eigene Hilfsprogramme (`wlkomp`, `wlclient`, `vkthree`, `x11-start`, Tastaturbelegungen) | per package / je Paket: **GPL-2.0/3.0, LGPL-2.1/3.0**, MIT, BSD, Apache-2.0, MPL-2.0 and others / u. a. | Copyright file per package and package list with versions included (`LINUX\`). **GPL/LGPL require the source code when passing on** (see section 3, point 3)<br>Copyright-Datei je Paket und Paketliste mit Versionen liegen bei (`LINUX\`). **GPL/LGPL verlangen bei Weitergabe den Quellcode** (siehe Abschnitt 3, Punkt 3) |

Tools used for building (gcc, nasm, ld, mtools, OVMF/QEMU for testing) are not shipped
and create no obligations.

Beim Bauen genutzte Werkzeuge (gcc, nasm, ld, mtools, OVMF/QEMU zum Testen) werden
nicht ausgeliefert und stellen keine Pflichten.

## 3. How the system could in theory be passed on or sold / Wie man das System theoretisch weitergeben oder verkaufen könnte

All chosen licenses (Apache-2.0, MIT, BSD, OFL, MPL) allow passing on **also for
money**, also without publishing your own source code. There is no obligation to
release GPL source for the own part as long as the GPL alternatives (mbedTLS, Unifont)
are not chosen. What would be needed:

Alle gewählten Lizenzen (Apache-2.0, MIT, BSD, OFL, MPL) erlauben Weitergabe **auch
gegen Geld**, auch ohne den eigenen Quellcode herauszugeben. Es gibt keinen Zwang zu
GPL-Quellcode für den eigenen Teil, solange die GPL-Zweitoptionen (mbedTLS, Unifont)
nicht gewählt werden. Nötig wäre:

1. **Own license: Mozilla Public License 2.0** (decision of 9 Dec 2026, Copyright (c)
   2026 Quadrat). `LICENSE` is in the root folder, a copy on the medium under
   `C:\WIN95OS\Lizenzen\WIN95OS-MPL-2.0.TXT`. Every own source file carries the MPL
   notice in its header (`SPDX-License-Identifier: MPL-2.0`, below it
   `Copyright (c) 2026 Quadrat` and the text from "Exhibit A" of the MPL-2.0; set and
   check with `python3 tools/lizenzkopf_setzen.py`, the exceptions are listed there).
   Excluded are third-party code (`kernel/thirdparty`, `rtw88_src`, `tools/gnu-efi`,
   generated Wayland code), font and certificate data, VP9/AV1 tables. **The MPL-2.0
   allows passing on, modifying and also selling**; it only requires that the source of
   modified MPL files stays open. There is deliberately no ban on selling (that would no
   longer be an open-source license).
   **Open, without header until checked:** `kernel/ath5k.c`, `rtl8125.c/.h`,
   `rtl8168.c/.h`, `rtl8822be.h` – their comments name GPL Linux drivers as the source
   for register offsets; whether that is a copy of protected code has not been checked.
   To be clarified before a publication.

1. **Eigene Lizenz: Mozilla Public License 2.0** (Entscheidung vom 09.12.2026,
   Copyright (c) 2026 Quadrat). `LICENSE` liegt im Wurzelordner, eine Kopie auf dem
   Medium unter `C:\WIN95OS\Lizenzen\WIN95OS-MPL-2.0.TXT`. Jede eigene Quelldatei trägt
   den MPL-Hinweis in der Kopfzeile (`SPDX-License-Identifier: MPL-2.0`, darunter
   `Copyright (c) 2026 Quadrat` und der Text aus „Exhibit A“ der MPL-2.0; setzen und
   prüfen: `python3 tools/lizenzkopf_setzen.py`, die Ausnahmen stehen dort in einer
   Liste). Ausgenommen sind Fremdcode (`kernel/thirdparty`, `rtw88_src`,
   `tools/gnu-efi`, erzeugter Wayland-Code), Schrift- und Zertifikatsdaten,
   VP9-/AV1-Tabellen. **MPL-2.0 erlaubt Weitergabe, Änderung und auch Verkauf**; sie
   verlangt nur, dass der Quelltext geänderter MPL-Dateien offen bleibt. Ein
   Verkaufsverbot gibt es bewusst nicht (wäre keine Open-Source-Lizenz mehr).
   **Offen, ohne Kopfzeile bis zur Prüfung:** `kernel/ath5k.c`, `rtl8125.c/.h`,
   `rtl8168.c/.h`, `rtl8822be.h` – ihre Kommentare nennen GPL-Linux-Treiber als Vorlage
   für Registeroffsets; ob das Übernahme geschützten Codes ist, ist nicht geprüft. Vor
   einer Veröffentlichung klären.

2. **Ship license texts and notices** (section 2): done, they are on every medium under
   `C:\WIN95OS\Lizenzen\` (source `lizenzen/`). Opus and the other BSD parts require the
   notice also for pure binary distribution; a reference in the "About" dialog is still
   missing.

2. **Lizenztexte und Hinweise mitliefern** (Abschnitt 2): erledigt, sie liegen auf jedem
   Medium unter `C:\WIN95OS\Lizenzen\` (Quelle `lizenzen/`). Opus und die anderen
   BSD-Teile verlangen den Hinweis auch bei reiner Binärweitergabe; ein Verweis im
   „Über“-Dialog fehlt noch.

3. **Source code for the Linux file system.** It contains GPL and LGPL programs (e.g.
   bash, coreutils, BusyBox, glibc, alsa-lib). Whoever passes them on in binary form must include
   the matching source code or a written offer for it, valid for three years (GPL-2.0
   section 3a/3b, GPL-3.0 section 6). Merely passing on Ubuntu's offer (3c) is not
   allowed for commercial distribution. Source packages and versions are listed in
   `lizenzen/LINUX/PAKETE.TXT`; the source code is in the Ubuntu archive
   (`apt-get source <source package>=<version>`). Without the Linux file system (folder
   `linux/` empty) this obligation does not apply.

3. **Quellcode für das Linux-Dateisystem.** Es enthält GPL- und LGPL-Programme (z. B.
   bash, coreutils, BusyBox, glibc, alsa-lib). Wer sie in Binärform weitergibt, muss den passenden
   Quellcode mitliefern oder ein schriftliches, drei Jahre gültiges Angebot dafür
   beilegen (GPL-2.0 Abschnitt 3a/3b, GPL-3.0 Abschnitt 6). Nur das Weiterreichen des
   Ubuntu-Angebots (3c) ist bei kommerzieller Weitergabe nicht erlaubt. Quellpakete und
   Versionen stehen in `lizenzen/LINUX/PAKETE.TXT`; der Quellcode liegt im
   Ubuntu-Archiv (`apt-get source <Quellpaket>=<Version>`). Ohne das Linux-Dateisystem
   (Ordner `linux/` leer) entfällt diese Pflicht.

4. **Firmware licenses** have been read (section 2). Without the firmware the Wi-Fi and
   Bluetooth cards do not work; if it is not shipped, users have to obtain it
   themselves.

4. **Firmware-Lizenzen** sind gelesen (Abschnitt 2). Ohne die Firmware funktionieren die
   WLAN-/Bluetooth-Karten nicht; wird sie nicht mitgeliefert, muss der Nutzer sie selbst
   besorgen.

5. **Do not ship keys.** Since Nov 2026 there is no real private key in the tree: the
   Secure Boot key is in `~/.win95os-signatur/` (see `signing/README.md`), the TLS
   server key is created per installation on first use (`C:\WIN95OS\SYSTEM\TLS\`, see
   `kernel/tls.c`). Only throw-away test keys remain in the tree
   (`tools/uefi_test/sb/`). Check anyway before passing on: `grep -rl "PRIVATE KEY" .`

5. **Schlüssel nicht mitliefern.** Seit Nov 2026 liegt im Baum kein echter privater
   Schlüssel mehr: Der Secure-Boot-Schlüssel liegt in `~/.win95os-signatur/` (siehe
   `signing/README.md`), der TLS-Server-Schlüssel wird je Installation beim ersten
   Gebrauch erzeugt (`C:\WIN95OS\SYSTEM\TLS\`, siehe `kernel/tls.c`). Im Baum bleiben nur
   Wegwerf-Testschlüssel (`tools/uefi_test/sb/`). Vor einer Weitergabe trotzdem prüfen:
   `grep -rl "PRIVATE KEY" .`

6. **Name and look.** "Windows" is a trademark of Microsoft; "Win95OS" and the
   Windows 95 look are a trademark and trade-dress risk as soon as it is sold
   (confusion, appearance of a connection). According to the current state, own
   images, icons and sounds are self-made; that has to be checked again before selling.
   A name of its own without "Windows"/"Win" avoids this risk.

6. **Name und Aussehen.** „Windows“ ist eine Marke von Microsoft; „Win95OS“ und die
   Windows-95-Optik sind ein Marken- und Aufmachungsrisiko, sobald verkauft wird
   (Verwechslung, Anschein einer Verbindung). Eigene Bilder, Symbole und Klänge sind laut
   Stand selbst erzeugt; das ist vor dem Verkauf nochmals zu prüfen. Ein eigener Name
   ohne „Windows“/„Win“ vermeidet dieses Risiko.

7. **Warranty.** Without a disclaimer, the seller is liable under German law depending
   on the contract; the third-party licenses exclude their own warranty, but customers
   do not get that automatically. When selling to consumers, warranty, right of
   withdrawal and tax obligations apply (even at 20 cents per copy). Only a lawyer can
   give binding advice on this.

7. **Gewährleistung.** Ohne Haftungsausschluss haftet der Verkäufer nach deutschem Recht
   je nach Vertrag; die Fremdlizenzen schließen ihre eigene Gewährleistung aus, die
   Kunden bekommen das nicht automatisch. Bei Verkauf an Verbraucher gelten
   Gewährleistung, Widerruf und Steuerpflicht (auch bei 20 Cent je Stück). Dazu kann nur
   ein Anwalt verbindlich beraten.

8. **Patents.** Video codecs (H.264, AAC, VP9, AV1) can touch patent pools; a code
   license being free does not mean freedom from patents. Distribution for money in
   countries with software patents can trigger fees. This has not been checked.

8. **Patente.** Videocodecs (H.264, AAC, VP9, AV1) können Patentpools berühren;
   Lizenzfreiheit des Codes heißt nicht Patentfreiheit. Weitergabe gegen Geld in Ländern
   mit Softwarepatenten kann Gebühren auslösen. Das ist nicht geprüft.

## Notes on individual drivers and parts / Hinweise zu einzelnen Treibern und Teilen

### NTFS and ext2/3/4 read drivers (Dec 2026) / NTFS- und ext2/3/4-Lesetreiber (Dez 2026)

`kernel/ntfs_ro.c`, `kernel/ext_ro.c`, `kernel/rofs.c`: **own implementation**, read
only, without third-party code. Based on the publicly described disk formats (ext:
kernel.org documentation "ext4 Data Structures"; NTFS: freely available format
descriptions – Microsoft never officially specified NTFS). For checking, images were
created with `mke2fs`/`mkntfs`/`ntfs-3g` and compared with the drivers file by file;
their source code was not read or copied. A license text file is therefore not needed.
Own code is under the MPL-2.0 like the rest of the project.

`kernel/ntfs_ro.c`, `kernel/ext_ro.c`, `kernel/rofs.c`: **eigene Umsetzung**, nur
lesend, ohne Fremdcode. Grundlage sind die öffentlich beschriebenen
Datenträgerformate (ext: kernel.org-Dokumentation „ext4 Data Structures“; NTFS: frei
verfügbare Formatbeschreibungen, Microsoft hat NTFS nie offiziell spezifiziert). Zum
Prüfen wurden Abbilder mit `mke2fs`/`mkntfs`/`ntfs-3g` erzeugt und mit den Treibern
Datei für Datei verglichen; deren Quelltext wurde nicht gelesen oder übernommen. Eine
Lizenztext-Datei ist deshalb nicht nötig. Eigener Code steht unter der MPL-2.0 wie der
Rest des Projekts.

### Realtek card reader RTS5227 / RTS522A (Dec 2026) / Realtek-Kartenleser RTS5227 / RTS522A (Dez 2026)

`kernel/rtsx.c` is an own development. Register addresses, bit values and
initialization sequences were read as hardware documentation from the Linux driver
(rtsx_pcr.c, rts5227.c, rtsx_pci_sdmmc.c, GPL-2.0). No source code was copied;
structure, code and comments are own. Hence no license file needed in the package.
Without a hardware data sheet, this source remains the only public reference.

`kernel/rtsx.c` ist eine Eigenentwicklung. Registeradressen, Bitwerte und
Initialisierungsreihenfolgen wurden als Hardware-Dokumentation aus dem Linux-Treiber
(rtsx_pcr.c, rts5227.c, rtsx_pci_sdmmc.c, GPL-2.0) gelesen. Es wurde kein Quelltext
kopiert; Struktur, Code und Kommentare sind eigen. Daher keine Lizenzdatei im Paket
nötig. Ohne Hardware-Datenblatt bleibt diese Quelle die einzige öffentliche Referenz.

### Hardware watchdog (AMD EFCH) and TRIM (Dec 2026) / Hardware-Watchdog (AMD EFCH) und TRIM (Dez 2026)

`kernel/watchdog.c`: own development. Register addresses, bits and order were read as a
hardware description from the Linux driver sp5100_tco
(drivers/watchdog/sp5100_tco.c/.h, GPL-2.0); no source code was copied (structure, code
and comments are own). `kernel/ahci.c` (TRIM), `kernel/nvme.c` (Dataset Management),
`kernel/ata.c`, `kernel/vfs.c`, `fat32.c`, `exfat.c` (free areas): own development
according to the public ATA and NVMe specifications, without third-party source code.

`kernel/watchdog.c`: Eigenentwicklung. Registeradressen, Bits und Reihenfolge wurden als
Hardware-Beschreibung aus dem Linux-Treiber sp5100_tco
(drivers/watchdog/sp5100_tco.c/.h, GPL-2.0) gelesen; es wurde kein Quelltext kopiert
(Aufbau, Code und Kommentare sind eigen). `kernel/ahci.c` (TRIM), `kernel/nvme.c`
(Dataset Management), `kernel/ata.c`, `kernel/vfs.c`, `fat32.c`, `exfat.c`
(Freibereiche): Eigenentwicklung nach den öffentlichen ATA- bzw. NVMe-Spezifikationen,
ohne fremden Quelltext.

### tools/rootfs/file.c (Dec 2026) / tools/rootfs/file.c (Dez 2026)

Own minimal replacement for file(1) (evaluates only the ELF header). No code taken from
the file package (libmagic).

Eigener, minimaler Ersatz für file(1) (nur ELF-Kopf auswerten). Kein Code aus dem
file-Paket (libmagic) übernommen.

### USB serial driver and ZIP writer (Dec 2026) / USB-Seriell-Treiber und ZIP-Schreiber (Dez 2026)

`kernel/usb_seriell.c`: own development. CDC-ACM according to the public USB CDC
specification (PSTN), FTDI according to the manufacturer's application note AN232B-05
(baud rate divisor), CP210x according to Silicon Labs AN571. For the CH340/CH341 there
is no complete public data sheet: register addresses and command values were read as a
hardware description from the Linux driver ch341.c (GPL-2.0); no source code copied,
structure, code and comments are own. **To be checked** if the project is ever passed
on or sold (like rtsx.c and watchdog.c above).

`kernel/usb_seriell.c`: Eigenentwicklung. CDC-ACM nach der öffentlichen
USB-CDC-Spezifikation (PSTN), FTDI nach der Herstelleranwendungsnotiz AN232B-05
(Baudraten-Teiler), CP210x nach Silicon Labs AN571. Für den CH340/CH341 gibt es kein
vollständiges öffentliches Datenblatt: Registeradressen und Befehlswerte wurden als
Hardware-Beschreibung aus dem Linux-Treiber ch341.c (GPL-2.0) gelesen; kein Quelltext
kopiert, Aufbau, Code und Kommentare sind eigen. **Zu prüfen**, falls das Projekt
einmal weitergegeben oder verkauft wird (wie rtsx.c und watchdog.c oben).

`userlib/zipschreib.h`: own development according to the public ZIP format description
(PKWARE APPNOTE) and RFC 1951 (Deflate); no third-party source code (zlib, minizip and
miniz were not used).

`userlib/zipschreib.h`: Eigenentwicklung nach der öffentlichen ZIP-Formatbeschreibung
(PKWARE APPNOTE) und RFC 1951 (Deflate); kein fremder Quelltext (zlib, minizip und miniz
wurden nicht verwendet).
