/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "e1000.h"
#include "pci.h"
#include "dma.h"
#include "vmm.h"
#include "netdev.h"
#include "timer.h"
#include "serial.h"
#include "string.h"

#define E1000_VENDOR_ID 0x8086

/* Klassische, Legacy-Deskriptor-kompatible e1000-Chips (siehe e1000.h
 * fuer die Begruendung, warum neuere Chips bewusst ausgeschlossen
 * bleiben). 0x100E ist QEMUs "-device e1000"-Standard. Liste erhebt
 * keinen Anspruch auf Vollstaendigkeit — nur die verbreitetsten,
 * oeffentlich gut dokumentierten Chips. */
static const uint16_t E1000_BEKANNTE_GERAETE[] = {
    0x100E,   /* 82540EM — QEMU-Standard */
    0x100F,   /* 82545EM */
    0x1004,   /* 82543GC */
    0x1019,   /* 82547GI */
    0x101E,   /* 82540EP */
};
#define E1000_BEKANNTE_GERAETE_ANZAHL (sizeof(E1000_BEKANNTE_GERAETE) / sizeof(E1000_BEKANNTE_GERAETE[0]))

/* Intel I219 (PCH-integriert, "e1000e"-Familie ab Skylake/SPT). Gleiche
 * MAC-Registerwelt und Legacy-Deskriptoren wie die klassischen Chips,
 * aber anderer Reset-/PHY-Weg (siehe i219_*-Funktionen unten). IDs nach
 * Linux-e1000e (hw.h) — nicht jede davon ist hier schon auf echter
 * Hardware gesehen worden. */
static const uint16_t E1000_I219_GERAETE[] = {
    0x156F, 0x1570,                          /* I219-LM / -V   (SPT)  */
    0x15B7, 0x15B8, 0x15B9,                  /* LM2 / V2 / LM3        */
    0x15BB, 0x15BC, 0x15BD, 0x15BE,          /* LM7 / V7 / LM6 / V6   */
    0x15D6, 0x15D7, 0x15D8,                  /* V5 / LM4 / V4         */
    0x15DF, 0x15E0, 0x15E1, 0x15E2, 0x15E3,  /* LM8 / V8 / LM9 / V9 / LM5 */
    0x0D4C, 0x0D4D, 0x0D4E, 0x0D4F,          /* CMP: LM11 / V11 / LM10 / V10 */
    0x0D53, 0x0D55,                          /* CMP: LM12 / V12       */
    0x15F4, 0x15F5, 0x15F9, 0x15FA,          /* TGP: LM15 / V15 / LM14 / V14 */
    0x15FB, 0x15FC,                          /* TGP: LM13 / V13       */
    0x1A1C, 0x1A1D, 0x1A1E, 0x1A1F,          /* ADP: LM17 / V17 / LM16 / V16 */
    0x0DC5, 0x0DC6, 0x0DC7, 0x0DC8,          /* RPL: LM23 / V23 / LM22 / V22 */
    0x550A, 0x550B, 0x550C, 0x550D,          /* MTP/ADP: LM18 / V18 / LM19 / V19 */
    0x550E, 0x550F, 0x5510, 0x5511,          /* LNP: LM20 / V20 / LM21 / V21 */
    0x57A0,                                  /* ARL: LM24             */
};
#define E1000_I219_ANZAHL (sizeof(E1000_I219_GERAETE) / sizeof(E1000_I219_GERAETE[0]))

/* Register-Offsets (MMIO, 32-Bit-Zugriffe) — Intel-Softwareentwicklerhandbuch
 * fuer die 8254x-Familie, deckungsgleich mit dem viel zitierten
 * OSDev-Wiki-Artikel. */
#define REG_CTRL   0x0000
#define REG_STATUS 0x0008
#define REG_RCTL   0x0100
#define REG_TCTL   0x0400
#define REG_TIPG   0x0410
#define REG_EECD   0x0010
#define REG_CTRL_EXT 0x0018
#define REG_MDIC   0x0020
#define REG_FEXTNVM3 0x003C
#define REG_ICR    0x00C0
#define REG_IMC    0x00D8
#define REG_EXTCNF_CTRL 0x0F00
#define REG_FWSM   0x5B54
#define REG_H2ME   0x5B50
#define FWSM_FW_VALID      0x00008000u
#define FWSM_ULP_CFG_DONE  0x00000400u
#define H2ME_ULP           0x00000800u
#define H2ME_ENFORCE       0x00001000u
#define REG_GPRC   0x4074
#define REG_GPTC   0x4080
#define REG_RXDCTL 0x2828
#define REG_TXDCTL 0x3828
#define REG_TARC0  0x3840
#define REG_RDBAL  0x2800
#define REG_RDBAH  0x2804
#define REG_RDLEN  0x2808
#define REG_RDH    0x2810
#define REG_RDT    0x2818
#define REG_TDBAL  0x3800
#define REG_TDBAH  0x3804
#define REG_TDLEN  0x3808
#define REG_TDH    0x3810
#define REG_TDT    0x3818
#define REG_RAL0   0x5400
#define REG_RAH0   0x5404
#define REG_MTA    0x5200   /* 128 DWORDs, alle auf 0 — kein Multicast-Filter noetig */

