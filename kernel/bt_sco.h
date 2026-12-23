/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef BT_SCO_H
#define BT_SCO_H

#include "bt.h"

/*
 * Sprachkanal (SCO/eSCO) fuer Freisprechen: HCI-Aufbau nach Bluetooth Core (Vol 4 Teil E) und Transport ueber die
 * isochronen Endpunkte der zweiten USB-Schnittstelle des Adapters (Vol 4 Teil B). Ton: 8000 Hz, 16 Bit, mono;
 * der Adapter wandelt selbst nach CVSD (Voice Setting 0x0060).
 * NICHT an echter Hardware geprueft.
 */
int  bt_sco_oeffnen(uint16_t acl_handle);        /* 0 = Aufbau angestossen, -1 = Adapter/Controller kann es nicht */
void bt_sco_schliessen(void);
int  bt_sco_zustand(void);                       /* 0 aus, 1 Aufbau, 2 steht */
const char* bt_sco_fehlertext(void);             /* leer = kein Fehler */
/* HCI-Ereignisse (0x04 mit Verbindungsart SCO/eSCO, 0x05, 0x2C). 1 = war fuer den Sprachkanal */
int  bt_sco_ereignis(uint8_t code, const uint8_t* p, uint8_t n, int erlaubt);
void bt_sco_tick(void);
void bt_sco_adapter_weg(void);

/* Ton. Zahlen in Byte; beides blockiert nie. */
void bt_sco_schreiben(const void* pcm, int n);   /* zum Headset */
int  bt_sco_lesen(void* pcm, int max);           /* vom Headset (Mikrofon) */
int  bt_sco_wartend(void);                       /* Byte, die bt_sco_lesen liefern wuerde */

#endif
