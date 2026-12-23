/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "igc.h"
#include "pci.h"
#include "dma.h"
#include "vmm.h"
#include "netdev.h"
#include "timer.h"
#include "serial.h"
#include "string.h"

#define IGC_VENDOR_ID 0x8086

/* Geraete-IDs nach Linux igc_hw.h. */
static const uint16_t IGC_GERAETE[] = {
    0x15F2, 0x15F3, 0x15F8,           /* I225-LM / -V / -I          */
    0x3100, 0x3101, 0x3102,           /* I225-K / -K2 / I226-K      */
    0x5502, 0x5503,                   /* I225-LMVP / I226-LMVP      */
    0x0D9F,                           /* I225-IT                    */
    0x125B, 0x125C, 0x125D,           /* I226-LM / -V / -IT         */
    0x125F, 0x15FD,                   /* I226 / I225 mit leerem NVM */
};
#define IGC_GERAETE_ANZAHL (sizeof(IGC_GERAETE) / sizeof(IGC_GERAETE[0]))

/* Register (MMIO) */
#define R_CTRL     0x0000
#define R_STATUS   0x0008
#define R_EECD     0x0010
#define R_MDIC     0x0020
#define R_RCTL     0x0100
#define R_TCTL     0x0400
#define R_TIPG     0x0410
#define R_ICR      0x1500
#define R_IMC      0x150C
#define R_RAL0     0x5400
#define R_RAH0     0x5404
#define R_MTA      0x5200
#define R_GPRC     0x4074
#define R_GPTC     0x4080
#define R_SRRCTL0  0xC00C
#define R_RDBAL0   0xC000
#define R_RDBAH0   0xC004
#define R_RDLEN0   0xC008
#define R_RDH0     0xC010
#define R_RDT0     0xC018
#define R_RXDCTL0  0xC028
#define R_TDBAL0   0xE000
#define R_TDBAH0   0xE004
#define R_TDLEN0   0xE008
#define R_TDH0     0xE010
#define R_TDT0     0xE018
#define R_TXDCTL0  0xE028

#define CTRL_GIO_MASTER_DISABLE (1u << 2)
#define CTRL_SLU     (1u << 6)
#define CTRL_FRCSPD  (1u << 11)
#define CTRL_FRCDPX  (1u << 12)
#define CTRL_RST     (1u << 26)
#define STATUS_FD    (1u << 0)
#define STATUS_LU    (1u << 1)
#define STATUS_SPEED_100   (1u << 6)
#define STATUS_SPEED_1000  (1u << 7)
#define STATUS_SPEED_2500  (1u << 22)
#define STATUS_GIO_MASTER_ENABLE (1u << 19)
#define EECD_AUTO_RD (1u << 9)

#define RCTL_EN    (1u << 1)
#define RCTL_LPE   (1u << 5)
#define RCTL_BAM   (1u << 15)
#define RCTL_SECRC (1u << 26)
#define TCTL_EN    (1u << 1)
#define TCTL_PSP   (1u << 3)
#define TCTL_CT_SHIFT   4
#define TCTL_COLD_SHIFT 12
#define RAH_AV     (1u << 31)
#define XDCTL_QUEUE_ENABLE (1u << 25)

#define SRRCTL_BSIZEPKT_2K   2u                 /* in 1-KB-Einheiten */
#define SRRCTL_BSIZEHDR_256  (4u << 8)          /* in 64-Byte-Einheiten */
#define SRRCTL_DESC_ADV_ONEBUF (1u << 25)

#define MDIC_OP_WRITE (1u << 26)
#define MDIC_OP_READ  (2u << 26)
#define MDIC_READY    (1u << 28)
#define MDIC_ERROR    (1u << 30)

#define IGC_DESKRIPTOREN 32
#define IGC_PUFFER       2048