#define CTRL_RST (1u << 26)
#define CTRL_FRCSPD (1u << 11)
#define CTRL_FRCDPX (1u << 12)
#define CTRL_LANPHYPC_OVERRIDE (1u << 16)
#define CTRL_LANPHYPC_VALUE    (1u << 17)
#define CTRL_EXT_LPCD (1u << 14)
#define EXTCNF_SWFLAG   (1u << 5)
#define EXTCNF_GATE_PHY (1u << 7)
#define FEXTNVM3_PHYCFG_MASK  0x0C000000u
#define FEXTNVM3_PHYCFG_50MS  0x08000000u
#define XDCTL_QUEUE_ENABLE (1u << 25)
#define MDIC_READ  (2u << 26)
#define MDIC_WRITE (1u << 26)
#define MDIC_READY (1u << 28)
#define MDIC_ERROR (1u << 30)
#define CTRL_SLU (1u << 6)    /* Set Link Up */
#define CTRL_ASDE (1u << 5)   /* Auto-Speed Detection */

#define RCTL_EN     (1u << 1)
#define RCTL_LPE    (1u << 5)   /* Long Packet Enable — fuer Standard-Ethernet nicht noetig, aber harmlos */
#define RCTL_BAM    (1u << 15)  /* Broadcast Accept */
#define RCTL_SECRC  (1u << 26)  /* Ethernet-CRC von der Hardware entfernen lassen, wie beim RTL8139-Pfad (siehe rtl8139.c) */

#define TCTL_EN   (1u << 1)
#define TCTL_PSP  (1u << 3)
#define TCTL_CT_SHIFT   4
#define TCTL_COLD_SHIFT 12

#define RAH_AV (1u << 31)   /* Address Valid */
#define STATUS_LU (1u << 1)   /* Link Up — fuer das Taskleisten-Netzwerksymbol, siehe wm.c */

#define E1000_RX_DESKRIPTOREN 32
#define E1000_TX_DESKRIPTOREN 32
#define E1000_RX_PUFFERGROESSE 2048

struct e1000_rx_desc {
    uint64_t addr;
    uint16_t laenge;
    uint16_t pruefsumme;
    uint8_t  status;
    uint8_t  fehler;
    uint16_t sonder;
} __attribute__((packed));

#define RXD_STATUS_DD  (1u << 0)   /* Descriptor Done */
#define RXD_STATUS_EOP (1u << 1)   /* End Of Packet */

struct e1000_tx_desc {
    uint64_t addr;
    uint16_t laenge;
    uint8_t  cso;
    uint8_t  cmd;
    uint8_t  status;
    uint8_t  css;
    uint16_t sonder;
} __attribute__((packed));

#define TXD_CMD_EOP  (1u << 0)
#define TXD_CMD_IFCS (1u << 1)   /* Insert FCS/CRC */
#define TXD_CMD_RS   (1u << 3)   /* Report Status — sonst bleibt status.DD immer 0 */
#define TXD_STATUS_DD (1u << 0)

struct e1000_karte {
    uint8_t* mmio_basis;

    struct e1000_rx_desc* rx_ring;   /* DMA-Speicher, siehe dma.c */
    uint8_t* rx_puffer[E1000_RX_DESKRIPTOREN];
    uint16_t rx_naechster;

    struct e1000_tx_desc* tx_ring;
    uint8_t* tx_puffer[E1000_TX_DESKRIPTOREN];
    uint16_t tx_naechster;

    /* I219-Zustand/Diagnose (fuer die Anzeige im Netzwerk-Dialog) */
    uint8_t  i219;
    uint8_t  revision;
    uint16_t dev_id;
    uint8_t  phy_adr;
    uint8_t  phy_ok;
    uint16_t phy_id1, phy_id2, phy_bmsr;
    uint8_t  lanphypc_getoggelt;
    uint8_t  swflag_ok;
    uint8_t  reset_fertig;
    uint8_t  ulp_me;        /* 1 = ME wurde gebeten, ULP zu beenden */
    uint8_t  ulp_haengt;    /* 1 = ME meldete ULP_CFG_DONE nicht zurueck */
    uint64_t diag_tick;
};

static struct e1000_karte g_karten[NETDEV_MAX_KARTEN];
static int g_karten_anzahl = 0;
static int g_s3_modus = 0;   /* 1 = e1000_init() laeuft als Wiederherstellung nach dem Ruhezustand */

static uint32_t reg_r32(struct e1000_karte* k, uint32_t offset) {
    return *(volatile uint32_t*)(k->mmio_basis + offset);
}
static void reg_w32(struct e1000_karte* k, uint32_t offset, uint32_t wert) {
    *(volatile uint32_t*)(k->mmio_basis + offset) = wert;
}

/* Gleiches Muster wie ahci.c/nvme.c/xhci.c — bewusst dupliziert statt
 * geteilt, siehe deren Kommentare zur Begruendung (passt zum
 * bisherigen Projektstil). */
