/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "bt_l2cap.h"
#include "string.h"
#include "timer.h"

#define KANAELE 16
#define REASS_MAX 1030
#define PSM_MAX 8

static struct bt_kanal kan[KANAELE];
static uint16_t naechste_cid = 0x40;
static uint8_t sig_zaehler = 1;

struct reass { uint8_t aktiv; uint16_t handle; uint16_t soll, haben; uint8_t d[REASS_MAX]; };
static struct reass re[BT_VERB_MAX];

static struct { uint16_t psm; bt_psm_annehmen accept; } lauscher[PSM_MAX];
static struct { uint16_t cid; bt_fest_rx rx; } fest[4];

static uint16_t le16(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static void w16(uint8_t* p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static uint8_t sig_id_neu(void) { uint8_t i = sig_zaehler++; if (!sig_zaehler) sig_zaehler = 1; return i; }

void bt_l2cap_psm_lauschen(uint16_t psm, bt_psm_annehmen accept) {
    for (int i = 0; i < PSM_MAX; i++) if (lauscher[i].psm == 0 || lauscher[i].psm == psm) { lauscher[i].psm = psm; lauscher[i].accept = accept; return; }
}
void bt_l2cap_fest_registrieren(uint16_t cid, bt_fest_rx rx) {
    for (int i = 0; i < 4; i++) if (fest[i].cid == 0 || fest[i].cid == cid) { fest[i].cid = cid; fest[i].rx = rx; return; }
}

struct bt_kanal* bt_l2cap_kanal_von_cid(uint16_t handle, uint16_t cid) {
    for (int i = 0; i < KANAELE; i++) if (kan[i].zustand && kan[i].handle == handle && kan[i].cid == cid) return &kan[i];
    return 0;
}

int bt_l2cap_fest_senden(uint16_t handle, uint16_t cid, const void* d, uint16_t n) {
    uint8_t buf[4 + 1000];
    if (n > 1000) return -1;
    w16(buf, n); w16(buf + 2, cid);
    memcpy(buf + 4, d, n);
    return bt_acl_senden(handle, buf, (uint16_t)(4 + n));
}

int bt_l2cap_senden(struct bt_kanal* k, const void* d, uint16_t n) {
    if (!k || k->zustand != BT_K_OFFEN) return -1;
    if (n > k->mtu_fern) return -1;
    return bt_l2cap_fest_senden(k->handle, k->fern_cid, d, n);
}

static int sig_senden(uint16_t handle, int le, uint8_t code, uint8_t id, const uint8_t* d, uint16_t n) {
    uint8_t buf[4 + 64];
    if (n > 60) return -1;
    buf[0] = code; buf[1] = id; w16(buf + 2, n);
    memcpy(buf + 4, d, n);
    return bt_l2cap_fest_senden(handle, le ? BT_CID_LE_SIG : 1, buf, (uint16_t)(4 + n));
}

static int ist_le(uint16_t handle) { struct bt_verb* v = bt_verb_von_handle(handle); return v && v->le; }

static struct bt_kanal* kanal_neu(uint16_t handle, uint16_t psm) {
    for (int i = 0; i < KANAELE; i++) {
        if (kan[i].zustand) continue;
        memset(&kan[i], 0, sizeof(kan[i]));
        kan[i].zustand = BT_K_VERBINDE; kan[i].handle = handle; kan[i].psm = psm;
        kan[i].cid = naechste_cid++; if (naechste_cid >= 0xFFF0) naechste_cid = 0x40;
        kan[i].mtu_eigen = 672; kan[i].mtu_fern = 672;
        kan[i].start = timer_get_ticks();
        return &kan[i];
    }
    return 0;
}

static void kanal_frei(struct bt_kanal* k, int ereignis) {
    bt_k_ereignis ev = k->ereignis;
    int war = k->zustand;
    struct bt_kanal tmp = *k;
    k->zustand = BT_K_FREI;
    if (ev && war) { tmp.zustand = (uint8_t)war; ev(&tmp, ereignis); }
}

struct bt_kanal* bt_l2cap_oeffnen(uint16_t handle, uint16_t psm, bt_k_rx rx, bt_k_ereignis ev, uint16_t mtu_eigen) {
    struct bt_kanal* k = kanal_neu(handle, psm);
    if (!k) return 0;
    k->rx = rx; k->ereignis = ev; if (mtu_eigen) k->mtu_eigen = mtu_eigen;
    k->sig_id = sig_id_neu();
    uint8_t d[4]; w16(d, psm); w16(d + 2, k->cid);
    sig_senden(handle, ist_le(handle), 0x02, k->sig_id, d, 4);
    return k;
}

static void config_senden(struct bt_kanal* k) {
    uint8_t d[8];
    w16(d, k->fern_cid); w16(d + 2, 0);       /* DCID, Flags */
    d[4] = 1; d[5] = 2; w16(d + 6, k->mtu_eigen);   /* Option MTU */
    sig_senden(k->handle, 0, 0x04, sig_id_neu(), d, 8);
}

void bt_l2cap_schliessen(struct bt_kanal* k) {
    if (!k || !k->zustand) return;
    uint8_t d[4]; w16(d, k->fern_cid); w16(d + 2, k->cid);
    if (k->zustand >= BT_K_KONFIG) sig_senden(k->handle, 0, 0x06, sig_id_neu(), d, 4);
    kanal_frei(k, BT_KE_ZU);
}

static void kanal_pruefen_offen(struct bt_kanal* k) {
    if (k->zustand == BT_K_KONFIG && k->cfg_lokal_fertig && k->cfg_fern_fertig) {
        k->zustand = BT_K_OFFEN;
        if (k->ereignis) k->ereignis(k, BT_KE_OFFEN);
    }
}

static void signal_behandeln(uint16_t handle, int le, const uint8_t* d, uint16_t n) {
    while (n >= 4) {
        uint8_t code = d[0], id = d[1];
        uint16_t l = le16(d + 2);
        if (4u + l > n) return;
        const uint8_t* p = d + 4;
        switch (code) {
        case 0x02: {   /* Connection Request */
            if (l < 4) break;
            uint16_t psm = le16(p), scid = le16(p + 2);
            uint8_t r[8];
            int ok = 0; struct bt_kanal* k = 0;
            for (int i = 0; i < PSM_MAX && !ok; i++) {
                if (lauscher[i].psm != psm || !lauscher[i].accept) continue;
                k = kanal_neu(handle, psm);
                if (!k) break;
                k->fern_cid = scid; k->eingehend = 1;
                if (lauscher[i].accept(k)) ok = 1; else { k->zustand = BT_K_FREI; k = 0; }
            }
            if (ok) {
                w16(r, k->cid); w16(r + 2, scid); w16(r + 4, 0); w16(r + 6, 0);
                sig_senden(handle, le, 0x03, id, r, 8);
                k->zustand = BT_K_KONFIG;
                config_senden(k);
            } else {
                w16(r, 0); w16(r + 2, scid); w16(r + 4, 2); w16(r + 6, 0);   /* PSM nicht unterstuetzt */
                sig_senden(handle, le, 0x03, id, r, 8);
            }
            break;
        }
        case 0x03: {   /* Connection Response */
            if (l < 8) break;
            uint16_t dcid = le16(p), scid = le16(p + 2), res = le16(p + 4);
            struct bt_kanal* k = bt_l2cap_kanal_von_cid(handle, scid);
            if (!k || k->zustand != BT_K_VERBINDE) break;
            if (res == 0) {
                k->fern_cid = dcid; k->zustand = BT_K_KONFIG;
                config_senden(k);
            } else if (res != 1) {
                kanal_frei(k, BT_KE_FEHLER);
            }
            break;
        }
        case 0x04: {   /* Configure Request */
            if (l < 4) break;
            uint16_t dcid = le16(p);
            struct bt_kanal* k = bt_l2cap_kanal_von_cid(handle, dcid);
            uint8_t r[24];
            if (!k) { uint8_t rj[6]; w16(rj, 2); w16(rj + 2, 0); w16(rj + 4, dcid); sig_senden(handle, le, 0x01, id, rj, 6); break; }
            int pos = 4, modus_fremd = 0;
            while (pos + 2 <= l) {
                uint8_t t = p[pos] & 0x7F, ol = p[pos + 1];
                if (pos + 2 + ol > l) break;
                if (t == 1 && ol == 2) k->mtu_fern = le16(p + pos + 2);
                if (t == 4 && ol >= 1 && p[pos + 2] != 0) modus_fremd = 1;
                pos += 2 + ol;
            }
            w16(r, k->fern_cid); w16(r + 2, 0);
            if (modus_fremd) {
                w16(r + 4, 1);   /* nicht akzeptabel: Basic Mode vorschlagen */
                r[6] = 4; r[7] = 9; memset(r + 8, 0, 9);
                sig_senden(handle, le, 0x05, id, r, 6 + 2 + 9);
            } else {
                w16(r + 4, 0);
                sig_senden(handle, le, 0x05, id, r, 6);
                k->cfg_fern_fertig = 1;
                kanal_pruefen_offen(k);
            }
            break;
        }
        case 0x05: {   /* Configure Response */
            if (l < 6) break;
            uint16_t scid = le16(p), res = le16(p + 4);
            struct bt_kanal* k = bt_l2cap_kanal_von_cid(handle, scid);
            if (!k) break;
            if (res == 0) { k->cfg_lokal_fertig = 1; kanal_pruefen_offen(k); }
            else kanal_frei(k, BT_KE_FEHLER);
            break;
        }
        case 0x06: {   /* Disconnection Request */
            if (l < 4) break;
            uint16_t dcid = le16(p), scid = le16(p + 2);
            struct bt_kanal* k = bt_l2cap_kanal_von_cid(handle, dcid);
            uint8_t r[4]; w16(r, dcid); w16(r + 2, scid);
            sig_senden(handle, le, 0x07, id, r, 4);
            if (k) kanal_frei(k, BT_KE_ZU);
            break;
        }
        case 0x07: break;   /* Disconnection Response */
        case 0x08:          /* Echo Request: Daten zurueck */
            sig_senden(handle, le, 0x09, id, p, l > 40 ? 40 : l);
            break;
        case 0x0A: {   /* Information Request: nichts davon unterstuetzt */
            uint8_t r[4]; if (l < 2) break;
            r[0] = p[0]; r[1] = p[1]; w16(r + 2, 1);
            sig_senden(handle, le, 0x0B, id, r, 4);
            break;
        }
        case 0x12: {   /* LE Connection Parameter Update Request: annehmen */
            uint8_t r[2] = { 0, 0 };
            sig_senden(handle, le, 0x13, id, r, 2);
            break;
        }
        case 0x14: {   /* LE Credit Based Connection Request: nicht unterstuetzt */
            uint8_t r[10]; memset(r, 0, 10); w16(r + 8, 2);
            sig_senden(handle, le, 0x15, id, r, 10);
            break;
        }
        case 0x01: case 0x09: case 0x0B: case 0x13: case 0x15: break;   /* Antworten auf Dinge, die wir nicht gefragt haben */
        default: {
            uint8_t rj[2]; w16(rj, 0);
            sig_senden(handle, le, 0x01, id, rj, 2);
            break;
        }
        }
        d += 4 + l; n = (uint16_t)(n - 4 - l);
    }
}

static void pdu_behandeln(uint16_t handle, const uint8_t* d, uint16_t n) {
    if (n < 4) return;
    uint16_t l = le16(d), cid = le16(d + 2);
    if (4u + l > n) return;
    d += 4;
    if (cid == 1) { signal_behandeln(handle, 0, d, l); return; }
    if (cid == BT_CID_LE_SIG) { signal_behandeln(handle, 1, d, l); return; }
    if (cid < 0x40) {
        for (int i = 0; i < 4; i++) if (fest[i].cid == cid && fest[i].rx) { fest[i].rx(handle, d, l); return; }
        return;
    }
    struct bt_kanal* k = bt_l2cap_kanal_von_cid(handle, cid);
    if (k && k->zustand == BT_K_OFFEN && k->rx) k->rx(k, d, l);
}

void bt_l2cap_rx(uint16_t handle, uint8_t pb, const uint8_t* d, uint16_t n) {
    struct reass* r = 0;
    for (int i = 0; i < BT_VERB_MAX; i++) if (re[i].aktiv && re[i].handle == handle) { r = &re[i]; break; }
    if (pb == 2 || pb == 0) {          /* Anfang */
        if (n < 4) return;
        uint16_t soll = (uint16_t)(le16(d) + 4);
        if (n >= soll) { if (r) r->aktiv = 0; pdu_behandeln(handle, d, soll); return; }
        if (!r) for (int i = 0; i < BT_VERB_MAX; i++) if (!re[i].aktiv) { r = &re[i]; break; }
        if (!r || soll > REASS_MAX) return;
        r->aktiv = 1; r->handle = handle; r->soll = soll; r->haben = n;
        memcpy(r->d, d, n);
    } else if (pb == 1 && r) {         /* Fortsetzung */
        if (r->haben + n > REASS_MAX) { r->aktiv = 0; return; }
        memcpy(r->d + r->haben, d, n); r->haben = (uint16_t)(r->haben + n);
        if (r->haben >= r->soll) { r->aktiv = 0; pdu_behandeln(handle, r->d, r->soll); }
    }
}

void bt_l2cap_verbindung_weg(uint16_t handle) {
    for (int i = 0; i < KANAELE; i++) if (kan[i].zustand && kan[i].handle == handle) kanal_frei(&kan[i], BT_KE_ZU);
    for (int i = 0; i < BT_VERB_MAX; i++) if (re[i].aktiv && re[i].handle == handle) re[i].aktiv = 0;
}

void bt_l2cap_tick(void) {
    uint64_t jetzt = timer_get_ticks();
    for (int i = 0; i < KANAELE; i++) {
        if (kan[i].zustand == BT_K_FREI || kan[i].zustand == BT_K_OFFEN) continue;
        if (jetzt - kan[i].start > 1000) kanal_frei(&kan[i], BT_KE_FEHLER);   /* 10 s ohne Aufbau */
    }
}