/* Advanced-Deskriptoren, jeweils 16 Byte */
struct igc_rx_desc {
    uint64_t pkt_addr;      /* Lesen: Paketpuffer */
    uint64_t hdr_addr;      /* Lesen: nur bei Header-Split; hier 0 */
} __attribute__((packed));
/* Rueckschreibformat (dieselben 16 Byte): Bytes 8..11 = Status/Fehler, 12..13 = Laenge */
#define RX_WB_STATUS(d) (*(volatile uint32_t*)((uint8_t*)(d) + 8))
#define RX_WB_LAENGE(d) (*(volatile uint16_t*)((uint8_t*)(d) + 12))
#define RXD_STAT_DD  0x01u
#define RXD_STAT_EOP 0x02u

struct igc_tx_desc {
    uint64_t addr;
    uint32_t cmd_type_len;
    uint32_t olinfo_status;     /* Schreiben: PAYLEN << 14; Rueckschreiben: Bit 0 = DD */
} __attribute__((packed));
#define TXD_DTYP_DATA 0x00300000u
#define TXD_DCMD_EOP  0x01000000u
#define TXD_DCMD_IFCS 0x02000000u
#define TXD_DCMD_RS   0x08000000u
#define TXD_DCMD_DEXT 0x20000000u
#define TXD_STAT_DD   0x00000001u

struct igc_karte {
    uint8_t* mmio;
    struct igc_rx_desc* rx_ring;
    uint8_t* rx_puffer[IGC_DESKRIPTOREN];
    uint16_t rx_naechster;
    struct igc_tx_desc* tx_ring;
    uint8_t* tx_puffer[IGC_DESKRIPTOREN];
    uint16_t tx_naechster;

    uint16_t dev_id;
    uint8_t  revision;
    uint8_t  master_ok;
    uint8_t  auto_rd_ok;
    uint8_t  phy_ok;
    uint16_t phy_id1, phy_id2, phy_bmsr;
    uint64_t diag_tick;
};

static struct igc_karte g_karten[NETDEV_MAX_KARTEN];
static int g_anzahl = 0;
static int g_s3_modus = 0;   /* 1 = igc_init() laeuft als Wiederherstellung nach dem Ruhezustand */

static uint32_t r32(struct igc_karte* k, uint32_t o) { return *(volatile uint32_t*)(k->mmio + o); }
static void w32(struct igc_karte* k, uint32_t o, uint32_t v) { *(volatile uint32_t*)(k->mmio + o) = v; }

static void mmio_mappen(uint64_t phys, uint64_t groesse) {
    uint64_t start = phys & ~0xFFFULL;
    uint64_t ende = (phys + groesse + 0xFFF) & ~0xFFFULL;
    for (uint64_t a = start; a < ende; a += 0x1000ULL)
        vmm_map_page(a, a, PTE_PRESENT | PTE_WRITABLE | PTE_NOCACHE | PTE_WRITETHROUGH);
}

static int ist_igc(uint16_t id) {
    for (uint32_t i = 0; i < IGC_GERAETE_ANZAHL; i++) if (IGC_GERAETE[i] == id) return 1;
    return 0;
}

/* Die PHY sitzt im Chip; Adresse 0 (Linux: phy->addr bleibt 0). */
static int mdic_lesen(struct igc_karte* k, uint8_t reg, uint16_t* wert) {
    w32(k, R_MDIC, ((uint32_t)reg << 16) | (0u << 21) | MDIC_OP_READ);
    for (int t = 0; t < 100; t++) {
        uint32_t v = r32(k, R_MDIC);
        if (v & MDIC_READY) {
            if (v & MDIC_ERROR) return 0;
            *wert = (uint16_t)v;
            return 1;
        }
        timer_busy_delay_ms(1);
    }
    return 0;
}
static int mdic_schreiben(struct igc_karte* k, uint8_t reg, uint16_t wert) {
    w32(k, R_MDIC, (uint32_t)wert | ((uint32_t)reg << 16) | (0u << 21) | MDIC_OP_WRITE);
    for (int t = 0; t < 100; t++) {
        uint32_t v = r32(k, R_MDIC);
        if (v & MDIC_READY) return !(v & MDIC_ERROR);
        timer_busy_delay_ms(1);
    }
    return 0;
}

