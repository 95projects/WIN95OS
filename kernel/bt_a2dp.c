/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "bt_a2dp.h"
#include "bt_l2cap.h"
#include "bt_pair.h"
#include "bt_store.h"
#include "bt_sbc.h"
#include "audio.h"
#include "treiber.h"
#include "task.h"
#include "timer.h"
#include "string.h"

/* AVDTP-Signale */
enum { S_DISCOVER = 1, S_GET_CAPS = 2, S_SET_CONF = 3, S_GET_CONF = 4, S_RECONF = 5, S_OPEN = 6, S_START = 7,
       S_CLOSE = 8, S_SUSPEND = 9, S_ABORT = 0x0A, S_DELAY = 0x0D, S_GET_ALL_CAPS = 0x0C };

#define SEID_EIGEN 1
#define RING_FRAMES 8192
#define LEAD_TICKS 10
#define BITPOOL_MAX 53
#define BEFEHL_FRIST 400

enum { P_SIGNAL_OFFEN = 1, P_DISCOVER, P_CAPS, P_CONFIG, P_OPEN, P_MEDIA };

static struct {
    int      phase;                 /* BTA_* */
    int      schritt;               /* P_* : laufender Schritt bei ausgehender Einrichtung */
    uint16_t handle;
    uint8_t  addr[6];
    char     name[24];
    struct bt_kanal *sig, *media;
    uint8_t  label;
    int      cmd_offen;             /* Signal, auf das geantwortet wird (0 = keins) */
    uint8_t  cmd_label;
    uint64_t cmd_frist;
    uint8_t  seid_fern;
    int      aktiv;                 /* Sitzung belegt */
    int      initiator;             /* wir haben verbunden */
    int      konfiguriert;
    /* Konfiguration */
    uint8_t  freq, joint, bitpool;
    uint32_t rate;
    uint8_t  cap_min, cap_max, cap0, cap1;
    /* Audio */
    int      backend_aktiv;
    struct bt_sbc enc;
    int      frame_len, pro_paket;
    uint16_t seq; uint32_t ts;
    uint64_t t0; uint64_t gesendet;     /* Abtastwerte seit t0 */
    uint64_t leer_seit;
    int16_t  ring[RING_FRAMES * 2];
    int      r_kopf, r_ende, r_n;       /* in Stereo-Frames */
    /* Eingang */
    uint32_t in_rate; uint8_t in_ch;
    int64_t  acc; int32_t prev_l, prev_r;
    uint32_t gain;
    uint64_t start_ticks;
} A;

static const char* fehlertext_ = "";
static int tr_status_gesetzt;

const char* bt_a2dp_fehlertext(void) { return fehlertext_; }
int bt_a2dp_zustand(void) { return A.aktiv ? A.phase : BTA_AUS; }
int bt_a2dp_info(char* name24, uint8_t* addr) {
    if (!A.aktiv) return 0;
    if (name24) memcpy(name24, A.name, 24);
    if (addr) memcpy(addr, A.addr, 6);
    return A.phase;
}

static void eintrag(const char* text, int status) {
    char info[64]; int p = 0;
    for (int i = 0; A.name[i] && p < 30; i++) info[p++] = A.name[i];
    info[p++] = ':'; info[p++] = ' ';
    for (int i = 0; text[i] && p < 62; i++) info[p++] = text[i];
    info[p] = 0;
    treiber_eintragen("btaudio", "1.0", info, status, TK_AUDIO);
    tr_status_gesetzt = 1;
}

static int a_konfigurieren(uint32_t rate, uint8_t ch, uint8_t bits);
static int a_schreiben(const void* data, uint32_t laenge);

/* ─── Audio-Backend ─── */
static const struct audio_backend bt_backend;

static void backend_an(void) {
    if (A.backend_aktiv) return;
    audio_backend_registrieren(4, &bt_backend);
    A.backend_aktiv = 1;
}
static void backend_aus(void) {
    if (!A.backend_aktiv) return;
    A.backend_aktiv = 0;
    audio_backend_entfernen(&bt_backend);
}

