/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef BT_L2CAP_H
#define BT_L2CAP_H

#include "bt.h"

/*
 * L2CAP (nur Basic Mode): feste Kanaele (ATT=4, LE-Signalisierung=5, SMP=6) und dynamische Kanaele
 * (klassisch, PSM-basiert). Je Verbindung ein Zusammensetzpuffer fuer fragmentierte PDUs.
 */

#define BT_PSM_SDP   0x0001
#define BT_PSM_HID_C 0x0011
#define BT_PSM_HID_I 0x0013
#define BT_PSM_AVDTP 0x0019

#define BT_CID_ATT 4
#define BT_CID_LE_SIG 5
#define BT_CID_SMP 6

enum { BT_K_FREI = 0, BT_K_VERBINDE, BT_K_KONFIG, BT_K_OFFEN };
enum { BT_KE_OFFEN = 1, BT_KE_ZU = 2, BT_KE_FEHLER = 3 };

struct bt_kanal;
typedef void (*bt_k_rx)(struct bt_kanal* k, const uint8_t* d, uint16_t n);
typedef void (*bt_k_ereignis)(struct bt_kanal* k, int ereignis);

struct bt_kanal {
    uint8_t  zustand;
    uint8_t  cfg_lokal_fertig, cfg_fern_fertig;
    uint8_t  eingehend;
    uint8_t  sig_id;
    uint16_t handle;
    uint16_t psm;
    uint16_t cid;           /* unser Kanal */
    uint16_t fern_cid;
    uint16_t mtu_fern;      /* so viel darf ich senden */
    uint16_t mtu_eigen;     /* so viel nehme ich an */
    uint64_t start;
    bt_k_rx rx;
    bt_k_ereignis ereignis;
    void* benutzer;
    int      nutzer_nr;     /* frei verwendbar */
};

/* Ausgehend: Kanal zu psm oeffnen. Ergebnis kommt als Ereignis BT_KE_OFFEN / BT_KE_FEHLER. */
struct bt_kanal* bt_l2cap_oeffnen(uint16_t handle, uint16_t psm, bt_k_rx rx, bt_k_ereignis ev, uint16_t mtu_eigen);
int  bt_l2cap_senden(struct bt_kanal* k, const void* d, uint16_t n);
void bt_l2cap_schliessen(struct bt_kanal* k);

/* Eingehend: fuer einen PSM Verbindungen annehmen. accept() liefert 1 + setzt rx/ereignis/mtu im neuen Kanal, 0 = ablehnen. */
typedef int (*bt_psm_annehmen)(struct bt_kanal* k);
void bt_l2cap_psm_lauschen(uint16_t psm, bt_psm_annehmen accept);

/* Feste Kanaele */
int  bt_l2cap_fest_senden(uint16_t handle, uint16_t cid, const void* d, uint16_t n);
typedef void (*bt_fest_rx)(uint16_t handle, const uint8_t* d, uint16_t n);
void bt_l2cap_fest_registrieren(uint16_t cid, bt_fest_rx rx);

void bt_l2cap_tick(void);
struct bt_kanal* bt_l2cap_kanal_von_cid(uint16_t handle, uint16_t cid);
/* Verbindung weg: alle Kanaele schliessen (von bt_hci via bt_verbindung_weg aufgerufen) */
void bt_l2cap_verbindung_weg(uint16_t handle);

#endif
