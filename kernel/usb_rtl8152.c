/* SPDX-License-Identifier: BSD-2-Clause
 *
 * Realtek RTL8152 (USB, 10/100) im herstellereigenen Modus.
 *
 * Registeradressen, Werte und Startfolge sind aus dem FreeBSD-Treiber "ure"
 * (sys/dev/usb/net/if_ure.c, if_urereg.h) uebernommen und fuer Win95OS neu aufgeschrieben.
 * Ungetestet auf echter Hardware.
 *
 * Copyright (c) 2015-2016 Kevin Lo <kevlo@FreeBSD.org>
 * Copyright (c) 2026 Quadrat (Anpassung an Win95OS)
 * All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 * 1. Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer.
 * 2. Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in the
 *    documentation and/or other materials provided with the distribution.
 *
 * THIS SOFTWARE IS PROVIDED BY THE AUTHOR AND CONTRIBUTORS ``AS IS'' AND
 * ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
 * IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
 * ARE DISCLAIMED.  IN NO EVENT SHALL THE AUTHOR OR CONTRIBUTORS BE LIABLE
 * FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
 * DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS
 * OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION)
 * HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT
 * LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY
 * OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF
 * SUCH DAMAGE.
 */
#include "usb_rtl8152.h"
#include "serial.h"
#include "string.h"
#include "timer.h"

#define PLA 0x0100                /* Registerbereich MAC */
#define USB 0x0000                /* Registerbereich USB-Teil */
#define BYTE_EN_BYTE  0x11
#define BYTE_EN_WORD  0x33
#define BYTE_EN_DWORD 0xff
#define BYTE_EN_SECHS 0x3f

#define PLA_IDR            0xc000
#define PLA_RCR            0xc010
#define PLA_RXFIFO_CTRL0   0xc0a0
#define PLA_RXFIFO_CTRL1   0xc0a4
#define PLA_RXFIFO_CTRL2   0xc0a8
#define PLA_FMC            0xc0b4
#define PLA_TEREDO_CFG     0xc0bc
#define PLA_MAR0           0xcd00
#define PLA_MAR4           0xcd04
#define PLA_TEREDO_TIMER   0xd2cc
#define PLA_LED_FEATURE    0xdd92
#define PLA_GPHY_INTR_IMR  0xe022
#define PLA_MAC_PWR_CTRL   0xe0c0
#define PLA_TCR0           0xe610
#define PLA_TCR1           0xe612
#define PLA_TXFIFO_CTRL    0xe618
#define PLA_CR             0xe813
#define PLA_CRWECR         0xe81c
#define PLA_PHY_PWR        0xe84c
#define PLA_OOB_CTRL       0xe84f
#define PLA_MISC_1         0xe85a
#define PLA_OCP_GPHY_BASE  0xe86c
#define PLA_SFF_STS_7      0xe8de
#define PLA_PHYSTATUS      0xe908
#define PLA_CPCR           0xe854
#define PLA_WDT6_CTRL      0xe428
#define PLA_REALWOW_TIMER  0xd2e8

#define USB_USB_CTRL       0xd406
#define USB_TX_AGG         0xd40a
#define USB_RX_BUF_TH      0xd40c
#define USB_PM_CTRL_STATUS 0xd432
#define USB_TX_DMA         0xd434
#define USB_UPS_CTRL       0xd800

#define OCP_ALDPS_CONFIG   0x2010
#define OCP_BASE_MII       0xa400

static uint8_t puf[16];          /* statisch: Ziel der Steuertransfers */
static int fehler;               /* gesetzt, sobald ein Zugriff scheitert */

static void reg_lesen(struct usb_geraet* g, uint16_t adr, uint16_t bereich, void* d, uint16_t len) {
    uint8_t setup[8];
    usb_setup_paket_bauen(setup, 0xC0, 0x05, adr, bereich, len);
    memset(puf, 0, sizeof puf);
    if (usb_control_transfer(g->adresse, g->max_paketgroesse0, setup, puf, len, 1, g->lowspeed) < len) fehler = 1;
    memcpy(d, puf, len);
}
static void reg_schreiben(struct usb_geraet* g, uint16_t adr, uint16_t index, const void* d, uint16_t len) {
    uint8_t setup[8];
    usb_setup_paket_bauen(setup, 0x40, 0x05, adr, index, len);
    memcpy(puf, d, len);
    if (usb_control_transfer(g->adresse, g->max_paketgroesse0, setup, puf, len, 0, g->lowspeed) < 0) fehler = 1;
}

