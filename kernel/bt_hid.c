/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "bt_hid.h"
#include "bt_l2cap.h"
#include "bt_sdp.h"
#include "bt_gatt.h"
#include "bt_pair.h"
#include "bt_store.h"
#include "usb_hid.h"
#include "mouse.h"
#include "treiber.h"
#include "string.h"
#include "timer.h"

#define HF_MAX 40
#define UUID_HID 0x1124

struct hf {
    uint8_t  id;
    uint8_t  seite;
    uint16_t usage;
    uint16_t bitoff;
    uint8_t  groesse;
    uint8_t  vorzeichen;
    uint8_t  array;         /* 1 = Array-Feld (Tastencodes), anzahl Eintraege */
    uint8_t  anzahl;
    int32_t  lmin, lmax;
};

struct bt_hid_dev {
    uint8_t  aktiv, le, addr_typ;
    uint8_t  addr[6];
    uint16_t handle;
    int      phase;
    char     name[24];
    struct bt_kanal *ctrl, *intr;
    struct hf f[HF_MAX];
    int      fn;
    uint8_t  hat_ids;
    uint8_t  boot;          /* 1 = Boot-Protokoll verwenden */
    uint8_t  hat_maus, hat_tastatur;
    uint8_t  eingehend;
    uint8_t  tname_nr;
    uint64_t phase_start;
    uint8_t  proto_gesendet;
};

static struct bt_hid_dev dev[BT_HID_MAX];
static int letzter_zustand = BTH_AUS;
static const char* fehlertext_ = "";

static const char* const TNAME[BT_HID_MAX] = { "bthid0", "bthid1", "bthid2" };

int bt_hid_letzter_zustand(void) { return letzter_zustand; }
const char* bt_hid_fehlertext(void) { return fehlertext_; }
int bt_hid_tastatur_anzahl(void) { int n = 0; for (int i = 0; i < BT_HID_MAX; i++) if (dev[i].aktiv && dev[i].phase == BTH_LAEUFT && dev[i].hat_tastatur) n++; return n; }
int bt_hid_anzahl(void) { int n = 0; for (int i = 0; i < BT_HID_MAX; i++) if (dev[i].aktiv) n++; return n; }

int bt_hid_info(int i, char* name24, uint8_t* addr, int* le) {
    int n = 0;
    for (int k = 0; k < BT_HID_MAX; k++) {
        if (!dev[k].aktiv) continue;
        if (n++ != i) continue;
        if (name24) memcpy(name24, dev[k].name, 24);
        if (addr) memcpy(addr, dev[k].addr, 6);
        if (le) *le = dev[k].le;
        return dev[k].phase;
    }
    return 0;
}

static void eintrag(struct bt_hid_dev* d, const char* text, int status) {
    char info[64]; int p = 0;
    for (int i = 0; d->name[i] && p < 30; i++) info[p++] = d->name[i];
    info[p++] = ':'; info[p++] = ' ';
    for (int i = 0; text[i] && p < 62; i++) info[p++] = text[i];
    info[p] = 0;
    int kat = d->hat_tastatur && !d->hat_maus ? TK_TASTATUREN : TK_MAEUSE;
    treiber_eintragen(TNAME[d - dev], "1.0", info, status, kat);
}

static void fehler(struct bt_hid_dev* d, const char* text) {
    fehlertext_ = text; bt_log(text, 0);
    letzter_zustand = BTH_FEHLER;
    eintrag(d, text, TR_FEHLER);
    if (d->handle && bt_verb_von_handle(d->handle)) bt_trennen(d->handle);
    if (d->ctrl) { bt_l2cap_schliessen(d->ctrl); }
    if (d->intr) { bt_l2cap_schliessen(d->intr); }
    d->aktiv = 0;
}

/* ─── Report-Deskriptor ─── */
static int32_t sext(uint32_t v, int bits) { if (bits >= 32) return (int32_t)v; if (v & (1u << (bits - 1))) v |= ~((1u << bits) - 1); return (int32_t)v; }

