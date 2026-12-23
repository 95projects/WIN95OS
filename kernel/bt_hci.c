/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "uhr_protokoll.h"
#include "bt.h"
#include "bt_sco.h"
#include "usb.h"
#include "serial.h"
#include "string.h"
#include "timer.h"
#include "treiber.h"

/* ─── Opcodes (OGF<<10 | OCF) ─── */
#define OP_INQUIRY            0x0401
#define OP_INQUIRY_CANCEL     0x0402
#define OP_CREATE_CONN        0x0405
#define OP_DISCONNECT         0x0406
#define OP_ACCEPT_CONN        0x0409
#define OP_REJECT_CONN        0x040A
#define OP_REMOTE_NAME        0x0419
#define OP_SET_EVENT_MASK     0x0C01
#define OP_RESET              0x0C03
#define OP_WRITE_LOCAL_NAME   0x0C13
#define OP_WRITE_SCAN_ENABLE  0x0C1A
#define OP_WRITE_COD          0x0C24
#define OP_WRITE_INQ_MODE     0x0C45
#define OP_WRITE_SSP_MODE     0x0C56
#define OP_WRITE_LE_HOST      0x0C6D
#define OP_READ_VERSION       0x1001
#define OP_READ_BUFFER_SIZE   0x1005
#define OP_READ_BD_ADDR       0x1009
#define OP_LE_SET_EVENT_MASK  0x2001
#define OP_LE_READ_BUFFER     0x2002
#define OP_LE_SET_SCAN_PARAM  0x200B
#define OP_LE_SET_SCAN_ENABLE 0x200C
#define OP_LE_CREATE_CONN     0x200D
#define OP_LE_CREATE_CONN_CANCEL 0x200E

#define ACL_RX_GROESSE 1100
#define CMD_Q 12

struct cmd { uint16_t op; uint8_t len; uint8_t d[252]; };

static struct {
    struct usb_geraet* g;
    int aktiv;
    int bereit;
    int init_schritt;
    uint8_t bdaddr[6];
    uint16_t acl_max;       /* groesstes ACL-Datenpaket, das der Adapter annimmt */
    uint16_t acl_slots;     /* Gesamtzahl Puffer */
    uint16_t acl_frei;
    uint16_t le_max, le_slots, le_frei;   /* 0 = LE teilt sich die klassischen Puffer */
    struct cmd q[CMD_Q];
    int q_kopf, q_n;
    int cmd_laeuft;
    uint16_t cmd_op;
    uint64_t cmd_start;
    uint8_t ev[272];        /* Ereignis-Zusammensetzung aus Interrupt-Paketen */
    int ev_have;
    uint8_t rx[ACL_RX_GROESSE];
    int rx_scharf;
    uint8_t acl_tx[ACL_RX_GROESSE];
    /* bt_befehl_sync() */
    int sync_wartet, sync_fertig;
    uint16_t sync_op;
    uint8_t* sync_ret;
    uint8_t sync_ret_n;
} H;

static struct bt_verb verb[BT_VERB_MAX];
static struct bt_fund funde[BT_FUND_MAX];
static int funde_n;

static int suche_aktiv;             /* 1 = Suche laeuft */
static uint64_t suche_ende;
static int inq_laeuft, le_scan_laeuft;
static int namen_offen;             /* Remote-Name-Abfragen nach der Suche */
static int name_laeuft;

/* ─── Hilfen ─── */
void bt_log(const char* text, uint32_t wert) {
    static const char hx[] = "0123456789ABCDEF";
    char z[96]; int p = 0;
    z[p++] = '['; z[p++] = 'b'; z[p++] = 't'; z[p++] = ']'; z[p++] = ' ';
    for (int i = 0; text[i] && p < 70; i++) z[p++] = text[i];
    z[p++] = ' ';
    for (int n = 7; n >= 0; n--) z[p++] = hx[(wert >> (n * 4)) & 0xF];
    z[p++] = '\n'; z[p] = 0;
    serial_debug_print(z);
}

void bt_adr_text(const uint8_t* a, char* out) {
    static const char hx[] = "0123456789ABCDEF";
    int p = 0;
    for (int i = 5; i >= 0; i--) {
        out[p++] = hx[a[i] >> 4]; out[p++] = hx[a[i] & 15];
        if (i) out[p++] = ':';
    }
    out[p] = 0;
}

