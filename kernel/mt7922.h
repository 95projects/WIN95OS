/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef MT7922_H
#define MT7922_H

#include <stdint.h>

/*
 * MediaTek RZ616/MT7922 (WiFi 6E, PCIe) — Schritt 1: PCI-Grundgeruest.
 * Zweiter WLAN-Chip-Treiber dieses Projekts, nach RTL8822BE (siehe
 * rtl8822be.h/WLAN_STATUS.md fuer den ersten). Gefunden auf Quadrats
 * ASRock-B850-Pro-A-WLAN-PC (siehe Projektgedaechtnis: PCI 14c3:0616).
 *
 * QUELLENLAGE: MediaTek veroeffentlicht (anders als Realtek) den
 * kompletten Linux-Treiber inklusive Registerdokumentation quelloffen
 * (`mt76`-Treiberfamilie, torvalds/linux,
 * drivers/net/wireless/mediatek/mt76/{mt7921,mt792x_regs.h,mt76.h} —
 * MT7922 laeuft im "mt7921"-Treiberverzeichnis mit, beide Chips teilen
 * sich denselben Code ueber das gemeinsame "mt792x"-Basispaket).
 * Registeradressen/Bit-Definitionen sind FAKTEN (keine schuetzbare
 * Ausdrucksform, siehe ath5k.c/rtl8822be.c fuer dieselbe Haltung dieses
 * Projekts) — 1:1 aus regs.h/pci.c/mt7921.h uebernommen (per Web-Abruf
 * dieser Sitzung, da keine Datei hochgeladen wurde — anders als bei
 * RTL8822BE, wo der Nutzer die Dateien selbst hochgeladen hatte). Die
 * Protokolllogik selbst (diese Datei) ist komplett eigener Code.
 *
 * WICHTIGER STRUKTURELLER UNTERSCHIED zu RTL8822BE (gleich in Schritt 1
 * sichtbar): dieser Chip hat einen internen Registerbereich, der weit
 * ausserhalb der eigentlichen PCI-BAR liegt (z.B. MT_HW_CHIPID bei
 * 0x70010200 — eine normale BAR ist dafuer viel zu klein). MediaTek
 * loest das ueber ein "L1-Remap"-Fenster: ein einziges Register
 * (MT_HIF_REMAP_L1) waehlt die oberen 16 Bit der gewuenschten Adresse
 * aus, danach ist diese 64-KB-Seite fuer die unteren 16 Bit unter einer
 * FESTEN BAR-Adresse (MT_HIF_REMAP_BASE_L1) sichtbar — echtes
 * "Adressfenster verschieben" in Hardware, kein normaler flacher MMIO-
 * Bereich wie bei RTL8822BE/xHCI/AHCI. mt7922_l1_lesen()/_schreiben()
 * bilden das nach.
 *
 * SCHRITT 1 bewusst eng gefasst, exakt nach demselben Muster wie
 * RTL8822BE Schritt 1: Chip finden, BAR-Mapping, MMIO-Register-
 * Lesen/Schreiben (direkt UND ueber das L1-Remap-Fenster), und ein
 * Smoke-Test (Chip-ID/Revision auslesen) — noch KEINE Firmware, kein
 * MAC/Baseband-Init, keine echte WLAN-Funktion. Das entspricht 1:1
 * mt7921_pci_probe()s eigenem allerersten Schritt (siehe dortiger
 * Kommentar: chipid==0x7961-Sonderfall fuer den eng verwandten MT7920,
 * bei uns nicht relevant, da wir explizit auf 0x7922 pruefen).
 */

/* Nur zu Diagnosezwecken exportiert (Boot-Log/Treiberliste), noch
 * keine echte WLAN-Funktion (siehe oben — folgt in weiteren Schritten,
 * analog zu RTL8822BE 2-7). */
int mt7922_init(void);
/* Zeilen fuer WLAN -> Details; 0 = keine weitere Zeile */
int mt7922_zeile(int n, char* buf, int max);
/* Erste fehlgeschlagene Stufe als Text fuer den Geraete-Manager, 0 = alles ok */
const char* mt7922_zustand_text(void);
extern int mt7922_kooperativ;   /* 1 = beim Warten auf die Firmware Kernel-Sperre freigeben (Hintergrund-Task) */
int mt7922_vorhanden(void);

/* Rohwerte aus dem letzten erfolgreichen Init — fuer Diagnose. */
uint32_t mt7922_chip_id(void);
uint32_t mt7922_revision(void);

/* ─── Schritt 3: WFSYS-Reset + WFDMA-Ringe (siehe mt7922.c) ───
 * 1, wenn WFSYS-Subsystem-Reset UND die drei MCU-WFDMA-Ringe (TX_MCU_WM,
 * TX_FWDL, RX_MCU) erfolgreich aufgesetzt sind -- Voraussetzung fuer
 * Schritt 4 (echter MCU-Befehlsaustausch/Firmware-Download). 0 bedeutet
 * nicht, dass der Chip fehlt (das meldet mt7922_vorhanden()), sondern
 * nur, dass dieser Unterbau noch fehlt oder fehlgeschlagen ist. */