void bt_hid_deskriptor_setzen(struct bt_hid_dev* d, const uint8_t* desc, uint16_t n) {
    d->fn = 0; d->hat_ids = 0; d->hat_maus = 0; d->hat_tastatur = 0;
    uint32_t seite = 0, rsize = 0, rcount = 0, rid = 0;
    int32_t lmin = 0, lmax = 0;
    uint16_t ulist[32]; int un = 0; uint32_t umin = 0, umax = 0; int hat_range = 0;
    uint16_t bitpos[8]; uint8_t ids[8]; int idn = 0;
    memset(bitpos, 0, sizeof(bitpos));
    int p = 0;
    while (p < n) {
        uint8_t pre = desc[p++];
        if (pre == 0xFE) { if (p >= n) break; p += 1 + desc[p]; continue; }
        int sz = pre & 3; if (sz == 3) sz = 4;
        int typ = (pre >> 2) & 3, tag = pre >> 4;
        if (p + sz > n) break;
        uint32_t v = 0; for (int i = 0; i < sz; i++) v |= (uint32_t)desc[p + i] << (8 * i);
        int32_t sv = sz ? sext(v, sz * 8) : 0;
        p += sz;
        if (typ == 1) {            /* Global */
            switch (tag) {
            case 0: seite = v; break;
            case 1: lmin = sv; break;
            case 2: lmax = (sz == 4 || sv >= 0) ? sv : (int32_t)v; if (sz == 1 && lmin >= 0 && sv < 0) lmax = (int32_t)(v & 0xFF); if (sz == 2 && lmin >= 0 && sv < 0) lmax = (int32_t)(v & 0xFFFF); break;
            case 7: rsize = v; break;
            case 8: rid = v; d->hat_ids = 1; break;
            case 9: rcount = v; break;
            default: break;
            }
        } else if (typ == 2) {     /* Local */
            if (tag == 0) { if (un < 32) ulist[un++] = (uint16_t)v; }
            else if (tag == 1) { umin = v; hat_range = 1; }
            else if (tag == 2) { umax = v; hat_range = 1; }
        } else if (typ == 0) {     /* Main */
            if (tag == 8) {        /* Input */
                int bi = -1;
                for (int i = 0; i < idn; i++) if (ids[i] == rid) bi = i;
                if (bi < 0 && idn < 8) { ids[idn] = (uint8_t)rid; bitpos[idn] = 0; bi = idn++; }
                if (bi >= 0) {
                    int konstant = v & 1, variabel = (v >> 1) & 1;
                    if (!konstant) {
                        if (variabel) {
                            for (uint32_t k = 0; k < rcount && d->fn < HF_MAX; k++) {
                                uint16_t us;
                                if (hat_range) { uint32_t u = umin + k; us = (uint16_t)(u > umax ? umax : u); }
                                else if (un) us = ulist[(int)k < un ? (int)k : un - 1];
                                else us = 0;
                                struct hf* f = &d->f[d->fn++];
                                f->id = (uint8_t)rid; f->seite = (uint8_t)seite; f->usage = us;
                                f->bitoff = (uint16_t)(bitpos[bi] + k * rsize); f->groesse = (uint8_t)rsize;
                                f->vorzeichen = lmin < 0; f->array = 0; f->anzahl = 1; f->lmin = lmin; f->lmax = lmax;
                                if (seite == 1 && (us == 0x30 || us == 0x31)) d->hat_maus = 1;
                                if (seite == 7 && us >= 0xE0 && us <= 0xE7) d->hat_tastatur = 1;
                            }
                        } else if (d->fn < HF_MAX) {
                            struct hf* f = &d->f[d->fn++];
                            f->id = (uint8_t)rid; f->seite = (uint8_t)seite; f->usage = 0;
                            f->bitoff = bitpos[bi]; f->groesse = (uint8_t)rsize; f->vorzeichen = 0;
                            f->array = 1; f->anzahl = (uint8_t)rcount; f->lmin = lmin; f->lmax = lmax;
                            if (seite == 7) d->hat_tastatur = 1;
                        }
                    }
                    bitpos[bi] = (uint16_t)(bitpos[bi] + rcount * rsize);
                }
            }
            if (tag == 8 || tag == 9 || tag == 11 || tag == 10 || tag == 12) { un = 0; hat_range = 0; umin = umax = 0; }
        }
    }
    d->boot = !(d->hat_maus || d->hat_tastatur);
}