static int igc_send(struct netdev* dev, const void* data, uint16_t len) {
    struct igc_karte* k = (struct igc_karte*)dev->priv;
    if (len > IGC_PUFFER) return 0;

    uint16_t slot = k->tx_naechster;
    struct igc_tx_desc* d = &k->tx_ring[slot];

    uint64_t start = timer_get_ticks();
    while (!(((volatile struct igc_tx_desc*)d)->olinfo_status & TXD_STAT_DD)) {
        if (timer_get_ticks() - start > 50) {
            serial_debug_print("[igc] TX-Deskriptor blieb belegt, Rahmen verworfen.\n");
            return 0;
        }
    }

    memcpy(k->tx_puffer[slot], data, len);
    d->addr = dma_phys(k->tx_puffer[slot]);
    d->olinfo_status = (uint32_t)len << 14;     /* DD loeschen, PAYLEN setzen */
    d->cmd_type_len = TXD_DTYP_DATA | TXD_DCMD_DEXT | TXD_DCMD_EOP | TXD_DCMD_IFCS | TXD_DCMD_RS | len;

    k->tx_naechster = (uint16_t)((slot + 1) % IGC_DESKRIPTOREN);
    w32(k, R_TDT0, k->tx_naechster);
    return 1;
}

static void igc_phy_auffrischen(struct igc_karte* k) {
    if (!k->phy_ok) return;
    uint64_t jetzt = timer_get_ticks();
    if (jetzt - k->diag_tick < 100) return;
    k->diag_tick = jetzt;
    uint16_t v = 0;
    mdic_lesen(k, 1, &v);                       /* BMSR ist "latched" -- zweimal lesen */
    if (mdic_lesen(k, 1, &v)) k->phy_bmsr = v;
}

static void igc_poll(struct netdev* dev) {
    struct igc_karte* k = (struct igc_karte*)dev->priv;
    dev->verbunden = (r32(k, R_STATUS) & STATUS_LU) != 0;
    igc_phy_auffrischen(k);

    while (1) {
        struct igc_rx_desc* d = &k->rx_ring[k->rx_naechster];
        uint32_t st = RX_WB_STATUS(d);
        if (!(st & RXD_STAT_DD)) break;

        if (st & RXD_STAT_EOP) {
            netdev_empfangen(dev, k->rx_puffer[k->rx_naechster], RX_WB_LAENGE(d));
        }
        /* Der Rueckschreibvorgang hat die Pufferadresse ueberschrieben -- neu setzen. */
        d->pkt_addr = dma_phys(k->rx_puffer[k->rx_naechster]);
        d->hdr_addr = 0;
        w32(k, R_RDT0, k->rx_naechster);
        k->rx_naechster = (uint16_t)((k->rx_naechster + 1) % IGC_DESKRIPTOREN);
    }
}

/* Reset wie igc_reset_hw_base(). */
static void igc_zuruecksetzen(struct igc_karte* k) {
    w32(k, R_CTRL, r32(k, R_CTRL) | CTRL_GIO_MASTER_DISABLE);
    k->master_ok = 0;
    for (int t = 0; t < 100; t++) {
        if (!(r32(k, R_STATUS) & STATUS_GIO_MASTER_ENABLE)) { k->master_ok = 1; break; }
        timer_busy_delay_ms(2);
    }
    w32(k, R_IMC, 0xFFFFFFFFu);
    w32(k, R_RCTL, 0);
    w32(k, R_TCTL, TCTL_PSP);
    (void)r32(k, R_STATUS);
    timer_busy_delay_ms(15);

    w32(k, R_CTRL, r32(k, R_CTRL) | CTRL_RST);
    timer_busy_delay_ms(20);
    k->auto_rd_ok = 0;
    for (int t = 0; t < 500; t++) {             /* Linux: AUTO_READ_DONE_TIMEOUT */
        if (r32(k, R_EECD) & EECD_AUTO_RD) { k->auto_rd_ok = 1; break; }
        timer_busy_delay_ms(1);
    }
    w32(k, R_IMC, 0xFFFFFFFFu);
    (void)r32(k, R_ICR);
}