static uint16_t le16(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static int adr_gleich(const uint8_t* a, const uint8_t* b) { return memcmp(a, b, 6) == 0; }

/* ─── schwache Standard-Haken ─── */
__attribute__((weak)) void bt_l2cap_rx(uint16_t h, uint8_t pb, const uint8_t* d, uint16_t n) { (void)h; (void)pb; (void)d; (void)n; }
__attribute__((weak)) void bt_verbindung_neu(struct bt_verb* v, uint8_t st, uint16_t h) { (void)v; (void)st; (void)h; }
__attribute__((weak)) void bt_verbindung_weg(struct bt_verb* v, uint8_t g) { (void)v; (void)g; }
__attribute__((weak)) void bt_hci_ereignis(uint8_t c, const uint8_t* p, uint8_t n) { (void)c; (void)p; (void)n; }
__attribute__((weak)) void bt_befehl_fertig(uint16_t o, uint8_t s, const uint8_t* r, uint8_t n) { (void)o; (void)s; (void)r; (void)n; }

/* ─── Befehle ─── */
int bt_befehl(uint16_t opcode, const void* par, uint8_t len) {
    if (!H.aktiv || H.q_n >= CMD_Q || len > 252) return -1;
    struct cmd* c = &H.q[(H.q_kopf + H.q_n) % CMD_Q];
    c->op = opcode; c->len = len;
    if (len) memcpy(c->d, par, len);
    H.q_n++;
    return 0;
}

static int cmd_roh_senden(uint16_t op, const void* par, uint8_t len) {
    uint8_t buf[3 + 255];
    buf[0] = (uint8_t)(op & 0xFF); buf[1] = (uint8_t)(op >> 8); buf[2] = len;
    if (len) memcpy(buf + 3, par, len);
    uint8_t setup[8];
    usb_setup_paket_bauen(setup, 0x20, 0x00, 0, H.g->interface_nummer, (uint16_t)(3 + len));
    return usb_control_transfer(H.g->adresse, H.g->max_paketgroesse0, setup, buf, (uint16_t)(3 + len), 0, H.g->lowspeed);
}

static void cmd_senden_wenn_frei(void) {
    if (H.cmd_laeuft || H.q_n == 0 || !H.g) return;
    struct cmd* c = &H.q[H.q_kopf];
    int r = cmd_roh_senden(c->op, c->d, c->len);
    H.cmd_op = c->op;
    H.q_kopf = (H.q_kopf + 1) % CMD_Q; H.q_n--;
    if (r < 0) { bt_log("Befehl senden fehlgeschlagen op=", c->op); return; }
    H.cmd_laeuft = 1;
    H.cmd_start = timer_get_ticks();
}

/* ─── Initialisierung ─── */
struct init_schritt { uint16_t op; uint8_t len; uint8_t d[8]; };
static const struct init_schritt INIT[] = {
    { OP_RESET, 0, {0} },
    { OP_READ_VERSION, 0, {0} },
    { OP_READ_BD_ADDR, 0, {0} },
    { OP_READ_BUFFER_SIZE, 0, {0} },
    { OP_LE_READ_BUFFER, 0, {0} },
    { OP_SET_EVENT_MASK, 8, {0xFF, 0xFF, 0xFB, 0xFF, 0x07, 0xF8, 0xBF, 0x3D} },
    { OP_LE_SET_EVENT_MASK, 8, {0xFF, 0x03, 0, 0, 0, 0, 0, 0} },
    { OP_WRITE_SSP_MODE, 1, {1} },
    { OP_WRITE_LE_HOST, 2, {1, 0} },
    { OP_WRITE_INQ_MODE, 1, {2} },
    { OP_WRITE_COD, 3, {0x04, 0x01, 0x00} },
};
#define INIT_N ((int)(sizeof(INIT) / sizeof(INIT[0])))

static void init_weiter(void) {
    if (H.init_schritt < INIT_N) {
        const struct init_schritt* s = &INIT[H.init_schritt++];
        bt_befehl(s->op, s->d, s->len);
        return;
    }
    if (H.init_schritt == INIT_N) {
        H.init_schritt++;
        uint8_t name[248]; memset(name, 0, sizeof(name));
        memcpy(name, "Win95OS", 7);
        bt_befehl(OP_WRITE_LOCAL_NAME, name, 248);
        return;
    }
    if (H.init_schritt == INIT_N + 1) {
        H.init_schritt++;
        uint8_t se = 0x02;   /* nur Page-Scan: bekannte Geraete duerfen sich wieder verbinden, wir sind nicht sichtbar */
        bt_befehl(OP_WRITE_SCAN_ENABLE, &se, 1);
        return;
    }
    H.bereit = 1;
    serial_debug_print("[bt] Adapter bereit.\n");   /* keine Geraeteadresse im Protokoll (steht nur hinter Details >> in der Systemsteuerung) */
    treiber_eintragen("bluetooth", "1.0", bt_realtek_geladen() ? "Bluetooth-Adapter (USB, Realtek-Firmware geladen)" : "Bluetooth-Adapter (USB)", TR_LAEUFT, TK_ANSCHLUESSE);
}

/* ─── Funde ─── */
static struct bt_fund* fund_suchen(const uint8_t* a, int le, int neu) {
    for (int i = 0; i < funde_n; i++)
        if (funde[i].le == le && adr_gleich(funde[i].addr, a)) return &funde[i];
    if (!neu || funde_n >= BT_FUND_MAX) return 0;
    struct bt_fund* f = &funde[funde_n++];
    memset(f, 0, sizeof(*f));
    f->da = 1; f->le = (uint8_t)le; memcpy(f->addr, a, 6);
    return f;
}

static void name_setzen(struct bt_fund* f, const uint8_t* n, int len) {
    int k = 0;
    for (; k < len && k < 31 && n[k]; k++) f->name[k] = (char)n[k];
    f->name[k] = 0;
}

/* Erweiterte Antwort-/Werbedaten (EIR bzw. AD) auswerten */
static void ad_auswerten(struct bt_fund* f, const uint8_t* d, int n) {
    int p = 0;
    while (p + 1 < n) {
        int l = d[p];
        if (l == 0 || p + 1 + l > n) break;
        uint8_t t = d[p + 1];
        const uint8_t* v = d + p + 2;
        int vl = l - 1;
        if (t == 0x09 || (t == 0x08 && !f->name[0])) name_setzen(f, v, vl);
        else if (t == 0x19 && vl >= 2) f->erscheinung = le16(v);
        else if (t == 0x06 || t == 0x07) {                       /* 128-Bit-UUIDs */
            static const uint8_t uhr_uuid[16] = UHR_UUID_DIENST;
            for (int i = 0; i + 16 <= vl; i += 16) if (!memcmp(v + i, uhr_uuid, 16)) f->uhr_dienst = 1;
        }
        else if (t == 0x02 || t == 0x03) {
            for (int i = 0; i + 1 < vl; i += 2) {
                uint16_t u = le16(v + i);
                if (u == 0x1812) f->hid_dienst = 1;
                if (u == 0x110B) f->audio_dienst = 1;
            }
        }
        p += 1 + l;
    }
}

/* ─── Suche ─── */
static void le_scan_aus(void) {
    if (!le_scan_laeuft) return;
    uint8_t d[2] = { 0, 0 };
    bt_befehl(OP_LE_SET_SCAN_ENABLE, d, 2);
    le_scan_laeuft = 0;
}

static void suche_fertig(void) {
    suche_aktiv = 0;
    inq_laeuft = 0;
    le_scan_aus();
    /* Namen klassischer Geraete ohne Namen nachfragen */
    namen_offen = 1;
}

static void name_abfragen_weiter(void) {
    if (!namen_offen || name_laeuft || suche_aktiv) return;
    for (int i = 0; i < funde_n; i++) {
        if (funde[i].le || funde[i].name[0] || funde[i].name_gefragt) continue;
        uint8_t d[10];
        memcpy(d, funde[i].addr, 6); d[6] = 1; d[7] = 0; d[8] = 0; d[9] = 0;
        funde[i].name_gefragt = 1;
        name_laeuft = 1;
        bt_befehl(OP_REMOTE_NAME, d, 10);
        return;
    }
    namen_offen = 0;
}

void bt_suche_starten(void) {
    if (!H.bereit || suche_aktiv) return;
    funde_n = 0;
    suche_aktiv = 1;
    suche_ende = timer_get_ticks() + 1300;   /* 13 s */
    uint8_t inq[5] = { 0x33, 0x8B, 0x9E, 8, 0 };
    bt_befehl(OP_INQUIRY, inq, 5);
    inq_laeuft = 1;
    uint8_t sp[7] = { 1, 0x60, 0x00, 0x30, 0x00, 0, 0 };   /* aktiv, Intervall 60 ms, Fenster 30 ms, public, alle */
    bt_befehl(OP_LE_SET_SCAN_PARAM, sp, 7);
    uint8_t se[2] = { 1, 0 };
    bt_befehl(OP_LE_SET_SCAN_ENABLE, se, 2);
    le_scan_laeuft = 1;
}

void bt_suche_stoppen(void) {
    if (!suche_aktiv) return;
    if (inq_laeuft) { bt_befehl(OP_INQUIRY_CANCEL, 0, 0); inq_laeuft = 0; }
    le_scan_aus();
    suche_aktiv = 0;
    namen_offen = 1;
}

int bt_suche_laeuft(void) { return suche_aktiv; }
int bt_fund_anzahl(void) { return funde_n; }
const struct bt_fund* bt_fund_lesen(int i) { return (i >= 0 && i < funde_n) ? &funde[i] : 0; }

/* ─── Verbindungen ─── */
struct bt_verb* bt_verb_von_handle(uint16_t h) {
    for (int i = 0; i < BT_VERB_MAX; i++) if (verb[i].aktiv && verb[i].handle == h) return &verb[i];
    return 0;
}
struct bt_verb* bt_verb_von_addr(const uint8_t* a, int le) {
    for (int i = 0; i < BT_VERB_MAX; i++)
        if (verb[i].aktiv && verb[i].le == le && adr_gleich(verb[i].addr, a)) return &verb[i];
    return 0;
}
struct bt_verb* bt_verb_nr(int i) { return (i >= 0 && i < BT_VERB_MAX && verb[i].aktiv) ? &verb[i] : 0; }

static struct bt_verb* verb_neu(uint16_t h, const uint8_t* a, int le, int typ) {
    for (int i = 0; i < BT_VERB_MAX; i++) {
        if (verb[i].aktiv) continue;
        memset(&verb[i], 0, sizeof(verb[i]));
        verb[i].aktiv = 1; verb[i].handle = h; verb[i].le = (uint8_t)le; verb[i].addr_typ = (uint8_t)typ;
        memcpy(verb[i].addr, a, 6);
        return &verb[i];
    }
    return 0;
}

static uint8_t verb_pending_addr[6];
static int verb_pending_le;

int bt_verbinden(const uint8_t* addr, int typ) {
    if (!H.bereit) return -1;
    if (bt_verb_von_addr(addr, typ != 0)) return -1;
    if (suche_aktiv) bt_suche_stoppen();
    memcpy(verb_pending_addr, addr, 6);
    verb_pending_le = typ != 0;
    if (typ == 0) {
        uint8_t d[13];
        memcpy(d, addr, 6);
        d[6] = 0x18; d[7] = 0xCC;      /* Pakettypen DM1,DH1,DM3,DH3,DM5,DH5 */
        d[8] = 1; d[9] = 0; d[10] = 0; d[11] = 0;
        d[12] = 1;                      /* Rollenwechsel erlaubt */
        return bt_befehl(OP_CREATE_CONN, d, 13);
    } else {
        uint8_t d[25];
        d[0] = 0x60; d[1] = 0x00; d[2] = 0x30; d[3] = 0x00;     /* Scan-Intervall/-Fenster */
        d[4] = 0;                                                /* Filterliste nicht benutzen */
        d[5] = (uint8_t)(typ == 2 ? 1 : 0);
        memcpy(d + 6, addr, 6);
        d[12] = 0;                                               /* eigene Adresse: public */
        d[13] = 0x18; d[14] = 0x00; d[15] = 0x28; d[16] = 0x00;  /* Intervall 30-50 ms */
        d[17] = 0; d[18] = 0;                                    /* Latenz 0 */
        d[19] = 0xC8; d[20] = 0x00;                              /* Supervision-Timeout 2 s */
        d[21] = 0; d[22] = 0; d[23] = 0; d[24] = 0;
        return bt_befehl(OP_LE_CREATE_CONN, d, 25);
    }
}

void bt_trennen(uint16_t handle) {
    uint8_t d[3] = { (uint8_t)(handle & 0xFF), (uint8_t)(handle >> 8), 0x13 };   /* "vom Benutzer beendet" */
    bt_befehl(OP_DISCONNECT, d, 3);
}

static void verb_aufgebaut(uint8_t status, uint16_t handle, const uint8_t* addr, int le, int typ, int eingehend, int rolle) {
    if (status != 0) {
        bt_log("Verbindungsaufbau gescheitert, Status", status);
        bt_verbindung_neu(0, status, 0);
        return;
    }
    struct bt_verb* v = verb_neu(handle, addr, le, typ);
    if (!v) { bt_trennen(handle); return; }
    v->eingehend = (uint8_t)eingehend; v->rolle = (uint8_t)rolle;
    if (H.le_slots == 0 && le) { /* teilt Puffer */ }
    bt_verbindung_neu(v, 0, handle);
}

/* ─── Ereignisse ─── */
static void inq_ergebnis(const uint8_t* addr, uint32_t cod, int8_t rssi, int hat_rssi, const uint8_t* eir, int eir_n) {
    struct bt_fund* f = fund_suchen(addr, 0, 1);
    if (!f) return;
    f->cod = cod;
    if (hat_rssi) f->rssi = rssi;
    if (eir_n > 0) ad_auswerten(f, eir, eir_n);
}

/* Ereignis-Spur fuer BT -> Details (Fehlersuche an echter Hardware): die letzten wichtigen HCI-Ereignisse */
#define SPUR_N 8
static char spur[SPUR_N][40];
static int spur_i;
static uint32_t spur_t0;
static void sp_an(char* b, int* p, const char* t) { while (*t && *p < 38) b[(*p)++] = *t++; }
static void sp_hex(char* b, int* p, uint32_t v) { static const char hx[] = "0123456789ABCDEF"; if (*p < 36) { b[(*p)++] = hx[(v >> 4) & 15]; b[(*p)++] = hx[v & 15]; } }
static void sp_zahl(char* b, int* p, uint32_t v) { char t[11]; int n = 0; if (!v) t[n++] = '0'; while (v && n < 10) { t[n++] = (char)('0' + v % 10); v /= 10; } while (n && *p < 38) b[(*p)++] = t[--n]; }
static void spur_eintragen(const char* name, int mit_a, uint32_t a, int mit_b, uint32_t b2) {
    char* z = spur[spur_i % SPUR_N]; spur_i++;
    int p = 0;
    if (!spur_t0) spur_t0 = (uint32_t)timer_get_ticks();
    sp_zahl(z, &p, (uint32_t)(timer_get_ticks() - spur_t0)); sp_an(z, &p, "t ");
    sp_an(z, &p, name);
    if (mit_a) { sp_an(z, &p, " st="); sp_hex(z, &p, a); }
    if (mit_b) { sp_an(z, &p, " x="); sp_hex(z, &p, b2); }
    z[p] = 0;
}
int bt_spur_zeile(int i, char* buf, int max) {
    int n = spur_i < SPUR_N ? spur_i : SPUR_N;
    if (i < 0 || i >= n) return 0;
    const char* z = spur[(spur_i - n + i) % SPUR_N];
    int p = 0; while (z[p] && p < max - 1) { buf[p] = z[p]; p++; }
    buf[p] = 0; return 1;
}

static void ereignis_behandeln(uint8_t code, const uint8_t* p, uint8_t n) {
    switch (code) {
    case 0x03: if (n >= 1) spur_eintragen("Verbunden", 1, p[0], 0, 0); break;
    case 0x05: if (n >= 4) spur_eintragen("Getrennt", 1, p[0], 1, p[3]); break;
    case 0x06: if (n >= 1) spur_eintragen("Authentifiz.", 1, p[0], 0, 0); break;
    case 0x08: if (n >= 4) spur_eintragen("Verschluessel.", 1, p[0], 1, p[3]); break;
    case 0x16: spur_eintragen("PIN verlangt", 0, 0, 0, 0); break;
    case 0x17: spur_eintragen("Schluessel verl.", 0, 0, 0, 0); break;
    case 0x18: spur_eintragen("Schluessel neu", 0, 0, 0, 0); break;
    case 0x31: spur_eintragen("IO-Faehigkeit", 0, 0, 0, 0); break;
    case 0x33: spur_eintragen("Bestaetigung", 0, 0, 0, 0); break;
    case 0x36: if (n >= 1) spur_eintragen("Sichere Kopplung", 1, p[0], 0, 0); break;
    case 0x0F: if (n >= 4) { uint16_t o = (uint16_t)(p[2] | (p[3] << 8)); if (o == 0x0405 || o == 0x200D || o == 0x0411 || p[0]) { spur_eintragen(o == 0x0405 ? "Verbinden-Befehl" : o == 0x200D ? "LE-Verbinden" : o == 0x0411 ? "Kopplung-Befehl" : "Befehl abgelehnt", 1, p[0], 1, (uint8_t)o); } } break;
    default: break;
    }
    switch (code) {
    case 0x01:   /* Inquiry Complete */
        if (inq_laeuft) { inq_laeuft = 0; suche_fertig(); }
        break;
    case 0x02: {   /* Inquiry Result */
        if (n < 1) break;
        int k = p[0];
        if (n < 1 + k * 14) break;
        for (int i = 0; i < k; i++) {
            const uint8_t* a = p + 1 + i * 6;
            const uint8_t* c = p + 1 + k * 9 + i * 3;
            inq_ergebnis(a, c[0] | (c[1] << 8) | (c[2] << 16), 0, 0, 0, 0);
        }
        break;
    }
    case 0x22: {   /* Inquiry Result with RSSI */
        if (n < 1) break;
        int k = p[0];
        if (n < 1 + k * 14) break;
        for (int i = 0; i < k; i++) {
            const uint8_t* a = p + 1 + i * 6;
            const uint8_t* c = p + 1 + k * 8 + i * 3;
            int8_t rs = (int8_t)p[1 + k * 13 + i];
            inq_ergebnis(a, c[0] | (c[1] << 8) | (c[2] << 16), rs, 1, 0, 0);
        }
        break;
    }
    case 0x2F: {   /* Extended Inquiry Result (immer genau ein Ergebnis) */
        if (n < 15) break;
        const uint8_t* a = p + 1;
        const uint8_t* c = p + 9;
        inq_ergebnis(a, c[0] | (c[1] << 8) | (c[2] << 16), (int8_t)p[14], 1, p + 15, n - 15);
        break;
    }
    case 0x07: {   /* Remote Name Request Complete */
        name_laeuft = 0;
        if (n >= 7) {
            struct bt_fund* f = fund_suchen(p + 1, 0, 0);
            if (f) {
                if (p[0] == 0) name_setzen(f, p + 7, n - 7);
            }
        }
        break;
    }
    case 0x03: {   /* Connection Complete */
        if (n < 11) break;
        verb_aufgebaut(p[0], le16(p + 1), p + 3, 0, 0, 0, 0);
        break;
    }
    case 0x04: {   /* Connection Request: nur von bekannten Geraeten, entscheidet bt_hci_ereignis()-Haken
                    * (Standard: ablehnen). Antwort sendet das Modul, das das Ereignis bearbeitet. */
        break;
    }
    case 0x05: {   /* Disconnection Complete */
        if (n < 4) break;
        struct bt_verb* v = bt_verb_von_handle(le16(p + 1));
        bt_log("Verbindung getrennt (Grund 08=Zeitablauf 13-15=Gegenstelle 16=lokal 22=LMP 3D=MIC)", p[3]);
        bt_log("  Art (1=LE, 0=klassisch, FFFFFFFF=unbekannt)", v ? (uint32_t)v->le : 0xFFFFFFFFu);
        if (v && p[0] == 0) {
            bt_verbindung_weg(v, p[3]);
            v->aktiv = 0;
        }
        break;
    }
    case 0x0E: {   /* Command Complete */
        if (n < 3) break;
        uint16_t op = le16(p + 1);
        const uint8_t* ret = p + 3;
        uint8_t rn = (uint8_t)(n - 3);
        uint8_t st = rn ? ret[0] : 0;
        if (H.sync_wartet && op == H.sync_op) {
            if (H.sync_ret) memcpy(H.sync_ret, ret, rn);
            H.sync_ret_n = rn;
            H.sync_wartet = 0; H.sync_fertig = 1; H.cmd_laeuft = 0;
            break;
        }
        if (op == OP_READ_BD_ADDR && rn >= 7) memcpy(H.bdaddr, ret + 1, 6);
        else if (op == OP_READ_BUFFER_SIZE && rn >= 8 && st == 0) {
            H.acl_max = le16(ret + 1);
            H.acl_slots = le16(ret + 4);
            H.acl_frei = H.acl_slots;
        } else if (op == OP_LE_READ_BUFFER && rn >= 4 && st == 0) {
            H.le_max = le16(ret + 1);
            H.le_slots = ret[3];
            H.le_frei = H.le_slots;
        }
        if (op == H.cmd_op || op == 0) H.cmd_laeuft = 0;
        bt_befehl_fertig(op, st, ret, rn);
        if (!H.bereit && !bt_intel_aktiv() && !bt_realtek_aktiv()) init_weiter();
        break;
    }
    case 0x0F: {   /* Command Status */
        if (n < 4) break;
        uint16_t op = le16(p + 2);
        if (op == H.cmd_op) H.cmd_laeuft = 0;
        if (p[0] != 0) {
            bt_log("Befehl abgelehnt op/status", (op << 8) | p[0]);
            if (op == OP_CREATE_CONN || op == OP_LE_CREATE_CONN) bt_verbindung_neu(0, p[0], 0);
            if (op == OP_REMOTE_NAME) name_laeuft = 0;
            if (op == OP_INQUIRY) { inq_laeuft = 0; }
        }
        bt_befehl_fertig(op, p[0], 0, 0);
        break;
    }
    case 0xFF:     /* Hersteller-Ereignis (Intel: Firmware-Ergebnis, Bootup) */
        bt_intel_ereignis(p, n);
        break;
    case 0x13: {   /* Number of Completed Packets */
        if (n < 1) break;
        int k = p[0];
        for (int i = 0; i < k && 1 + k * 2 + i * 2 + 2 <= n; i++) {
            uint16_t h = le16(p + 1 + i * 2);
            uint16_t c = le16(p + 1 + k * 2 + i * 2);
            struct bt_verb* v = bt_verb_von_handle(h & 0x0FFF);
            if (v && v->le && H.le_slots) { H.le_frei += c; if (H.le_frei > H.le_slots) H.le_frei = H.le_slots; }
            else { H.acl_frei += c; if (H.acl_frei > H.acl_slots) H.acl_frei = H.acl_slots; }
        }
        break;
    }
    case 0x3E: {   /* LE Meta */
        if (n < 1) break;
        uint8_t sub = p[0];
        if (sub == 0x01 && n >= 19) {          /* LE Connection Complete */
            verb_aufgebaut(p[1], le16(p + 2), p + 6, 1, p[5] & 1, 0, p[4]);
        } else if (sub == 0x0A && n >= 31) {   /* LE Enhanced Connection Complete */
            verb_aufgebaut(p[1], le16(p + 2), p + 6, 1, p[5] & 1, 0, p[4]);
        } else if (sub == 0x02 && n >= 2) {    /* LE Advertising Report (ein oder mehrere Berichte, hintereinander) */
            int k = p[1], pos = 2;
            for (int i = 0; i < k; i++) {
                if (pos + 9 > n) break;
                uint8_t et = p[pos], at = p[pos + 1] & 1;
                const uint8_t* a = p + pos + 2;
                int dl = p[pos + 8];
                if (pos + 9 + dl + 1 > n) break;
                const uint8_t* dd = p + pos + 9;
                int8_t rs = (int8_t)p[pos + 9 + dl];
                if (suche_aktiv && et <= 4) {
                    struct bt_fund* f = fund_suchen(a, 1, 1);
                    if (f) {
                        f->addr_typ = at; f->rssi = rs;
                        ad_auswerten(f, dd, dl);
                    }
                }
                pos += 9 + dl + 1;
            }
        }
        break;
    }
    default: break;
    }
    bt_hci_ereignis(code, p, n);
}

static void ev_pumpen(void) {
    const struct usb_hc_ops* hc = usb_hc_ops_lesen();
    if (!hc || !hc->interrupt_bericht_abholen || !H.g) return;
    uint8_t buf[64];
    for (int runde = 0; runde < 32; runde++) {
        int r = hc->interrupt_bericht_abholen(H.g->adresse, H.g->interrupt_ep_adresse, buf, sizeof(buf));
        if (r <= 0) break;
        if (H.ev_have + r > (int)sizeof(H.ev)) H.ev_have = 0;   /* aus dem Takt: verwerfen */
        memcpy(H.ev + H.ev_have, buf, (size_t)r);
        H.ev_have += r;
        while (H.ev_have >= 2 && H.ev_have >= 2 + H.ev[1]) {
            int gesamt = 2 + H.ev[1];
            uint8_t code = H.ev[0], len = H.ev[1];
            uint8_t kopie[256];
            memcpy(kopie, H.ev + 2, len);
            memmove(H.ev, H.ev + gesamt, (size_t)(H.ev_have - gesamt));
            H.ev_have -= gesamt;
            ereignis_behandeln(code, kopie, len);
        }
    }
}

static void rx_scharf(void) {
    const struct usb_hc_ops* hc = usb_hc_ops_lesen();
    if (H.rx_scharf || !hc || !hc->bulk_in_starten || !H.g) return;
    if (hc->bulk_in_starten(H.g->adresse, H.g->bulk_in_ep_adresse, H.rx, ACL_RX_GROESSE)) H.rx_scharf = 1;
}

static void acl_pumpen(void) {
    const struct usb_hc_ops* hc = usb_hc_ops_lesen();
    if (!hc || !hc->bulk_in_ergebnis || !H.g) return;
    if (!H.rx_scharf) { rx_scharf(); if (!H.rx_scharf) return; }
    for (int i = 0; i < 8; i++) {
        int r = hc->bulk_in_ergebnis(H.g->adresse, H.g->bulk_in_ep_adresse);
        if (r == 0) return;
        H.rx_scharf = 0;
        if (r >= 4) {
            uint16_t hf = le16(H.rx), l = le16(H.rx + 2);
            if (l + 4 <= r) bt_l2cap_rx(hf & 0x0FFF, (uint8_t)((hf >> 12) & 3), H.rx + 4, l);
        } else if (r == -1) {
            uint8_t setup[8];
            usb_setup_paket_bauen(setup, 0x02, 0x01, 0, H.g->bulk_in_ep_adresse, 0);
            usb_control_transfer(H.g->adresse, H.g->max_paketgroesse0, setup, 0, 0, 0, H.g->lowspeed);
        }
        rx_scharf();
        if (!H.rx_scharf) return;
    }
}

int bt_acl_senden(uint16_t handle, const void* pdu, uint16_t len) {
    if (!H.bereit || !H.g) return -1;
    struct bt_verb* v = bt_verb_von_handle(handle);
    if (!v) return -1;
    uint16_t maxf = (v->le && H.le_slots) ? H.le_max : H.acl_max;
    if (maxf == 0 || maxf > 1021) maxf = 27;
    const uint8_t* d = (const uint8_t*)pdu;
    uint16_t pos = 0;
    int erst = 1;
    while (pos < len) {
        uint16_t n = len - pos > maxf ? maxf : (uint16_t)(len - pos);
        /* Pufferplatz abwarten (Number of Completed Packets kommt ueber ev_pumpen) */
        uint64_t ende = timer_get_ticks() + 200;
        for (;;) {
            uint16_t* frei = (v->le && H.le_slots) ? &H.le_frei : &H.acl_frei;
            if (*frei > 0) { (*frei)--; break; }
            ev_pumpen();
            if (timer_get_ticks() > ende) { bt_log("ACL: kein Pufferplatz", handle); return -1; }
        }
        uint16_t hf = (uint16_t)((handle & 0x0FFF) | ((erst ? 0 : 1) << 12));
        H.acl_tx[0] = (uint8_t)(hf & 0xFF); H.acl_tx[1] = (uint8_t)(hf >> 8);
        H.acl_tx[2] = (uint8_t)(n & 0xFF); H.acl_tx[3] = (uint8_t)(n >> 8);
        memcpy(H.acl_tx + 4, d + pos, n);
        int r = usb_bulk_transfer(H.g, H.g->bulk_out_ep_adresse, H.acl_tx, (uint32_t)(4 + n), 0);
        if (r < 0) { bt_log("ACL senden fehlgeschlagen", handle); return -1; }
        pos += n; erst = 0;
    }
    return 0;
}

int bt_befehl_sync(uint16_t opcode, const void* par, uint8_t len, uint8_t* ret, uint8_t* ret_n, uint32_t timeout_ticks) {
    if (!H.aktiv || !H.g) return -1;
    if (H.cmd_laeuft || H.q_n || H.sync_wartet) return -2;
    H.sync_op = opcode; H.sync_ret = ret; H.sync_ret_n = 0; H.sync_fertig = 0; H.sync_wartet = 1;
    if (cmd_roh_senden(opcode, par, len) < 0) { H.sync_wartet = 0; return -3; }
    uint64_t ende = timer_get_ticks() + timeout_ticks;
    while (!H.sync_fertig) {
        ev_pumpen();
        if (timer_get_ticks() > ende) { H.sync_wartet = 0; H.sync_ret = 0; return -3; }
    }
    H.sync_ret = 0;
    if (ret_n) *ret_n = H.sync_ret_n;
    return 0;
}

/* ─── Hauptschleife ─── */
__attribute__((weak)) void bt_module_tick(void) {}

void bt_tick(void) {
    bt_mtk_tick();
    bt_intel_tick();
    bt_realtek_tick();
    if (!H.aktiv) return;
    ev_pumpen();
    acl_pumpen();
    if (H.cmd_laeuft && timer_get_ticks() - H.cmd_start > 300) {
        bt_log("Befehl ohne Antwort, op", H.cmd_op);
        H.cmd_laeuft = 0;
        if (!H.bereit && !bt_intel_aktiv() && !bt_realtek_aktiv()) init_weiter();
    }
    cmd_senden_wenn_frei();
    bt_module_tick();
    if (H.bereit) {
        if (suche_aktiv && timer_get_ticks() > suche_ende) {
            if (inq_laeuft) { bt_befehl(OP_INQUIRY_CANCEL, 0, 0); }
            suche_fertig();
        }
        name_abfragen_weiter();
    }
}

int bt_bereit(void) { return H.aktiv && H.bereit; }
const uint8_t* bt_adapter_adresse(void) { return H.bdaddr; }

void bt_hci_geraet_gefunden(struct usb_geraet* g) {
    if (!g || H.aktiv) return;
    if (bt_mtk_pruefen(g)) return;   /* MediaTek: erst Firmware laden, danach bt_hci_nach_firmware() */
    if (bt_intel_pruefen(g)) { bt_hci_start_ohne_init(g); return; }   /* Intel: Firmware ueber HCI-Befehle, dann bt_hci_init_starten() */
    if (bt_realtek_pruefen(g)) { bt_hci_start_ohne_init(g); return; }   /* Realtek-Patch (oder: kein Realtek -> normaler Start) */
    bt_hci_nach_firmware(g);
}

static void hci_starten(struct usb_geraet* g, int mit_init);

void bt_hci_nach_firmware(struct usb_geraet* g) { hci_starten(g, 1); }
void bt_hci_start_ohne_init(struct usb_geraet* g) { hci_starten(g, 0); }

void bt_hci_init_starten(void) {
    if (!H.aktiv || H.bereit) return;
    serial_debug_print("[bt] Adapter bereit fuer die Initialisierung.\n");
    init_weiter();
}

static void hci_starten(struct usb_geraet* g, int mit_init) {
    if (!g || H.aktiv) return;
    const struct usb_hc_ops* hc = usb_hc_ops_lesen();
    if (!hc || !g->interrupt_ep_eingerichtet || !g->bulk_eps_eingerichtet || !hc->bulk_in_starten ||
        !hc->interrupt_bericht_abholen) {
        serial_debug_print("[bt] Adapter ohne Interrupt-/Bulk-Endpunkte oder Controller kann das nicht.\n");
        treiber_eintragen("bluetooth", "1.0", "Bluetooth-Adapter: vom USB-Controller nicht unterstuetzt", TR_FEHLER, TK_ANSCHLUESSE);
        return;
    }
    memset(&H, 0, sizeof(H));
    memset(verb, 0, sizeof(verb));
    funde_n = 0; suche_aktiv = 0; inq_laeuft = 0; le_scan_laeuft = 0; namen_offen = 0; name_laeuft = 0;
    H.g = g; H.aktiv = 1;
    rx_scharf();
    serial_debug_print("[bt] Adapter gefunden, initialisiere.\n");
    if (mit_init) init_weiter();
}

struct usb_geraet* bt_hci_usb_geraet(void) { return H.aktiv ? H.g : 0; }

void bt_hci_geraet_entfernt(struct usb_geraet* g) {
    if (H.aktiv && g == H.g) bt_sco_adapter_weg();
    bt_mtk_entfernt(g);
    bt_intel_entfernt(g);
    bt_realtek_entfernt(g);
    if (!H.aktiv || H.g != g) return;
    for (int i = 0; i < BT_VERB_MAX; i++) if (verb[i].aktiv) { bt_verbindung_weg(&verb[i], 0x16); verb[i].aktiv = 0; }
    H.aktiv = 0; H.bereit = 0; H.g = 0;
    funde_n = 0; suche_aktiv = 0;
    treiber_eintragen("bluetooth", "1.0", "Bluetooth-Adapter: entfernt", TR_KEIN_GERAET, TK_ANSCHLUESSE);
}