static void sitzung_ende(const char* grund, int fehler) {
    if (A.sig) { bt_l2cap_schliessen(A.sig); A.sig = 0; }
    if (A.media) { bt_l2cap_schliessen(A.media); A.media = 0; }
    backend_aus();
    if (fehler) { fehlertext_ = grund; A.phase = BTA_FEHLER; eintrag(grund, TR_FEHLER); }
    else { if (A.aktiv) eintrag(grund, TR_KEIN_GERAET); A.phase = BTA_AUS; }
    if (A.handle && bt_verb_von_handle(A.handle)) bt_trennen(A.handle);
    A.aktiv = 0;
}

/* ─── AVDTP ─── */
static int sig_senden(uint8_t mtyp, uint8_t label, uint8_t sig, const uint8_t* d, int n) {
    uint8_t b[64];
    if (!A.sig || n > 60) return -1;
    b[0] = (uint8_t)((label << 4) | mtyp); b[1] = sig;
    if (n) memcpy(b + 2, d, (size_t)n);
    return bt_l2cap_senden(A.sig, b, (uint16_t)(2 + n));
}

static void befehl(uint8_t sig, const uint8_t* d, int n) {
    A.label = (uint8_t)((A.label + 1) & 0x0F);
    A.cmd_label = A.label; A.cmd_offen = sig;
    A.cmd_frist = timer_get_ticks() + BEFEHL_FRIST;
    sig_senden(0, A.label, sig, d, n);
}

/* Unsere Faehigkeiten (als SBC-Quelle) */
static int eigene_caps(uint8_t* o) {
    int n = 0;
    o[n++] = 0x01; o[n++] = 0x00;                                    /* Media Transport */
    o[n++] = 0x07; o[n++] = 0x06; o[n++] = 0x00; o[n++] = 0x00;      /* Media Codec: Audio, SBC */
    o[n++] = 0x30 | 0x03;      /* 44,1 + 48 kHz, Stereo + Joint */
    o[n++] = 0x10 | 0x04 | 0x01;   /* 16 Bloecke, 8 Baender, Loudness */
    o[n++] = 2; o[n++] = BITPOOL_MAX;
    return n;
}

static void backend_bereit(void) {
    A.phase = BTA_BEREIT;
    bt_sbc_init(&A.enc, A.freq, A.joint, A.bitpool);
    A.frame_len = bt_sbc_frame_laenge(&A.enc);
    int mtu = A.media ? A.media->mtu_fern : 672;
    int p = (mtu - 13) / A.frame_len;
    if (p > 8) p = 8;
    if (p < 1) p = 1;
    A.pro_paket = p;
    A.r_kopf = A.r_ende = A.r_n = 0;
    A.seq = 0; A.ts = 0; A.t0 = 0; A.gesendet = 0;
    A.gain = 256;
    backend_an();
    eintrag("verbunden", TR_LAEUFT);
    struct bt_bond* b = bt_bond_finden(A.addr, 0);
    if (b && b->art != BT_ART_AUDIO) { b->art = BT_ART_AUDIO; bt_store_sichern(); }
    bt_pair_widerrufen();
}

static int konfig_uebernehmen(const uint8_t* ci) {
    /* ci: 4 Byte SBC-Konfiguration aus SET_CONFIGURATION. 0 = ok */
    uint8_t f = ci[0] & 0xF0, m = ci[0] & 0x0F;
    if (f == 0x20) { A.freq = 2; A.rate = 44100; } else if (f == 0x10) { A.freq = 3; A.rate = 48000; } else return -1;
    if (m == 0x01) A.joint = 1; else if (m == 0x02) A.joint = 0; else return -1;
    if ((ci[1] & 0xF0) != 0x10 || (ci[1] & 0x0C) != 0x04 || (ci[1] & 0x03) != 0x01) return -1;
    if (ci[3] > BITPOOL_MAX || ci[3] < ci[2]) return -1;
    A.bitpool = ci[3];
    return 0;
}

static void media_rx(struct bt_kanal* k, const uint8_t* d, uint16_t n);
static void media_ev(struct bt_kanal* k, int ev);