/* Neustart durch die Netzdiagnose (eth.c): derselbe Weg wie nach dem Ruhezustand. */
static void igc_neu_starten(struct netdev* d) { (void)d; igc_s3_wecken(); }

int igc_init(void) {
    int gefunden = 0;
    int i = 0;
    while (1) {
        struct pci_device* dev = 0;
        for (; i < pci_geraete_anzahl(); i++) {
            struct pci_device* c = pci_geraet_get(i);
            if (c->vendor_id == IGC_VENDOR_ID && ist_igc(c->device_id)) {
                dev = c; pci_beanspruchen(c);
                break;
            }
        }
        if (!dev) break;
        i++;

        if (g_anzahl >= NETDEV_MAX_KARTEN) break;

        uint64_t mmio_phys = pci_bar_mmio_adresse(dev, 0);
        if (mmio_phys == 0) { serial_debug_print("[igc] BAR0 ungueltig, Karte uebersprungen.\n"); continue; }

        pci_bus_mastering_aktivieren(dev);
        {
            uint16_t cmd = pci_read16(dev->bus, dev->device, dev->function, 0x04);
            pci_write16(dev->bus, dev->device, dev->function, 0x04, (uint16_t)(cmd | 0x0006));
        }

        struct igc_karte* k = &g_karten[g_anzahl];
        if (!g_s3_modus) memset(k, 0, sizeof(*k));
        k->dev_id = dev->device_id;
        k->revision = dev->revision;
        k->mmio = (uint8_t*)(uintptr_t)mmio_phys;
        mmio_mappen(mmio_phys, 0x20000);

        igc_zuruecksetzen(k);

        for (int m = 0; m < 128; m++) w32(k, R_MTA + (uint32_t)m * 4, 0);

        /* RX-Ring */
        if (!k->rx_ring) k->rx_ring = (struct igc_rx_desc*)dma_alloc(sizeof(struct igc_rx_desc) * IGC_DESKRIPTOREN, 128);
        if (!k->rx_ring) { serial_debug_print("[igc] DMA fuer RX-Ring fehlgeschlagen.\n"); continue; }
        memset(k->rx_ring, 0, sizeof(struct igc_rx_desc) * IGC_DESKRIPTOREN);
        int ok = 1;
        for (int r = 0; r < IGC_DESKRIPTOREN; r++) {
            if (!k->rx_puffer[r]) k->rx_puffer[r] = (uint8_t*)dma_alloc(IGC_PUFFER, 16);
            if (!k->rx_puffer[r]) { ok = 0; break; }
            k->rx_ring[r].pkt_addr = dma_phys(k->rx_puffer[r]);
        }
        if (!ok) { serial_debug_print("[igc] DMA fuer RX-Puffer fehlgeschlagen.\n"); continue; }

        /* TX-Ring */
        if (!k->tx_ring) k->tx_ring = (struct igc_tx_desc*)dma_alloc(sizeof(struct igc_tx_desc) * IGC_DESKRIPTOREN, 128);
        if (!k->tx_ring) { serial_debug_print("[igc] DMA fuer TX-Ring fehlgeschlagen.\n"); continue; }
        memset(k->tx_ring, 0, sizeof(struct igc_tx_desc) * IGC_DESKRIPTOREN);
        for (int t = 0; t < IGC_DESKRIPTOREN; t++) {
            if (!k->tx_puffer[t]) k->tx_puffer[t] = (uint8_t*)dma_alloc(IGC_PUFFER, 16);
            if (!k->tx_puffer[t]) { ok = 0; break; }
            k->tx_ring[t].olinfo_status = TXD_STAT_DD;   /* alle Slots frei */
        }
        if (!ok) { serial_debug_print("[igc] DMA fuer TX-Puffer fehlgeschlagen.\n"); continue; }

        /* Empfang einrichten (igc_configure_rx_ring + igc_setup_rctl) */
        w32(k, R_RXDCTL0, 0);
        uint64_t rp = dma_phys(k->rx_ring);
        w32(k, R_RDBAL0, (uint32_t)(rp & 0xFFFFFFFFu));
        w32(k, R_RDBAH0, (uint32_t)(rp >> 32));
        w32(k, R_RDLEN0, sizeof(struct igc_rx_desc) * IGC_DESKRIPTOREN);
        w32(k, R_RDH0, 0);
        w32(k, R_RDT0, 0);
        w32(k, R_SRRCTL0, SRRCTL_BSIZEPKT_2K | SRRCTL_BSIZEHDR_256 | SRRCTL_DESC_ADV_ONEBUF);
        w32(k, R_RXDCTL0, 8u | (8u << 8) | (1u << 16) | XDCTL_QUEUE_ENABLE);   /* PTHRESH 8, HTHRESH 8, WTHRESH 1 (Linux: 4; hier Polling -> jeder Rueckschreibvorgang sofort) */
        for (int w = 0; w < 100 && !(r32(k, R_RXDCTL0) & XDCTL_QUEUE_ENABLE); w++) timer_busy_delay_ms(1);
        w32(k, R_RCTL, RCTL_EN | RCTL_BAM | RCTL_SECRC | RCTL_LPE);
        w32(k, R_RDT0, IGC_DESKRIPTOREN - 1);
        k->rx_naechster = 0;

        /* Senden einrichten (igc_configure_tx_ring) */
        w32(k, R_TXDCTL0, 0);
        (void)r32(k, R_STATUS);
        uint64_t tp = dma_phys(k->tx_ring);
        w32(k, R_TDLEN0, sizeof(struct igc_tx_desc) * IGC_DESKRIPTOREN);
        w32(k, R_TDBAL0, (uint32_t)(tp & 0xFFFFFFFFu));
        w32(k, R_TDBAH0, (uint32_t)(tp >> 32));
        w32(k, R_TDH0, 0);
        w32(k, R_TDT0, 0);
        k->tx_naechster = 0;
        w32(k, R_TXDCTL0, 8u | (1u << 8) | (1u << 16) | XDCTL_QUEUE_ENABLE);     /* PTHRESH 8, HTHRESH 1, WTHRESH 1 (Linux: 16; hier jeden Rueckschreibvorgang sofort) */
        w32(k, R_TCTL, TCTL_EN | TCTL_PSP | (0x0Fu << TCTL_CT_SHIFT) | (0x40u << TCTL_COLD_SHIFT) | (1u << 24));

        /* Link: Auto-Negotiation der eingebauten PHY, kein erzwungener Modus */
        {
            uint32_t c = r32(k, R_CTRL);
            c |= CTRL_SLU;
            c &= ~(CTRL_FRCSPD | CTRL_FRCDPX);
            w32(k, R_CTRL, c);
            uint16_t a = 0, b = 0;
            if (mdic_lesen(k, 2, &a) && mdic_lesen(k, 3, &b) && a != 0xFFFF) {
                k->phy_ok = 1; k->phy_id1 = a; k->phy_id2 = b;
                uint16_t bmcr = 0;
                if (mdic_lesen(k, 0, &bmcr)) {
                    bmcr &= (uint16_t)~((1u << 11) | (1u << 10));    /* Power-down / Isolate aus */
                    bmcr |= (uint16_t)((1u << 12) | (1u << 9));      /* Autoneg an + neu starten */
                    mdic_schreiben(k, 0, bmcr);
                }
            }
        }

        /* MAC-Adresse: nach dem Reset aus dem NVM in RAL0/RAH0 geladen */
        uint32_t ral = r32(k, R_RAL0), rah = r32(k, R_RAH0);
        uint8_t mac[6];
        if (rah & RAH_AV) {
            mac[0] = (uint8_t)ral; mac[1] = (uint8_t)(ral >> 8);
            mac[2] = (uint8_t)(ral >> 16); mac[3] = (uint8_t)(ral >> 24);
            mac[4] = (uint8_t)rah; mac[5] = (uint8_t)(rah >> 8);
        } else {
            serial_debug_print("[igc] Keine gueltige MAC in RAL0/RAH0, verwende Ersatzadresse.\n");
            mac[0] = 0x02; mac[1] = 0; mac[2] = 0; mac[3] = 0x22; mac[4] = 0x25;
            mac[5] = (uint8_t)(0xA0 + g_anzahl);
            w32(k, R_RAL0, (uint32_t)mac[0] | ((uint32_t)mac[1] << 8) | ((uint32_t)mac[2] << 16) | ((uint32_t)mac[3] << 24));
            w32(k, R_RAH0, (uint32_t)mac[4] | ((uint32_t)mac[5] << 8) | RAH_AV);
        }

        char name[16];
        name[0] = 'e'; name[1] = 't'; name[2] = 'h'; name[3] = (char)('0' + netdev_anzahl()); name[4] = 0;

        if (g_s3_modus) { g_anzahl++; gefunden++; continue; }
        struct netdev* nd = netdev_registrieren(name, mac);
        if (!nd) break;
        nd->send = igc_send;
        nd->poll = igc_poll;
        nd->neu_starten = igc_neu_starten;
        nd->priv = k;

        serial_debug_print("[igc] Karte initialisiert.\n");
        g_anzahl++;
        gefunden++;
    }
    return gefunden;
}

