/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef BT_SMP_H
#define BT_SMP_H

#include "bt.h"

/*
 * Security Manager (LE-Kopplung, wir sind Initiator/Central).
 *  - gekoppelt (Bond vorhanden): Verbindung mit dem gespeicherten Schluessel verschluesseln
 *  - noch nicht gekoppelt und vom Nutzer erlaubt: koppeln ("Just Works"; Secure Connections mit
 *    Kurvenpunkt-Pruefung, sonst Legacy), danach verschluesseln
 * Ergebnis: bt_sicher(v, status) - 0 = verschluesselt.
 */
void bt_smp_start(struct bt_verb* v);
void bt_smp_weg(struct bt_verb* v);
void bt_smp_tick(void);
void bt_smp_verschluesselt(struct bt_verb* v, uint8_t status);   /* von bt_pair: Encryption Change einer LE-Verbindung */

#endif