/* Antwort auf unseren Befehl */
static void antwort(uint8_t mtyp, uint8_t sig, const uint8_t* d, int n) {
    if (mtyp == 3) {
        sitzung_ende(sig == S_OPEN ? "Geraet lehnt Oeffnen des Audiokanals ab" :
                     sig == S_SET_CONF ? "Geraet lehnt die Audio-Einstellung ab" :
                     sig == S_START ? "Geraet lehnt den Start ab" : "Geraet lehnt Audio-Anfrage ab", 1);
        return;
    }
    switch (sig) {
    case S_DISCOVER: {
        int fund = 0;
        for (int i = 0; i + 2 <= n; i += 2) {
            uint8_t seid = d[i] >> 2, inuse = (d[i] >> 1) & 1;
            uint8_t medien = d[i + 1] >> 4, tsep = (d[i + 1] >> 3) & 1;
            if (medien == 0 && tsep == 1 && !inuse) { A.seid_fern = seid; fund = 1; break; }
        }
        if (!fund) { sitzung_ende("Geraet bietet keine freie Audio-Senke an", 1); return; }
        A.schritt = P_CAPS;
        uint8_t p = (uint8_t)(A.seid_fern << 2);
        befehl(S_GET_CAPS, &p, 1);
        break;
    }
    case S_GET_CAPS: {
        int sbc = 0; uint8_t ci[4] = {0};
        for (int i = 0; i + 2 <= n;) {
            uint8_t cat = d[i], l = d[i + 1];
            if (i + 2 + l > n) break;
            if (cat == 7 && l >= 6 && d[i + 2] == 0 && d[i + 3] == 0) { sbc = 1; memcpy(ci, d + i + 4, 4); }
            i += 2 + l;
        }
        if (!sbc) { sitzung_ende("Geraet unterstuetzt SBC nicht", 1); return; }
        uint8_t w[4];
        /* Einstellung waehlen */
        if (ci[0] & 0x20) w[0] = 0x20; else if (ci[0] & 0x10) w[0] = 0x10; else { sitzung_ende("Abtastrate des Geraets nicht unterstuetzt", 1); return; }
        if (ci[0] & 0x01) w[0] |= 0x01; else if (ci[0] & 0x02) w[0] |= 0x02; else { sitzung_ende("Kanalmodus des Geraets nicht unterstuetzt", 1); return; }
        if ((ci[1] & 0x10) && (ci[1] & 0x04) && (ci[1] & 0x01)) w[1] = 0x10 | 0x04 | 0x01;
        else { sitzung_ende("SBC-Einstellungen des Geraets nicht unterstuetzt", 1); return; }
        uint8_t mn = ci[2], mx = ci[3] > BITPOOL_MAX ? BITPOOL_MAX : ci[3];
        if (mx < mn) { sitzung_ende("Bitpool des Geraets nicht unterstuetzt", 1); return; }
        w[2] = mn; w[3] = mx;
        if (konfig_uebernehmen(w) != 0) { sitzung_ende("SBC-Einstellungen des Geraets nicht unterstuetzt", 1); return; }
        uint8_t p[2 + 2 + 2 + 2 + 4];
        int q = 0;
        p[q++] = (uint8_t)(A.seid_fern << 2); p[q++] = (uint8_t)(SEID_EIGEN << 2);
        p[q++] = 0x01; p[q++] = 0x00;
        p[q++] = 0x07; p[q++] = 0x06; p[q++] = 0x00; p[q++] = 0x00;
        memcpy(p + q, w, 4); q += 4;
        A.schritt = P_CONFIG;
        befehl(S_SET_CONF, p, q);
        break;
    }
    case S_SET_CONF: {
        A.konfiguriert = 1;
        A.schritt = P_OPEN;
        uint8_t p = (uint8_t)(A.seid_fern << 2);
        befehl(S_OPEN, &p, 1);
        break;
    }
    case S_OPEN:
        A.schritt = P_MEDIA;
        A.media = bt_l2cap_oeffnen(A.handle, BT_PSM_AVDTP, media_rx, media_ev, 672);
        if (!A.media) { sitzung_ende("Keine freien L2CAP-Kanaele", 1); return; }
        A.cmd_frist = timer_get_ticks() + BEFEHL_FRIST;
        break;
    case S_START:
        A.phase = BTA_SPIELT;
        A.t0 = 0; A.gesendet = 0;
        break;
    case S_SUSPEND:
        A.phase = BTA_BEREIT;
        break;
    default: break;
    }
}