void igc_s3_wecken(void) {
    int vorher = g_anzahl;
    g_anzahl = 0; g_s3_modus = 1;
    igc_init();
    g_s3_modus = 0; g_anzahl = vorher;
}

/* ---- Diagnose (Netzwerk-Dialog, "Details >>") ----------------------- */
static int hex_an(char* b, int p, uint32_t v, int stellen, int max) {
    static const char h[] = "0123456789ABCDEF";
    for (int i = stellen - 1; i >= 0 && p < max - 1; i--) b[p++] = h[(v >> (i * 4)) & 0xF];
    b[p] = 0;
    return p;
}
static int txt_an(char* b, int p, const char* t, int max) {
    while (*t && p < max - 1) b[p++] = *t++;
    b[p] = 0;
    return p;
}

int igc_diagnose_zeile(int n, char* buf, int max) {
    if (g_anzahl == 0 || n < 0 || n > 2) return 0;
    struct igc_karte* k = &g_karten[0];
    int p = 0;
    buf[0] = 0;
    switch (n) {
    case 0: {
        uint32_t st = r32(k, R_STATUS);
        p = txt_an(buf, p, "I225/I226 8086:", max);
        p = hex_an(buf, p, k->dev_id, 4, max);
        p = txt_an(buf, p, " r", max);
        p = hex_an(buf, p, k->revision, 2, max);
        p = txt_an(buf, p, " ST=", max);
        p = hex_an(buf, p, st, 8, max);
        if (!(st & STATUS_LU)) p = txt_an(buf, p, " kein Link", max);
        else {
            p = txt_an(buf, p, (st & STATUS_SPEED_2500) ? " 2.5G" : (st & STATUS_SPEED_1000) ? " 1G"
                               : (st & STATUS_SPEED_100) ? " 100M" : " 10M", max);
            p = txt_an(buf, p, (st & STATUS_FD) ? "/FD" : "/HD", max);
        }
        break;
    }
    case 1:
        p = txt_an(buf, p, k->phy_ok ? "PHY id=" : "PHY FEHLT id=", max);
        p = hex_an(buf, p, k->phy_id1, 4, max);
        p = txt_an(buf, p, ".", max);
        p = hex_an(buf, p, k->phy_id2, 4, max);
        p = txt_an(buf, p, " BS=", max);
        p = hex_an(buf, p, k->phy_bmsr, 4, max);
        p = txt_an(buf, p, k->master_ok ? " M1" : " M0", max);
        p = txt_an(buf, p, k->auto_rd_ok ? " A1" : " A0", max);
        break;
    case 2:
        p = txt_an(buf, p, "RX=", max);
        p = hex_an(buf, p, r32(k, R_GPRC), 8, max);
        p = txt_an(buf, p, " TX=", max);
        p = hex_an(buf, p, r32(k, R_GPTC), 8, max);
        break;
    }
    (void)p;
    return 1;
}
