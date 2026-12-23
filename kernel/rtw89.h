/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef RTW89_H
#define RTW89_H

/*
 * Win95OS - Realtek WiFi-6-Chips der rtw89-Familie (RTL8852AE/BE/CE, RTL8851BE), Nov 2026
 *
 * STAND: Schritt 1 von 7 (Erkennung). Diese Chips arbeiten anders als der RTL8822BE
 * (rtw88, siehe WLAN_STATUS.md): eigene MAC-Generation ("AX"), Firmware mit eigenem
 * Kopfformat und Sektionen, H2C/C2H ueber eigene Ringe, BB/RF-Tabellen im Umfang von
 * mehreren zehntausend Zeilen. Der Ausbau folgt demselben Stufenplan wie beim 8822BE:
 *   1 Erkennung, Register erreichbar, Chip-Schnitt, Firmware-Datei gefunden   <- erledigt
 *   2 Power-On (pwr_on_func), DMAC/CMAC-Grundinit
 *   3 Firmware-Download (FWDL ueber den H2C-Ring)
 *   4 TX/RX-Ringe (WD/RXBD)
 *   5 BB/RF-Tabellen und Kanalwahl
 *   6 Scan/Verbinden ueber wlan80211.c, WPA2 ueber wpa2.c
 *   7 Test auf echter Hardware
 * Firmware: wie bei Bluetooth (bt_realtek.c) legt der Nutzer die Datei aus dem Debian-
 * Paket firmware-realtek (/lib/firmware/rtw89/) ins Hauptverzeichnis von C:.
 */

int  rtw89_init(void);                 /* 1 = Chip gefunden */
const char* rtw89_chip_name(void);     /* "RTL8852BE" ... */
const char* rtw89_status_text(void);   /* eine Zeile fuer Geraete-Manager/Hardware.log */

#endif
