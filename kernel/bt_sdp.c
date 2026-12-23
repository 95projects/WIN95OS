/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "bt_sdp.h"
#include "bt_l2cap.h"
#include "string.h"
#include "timer.h"

#define SDP_PUFFER 2048

static struct {
    int aktiv;
    uint16_t handle, uuid, txn;
    struct bt_kanal* k;
    bt_sdp_fertig cb;
    void* benutzer;
    uint8_t cont[17];       /* Fortsetzungszustand: Laenge + Daten */
    uint8_t daten[SDP_PUFFER];
    uint16_t n;
    uint64_t start;
    int offen;
} S;

static uint16_t be16(const uint8_t* p) { return (uint16_t)((p[0] << 8) | p[1]); }

int bt_sdp_beschaeftigt(void) { return S.aktiv; }

/* ─── Datenelement-Helfer ─── */
int sdp_element(const uint8_t* p, uint32_t n, int* typ, const uint8_t** inhalt, uint32_t* ilen) {
    if (n < 1) return 0;
    int t = p[0] >> 3, sz = p[0] & 7;
    uint32_t hdr = 1, l;
    if (t == SDP_NIL) { l = 0; }
    else if (sz <= 4) { l = 1u << sz; }
    else if (sz == 5) { if (n < 2) return 0; l = p[1]; hdr = 2; }
    else if (sz == 6) { if (n < 3) return 0; l = be16(p + 1); hdr = 3; }
    else { if (n < 5) return 0; l = ((uint32_t)p[1] << 24) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 8) | p[4]; hdr = 5; }
    if (hdr + l > n) return 0;
    *typ = t; *inhalt = p + hdr; *ilen = l;
    return (int)(hdr + l);
}

uint32_t sdp_uint(const uint8_t* i, uint32_t l) {
    uint32_t v = 0;
    for (uint32_t k = 0; k < l && k < 4; k++) v = (v << 8) | i[k];
    return v;
}

const uint8_t* sdp_attr(const uint8_t* satz, uint32_t n, uint16_t id, uint32_t* wert_n) {
    uint32_t pos = 0;
    while (pos < n) {
        int t; const uint8_t* in; uint32_t il;
        int g = sdp_element(satz + pos, n - pos, &t, &in, &il);
        if (!g) return 0;
        if (t != SDP_UINT || il != 2) return 0;
        uint16_t aid = be16(in);
        pos += (uint32_t)g;
        int t2; const uint8_t* in2; uint32_t il2;
        int g2 = sdp_element(satz + pos, n - pos, &t2, &in2, &il2);
        if (!g2) return 0;
        if (aid == id) { *wert_n = (uint32_t)g2; return satz + pos; }
        pos += (uint32_t)g2;
    }
    return 0;
}

const uint8_t* sdp_erster_satz(const uint8_t* l, uint32_t n, uint32_t* satz_n) {
    int t; const uint8_t* in; uint32_t il;
    if (!sdp_element(l, n, &t, &in, &il) || t != SDP_SEQ) return 0;
    /* erstes Element im Inhalt ist der erste Satz (selbst eine Folge) */
    int t2; const uint8_t* in2; uint32_t il2;
    if (!sdp_element(in, il, &t2, &in2, &il2) || t2 != SDP_SEQ) return 0;
    *satz_n = il2;
    return in2;
}

const uint8_t* sdp_folge_element(const uint8_t* f, uint32_t n, int k, uint32_t* elem_n) {
    uint32_t pos = 0;
    for (int i = 0; pos < n; i++) {
        int t; const uint8_t* in; uint32_t il;
        int g = sdp_element(f + pos, n - pos, &t, &in, &il);
        if (!g) return 0;
        if (i == k) { *elem_n = (uint32_t)g; return f + pos; }
        pos += (uint32_t)g;
    }
    return 0;
}

/* ─── Suchlauf ─── */
static void fertig(int ok) {
    bt_sdp_fertig cb = S.cb; void* bn = S.benutzer;
    struct bt_kanal* k = S.k;
    S.aktiv = 0; S.cb = 0; S.k = 0;
    if (k) bt_l2cap_schliessen(k);
    if (cb) cb(ok, S.daten, S.n, bn);
}

static void anfrage_senden(void) {
    uint8_t p[40]; int n = 0;
    p[n++] = 0x06;                                   /* ServiceSearchAttributeRequest */
    S.txn++;
    p[n++] = (uint8_t)(S.txn >> 8); p[n++] = (uint8_t)S.txn;
    int pl = n; n += 2;
    p[n++] = 0x35; p[n++] = 3; p[n++] = 0x19; p[n++] = (uint8_t)(S.uuid >> 8); p[n++] = (uint8_t)S.uuid;   /* Muster: UUID16 */
    p[n++] = 0x07; p[n++] = 0xD0;                    /* max. Attribut-Bytes */
    p[n++] = 0x35; p[n++] = 5; p[n++] = 0x0A; p[n++] = 0x00; p[n++] = 0x00; p[n++] = 0xFF; p[n++] = 0xFF;   /* alle Attribute */
    p[n++] = S.cont[0];
    for (int i = 0; i < S.cont[0]; i++) p[n++] = S.cont[1 + i];
    uint16_t plen = (uint16_t)(n - 5);
    p[pl] = (uint8_t)(plen >> 8); p[pl + 1] = (uint8_t)plen;
    bt_l2cap_senden(S.k, p, (uint16_t)n);
}

static void kanal_rx(struct bt_kanal* k, const uint8_t* d, uint16_t n) {
    (void)k;
    if (!S.aktiv || n < 5) return;
    if (d[0] == 0x01) { fertig(0); return; }                /* Fehlerantwort */
    if (d[0] != 0x07) return;
    uint16_t pl = be16(d + 3);
    if (n < 5 + pl || pl < 3) { fertig(0); return; }
    uint16_t lb = be16(d + 5);
    if (7u + lb + 1 > n) { fertig(0); return; }
    if (S.n + lb > SDP_PUFFER) { fertig(0); return; }
    memcpy(S.daten + S.n, d + 7, lb); S.n = (uint16_t)(S.n + lb);
    uint8_t cl = d[7 + lb];
    if (cl > 16 || 7u + lb + 1 + cl > n) { fertig(0); return; }
    if (cl == 0) { fertig(1); return; }
    S.cont[0] = cl; memcpy(S.cont + 1, d + 8 + lb, cl);
    anfrage_senden();
}

static void kanal_ereignis(struct bt_kanal* k, int ev) {
    (void)k;
    if (ev == BT_KE_OFFEN) { S.offen = 1; anfrage_senden(); }
    else if (S.aktiv) { S.k = 0; fertig(0); }
}

int bt_sdp_suchen(uint16_t handle, uint16_t uuid16, bt_sdp_fertig cb, void* benutzer) {
    if (S.aktiv) return 0;
    memset(&S, 0, sizeof(S));
    S.aktiv = 1; S.handle = handle; S.uuid = uuid16; S.cb = cb; S.benutzer = benutzer; S.start = timer_get_ticks();
    S.k = bt_l2cap_oeffnen(handle, BT_PSM_SDP, kanal_rx, kanal_ereignis, 672);
    if (!S.k) { S.aktiv = 0; return 0; }
    return 1;
}
