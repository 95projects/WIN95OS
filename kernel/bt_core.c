/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "bt.h"
#include "bt_l2cap.h"
#include "bt_pair.h"
#include "bt_store.h"
#include "bt_smp.h"
#include "bt_gatt.h"
#include "bt_a2dp.h"
#include "uhr.h"
#include "bt_hfp.h"
#include "bt_sco.h"
#include "bt_rfcomm.h"
#include "anrufton.h"
#include "string.h"

/* Verteiler: schliesst die schwachen Haken aus bt_hci.c an die Module an. */

#define OP_ACCEPT_CONN 0x0409
#define OP_REJECT_CONN 0x040A

__attribute__((weak)) void bt_hid_sicher(struct bt_verb* v, uint8_t status) { (void)v; (void)status; }
__attribute__((weak)) void bt_hid_verbindung_neu(struct bt_verb* v, uint8_t status) { (void)v; (void)status; }
__attribute__((weak)) void bt_hid_weg(struct bt_verb* v) { (void)v; }
__attribute__((weak)) void bt_hid_tick(void) {}
extern void bt_ui_tick(void);

void bt_sicher(struct bt_verb* v, uint8_t status) {
    bt_hid_sicher(v, status);
    bt_a2dp_sicher(v, status);
    uhr_sicher(v, status);
    bt_hfp_sicher(v, status);
}

void bt_verbindung_neu(struct bt_verb* v, uint8_t status, uint16_t handle) {
    (void)handle;
    if (!v) { bt_hid_verbindung_neu(0, status); bt_a2dp_verbindung_neu(0, status); uhr_verbindung_neu(0, status); bt_hfp_verbindung_neu(0, status); return; }
    if (!v->le && !v->eingehend) bt_pair_klassisch_starten(v);
    if (v->le && !v->eingehend) bt_smp_start(v);
    bt_hid_verbindung_neu(v, 0);
    bt_a2dp_verbindung_neu(v, 0);
    uhr_verbindung_neu(v, 0);
    bt_hfp_verbindung_neu(v, 0);
}

void bt_verbindung_weg(struct bt_verb* v, uint8_t grund) {
    (void)grund;
    bt_hfp_weg(v);
    bt_l2cap_verbindung_weg(v->handle);
    bt_hid_weg(v);
    uhr_weg(v);
    bt_gatt_weg(v);
    bt_a2dp_weg(v);
    bt_smp_weg(v);
    bt_pair_weg(v);
}

void bt_hci_ereignis(uint8_t code, const uint8_t* p, uint8_t n) {
    /* Sprachkanal: eingehend nur vom verbundenen Freisprechgeraet */
    int ton = (code == 0x04 && n >= 10) ? bt_hfp_zustand() == HFP_VERBUNDEN && bt_hfp_ist_adresse(p) : 0;
    if (bt_sco_ereignis(code, p, n, ton)) return;
    if (code == 0x04 && n >= 10) {   /* Connection Request: nur bekannte (gekoppelte) Geraete */
        if (bt_bond_finden(p, 0)) {
            uint8_t d[7]; memcpy(d, p, 6); d[6] = 0x00;   /* wir werden Central (Master) */
            bt_befehl(OP_ACCEPT_CONN, d, 7);
        } else {
            uint8_t d[7]; memcpy(d, p, 6); d[6] = 0x0F;   /* abgelehnt: keine Annahme von Fremden */
            bt_befehl(OP_REJECT_CONN, d, 7);
        }
        return;
    }
    bt_pair_ereignis(code, p, n);
}

void bt_module_tick(void) {
    bt_l2cap_tick();
    bt_smp_tick();
    bt_gatt_tick();
    bt_hid_tick();
    bt_a2dp_tick();
    uhr_tick();
    bt_hfp_tick();
    bt_rfcomm_tick();
    bt_sco_tick();
    anrufton_tick();
    bt_ui_tick();
}
