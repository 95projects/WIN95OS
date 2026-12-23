/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef BT_RFCOMM_H
#define BT_RFCOMM_H

#include "bt.h"
#include "bt_l2cap.h"

/*
 * RFCOMM (serielle Leitung ueber L2CAP, Teilmenge von 3GPP TS 07.10 nach der Bluetooth-RFCOMM-Spezifikation):
 * EINE Sitzung mit EINEM Datenkanal - mehr braucht das Freisprechen nicht. Mit Kreditsteuerung.
 */
#define BT_PSM_RFCOMM 0x0003

enum { BT_RF_AUS = 0, BT_RF_AUFBAU, BT_RF_OFFEN };
typedef void (*bt_rf_rx)(const uint8_t* d, int n);
typedef void (*bt_rf_ereignis)(int offen);           /* 1 = Datenkanal steht, 0 = Sitzung zu */

/* Ausgehend: ueber eine bestehende, verschluesselte Verbindung zum Serverkanal 1..30 der Gegenstelle. 0 = angestossen */
int  bt_rfcomm_verbinden(uint16_t handle, uint8_t kanal, bt_rf_rx rx, bt_rf_ereignis ev);
/* Eingehend: L2CAP-Kanal annehmen (aus dem PSM-Haken); erwartet wird unser Serverkanal. 1 = angenommen */
int  bt_rfcomm_annehmen(struct bt_kanal* k, uint8_t unser_kanal, bt_rf_rx rx, bt_rf_ereignis ev);
void bt_rfcomm_schliessen(void);
int  bt_rfcomm_zustand(void);
int  bt_rfcomm_senden(const void* d, int n);        /* 0 = angenommen (wird bei Bedarf gepuffert), -1 = nicht offen/voll */
void bt_rfcomm_tick(void);

#endif