static uint32_t bits_lesen(const uint8_t* b, int n, uint32_t off, int size) {
    uint32_t v = 0;
    for (int i = 0; i < size; i++) {
        uint32_t bit = off + (uint32_t)i;
        if ((int)(bit >> 3) >= n) break;
        if (b[bit >> 3] & (1u << (bit & 7))) v |= 1u << i;
    }
    return v;
}

void bt_hid_boot_bericht(struct bt_hid_dev* d, int maus, const uint8_t* b, int n) {
    if (maus) {
        if (n < 3) return;
        uint8_t kn = 0;
        if (b[0] & 1) kn |= MOUSE_LEFT;
        if (b[0] & 2) kn |= MOUSE_RIGHT;
        if (b[0] & 4) kn |= MOUSE_MIDDLE;
        if (b[0] & 8) kn |= MOUSE_BACK;
        if (b[0] & 16) kn |= MOUSE_FORWARD;
        mouse_inject((int8_t)b[1], (int8_t)b[2], kn);
        if (n >= 4 && (int8_t)b[3]) { int z = (int8_t)b[3]; if (z > 7 || z < -8) z = z < 0 ? -1 : 1; mouse_wheel_inject(-z); }
    } else {
        if (n < 8) return;
        usb_hid_boot_tastatur((int)(d - dev), b);
    }
}

void bt_hid_bericht(struct bt_hid_dev* d, int id, const uint8_t* b, int n) {
    int dx = 0, dy = 0, wheel = 0; uint8_t kn = 0; int maus = 0;
    uint8_t kb[8]; memset(kb, 0, sizeof(kb)); int kbn = 0, tast = 0;
    for (int i = 0; i < d->fn; i++) {
        struct hf* f = &d->f[i];
        if (f->id != id) continue;
        if (f->array) {
            if (f->seite != 7) continue;
            tast = 1;
            for (int k = 0; k < f->anzahl; k++) {
                uint32_t u = bits_lesen(b, n, f->bitoff + (uint32_t)k * f->groesse, f->groesse);
                if (u >= 4 && u < 0xE0 && kbn < 6) kb[2 + kbn++] = (uint8_t)u;
            }
            continue;
        }
        uint32_t raw = bits_lesen(b, n, f->bitoff, f->groesse);
        if (f->seite == 1) {
            int32_t val = f->vorzeichen ? sext(raw, f->groesse) : (int32_t)raw;
            if (f->usage == 0x30) { dx += val; maus = 1; }
            else if (f->usage == 0x31) { dy += val; maus = 1; }
            else if (f->usage == 0x38) wheel += val;
        } else if (f->seite == 9) {
            if (raw) { if (f->usage == 1) kn |= MOUSE_LEFT; else if (f->usage == 2) kn |= MOUSE_RIGHT; else if (f->usage == 3) kn |= MOUSE_MIDDLE; else if (f->usage == 4) kn |= MOUSE_BACK; else if (f->usage == 5) kn |= MOUSE_FORWARD; }
        } else if (f->seite == 7) {
            tast = 1;
            if (f->usage >= 0xE0 && f->usage <= 0xE7) { if (raw) kb[0] |= (uint8_t)(1u << (f->usage - 0xE0)); }
            else if (raw && f->usage >= 4 && kbn < 6) kb[2 + kbn++] = (uint8_t)f->usage;
        }
    }
    if (maus) {
        mouse_inject(dx, dy, kn);
        if (wheel) { int z = wheel; if (z > 7 || z < -8) z = z < 0 ? -1 : 1; mouse_wheel_inject(-z); }
    }
    if (tast) usb_hid_boot_tastatur((int)(d - dev), kb);
}