/* Befehl vom Geraet (wir sind Acceptor) */
static void befehl_rx(uint8_t label, uint8_t sig, const uint8_t* d, int n) {
    uint8_t a[48]; int q = 0;
    switch (sig) {
    case S_DISCOVER:
        a[q++] = (uint8_t)((SEID_EIGEN << 2) | (A.konfiguriert ? 2 : 0)); a[q++] = 0x00;   /* Audio, Quelle */
        sig_senden(2, label, sig, a, q);
        break;
    case S_GET_CAPS: case S_GET_ALL_CAPS:
        if (n < 1 || (d[0] >> 2) != SEID_EIGEN) { a[0] = 0x12; sig_senden(3, label, sig, a, 1); break; }
        q = eigene_caps(a);
        sig_senden(2, label, sig, a, q);
        break;
    case S_SET_CONF: {
        /* [ACP-SEID][INT-SEID] { Kategorie, Laenge, Daten }* */
        if (n < 2 || (d[0] >> 2) != SEID_EIGEN) { a[0] = 0; a[1] = 0x12; sig_senden(3, label, sig, a, 2); break; }
        if (A.konfiguriert) { a[0] = 0; a[1] = 0x31; sig_senden(3, label, sig, a, 2); break; }
        A.seid_fern = (uint8_t)(d[1] >> 2);
        int ok = 0; uint8_t ci[4] = {0};
        for (int i = 2; i + 2 <= n;) {
            uint8_t cat = d[i], l = d[i + 1];
            if (i + 2 + l > n) break;
            if (cat == 7 && l >= 6 && d[i + 2] == 0 && d[i + 3] == 0) { memcpy(ci, d + i + 4, 4); ok = 1; }
            i += 2 + l;
        }
        if (!ok || konfig_uebernehmen(ci) != 0) { a[0] = 7; a[1] = 0x29; sig_senden(3, label, sig, a, 2); break; }
        A.konfiguriert = 1;
        sig_senden(2, label, sig, 0, 0);
        break;
    }
    case S_GET_CONF:
        if (!A.konfiguriert) { a[0] = 0x31; sig_senden(3, label, sig, a, 1); break; }
        a[q++] = 0x01; a[q++] = 0x00; a[q++] = 0x07; a[q++] = 0x06; a[q++] = 0x00; a[q++] = 0x00;
        a[q++] = (uint8_t)((A.freq == 2 ? 0x20 : 0x10) | (A.joint ? 0x01 : 0x02)); a[q++] = 0x10 | 0x04 | 0x01; a[q++] = A.bitpool; a[q++] = A.bitpool;
        sig_senden(2, label, sig, a, q);
        break;
    case S_OPEN:
        if (!A.konfiguriert) { a[0] = 0x31; sig_senden(3, label, sig, a, 1); break; }
        sig_senden(2, label, sig, 0, 0);        /* Medienkanal oeffnet das Geraet */
        break;
    case S_START:
        if (!A.media || A.phase < BTA_BEREIT) { a[0] = d[0]; a[1] = 0x31; sig_senden(3, label, sig, a, 2); break; }
        sig_senden(2, label, sig, 0, 0);
        A.phase = BTA_SPIELT; A.t0 = 0; A.gesendet = 0;
        break;
    case S_SUSPEND:
        sig_senden(2, label, sig, 0, 0);
        if (A.phase == BTA_SPIELT) A.phase = BTA_BEREIT;
        break;
    case S_CLOSE:
        sig_senden(2, label, sig, 0, 0);
        if (A.media) { bt_l2cap_schliessen(A.media); A.media = 0; }
        backend_aus(); A.konfiguriert = 0; A.phase = BTA_AUSHANDELN;
        break;
    case S_ABORT:
        sig_senden(2, label, sig, 0, 0);
        if (A.media) { bt_l2cap_schliessen(A.media); A.media = 0; }
        backend_aus(); A.konfiguriert = 0; A.phase = BTA_AUSHANDELN;
        break;
    case S_DELAY:
        sig_senden(2, label, sig, 0, 0);
        break;
    default: {
        uint8_t b[2] = { (uint8_t)((label << 4) | 1), sig };      /* General Reject */
        if (A.sig) bt_l2cap_senden(A.sig, b, 2);
        break;
    }
    }
}