static void mmio_bereich_mappen(uint64_t phys_basis, uint64_t groesse) {
    uint64_t start = phys_basis & ~0xFFFULL;
    uint64_t ende = (phys_basis + groesse + 0xFFF) & ~0xFFFULL;
    for (uint64_t addr = start; addr < ende; addr += 0x1000ULL) {
        vmm_map_page(addr, addr, PTE_PRESENT | PTE_WRITABLE | PTE_NOCACHE | PTE_WRITETHROUGH);
    }
}

static int ist_bekanntes_geraet(uint16_t device_id) {
    for (uint32_t i = 0; i < E1000_BEKANNTE_GERAETE_ANZAHL; i++) {
        if (E1000_BEKANNTE_GERAETE[i] == device_id) return 1;
    }
    return 0;
}

static int ist_i219(uint16_t device_id) {
    for (uint32_t i = 0; i < E1000_I219_ANZAHL; i++) {
        if (E1000_I219_GERAETE[i] == device_id) return 1;
    }
    return 0;
}

/* ---- I219-spezifisch -------------------------------------------------
 * Die PHY wird bei PCH-Chips ueber das MAC-MDIC-Register erreicht und
 * gleichzeitig von der Management Engine (ME) benutzt; der Zugriff ist
 * deshalb durch das SWFLAG-Semaphor in EXTCNF_CTRL zu schuetzen. */
static int i219_swflag_nehmen(struct e1000_karte* k, int warte_ms) {
    for (int t = 0; t <= warte_ms; t++) {
        if (!(reg_r32(k, REG_EXTCNF_CTRL) & EXTCNF_SWFLAG)) break;
        if (t == warte_ms) return 0;
        timer_busy_delay_ms(1);
    }
    reg_w32(k, REG_EXTCNF_CTRL, reg_r32(k, REG_EXTCNF_CTRL) | EXTCNF_SWFLAG);
    for (int t = 0; t <= warte_ms; t++) {
        if (reg_r32(k, REG_EXTCNF_CTRL) & EXTCNF_SWFLAG) return 1;
        timer_busy_delay_ms(1);
    }
    reg_w32(k, REG_EXTCNF_CTRL, reg_r32(k, REG_EXTCNF_CTRL) & ~EXTCNF_SWFLAG);
    return 0;
}
static void i219_swflag_geben(struct e1000_karte* k) {
    reg_w32(k, REG_EXTCNF_CTRL, reg_r32(k, REG_EXTCNF_CTRL) & ~EXTCNF_SWFLAG);
}

static int mdic_lesen(struct e1000_karte* k, uint8_t phy, uint8_t reg, uint16_t* wert) {
    reg_w32(k, REG_MDIC, ((uint32_t)reg << 16) | ((uint32_t)phy << 21) | MDIC_READ);
    for (int t = 0; t < 100; t++) {
        uint32_t v = reg_r32(k, REG_MDIC);
        if (v & MDIC_READY) {
            if (v & MDIC_ERROR) return 0;
            *wert = (uint16_t)v;
            return 1;
        }
        timer_busy_delay_ms(1);
    }
    return 0;
}
static int mdic_schreiben(struct e1000_karte* k, uint8_t phy, uint8_t reg, uint16_t wert) {
    reg_w32(k, REG_MDIC, (uint32_t)wert | ((uint32_t)reg << 16) | ((uint32_t)phy << 21) | MDIC_WRITE);
    for (int t = 0; t < 100; t++) {
        uint32_t v = reg_r32(k, REG_MDIC);
        if (v & MDIC_READY) return !(v & MDIC_ERROR);
        timer_busy_delay_ms(1);
    }
    return 0;
}

/* PHY-ID lesen (Semaphor muss gehalten werden); probiert Adresse 1, dann 0..3. */
static int i219_phy_suchen(struct e1000_karte* k) {
    static const uint8_t adr[] = { 1, 2, 0, 3 };
    for (int i = 0; i < 4; i++) {
        uint16_t a = 0, b = 0;
        if (mdic_lesen(k, adr[i], 2, &a) && mdic_lesen(k, adr[i], 3, &b)
            && a != 0 && a != 0xFFFF && !(a == 0 && b == 0)) {
            k->phy_adr = adr[i]; k->phy_id1 = a; k->phy_id2 = b;
            return 1;
        }
    }
    return 0;
}

/* LANPHYPC-Toggle (Linux: e1000_toggle_lanphypc_pch_lpt) — schaltet die
 * PHY-Stromversorgung, damit sie vom SMBus-Modus (ME) in den MDIO-Modus
 * wechselt, wenn sie sonst nicht ansprechbar ist. */
