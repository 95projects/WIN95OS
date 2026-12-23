/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef USB_AX_H
#define USB_AX_H

#include <stdint.h>

/*
 * ASIX AX88772 / AX88772A / AX88772B (USB-2.0-Fast-Ethernet, herstellereigenes Protokoll) - reine Hilfsfunktionen.
 * Eigene Umsetzung der oeffentlich dokumentierten Befehlsnummern und Rahmenformate; auf echter Hardware NICHT geprueft
 * (siehe USBNET_STATUS.md). Nicht enthalten: AX88178/AX88179 (Gigabit) und AX88172.
 */

/* Herstellerbefehle (bmRequestType 0x40 schreiben / 0xC0 lesen) */
#define AX_CMD_STATMNGSTS_REG 0x09
#define AX_CMD_SET_SW_MII     0x06
#define AX_CMD_READ_MII_REG   0x07
#define AX_CMD_WRITE_MII_REG  0x08
#define AX_CMD_SET_HW_MII     0x0A
#define AX_CMD_READ_EEPROM    0x0B
#define AX_CMD_WRITE_RX_CTL   0x10
#define AX_CMD_WRITE_IPG0     0x12
#define AX_CMD_READ_NODE_ID   0x13
#define AX_CMD_WRITE_NODE_ID  0x14
#define AX_CMD_READ_PHY_ID    0x19
#define AX_CMD_READ_MEDIUM    0x1A
#define AX_CMD_WRITE_MEDIUM   0x1B
#define AX_CMD_WRITE_GPIOS    0x1F
#define AX_CMD_SW_RESET       0x20
#define AX_CMD_SW_PHY_SELECT  0x22
#define AX_CMD_QCTCTRL        0x2A

#define AX_RX_CTL_SO   0x0080   /* Empfang starten */
#define AX_RX_CTL_AB   0x0008   /* Broadcast */
#define AX_RX_CTL_AMALL 0x0002  /* alle Multicasts */
#define AX_RX_STANDARD (AX_RX_CTL_SO | AX_RX_CTL_AB | AX_RX_CTL_AMALL)

#define AX_MEDIUM_FD 0x0002
#define AX_MEDIUM_AC 0x0004
#define AX_MEDIUM_TFC 0x0020
#define AX_MEDIUM_RFC 0x0010
#define AX_MEDIUM_PS 0x0200     /* 100 MBit/s */
#define AX_MEDIUM_RE 0x0100     /* Empfang freigeben */

#define AX_SWRESET_CLEAR 0x00
#define AX_SWRESET_PRL   0x08
#define AX_SWRESET_IPRL  0x20
#define AX_SWRESET_IPPD  0x40
#define AX_PHYSEL_SSEN   0x10

#define AX_CHIP_772  0x00
#define AX_CHIP_772A 0x10
#define AX_CHIP_772B 0x20

/* 1 = bekannte Kennung (VID/PID) eines AX88772-Adapters, sonst 0 */
static inline int ax_geraet_bekannt(uint16_t vid, uint16_t pid) {
    static const uint16_t t[][2] = {
        {0x0B95, 0x7720}, {0x0B95, 0x772A}, {0x0B95, 0x772B},
        {0x1557, 0x7720}, {0x13B1, 0x0018}, {0x07D1, 0x3C05}, {0x2001, 0x3C05},
        {0x2001, 0x1A02}, {0x05AC, 0x1402}, {0x0DB0, 0xA877}, {0x17EF, 0x7203}, {0x0B95, 0x7E2B},
    };
    for (unsigned i = 0; i < sizeof t / sizeof t[0]; i++) if (t[i][0] == vid && t[i][1] == pid) return 1;
    return 0;
}

static inline uint8_t ax_chipcode(uint8_t statusbyte) { return (uint8_t)(statusbyte & 0x70); }

/* Rahmenkopf (4 Byte, little endian) fuer Senden und Empfangen: Laenge (11 Bit) und das Gegenstueck (~Laenge) in den oberen 16 Bit */
static inline uint32_t ax_kopf(uint16_t len) { return (uint32_t)len | ((uint32_t)(uint16_t)~len << 16); }
static inline int ax_kopf_laenge(uint32_t kopf) {
    uint32_t l = kopf & 0x7FF;
    if (l != ((~kopf >> 16) & 0x7FF)) return -1;
    return (int)l;
}

/* Empfangsblock in Ethernet-Rahmen zerlegen: *pos beginnt bei 0. 1 = Rahmen bei b+*start mit *rlen Byte, 0 = Ende, -1 = Fehler
 * (kaputter Kopf oder Rahmen laeuft ueber das Blockende). Rahmen sind auf gerade Adressen ausgerichtet. */
static inline int ax_rx_weiter(const uint8_t* b, int len, int* pos, int* start, int* rlen) {
    int p = *pos;
    if (p + 4 > len) return 0;
    uint32_t k = (uint32_t)b[p] | ((uint32_t)b[p + 1] << 8) | ((uint32_t)b[p + 2] << 16) | ((uint32_t)b[p + 3] << 24);
    int l = ax_kopf_laenge(k);
    if (l < 0) return -1;
    if (l == 0) return -1;
    if (p + 4 + l > len) return -1;
    *start = p + 4; *rlen = l;
    *pos = p + 4 + ((l + 1) & ~1);
    return 1;
}

/* Verbindungsart aus den Registern des Phys (MII): ergibt den Wert fuer AX_CMD_WRITE_MEDIUM. 0 = keine Verbindung. */
static inline uint16_t ax_medium_aus_phy(uint16_t bmsr, uint16_t adv, uint16_t lpa) {
    if (!(bmsr & 0x0004)) return 0;
    uint16_t gemein = (uint16_t)(adv & lpa);
    uint16_t m = AX_MEDIUM_AC | AX_MEDIUM_RE;
    if (gemein & 0x0180) m |= AX_MEDIUM_PS;                         /* 100 MBit/s moeglich */
    if (gemein & 0x0140) m |= AX_MEDIUM_FD | AX_MEDIUM_TFC | AX_MEDIUM_RFC;   /* 100 FD oder 10 FD */
    /* Einfache Regel: Duplex gilt nur, wenn die beste gemeinsame Stufe Vollduplex ist */
    uint16_t beste = (gemein & 0x0100) ? 0x0100 : (gemein & 0x0080) ? 0x0080 : (gemein & 0x0040) ? 0x0040 : 0x0020;
    m = (uint16_t)(m & ~(AX_MEDIUM_FD | AX_MEDIUM_TFC | AX_MEDIUM_RFC | AX_MEDIUM_PS));
    if (beste == 0x0100 || beste == 0x0080) m |= AX_MEDIUM_PS;
    if (beste == 0x0100 || beste == 0x0040) m |= AX_MEDIUM_FD | AX_MEDIUM_TFC | AX_MEDIUM_RFC;
    return m;
}

#endif