/* Zugriffe laufen immer als 4 Byte; die Byte-Freigabe im Index bestimmt, was geschrieben wird */
static uint32_t lies4(struct usb_geraet* g, uint16_t reg, uint16_t b) {
    uint8_t t[4];
    reg_lesen(g, (uint16_t)(reg & ~3), b, t, 4);
    return (uint32_t)t[0] | ((uint32_t)t[1] << 8) | ((uint32_t)t[2] << 16) | ((uint32_t)t[3] << 24);
}
static uint8_t lies1(struct usb_geraet* g, uint16_t reg, uint16_t b) { return (uint8_t)(lies4(g, reg, b) >> ((reg & 3) * 8)); }
static uint16_t lies2(struct usb_geraet* g, uint16_t reg, uint16_t b) { return (uint16_t)(lies4(g, reg, b) >> ((reg & 2) * 8)); }
static void schreib_roh(struct usb_geraet* g, uint16_t reg, uint16_t index, uint32_t w) {
    uint8_t t[4] = { (uint8_t)w, (uint8_t)(w >> 8), (uint8_t)(w >> 16), (uint8_t)(w >> 24) };
    reg_schreiben(g, (uint16_t)(reg & ~3), index, t, 4);
}
static void schreib1(struct usb_geraet* g, uint16_t reg, uint16_t b, uint8_t w) {
    int s = reg & 3;
    schreib_roh(g, reg, (uint16_t)(b | (BYTE_EN_BYTE << s)), (uint32_t)w << (s * 8));
}
static void schreib2(struct usb_geraet* g, uint16_t reg, uint16_t b, uint16_t w) {
    int s = reg & 2;
    schreib_roh(g, reg, (uint16_t)(b | (BYTE_EN_WORD << s)), (uint32_t)w << (s * 8));
}
static void schreib4(struct usb_geraet* g, uint16_t reg, uint16_t b, uint32_t w) { schreib_roh(g, reg, (uint16_t)(b | BYTE_EN_DWORD), w); }
static void bits2(struct usb_geraet* g, uint16_t reg, uint16_t b, uint16_t weg, uint16_t dazu) {
    schreib2(g, reg, b, (uint16_t)((lies2(g, reg, b) & ~weg) | dazu));
}

/* PHY-Register liegen in einem Fenster ("OCP") */
static uint16_t ocp_lesen(struct usb_geraet* g, uint16_t adr) {
    schreib2(g, PLA_OCP_GPHY_BASE, PLA, (uint16_t)(adr & 0xf000));
    return lies2(g, (uint16_t)((adr & 0x0fff) | 0xb000), PLA);
}
static void ocp_schreiben(struct usb_geraet* g, uint16_t adr, uint16_t w) {
    schreib2(g, PLA_OCP_GPHY_BASE, PLA, (uint16_t)(adr & 0xf000));
    schreib2(g, (uint16_t)((adr & 0x0fff) | 0xb000), PLA, w);
}

static void aldps_aus(struct usb_geraet* g) {
    ocp_schreiben(g, OCP_ALDPS_CONFIG, 0x0200 | 0x0100 | 0x0010);      /* ENPDNPS, LINKENA, DIS_SDSAVE */
    for (int i = 0; i < 20 && !fehler; i++) {
        timer_busy_delay_ms(1);
        if (ocp_lesen(g, 0xe000) & 0x0100) break;
    }
}

static void zuruecksetzen(struct usb_geraet* g) {
    schreib1(g, PLA_CR, PLA, 0x10);                                     /* CR_RST */
    for (int i = 0; i < 100 && !fehler; i++) {
        if (!(lies1(g, PLA_CR, PLA) & 0x10)) return;
        timer_busy_delay_ms(10);
    }
    serial_debug_print("[usbnet] RTL8152: Ruecksetzen nicht beendet.\n");
}