static void i219_lanphypc_toggle(struct e1000_karte* k) {
    uint32_t m = reg_r32(k, REG_FEXTNVM3);
    m = (m & ~FEXTNVM3_PHYCFG_MASK) | FEXTNVM3_PHYCFG_50MS;
    reg_w32(k, REG_FEXTNVM3, m);
    reg_w32(k, REG_EXTCNF_CTRL, reg_r32(k, REG_EXTCNF_CTRL) | EXTCNF_GATE_PHY);

    uint32_t c = reg_r32(k, REG_CTRL);
    c |= CTRL_LANPHYPC_OVERRIDE;
    c &= ~CTRL_LANPHYPC_VALUE;
    reg_w32(k, REG_CTRL, c);
    (void)reg_r32(k, REG_STATUS);
    timer_busy_delay_ms(1);
    reg_w32(k, REG_CTRL, c & ~CTRL_LANPHYPC_OVERRIDE);
    (void)reg_r32(k, REG_STATUS);

    for (int t = 0; t < 25; t++) {
        timer_busy_delay_ms(5);
        if (reg_r32(k, REG_CTRL_EXT) & CTRL_EXT_LPCD) break;
    }
    timer_busy_delay_ms(30);
    reg_w32(k, REG_EXTCNF_CTRL, reg_r32(k, REG_EXTCNF_CTRL) & ~EXTCNF_GATE_PHY);
    k->lanphypc_getoggelt = 1;
}

/* Ultra-Low-Power beenden (Linux: e1000_disable_ulp_lpt_lp, ME-Zweig).
 * Neuere PCH-Chips (ab Skylake) schalten die PHY im Ruhezustand ueber die
 * ME in ULP; ist der Rechner so gestartet, antwortet die PHY erst nach
 * dem Beenden. Ohne gueltige ME-Firmware (FWSM.FW_VALID=0) wuerde die
 * PHY-seitige SMBus-Abfolge noetig -- die ist hier nicht umgesetzt. */
static void i219_ulp_beenden(struct e1000_karte* k) {
    if (!(reg_r32(k, REG_FWSM) & FWSM_FW_VALID)) return;
    uint32_t h = reg_r32(k, REG_H2ME);
    h &= ~H2ME_ULP;
    h |= H2ME_ENFORCE;
    reg_w32(k, REG_H2ME, h);
    k->ulp_me = 1;
    int t = 0;
    while (reg_r32(k, REG_FWSM) & FWSM_ULP_CFG_DONE) {
        if (t++ >= 250) { k->ulp_haengt = 1; break; }
        timer_busy_delay_ms(10);
    }
    reg_w32(k, REG_H2ME, reg_r32(k, REG_H2ME) & ~H2ME_ENFORCE);
}

/* Reset + PHY hochfahren. Gibt 1 zurueck, wenn die PHY ansprechbar ist. */
static int i219_hochfahren(struct e1000_karte* k) {
    i219_ulp_beenden(k);
    reg_w32(k, REG_IMC, 0xFFFFFFFFu);
    reg_w32(k, REG_RCTL, 0);
    reg_w32(k, REG_TCTL, TCTL_PSP);
    (void)reg_r32(k, REG_STATUS);
    timer_busy_delay_ms(10);

    /* MAC-Reset, bewusst OHNE PHY_RST (ME-verwaltete PHY). */
    k->swflag_ok = (uint8_t)i219_swflag_nehmen(k, 200);
    reg_w32(k, REG_CTRL, reg_r32(k, REG_CTRL) | CTRL_RST);
    timer_busy_delay_ms(20);
    i219_swflag_geben(k);

    for (int t = 0; t < 100; t++) {   /* EEPROM-Autoread fertig (EECD Bit 9) */
        if (reg_r32(k, REG_EECD) & (1u << 9)) { k->reset_fertig = 1; break; }
        timer_busy_delay_ms(1);
    }
    reg_w32(k, REG_IMC, 0xFFFFFFFFu);
    (void)reg_r32(k, REG_ICR);

    /* PHY ansprechbar? Sonst LANPHYPC-Toggle und nochmal. */
    int ok = 0;
    for (int versuch = 0; versuch < 2 && !ok; versuch++) {
        if (i219_swflag_nehmen(k, 200)) {
            ok = i219_phy_suchen(k);
            i219_swflag_geben(k);
        }
        if (!ok && versuch == 0) i219_lanphypc_toggle(k);
    }
    k->phy_ok = (uint8_t)ok;

    /* Link: SLU + Auto-Speed, keine erzwungene Geschwindigkeit */
    uint32_t c = reg_r32(k, REG_CTRL);
    c |= CTRL_SLU | CTRL_ASDE;
    c &= ~(CTRL_FRCSPD | CTRL_FRCDPX);
    reg_w32(k, REG_CTRL, c);

    if (ok && i219_swflag_nehmen(k, 200)) {
        uint16_t bmcr = 0;
        if (mdic_lesen(k, k->phy_adr, 0, &bmcr)) {
            bmcr &= (uint16_t)~((1u << 11) | (1u << 10));   /* Power-down / Isolate aus */
            bmcr |= (uint16_t)((1u << 12) | (1u << 9));     /* Autoneg an + neu starten */
            mdic_schreiben(k, k->phy_adr, 0, bmcr);
        }
        i219_swflag_geben(k);
    }
    return ok;
}

