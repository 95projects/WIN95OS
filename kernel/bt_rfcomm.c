/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* RFCOMM, siehe bt_rfcomm.h. */
#include "bt_rfcomm.h"
#include "string.h"
#include "timer.h"

#define SABM 0x2F
#define UA   0x63
#define DM   0x0F
#define DISC 0x43
#define UIH  0xEF
#define PF   0x10

/* Nachrichten auf dem Steuerkanal (Typ ohne C/R-Bit, mit EA) */
#define M_PN   0x81
#define M_MSC  0xE1
#define M_RPN  0x91
#define M_RLS  0x51
#define M_TEST 0x21
#define M_FCON 0xA1
#define M_FCOFF 0x61
#define M_NSC  0x11

#define RAHMEN 127               /* Nutzdaten je Rahmen */
#define TXQ 2048

static struct {
    int zustand, initiator;
    struct bt_kanal* k;
    uint8_t dlci, kanal;
    int cfc;                     /* Kreditsteuerung ausgehandelt */
    int kredit_fern;             /* so viele Rahmen darf ich noch senden */
    int kredit_gegeben;          /* so viele darf die Gegenstelle noch senden */
    uint16_t max_rahmen;
    bt_rf_rx rx; bt_rf_ereignis ev;
    uint8_t txq[TXQ]; int tx_n;
    uint64_t start;
} R;

/* FCS: CRC-8, Polynom x^8+x^2+x+1 gespiegelt (TS 07.10 Anhang B) */
static uint8_t fcs(const uint8_t* d, int n) {
    uint8_t c = 0xFF;
    for (int i = 0; i < n; i++) {
        c ^= d[i];
        for (int b = 0; b < 8; b++) c = (uint8_t)((c & 1) ? (c >> 1) ^ 0xE0 : c >> 1);
    }
    return (uint8_t)(0xFF - c);
}

/* kommando: 1 = Befehl, 0 = Antwort (bestimmt das C/R-Bit zusammen mit der Rolle) */
static void rahmen(uint8_t dlci, uint8_t typ, int kommando, const uint8_t* d, int n, int kredite) {
    uint8_t p[4 + RAHMEN + 4];
    if (!R.k || n > RAHMEN) return;
    int cr = (typ & ~PF) == UIH ? R.initiator : (kommando ? R.initiator : !R.initiator);
    int o = 0;
    p[o++] = (uint8_t)((dlci << 2) | (cr << 1) | 1);
    p[o++] = (uint8_t)(typ | (kredite > 0 ? PF : 0));
    p[o++] = (uint8_t)((n << 1) | 1);
    if (kredite > 0) p[o++] = (uint8_t)kredite;
    if (n) { memcpy(p + o, d, (size_t)n); o += n; }
    p[o] = fcs(p, (typ & ~PF) == UIH ? 2 : 3);
    bt_l2cap_senden(R.k, p, (uint16_t)(o + 1));
}

static void steuer(uint8_t typ, int kommando, const uint8_t* d, int n) {
    uint8_t m[2 + 16];
    if (n > 16) n = 16;
    m[0] = (uint8_t)(typ | (kommando ? 2 : 0));
    m[1] = (uint8_t)((n << 1) | 1);
    if (n) memcpy(m + 2, d, (size_t)n);
    rahmen(0, UIH, 1, m, n + 2, 0);
}

static void ende(void) {
    int war = R.zustand;
    bt_rf_ereignis ev = R.ev;
    struct bt_kanal* k = R.k;
    R.zustand = BT_RF_AUS; R.k = 0; R.ev = 0; R.rx = 0; R.tx_n = 0;
    if (k) bt_l2cap_schliessen(k);
    if (war && ev) ev(0);
}

static void msc_senden(void) {
    uint8_t d[2] = { (uint8_t)((R.dlci << 2) | 3), 0x8D };          /* RTC, RTR, DV */
    steuer(M_MSC, 1, d, 2);
}

static void offen(void) {
    R.zustand = BT_RF_OFFEN;
    msc_senden();
    if (R.ev) R.ev(1);
}