static void sig_rx(struct bt_kanal* k, const uint8_t* d, uint16_t n) {
    (void)k;
    if (n < 2 || !A.aktiv) return;
    uint8_t label = d[0] >> 4, ptyp = (d[0] >> 2) & 3, mtyp = d[0] & 3, sig = d[1] & 0x3F;
    if (ptyp != 0) return;
    if (mtyp == 0) { befehl_rx(label, sig, d + 2, n - 2); return; }
    if (mtyp == 1) { if (A.cmd_offen == sig) { A.cmd_offen = 0; sitzung_ende("Geraet versteht Audio-Anfrage nicht", 1); } return; }
    if (!A.cmd_offen || sig != A.cmd_offen || label != A.cmd_label) return;
    A.cmd_offen = 0;
    antwort(mtyp, sig, d + 2, n - 2);
}

static void sig_ev(struct bt_kanal* k, int ev) {
    (void)k;
    if (!A.aktiv) return;
    if (ev == BT_KE_OFFEN) {
        A.sig = bt_l2cap_kanal_von_cid(A.handle, k->cid);
        if (A.initiator && A.schritt == P_SIGNAL_OFFEN) {
            A.schritt = P_DISCOVER;
            A.phase = BTA_AUSHANDELN;
            befehl(S_DISCOVER, 0, 0);
        } else if (!A.initiator) {
            A.phase = BTA_AUSHANDELN;
        }
    } else {
        A.sig = 0;
        if (A.initiator && A.schritt == P_SIGNAL_OFFEN) sitzung_ende("Geraet bietet keine Audiowiedergabe an", 1);
        else sitzung_ende("Audioverbindung beendet", 0);
    }
}

static void media_ev(struct bt_kanal* k, int ev) {
    if (!A.aktiv) return;
    if (ev == BT_KE_OFFEN) {
        A.media = bt_l2cap_kanal_von_cid(A.handle, k->cid);
        A.cmd_offen = 0;
        backend_bereit();
    } else {
        A.media = 0;
        if (A.phase == BTA_SPIELT || A.phase == BTA_BEREIT || A.phase == BTA_STARTET) { backend_aus(); A.phase = BTA_AUSHANDELN; A.konfiguriert = 0; }
        else if (A.initiator && A.schritt == P_MEDIA) sitzung_ende("Audiokanal konnte nicht geoeffnet werden", 1);
    }
}

static void media_rx(struct bt_kanal* k, const uint8_t* d, uint16_t n) { (void)k; (void)d; (void)n; }

static int psm_annehmen(struct bt_kanal* k) {
    struct bt_verb* v = bt_verb_von_handle(k->handle);
    if (!v || v->le) return 0;
    if (!A.aktiv) {
        struct bt_bond* b = bt_bond_finden(v->addr, 0);
        if (!b || b->art == BT_ART_HID) return 0;
        memset(&A, 0, sizeof(A));
        A.aktiv = 1; A.handle = k->handle; memcpy(A.addr, v->addr, 6);
        memcpy(A.name, b->name, 24);
        A.phase = BTA_AUSHANDELN;
        A.gain = 256;
    }
    if (A.handle != k->handle) return 0;
    if (!A.sig) { k->rx = sig_rx; k->ereignis = sig_ev; return 1; }
    if (!A.media && A.konfiguriert) { k->rx = media_rx; k->ereignis = media_ev; return 1; }
    return 0;
}

