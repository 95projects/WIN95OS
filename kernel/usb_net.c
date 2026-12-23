/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "usb_net.h"
#include "usb_ax.h"
#include "usb_rtl8152.h"
#include "netdev.h"
#include "treiber.h"
#include "dma.h"
#include "serial.h"
#include "string.h"
#include "timer.h"

#define NET_MAX 3
#define RX_GROESSE 4096
#define TX_GROESSE 4096

/* Protokolle (eigene Umsetzung nach den oeffentlichen Spezifikationen: USB-CDC ECM 1.2, USB-CDC NCM 1.0 (NTB16),
 * Microsoft RNDIS ueber USB; kein Fremdcode uebernommen). */
enum { NP_ECM = 1, NP_NCM, NP_RNDIS, NP_AX, NP_RTL };

struct usb_nic {
    int used;
    uint8_t adresse;
    uint8_t ep_in, ep_out, comm_if, data_if;
    uint16_t mps_in, mps_out;
    uint8_t max0;
    uint8_t proto;
    uint8_t lowspeed;
    uint16_t ncm_seq;
    uint16_t ncm_div, ncm_rem, ncm_ali;   /* NCM: Ausrichtung der Sende-Datagramme/NDP */
    uint8_t ax_phy;                       /* AX88772: PHY-Adresse (MII) */
    uint8_t ax_chip;
    uint16_t ax_medium;                   /* zuletzt geschriebener Mediumwert (0 = keine Verbindung) */
    uint64_t ax_naechste;                 /* naechste Verbindungspruefung (timer_get_ticks) */
    int armed;
    uint8_t* rx;
    uint8_t* tx;
    uint8_t* rx_rtl;                      /* RTL8152: eigener, groesserer Empfangspuffer (bleibt je Platz bestehen) */
    uint8_t* rx_std;
    struct netdev* dev;
    char tname[8];
};
static struct usb_nic nics[NET_MAX];
static int net_aus = 0;
void usb_net_abschalten(int aus) { net_aus = aus; }

static uint8_t konfig_puf[1024];

static int steuer(uint8_t adr, uint8_t max0, uint8_t typ, uint8_t req, uint16_t wv, uint16_t wi, void* d, uint16_t len, int in, int low) {
    uint8_t setup[8];
    usb_setup_paket_bauen(setup, typ, req, wv, wi, len);
    return usb_control_transfer(adr, max0, setup, d, len, in, low);
}