int mt7922_wfdma_bereit(void);

/* ─── Schritt 5: Band0-Datenpfad-Ringe (siehe mt7922.c) ───
 * 1, wenn zusaetzlich zu den Schritt-3-MCU-Ringen auch die TX/RX-
 * Band0-Ringe (fuer echten 802.11-Datenverkehr, nicht MCU-Kommandos)
 * stehen -- reine Ring-Infrastruktur, noch OHNE das eigentliche
 * TX-Deskriptor-/Rate-Control-Format (TxWI) fuer Datenrahmen und OHNE
 * jede BSS/STA/Verschluesselungs-Konfiguration in der Firmware (beides
 * noch nicht Teil dieses Schritts, siehe WLAN_STATUS.md). Noch keine
 * tatsaechliche Sende-/Empfangsfunktion fuer Datenrahmen. */
int mt7922_datenpfad_bereit(void);

/* ─── Schritt 4: MCU-Kommando-Protokoll + Firmware-Download (siehe
 * mt7922.c) ───
 * Laedt (falls mt7922_wfdma_bereit() und echte Firmwaredateien
 * vorliegen, siehe unten) ROM-Patch und RAM-Code per MCU-Kommandos
 * ueber die Schritt-3-WFDMA-Ringe zum Chip und startet sie. Wird
 * bereits automatisch am Ende von mt7922_init() aufgerufen -- oeffentlich
 * nur fuer Diagnose/einen moeglichen spaeteren manuellen Neuversuch.
 * Gibt 0 zurueck, wenn WFDMA nicht bereit ist; 1 sonst (auch wenn ein
 * einzelnes Image aus irgendeinem Grund fehlschlaegt -- siehe Boot-Log
 * fuer Details je Image, kein Abbruch des gesamten Boots). BEWUSSTE
 * VEREINFACHUNG (bisher untestbar, da Firmwaredateien nur 0-Byte-
 * Platzhalter sind): kein Regionen-Parsing, jedes Image geht als EIN
 * Block raus (siehe Kommentar bei mt7922_firmware_herunterladen() in
 * mt7922.c). */
int mt7922_firmware_herunterladen(void);

/* ─── Schritt 2: Firmware (siehe firmware/WHENCE.md) ───
 * Anders als RTL8822BE braucht dieser Chip laut mt76-Referenztreiber
 * ZWEI separate Firmwaredateien, die nacheinander geladen werden:
 *   1. "ROM Patch" (WIFI_MT7922_patch_mcu_1_1_hdr.bin, klein, ~137KB) —
 *      korrigiert/ergaenzt die im Chip-Mask-ROM eingebrannte allererste
 *      Boot-Firmware, bevor irgendetwas Grosses laeuft.
 *   2. "RAM Code" (WIFI_RAM_CODE_MT7922_1.bin, gross, ~1MB) — das
 *      eigentliche Haupt-Firmwareimage, laeuft komplett aus RAM.
 * Liefert nur Zeiger+Laenge auf die per incbin eingebundenen Dateien
 * (kernel/mt7922_firmware_blob.asm) — der eigentliche Ladevorgang zum
 * Chip (Patch-Semaphore-Mechanismus, dann WFDMA-Uebertragung, jeweils
 * mit MCU-Kommandos) ist noch NICHT Teil von Schritt 2 (Schritt 3,
 * analog zu RTL8822BEs Aufteilung Firmware-Vendoring vs.
 * Download-Protokoll). Laenge 0 bedeutet: nur der Platzhalter liegt
 * vor, die echte Datei wurde noch nicht gemaess firmware/WHENCE.md
 * installiert — ein GUELTIGER, erwarteter Zustand (kein Fehler). */
const uint8_t* mt7922_patch_firmware_daten(void);
uint32_t mt7922_patch_firmware_laenge(void);
int mt7922_patch_firmware_vorhanden(void);

const uint8_t* mt7922_ram_firmware_daten(void);
uint32_t mt7922_ram_firmware_laenge(void);
int mt7922_ram_firmware_vorhanden(void);

/* ─── Schritt 7/8/9: Anbindung an wlan80211.c (siehe mt7922.c) ───
 * Registriert den netdev und verdrahtet Senden (Schritt 6a), Empfangen
 * (RX-Deskriptor-Parsing), BSS_INFO/STA_REC-Firmwarekonfiguration (inkl.
 * STA_REC_WTBL, Schritt 8) UND Kanalwechsel (MCU_EXT_CMD(CHANNEL_SWITCH),
 * Schritt 9, 2,4GHz+5GHz, kein 6GHz) mit wlan80211.c. Getrennt von
 * mt7922_init() gehalten (wie bei RTL8822BE) -- wird von kernel.c NACH
 * erfolgreichem mt7922_init() aufgerufen. Gibt 0 zurueck, wenn der Chip
 * fehlt oder der Datenpfad (Schritt 5) nicht bereit ist. Diese Zeile
 * allein bedeutet noch nicht "vollstaendig auf echter Hardware
 * getestet" (siehe WLAN_STATUS.md). */
int mt7922_wlan_einrichten(void);

#endif
