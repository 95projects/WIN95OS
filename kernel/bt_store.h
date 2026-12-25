/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef BT_STORE_H
#define BT_STORE_H

#include <stdint.h>

/*
 * Gekoppelte Geraete ("Bonds"): Schluessel fuer Wiederverbinden ohne erneutes Koppeln.
 * Gespeichert in C:\WIN95OS\BLUETOOTH.CFG als Klartext (wie die uebrigen Einstellungsdateien); wer die Datei
 * lesen kann, kann sich als das Geraet ausgeben. Ist C: nicht beschreibbar (Live-Medium), bleibt es im Speicher.
 */
#define BT_BOND_MAX 8
#define BT_BOND_PFAD "C:\\WIN95OS\\SYSTEM\\BLUETOOTH.CFG"
#define BT_BOND_PFAD_ALT "C:\\SYSTEM\\BLUETOOTH.CFG"   /* bis 23.10.2026 */

enum { BT_ART_UNBEKANNT = 0, BT_ART_HID = 1, BT_ART_AUDIO = 2, BT_ART_UHR = 3 };

struct bt_bond {
    uint8_t  belegt;
    uint8_t  le;               /* 1 = LE (LTK), 0 = klassisch (Link Key) */
    uint8_t  addr_typ;         /* LE: 0 public / 1 random */
    uint8_t  addr[6];
    uint8_t  key[16];          /* Link Key bzw. LTK */
    uint8_t  key_typ;          /* klassisch: Link-Key-Typ aus dem HCI-Ereignis */
    uint8_t  sc;               /* LE: Secure Connections (LTK ohne EDIV/RAND) */
    uint8_t  art;              /* BT_ART_* */
    uint16_t ediv;
    uint8_t  rand[8];
    char     name[24];
};

void bt_store_laden(void);
void bt_store_sichern(void);
struct bt_bond* bt_bond_finden(const uint8_t* addr, int le);
struct bt_bond* bt_bond_anlegen(const uint8_t* addr, int le);   /* findet vorhandenen oder legt neuen an (0 = voll) */
void bt_bond_loeschen(const uint8_t* addr, int le);
struct bt_bond* bt_bond_nr(int i);   /* i-ter belegter Eintrag oder 0 */
int  bt_bond_anzahl(void);

/* Das eine Geraet, das der Nutzer fuer Anrufe ausgewaehlt hat (bt_hfp.c). addr 0 = vergessen */
void bt_store_anruf_setzen(const uint8_t* addr, const char* name);
int  bt_store_anruf(uint8_t* addr, char* name24);   /* 1 = vorhanden; name24 darf 0 sein */

#endif
