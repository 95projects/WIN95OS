# Herkunft, Fremdcode und Lizenzen (Stand 26.11.2026)

Gezaehlt wurden Zeilen in C, Header, Assembler, `.inc` und JavaScript (ohne `build/`): rund 669 000. Davon sind rund 311 000 (47 %)
Fremdcode (`kernel/thirdparty`, `tools/gnu-efi`, erzeugter Wayland-Protokollcode in `tools/wayland`, rtw88-Tabellen in
`kernel/rtw88_src`) und rund 358 000 (53 %) eigener Code. Das ist ein Zeilenvergleich, keine Pruefung der Herkunft jeder einzelnen
Datei. Dazu kommt das Linux-Dateisystem (Binaerdateien, Abschnitt 2). Dies ist eine Bestandsaufnahme, keine Rechtsberatung.

**Lizenztexte auf dem System:** Alle in Abschnitt 2 genannten Lizenztexte liegen im Quellcode unter `lizenzen/` und auf jedem Medium
und jeder Installation unter `C:\WIN95OS\Lizenzen\` (Uebersicht: `LIESMICH.TXT`, Linux-Pakete im Unterordner `LINUX\`).

## 1. Selbst geschrieben
Kernel (Speicher, Tasks, mehrere Prozessoren, FAT32, Oberflaeche), Treiber (USB/xHCI, NVMe, AHCI, Netzwerkkarten, WLAN, Bluetooth),
Netzwerk (IP, TCP, DNS, DHCP, HTTP, TLS-Anbindung), Browser (HTML, CSS, Layout, JavaScript-Anbindung), Video-/Audio-Decoder
(H.264, VP9, AV1, AAC, MP4, WebM), PDF-Erzeugung, Bootmanager, alle Programme. Die Systemklaenge sind selbst synthetisiert
(`tools/klaenge_erzeugen.py`), nicht die Windows-95-Klaenge. Treiber sind nach oeffentlichen Datenblaettern und Wissen ueber
Linux-Treiber geschrieben; eine Zeile-fuer-Zeile-Herkunftspruefung gab es nicht.

## 2. Fremdteile und ihre Lizenzen

| Teil | Wo | Umfang | Lizenz | Pflichten bei Weitergabe |
|---|---|---|---|---|
| mbedTLS 4.2.0 + TF-PSA-Crypto 1.2.0 | `kernel/thirdparty/mbedtls` | ~160 000 Zeilen | Apache-2.0 ODER GPL-2.0-or-later; hier gewaehlt: **Apache-2.0** | Lizenztext Apache-2.0 beilegen, Urheberrechtshinweise behalten, Aenderungen kenntlich machen |
| QuickJS-ng (JavaScript) | `kernel/thirdparty/quickjs` | ~83 000 Zeilen, unveraendert | **MIT** (`LICENSE` liegt bei) | Urheberrechtshinweis und Lizenztext beilegen |
| Opus (Xiph.Org, Skype u. a.) | `kernel/thirdparty/opus` | ~35 000 Zeilen | **BSD-3-Clause** (Hinweis in den Quelldateien) | Hinweis auch bei Weitergabe ohne Quellcode (Binaer) in der Dokumentation wiedergeben; Namen der Urheber nicht zur Werbung verwenden |
| gnu-efi | nur in den Startprogrammen `BOOTX64.EFI`/`BOOTMGR.EFI` gelinkt | Bibliothek des Bauhosts | BSD-3-Clause-HP bzw. BSD (Intel) | Urheberrechtshinweis beilegen |
| Firmware MediaTek MT7922 (WLAN, Bluetooth) | `firmware/`, in den Kernel eingebunden | 3 Dateien, ca. 1,9 MB, unveraendert | Redistributable, **LICENCE.mediatek** (Wortlaut gelesen, liegt bei: `FIRMWARE-MEDIATEK.TXT`) | Nutzung/Weitergabe fuer Geraete mit MediaTek-Chips; nicht als Teil des Linux-Kernels oder in einer Form, die die Dateien unter GPL/LGPL stellt (Win95OS steht nicht unter GPL). Die eingebundenen Dateien sind aeltere Fassungen als linux-firmware vom 26.11.2026 (BT 517398 statt 517590 Byte, WLAN-RAM 1231252 statt 1233748 Byte) |
| Firmware Realtek (WLAN RTL8822BE, Bluetooth rtl_bt) | `firmware/`, in den Kernel eingebunden | 11 Dateien, unveraendert | Redistributable, **LICENCE.rtlwifi_firmware.txt** (Wortlaut gelesen, liegt bei: `FIRMWARE-REALTEK.TXT`) | Nur Binaerform ohne Aenderung; Copyright-Hinweis und Haftungsausschluss in der Dokumentation; Name Realtek nicht zur Werbung; Zurueckentwickeln/Disassemblieren untersagt. Gegen linux-firmware vom 26.11.2026 geprueft: rtw8822b_fw, rtl8723a/b, rtl8761a, rtl8821a, rtl8821c_config, rtl8822b bitgleich; rtl8723d_fw, rtl8821c_fw, rtl8822cu_fw aeltere Fassungen; **rtl8723d_config.bin (10 Byte) gibt es dort nicht** (Herkunft: aelterer Spiegel, nicht nachpruefbar) |
| Firmware Intel WLAN (iwlwifi) | `firmware/`, in den Kernel eingebunden | 12 Dateien (9 .ucode, 3 .pnvm), ca. 14 MB, unveraendert; linux-firmware Commit fd9c15ee (26.11.2026), bitgleich geprueft (Liste in firmware/WHENCE.md) | Redistributable, **LICENCE.iwlwifi_firmware** (Wortlaut gelesen, liegt bei: `FIRMWARE-INTEL-IWLWIFI.TXT`) | Nur Binaerform ohne Aenderung; Copyright-Hinweis und Haftungsausschluss in der Dokumentation; Name Intel nicht zur Werbung; Zurueckentwickeln/Disassemblieren untersagt. Die **Patentlizenz** darin gilt nur in Verbindung mit einem Betriebssystem unter einer OSI-anerkannten Open-Source-Lizenz - Win95OS steht seit 09.12.2026 unter MPL-2.0 (OSI-anerkannt), die Bedingung ist damit erfuellt |
| Firmware Intel Bluetooth (ibt) | `firmware/` | **nicht enthalten** (der Kernel sucht sie auf der Platte, siehe kernel/bt_intel.c) | LICENCE.ibt_firmware (Wortlaut gelesen, Bedingungen wie Realtek) | Erst beim Einbinden: Lizenztext nach `lizenzen/` legen |
| Mozilla-Wurzelzertifikate (Teilmenge) | `kernel/mozilla_root_zertifikate.c` | Daten | **MPL-2.0** (Mozilla-Zertifikatsliste) | nur diese Datei bleibt unter MPL: Quelltext der Datei verfuegbar halten, Lizenz nennen |
| GNU Unifont (Sonderzeichen der Systemschrift) | `kernel/font.c` | Teilmenge | GPL-2.0-or-later mit Schriftausnahme ODER SIL OFL 1.1; hier **OFL 1.1** gemeint | OFL: Hinweis/Lizenztext beilegen; Schrift nicht allein verkaufen (mit Software gebuendelt erlaubt) |
| Liberation-Schriften (PDF-Ersatzschriften) | `userlib/pdf_fontdata.h` | Teilmengen | SIL OFL 1.1 | wie oben |
| DejaVu Sans (PDF-Ersatzschrift) | `userlib/pdf_fontdata.h` | Teilmenge | Bitstream-Vera-Lizenz (frei, Schrift nicht allein verkaufen, geaenderte Fassung nicht "DejaVu"/"Bitstream Vera" nennen) | Lizenztext beilegen |
| Liberation Sans/Serif/Mono und DejaVu Sans (Systemschriften fuer DirectWrite) | `schriften/` -> `\WIN95OS\SCHRIFTEN` | 10 TTF-Dateien unveraendert (Debian-Pakete fonts-liberation, fonts-dejavu-core) | SIL OFL 1.1 bzw. Bitstream-Vera-Lizenz | Lizenztexte liegen bei (`schriften/LIZENZ-LIBERATION.TXT`, `schriften/LIZENZ-DEJAVU.TXT`, beide auch im Abbild); Schriften nicht allein verkaufen |
| Droid Sans Fallback Full (CJK-Ersatzschrift im Browser, Nov 2026) | `schriften/DroidSansFallbackFull.ttf` -> `\WIN95OS\SCHRIFTEN` | unveraendert, aus https://github.com/aosp-mirror/platform_frameworks_base (data/fonts) | Apache-2.0 | Hinweis + Lizenztext beilegen (`schriften/LIZENZ-DROID.TXT`, `lizenzen/DROID-APACHE-2.0.TXT`) |
| Noto Emoji (einfarbige Emoji-Ersatzschrift im Browser, Nov 2026) | `schriften/NotoEmoji-Regular.ttf` -> `\WIN95OS\SCHRIFTEN` | unveraendert (variable Schrift `NotoEmoji[wght].ttf` aus https://github.com/google/fonts, ofl/notoemoji; benutzt wird die Standardinstanz) | SIL OFL 1.1 | Lizenztext beilegen (`schriften/LIZENZ-NOTOEMOJI.TXT`, `lizenzen/NOTO-EMOJI-OFL-1.1.TXT`); nicht allein verkaufen |
| Nanum Gothic (koreanische Ersatzschrift im Browser, Nov 2026) | `schriften/NanumGothic-Regular.ttf` -> `\WIN95OS\SCHRIFTEN` | unveraendert, aus https://github.com/google/fonts (ofl/nanumgothic) | SIL OFL 1.1 | Lizenztext beilegen (`schriften/LIZENZ-NANUM.TXT`, `lizenzen/NANUM-OFL-1.1.TXT`); nicht allein verkaufen |
| libvpx (VP9-Tabellen und Rechenwege) | `kernel/vp9*.c/.inc` | Tabellen, Logik nachgebaut | **BSD-3-Clause** + Patentzusage (Copyright The WebM Project Authors) | Hinweis und Lizenztext beilegen (`LIBVPX-BSD.TXT`) |
| rtw88-Tabellen (Realtek RTL8822BE) | `kernel/rtw88_src/` | ~7 400 Zeilen erzeugte Tabellen | GPL-2.0 ODER BSD-3-Clause; hier gewaehlt: **BSD-3-Clause** | Hinweis und Lizenztext beilegen (`RTW88-TABELLEN-BSD-3-CLAUSE.TXT`) |
| Wayland-Protokollcode (vom wayland-scanner erzeugt) | `tools/wayland/*-code.c, *-server.h, *-client.h`, in `/usr/bin/wlkomp`, `wlclient` im Linux-Dateisystem | ~9 000 Zeilen | **MIT (Expat)** | Hinweis und Lizenztext beilegen (`WAYLAND-MIT.TXT`) |
| DejaVu Sans Mono (gerastert) | `kernel/font_gross.h` (16x24-Bitmapschrift) | Teilmenge | Bitstream-Vera-Lizenz | wie DejaVu oben (`DEJAVU.TXT`) |
| AV1-Tabellen aus der AV1-Spezifikation (AOMedia) | `kernel/av1_tab.inc` | Tabellen | **nicht geprueft** (Lizenz der Spezifikation bzw. AOM-Patentlizenz) | vor einer Weitergabe pruefen |
| **Linux-Dateisystem** (Programme und Bibliotheken fuer die Linux-Laufzeit) | `linux/LINUX.000` ... (1,5 GB, ext2), auf dem Medium `C:\LINUX.000` ... | 491 Dateien, davon rund 475 aus rund 115 Ubuntu-24.04-Paketen, bitgleich mit den Paketdateien geprueft (u. a. glibc, bash, coreutils, BusyBox, curl, OpenSSL, Mesa, LLVM, ICU, X11/xcb, Vulkan) sowie eigene Hilfsprogramme (`wlkomp`, `wlclient`, `vkthree`, `x11-start`, Tastaturbelegungen) | je Paket: **GPL-2.0/3.0, LGPL-2.1/3.0**, MIT, BSD, Apache-2.0, MPL-2.0 u. a. | Copyright-Datei je Paket und Paketliste mit Versionen liegen bei (`LINUX\`). **GPL/LGPL verlangen bei Weitergabe den Quellcode** (siehe Abschnitt 3, Punkt 3a) |

Beim Bauen genutzte Werkzeuge (gcc, nasm, ld, mtools, OVMF/QEMU zum Testen) werden nicht ausgeliefert und stellen keine
Pflichten.

## 3. Wie man das System theoretisch weitergeben oder verkaufen koennte
Alle gewaehlten Lizenzen (Apache-2.0, MIT, BSD, OFL, MPL fuer eine Datei) erlauben Weitergabe **auch gegen Geld**, auch ohne den
eigenen Quellcode herauszugeben. Es gibt keinen Zwang zu GPL-Quellcode fuer den eigenen Teil, solange die GPL-Zweitoptionen (mbedTLS,
Unifont) nicht gewaehlt werden. Noetig waere:
1. **Eigene Lizenz: Mozilla Public License 2.0** (Entscheidung vom 09.12.2026, Copyright (c) 2026 Quadrat). `LICENSE` liegt im Wurzelordner,
   eine Kopie auf dem Medium unter `C:\WIN95OS\Lizenzen\WIN95OS-MPL-2.0.TXT`. Jede eigene Quelldatei traegt den MPL-Hinweis in der Kopfzeile
   (`SPDX-License-Identifier: MPL-2.0`); ausgenommen sind Fremdcode (`kernel/thirdparty`, `rtw88_src`, `tools/gnu-efi`, erzeugter Wayland-Code,
   Schrift- und Zertifikatsdaten, VP9-/AV1-Tabellen). **MPL-2.0 erlaubt Weitergabe, Aenderung und auch Verkauf**; sie verlangt nur, dass der
   Quelltext geaenderter MPL-Dateien offen bleibt. Ein Verkaufsverbot gibt es bewusst nicht (waere keine Open-Source-Lizenz mehr).
   **Offen, ohne Kopfzeile bis zur Pruefung:** `kernel/ath5k.c`, `rtl8125.c/.h`, `rtl8168.c/.h`, `rtl8822be.h` - ihre Kommentare nennen
   GPL-Linux-Treiber als Vorlage fuer Registeroffsets; ob das Uebernahme geschuetzten Codes ist, ist nicht geprueft. Vor einer Veroeffentlichung klaeren.
2. **Lizenztexte und Hinweise mitliefern** (Abschnitt 2): erledigt, sie liegen auf jedem Medium unter `C:\WIN95OS\Lizenzen\`
   (Quelle `lizenzen/`). Opus und die anderen BSD-Teile verlangen den Hinweis auch bei reiner Binaerweitergabe; ein Verweis im
   "Ueber"-Dialog fehlt noch.
3a. **Quellcode fuer das Linux-Dateisystem.** Es enthaelt GPL- und LGPL-Programme (z. B. bash, coreutils, BusyBox, glibc). Wer sie
   in Binaerform weitergibt, muss den passenden Quellcode mitliefern oder ein schriftliches, drei Jahre gueltiges Angebot dafuer
   beilegen (GPL-2.0 Abschnitt 3a/3b, GPL-3.0 Abschnitt 6). Nur das Weiterreichen des Ubuntu-Angebots (3c) ist bei kommerzieller
   Weitergabe nicht erlaubt. Quellpakete und Versionen stehen in `lizenzen/LINUX/PAKETE.TXT`; der Quellcode liegt im Ubuntu-Archiv
   (`apt-get source <Quellpaket>=<Version>`). Ohne das Linux-Dateisystem (Ordner `linux/` leer) entfaellt diese Pflicht.
3. **Firmware-Lizenzen** sind jetzt gelesen (Abschnitt 2). Ohne die Firmware funktionieren die WLAN-/Bluetooth-Karten nicht; wird sie nicht mitgeliefert,
   muss der Nutzer sie selbst besorgen.
4. **Schluessel nicht mitliefern.** Seit Nov 2026 liegt im Baum kein echter privater Schluessel mehr: der Secure-Boot-Schluessel liegt
   in `~/.win95os-signatur/` (siehe `signing/README.md`), der TLS-Server-Schluessel wird je Installation beim ersten Gebrauch erzeugt
   (`C:\WIN95OS\TLS\`, siehe `kernel/tls.c`). Im Baum bleiben nur Wegwerf-Testschluessel (`tools/uefi_test/sb/`). Vor einer
   Weitergabe trotzdem pruefen: `grep -rl "PRIVATE KEY" .`
5. **Name und Aussehen.** "Windows" ist eine Marke von Microsoft; "Win95OS" und die Windows-95-Optik sind ein Marken- und Aufmachungsrisiko,
   sobald verkauft wird (Verwechslung, Anschein einer Verbindung). Eigene Bilder, Symbole und Klaenge sind laut Stand selbst erzeugt;
   das ist vor dem Verkauf nochmals zu pruefen. Ein eigener Name ohne "Windows"/"Win" ist der sichere Weg.
6. **Gewaehrleistung.** Ohne Haftungsausschluss haftest du nach deutschem Recht je nach Vertrag; die Fremdlizenzen schliessen ihre eigene
   Gewaehrleistung aus, deine Kunden bekommen das nicht automatisch. Bei Verkauf an Verbraucher gelten Gewaehrleistung, Widerruf und
   Steuerpflicht (auch bei 20 Cent je Stueck). Dazu kann nur ein Anwalt verbindlich beraten.
7. **Patente.** Videocodecs (H.264, AAC, VP9, AV1) koennen Patentpools berueren; Lizenzfreiheit des Codes heisst nicht Patentfreiheit.
   Weitergabe gegen Geld in Laendern mit Softwarepatenten kann Gebuehren ausloesen. Das habe ich nicht geprueft.

## NTFS- und ext2/3/4-Lesetreiber (Dez 2026)
`kernel/ntfs_ro.c`, `kernel/ext_ro.c`, `kernel/rofs.c`: **eigene Umsetzung**, nur lesend, ohne Fremdcode. Grundlage sind die oeffentlich
beschriebenen Datentraegerformate (ext: kernel.org-Dokumentation "ext4 Data Structures"; NTFS: frei verfuegbare Formatbeschreibungen,
Microsoft hat NTFS nie offiziell spezifiziert). Zum Pruefen wurden Abbilder mit `mke2fs`/`mkntfs`/`ntfs-3g` erzeugt und mit den
Treibern Datei fuer Datei verglichen; deren Quelltext wurde nicht gelesen oder uebernommen. Eine Lizenztext-Datei ist deshalb nicht noetig.
Eigener Code steht unter der MPL-2.0 wie der Rest des Projekts.

## Realtek-Kartenleser RTS5227 / RTS522A (Dez 2026)
kernel/rtsx.c ist eine Eigenentwicklung. Registeradressen, Bitwerte und Initialisierungsreihenfolgen
wurden als Hardware-Dokumentation aus dem Linux-Treiber (rtsx_pcr.c, rts5227.c, rtsx_pci_sdmmc.c, GPL-2.0)
gelesen. Es wurde kein Quelltext kopiert; Struktur, Code und Kommentare sind eigen. Daher keine
Lizenzdatei im Paket noetig. Ohne Hardware-Datenblatt bleibt diese Quelle die einzige oeffentliche Referenz.

## Hardware-Watchdog (AMD EFCH) und TRIM (Dez 2026)
kernel/watchdog.c: Eigenentwicklung. Registeradressen, Bits und Reihenfolge wurden als Hardware-Beschreibung aus dem Linux-Treiber
sp5100_tco (drivers/watchdog/sp5100_tco.c/.h, GPL-2.0) gelesen; es wurde kein Quelltext kopiert (Aufbau, Code und Kommentare sind eigen).
kernel/ahci.c (TRIM), kernel/nvme.c (Dataset Management), kernel/ata.c, kernel/vfs.c, fat32.c, exfat.c (Freibereiche): Eigenentwicklung nach
den oeffentlichen ATA- bzw. NVMe-Spezifikationen, ohne fremden Quelltext.

## tools/rootfs/file.c (Dezember 2026)
Eigener, minimaler Ersatz fuer file(1) (nur ELF-Kopf auswerten). Kein Code aus dem file-Paket (libmagic) uebernommen.
