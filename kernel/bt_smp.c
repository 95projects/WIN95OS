/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "bt_smp.h"
#include "bt_l2cap.h"
#include "bt_pair.h"
#include "bt_store.h"
#include "bt_crypto.h"
#include "timer.h"
#include "string.h"

#define OP_LE_START_ENC 0x2019

enum { SMP_REQ = 0x01, SMP_RSP = 0x02, SMP_CONFIRM = 0x03, SMP_RANDOM = 0x04, SMP_FAILED = 0x05,
       SMP_ENC_INFO = 0x06, SMP_MASTER_ID = 0x07, SMP_ID_INFO = 0x08, SMP_ID_ADDR = 0x09,
       SMP_PUBKEY = 0x0C, SMP_DHCHECK = 0x0D };

enum { Z_AUS = 0, Z_WARTE_RSP, Z_WARTE_CONFIRM, Z_WARTE_RANDOM, Z_WARTE_PUBKEY, Z_WARTE_DHCHECK,
       Z_WARTE_VERSCHL, Z_WARTE_SCHLUESSEL };

#define AUTH_BOND 0x01
#define AUTH_SC   0x08

static struct {
    int      zustand;
    int      sc;
    uint16_t handle;
    uint64_t start;
    uint8_t  addr[6], addr_typ;
    uint8_t  preq[7], pres[7];
    uint8_t  mrand[16], srand[16], sconfirm[16];
    uint8_t  pk_a_x[32], pk_a_y[32], pk_b_x[32], pk_b_y[32];
    uint8_t  dhkey[32], mackey[16], ltk[16];
    uint8_t  na[16], nb[16];
    uint8_t  hat_ltk, hat_master;       /* Legacy: Schluesselverteilung empfangen */
    uint8_t  ediv[2], rand8[8];
    uint8_t  verschluesselt, neu;
    uint8_t  resp_dist;
} S;

static void senden(const uint8_t* d, uint16_t n) { bt_l2cap_fest_senden(S.handle, BT_CID_SMP, d, n); }

static void abbruch(uint8_t grund, int melden) {
    if (grund) { uint8_t d[2] = { SMP_FAILED, grund }; senden(d, 2); }
    struct bt_verb* v = bt_verb_von_handle(S.handle);
    bt_ecdh_vergessen();
    int war = S.zustand;
    S.zustand = Z_AUS;
    memset(S.dhkey, 0, sizeof(S.dhkey));
    if (war != Z_AUS && melden && v) { bt_log("LE-Kopplung abgebrochen, Grund", grund); bt_sicher(v, 0xF0); }
}

static void verschluesseln(const uint8_t* ltk, const uint8_t* ediv, const uint8_t* rand8) {
    uint8_t d[28];
    d[0] = (uint8_t)(S.handle & 0xFF); d[1] = (uint8_t)(S.handle >> 8);
    memcpy(d + 2, rand8, 8); memcpy(d + 10, ediv, 2); memcpy(d + 12, ltk, 16);
    S.zustand = Z_WARTE_VERSCHL;
    S.start = timer_get_ticks();
    bt_befehl(OP_LE_START_ENC, d, 28);
}

void bt_smp_start(struct bt_verb* v) {
    if (!v || !v->le) return;
    memset(&S, 0, sizeof(S));
    S.handle = v->handle; memcpy(S.addr, v->addr, 6); S.addr_typ = v->addr_typ;
    S.start = timer_get_ticks();
    struct bt_bond* b = bt_bond_finden(v->addr, 1);
    if (b) {
        S.sc = b->sc;
        uint8_t ediv[2] = { (uint8_t)(b->ediv & 0xFF), (uint8_t)(b->ediv >> 8) };
        verschluesseln(b->key, ediv, b->rand);
        return;
    }
    if (!bt_pair_erlaubt(v->addr, 1)) { bt_sicher(v, 0xF1); return; }
    S.neu = 1;
    S.preq[0] = SMP_REQ; S.preq[1] = 0x03; S.preq[2] = 0x00; S.preq[3] = AUTH_BOND | AUTH_SC;
    S.preq[4] = 16; S.preq[5] = 0x00; S.preq[6] = 0x01;
    S.zustand = Z_WARTE_RSP;
    senden(S.preq, 7);
}

