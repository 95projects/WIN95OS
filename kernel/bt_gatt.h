/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef BT_GATT_H
#define BT_GATT_H

#include "bt.h"
#include "bt_hid.h"

/*
 * ATT/GATT-Client fuer HID ueber GATT (HOGP): HID-Dienst (0x1812) suchen, Report Map lesen, Berichte
 * (Report Reference) und Benachrichtigungen einschalten; Eingaben gehen an bt_hid.
 */
int  bt_gatt_hid_start(uint16_t handle, struct bt_hid_dev* d);   /* 0 = ok */
void bt_gatt_weg(struct bt_verb* v);
void bt_gatt_tick(void);

#endif
