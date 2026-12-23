/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef BT_PAIR_H
#define BT_PAIR_H

#include "bt.h"

/*
 * Kopplung/Sicherheit. Klassisch (BR/EDR): Link-Key-Abfragen, Secure Simple Pairing ("Just Works",
 * wir melden NoInputNoOutput), PIN-Kopplung fuer aeltere Geraete. Kopplung nur, wenn der Nutzer sie
 * fuer genau dieses Geraet angestossen hat (bt_pair_erlauben); fremde Kopplungsversuche werden abgelehnt.
 * LE-Kopplung steckt in bt_smp.c.
 */

/* Der Nutzer will dieses Geraet koppeln (ca. 60 s gueltig). */
void bt_pair_erlauben(const uint8_t* addr, int le);
int  bt_pair_erlaubt(const uint8_t* addr, int le);
void bt_pair_widerrufen(void);

/* Klassische Verbindung: Authentifizierung + Verschluesselung anstossen (nach Verbindungsaufbau). */
void bt_pair_klassisch_starten(struct bt_verb* v);

/* PIN-Kopplung: wartet das Geraet auf eine PIN? Wenn ja Adresse in addr_out. Antwort: PIN-Text oder 0 = ablehnen. */
int  bt_pair_pin_offen(uint8_t* addr_out);
void bt_pair_pin_antwort(const char* pin);

/* Ergebnis der letzten Kopplung: 0 = keine, 1 = laeuft, 2 = erfolgreich, 3 = fehlgeschlagen */
int  bt_pair_status(void);

/* Von bt_core/bt_hci aufgerufen */
void bt_pair_ereignis(uint8_t code, const uint8_t* p, uint8_t n);
void bt_pair_weg(struct bt_verb* v);

/* Meldet bt_core: Verbindung ist jetzt verschluesselt (status 0) oder Sicherheit scheiterte */
void bt_sicher(struct bt_verb* v, uint8_t status);

#endif