/* ─── Klassische Verbindung ─── */
static struct bt_hid_dev* dev_von_addr(const uint8_t* a, int le) {
    for (int i = 0; i < BT_HID_MAX; i++) if (dev[i].aktiv && dev[i].le == le && memcmp(dev[i].addr, a, 6) == 0) return &dev[i];
    return 0;
}
static struct bt_hid_dev* dev_von_handle(uint16_t h) {
    for (int i = 0; i < BT_HID_MAX; i++) if (dev[i].aktiv && dev[i].handle == h) return &dev[i];
    return 0;
}
static struct bt_hid_dev* dev_neu(const uint8_t* a, int le, const char* name) {
    for (int i = 0; i < BT_HID_MAX; i++) {
        if (dev[i].aktiv) continue;
        memset(&dev[i], 0, sizeof(dev[i]));
        dev[i].aktiv = 1; dev[i].le = (uint8_t)le; memcpy(dev[i].addr, a, 6);
        int k = 0; for (; name && name[k] && k < 23; k++) dev[i].name[k] = name[k];
        if (!k) { memcpy(dev[i].name, "HID-Geraet", 11); }
        dev[i].phase_start = timer_get_ticks();
        return &dev[i];
    }
    return 0;
}

static void laeuft(struct bt_hid_dev* d) {
    d->phase = BTH_LAEUFT;
    letzter_zustand = BTH_LAEUFT; fehlertext_ = "";
    eintrag(d, d->boot ? "verbunden (Boot-Protokoll)" : "verbunden", TR_LAEUFT);
    struct bt_bond* b = bt_bond_finden(d->addr, d->le);
    if (b && b->art != BT_ART_HID) { b->art = BT_ART_HID; bt_store_sichern(); }
    bt_pair_widerrufen();
}

static void ctrl_rx(struct bt_kanal* k, const uint8_t* b, uint16_t n) {
    struct bt_hid_dev* d = (struct bt_hid_dev*)k->benutzer;
    if (!d || !d->aktiv || n < 1) return;
    uint8_t typ = b[0] >> 4;
    if (typ == 0 && d->phase == BTH_KANAL) {            /* HANDSHAKE auf SET_PROTOCOL */
        if ((b[0] & 0x0F) != 0) { fehler(d, "Geraet lehnt das Boot-Protokoll ab"); return; }
        laeuft(d);
    }
}

static void intr_rx(struct bt_kanal* k, const uint8_t* b, uint16_t n) {
    struct bt_hid_dev* d = (struct bt_hid_dev*)k->benutzer;
    if (!d || !d->aktiv || d->phase != BTH_LAEUFT || n < 2) return;
    if (b[0] != 0xA1) return;                           /* DATA, Eingabebericht */
    b++; n--;
    if (d->boot) {
        bt_hid_boot_bericht(d, d->hat_maus || (!d->hat_tastatur && n <= 4), b, n);
        return;
    }
    if (d->hat_ids) bt_hid_bericht(d, b[0], b + 1, n - 1);
    else bt_hid_bericht(d, 0, b, n);
}

static void kanal_zu(struct bt_hid_dev* d) {
    if (d->phase == BTH_LAEUFT) { eintrag(d, "getrennt", TR_KEIN_GERAET); d->aktiv = 0; if (d->handle && bt_verb_von_handle(d->handle)) bt_trennen(d->handle); }
}

static void intr_ev(struct bt_kanal* k, int ev) {
    struct bt_hid_dev* d = (struct bt_hid_dev*)k->benutzer;
    if (!d || !d->aktiv) return;
    if (ev == BT_KE_OFFEN) {
        d->intr = bt_l2cap_kanal_von_cid(k->handle, k->cid);
        if (d->boot) {
            uint8_t m = 0x70;          /* SET_PROTOCOL: Boot */
            bt_l2cap_senden(d->ctrl, &m, 1);
            d->phase = BTH_KANAL;
        } else laeuft(d);
    } else {
        d->intr = 0;
        if (d->phase == BTH_KANAL || d->phase == BTH_SDP) fehler(d, "Interrupt-Kanal wurde abgelehnt");
        else kanal_zu(d);
    }
}