static void warte_link_liste(struct usb_geraet* g) {
    for (int i = 0; i < 100 && !fehler; i++) {
        if (lies1(g, PLA_OOB_CTRL, PLA) & 0x02) return;                 /* LINK_LIST_READY */
        timer_busy_delay_ms(10);
    }
    serial_debug_print("[usbnet] RTL8152: OOB-Steuerung meldet sich nicht.\n");
}

static void nic_reset(struct usb_geraet* g) {
    bits2(g, PLA_MISC_1, PLA, 0, 0x0008);                               /* RXDY_GATED_EN */
    bits2(g, PLA_TEREDO_CFG, PLA, 0x8000 | 0x00fe | 0x0001, 0);
    schreib2(g, PLA_WDT6_CTRL, PLA, 0x0010);
    schreib2(g, PLA_REALWOW_TIMER, PLA, 0);
    schreib4(g, PLA_TEREDO_TIMER, PLA, 0);
    schreib4(g, PLA_RCR, PLA, lies4(g, PLA_RCR, PLA) & ~0x0fu);         /* nichts annehmen */
    zuruecksetzen(g);
    schreib1(g, PLA_CR, PLA, 0);
    schreib1(g, PLA_OOB_CTRL, PLA, (uint8_t)(lies1(g, PLA_OOB_CTRL, PLA) & ~0x80));
    bits2(g, PLA_SFF_STS_7, PLA, 0x4000, 0);                            /* MCU_BORW_EN */
    warte_link_liste(g);
    bits2(g, PLA_SFF_STS_7, PLA, 0, 0x8000);                            /* RE_INIT_LL */
    warte_link_liste(g);
    bits2(g, PLA_CPCR, PLA, 0x0040, 0);                                 /* kein VLAN-Entfernen */
    bits2(g, PLA_TCR0, PLA, 0, 0x0080);                                 /* AUTO_FIFO */
    schreib4(g, PLA_RXFIFO_CTRL0, PLA, 0x00080002);
    int voll = !g->highspeed;                                           /* USB 1.1 */
    schreib4(g, PLA_RXFIFO_CTRL1, PLA, voll ? 0x60 : 0x38);
    schreib4(g, PLA_RXFIFO_CTRL2, PLA, voll ? 0x78 : 0x48);
    schreib4(g, PLA_TXFIFO_CTRL, PLA, 0x00400008);
}

static int chip_bekannt(uint16_t v) { return v == 0x4c00 || v == 0x4c10; }

int rtl8152_geraet_bekannt(uint16_t vid, uint16_t pid) {
    return vid == 0x0bda && (pid == 0x8152 || pid == 0x8050);
}

