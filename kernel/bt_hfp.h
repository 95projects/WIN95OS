/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef BT_HFP_H
#define BT_HFP_H

#include "bt.h"

/*
 * Freisprechen (Hands-Free Profile 1.7, Seite "Audio Gateway" = Telefon): Win95OS ist das Telefon, die Uhr oder
 * ein Headset ist die Freisprecheinrichtung. Nur EIN Geraet, und nur das, das der Nutzer dafuer ausgewaehlt hat
 * (bt_store_anruf_*). Anruf annehmen/auflegen/waehlen vom Headset geht an den Mobilfunkdienst.
 * Grenzen: kein Konferenzschalten, kein Halten, kein Klingelton ueber den Sprachkanal, nur CVSD (8 kHz).
 * NICHT an echter Hardware geprueft.
 */
enum { HFP_AUS = 0, HFP_VERBINDE, HFP_VERBUNDEN, HFP_FEHLER };

int  bt_hfp_verbinden(const uint8_t* addr, const char* name);   /* 1 = gestartet (und als Geraet fuer Anrufe gemerkt) */
int  bt_hfp_verbinden_gemerkt(void);                            /* 0 = gestartet, -1 = keines gemerkt / nicht moeglich */
void bt_hfp_trennen(void);
void bt_hfp_vergessen(void);
int  bt_hfp_zustand(void);
int  bt_hfp_ist_adresse(const uint8_t* addr);
int  bt_hfp_gemerkt(uint8_t* addr, char* name24);               /* 1 = ein Geraet ist gemerkt */
const char* bt_hfp_fehlertext(void);
uint16_t bt_hfp_handle(void);                                   /* ACL-Handle, 0 = nicht verbunden */

/* Hooks aus bt_core */
void bt_hfp_verbindung_neu(struct bt_verb* v, uint8_t status);
void bt_hfp_sicher(struct bt_verb* v, uint8_t status);
void bt_hfp_weg(struct bt_verb* v);
void bt_hfp_tick(void);

#endif