/* ─── Verbindung herstellen ─── */
int bt_a2dp_verbinden(const uint8_t* addr, const char* name) {
    if (!bt_bereit()) return 0;
    if (A.aktiv && A.phase != BTA_FEHLER) return 0;
    memset(&A, 0, sizeof(A));
    A.aktiv = 1; A.initiator = 1; A.phase = BTA_VERBINDE; A.gain = 256;
    memcpy(A.addr, addr, 6);
    int n = 0; if (name) for (; name[n] && n < 23; n++) A.name[n] = name[n];
    fehlertext_ = "";
    struct bt_verb* v = bt_verb_von_addr(addr, 0);
    if (v) { A.handle = v->handle; if (v->verschluesselt) bt_a2dp_sicher(v, 0); else bt_pair_klassisch_starten(v); return 1; }
    if (bt_verbinden(addr, 0) != 0) { A.aktiv = 0; sitzung_ende("Verbindung konnte nicht gestartet werden", 1); return 0; }
    eintrag("verbinde", TR_KEIN_GERAET);
    return 1;
}

void bt_a2dp_trennen(void) {
    if (!A.aktiv) return;
    if (A.sig && A.konfiguriert && A.phase >= BTA_BEREIT) { uint8_t p = (uint8_t)(A.seid_fern << 2); sig_senden(0, (uint8_t)((A.label + 1) & 0x0F), S_CLOSE, &p, 1); }
    sitzung_ende("getrennt", 0);
}

void bt_a2dp_verbindung_neu(struct bt_verb* v, uint8_t status) {
    if (!A.aktiv || !A.initiator || A.phase != BTA_VERBINDE) return;
    if (!v) { sitzung_ende("Verbindungsaufbau gescheitert", 1); return; }
    if (memcmp(v->addr, A.addr, 6) != 0) return;
    A.handle = v->handle;
    (void)status;
}

void bt_a2dp_sicher(struct bt_verb* v, uint8_t status) {
    if (!A.aktiv || !A.initiator || A.handle != v->handle || A.schritt != 0) return;
    if (status != 0) { sitzung_ende(status == 0x06 || status == 0x05 ? "Kopplung nicht (mehr) gueltig" : "Sicherheitsaufbau fehlgeschlagen", 1); return; }
    A.schritt = P_SIGNAL_OFFEN;
    A.phase = BTA_AUSHANDELN;
    A.cmd_frist = timer_get_ticks() + BEFEHL_FRIST * 2;
    A.sig = bt_l2cap_oeffnen(A.handle, BT_PSM_AVDTP, sig_rx, sig_ev, 672);
    if (!A.sig) sitzung_ende("Keine freien L2CAP-Kanaele", 1);
}

void bt_a2dp_weg(struct bt_verb* v) {
    if (!A.aktiv || A.handle != v->handle) return;
    A.sig = 0; A.media = 0;
    backend_aus();
    if (A.phase == BTA_FEHLER) { A.aktiv = 0; return; }
    int war_bereit = A.phase >= BTA_BEREIT;
    if (war_bereit) { eintrag("getrennt", TR_KEIN_GERAET); A.phase = BTA_AUS; }
    else { fehlertext_ = "Verbindung wurde getrennt"; A.phase = BTA_FEHLER; eintrag("Verbindung getrennt", TR_FEHLER); }
    A.handle = 0;
    if (war_bereit) A.aktiv = 0;
}

/* ─── Datenfluss ─── */
static int ring_frei(void) { return RING_FRAMES - A.r_n; }

static void ring_schieben(int32_t l, int32_t r) {
    A.ring[A.r_ende * 2] = (int16_t)l; A.ring[A.r_ende * 2 + 1] = (int16_t)r;
    A.r_ende = (A.r_ende + 1) % RING_FRAMES; A.r_n++;
}