int rtl8152_einrichten(struct usb_geraet* g, uint8_t mac[6]) {
    fehler = 0;
    uint16_t version = lies2(g, PLA_TCR1, PLA) & 0x7cf0;
    if (fehler || !chip_bekannt(version)) {
        serial_debug_print("[usbnet] RTL8152: unbekannte Chipversion, Adapter wird nicht uebernommen.\n");
        return 0;
    }

    /* Grundeinstellung */
    aldps_aus(g);
    if (version == 0x4c00) bits2(g, PLA_LED_FEATURE, PLA, 0x0700, 0);
    bits2(g, USB_UPS_CTRL, USB, 0x0100, 0);                             /* POWER_CUT */
    bits2(g, USB_PM_CTRL_STATUS, USB, 0x0001, 0);                       /* RESUME_INDICATE */
    bits2(g, PLA_PHY_PWR, PLA, 0, 0x0080 | 0x0040);                     /* TX_10M_IDLE_EN, PFM_PWM_SWITCH */
    uint32_t p = lies4(g, PLA_MAC_PWR_CTRL, PLA);
    p &= ~0x0f0f0f0fu; p |= 0x07010f07u | 0x00004000u;                  /* MCU_CLK_RATIO, D3_CLK_GATED_EN */
    schreib4(g, PLA_MAC_PWR_CTRL, PLA, p);
    schreib2(g, PLA_GPHY_INTR_IMR, PLA, 0x0001 | 0x0002 | 0x0004 | 0x0008);
    bits2(g, USB_USB_CTRL, USB, 0x0010 | 0x0080, 0);                    /* Empfang zusammenfassen */
    aldps_aus(g);
    nic_reset(g);
    schreib1(g, USB_TX_AGG, USB, 0x03);
    schreib4(g, USB_RX_BUF_TH, USB, 0x7a120180);
    schreib4(g, USB_TX_DMA, USB, 0x00000001u | 0x00000100u);

    uint8_t m[8];
    reg_lesen(g, PLA_IDR, PLA, m, 8);
    int null = 1; for (int i = 0; i < 6; i++) if (m[i]) null = 0;
    if (fehler || null || (m[0] & 1)) {
        serial_debug_print("[usbnet] RTL8152: keine gueltige MAC-Adresse.\n");
        return 0;
    }
    memcpy(mac, m, 6);

    /* Senden und Empfangen einschalten */
    zuruecksetzen(g);
    schreib1(g, PLA_CRWECR, PLA, 0xc0);
    reg_schreiben(g, PLA_IDR, PLA | BYTE_EN_SECHS, m, 8);
    schreib1(g, PLA_CRWECR, PLA, 0x00);
    bits2(g, PLA_FMC, PLA, 0x0001, 0);                                  /* Paketfilter neu starten */
    bits2(g, PLA_FMC, PLA, 0, 0x0001);
    bits2(g, PLA_CPCR, PLA, 0x0040, 0);
    schreib1(g, PLA_CR, PLA, (uint8_t)(lies1(g, PLA_CR, PLA) | 0x08 | 0x04));
    bits2(g, PLA_MISC_1, PLA, 0x0008, 0);
    schreib4(g, PLA_MAR0, PLA, 0xffffffffu);                            /* alle Multicasts */
    schreib4(g, PLA_MAR4, PLA, 0xffffffffu);
    schreib4(g, PLA_RCR, PLA, (lies4(g, PLA_RCR, PLA) & ~0x01u) | 0x02u | 0x04u | 0x08u);   /* eigene, Multicast, Broadcast */

    /* Aushandlung 10/100 neu starten (MII-Register 4 und 0) */
    ocp_schreiben(g, OCP_BASE_MII + 4 * 2, 0x05E1);
    ocp_schreiben(g, OCP_BASE_MII + 0 * 2, 0x1200);
    return !fehler;
}

int rtl8152_verbindung(struct usb_geraet* g) {
    fehler = 0;
    uint16_t s = lies2(g, PLA_PHYSTATUS, PLA);
    if (fehler) return -1;
    return (s & 0x0002) ? 1 : 0;
}

void rtl8152_nach_link(struct usb_geraet* g) {
    schreib1(g, PLA_CR, PLA, (uint8_t)(lies1(g, PLA_CR, PLA) | 0x08 | 0x04));
}

/* Empfang: je Rahmen 24 Byte Vorspann (Laenge inkl. Pruefsumme in den unteren 15 Bit), Rahmen auf 8 Byte ausgerichtet */
int rtl8152_rx_weiter(const uint8_t* b, int len, int* pos, int* start, int* laenge) {
    if (*pos < 0 || *pos + 24 > len) return 0;
    int l = (b[*pos] | (b[*pos + 1] << 8)) & 0x7fff;
    if (l < 4 || l == 0x7fff || *pos + 24 + l > len) return 0;          /* Rest des Blocks verwerfen */
    *start = *pos + 24;
    *laenge = l - 4;
    *pos += 24 + ((l + 7) & ~7);
    return 1;
}

/* Senden: 8 Byte Vorspann (Laenge, erstes und letztes Stueck), danach der Rahmen */
void rtl8152_tx_kopf(uint8_t* p, uint16_t len) {
    uint32_t k = (uint32_t)len | 0x80000000u | 0x40000000u;
    p[0] = (uint8_t)k; p[1] = (uint8_t)(k >> 8); p[2] = (uint8_t)(k >> 16); p[3] = (uint8_t)(k >> 24);
    p[4] = p[5] = p[6] = p[7] = 0;
}