static int hexwert(uint16_t c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

/* MAC aus dem String-Deskriptor (UTF-16, 12 Hex-Ziffern). */
static int mac_lesen(struct usb_geraet* g, uint8_t idx, uint8_t mac[6]) {
    if (!idx) return 0;
    static uint8_t sp[64];
    int n = steuer(g->adresse, g->max_paketgroesse0, 0x80, 0x06, (uint16_t)(0x0300 | idx), 0x0409, sp, 64, 1, g->lowspeed);
    if (n < 2 + 24) return 0;
    for (int i = 0; i < 6; i++) {
        int h = hexwert((uint16_t)(sp[2 + 4 * i] | (sp[3 + 4 * i] << 8)));
        int l = hexwert((uint16_t)(sp[2 + 4 * i + 2] | (sp[3 + 4 * i + 2] << 8)));
        if (h < 0 || l < 0) return 0;
        mac[i] = (uint8_t)(h * 16 + l);
    }
    return 1;
}

struct ecm_info {
    int gefunden;
    uint8_t proto;
    uint8_t konfig_wert;
    uint8_t comm_if, data_if, mac_idx;
    uint8_t ep_in, ep_out;
    uint16_t mps_in, mps_out;
    uint8_t alt;
};

/* Konfiguration index `ci` lesen und auf ECM / NCM / RNDIS pruefen. */
static int konfig_pruefen(struct usb_geraet* g, int ci, struct ecm_info* e) {
    int n = steuer(g->adresse, g->max_paketgroesse0, 0x80, 0x06, (uint16_t)(0x0200 | ci), 0, konfig_puf, 9, 1, g->lowspeed);
    if (n < 9) return 0;
    uint16_t gesamt = (uint16_t)(konfig_puf[2] | (konfig_puf[3] << 8));
    if (gesamt > sizeof(konfig_puf)) gesamt = sizeof(konfig_puf);
    n = steuer(g->adresse, g->max_paketgroesse0, 0x80, 0x06, (uint16_t)(0x0200 | ci), 0, konfig_puf, gesamt, 1, g->lowspeed);
    if (n < 9) return 0;
    if (gesamt > (uint16_t)n) gesamt = (uint16_t)n;

    memset(e, 0, sizeof(*e));
    e->konfig_wert = konfig_puf[5];
    int cur_if = -1, cur_alt = 0, cur_klasse = 0, cur_sub = 0, cur_proto = 0;
    int pos = konfig_puf[0];
    int daten_alt_besser = 0;   /* ECM/NCM: Daten-Schnittstelle mit Endpunkten liegt in alt != 0; RNDIS: alt 0 */
    while (pos + 2 <= (int)gesamt) {
        uint8_t len = konfig_puf[pos], typ = konfig_puf[pos + 1];
        if (len == 0) break;
        if (typ == 4 && pos + 9 <= (int)gesamt) {
            cur_if = konfig_puf[pos + 2]; cur_alt = konfig_puf[pos + 3];
            cur_klasse = konfig_puf[pos + 5]; cur_sub = konfig_puf[pos + 6]; cur_proto = konfig_puf[pos + 7];
            if (cur_alt == 0 && !e->proto) {
                if (cur_klasse == 0x02 && cur_sub == 0x06) { e->proto = NP_ECM; e->comm_if = (uint8_t)cur_if; }
                else if (cur_klasse == 0x02 && cur_sub == 0x0D) { e->proto = NP_NCM; e->comm_if = (uint8_t)cur_if; }
#ifndef USBNET_OHNE_RNDIS   /* nur fuer Tests: RNDIS ausblenden, damit QEMU-usb-net (RNDIS + ECM) die ECM-Konfiguration waehlt */
                else if ((cur_klasse == 0x02 && cur_sub == 0x02 && cur_proto == 0xFF) ||
                         (cur_klasse == 0xE0 && cur_sub == 0x01 && cur_proto == 0x03)) { e->proto = NP_RNDIS; e->comm_if = (uint8_t)cur_if; }
#endif
            }
        } else if (typ == 0x24 && pos + 3 <= (int)gesamt && cur_klasse == 0x02 && cur_if == e->comm_if &&
                   (e->proto == NP_ECM || e->proto == NP_NCM)) {
            uint8_t st = konfig_puf[pos + 2];
            if (st == 0x0F && len >= 13) e->mac_idx = konfig_puf[pos + 3];
        } else if (typ == 5 && pos + 7 <= (int)gesamt && cur_klasse == 0x0A && (konfig_puf[pos + 3] & 3) == 2) {
            int passt = (e->proto == NP_RNDIS) ? 1 : (cur_alt != 0);
            if (passt && (!e->ep_in || !e->ep_out || cur_if == e->data_if)) {
                uint8_t adr = konfig_puf[pos + 2];
                uint16_t mp = (uint16_t)(konfig_puf[pos + 4] | (konfig_puf[pos + 5] << 8));
                if (!e->data_if || cur_if == e->data_if || (!e->ep_in && !e->ep_out)) {
                    e->data_if = (uint8_t)cur_if; e->alt = (uint8_t)cur_alt;
                    if (adr & 0x80) { if (!e->ep_in) { e->ep_in = adr; e->mps_in = mp; } }
                    else            { if (!e->ep_out) { e->ep_out = adr; e->mps_out = mp; } }
                }
            }
        }
        pos += len;
    }
    (void)daten_alt_besser;
    e->gefunden = e->proto && e->ep_in && e->ep_out && (e->proto == NP_RNDIS || e->mac_idx);
    return e->gefunden;
}

/* ─── RNDIS (Steuerkanal: gekapselte Befehle) ─── */
static uint8_t rn_puf[1100];
static uint32_t rn_id = 1;

static uint32_t le32(const uint8_t* p) { return (uint32_t)(p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24)); }
static void put32(uint8_t* p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }
static void put16(uint8_t* p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static uint16_t le16(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }

/* Befehl senden und die passende Antwort (Typ | 0x80000000, gleiche Kennung) abholen. Rueckgabe: Antwortlaenge, -1 Fehler. */
static int rndis_befehl(struct usb_geraet* g, uint8_t comm_if, uint8_t* cmd, int len, uint32_t typ, uint8_t** antwort) {
    uint32_t id = rn_id++;
    put32(cmd + 8, id);
    if (steuer(g->adresse, g->max_paketgroesse0, 0x21, 0x00, 0, comm_if, cmd, (uint16_t)len, 0, g->lowspeed) < 0) {
        serial_debug_print("[usbnet] RNDIS: Befehl wurde nicht angenommen.\n");
        return -1;
    }
    for (int versuch = 0; versuch < 40; versuch++) {
        int n = steuer(g->adresse, g->max_paketgroesse0, 0xA1, 0x01, 0, comm_if, rn_puf, 1024, 1, g->lowspeed);
        if (n >= 16 && le32(rn_puf) == (typ | 0x80000000u) && le32(rn_puf + 8) == id) {
            *antwort = rn_puf;
            return n;
        }
        if (versuch < 3 || versuch == 39) {
            serial_debug_print("[usbnet] RNDIS: Antwort n="); serial_put_hex(COM1, (uint32_t)n, 4);
            if (n >= 12) { serial_debug_print(" typ="); serial_put_hex(COM1, le32(rn_puf), 8); serial_debug_print(" id="); serial_put_hex(COM1, le32(rn_puf + 8), 8); }
            serial_debug_print("\n");
        }
        timer_busy_delay_ms(10);
    }
    return -1;
}

static int rndis_einrichten(struct usb_geraet* g, struct ecm_info* e, uint8_t mac[6]) {
    static uint8_t cmd[96];
    uint8_t* a;
    memset(cmd, 0, sizeof cmd);
    put32(cmd, 0x00000002); put32(cmd + 4, 24); put32(cmd + 12, 1); put32(cmd + 16, 0); put32(cmd + 20, RX_GROESSE);
    int n = rndis_befehl(g, e->comm_if, cmd, 24, 0x00000002, &a);
    if (n < 24 || le32(a + 12) != 0) { serial_debug_print("[usbnet] RNDIS: INITIALIZE abgelehnt.\n"); return 0; }

    /* MAC-Adresse: OID_802_3_PERMANENT_ADDRESS */
    memset(cmd, 0, sizeof cmd);
    /* Der Abfragepuffer (48 Byte, genullt) liegt hinter dem Kopf: manche Geraete (u. a. QEMU) lehnen Abfragen ohne Puffer ab. */
    put32(cmd, 0x00000004); put32(cmd + 4, 28 + 48); put32(cmd + 12, 0x01010101); put32(cmd + 16, 48); put32(cmd + 20, 20);
    n = rndis_befehl(g, e->comm_if, cmd, 28 + 48, 0x00000004, &a);
    if (n < 24 || le32(a + 12) != 0 || le32(a + 16) < 6) {
        serial_debug_print("[usbnet] RNDIS: MAC nicht lesbar, n=");
        serial_put_hex(COM1, (uint32_t)n, 4);
        if (n >= 24) { serial_debug_print(" status="); serial_put_hex(COM1, le32(a + 12), 8); serial_debug_print(" laenge="); serial_put_hex(COM1, le32(a + 16), 8); }
        serial_debug_print("\n");
        return 0;
    }
    uint32_t ofs = 8 + le32(a + 20);
    if (ofs + 6 > (uint32_t)n) return 0;
    for (int i = 0; i < 6; i++) mac[i] = a[ofs + i];

    /* Paketfilter: gerichtet | Multicast | alle Multicasts | Broadcast */
    memset(cmd, 0, sizeof cmd);
    put32(cmd, 0x00000005); put32(cmd + 4, 32); put32(cmd + 12, 0x0001010E); put32(cmd + 16, 4); put32(cmd + 20, 20);
    put32(cmd + 28, 0x0000000F);
    n = rndis_befehl(g, e->comm_if, cmd, 32, 0x00000005, &a);
    if (n < 16 || le32(a + 12) != 0) serial_debug_print("[usbnet] RNDIS: Paketfilter nicht gesetzt.\n");
    return 1;
}

/* ─── NCM ─── */
static int ncm_einrichten(struct usb_geraet* g, struct ecm_info* e, struct usb_nic* n) {
    static uint8_t par[32];
    int r = steuer(g->adresse, g->max_paketgroesse0, 0xA1, 0x80, 0, e->comm_if, par, 28, 1, g->lowspeed);
    if (r < 28) { serial_debug_print("[usbnet] NCM: NTB-Parameter nicht lesbar.\n"); return 0; }
    if (!(le16(par + 2) & 1)) { serial_debug_print("[usbnet] NCM: kein NTB16.\n"); return 0; }
    n->ncm_div = le16(par + 20); n->ncm_rem = le16(par + 22); n->ncm_ali = le16(par + 24);
    if (n->ncm_div < 1) n->ncm_div = 1;
    if (n->ncm_ali < 4) n->ncm_ali = 4;
    /* Empfangsgroesse auf unseren Puffer begrenzen (muss mindestens 2048 sein, sonst belassen) */
    uint32_t in_max = le32(par + 4);
    if (in_max > RX_GROESSE) {
        uint8_t sz[4]; put32(sz, RX_GROESSE);
        steuer(g->adresse, g->max_paketgroesse0, 0x21, 0x86, 0, e->comm_if, sz, 4, 0, g->lowspeed);
    }
    return 1;
}

static int ausrichten(int v, int teiler, int rest) {
    int m = v % teiler;
    return v + ((rest - m) % teiler + teiler) % teiler;
}


/* ─── ASIX AX88772/A/B (herstellereigenes Protokoll; ungetestet auf echter Hardware, siehe USBNET_STATUS.md) ─── */
static uint8_t axb[16];

static int ax_schreiben(struct usb_geraet* g, uint8_t cmd, uint16_t wv, uint16_t wi, const void* d, uint16_t len) {
    if (len) memcpy(axb, d, len);
    return steuer(g->adresse, g->max_paketgroesse0, 0x40, cmd, wv, wi, len ? axb : 0, len, 0, g->lowspeed);
}
static int ax_lesen(struct usb_geraet* g, uint8_t cmd, uint16_t wv, uint16_t wi, void* d, uint16_t len) {
    int r = steuer(g->adresse, g->max_paketgroesse0, 0xC0, cmd, wv, wi, axb, len, 1, g->lowspeed);
    if (r >= len) memcpy(d, axb, len);
    return r;
}
static int ax_mii_lesen(struct usb_geraet* g, uint8_t phy, uint8_t reg, uint16_t* w) {
    uint8_t b[2];
    if (ax_schreiben(g, AX_CMD_SET_SW_MII, 0, 0, 0, 0) < 0) return -1;
    int r = ax_lesen(g, AX_CMD_READ_MII_REG, phy, reg, b, 2);
    ax_schreiben(g, AX_CMD_SET_HW_MII, 0, 0, 0, 0);
    if (r < 2) return -1;
    *w = (uint16_t)(b[0] | (b[1] << 8));
    return 0;
}
static int ax_mii_schreiben(struct usb_geraet* g, uint8_t phy, uint8_t reg, uint16_t w) {
    uint8_t b[2] = { (uint8_t)w, (uint8_t)(w >> 8) };
    if (ax_schreiben(g, AX_CMD_SET_SW_MII, 0, 0, 0, 0) < 0) return -1;
    int r = ax_schreiben(g, AX_CMD_WRITE_MII_REG, phy, reg, b, 2);
    ax_schreiben(g, AX_CMD_SET_HW_MII, 0, 0, 0, 0);
    return r < 0 ? -1 : 0;
}

/* Bulk-Endpunkte der ersten Konfiguration (beliebige Schnittstelle) suchen */
static int ax_endpunkte(struct usb_geraet* g, struct ecm_info* e) {
    int n = steuer(g->adresse, g->max_paketgroesse0, 0x80, 0x06, 0x0200, 0, konfig_puf, 9, 1, g->lowspeed);
    if (n < 9) return 0;
    uint16_t gesamt = (uint16_t)(konfig_puf[2] | (konfig_puf[3] << 8));
    if (gesamt > sizeof(konfig_puf)) gesamt = sizeof(konfig_puf);
    n = steuer(g->adresse, g->max_paketgroesse0, 0x80, 0x06, 0x0200, 0, konfig_puf, gesamt, 1, g->lowspeed);
    if (n < 9) return 0;
    if (gesamt > (uint16_t)n) gesamt = (uint16_t)n;
    memset(e, 0, sizeof(*e));
    e->konfig_wert = konfig_puf[5];
    int pos = konfig_puf[0], cur_if = 0;
    while (pos + 2 <= (int)gesamt) {
        uint8_t len = konfig_puf[pos], typ = konfig_puf[pos + 1];
        if (len == 0) break;
        if (typ == 4 && pos + 9 <= (int)gesamt) cur_if = konfig_puf[pos + 2];
        else if (typ == 5 && pos + 7 <= (int)gesamt && (konfig_puf[pos + 3] & 3) == 2) {
            uint8_t adr = konfig_puf[pos + 2];
            uint16_t mp = (uint16_t)(konfig_puf[pos + 4] | (konfig_puf[pos + 5] << 8));
            if (adr & 0x80) { if (!e->ep_in) { e->ep_in = adr; e->mps_in = mp; e->data_if = (uint8_t)cur_if; } }
            else if (!e->ep_out) { e->ep_out = adr; e->mps_out = mp; }
        }
        pos += len;
    }
    e->proto = NP_AX;
    e->gefunden = e->ep_in && e->ep_out;
    return e->gefunden;
}

static int mac_gueltig(const uint8_t* m) {
    int null = 1;
    for (int i = 0; i < 6; i++) if (m[i]) null = 0;
    return !null && !(m[0] & 1);
}

static int ax_einrichten(struct usb_geraet* g, struct usb_nic* n, uint8_t mac[6]) {
    uint8_t b[8];
    if (ax_lesen(g, AX_CMD_READ_PHY_ID, 0, 0, b, 2) < 2) { serial_debug_print("[usbnet] AX88772: PHY-Kennung nicht lesbar.\n"); return 0; }
    n->ax_phy = b[1];
    uint16_t embd = ((b[1] & 0x1F) == 0x10) ? 1 : 0;
    if (ax_lesen(g, AX_CMD_STATMNGSTS_REG, 0, 0, b, 1) < 1) return 0;
    n->ax_chip = ax_chipcode(b[0]);

    if (n->ax_chip == AX_CHIP_772) {
        ax_schreiben(g, AX_CMD_WRITE_GPIOS, 0x80 | 0x20 | 0x10, 0, 0, 0);          /* RSE | GPO_2 | GPO2EN */
        timer_busy_delay_ms(5);
        ax_schreiben(g, AX_CMD_SW_PHY_SELECT, embd, 0, 0, 0);
        if (embd) {
            ax_schreiben(g, AX_CMD_SW_RESET, AX_SWRESET_IPPD, 0, 0, 0); timer_busy_delay_ms(11);
            ax_schreiben(g, AX_CMD_SW_RESET, AX_SWRESET_CLEAR, 0, 0, 0); timer_busy_delay_ms(60);
            ax_schreiben(g, AX_CMD_SW_RESET, AX_SWRESET_IPRL | AX_SWRESET_PRL, 0, 0, 0);
        } else ax_schreiben(g, AX_CMD_SW_RESET, AX_SWRESET_IPPD | AX_SWRESET_PRL, 0, 0, 0);
        timer_busy_delay_ms(150);
    } else {
        ax_schreiben(g, AX_CMD_WRITE_GPIOS, 0x80, 0, 0, 0);                        /* RSE */
        timer_busy_delay_ms(5);
        ax_schreiben(g, AX_CMD_SW_PHY_SELECT, (uint16_t)(embd | AX_PHYSEL_SSEN), 0, 0, 0); timer_busy_delay_ms(11);
        ax_schreiben(g, AX_CMD_SW_RESET, AX_SWRESET_IPPD | AX_SWRESET_IPRL, 0, 0, 0); timer_busy_delay_ms(11);
        ax_schreiben(g, AX_CMD_SW_RESET, AX_SWRESET_IPRL, 0, 0, 0); timer_busy_delay_ms(160);
        ax_schreiben(g, AX_CMD_SW_RESET, AX_SWRESET_CLEAR, 0, 0, 0);
        ax_schreiben(g, AX_CMD_SW_RESET, AX_SWRESET_IPRL, 0, 0, 0); timer_busy_delay_ms(200);
        if (n->ax_chip == AX_CHIP_772B) ax_schreiben(g, AX_CMD_QCTCTRL, 0x8000, 0x8001, 0, 0);
        /* Die PHY-Register-Korrekturen der AX88772A (0x14..0x16) sind nicht umgesetzt. */
    }

    /* MAC: Knotenkennung, sonst die ersten drei EEPROM-Worte (4..6) */
    if (ax_lesen(g, AX_CMD_READ_NODE_ID, 0, 0, mac, 6) < 6 || !mac_gueltig(mac)) {
        for (int i = 0; i < 3; i++) {
            if (ax_lesen(g, AX_CMD_READ_EEPROM, (uint16_t)(4 + i), 0, b, 2) < 2) return 0;
            mac[2 * i] = b[0]; mac[2 * i + 1] = b[1];
        }
        if (!mac_gueltig(mac)) { serial_debug_print("[usbnet] AX88772: keine gueltige MAC-Adresse.\n"); return 0; }
    }

    /* PHY zuruecksetzen und Aushandlung (10/100, voll/halb, Pause) neu starten */
    ax_mii_schreiben(g, n->ax_phy, 0, 0x8000);
    for (int i = 0; i < 50; i++) {
        uint16_t w;
        timer_busy_delay_ms(10);
        if (ax_mii_lesen(g, n->ax_phy, 0, &w) == 0 && !(w & 0x8000)) break;
    }
    ax_mii_schreiben(g, n->ax_phy, 4, 0x05E1);
    ax_mii_schreiben(g, n->ax_phy, 0, 0x1200);

    ax_schreiben(g, AX_CMD_WRITE_IPG0, 0x15 | 0x0C, 0x12, 0, 0);
    ax_schreiben(g, AX_CMD_WRITE_NODE_ID, 0, 0, mac, 6);
    if (ax_schreiben(g, AX_CMD_WRITE_RX_CTL, AX_RX_STANDARD, 0, 0, 0) < 0) return 0;
    n->ax_medium = 0;
    n->ax_naechste = 0;
    return 1;
}

/* Verbindung pruefen (alle 2 s): PHY-Status lesen und das Medium passend setzen. */
static void ax_verbindung(struct usb_nic* n) {
    uint64_t jetzt = timer_get_ticks();
    if (jetzt < n->ax_naechste) return;
    n->ax_naechste = jetzt + 200;
    static struct usb_geraet g;   /* nur Adresse, EP0-Groesse und Geschwindigkeit werden gebraucht */
    g.adresse = n->adresse; g.max_paketgroesse0 = n->max0; g.lowspeed = n->lowspeed;
    uint16_t bmsr = 0, adv = 0, lpa = 0;
    ax_mii_lesen(&g, n->ax_phy, 1, &bmsr);                  /* zweimal lesen: der Link-Merker haelt Unterbrechungen fest */
    if (ax_mii_lesen(&g, n->ax_phy, 1, &bmsr) != 0) return;
    ax_mii_lesen(&g, n->ax_phy, 4, &adv);
    ax_mii_lesen(&g, n->ax_phy, 5, &lpa);
    uint16_t m = ax_medium_aus_phy(bmsr, adv, lpa);
    if (m != n->ax_medium) {
        ax_schreiben(&g, AX_CMD_WRITE_MEDIUM, m, 0, 0, 0);
        n->ax_medium = m;
        if (n->dev) n->dev->verbunden = m != 0;
    }
}

static void rx_scharf(struct usb_nic* n) {
    const struct usb_hc_ops* hc = usb_hc_ops_lesen();
    if (n->armed || !hc || !hc->bulk_in_starten) return;
    uint32_t gr = n->proto == NP_RTL ? RTL8152_RX_GROESSE : RX_GROESSE;
    if (hc->bulk_in_starten(n->adresse, n->ep_in, n->rx, gr)) n->armed = 1;
}

/* Empfangenen Bulk-Block je nach Protokoll in Ethernet-Rahmen zerlegen. */
static void rx_verarbeiten(struct netdev* dev, struct usb_nic* n, int len) {
    const uint8_t* b = n->rx;
    if (n->proto == NP_ECM) { netdev_empfangen(dev, n->rx, (uint16_t)len); return; }
    if (n->proto == NP_AX) {
        int pos = 0, st, rl;
        while (ax_rx_weiter(b, len, &pos, &st, &rl) == 1)
            if (rl >= 14 && rl <= 1600) netdev_empfangen(dev, (void*)(b + st), (uint16_t)rl);
        return;
    }
    if (n->proto == NP_RTL) {
        int pos = 0, st, rl;
        while (rtl8152_rx_weiter(b, len, &pos, &st, &rl) == 1)
            if (rl >= 14 && rl <= 1600) netdev_empfangen(dev, (void*)(b + st), (uint16_t)rl);
        return;
    }
    if (n->proto == NP_RNDIS) {
        int off = 0;
        while (off + 8 <= len) {
            uint32_t typ = le32(b + off), ml = le32(b + off + 4);
            if (ml < 8 || off + (int)ml > len) break;
            if (typ == 1 && ml >= 44) {
                uint32_t dofs = le32(b + off + 8), dl = le32(b + off + 12);
                uint32_t start = (uint32_t)off + 8 + dofs;
                if (dl >= 14 && dl <= 1600 && start + dl <= (uint32_t)off + ml && start + dl <= (uint32_t)len)
                    netdev_empfangen(dev, (void*)(b + start), (uint16_t)dl);
            }
            off += (int)ml;
        }
        return;
    }
    if (n->proto == NP_NCM) {
        if (len < 12 || le32(b) != 0x484D434Eu) return;               /* "NCMH" */
        uint16_t hl = le16(b + 4);
        uint32_t ndp = le16(b + 10);
        if (hl < 12) return;
        for (int runde = 0; runde < 4 && ndp >= 12 && ndp + 16 <= (uint32_t)len; runde++) {
            uint32_t sig = le32(b + ndp);
            uint16_t nl = le16(b + ndp + 4);
            if (sig != 0x304D434Eu && sig != 0x314D434Eu) break;     /* "NCM0" / "NCM1" (mit CRC: 4 Byte Pruefsumme am Ende) */
            for (uint32_t k = ndp + 8; k + 4 <= ndp + nl && k + 4 <= (uint32_t)len; k += 4) {
                uint32_t di = le16(b + k), dl = le16(b + k + 2);
                if (di == 0 || dl == 0) break;
                if (sig == 0x314D434Eu) { if (dl < 4) continue; dl -= 4; }
                if (dl >= 14 && dl <= 1600 && di + dl <= (uint32_t)len) netdev_empfangen(dev, (void*)(b + di), (uint16_t)dl);
            }
            ndp = le16(b + ndp + 6);
        }
    }
}

/* RTL8152: Kabel alle 2 s pruefen */
static void rtl_verbindung(struct usb_nic* n) {
    uint64_t jetzt = timer_get_ticks();
    if (jetzt < n->ax_naechste) return;
    n->ax_naechste = jetzt + 200;
    static struct usb_geraet g;
    g.adresse = n->adresse; g.max_paketgroesse0 = n->max0; g.lowspeed = n->lowspeed;
    int v = rtl8152_verbindung(&g);
    if (v < 0 || v == (n->ax_medium != 0)) return;
    if (v) rtl8152_nach_link(&g);
    n->ax_medium = (uint16_t)v;
    if (n->dev) n->dev->verbunden = v;
}

static void nic_poll(struct netdev* dev) {
    struct usb_nic* n = (struct usb_nic*)dev->priv;
    const struct usb_hc_ops* hc = usb_hc_ops_lesen();
    if (!n || !n->used || !hc || !hc->bulk_in_ergebnis) return;
    if (n->proto == NP_AX) ax_verbindung(n);
    if (n->proto == NP_RTL) rtl_verbindung(n);
    if (!n->armed) { rx_scharf(n); if (!n->armed) return; }
    for (int i = 0; i < 8; i++) {
        int r = hc->bulk_in_ergebnis(n->adresse, n->ep_in);
        if (r == 0) return;
        n->armed = 0;
        if (r > 0) {
            rx_verarbeiten(dev, n, r);
        } else if (r == -1) {
            /* Fehler: Endpunkt entstallen (setzt auch den Daten-Toggle zurueck) */
            steuer(n->adresse, n->max0, 0x02, 0x01, 0, n->ep_in, 0, 0, 0, 0);
        }
        rx_scharf(n);
        if (!n->armed) return;
    }
}

static int nic_senden(struct netdev* dev, const void* data, uint16_t len) {
    struct usb_nic* n = (struct usb_nic*)dev->priv;
    const struct usb_hc_ops* hc = usb_hc_ops_lesen();
    if (!n || !n->used || !hc || !hc->bulk_transfer || len == 0 || len > 1600) return 0;
    int gesamt;
    if (n->proto == NP_RNDIS) {
        memset(n->tx, 0, 44);
        put32(n->tx, 1); put32(n->tx + 4, 44u + len); put32(n->tx + 8, 36); put32(n->tx + 12, len);
        memcpy(n->tx + 44, data, len);
        gesamt = 44 + len;
    } else if (n->proto == NP_NCM) {
        int dg = ausrichten(12, n->ncm_div, n->ncm_rem);
        int ndp = ausrichten(dg + len, n->ncm_ali, 0);
        gesamt = ndp + 16;
        if (gesamt > TX_GROESSE) return 0;
        memset(n->tx, 0, (uint32_t)gesamt);
        put32(n->tx, 0x484D434Eu); put16(n->tx + 4, 12); put16(n->tx + 6, n->ncm_seq++);
        put16(n->tx + 8, (uint16_t)gesamt); put16(n->tx + 10, (uint16_t)ndp);
        memcpy(n->tx + dg, data, len);
        put32(n->tx + ndp, 0x304D434Eu); put16(n->tx + ndp + 4, 16); put16(n->tx + ndp + 6, 0);
        put16(n->tx + ndp + 8, (uint16_t)dg); put16(n->tx + ndp + 10, len);
    } else if (n->proto == NP_AX) {
        uint32_t k = ax_kopf(len);
        put32(n->tx, k);
        memcpy(n->tx + 4, data, len);
        gesamt = 4 + len;
        if (n->mps_out && (gesamt % n->mps_out) == 0) {   /* ASIX: statt eines leeren Pakets 4 Fuellbyte (Kopf 0xFFFF0000) anhaengen */
            put32(n->tx + gesamt, 0xFFFF0000u);
            gesamt += 4;
        }
    } else if (n->proto == NP_RTL) {
        rtl8152_tx_kopf(n->tx, len);
        memcpy(n->tx + 8, data, len);
        gesamt = 8 + len;
    } else {
        memcpy(n->tx, data, len);
        gesamt = len;
    }
    int r = hc->bulk_transfer(n->adresse, n->ep_out, n->tx, (uint32_t)gesamt, 0);
    if (r < 0) {
        steuer(n->adresse, n->max0, 0x02, 0x01, 0, n->ep_out, 0, 0, 0, 0);
        return 0;
    }
    if (n->proto != NP_AX && n->mps_out && (gesamt % n->mps_out) == 0)   /* Ende des Blocks per leerem Paket anzeigen */
        hc->bulk_transfer(n->adresse, n->ep_out, n->tx, 0, 0);
    return 1;
}

int usb_net_geraet_pruefen(struct usb_geraet* g) {
    if (!g || net_aus) return 0;
    const struct usb_hc_ops* hc = usb_hc_ops_lesen();
    if (!hc || !hc->bulk_in_starten || !hc->bulk_in_ergebnis || !hc->bulk_endpunkt_einrichten) return 0;
    int konf = g->dev_desc.bNumConfigurations;
    if (konf < 1 || konf > 4) return 0;

    struct ecm_info e;
    int gewaehlt = -1;
    if (ax_geraet_bekannt(g->dev_desc.idVendor, g->dev_desc.idProduct)) {
        if (ax_endpunkte(g, &e)) gewaehlt = 0;
    } else {
        for (int ci = 0; ci < konf; ci++) {
            if (konfig_pruefen(g, ci, &e)) { gewaehlt = ci; break; }
        }
    }
    /* Realtek RTL8152 ohne Standard-Konfiguration: herstellereigener Modus (erst nach CDC-ECM versuchen) */
    if (gewaehlt < 0 && rtl8152_geraet_bekannt(g->dev_desc.idVendor, g->dev_desc.idProduct) && ax_endpunkte(g, &e)) {
        e.proto = NP_RTL;
        gewaehlt = 0;
    }
    if (gewaehlt < 0) return 0;

    struct usb_nic* n = 0;
    for (int i = 0; i < NET_MAX; i++) if (!nics[i].used) { n = &nics[i]; break; }
    if (!n) return 0;

    uint8_t mac[6];
    if (e.proto != NP_RNDIS && e.proto != NP_AX && e.proto != NP_RTL && !mac_lesen(g, e.mac_idx, mac)) { serial_debug_print("[usbnet] MAC nicht lesbar.\n"); return 0; }

    /* Konfiguration waehlen (auch wenn schon aktiv: harmlos), Daten-Schnittstelle aktivieren */
    steuer(g->adresse, g->max_paketgroesse0, 0x00, 0x09, e.konfig_wert, 0, 0, 0, 0, g->lowspeed);
    if (e.alt && steuer(g->adresse, g->max_paketgroesse0, 0x01, 0x0B, e.alt, e.data_if, 0, 0, 0, g->lowspeed) < 0) {
        serial_debug_print("[usbnet] SET_INTERFACE fehlgeschlagen.\n");
        return 0;
    }
    n->proto = e.proto;
    n->lowspeed = g->lowspeed; n->max0 = g->max_paketgroesse0; n->adresse = g->adresse;
    if (e.proto == NP_AX) {
        if (!ax_einrichten(g, n, mac)) return 0;
    } else if (e.proto == NP_RTL) {
        if (!rtl8152_einrichten(g, mac)) return 0;
        n->ax_medium = 1;   /* netdev gilt zuerst als verbunden; die erste Pruefung korrigiert das */ n->ax_naechste = 0;
    } else if (e.proto == NP_RNDIS) {
        if (!rndis_einrichten(g, &e, mac)) return 0;
    } else {
        if (e.proto == NP_NCM && !ncm_einrichten(g, &e, n)) return 0;
        /* Paketfilter: gerichtet + Broadcast + alle Multicasts */
        steuer(g->adresse, g->max_paketgroesse0, 0x21, 0x43, 0x000E, e.comm_if, 0, 0, 0, g->lowspeed);
    }

    if (!hc->bulk_endpunkt_einrichten(g->adresse, e.ep_in, e.mps_in, 1) ||
        !hc->bulk_endpunkt_einrichten(g->adresse, e.ep_out, e.mps_out, 0)) {
        serial_debug_print("[usbnet] Bulk-Endpunkte nicht einrichtbar.\n");
        return 0;
    }

    if (!n->rx_std) n->rx_std = (uint8_t*)dma_alloc(RX_GROESSE, 64);
    if (e.proto == NP_RTL && !n->rx_rtl) n->rx_rtl = (uint8_t*)dma_alloc(RTL8152_RX_GROESSE, RTL8152_RX_GROESSE);
    n->rx = e.proto == NP_RTL ? n->rx_rtl : n->rx_std;
    if (!n->tx) n->tx = (uint8_t*)dma_alloc(TX_GROESSE, 64);
    if (!n->rx || !n->tx) return 0;

    int slot = (int)(n - nics);
    n->tname[0] = 'u'; n->tname[1] = 's'; n->tname[2] = 'b'; n->tname[3] = 'n';
    n->tname[4] = 'e'; n->tname[5] = 't'; n->tname[6] = (char)('0' + slot); n->tname[7] = 0;
    char nname[8] = { 'u', 's', 'b', (char)('0' + slot), 0 };
    (void)nname;
    n->dev = netdev_registrieren(n->tname[6] == '0' ? "usb0" : (n->tname[6] == '1' ? "usb1" : "usb2"), mac);
    if (!n->dev) return 0;
    n->dev->send = nic_senden;
    n->dev->poll = nic_poll;
    n->dev->priv = n;
    n->dev->entfernt = 0;
    n->used = 1;
    n->adresse = g->adresse; n->ep_in = e.ep_in; n->ep_out = e.ep_out;
    n->mps_in = e.mps_in; n->mps_out = e.mps_out; n->max0 = g->max_paketgroesse0;
    n->comm_if = e.comm_if; n->data_if = e.data_if; n->armed = 0;
    rx_scharf(n);

    const char* pn = e.proto == NP_RTL ? "USB-Ethernet (Realtek RTL8152, ungetestet)" : e.proto == NP_AX ? "USB-Ethernet (ASIX AX88772, ungetestet)" : e.proto == NP_RNDIS ? "USB-Ethernet (RNDIS)" : e.proto == NP_NCM ? "USB-Ethernet (CDC-NCM)" : "USB-Ethernet (CDC-ECM)";
    treiber_eintragen(n->tname, "1.0", pn, TR_LAEUFT, TK_NETZWERKADAPTER);
    serial_debug_print(e.proto == NP_RTL ? "[usbnet] USB-Netzwerkkarte (RTL8152, Herstellermodus) eingerichtet.\n" :
                       e.proto == NP_AX ? "[usbnet] USB-Netzwerkkarte (ASIX AX88772) eingerichtet.\n" :
                       e.proto == NP_RNDIS ? "[usbnet] USB-Netzwerkkarte (RNDIS) eingerichtet.\n" :
                       e.proto == NP_NCM ? "[usbnet] USB-Netzwerkkarte (CDC-NCM) eingerichtet.\n" :
                       "[usbnet] USB-Netzwerkkarte (CDC-ECM) eingerichtet.\n");
    return 1;
}

void usb_net_geraet_entfernt(struct usb_geraet* g) {
    if (!g) return;
    for (int i = 0; i < NET_MAX; i++) {
        struct usb_nic* n = &nics[i];
        if (!n->used || n->adresse != g->adresse) continue;
        n->used = 0; n->armed = 0;
        netdev_entfernen(n->dev);
        n->dev = 0;
        treiber_eintragen(n->tname, "1.0", "USB-Ethernet: entfernt", TR_KEIN_GERAET, TK_NETZWERKADAPTER);
    }
}