static void ctrl_ev(struct bt_kanal* k, int ev) {
    struct bt_hid_dev* d = (struct bt_hid_dev*)k->benutzer;
    if (!d || !d->aktiv) return;
    if (ev == BT_KE_OFFEN) {
        d->ctrl = bt_l2cap_kanal_von_cid(k->handle, k->cid);
        if (!d->eingehend) {
            struct bt_kanal* i = bt_l2cap_oeffnen(d->handle, BT_PSM_HID_I, intr_rx, intr_ev, 672);
            if (!i) { fehler(d, "keine freien L2CAP-Kanaele"); return; }
            i->benutzer = d;
        }
    } else {
        d->ctrl = 0;
        if (d->phase == BTH_KANAL || d->phase == BTH_SDP) fehler(d, "Steuerkanal wurde abgelehnt");
        else kanal_zu(d);
    }
}

static void sdp_ergebnis(int ok, const uint8_t* daten, uint16_t n, void* bn) {
    struct bt_hid_dev* d = (struct bt_hid_dev*)bn;
    if (!d || !d->aktiv) return;
    d->boot = 1;
    if (ok) {
        uint32_t sn;
        const uint8_t* satz = sdp_erster_satz(daten, n, &sn);
        uint32_t wn;
        const uint8_t* w = satz ? sdp_attr(satz, sn, 0x0206, &wn) : 0;   /* HIDDescriptorList */
        if (w) {
            int t; const uint8_t* in; uint32_t il;
            if (sdp_element(w, wn, &t, &in, &il) && t == SDP_SEQ) {
                uint32_t en; const uint8_t* e0 = sdp_folge_element(in, il, 0, &en);
                int t2; const uint8_t* in2; uint32_t il2;
                if (e0 && sdp_element(e0, en, &t2, &in2, &il2) && t2 == SDP_SEQ) {
                    uint32_t sn2; const uint8_t* s = sdp_folge_element(in2, il2, 1, &sn2);
                    int t3; const uint8_t* in3; uint32_t il3;
                    if (s && sdp_element(s, sn2, &t3, &in3, &il3) && t3 == SDP_TEXT)
                        bt_hid_deskriptor_setzen(d, in3, (uint16_t)il3);
                }
            }
        }
    }
    d->phase = BTH_KANAL;
    if (d->eingehend) {
        /* Kanaele stehen schon (Geraet hat verbunden) */
        if (d->boot) { uint8_t m = 0x70; bt_l2cap_senden(d->ctrl, &m, 1); } else laeuft(d);
        return;
    }
    struct bt_kanal* c = bt_l2cap_oeffnen(d->handle, BT_PSM_HID_C, ctrl_rx, ctrl_ev, 672);
    if (!c) { fehler(d, "keine freien L2CAP-Kanaele"); return; }
    c->benutzer = d;
}

int bt_hid_verbinden(const uint8_t* addr, int le, int addr_typ, const char* name) {
    if (!bt_bereit()) return 0;
    if (dev_von_addr(addr, le)) return 0;
    struct bt_hid_dev* d = dev_neu(addr, le, name);
    if (!d) return 0;
    d->addr_typ = (uint8_t)addr_typ;
    d->phase = BTH_VERBINDE; letzter_zustand = BTH_VERBINDE; fehlertext_ = "";
    int rc;
    struct bt_verb* v = bt_verb_von_addr(addr, le);
    if (v) { d->handle = v->handle; d->phase = BTH_SICHER; if (v->verschluesselt) bt_hid_sicher(v, 0); return 1; }
    rc = bt_verbinden(addr, le ? (addr_typ ? 2 : 1) : 0);
    if (rc != 0) { fehler(d, "Verbindung konnte nicht gestartet werden"); return 0; }
    return 1;
}