static void pumpen(void) {
    while (R.zustand == BT_RF_OFFEN && R.tx_n > 0 && (!R.cfc || R.kredit_fern > 0)) {
        int n = R.tx_n; if (n > R.max_rahmen) n = R.max_rahmen;
        rahmen(R.dlci, UIH, 1, R.txq, n, 0);
        if (R.cfc) R.kredit_fern--;
        R.tx_n -= n; memmove(R.txq, R.txq + n, (size_t)R.tx_n);
    }
}

int bt_rfcomm_senden(const void* d, int n) {
    if (R.zustand != BT_RF_OFFEN || n < 0 || R.tx_n + n > TXQ) return -1;
    memcpy(R.txq + R.tx_n, d, (size_t)n); R.tx_n += n;
    pumpen();
    return 0;
}

static void kredite_nachlegen(void) {
    if (!R.cfc || R.kredit_gegeben > 3) return;
    rahmen(R.dlci, UIH, 1, 0, 0, 7 - R.kredit_gegeben);
    R.kredit_gegeben = 7;
}

static void nachricht(const uint8_t* m, int n) {
    if (n < 2) return;
    uint8_t typ = m[0] & (uint8_t)~2; int kommando = (m[0] >> 1) & 1;
    int l = m[1] >> 1;
    const uint8_t* d = m + 2;
    if (!(m[1] & 1) || l > n - 2) return;
    switch (typ) {
    case M_PN: {
        if (l < 8) return;
        uint16_t gr = (uint16_t)(d[4] | (d[5] << 8));
        R.max_rahmen = gr < RAHMEN ? gr : RAHMEN;
        if (!R.max_rahmen) R.max_rahmen = 23;
        if (kommando) {                                   /* Gegenstelle handelt aus (eingehend) */
            if ((d[0] >> 1) != R.kanal) { rahmen(d[0] & 0x3F, DM | PF, 0, 0, 0, 0); return; }
            R.dlci = d[0] & 0x3F;
            R.cfc = (d[1] & 0xF0) == 0xF0;
            R.kredit_fern = R.cfc ? (d[7] & 7) : 0;
            uint8_t r[8]; memcpy(r, d, 8);
            r[1] = R.cfc ? 0xE0 : 0x00; r[4] = (uint8_t)R.max_rahmen; r[5] = 0; r[7] = R.cfc ? 7 : 0;
            R.kredit_gegeben = R.cfc ? 7 : 0;
            steuer(M_PN, 0, r, 8);
        } else if (R.zustand == BT_RF_AUFBAU && R.initiator) {
            R.cfc = (d[1] & 0xF0) == 0xE0;
            R.kredit_fern = R.cfc ? (d[7] & 7) : 0;
            rahmen(R.dlci, SABM | PF, 1, 0, 0, 0);
        }
        return;
    }
    case M_MSC:
        if (kommando) steuer(M_MSC, 0, d, l > 3 ? 3 : l);
        return;
    case M_RPN: {
        if (!kommando) return;
        if (l == 1) { uint8_t r[8] = { d[0], 0x07, 0x03, 0, 0x11, 0x13, 0, 0 }; steuer(M_RPN, 0, r, 8); }   /* 115200 8N1 */
        else steuer(M_RPN, 0, d, l > 8 ? 8 : l);
        return;
    }
    case M_RLS: if (kommando) steuer(M_RLS, 0, d, l > 2 ? 2 : l); return;
    case M_TEST: if (kommando) steuer(M_TEST, 0, d, l > 16 ? 16 : l); return;
    case M_FCON: case M_FCOFF: if (kommando) steuer(typ, 0, 0, 0); return;
    case M_NSC: return;
    default: if (kommando) { uint8_t t = m[0]; steuer(M_NSC, 0, &t, 1); } return;
    }
}

