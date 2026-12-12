Treiber: rtl8822be — Realtek RTL8822BE 802.11ac-WLAN (kernel/rtl8822be.c)
Datei:   rtw8822b_fw.bin
Status:  ECHTE FIRMWARE INSTALLIERT (vom Nutzer bereitgestellt, Prüfsumme
         gegen einen unabhängigen, offiziellen FreshPorts-Distinfo-Eintrag
         verifiziert — siehe unten).

─── Herkunft ───

Quelle:   linux-firmware-Repository
          https://git.kernel.org/pub/scm/linux/kernel/git/firmware/linux-firmware.git
Pfad:     rtw88/rtw8822b_fw.bin
Herkunft (laut Commit-Historie des linux-firmware-Repos): direkt von
          Realtek-Ingenieur Yan-Hsuan Chuang <yhchuang@realtek.com> an den
          Linux-Firmware-Maintainer Larry Finger geschickt, zusammen mit
          dem zugehoerigen "rtw88"-Treiber (Linux-Kernel-Commit
          e3037485c68ec1a299ff41160d8fedbd4abc29b9, "rtw88: new Realtek
          802.11ac driver", 2019-04-30).
Lizenz:   Redistributable — siehe LICENCE.rtlwifi_firmware.txt im
          linux-firmware-Repository fuer den vollen Wortlaut. Diese
          Datei selbst enthaelt reinen Maschinencode fuer den
          eingebetteten WLAN-Mikrocontroller des Chips (keine
          Quelltextform, keine ausfuehrbare Form fuer die x86-CPU) —
          eine geschlossene Firmware, kein von uns geschriebener Code
          (siehe Projektkonvention: nur Firmware wird als geschlossener
          Block vendort, alle Protokoll-/Treiberlogik bleibt eigener
          Quelltext, siehe kernel/rtl8822be.c).
Installierte Version: SHA256
          a72da690597bfa99d8eb6fc2ab090d18d8ad92ac2befd35db1c9e3662d8d8418
          Größe: 161240 Byte — geprüft gegen den FreshPorts-Distinfo-
          Eintrag für "linux-firmware/rtw88fw/rtw88/rtw8822b_fw.bin"
          (Snapshot-Tag 20251125), exakter Treffer. Neuer/größer als
          eine frühere, ebenfalls dokumentierte Version (150984 Byte,
          Snapshot 2024-10-17) — Realtek/das linux-firmware-Projekt
          aktualisieren diese Dateien gelegentlich, beide Versionen
          dürften funktionieren.

─── Wie die Datei hierher kam ───

Der Assistent, der bei diesem Projekt unterstützt, hatte keinen
verlässlichen Weg, die Datei selbst automatisiert und bytegenau
herunterzuladen (die verfügbaren Werkzeuge sind auf Text/HTML
ausgelegt, nicht auf unangetastete Binärdaten) — der Nutzer hat die
Datei stattdessen direkt hochgeladen. Vor der Übernahme geprüft:
Prüfsumme stimmt exakt mit einem unabhängigen, öffentlichen
Distinfo-Eintrag überein (siehe oben), und die ersten Bytes zeigen
eine plausible Kennung ("8822", passend zum Chip) statt Zufallsdaten.

─────────────────────────────────────────────────────────────

Treiber: bt_mtk — MediaTek MT7922 / RZ616 Bluetooth (kernel/bt_mtk.c)
Datei:   BT_RAM_CODE_MT7922_1_1_hdr.bin  (im Kernel eingebunden, kernel/bt_mtk_firmware_blob.asm)
Status:  ECHTE FIRMWARE INSTALLIERT (vom Nutzer bereitgestellt).
         Ist die Datei einmal leer (Platzhalter), sucht der Treiber ersatzweise C:\BT7922.BIN.
Version: 517398 Byte, SHA256 299942dbec7d34af030670ea59f9f7b4fd5c64e738b9e0157d76f4dd3beb190f
         Kopf: Bauzeit 20260724143815, Plattform ALPS, hw/sw 0x008a/0x008a, 3 Abschnitte
         (Abschnitt 0: 80128 Byte @0x900000, Abschnitt 1: 436864 Byte @0x91C000, Abschnitt 2: leer).
         Alle Abschnittsgrenzen liegen innerhalb der Datei (geprueft).
Quelle:  linux-firmware, Ordner mediatek/ — Dateigroesse laut Quelle 517398 Byte.
Lizenz:  Redistributable, siehe LICENCE.mediatek im linux-firmware-Repository.
Ablegen: Datei unter diesem Namen nach firmware/ kopieren, dann make clean && make.

─────────────────────────────────────────────────────────────

Treiber: mt7922 — MediaTek MT7922 WLAN (kernel/mt7922.c)
Dateien: WIFI_MT7922_patch_mcu_1_1_hdr.bin  (137632 Byte)
         WIFI_RAM_CODE_MT7922_1.bin         (1231252 Byte)
Status:  ECHTE FIRMWARE INSTALLIERT (vom Nutzer bereitgestellt, Groessen gegen die linux-firmware-Liste geprueft).
Quelle:  linux-firmware, Ordner mediatek/. Lizenz: Redistributable, siehe LICENCE.mediatek.
SHA256:  patch: 7fc9075d6d54b31e0539734614ca971fa52caf41b642a3000c8a4501591a4d98
         ram:   d100e5e04c324fc8da6302112d1e0b4fac952286447d2419eabcd8fb0a1f5b93
Format (gegen die echten Dateien geprueft):
  Patch: Bauzeit 20260724143257, 1 Region @0x900000, 137472 Byte, AES-Schluesselinfo 0x01000000.
  RAM:   Bauzeit 20260724143402, 6 Regionen: 0x91B000 (341904, Startadresse), 0x2015C00 (292816), 0x404400 (15312),
         0x210A000 (8144), 0xE0200000 (97168), sowie eine Region mit Feature "nicht laden" (475488).
Der Treiber laedt die Regionen einzeln (siehe mt7922_patch_laden()/mt7922_ram_laden()).

─── Intel-WLAN (iwlwifi) ───

Treiber: iwlwifi — Intel AX200/AX201/AX210/AX211 (kernel/iwlwifi.c)
Dateien: iwlwifi-<Name>.ucode (und .pnvm bei AX210/AX211), seit 26.11.2026 ECHTE Dateien (unveraendert)
Quelle:  linux-firmware-Repository, Ordner intel/iwlwifi/
         https://git.kernel.org/pub/scm/linux/kernel/git/firmware/linux-firmware.git/tree/intel/iwlwifi
Namen:   OHNE Versionsnummer. Die vorhandene Datei mit der hoechsten Nummer wird beim
         Einkopieren umbenannt, z.B. iwlwifi-cc-a0-77.ucode -> firmware/iwlwifi-cc-a0.ucode
         und iwlwifi-so-a0-gf-a0-89.ucode -> firmware/iwlwifi-so-a0-gf-a0.ucode,
         iwlwifi-so-a0-gf-a0.pnvm bleibt wie es heisst.

  iwlwifi-cc-a0.ucode          AX200
  iwlwifi-Qu-b0-hr-b0.ucode    AX201 (Qu, Stepping B)
  iwlwifi-Qu-c0-hr-b0.ucode    AX201 (Qu, Stepping C)
  iwlwifi-QuZ-a0-hr-b0.ucode   AX201 (QuZ)
  iwlwifi-ty-a0-gf-a0.ucode    AX210  (+ iwlwifi-ty-a0-gf-a0.pnvm)
  iwlwifi-so-a0-gf-a0.ucode    AX211 (So) (+ iwlwifi-so-a0-gf-a0.pnvm)
  iwlwifi-so-a0-hr-b0.ucode    AX201/AX211 (So mit HR-Funkteil)
  iwlwifi-ma-b0-gf-a0.ucode    AX211 (Ma) (+ iwlwifi-ma-b0-gf-a0.pnvm)
  iwlwifi-ma-b0-hr-b0.ucode    AX211 (Ma mit HR-Funkteil)

Jede Karte braucht nur EINE dieser Dateien. Welche, zeigt WLAN -> "Details >>" in der Zeile
"Passende Firmware". Lizenz: Redistributable laut LICENSES/LICENCE.iwlwifi_firmware im linux-firmware-Repository
(liegt bei: lizenzen/FIRMWARE-INTEL-IWLWIFI.TXT -> C:\WIN95OS\Lizenzen).
Stand 26.11.2026: alle 12 Dateien eingebunden, aus linux-firmware Commit
fd9c15ee7cbd8f03d75214f2f2594716d35a3be6 (26.11.2026), per git hash-object bitgleich geprueft:
  -77: cc-a0, Qu-b0-hr-b0, Qu-c0-hr-b0, QuZ-a0-hr-b0 (core74)
  -89: ty-a0-gf-a0, so-a0-gf-a0, so-a0-hr-b0, ma-b0-gf-a0, ma-b0-hr-b0 (core86)
  .pnvm: ty-a0-gf-a0, so-a0-gf-a0, ma-b0-gf-a0
Zusammen ca. 14 MB im Kernel.

─────────────────────────────────────────────────────────────

Treiber: bt_intel — Intel Bluetooth (AX200/AX201/AX210/AX211, 9260/9560 u. a.) (kernel/bt_intel.c)
Dateien: ibt-*.sfi (Firmware) und ibt-*.ddc (optional, Feinabstimmung)
Status:  KEINE FIRMWARE ENTHALTEN. Nicht lizenz- oder umfangsbedingt mitgeliefert; sie ist von hier aus nicht herunterladbar.
Quelle:  linux-firmware, Ordner intel/ (z. B. ibt-0041-0041.sfi, ibt-0040-0041.sfi, ibt-18-16-1.sfi, ibt-19-0-4.sfi).
Lizenz:  Redistributable, siehe LICENCE.ibt_firmware im linux-firmware-Repository.
Ablegen: Entweder nach firmware/ kopieren (Name unveraendert), dann make clean && make -
         oder auf die Systemplatte C: ins Hauptverzeichnis (langer Dateiname unveraendert).
         Der benoetigte Dateiname steht, wenn er fehlt, unter Systemsteuerung > Treiber > Bluetooth.

─────────────────────────────────────────────────────────────

Treiber: bt_realtek — Realtek Bluetooth (RTL8822B/C, 8821A/C, 8723A/B/D, 8761A u. a.) (kernel/bt_realtek.c)
Dateien: rtl8723a/8723b/8723d/8761a/8821a/8821c/8822b/8822cu _fw.bin sowie rtl8723d_config.bin, rtl8821c_config.bin
Status:  ENTHALTEN (Stand der Sammlung: ein aelterer Spiegel von linux-firmware, Ordner rtl_bt/).
         NICHT enthalten: rtl8822b_config.bin (im Spiegel nicht vorhanden; der Treiber laeuft USB-seitig auch ohne),
         sowie Firmware fuer 8761B/BU/CU, 8852A/B/C, 8851B, 8922A (neuer als der Spiegel).
Quelle:  linux-firmware, Ordner rtl_bt/ (https://git.kernel.org/pub/scm/linux/kernel/git/firmware/linux-firmware.git/tree/rtl_bt)
Lizenz:  Redistributable, siehe LICENCE.rtlwifi_firmware.txt im linux-firmware-Repository.
Ablegen: Weitere Dateien unter ihrem Namen nach firmware/ kopieren (Muster rtl*_fw.bin / rtl*_config.bin), dann make clean && make -
         oder auf die Systemplatte C: ins Hauptverzeichnis. Der gesuchte Name steht, wenn er fehlt, unter
         Systemsteuerung > Treiber > Bluetooth.
