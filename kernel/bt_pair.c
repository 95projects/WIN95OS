/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "bt_pair.h"
#include "bt_store.h"
#include "bt_smp.h"
#include "timer.h"
#include "string.h"

#define OP_LINK_KEY_REPLY       0x040B
#define OP_LINK_KEY_NEG         0x040C
#define OP_PIN_REPLY            0x040D
#define OP_PIN_NEG              0x040E
#define OP_AUTH_REQUESTED       0x0411
#define OP_SET_ENCRYPTION       0x0413
#define OP_IO_CAP_REPLY         0x042B
#define OP_USER_CONF_REPLY      0x042C
#define OP_USER_CONF_NEG        0x042D
#define OP_IO_CAP_NEG           0x0434

static uint8_t erlaubt_addr[6];
static int erlaubt_le;
static uint64_t erlaubt_bis;

static int pin_offen;
static uint8_t pin_addr[6];
static int status_;                 /* siehe bt_pair_status */

void bt_pair_erlauben(const uint8_t* addr, int le) {
    memcpy(erlaubt_addr, addr, 6); erlaubt_le = le;
    erlaubt_bis = timer_get_ticks() + 6000;
    status_ = 1;
}
int bt_pair_erlaubt(const uint8_t* addr, int le) {
    return erlaubt_bis && timer_get_ticks() < erlaubt_bis && erlaubt_le == le && memcmp(erlaubt_addr, addr, 6) == 0;
}
void bt_pair_widerrufen(void) { erlaubt_bis = 0; }
int bt_pair_status(void) { return status_; }

void bt_pair_klassisch_starten(struct bt_verb* v) {
    uint8_t d[2] = { (uint8_t)(v->handle & 0xFF), (uint8_t)(v->handle >> 8) };
    bt_befehl(OP_AUTH_REQUESTED, d, 2);
}

int bt_pair_pin_offen(uint8_t* addr_out) {
    if (!pin_offen) return 0;
    if (addr_out) memcpy(addr_out, pin_addr, 6);
    return 1;
}

void bt_pair_pin_antwort(const char* pin) {
    if (!pin_offen) return;
    pin_offen = 0;
    if (!pin || !pin[0]) { bt_befehl(OP_PIN_NEG, pin_addr, 6); return; }
    uint8_t d[23]; memset(d, 0, sizeof(d));
    memcpy(d, pin_addr, 6);
    int n = 0; while (pin[n] && n < 16) n++;
    d[6] = (uint8_t)n; memcpy(d + 7, pin, (size_t)n);
    bt_befehl(OP_PIN_REPLY, d, 23);
}

static uint16_t le16(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }

void bt_pair_weg(struct bt_verb* v) { (void)v; }

void bt_pair_ereignis(uint8_t code, const uint8_t* p, uint8_t n) {
    switch (code) {
    case 0x17: {   /* Link Key Request */
        if (n < 6) break;
        struct bt_bond* b = bt_bond_finden(p, 0);
        if (b) {
            uint8_t d[22]; memcpy(d, p, 6); memcpy(d + 6, b->key, 16);
            bt_befehl(OP_LINK_KEY_REPLY, d, 22);
        } else {
            bt_befehl(OP_LINK_KEY_NEG, p, 6);
        }
        break;
    }
    case 0x16: {   /* PIN Code Request */
        if (n < 6) break;
        if (!bt_pair_erlaubt(p, 0)) { bt_befehl(OP_PIN_NEG, p, 6); break; }
        memcpy(pin_addr, p, 6);
        pin_offen = 1;
        break;
    }
    case 0x31: {   /* IO Capability Request */
        if (n < 6) break;
        if (!bt_pair_erlaubt(p, 0)) {
            uint8_t d[7]; memcpy(d, p, 6); d[6] = 0x18;   /* Pairing not allowed */
            bt_befehl(OP_IO_CAP_NEG, d, 7);
            break;
        }
        uint8_t d[9]; memcpy(d, p, 6);
        d[6] = 0x03;   /* NoInputNoOutput */
        d[7] = 0x00;   /* kein OOB */
        d[8] = 0x04;   /* allgemeines Bonding, kein MITM-Schutz (Just Works) */
        bt_befehl(OP_IO_CAP_REPLY, d, 9);
        break;
    }
    case 0x33: {   /* User Confirmation Request */
        if (n < 6) break;
        bt_befehl(bt_pair_erlaubt(p, 0) ? OP_USER_CONF_REPLY : OP_USER_CONF_NEG, p, 6);
        break;
    }
    case 0x18: {   /* Link Key Notification */
        if (n < 23) break;
        struct bt_bond* b = bt_bond_anlegen(p, 0);
        if (b) {
            memcpy(b->key, p + 6, 16); b->key_typ = p[22];
            bt_store_sichern();
        }
        break;
    }
    case 0x36:     /* Simple Pairing Complete */
        if (n >= 1 && p[0] != 0) { bt_log("Kopplung fehlgeschlagen, Status", p[0]); status_ = 3; }
        break;
    case 0x06: {   /* Authentication Complete */
        if (n < 3) break;
        uint16_t h = le16(p + 1);
        struct bt_verb* v = bt_verb_von_handle(h);
        if (p[0] == 0) {
            uint8_t d[3] = { (uint8_t)(h & 0xFF), (uint8_t)(h >> 8), 1 };
            bt_befehl(OP_SET_ENCRYPTION, d, 3);
        } else {
            bt_log("Authentifizierung fehlgeschlagen, Status", p[0]);
            if (v) {
                if (p[0] == 0x06 || p[0] == 0x05) bt_bond_loeschen(v->addr, 0);   /* Schluessel stimmt nicht mehr */
                status_ = 3;
                bt_sicher(v, p[0]);
            }
        }
        break;
    }
    case 0x08: {   /* Encryption Change */
        if (n < 4) break;
        struct bt_verb* v = bt_verb_von_handle(le16(p + 1));
        if (!v) break;
        v->verschluesselt = (p[0] == 0 && p[3] != 0);
        if (v->le) bt_smp_verschluesselt(v, p[0] ? p[0] : (p[3] ? 0 : 0xFF));
        if (p[0] == 0 && p[3] != 0) { if (status_ == 1) status_ = 2; }
        else status_ = 3;
        bt_sicher(v, p[0] ? p[0] : (p[3] ? 0 : 0xFF));
        break;
    }
    default: break;
    }
}