void bt_hid_trennen(const uint8_t* addr, int le) {
    struct bt_hid_dev* d = dev_von_addr(addr, le);
    if (!d) return;
    if (d->handle) bt_trennen(d->handle);
}

void bt_hid_verbindung_neu(struct bt_verb* v, uint8_t status) {
    if (!v) {
        for (int i = 0; i < BT_HID_MAX; i++)
            if (dev[i].aktiv && dev[i].phase == BTH_VERBINDE) { fehler(&dev[i], "Verbindungsaufbau gescheitert"); }
        (void)status;
        return;
    }
    struct bt_hid_dev* d = dev_von_addr(v->addr, v->le);
    if (d && d->phase == BTH_VERBINDE) { d->handle = v->handle; d->phase = BTH_SICHER; }
    /* LE: Sicherheit stoesst bt_gatt.c an */
}

void bt_hid_sicher(struct bt_verb* v, uint8_t status) {
    if (v->le) {
        struct bt_hid_dev* d = dev_von_handle(v->handle);
        if (!d || d->phase != BTH_SICHER) return;
        if (status != 0) { fehler(d, status == 0x06 || status == 0x05 ? "Kopplung nicht (mehr) gueltig" : status == 0xF1 ? "Nicht gekoppelt" : "Sicherheitsaufbau fehlgeschlagen"); return; }
        d = bt_hid_le_anlegen(v->addr, v->handle, 0);
        if (!d || bt_gatt_hid_start(v->handle, d) != 0) { if (d) fehler(d, "Keine freie GATT-Sitzung"); }
        return;
    }
    struct bt_hid_dev* d = dev_von_handle(v->handle);
    if (!d) {
        /* Eingehende Verbindung eines gekoppelten Geraets: Eintrag anlegen, auf dessen Kanaele warten */
        if (status != 0 || !v->eingehend) return;
        struct bt_bond* b = bt_bond_finden(v->addr, 0);
        if (!b || b->art != BT_ART_HID) return;
        d = dev_neu(v->addr, 0, b->name);
        if (!d) return;
        d->handle = v->handle; d->eingehend = 1; d->phase = BTH_KANAL;
        return;
    }
    if (d->phase != BTH_SICHER) return;
    if (status != 0) { fehler(d, status == 0x06 || status == 0x05 ? "Kopplung nicht (mehr) gueltig" : "Sicherheitsaufbau fehlgeschlagen"); return; }
    d->phase = BTH_SDP; d->phase_start = timer_get_ticks();
}

static void ein_ev(struct bt_kanal* k, int ev);

static int psm_annehmen(struct bt_kanal* k) {
    struct bt_verb* v = bt_verb_von_handle(k->handle);
    if (!v || v->le || !bt_bond_finden(v->addr, 0)) return 0;
    struct bt_hid_dev* d = dev_von_handle(k->handle);
    if (!d) {
        struct bt_bond* b = bt_bond_finden(v->addr, 0);
        d = dev_neu(v->addr, 0, b ? b->name : 0);
        if (!d) return 0;
        d->handle = k->handle; d->eingehend = 1; d->phase = BTH_KANAL;
    }
    k->benutzer = d;
    if (k->psm == BT_PSM_HID_C) k->rx = ctrl_rx; else k->rx = intr_rx;
    k->ereignis = ein_ev;
    return 1;
}

/* Eingehende Kanaele (Geraet verbindet sich selbst wieder): wenn beide stehen, Deskriptor lesen */
static void ein_ev(struct bt_kanal* k, int ev) {
    struct bt_hid_dev* d = (struct bt_hid_dev*)k->benutzer;
    if (!d || !d->aktiv) return;
    if (ev == BT_KE_OFFEN) {
        struct bt_kanal* echt = bt_l2cap_kanal_von_cid(k->handle, k->cid);
        if (k->psm == BT_PSM_HID_C) d->ctrl = echt; else d->intr = echt;
        if (d->ctrl && d->intr && d->phase == BTH_KANAL && !d->proto_gesendet) { d->phase = BTH_SDP; d->phase_start = timer_get_ticks(); }
    } else {
        if (k->psm == BT_PSM_HID_C) d->ctrl = 0; else d->intr = 0;
        if (d->phase == BTH_LAEUFT) kanal_zu(d); else if (!d->ctrl && !d->intr) d->aktiv = 0;
    }
}