static int paket_senden(int frames_pcm_vorhanden) {
    /* hoechstens pro_paket Frames kodieren, wenn genug Daten da sind */
    uint8_t buf[12 + 1 + 8 * 130];
    int nf = 0;
    int moeglich = frames_pcm_vorhanden / BT_SBC_FRAME_PCM;
    if (moeglich > A.pro_paket) moeglich = A.pro_paket;
    if (moeglich < 1) return 0;
    int16_t blk[BT_SBC_FRAME_PCM * 2];
    int pos = 13;
    for (int f = 0; f < moeglich; f++) {
        for (int i = 0; i < BT_SBC_FRAME_PCM; i++) {
            blk[i * 2] = A.ring[A.r_kopf * 2]; blk[i * 2 + 1] = A.ring[A.r_kopf * 2 + 1];
            A.r_kopf = (A.r_kopf + 1) % RING_FRAMES; A.r_n--;
        }
        pos += bt_sbc_kodieren(&A.enc, blk, buf + pos);
        nf++;
    }
    buf[0] = 0x80; buf[1] = 0x60;
    buf[2] = (uint8_t)(A.seq >> 8); buf[3] = (uint8_t)A.seq;
    buf[4] = (uint8_t)(A.ts >> 24); buf[5] = (uint8_t)(A.ts >> 16); buf[6] = (uint8_t)(A.ts >> 8); buf[7] = (uint8_t)A.ts;
    buf[8] = 0x57; buf[9] = 0x39; buf[10] = 0x35; buf[11] = 0x4F;
    buf[12] = (uint8_t)nf;
    A.seq++; A.ts += (uint32_t)(nf * BT_SBC_FRAME_PCM);
    A.gesendet += (uint64_t)(nf * BT_SBC_FRAME_PCM);
    bt_l2cap_senden(A.media, buf, (uint16_t)pos);
    return nf;
}

static void pumpen(int abschliessen) {
    if (A.phase != BTA_SPIELT || !A.media) return;
    uint64_t jetzt = timer_get_ticks();
    for (int runde = 0; runde < 6; runde++) {
        int verfuegbar = A.r_n;
        if (abschliessen && verfuegbar > 0 && verfuegbar < BT_SBC_FRAME_PCM) {
            /* Rest mit Stille auffuellen */
            while (A.r_n < BT_SBC_FRAME_PCM) ring_schieben(0, 0);
            verfuegbar = A.r_n;
        }
        if (verfuegbar < BT_SBC_FRAME_PCM * (abschliessen ? 1 : A.pro_paket)) return;
        if (A.t0 == 0) { A.t0 = jetzt ? jetzt : 1; A.gesendet = 0; }
        uint64_t verstrichen = jetzt - A.t0;
        uint64_t gesendet_ticks = A.gesendet * 100 / A.rate;
        if (verstrichen > gesendet_ticks + 30) { A.t0 = jetzt; A.gesendet = 0; gesendet_ticks = 0; verstrichen = 0; }   /* Unterlauf: neu anfangen */
        if (gesendet_ticks > verstrichen + LEAD_TICKS) return;
        paket_senden(verfuegbar);
    }
}

void bt_a2dp_tick(void) {
    static int angemeldet;
    if (!angemeldet) { angemeldet = 1; bt_l2cap_psm_lauschen(BT_PSM_AVDTP, psm_annehmen); }
    if (!A.aktiv) return;
    uint64_t jetzt = timer_get_ticks();
    if (A.cmd_offen && jetzt > A.cmd_frist) {
        A.cmd_offen = 0;
        sitzung_ende("Keine Antwort vom Geraet", 1);
        return;
    }
    if (A.initiator && A.schritt == P_MEDIA && A.media && jetzt > A.cmd_frist && A.phase == BTA_AUSHANDELN) { sitzung_ende("Audiokanal konnte nicht geoeffnet werden", 1); return; }
    if (A.initiator && A.schritt == P_SIGNAL_OFFEN && A.phase == BTA_AUSHANDELN && !A.cmd_offen && jetzt > A.cmd_frist && A.sig && A.sig->zustand != BT_K_OFFEN) { sitzung_ende("Geraet bietet keine Audiowiedergabe an", 1); return; }
    if (A.phase == BTA_SPIELT) {
        pumpen(0);
        if (A.r_n == 0) {
            if (!A.leer_seit) A.leer_seit = jetzt;
            if (jetzt - A.leer_seit > 300 && !A.cmd_offen) {      /* 3 s Pause: Stromen anhalten */
                uint8_t p = (uint8_t)(A.seid_fern << 2);
                A.leer_seit = 0;
                befehl(S_SUSPEND, &p, 1);
            }
        } else A.leer_seit = 0;
    }
}

