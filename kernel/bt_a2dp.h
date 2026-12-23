/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef BT_A2DP_H
#define BT_A2DP_H

#include "bt.h"

/*
 * A2DP (Audio-Quelle): AVDTP-Signalisierung ueber L2CAP-PSM 0x19, SBC-Kodierung (bt_sbc.c), RTP-Medienkanal.
 * Nach dem Verbinden meldet sich das Geraet als Audio-Ausgabe an (audio.c-Backend "Bluetooth-Audio").
 */
enum { BTA_AUS = 0, BTA_VERBINDE, BTA_AUSHANDELN, BTA_BEREIT, BTA_STARTET, BTA_SPIELT, BTA_FEHLER };

int  bt_a2dp_verbinden(const uint8_t* addr, const char* name);
void bt_a2dp_trennen(void);
/* Zustand (BTA_*), Name, Adresse; 0 = kein Eintrag */
int  bt_a2dp_info(char* name24, uint8_t* addr);
const char* bt_a2dp_fehlertext(void);
int  bt_a2dp_zustand(void);

/* Hooks aus bt_core */
void bt_a2dp_sicher(struct bt_verb* v, uint8_t status);
void bt_a2dp_verbindung_neu(struct bt_verb* v, uint8_t status);
void bt_a2dp_weg(struct bt_verb* v);
void bt_a2dp_tick(void);

#endif