static void rf_rx(struct bt_kanal* k, const uint8_t* d, uint16_t n) {
    if (k != R.k || n < 4) return;
    uint8_t dlci = d[0] >> 2, typ = d[1] & (uint8_t)~PF;
    int pf = (d[1] & PF) != 0;
    int o = 2, l;
    if (d[2] & 1) { l = d[2] >> 1; o = 3; }
    else { if (n < 5) return; l = (d[2] >> 1) | (d[3] << 7); o = 4; }
    int kredit = -1;
    if (typ == UIH && pf && dlci && R.cfc) { if (o >= n) return; kredit = d[o++]; }
    if (o + l + 1 > n) return;
    if (fcs(d, typ == UIH ? 2 : o) != d[o + l]) return;
    switch (typ) {
    case SABM:
        if (dlci == 0) rahmen(0, UA | PF, 0, 0, 0, 0);
        else if ((dlci >> 1) == R.kanal && !R.initiator && R.zustand == BT_RF_AUFBAU) {
            R.dlci = dlci; rahmen(dlci, UA | PF, 0, 0, 0, 0); offen();
        } else rahmen(dlci, DM | PF, 0, 0, 0, 0);
        break;
    case UA:
        if (!R.initiator) break;
        if (dlci == 0 && R.zustand == BT_RF_AUFBAU) {
            uint8_t pn[8] = { R.dlci, 0xF0, 7, 0, RAHMEN, 0, 0, 7 };
            R.kredit_gegeben = 7;
            steuer(M_PN, 1, pn, 8);
        } else if (dlci == R.dlci && R.zustand == BT_RF_AUFBAU) offen();
        break;
    case DM: if (dlci == 0 || dlci == R.dlci) ende(); break;
    case DISC:
        rahmen(dlci, UA | PF, 0, 0, 0, 0);
        if (dlci == 0 || dlci == R.dlci) ende();
        break;
    case UIH:
        if (dlci == 0) { nachricht(d + o, l); break; }
        if (dlci != R.dlci || R.zustand != BT_RF_OFFEN) break;
        if (kredit > 0) R.kredit_fern += kredit;
        if (l > 0) {
            if (R.cfc && R.kredit_gegeben > 0) R.kredit_gegeben--;
            if (R.rx) R.rx(d + o, l);
            if (R.zustand == BT_RF_OFFEN) kredite_nachlegen();
        }
        pumpen();
        break;
    default: break;
    }
}

static void rf_ereignis(struct bt_kanal* k, int e) {
    if (k->cid != 0 && R.k && k->cid != R.k->cid) return;
    if (e == BT_KE_OFFEN) { if (R.initiator) rahmen(0, SABM | PF, 1, 0, 0, 0); }
    else { R.k = 0; ende(); }
}

int bt_rfcomm_verbinden(uint16_t handle, uint8_t kanal, bt_rf_rx rx, bt_rf_ereignis ev) {
    if (R.zustand || kanal < 1 || kanal > 30) return -1;
    memset(&R, 0, sizeof R);
    R.zustand = BT_RF_AUFBAU; R.initiator = 1; R.kanal = kanal; R.dlci = (uint8_t)(kanal << 1);
    R.max_rahmen = RAHMEN; R.rx = rx; R.ev = ev; R.start = timer_get_ticks();
    R.k = bt_l2cap_oeffnen(handle, BT_PSM_RFCOMM, rf_rx, rf_ereignis, 672);
    if (!R.k) { R.zustand = BT_RF_AUS; return -1; }
    return 0;
}

int bt_rfcomm_annehmen(struct bt_kanal* k, uint8_t unser_kanal, bt_rf_rx rx, bt_rf_ereignis ev) {
    if (R.zustand) return 0;
    memset(&R, 0, sizeof R);
    R.zustand = BT_RF_AUFBAU; R.initiator = 0; R.kanal = unser_kanal; R.max_rahmen = RAHMEN;
    R.rx = rx; R.ev = ev; R.k = k; R.start = timer_get_ticks();
    k->rx = rf_rx; k->ereignis = rf_ereignis;
    return 1;
}

void bt_rfcomm_schliessen(void) {
    if (!R.zustand) return;
    if (R.zustand == BT_RF_OFFEN) rahmen(R.dlci, DISC | PF, 1, 0, 0, 0);
    if (R.k && R.k->zustand == BT_K_OFFEN) rahmen(0, DISC | PF, 1, 0, 0, 0);
    ende();
}

int bt_rfcomm_zustand(void) { return R.zustand; }

void bt_rfcomm_tick(void) {
    if (R.zustand == BT_RF_AUFBAU && timer_get_ticks() - R.start > 1500) ende();
    else if (R.zustand == BT_RF_OFFEN) pumpen();
}