static void i219_bmsr_auffrischen(struct e1000_karte* k) {
    if (!k->phy_ok) return;
    uint64_t jetzt = timer_get_ticks();
    if (jetzt - k->diag_tick < 100) return;   /* ca. 1x pro Sekunde */
    k->diag_tick = jetzt;
    if (!i219_swflag_nehmen(k, 0)) return;    /* ME hat die PHY gerade — spaeter */
    uint16_t v = 0;
    mdic_lesen(k, k->phy_adr, 1, &v);         /* BMSR ist "latched" — zweimal lesen */
    if (mdic_lesen(k, k->phy_adr, 1, &v)) k->phy_bmsr = v;
    i219_swflag_geben(k);
}

static int e1000_send(struct netdev* dev, const void* data, uint16_t len) {
    struct e1000_karte* k = (struct e1000_karte*)dev->priv;
    if (len > E1000_RX_PUFFERGROESSE) {
        serial_debug_print("[e1000] Rahmen groesser als Sendepuffer, verworfen.\n");
        return 0;
    }

    uint16_t slot = k->tx_naechster;
    struct e1000_tx_desc* d = &k->tx_ring[slot];

    /* Warten, bis die Hardware den Slot per DD-Bit freigegeben hat —
     * gleiches Prinzip wie TSD_OWN bei RTL8139, nur umgekehrte
     * Polaritaet (hier heisst "fertig" DD=1, nicht OWN=0). */
    uint64_t start = timer_get_ticks();
    while (!(d->status & TXD_STATUS_DD)) {
        if (timer_get_ticks() - start > 50) {   /* 500ms, wie beim RTL8139-Pfad */
            serial_debug_print("[e1000] TX-Deskriptor blieb belegt, Rahmen verworfen.\n");
            return 0;
        }
    }

    memcpy(k->tx_puffer[slot], data, len);
    d->addr = dma_phys(k->tx_puffer[slot]);
    d->laenge = len;
    d->cmd = TXD_CMD_EOP | TXD_CMD_IFCS | TXD_CMD_RS;
    d->status = 0;   /* DD zuruecksetzen — die Hardware setzt es erneut, sobald DIESE Uebertragung fertig ist */

    k->tx_naechster = (uint16_t)((slot + 1) % E1000_TX_DESKRIPTOREN);
    reg_w32(k, REG_TDT, k->tx_naechster);
    return 1;
}

static void e1000_poll(struct netdev* dev) {
    struct e1000_karte* k = (struct e1000_karte*)dev->priv;

    dev->verbunden = (reg_r32(k, REG_STATUS) & STATUS_LU) != 0;
    if (k->i219) i219_bmsr_auffrischen(k);

    while (1) {
        struct e1000_rx_desc* d = &k->rx_ring[k->rx_naechster];
        if (!(d->status & RXD_STATUS_DD)) break;   /* nichts Neues */

        if (d->status & RXD_STATUS_EOP) {
            /* SECRC (siehe Init) hat die Ethernet-CRC schon entfernt —
             * d->laenge ist bereits die reine Rahmenlaenge, kein
             * manuelles Abschneiden noetig (anders als beim RTL8139-Pfad). */
            netdev_empfangen(dev, k->rx_puffer[k->rx_naechster], d->laenge);
        } else {
            /* Ein einzelner Rahmen ueber mehrere Deskriptoren verteilt
             * (bei 2048-Byte-Puffern und Standard-Ethernet-MTU
             * praktisch nie der Fall) — wird hier bewusst nicht
             * zusammengesetzt, siehe Puffergroesse oben. */
            serial_debug_print("[e1000] Rahmen ueber mehrere Deskriptoren, nicht unterstuetzt - verworfen.\n");
        }

        d->status = 0;
        reg_w32(k, REG_RDT, k->rx_naechster);
        k->rx_naechster = (uint16_t)((k->rx_naechster + 1) % E1000_RX_DESKRIPTOREN);
    }
}

/* Neustart durch die Netzdiagnose (eth.c): derselbe Weg wie nach dem Ruhezustand. */
static void e1000_neu_starten(struct netdev* d) { (void)d; e1000_s3_wecken(); }

