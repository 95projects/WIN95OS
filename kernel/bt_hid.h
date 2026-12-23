/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef BT_HID_H
#define BT_HID_H

#include "bt.h"

/*
 * Bluetooth-HID: Maus und Tastatur. Klassisch (HIDP ueber L2CAP 0x11/0x13) und LE (HOGP, siehe bt_gatt.c).
 * Der HID-Report-Deskriptor des Geraets wird gelesen (SDP bzw. GATT) und ausgewertet; bietet er nichts
 * Brauchbares, wird auf das Boot-Protokoll zurueckgegriffen.
 */
enum { BTH_AUS = 0, BTH_VERBINDE, BTH_SICHER, BTH_SDP, BTH_KANAL, BTH_LAEUFT, BTH_FEHLER };

#define BT_HID_MAX 3

/* Verbindung zu einem (ggf. gekoppelten) HID-Geraet herstellen. le: 0 klassisch, 1 LE; addr_typ nur LE. */
int  bt_hid_verbinden(const uint8_t* addr, int le, int addr_typ, const char* name);
void bt_hid_trennen(const uint8_t* addr, int le);
int  bt_hid_anzahl(void);
int  bt_hid_tastatur_anzahl(void);   /* verbundene BT-Tastaturen (fuer keyboard_physisch_da()) */
/* Zustand des i-ten Eintrags (0 = frei): BTH_*, Name, Adresse, le */
int  bt_hid_info(int i, char* name24, uint8_t* addr, int* le);
/* Zustand des Verbindungsversuchs (letzter) fuer die Oberflaeche: BTH_* */
int  bt_hid_letzter_zustand(void);
/* Text zum Fehlschlag (leer, wenn keiner) */
const char* bt_hid_fehlertext(void);

/* Hooks aus bt_core */
void bt_hid_sicher(struct bt_verb* v, uint8_t status);
void bt_hid_verbindung_neu(struct bt_verb* v, uint8_t status);
void bt_hid_weg(struct bt_verb* v);
void bt_hid_tick(void);

/* Fuer bt_gatt.c (HOGP): LE-Geraet mit Deskriptor/Berichten bedienen */
struct bt_hid_dev;
struct bt_hid_dev* bt_hid_le_anlegen(const uint8_t* addr, uint16_t handle, const char* name);
void bt_hid_deskriptor_setzen(struct bt_hid_dev* d, const uint8_t* desc, uint16_t n);   /* parsen */
void bt_hid_bericht(struct bt_hid_dev* d, int report_id, const uint8_t* daten, int n);  /* Eingabebericht (ohne ID-Byte) */
void bt_hid_boot_bericht(struct bt_hid_dev* d, int maus, const uint8_t* daten, int n);
void bt_hid_le_bereit(struct bt_hid_dev* d);
void bt_hid_le_fehler(struct bt_hid_dev* d, const char* text);
int  bt_hid_le_felder(struct bt_hid_dev* d);                  /* Anzahl ausgewerteter Berichtsfelder (0 = Deskriptor nicht brauchbar) */
void bt_hid_le_boot(struct bt_hid_dev* d, int boot);          /* Boot-Protokoll (1) oder Report-Protokoll (0) */

#endif