void bt_hid_tick(void) {
    static int psm_registriert;
    if (!psm_registriert) {
        psm_registriert = 1;
        bt_l2cap_psm_lauschen(BT_PSM_HID_C, psm_annehmen);
        bt_l2cap_psm_lauschen(BT_PSM_HID_I, psm_annehmen);
    }
    uint64_t jetzt = timer_get_ticks();
    for (int i = 0; i < BT_HID_MAX; i++) {
        struct bt_hid_dev* d = &dev[i];
        if (!d->aktiv || d->phase == BTH_LAEUFT) continue;
        /* Wartet das Geraet auf eine PIN-Eingabe, laeuft die Uhr nicht: der Mensch tippt, nicht das Geraet. */
        if ((d->phase == BTH_VERBINDE || d->phase == BTH_SICHER) && bt_pair_pin_offen(0)) { d->phase_start = jetzt; continue; }
        if (d->phase == BTH_SDP && !d->proto_gesendet) {
            if (bt_sdp_suchen(d->handle, UUID_HID, sdp_ergebnis, d)) d->proto_gesendet = 1;
        }
        uint64_t frist = (d->phase == BTH_SICHER) ? 6000 : 2000;   /* Kopplung mit PIN darf laenger dauern (60 s) */
        if ((jetzt - d->phase_start > frist && d->phase != BTH_KANAL) || jetzt - d->phase_start > 3500 + (frist - 2000)) {
            /* Die Stufe nennen, in der es haengt: hilft bei der Fehlersuche an echter Hardware */
            static char txt[64];
            const char* stufe = d->phase == BTH_VERBINDE ? "beim Verbinden" : d->phase == BTH_SICHER ? "bei der Kopplung" :
                                d->phase == BTH_SDP ? "bei der Geraeteabfrage" : "beim Kanalaufbau";
            int q = 0; const char* a = "keine Antwort vom Geraet "; while (*a) txt[q++] = *a++;
            while (*stufe && q < 62) txt[q++] = *stufe++;
            txt[q] = 0;
            fehler(d, txt);
            continue;
        }
    }
}

void bt_hid_weg(struct bt_verb* v) {
    struct bt_hid_dev* d = dev_von_handle(v->handle);
    if (!d) return;
    int slot = (int)(d - dev);
    usb_hid_boot_tastatur_vergessen(slot);
    if (d->phase == BTH_LAEUFT) eintrag(d, "getrennt", TR_KEIN_GERAET);
    else if (d->phase != BTH_FEHLER) { letzter_zustand = BTH_FEHLER; fehlertext_ = "Verbindung wurde getrennt"; eintrag(d, "Verbindung getrennt", TR_FEHLER); }
    d->aktiv = 0;
}

/* ─── LE (HOGP) ─── */
struct bt_hid_dev* bt_hid_le_anlegen(const uint8_t* addr, uint16_t handle, const char* name) {
    struct bt_hid_dev* d = dev_von_addr(addr, 1);
    if (!d) d = dev_neu(addr, 1, name);
    if (!d) return 0;
    d->handle = handle; d->phase = BTH_KANAL; d->phase_start = timer_get_ticks(); d->boot = 1;
    return d;
}
void bt_hid_le_bereit(struct bt_hid_dev* d) { laeuft(d); }
void bt_hid_le_fehler(struct bt_hid_dev* d, const char* text) { fehler(d, text); }
int  bt_hid_le_felder(struct bt_hid_dev* d) { return d->fn; }
void bt_hid_le_boot(struct bt_hid_dev* d, int boot) { d->boot = (uint8_t)boot; }