int e1000_init(void) {
    int gefunden = 0;
    int i = 0;
    while (1) {
        struct pci_device* dev = 0;
        for (; i < pci_geraete_anzahl(); i++) {
            struct pci_device* kandidat = pci_geraet_get(i);
            if (kandidat->vendor_id == E1000_VENDOR_ID && (ist_bekanntes_geraet(kandidat->device_id) || ist_i219(kandidat->device_id))) {
                dev = kandidat; pci_beanspruchen(kandidat);
                break;
            }
        }
        if (!dev) break;
        i++;

        if (g_karten_anzahl >= NETDEV_MAX_KARTEN) {
            serial_debug_print("[e1000] Maximale Kartenzahl erreicht, weitere e1000 ignoriert.\n");
            break;
        }

        uint64_t mmio_phys = pci_bar_mmio_adresse(dev, 0);
        if (mmio_phys == 0) {
            serial_debug_print("[e1000] BAR0 ungueltig, Karte uebersprungen.\n");
            continue;
        }

        pci_bus_mastering_aktivieren(dev);
        {   /* Memory Space sicher an (bei PCH-Chips nicht immer von der Firmware gesetzt) */
            uint16_t cmd = pci_read16(dev->bus, dev->device, dev->function, 0x04);
            pci_write16(dev->bus, dev->device, dev->function, 0x04, (uint16_t)(cmd | 0x0006));
        }

        struct e1000_karte* k = &g_karten[g_karten_anzahl];
        if (!g_s3_modus) memset(k, 0, sizeof(*k));
        k->i219 = (uint8_t)ist_i219(dev->device_id);
        k->dev_id = dev->device_id;
        k->revision = dev->revision;
        k->mmio_basis = (uint8_t*)(uintptr_t)mmio_phys;   /* Identity-Map, siehe dma.h */
        mmio_bereich_mappen(mmio_phys, 0x20000);          /* deckt alle hier genutzten Register bis 0x5404 grosszuegig ab */

        /* Reset, dann kurz warten — Intel-Handbuch verlangt mind. 1us,
         * wir nehmen wie ueberall im Projekt einen echten, taktunabhaengigen
         * Timer statt einer Zaehlschleife (siehe timer_busy_delay_ms()-
         * Begruendung in timer.h). */
        if (k->i219) {
            i219_hochfahren(k);
        } else {
            reg_w32(k, REG_CTRL, reg_r32(k, REG_CTRL) | CTRL_RST);
            timer_busy_delay_ms(10);   /* MUSS busy_delay sein, nicht timer_sleep_ms() — laeuft hier noch vor sti(), siehe timer.h */

            reg_w32(k, REG_CTRL, reg_r32(k, REG_CTRL) | CTRL_SLU | CTRL_ASDE);
            /* PHY aufwecken (Nov 2026): ein vorheriges System kann ihn per BMCR Power-Down abgeschaltet haben (Linux e1000/e1000e
               beim Herunterfahren ohne Wake-on-LAN). Der PHY der klassischen Chips sitzt an MDIO-Adresse 1. */
            {
                uint16_t bmcr = 0, id = 0;
                if (mdic_lesen(k, 1, 2, &id) && id != 0xFFFF && mdic_lesen(k, 1, 0, &bmcr)) {
                    if (bmcr & (1u << 11)) serial_debug_print("[e1000] PHY war abgeschaltet (Power-Down), wird eingeschaltet.\n");
                    if (bmcr & ((1u << 11) | (1u << 10)))
                        mdic_schreiben(k, 1, 0, (uint16_t)((bmcr & ~((1u << 11) | (1u << 10))) | (1u << 12) | (1u << 9)));
                }
            }
        }

        for (int m = 0; m < 128; m++) reg_w32(k, REG_MTA + (uint32_t)m * 4, 0);

        /* RX-Ring anlegen */
        if (!k->rx_ring) k->rx_ring = (struct e1000_rx_desc*)dma_alloc(sizeof(struct e1000_rx_desc) * E1000_RX_DESKRIPTOREN, 16);
        if (!k->rx_ring) { serial_debug_print("[e1000] DMA-Speicher fuer RX-Ring fehlgeschlagen.\n"); continue; }
        memset(k->rx_ring, 0, sizeof(struct e1000_rx_desc) * E1000_RX_DESKRIPTOREN);
        for (int r = 0; r < E1000_RX_DESKRIPTOREN; r++) {
            if (!k->rx_puffer[r]) k->rx_puffer[r] = (uint8_t*)dma_alloc(E1000_RX_PUFFERGROESSE, 16);
            if (!k->rx_puffer[r]) { serial_debug_print("[e1000] DMA-Speicher fuer RX-Puffer fehlgeschlagen.\n"); break; }
            k->rx_ring[r].addr = dma_phys(k->rx_puffer[r]);
        }

        uint64_t rx_ring_phys = dma_phys(k->rx_ring);
        reg_w32(k, REG_RDBAL, (uint32_t)(rx_ring_phys & 0xFFFFFFFFu));
        reg_w32(k, REG_RDBAH, 0);   /* obere 32 Bit immer 0 — dma_phys() garantiert < 4 GB, siehe dma.h */
        reg_w32(k, REG_RDLEN, sizeof(struct e1000_rx_desc) * E1000_RX_DESKRIPTOREN);
        reg_w32(k, REG_RDH, 0);
        reg_w32(k, REG_RDT, E1000_RX_DESKRIPTOREN - 1);   /* RDT zeigt auf den letzten FREIEN Slot, nicht den ersten */
        k->rx_naechster = 0;

        if (k->i219) {
            reg_w32(k, REG_RXDCTL, reg_r32(k, REG_RXDCTL) | XDCTL_QUEUE_ENABLE);
            for (int w = 0; w < 10 && !(reg_r32(k, REG_RXDCTL) & XDCTL_QUEUE_ENABLE); w++) timer_busy_delay_ms(1);
        }
        reg_w32(k, REG_RCTL, RCTL_EN | RCTL_LPE | RCTL_BAM | RCTL_SECRC);
        if (k->i219) reg_w32(k, REG_RDT, E1000_RX_DESKRIPTOREN - 1);

        /* TX-Ring anlegen */
        if (!k->tx_ring) k->tx_ring = (struct e1000_tx_desc*)dma_alloc(sizeof(struct e1000_tx_desc) * E1000_TX_DESKRIPTOREN, 16);
        if (!k->tx_ring) { serial_debug_print("[e1000] DMA-Speicher fuer TX-Ring fehlgeschlagen.\n"); continue; }
        memset(k->tx_ring, 0, sizeof(struct e1000_tx_desc) * E1000_TX_DESKRIPTOREN);
        for (int t = 0; t < E1000_TX_DESKRIPTOREN; t++) {
            if (!k->tx_puffer[t]) k->tx_puffer[t] = (uint8_t*)dma_alloc(E1000_RX_PUFFERGROESSE, 16);
            if (!k->tx_puffer[t]) { serial_debug_print("[e1000] DMA-Speicher fuer TX-Puffer fehlgeschlagen.\n"); break; }
            k->tx_ring[t].status = TXD_STATUS_DD;   /* alle Slots initial als "frei/fertig" markieren, siehe e1000_send() */
        }

        uint64_t tx_ring_phys = dma_phys(k->tx_ring);
        reg_w32(k, REG_TDBAL, (uint32_t)(tx_ring_phys & 0xFFFFFFFFu));
        reg_w32(k, REG_TDBAH, 0);
        reg_w32(k, REG_TDLEN, sizeof(struct e1000_tx_desc) * E1000_TX_DESKRIPTOREN);
        reg_w32(k, REG_TDH, 0);
        reg_w32(k, REG_TDT, 0);
        k->tx_naechster = 0;

        /* TIPG: gut dokumentierter Standardwert fuer Vollduplex-Ethernet
         * (IPGT=10, IPGR1=8, IPGR2=6 — siehe OSDev-Wiki-e1000-Artikel,
         * identisch mit Intels eigenem Referenztreiber-Defaultwert). */
        if (k->i219) {
            /* Linux e1000e: IPGT=8 (Kupfer), TXDCTL mit Queue-Enable + Descriptor-Writeback, TARC0 Speed-Mode */
            reg_w32(k, REG_TIPG, 0x00602008);
            reg_w32(k, REG_TXDCTL, 0x1Fu | (1u << 16) | (1u << 24) | XDCTL_QUEUE_ENABLE);
            reg_w32(k, REG_TARC0, reg_r32(k, REG_TARC0) | 1u);
            reg_w32(k, REG_TXDCTL + 0x100, reg_r32(k, REG_TXDCTL));   /* Linux e1000e: TXDCTL(1) wie TXDCTL(0) (Erratum) */
            reg_w32(k, REG_CTRL_EXT, reg_r32(k, REG_CTRL_EXT) | (1u << 17));   /* CTRL_EXT.RO_DIS wie e1000_init_hw_ich8lan */
            {   /* Skylake-/Kaby-Lake-Variante (Linux: mac.type == e1000_pch_spt): Erratum "Tx-Hang / Datenverfaelschung" in e1000_configure_tx */
                static const uint16_t spt[] = { 0x156F, 0x1570, 0x15B7, 0x15B8, 0x15B9, 0x15D6, 0x15D7, 0x15D8, 0x15E3, 0x0D53, 0x0D55 };
                int ist_spt = 0; for (unsigned q = 0; q < sizeof spt / sizeof spt[0]; q++) if (k->dev_id == spt[q]) ist_spt = 1;
                if (ist_spt) {
                    reg_w32(k, 0x0F28, reg_r32(k, 0x0F28) | 0x00010000u);                                  /* IOSFPC |= RDMTS_HEX */
                    reg_w32(k, REG_TARC0, (reg_r32(k, REG_TARC0) & ~(3u << 28)) | (1u << 29));             /* ausstehende Anfragen 3 -> 2 */
                }
            }
            reg_w32(k, REG_TCTL, TCTL_EN | TCTL_PSP | (1u << 24) | (0x0Fu << TCTL_CT_SHIFT) | (0x40u << TCTL_COLD_SHIFT));
        } else {
            reg_w32(k, REG_TIPG, 0x0060200A);
            reg_w32(k, REG_TCTL, TCTL_EN | TCTL_PSP | (0x0Fu << TCTL_CT_SHIFT) | (0x40u << TCTL_COLD_SHIFT));
        }

        /* MAC-Adresse aus RAL0/RAH0 lesen — bei den meisten Karten
         * (und QEMU) bereits von der Firmware/EEPROM vorbelegt, bevor
         * unser Treiber ueberhaupt startet. Falls ungueltig (RAH0
         * Address-Valid-Bit nicht gesetzt), setzen wir ersatzweise
         * eine lokal verwaltete Adresse (Bit 1 des ersten Bytes) statt
         * mit einer Nulladresse weiterzumachen. */
        uint32_t ral = reg_r32(k, REG_RAL0);
        uint32_t rah = reg_r32(k, REG_RAH0);
        uint8_t mac[6];
        if (rah & RAH_AV) {
            mac[0] = (uint8_t)(ral); mac[1] = (uint8_t)(ral >> 8);
            mac[2] = (uint8_t)(ral >> 16); mac[3] = (uint8_t)(ral >> 24);
            mac[4] = (uint8_t)(rah); mac[5] = (uint8_t)(rah >> 8);
        } else {
            serial_debug_print("[e1000] Keine gueltige MAC in RAL0/RAH0, verwende Ersatzadresse.\n");
            mac[0] = 0x02; mac[1] = 0x00; mac[2] = 0x00; mac[3] = 0x00; mac[4] = 0x00;
            mac[5] = (uint8_t)(0xE0 + g_karten_anzahl);
            uint32_t neu_ral = (uint32_t)mac[0] | ((uint32_t)mac[1] << 8) | ((uint32_t)mac[2] << 16) | ((uint32_t)mac[3] << 24);
            uint32_t neu_rah = (uint32_t)mac[4] | ((uint32_t)mac[5] << 8) | RAH_AV;
            reg_w32(k, REG_RAL0, neu_ral);
            reg_w32(k, REG_RAH0, neu_rah);
        }

        char name[16];
        name[0] = 'e'; name[1] = 't'; name[2] = 'h'; name[3] = (char)('0' + g_karten_anzahl); name[4] = 0;

        if (g_s3_modus) { g_karten_anzahl++; gefunden++; continue; }   /* schon registriert */
        struct netdev* nd = netdev_registrieren(name, mac);
        if (!nd) break;
        nd->send = e1000_send;
        nd->poll = e1000_poll;
        nd->neu_starten = e1000_neu_starten;
        nd->priv = k;

        serial_debug_print("[e1000] Karte initialisiert.\n");
        g_karten_anzahl++;
        gefunden++;
    }
    return gefunden;
}