void bt_smp_weg(struct bt_verb* v) {
    if (S.zustand != Z_AUS && v && v->handle == S.handle) { bt_ecdh_vergessen(); S.zustand = Z_AUS; }
}

static void bond_speichern(void) {
    struct bt_bond* b = bt_bond_anlegen(S.addr, 1);
    if (!b) return;
    b->le = 1; b->addr_typ = S.addr_typ; b->sc = (uint8_t)S.sc;
    memcpy(b->key, S.ltk, 16);
    bt_log(S.sc ? "LE-Bond gespeichert (SC)" : "LE-Bond gespeichert (Legacy)", 0);
    if (S.sc) { b->ediv = 0; memset(b->rand, 0, 8); }
    else { b->ediv = (uint16_t)(S.ediv[0] | (S.ediv[1] << 8)); memcpy(b->rand, S.rand8, 8); }
    bt_store_sichern();
}

/* Wird von bt_pair aufgerufen, wenn die LE-Verbindung verschluesselt (oder die Verschluesselung gescheitert) ist. */
void bt_smp_verschluesselt(struct bt_verb* v, uint8_t status) {
    if (S.zustand != Z_WARTE_VERSCHL || v->handle != S.handle) return;
    if (status != 0) {
        if (!S.neu && status == 0x06) bt_bond_loeschen(v->addr, 1);   /* Schluessel passt nicht mehr: Nutzer muss neu koppeln */
        S.zustand = Z_AUS;
        return;
    }
    S.verschluesselt = 1;
    if (!S.neu) { S.zustand = Z_AUS; return; }                         /* Wiederverbindung mit Bond */
    if (S.sc) { bond_speichern(); S.zustand = Z_AUS; return; }
    if (!S.resp_dist) { S.zustand = Z_AUS; return; }                   /* Geraet verteilt keinen Schluessel: nur diese Sitzung */
    S.zustand = Z_WARTE_SCHLUESSEL;                                    /* Legacy: LTK kommt jetzt vom Geraet */
    S.start = timer_get_ticks();
    if (S.hat_ltk && S.hat_master) { bond_speichern(); S.zustand = Z_AUS; }
}

static void sc_pruefwerte(void) {
    uint8_t a[7], b[7], r0[16] = {0};
    memcpy(a, bt_adapter_adresse(), 6); a[6] = 0;
    memcpy(b, S.addr, 6); b[6] = S.addr_typ;
    bt_f5(S.dhkey, S.na, S.nb, a, b, S.mackey, S.ltk);
    uint8_t ea[16];
    bt_f6(S.mackey, S.na, S.nb, r0, S.preq + 1, a, b, ea);
    uint8_t d[17]; d[0] = SMP_DHCHECK; memcpy(d + 1, ea, 16);
    S.zustand = Z_WARTE_DHCHECK;
    senden(d, 17);
}

static void legacy_confirm_senden(void) {
    uint8_t tk[16] = {0}, c[16], d[17];
    bt_zufall(S.mrand, 16);
    bt_c1(tk, S.mrand, S.preq, S.pres, 0, S.addr_typ, bt_adapter_adresse(), S.addr, c);
    d[0] = SMP_CONFIRM; memcpy(d + 1, c, 16);
    S.zustand = Z_WARTE_CONFIRM;
    senden(d, 17);
}