/* ─── Backend-Funktionen (audio.c) ─── */
static int a_konfigurieren(uint32_t rate, uint8_t ch, uint8_t bits) {
    if (!A.aktiv || A.phase < BTA_BEREIT || bits != 16 || (ch != 1 && ch != 2) || rate == 0) return -1;
    A.in_rate = rate; A.in_ch = ch; A.acc = 0; A.prev_l = A.prev_r = 0;
    return 0;
}

static int a_starten(void) {
    if (A.phase == BTA_SPIELT) return 0;
    if (A.phase == BTA_BEREIT && !A.cmd_offen) {
        uint8_t p = (uint8_t)(A.seid_fern << 2);
        A.phase = BTA_STARTET;
        befehl(S_START, &p, 1);
    }
    uint64_t ende = timer_get_ticks() + 300;
    while (A.aktiv && A.phase == BTA_STARTET && timer_get_ticks() < ende) task_yield();
    return A.aktiv && A.phase == BTA_SPIELT ? 0 : -1;
}

static int a_schreiben(const void* data, uint32_t laenge) {
    if (!A.aktiv || A.phase < BTA_BEREIT) return -1;
    if (A.phase != BTA_SPIELT && a_starten() != 0) return -1;
    A.leer_seit = 0;
    const int16_t* in = (const int16_t*)data;
    uint32_t n = laenge / (2u * A.in_ch);
    uint32_t out_rate = A.rate;
    for (uint32_t i = 0; i < n; i++) {
        int32_t l = in[i * A.in_ch];
        int32_t r = A.in_ch == 2 ? in[i * A.in_ch + 1] : l;
        l = (int32_t)(((int64_t)l * A.gain) >> 8);
        r = (int32_t)(((int64_t)r * A.gain) >> 8);
        A.acc += out_rate;
        while (A.acc >= (int64_t)A.in_rate) {
            A.acc -= A.in_rate;
            int32_t ol = l, or_ = r;
            if (A.in_rate <= out_rate) {      /* lineare Zwischenwerte beim Hochrechnen */
                int64_t f = (A.acc * 256) / out_rate;      /* Abstand zurueck zum Vorgaenger, 0..256 */
                if (f > 256) f = 256;
                ol = (int32_t)(l - (((int64_t)(l - A.prev_l) * f) >> 8));
                or_ = (int32_t)(r - (((int64_t)(r - A.prev_r) * f) >> 8));
            }
            while (ring_frei() < 1) {
                if (!A.aktiv || A.phase != BTA_SPIELT) return -1;
                pumpen(0);
                if (ring_frei() < 1) task_yield();
            }
            ring_schieben(ol, or_);
        }
        A.prev_l = l; A.prev_r = r;
    }
    pumpen(0);
    return 0;
}

static void a_lautstaerke(uint8_t p) {
    if (p > 100) p = 100;
    A.gain = ((uint32_t)p * p * 256u) / 10000u;
}

static void a_stille(void) {
    if (!A.aktiv || A.phase != BTA_SPIELT) return;
    uint64_t ende = timer_get_ticks() + 150;
    while (A.aktiv && A.phase == BTA_SPIELT && A.r_n > 0 && timer_get_ticks() < ende) {
        pumpen(1);
        if (A.r_n > 0) task_yield();
    }
}

static const struct audio_backend bt_backend = {
    .name = "Bluetooth-Audio",
    .stream_konfigurieren = a_konfigurieren,
    .schreiben = a_schreiben,
    .lautstaerke_setzen = a_lautstaerke,
    .stille = a_stille,
};