/* ---- Diagnose-Anzeige (Netzwerk-Dialog) ------------------------------ */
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

/* Nach dem Ruhezustand: Karte(n) neu aufsetzen, Ringe/Puffer/Registrierung bleiben erhalten. */
void e1000_s3_wecken(void) {
    int vorher = g_karten_anzahl;
    g_karten_anzahl = 0; g_s3_modus = 1;
    e1000_init();
    g_s3_modus = 0; g_karten_anzahl = vorher;
}

int e1000_diagnose_zeile(int n, char* buf, int max) {
    if (g_karten_anzahl == 0 || n < 0 || n > 3) return 0;
    struct e1000_karte* k = &g_karten[0];
    for (int i = 0; i < g_karten_anzahl; i++) if (g_karten[i].i219) { k = &g_karten[i]; break; }
    int p = 0;
    buf[0] = 0;
    switch (n) {
    case 0:
        p = txt_an(buf, p, k->i219 ? "I219 8086:" : "e1000 8086:", max);
        p = hex_an(buf, p, k->dev_id, 4, max);
        p = txt_an(buf, p, " r", max);
        p = hex_an(buf, p, k->revision, 2, max);
        p = txt_an(buf, p, " ST=", max);
        p = hex_an(buf, p, reg_r32(k, REG_STATUS), 8, max);
        {
            uint32_t st = reg_r32(k, REG_STATUS);
            if (!(st & STATUS_LU)) p = txt_an(buf, p, " kein Link", max);
            else {
                uint32_t sp = (st >> 6) & 3;
                p = txt_an(buf, p, sp == 0 ? " 10M" : sp == 1 ? " 100M" : " 1G", max);
                p = txt_an(buf, p, (st & 1) ? "/FD" : "/HD", max);
            }
        }
        break;
    case 1:
        if (!k->i219) return 0;
        p = txt_an(buf, p, k->phy_ok ? "PHY a" : "PHY FEHLT a", max);
        p = hex_an(buf, p, k->phy_adr, 1, max);
        p = txt_an(buf, p, " id=", max);
        p = hex_an(buf, p, k->phy_id1, 4, max);
        p = txt_an(buf, p, ".", max);
        p = hex_an(buf, p, k->phy_id2, 4, max);
        p = txt_an(buf, p, " BS=", max);
        p = hex_an(buf, p, k->phy_bmsr, 4, max);
        p = txt_an(buf, p, k->lanphypc_getoggelt ? " T1" : " T0", max);
        p = txt_an(buf, p, k->swflag_ok ? " S1" : " S0", max);
        p = txt_an(buf, p, k->reset_fertig ? " R1" : " R0", max);
        p = txt_an(buf, p, k->ulp_haengt ? " U!" : (k->ulp_me ? " U1" : " U0"), max);
        break;
    case 2:
        p = txt_an(buf, p, "FW=", max);
        p = hex_an(buf, p, reg_r32(k, REG_FWSM), 8, max);
        p = txt_an(buf, p, " CT=", max);
        p = hex_an(buf, p, reg_r32(k, REG_CTRL), 8, max);
        break;
    case 3:
        p = txt_an(buf, p, "RX=", max);
        p = hex_an(buf, p, reg_r32(k, REG_GPRC), 8, max);
        p = txt_an(buf, p, " TX=", max);
        p = hex_an(buf, p, reg_r32(k, REG_GPTC), 8, max);
        break;
    }
    (void)p;
    return 1;
}