static void rx(uint16_t handle, const uint8_t* d, uint16_t n) {
    if (handle != S.handle || n < 1) return;
    uint8_t code = d[0];
    if (code == SMP_FAILED) { abbruch(0, 1); return; }
    switch (S.zustand) {
    case Z_WARTE_RSP:
        if (code != SMP_RSP || n < 7) { abbruch(0x0A, 1); return; }
        memcpy(S.pres, d, 7);
        S.resp_dist = d[6] & 0x01;
        S.sc = (S.preq[3] & AUTH_SC) && (d[3] & AUTH_SC);
        if (S.sc) {
            uint8_t k[65];
            if (bt_ecdh_paar_neu(S.pk_a_x, S.pk_a_y) != 0) { abbruch(0x08, 1); return; }
            k[0] = SMP_PUBKEY; memcpy(k + 1, S.pk_a_x, 32); memcpy(k + 33, S.pk_a_y, 32);
            S.zustand = Z_WARTE_PUBKEY;
            senden(k, 65);
        } else {
            legacy_confirm_senden();
        }
        break;
    case Z_WARTE_PUBKEY:
        if (code != SMP_PUBKEY || n < 65) { abbruch(0x0A, 1); return; }
        memcpy(S.pk_b_x, d + 1, 32); memcpy(S.pk_b_y, d + 33, 32);
        if (bt_ecdh_geheimnis(S.pk_b_x, S.pk_b_y, S.dhkey) != 0) { abbruch(0x0B, 1); return; }   /* Punkt ungueltig */
        S.zustand = Z_WARTE_CONFIRM;
        break;
    case Z_WARTE_CONFIRM:
        if (code != SMP_CONFIRM || n < 17) { abbruch(0x0A, 1); return; }
        memcpy(S.sconfirm, d + 1, 16);
        {
            uint8_t r[17];
            if (S.sc) { bt_zufall(S.na, 16); r[0] = SMP_RANDOM; memcpy(r + 1, S.na, 16); }
            else { r[0] = SMP_RANDOM; memcpy(r + 1, S.mrand, 16); }
            S.zustand = Z_WARTE_RANDOM;
            senden(r, 17);
        }
        break;
    case Z_WARTE_RANDOM:
        if (code != SMP_RANDOM || n < 17) { abbruch(0x0A, 1); return; }
        if (S.sc) {
            uint8_t c[16];
            memcpy(S.nb, d + 1, 16);
            bt_f4(S.pk_b_x, S.pk_a_x, S.nb, 0, c);
            if (memcmp(c, S.sconfirm, 16) != 0) { abbruch(0x04, 1); return; }
            sc_pruefwerte();
        } else {
            uint8_t tk[16] = {0}, c[16];
            memcpy(S.srand, d + 1, 16);
            bt_c1(tk, S.srand, S.preq, S.pres, 0, S.addr_typ, bt_adapter_adresse(), S.addr, c);
            if (memcmp(c, S.sconfirm, 16) != 0) { abbruch(0x04, 1); return; }
            bt_s1(tk, S.srand, S.mrand, S.ltk);     /* STK */
            uint8_t z[2] = {0, 0}, z8[8] = {0};
            S.hat_ltk = S.hat_master = 0;
            memset(S.ediv, 0, 2); memset(S.rand8, 0, 8);
            verschluesseln(S.ltk, z, z8);
        }
        break;
    case Z_WARTE_DHCHECK: {
        if (code != SMP_DHCHECK || n < 17) { abbruch(0x0A, 1); return; }
        uint8_t a[7], b[7], r0[16] = {0}, eb[16];
        memcpy(a, bt_adapter_adresse(), 6); a[6] = 0;
        memcpy(b, S.addr, 6); b[6] = S.addr_typ;
        bt_f6(S.mackey, S.nb, S.na, r0, S.pres + 1, b, a, eb);
        if (memcmp(eb, d + 1, 16) != 0) { abbruch(0x0B, 1); return; }
        uint8_t z[2] = {0, 0}, z8[8] = {0};
        verschluesseln(S.ltk, z, z8);
        break;
    }
    case Z_WARTE_SCHLUESSEL:
        if (code == SMP_ENC_INFO && n >= 17) { memcpy(S.ltk, d + 1, 16); S.hat_ltk = 1; }
        else if (code == SMP_MASTER_ID && n >= 11) { memcpy(S.ediv, d + 1, 2); memcpy(S.rand8, d + 3, 8); S.hat_master = 1; }
        if (S.hat_ltk && S.hat_master) { bond_speichern(); S.zustand = Z_AUS; }
        break;
    default: break;
    }
}

void bt_smp_tick(void) {
    static int angemeldet;
    if (!angemeldet) { angemeldet = 1; bt_l2cap_fest_registrieren(BT_CID_SMP, rx); }
    if (S.zustand == Z_AUS) return;
    uint64_t t = timer_get_ticks() - S.start;
    if (t > 3000) {
        if (S.zustand == Z_WARTE_SCHLUESSEL && !(S.hat_ltk && S.hat_master)) { S.zustand = Z_AUS; return; }   /* verschluesselt, aber ohne Bond */
        abbruch(0x09, 1);
    }
}
