/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * Realtek-PCIe-Kartenleser RTS5227 / RTS522A (Dez 2026). Eigene Umsetzung; Registeradressen, -werte und die Reihenfolge
 * der Einrichtung wurden aus dem Linux-Treiber (drivers/misc/cardreader/, drivers/mmc/host/rtsx_pci_sdmmc.c, GPL-2.0)
 * als Hardware-Beschreibung abgelesen - Quelltext wurde nicht uebernommen. Siehe HERKUNFT.md.
 * NICHT AUF ECHTER HARDWARE GETESTET (kein QEMU-Modell dieser Chips).
 */
#include "rtsx.h"
#include "pci.h"
#include "vmm.h"
#include "dma.h"
#include "timer.h"
#include "serial.h"
#include "string.h"
#include "blockdev.h"
#include "blk_mount.h"
#include "treiber.h"

/* Busregister */
#define HCBAR   0x00
#define HCBCTLR 0x04
#define HDBAR   0x08
#define HDBCTLR 0x0C
#define HAIMR   0x10
#define BIPR    0x14
#define BIER    0x18

#define TRANS_OK_INT   (1u << 29)
#define TRANS_FAIL_INT (1u << 28)
#define SD_INT         (1u << 25)
#define SD_WP          (1u << 19)
#define SD_EXIST       (1u << 16)
#define CARD_EXIST_ALLE (7u << 16)

/* interne Register */
#define SD_CFG1 0xFDA0
#define SD_CFG2 0xFDA1
#define SD_STAT1 0xFDA3
#define SD_BUS_STAT 0xFDA5
#define SD_SAMPLE_POINT_CTL 0xFDA7
#define SD_PUSH_POINT_CTL 0xFDA8
#define SD_CMD0 0xFDA9
#define SD_BYTE_CNT_L 0xFDAF
#define SD_BYTE_CNT_H 0xFDB0
#define SD_BLOCK_CNT_L 0xFDB1
#define SD_BLOCK_CNT_H 0xFDB2
#define SD_TRANSFER 0xFDB3
#define CARD_PWR_CTL 0xFD50
#define CARD_SHARE_MODE 0xFD52
#define CARD_DRIVE_SEL 0xFD53
#define CARD_STOP 0xFD54
#define CARD_OE 0xFD55
#define CARD_DATA_SOURCE 0xFD5B
#define SD30_CLK_DRIVE_SEL 0xFD5A
#define CARD_SELECT 0xFD5C
#define SD30_CMD_DRIVE_SEL 0xFD5E
#define SD30_DAT_DRIVE_SEL 0xFD5F
#define CARD_CLK_EN 0xFD69
#define CARD_PULL_CTL2 0xFD61
#define CARD_PULL_CTL3 0xFD62
#define CARD_CLK_SOURCE 0xFC2E
#define FPDCTL 0xFC00
#define CLK_CTL 0xFC02
#define CLK_DIV 0xFC03
#define SSC_DIV_N_0 0xFC0F
#define SSC_CTL1 0xFC11
#define SSC_CTL2 0xFC12
#define RCCTL 0xFC14
#define OLT_LED_CTL 0xFC1E
#define GPIO_CTL 0xFC1F
#define IRQSTAT0 0xFE21
#define DMATC0 0xFE28
#define DMACTL 0xFE2C
#define RBCTL 0xFE34
#define PHYRWCTL 0xFE3C
#define PHYDATA0 0xFE3D
#define PHYDATA1 0xFE3E
#define PHYADDR 0xFE3F
#define OBFF_CFG 0xFE4C
#define PCLK_CTL 0xFE55
#define PME_FORCE_CTL 0xFE56
#define ASPM_FORCE_CTL 0xFE57
#define PM_CLK_FORCE_CTL 0xFE58
#define FUNC_FORCE_CTL 0xFE59
#define CHANGE_LINK_STATE 0xFE5B
#define PERST_GLITCH_WIDTH 0xFE5C
#define HOST_SLEEP_STATE 0xFE60
#define PM_EVENT_DEBUG 0xFE71
#define NFTS_TX_CTRL 0xFE72
#define PWR_GATE_CTRL 0xFE75
#define LDO_PWR_SEL 0xFE78
#define DUMMY_REG_RESET_0 0xFE90
#define PETXCFG 0xFF03
#define PM_CTRL3 0xFF46
#define RTS522A_PME_FORCE_CTL 0xFF78
#define RTS522A_AUTOLOAD_CFG1 0xFF7C
#define RTS522A_PM_CTRL3 0xFF7E
#define PPBUF_BASE2 0xFA00

#define CMD_LESEN 0
#define CMD_SCHREIBEN 1
#define CMD_PRUEFEN 2

#define MAX_SEKTOREN 128   /* je DMA-Auftrag: 64 KB = 16 Seiten */
#define SEITEN 16

struct rtsx_slot {
    volatile uint8_t* reg;
    struct pci_device* dev;
    uint16_t pid;
    uint8_t  ic;
    int      belegt;
    int      karte;
    int      sdhc;
    uint32_t rca;
    uint64_t sektoren;
    int      aktuell_mhz;     /* gerade eingestellter interner Takt, 0 = unbekannt */
    uint8_t* cmdseite;        /* Befehlspuffer (1024 Byte) + SG-Tabelle (3072 Byte) */
    uint8_t* seite[SEITEN];   /* DMA-Zwischenpuffer */
    int      ci;
    char     buchstaben[12];
    char     tname[8];
    char     name[16];
    volatile int sperre;
    int      stufe;           /* letzte erreichte Stufe der Einrichtung (fuer die Fehlermeldung) */
};

static struct rtsx_slot slots[RTSX_MAX_LAUFWERKE];
static int slot_anzahl;
static uint64_t letzter_tick;

static uint32_t rd32(struct rtsx_slot* s, int o) { return *(volatile uint32_t*)(s->reg + o); }
static void wr32(struct rtsx_slot* s, int o, uint32_t v) { *(volatile uint32_t*)(s->reg + o) = v; }

static void mmio_mappen(uint64_t phys, uint64_t groesse) {
    uint64_t start = phys & ~0xFFFULL;
    uint64_t ende = (phys + groesse + 0xFFF) & ~0xFFFULL;
    for (uint64_t a = start; a < ende; a += 0x1000ULL)
        vmm_map_page(a, a, PTE_PRESENT | PTE_WRITABLE | PTE_NOCACHE | PTE_WRITETHROUGH);
}

static void sperren(struct rtsx_slot* s)   { while (__sync_lock_test_and_set(&s->sperre, 1)) { } }
static void freigeben(struct rtsx_slot* s) { __sync_lock_release(&s->sperre); }

/* ─── Registerzugriff ueber das Hilfsregister HAIMR ─── */
static int reg_schreiben(struct rtsx_slot* s, uint16_t addr, uint8_t maske, uint8_t wert) {
    wr32(s, HAIMR, (1u << 31) | (1u << 30) | ((uint32_t)(addr & 0x3FFF) << 16) | ((uint32_t)maske << 8) | wert);
    for (int i = 0; i < 1024; i++) if (!(rd32(s, HAIMR) & (1u << 31))) return 0;
    return -1;
}
static int reg_lesen(struct rtsx_slot* s, uint16_t addr, uint8_t* wert) {
    wr32(s, HAIMR, (1u << 31) | ((uint32_t)(addr & 0x3FFF) << 16));
    for (int i = 0; i < 1024; i++) {
        uint32_t v = rd32(s, HAIMR);
        if (!(v & (1u << 31))) { if (wert) *wert = (uint8_t)v; return 0; }
    }
    return -1;
}

/* ─── Befehlspuffer: eine Liste von Registerzugriffen, die der Chip selbst abarbeitet ─── */
static void cmd_neu(struct rtsx_slot* s) { s->ci = 0; }
static void cmd_add(struct rtsx_slot* s, int typ, uint16_t addr, uint8_t maske, uint8_t wert) {
    if (s->ci >= 256) return;
    uint32_t v = ((uint32_t)(typ & 3) << 30) | ((uint32_t)(addr & 0x3FFF) << 16) | ((uint32_t)maske << 8) | wert;
    ((volatile uint32_t*)s->cmdseite)[s->ci++] = v;
}
static void cmd_w(struct rtsx_slot* s, uint16_t addr, uint8_t maske, uint8_t wert) { cmd_add(s, CMD_SCHREIBEN, addr, maske, wert); }
static void cmd_r(struct rtsx_slot* s, uint16_t addr) { cmd_add(s, CMD_LESEN, addr, 0, 0); }
static void cmd_pruefen(struct rtsx_slot* s, uint16_t addr, uint8_t maske, uint8_t wert) { cmd_add(s, CMD_PRUEFEN, addr, maske, wert); }

static void bus_quittieren(struct rtsx_slot* s) {
    uint32_t v = rd32(s, BIPR);
    wr32(s, BIPR, v & ~(CARD_EXIST_ALLE | SD_WP));
}

static void abbrechen(struct rtsx_slot* s) {
    wr32(s, HCBCTLR, 1u << 28);
    wr32(s, HDBCTLR, 1u << 28);
    reg_schreiben(s, DMACTL, 0x80, 0x80);
    reg_schreiben(s, RBCTL, 0x80, 0x80);
}

/* Auf TRANS_OK/TRANS_FAIL warten. 0 = ok */
static int fertig_warten(struct rtsx_slot* s, uint32_t ms) {
    uint64_t ende = timer_get_ticks() + ms;
    for (;;) {
        uint32_t v = rd32(s, BIPR);
        if (v == 0xFFFFFFFFu) return -1;   /* Geraet weg */
        if (v & (TRANS_OK_INT | TRANS_FAIL_INT)) {
            wr32(s, BIPR, v & ~(CARD_EXIST_ALLE | SD_WP));
            return (v & TRANS_FAIL_INT) ? -1 : 0;
        }
        if (timer_get_ticks() > ende) { abbrechen(s); return -1; }
    }
}

static void cmd_starten(struct rtsx_slot* s) {
    bus_quittieren(s);
    wr32(s, HCBAR, (uint32_t)dma_phys(s->cmdseite));
    wr32(s, HCBCTLR, (1u << 31) | 0x40000000u | (uint32_t)((s->ci * 4) & 0x00FFFFFF));
}
static int cmd_senden(struct rtsx_slot* s, uint32_t ms) {
    cmd_starten(s);
    int rc = fertig_warten(s, ms);
    return rc;
}
/* Ergebnisbytes der Lese-/Pruef-Befehle stehen der Reihe nach am Anfang des Befehlspuffers */
static const volatile uint8_t* cmd_ergebnis(struct rtsx_slot* s) { return (const volatile uint8_t*)s->cmdseite; }

static int phy_schreiben(struct rtsx_slot* s, uint8_t addr, uint16_t wert) {
    reg_schreiben(s, PHYDATA0, 0xFF, (uint8_t)wert);
    reg_schreiben(s, PHYDATA1, 0xFF, (uint8_t)(wert >> 8));
    reg_schreiben(s, PHYADDR, 0xFF, addr);
    reg_schreiben(s, PHYRWCTL, 0xFF, 0x81);
    for (int i = 0; i < 100000; i++) {
        uint8_t t;
        if (reg_lesen(s, PHYRWCTL, &t) != 0) return -1;
        if (!(t & 0x80)) return 0;
    }
    return -1;
}

/* ─── Chip einrichten (RTS5227 / RTS522A) ─── */
static int ist522a(struct rtsx_slot* s) { return s->pid == 0x522A; }

static void treiberstaerke(struct rtsx_slot* s) {   /* Pad-Treiberstaerke 3,3 V, Typ B */
    cmd_w(s, SD30_CLK_DRIVE_SEL, 0xFF, 0x96);
    cmd_w(s, SD30_CMD_DRIVE_SEL, 0xFF, 0x96);
    cmd_w(s, SD30_DAT_DRIVE_SEL, 0xFF, 0x96);
}

static int chip_einrichten(struct rtsx_slot* s) {
    struct pci_device* d = s->dev;
    /* PCIe: Stromsparstufen des Links (ASPM) aus - sie fuehren bei diesen Chips zu DMA-Zeitueberschreitungen */
    int pcie = pci_find_capability(d, 0x10);
    if (pcie > 0) {
        uint16_t l = pci_read16(d->bus, d->device, d->function, (uint8_t)(pcie + 0x10));
        pci_write16(d->bus, d->device, d->function, (uint8_t)(pcie + 0x10), (uint16_t)(l & ~3u));
    }
    s->stufe = 1;
    uint8_t ic = 0;
    reg_lesen(s, DUMMY_REG_RESET_0, &ic);
    s->ic = ic & 0x0F;

    wr32(s, HCBAR, (uint32_t)dma_phys(s->cmdseite));
    wr32(s, BIER, TRANS_OK_INT | TRANS_FAIL_INT | SD_INT);   /* Statusbits laufen; PCI-INTx ist gesperrt */
    if (reg_schreiben(s, FPDCTL, 0x01, 0x00) != 0) return -1;   /* SSC einschalten */
    s->stufe = 2;
    timer_busy_delay_ms(1);
    if (ist522a(s)) reg_schreiben(s, RTS522A_PM_CTRL3, 0x10, 0x00);
    else            reg_schreiben(s, PM_CTRL3, 0x10, 0x00);
    if (!ist522a(s)) phy_schreiben(s, 0x00, 0xBA42);
    else if (s->ic == 0) {
        phy_schreiben(s, 0x03, 0xC152); phy_schreiben(s, 0x02, 0x0A1F); phy_schreiben(s, 0x1A, 0x2546);
        phy_schreiben(s, 0x1D, 0x0004); phy_schreiben(s, 0x1E, 0x5C7F);
    }
    cmd_neu(s);
    cmd_w(s, CLK_DIV, 0x07, 0x07);
    cmd_w(s, HOST_SLEEP_STATE, 0x03, 0x00);
    cmd_w(s, CARD_CLK_EN, 0x1E, 0);
    cmd_w(s, CHANGE_LINK_STATE, 0x0A, 0);
    cmd_w(s, CARD_DRIVE_SEL, 0xFF, 0x41);
    cmd_w(s, SSC_CTL1, 0xFF, 0x50);
    cmd_w(s, SSC_CTL2, 0xFF, 0x12);
    cmd_w(s, CHANGE_LINK_STATE, 0x16, 0x10);
    cmd_w(s, IRQSTAT0, 0x20, 0x20);
    cmd_w(s, PERST_GLITCH_WIDTH, 0xFF, 0x80);
    cmd_w(s, RCCTL, 0x01, 0x00);
    cmd_w(s, NFTS_TX_CTRL, 0x02, 0);
    if (cmd_senden(s, 200) != 0) return -1;
    s->stufe = 3;

    /* chipspezifischer Teil */
    cmd_neu(s);
    cmd_w(s, GPIO_CTL, 0x02, 0x02);
    cmd_w(s, ASPM_FORCE_CTL, 0x3F, 0);
    cmd_w(s, LDO_PWR_SEL, 0x03, 0x00);
    cmd_w(s, LDO_PWR_SEL, 0x03, 0x01);
    cmd_w(s, OLT_LED_CTL, 0x0F, 0x02);
    cmd_w(s, OBFF_CFG, 0x03, 0x03);
    treiberstaerke(s);
    cmd_w(s, PETXCFG, 0x20, 0);
    cmd_w(s, PETXCFG, 0x10, 0);
    if (ist522a(s)) {
        cmd_w(s, RTS522A_AUTOLOAD_CFG1, 0xF0, 0xF0);
        cmd_w(s, RTS522A_PM_CTRL3, 0x01, 0x00);
        cmd_w(s, RTS522A_PME_FORCE_CTL, 0x30, 0x20);
    } else {
        cmd_w(s, PME_FORCE_CTL, 0xFF, 0x30);
        cmd_w(s, PM_CTRL3, 0x01, 0x00);
    }
    cmd_w(s, PETXCFG, 0x80, 0x80);   /* CLKREQ# fest auf low: keine Taktabschaltung am Link */
    cmd_w(s, ist522a(s) ? RTS522A_PM_CTRL3 : PM_CTRL3, 0x10, 0x00);
    if (cmd_senden(s, 200) != 0) return -1;
    if (ist522a(s)) {
        reg_schreiben(s, FUNC_FORCE_CTL, 0x02, 0x02);
        reg_schreiben(s, PCLK_CTL, 0x04, 0x04);
        reg_schreiben(s, PM_EVENT_DEBUG, 0x08, 0x08);
        reg_schreiben(s, PM_CLK_FORCE_CTL, 0xFF, 0x11);
        reg_schreiben(s, ASPM_FORCE_CTL, 0x33, 0x30);
    }
    s->stufe = 4;
    return 0;
}

/* ─── Karte: Strom, Takt, Befehle ─── */
static int takt_setzen(struct rtsx_slot* s, uint32_t karte_hz, int anfang) {
    uint8_t teiler_cfg = anfang ? 0x80 : 0x00;   /* SD_CLK_DIVIDE_128 bzw. _0 */
    if (reg_schreiben(s, SD_CFG1, 0xC0, teiler_cfg) != 0) return -1;
    if (anfang) karte_hz = 30000000;
    int mhz = (int)(karte_hz / 1000000);
    int clk = anfang ? mhz : mhz * 2;
    if (clk == s->aktuell_mhz) return 0;
    int n = clk - 2;
    if (clk <= 2 || n > 208) return -1;
    int mcu = 125 / clk + 3; if (mcu > 15) mcu = 15;
    int div = 1;
    while (n < 80 && div < 4) { n = (n + 2) * 2 - 2; div++; }
    int tiefe = 4;                       /* 500 kHz Spreizung */
    tiefe = tiefe > 1 ? tiefe - 1 : tiefe;   /* doppelter Takt: Spreizung eine Stufe kleiner */
    if (div > 1) { if (tiefe > div - 1) tiefe -= div - 1; else tiefe = 1; }
    cmd_neu(s);
    cmd_w(s, CLK_CTL, 0x01, 0x01);
    cmd_w(s, CLK_DIV, 0xFF, (uint8_t)((div << 4) | mcu));
    cmd_w(s, SSC_CTL1, 0x80, 0);
    cmd_w(s, SSC_CTL2, 0x07, (uint8_t)tiefe);
    cmd_w(s, SSC_DIV_N_0, 0xFF, (uint8_t)n);
    cmd_w(s, SSC_CTL1, 0x80, 0x80);
    if (cmd_senden(s, 2000) != 0) return -1;
    timer_busy_delay_ms(1);
    if (reg_schreiben(s, CLK_CTL, 0x01, 0) != 0) return -1;
    s->aktuell_mhz = clk;
    return 0;
}

static int timing_standard(struct rtsx_slot* s) {
    cmd_neu(s);
    cmd_w(s, SD_CFG1, 0x0C, 0x00);                 /* SD 2.0 */
    cmd_w(s, CLK_CTL, 0x01, 0x01);
    cmd_w(s, CARD_CLK_SOURCE, 0xFF, 0x04 | 0x20);   /* CRC_FIX_CLK | SD30_VAR_CLK0 | SAMPLE_VAR_CLK1 */
    cmd_w(s, CLK_CTL, 0x01, 0);
    cmd_w(s, SD_PUSH_POINT_CTL, 0xFF, 0);
    cmd_w(s, SD_SAMPLE_POINT_CTL, 0x08, 0x00);
    return cmd_senden(s, 200);
}

static int karte_strom_ein(struct rtsx_slot* s) {
    timer_busy_delay_ms(100);
    cmd_neu(s);
    cmd_w(s, CARD_SELECT, 0x07, 2);
    cmd_w(s, CARD_SHARE_MODE, 0x0F, 0x04);
    cmd_w(s, CARD_CLK_EN, 0x04, 0x04);
    if (cmd_senden(s, 200) != 0) return -1;
    cmd_neu(s);   /* Pull-Widerstaende fuer SD */
    cmd_w(s, CARD_PULL_CTL2, 0xFF, 0xAA);
    cmd_w(s, CARD_PULL_CTL3, 0xFF, 0xE9);
    if (cmd_senden(s, 200) != 0) return -1;
    /* Kartenspannung in zwei Stufen (kleiner Einschaltstrom) */
    cmd_neu(s);
    cmd_w(s, CARD_PWR_CTL, 0x03, 0x01);
    cmd_w(s, PWR_GATE_CTRL, 0x06, 0x02);
    if (cmd_senden(s, 200) != 0) return -1;
    timer_busy_delay_ms(20);
    cmd_neu(s);
    cmd_w(s, CARD_PWR_CTL, 0x03, 0x00);
    cmd_w(s, PWR_GATE_CTRL, 0x06, 0x06);
    cmd_w(s, CARD_OE, 0x04, 0x04);
    cmd_w(s, CARD_OE, 0x08, 0x08);
    if (cmd_senden(s, 200) != 0) return -1;
    timer_busy_delay_ms(1);
    reg_schreiben(s, CARD_OE, 0x04, 0x04);
    reg_schreiben(s, SD_BUS_STAT, 0x80, 0x80);   /* mindestens 74 Takte senden */
    timer_busy_delay_ms(2);
    reg_schreiben(s, SD_BUS_STAT, 0x80, 0x00);
    return 0;
}

static void karte_strom_aus(struct rtsx_slot* s) {
    cmd_neu(s);
    cmd_w(s, CARD_CLK_EN, 0x04, 0);
    cmd_w(s, CARD_OE, 0x04, 0);
    cmd_senden(s, 200);
    reg_schreiben(s, CARD_PWR_CTL, 0x13, 0x03);
    reg_schreiben(s, PWR_GATE_CTRL, 0x06, 0x00);
    cmd_neu(s);
    cmd_w(s, CARD_PULL_CTL2, 0xFF, 0x55);
    cmd_w(s, CARD_PULL_CTL3, 0xFF, 0xD5);
    cmd_senden(s, 200);
    s->aktuell_mhz = 0;
}

static void vor_zugriff(struct rtsx_slot* s) {
    reg_schreiben(s, CARD_SELECT, 0x07, 2);
    reg_schreiben(s, CARD_SHARE_MODE, 0x0F, 0x04);
}
static void fehler_loeschen(struct rtsx_slot* s) { reg_schreiben(s, CARD_STOP, 0x44, 0x44); }

/* Befehl mit Antwort. typ: 0=keine, 1=R1, 9=R1b, 2=R2, 5=R3. resp[4]; 0 = ok */
static int sd_befehl(struct rtsx_slot* s, uint32_t idx, uint32_t arg, int typ, uint32_t* resp) {
    uint32_t zeit = (typ == 9) ? 3000 : 200;
    cmd_neu(s);
    cmd_w(s, SD_CMD0, 0xFF, (uint8_t)(0x40 | idx));
    cmd_w(s, SD_CMD0 + 1, 0xFF, (uint8_t)(arg >> 24));
    cmd_w(s, SD_CMD0 + 2, 0xFF, (uint8_t)(arg >> 16));
    cmd_w(s, SD_CMD0 + 3, 0xFF, (uint8_t)(arg >> 8));
    cmd_w(s, SD_CMD0 + 4, 0xFF, (uint8_t)arg);
    cmd_w(s, SD_CFG2, 0xFF, (uint8_t)(typ == 0 ? 0x04 : typ));
    cmd_w(s, CARD_DATA_SOURCE, 0x01, 0x01);   /* Ping-Pong-Puffer */
    cmd_w(s, SD_TRANSFER, 0xFF, 0x08 | 0x80);  /* Befehl+Antwort, Start */
    cmd_pruefen(s, SD_TRANSFER, 0x40 | 0x20, 0x40 | 0x20);
    int n_daten = 0;
    if (typ == 2) { for (int i = 0; i < 16; i++) cmd_r(s, (uint16_t)(PPBUF_BASE2 + i)); n_daten = 16; }
    else if (typ != 0) { for (int i = 0; i < 5; i++) cmd_r(s, (uint16_t)(SD_CMD0 + i)); n_daten = 5; }
    cmd_r(s, SD_STAT1);
    if (cmd_senden(s, zeit) != 0) { fehler_loeschen(s); return -1; }
    const volatile uint8_t* e = cmd_ergebnis(s) + 1;   /* Byte 0 = Pruefwert */
    if (typ == 0) return 0;
    if (e[0] & 0xC0) return -1;                       /* Start-/Senderichtungsbit falsch */
    uint8_t stat1 = e[n_daten];
    if (typ != 5 && (stat1 & 0x80)) return -1;        /* CRC7-Fehler */
    if (typ == 2) {
        uint8_t b[17];
        for (int i = 0; i < 16; i++) b[i] = e[i];
        b[16] = 1;
        for (int i = 0; i < 4; i++)
            resp[i] = ((uint32_t)b[1 + i * 4] << 24) | ((uint32_t)b[2 + i * 4] << 16) | ((uint32_t)b[3 + i * 4] << 8) | b[4 + i * 4];
    } else {
        resp[0] = ((uint32_t)e[1] << 24) | ((uint32_t)e[2] << 16) | ((uint32_t)e[3] << 8) | e[4];
    }
    return 0;
}

static int app_befehl(struct rtsx_slot* s, uint32_t idx, uint32_t arg, int typ, uint32_t* resp) {
    uint32_t r[4];
    if (sd_befehl(s, 55, s->rca << 16, 1, r) != 0) return -1;
    return sd_befehl(s, idx, arg, typ, resp);
}

static uint32_t csd_bits(const uint32_t* r, int hi, int lo) {   /* r[0] = Bits 127..96 */
    uint32_t v = 0;
    for (int b = hi; b >= lo; b--) v = (v << 1) | ((r[3 - (b >> 5)] >> (b & 31)) & 1);
    return v;
}

static int karte_starten(struct rtsx_slot* s) {
    uint32_t r[4];
    s->karte = 0; s->sdhc = 0; s->rca = 0; s->sektoren = 0; s->aktuell_mhz = 0;
    s->stufe = 10;
    if (karte_strom_ein(s) != 0) return -1;
    s->stufe = 11;
    vor_zugriff(s);
    if (reg_schreiben(s, SD_CFG1, 0x03, 0x00) != 0) return -1;   /* 1 Bit */
    if (timing_standard(s) != 0) return -1;
    if (takt_setzen(s, 0, 1) != 0) return -1;
    s->stufe = 12;
    if (sd_befehl(s, 0, 0, 0, r) != 0) return -1;
    timer_busy_delay_ms(2);
    s->stufe = 13;
    int v2 = (sd_befehl(s, 8, 0x1AA, 1, r) == 0 && (r[0] & 0xFFF) == 0x1AA);
    if (!v2) { fehler_loeschen(s); sd_befehl(s, 0, 0, 0, r); timer_busy_delay_ms(2); }
    s->stufe = 14;
    uint32_t ocr = 0;
    uint64_t ende = timer_get_ticks() + 1000;
    for (;;) {
        if (app_befehl(s, 41, 0x00FF8000u | (v2 ? (1u << 30) : 0), 5, r) != 0) return -1;
        ocr = r[0];
        if (ocr & 0x80000000u) break;
        if (timer_get_ticks() > ende) return -1;
        timer_busy_delay_ms(10);
    }
    s->sdhc = (ocr & (1u << 30)) ? 1 : 0;
    s->stufe = 15;
    if (sd_befehl(s, 2, 0, 2, r) != 0) return -1;
    if (sd_befehl(s, 3, 0, 1, r) != 0) return -1;
    s->rca = r[0] >> 16;
    s->stufe = 16;
    if (sd_befehl(s, 9, s->rca << 16, 2, r) != 0) return -1;
    if (csd_bits(r, 127, 126) == 0) {
        uint32_t c_size = csd_bits(r, 73, 62), mult = csd_bits(r, 49, 47), bl = csd_bits(r, 83, 80);
        s->sektoren = ((uint64_t)(c_size + 1) << (mult + 2)) * ((uint64_t)1 << bl) / 512;
    } else {
        s->sektoren = ((uint64_t)csd_bits(r, 69, 48) + 1) * 1024;
    }
    if (s->sektoren == 0) return -1;
    s->stufe = 17;
    if (sd_befehl(s, 7, s->rca << 16, 9, r) != 0) return -1;
    if (!s->sdhc && sd_befehl(s, 16, 512, 1, r) != 0) return -1;
    s->stufe = 18;
    if (app_befehl(s, 6, 2, 1, r) != 0) return -1;
    if (reg_schreiben(s, SD_CFG1, 0x03, 0x01) != 0) return -1;   /* 4 Bit */
    s->stufe = 19;
    if (takt_setzen(s, 25000000, 0) != 0) return -1;
    s->karte = 1;
    s->stufe = 20;
    return 0;
}

/* ─── Datenuebertragung per DMA ─── */
static int dma_ausfuehren(struct rtsx_slot* s, uint32_t bytes, int lesen) {
    uint64_t* sg = (uint64_t*)(s->cmdseite + 1024);
    int n = (int)((bytes + 4095) / 4096);
    for (int i = 0; i < n; i++) {
        uint32_t len = (i == n - 1) ? bytes - (uint32_t)i * 4096 : 4096;
        uint64_t opt = 0x01 | 0x20 | (i == n - 1 ? 0x02 : 0);   /* gueltig | Daten | Ende */
        sg[i] = ((uint64_t)dma_phys(s->seite[i]) << 32) | ((uint64_t)len << 12) | opt;
    }
    wr32(s, HDBAR, (uint32_t)dma_phys(sg));
    wr32(s, HDBCTLR, ((uint32_t)(lesen ? 1 : 0) << 29) | (1u << 31) | (2u << 26));
    int rc = fertig_warten(s, 3000);
    if (rc == 0) {   /* DMA-Maschine fertig? */
        uint64_t ende = timer_get_ticks() + 500;
        uint8_t dc;
        while (reg_lesen(s, DMACTL, &dc) == 0 && (dc & 0x04)) if (timer_get_ticks() > ende) { rc = -1; break; }
    }
    return rc;
}

static void blocklaenge_setzen(struct rtsx_slot* s, uint16_t bloecke) {
    cmd_w(s, SD_BLOCK_CNT_L, 0xFF, (uint8_t)bloecke);
    cmd_w(s, SD_BLOCK_CNT_H, 0xFF, (uint8_t)(bloecke >> 8));
    cmd_w(s, SD_BYTE_CNT_L, 0xFF, (uint8_t)512);
    cmd_w(s, SD_BYTE_CNT_H, 0xFF, (uint8_t)(512 >> 8));
}
static void dma_zaehler(struct rtsx_slot* s, uint32_t bytes, int von_karte) {
    cmd_w(s, IRQSTAT0, 0x80, 0x80);
    cmd_w(s, DMATC0 + 3, 0xFF, (uint8_t)(bytes >> 24));
    cmd_w(s, DMATC0 + 2, 0xFF, (uint8_t)(bytes >> 16));
    cmd_w(s, DMATC0 + 1, 0xFF, (uint8_t)(bytes >> 8));
    cmd_w(s, DMATC0, 0xFF, (uint8_t)bytes);
    cmd_w(s, DMACTL, 0x03 | 0x30, (uint8_t)((von_karte ? 0x02 : 0x00) | 0x01 | 0x20));   /* Richtung | EIN | 512-Byte-Pakete */
    cmd_w(s, CARD_DATA_SOURCE, 0x01, 0x00);   /* Ringpuffer */
}

static int chunk_lesen(struct rtsx_slot* s, uint32_t lba, uint32_t n, uint8_t* ziel) {
    uint32_t bytes = n * 512, r[4];
    vor_zugriff(s);
    cmd_neu(s);
    uint32_t idx = n > 1 ? 18 : 17, arg = s->sdhc ? lba : lba * 512;
    cmd_w(s, SD_CMD0, 0xFF, (uint8_t)(0x40 | idx));
    cmd_w(s, SD_CMD0 + 1, 0xFF, (uint8_t)(arg >> 24));
    cmd_w(s, SD_CMD0 + 2, 0xFF, (uint8_t)(arg >> 16));
    cmd_w(s, SD_CMD0 + 3, 0xFF, (uint8_t)(arg >> 8));
    cmd_w(s, SD_CMD0 + 4, 0xFF, (uint8_t)arg);
    blocklaenge_setzen(s, (uint16_t)n);
    dma_zaehler(s, bytes, 1);
    cmd_w(s, SD_CFG2, 0xFF, 0x20 | 0x01);   /* R1, Wartezeit der CRC nicht pruefen */
    cmd_w(s, SD_TRANSFER, 0xFF, 0x80 | 0x0E);   /* Start | AUTO_READ_2 */
    cmd_pruefen(s, SD_TRANSFER, 0x40, 0x40);
    cmd_starten(s);
    int rc = dma_ausfuehren(s, bytes, 1);
    if (rc != 0) { fehler_loeschen(s); abbrechen(s); if (n > 1) sd_befehl(s, 12, 0, 9, r); return -1; }
    if (n > 1 && sd_befehl(s, 12, 0, 9, r) != 0) return -1;
    for (uint32_t i = 0; i * 4096 < bytes; i++) {
        uint32_t len = bytes - i * 4096; if (len > 4096) len = 4096;
        memcpy(ziel + i * 4096, s->seite[i], len);
    }
    return 0;
}

static int chunk_schreiben(struct rtsx_slot* s, uint32_t lba, uint32_t n, const uint8_t* quelle) {
    uint32_t bytes = n * 512, r[4];
    vor_zugriff(s);
    uint32_t idx = n > 1 ? 25 : 24, arg = s->sdhc ? lba : lba * 512;
    if (sd_befehl(s, idx, arg, 1, r) != 0) return -1;
    for (uint32_t i = 0; i * 4096 < bytes; i++) {
        uint32_t len = bytes - i * 4096; if (len > 4096) len = 4096;
        memcpy(s->seite[i], quelle + i * 4096, len);
    }
    cmd_neu(s);
    blocklaenge_setzen(s, (uint16_t)n);
    dma_zaehler(s, bytes, 0);
    cmd_w(s, SD_CFG2, 0xFF, 0x80 | 0x04 | 0x20);   /* ohne CRC7-Berechnung/-Pruefung, keine Antwort */
    cmd_w(s, SD_TRANSFER, 0xFF, 0x80 | 0x01);      /* Start | AUTO_WRITE_3 */
    cmd_pruefen(s, SD_TRANSFER, 0x40, 0x40);
    cmd_starten(s);
    int rc = dma_ausfuehren(s, bytes, 0);
    if (rc != 0) { fehler_loeschen(s); abbrechen(s); if (n > 1) sd_befehl(s, 12, 0, 9, r); return -1; }
    if (n > 1 && sd_befehl(s, 12, 0, 9, r) != 0) return -1;
    return 0;
}

static struct rtsx_slot* slot_von(int drive) {
    int i = drive - RTSX_DRIVE_BASIS;
    if (i < 0 || i >= RTSX_MAX_LAUFWERKE || !slots[i].belegt) return 0;
    return &slots[i];
}
int rtsx_device_present(int drive) { struct rtsx_slot* s = slot_von(drive); return s && s->karte; }

static int transfer(int drive, uint32_t lba, uint32_t count, void* buf, int schreiben) {
    struct rtsx_slot* s = slot_von(drive);
    if (!s || !s->karte) return -1;
    if ((uint64_t)lba + count > s->sektoren) return -1;
    if (schreiben && (rd32(s, BIPR) & SD_WP)) return -1;   /* Schreibschutz-Schalter */
    sperren(s);
    int rc = 0;
    uint8_t* p = (uint8_t*)buf;
    while (count && rc == 0) {
        uint32_t n = count > MAX_SEKTOREN ? MAX_SEKTOREN : count;
        rc = schreiben ? chunk_schreiben(s, lba, n, p) : chunk_lesen(s, lba, n, p);
        if (rc != 0) { fehler_loeschen(s); rc = schreiben ? chunk_schreiben(s, lba, n, p) : chunk_lesen(s, lba, n, p); }
        lba += n; count -= n; p += n * 512;
    }
    freigeben(s);
    return rc;
}
int rtsx_read_sectors(int drive, uint32_t lba, uint32_t count, void* buf) { return transfer(drive, lba, count, buf, 0); }
int rtsx_write_sectors(int drive, uint32_t lba, uint32_t count, const void* buf) { return transfer(drive, lba, count, (void*)buf, 1); }

/* ─── Anzeige / Einhaengen ─── */
static void zahl_an(char* d, int* p, uint64_t v) {
    char t[24]; int n = 0;
    if (!v) t[n++] = '0';
    while (v) { t[n++] = (char)('0' + v % 10); v /= 10; }
    while (n) d[(*p)++] = t[--n];
}
static void text_an(char* d, int* p, const char* t) { while (*t) d[(*p)++] = *t++; }

static void eintrag(struct rtsx_slot* s) {
    char info[96]; int p = 0;
    text_an(info, &p, s->name); text_an(info, &p, ", ");
    if (s->karte) {
        text_an(info, &p, s->sdhc ? "SDHC/SDXC, " : "SD, ");
        uint64_t mb = s->sektoren / 2048;
        if (mb >= 1024) { zahl_an(info, &p, mb / 1024); text_an(info, &p, " GB"); }
        else { zahl_an(info, &p, mb); text_an(info, &p, " MB"); }
        if (s->buchstaben[0]) {
            text_an(info, &p, ", ");
            for (int i = 0; s->buchstaben[i]; i++) { info[p++] = s->buchstaben[i]; info[p++] = ':'; }
        } else text_an(info, &p, ", kein FAT32/exFAT/NTFS/ext erkannt");
        info[p] = 0;
        treiber_eintragen(s->tname, "1.0", info, TR_LAEUFT, TK_LAUFWERKCONTROLLER);
    } else {
        text_an(info, &p, "keine Karte"); info[p] = 0;
        treiber_eintragen(s->tname, "1.0", info, TR_KEIN_GERAET, TK_LAUFWERKCONTROLLER);
    }
}

static void karte_vergessen(struct rtsx_slot* s) {
    int nr = (int)(s - slots);
    blk_aushaengen(s->buchstaben);
    s->buchstaben[0] = 0;
    blockdev_entfernen(RTSX_DRIVE_BASIS + nr);
    s->karte = 0;
    sperren(s);
    karte_strom_aus(s);
    freigeben(s);
    eintrag(s);
}

static void karte_pruefen(struct rtsx_slot* s, int nr) {
    int da = (rd32(s, BIPR) & SD_EXIST) != 0;
    if (da && !s->karte) {
        timer_busy_delay_ms(100);
        if (!(rd32(s, BIPR) & SD_EXIST)) return;
        sperren(s);
        int rc = -1;
        for (int versuch = 0; versuch < 2 && rc != 0; versuch++) {
            if (versuch) karte_strom_aus(s);
            rc = karte_starten(s);
        }
        if (rc != 0) fehler_loeschen(s);
        freigeben(s);
        if (rc == 0) {
            char name[8]; int p = 0; name[p++] = 'r'; name[p++] = 't'; name[p++] = 's'; name[p++] = (char)('0' + nr); name[p] = 0;
            blockdev_registrieren(name, s->sektoren, 512, RTSX_DRIVE_BASIS + nr);
            blk_einhaengen(RTSX_DRIVE_BASIS + nr, s->buchstaben, (int)sizeof(s->buchstaben));
            serial_debug_print("[rtsx] Karte eingelegt und eingerichtet.\n");
            eintrag(s);
        } else {
            serial_debug_print("[rtsx] Karte erkannt, Initialisierung fehlgeschlagen (Stufe ");
            char z[4]; z[0] = (char)('0' + s->stufe / 10); z[1] = (char)('0' + s->stufe % 10); z[2] = 0;
            serial_debug_print(z); serial_debug_print(").\n");
            s->karte = 0;
            char info[80]; int p = 0;
            text_an(info, &p, s->name); text_an(info, &p, ", Karte nicht lesbar (Stufe "); zahl_an(info, &p, (uint64_t)s->stufe); text_an(info, &p, ")");
            info[p] = 0;
            treiber_eintragen(s->tname, "1.0", info, TR_FEHLER, TK_LAUFWERKCONTROLLER);
            sperren(s); karte_strom_aus(s); freigeben(s);
        }
    } else if (!da && s->karte) {
        serial_debug_print("[rtsx] Karte entnommen.\n");
        karte_vergessen(s);
    }
}

void rtsx_tick(void) {
    if (!slot_anzahl) return;
    uint64_t jetzt = timer_get_ticks();
    if (jetzt < letzter_tick + 50) return;
    letzter_tick = jetzt;
    static int vorher[RTSX_MAX_LAUFWERKE];
    for (int i = 0; i < RTSX_MAX_LAUFWERKE; i++) {
        struct rtsx_slot* s = &slots[i];
        if (!s->belegt) continue;
        int da = (rd32(s, BIPR) & SD_EXIST) != 0;
        if (da && !s->karte && vorher[i]) continue;   /* gescheiterte Einrichtung nicht dauernd wiederholen */
        if (!da && !s->karte) { vorher[i] = 0; continue; }
        karte_pruefen(s, i);
        vorher[i] = da;
    }
}

static const char* chipname(uint16_t pid) {
    switch (pid) {
    case 0x5227: return "Realtek RTS5227";
    case 0x522A: return "Realtek RTS522A";
    case 0x5209: return "Realtek RTS5209";
    case 0x5229: return "Realtek RTS5229";
    case 0x5249: return "Realtek RTS5249";
    case 0x524A: return "Realtek RTS524A";
    case 0x525A: return "Realtek RTS525A";
    case 0x5260: return "Realtek RTS5260";
    case 0x5261: return "Realtek RTS5261";
    case 0x5228: return "Realtek RTS5228";
    case 0x5264: return "Realtek RTS5264";
    case 0x5286: return "Realtek RTL8402";
    case 0x5287: return "Realtek RTL8411B";
    case 0x5289: return "Realtek RTL8411";
    default: return 0;
    }
}

void rtsx_init(void) {
    memset(slots, 0, sizeof(slots));
    slot_anzahl = 0;
    int nr_unbekannt = 0;
    for (int i = 0; i < pci_geraete_anzahl(); i++) {
        struct pci_device* d = pci_geraet_get(i);
        if (!d || d->vendor_id != 0x10EC) continue;
        const char* cn = chipname(d->device_id);
        if (!cn) continue;
        if (d->device_id != 0x5227 && d->device_id != 0x522A) {
            char info[80]; int p = 0;
            text_an(info, &p, cn); text_an(info, &p, " (PCI 10EC:");
            const char* hx = "0123456789ABCDEF";
            for (int k = 12; k >= 0; k -= 4) info[p++] = hx[(d->device_id >> k) & 15];
            text_an(info, &p, "), Treiber fehlt noch"); info[p] = 0;
            char tn[8]; tn[0] = 'r'; tn[1] = 't'; tn[2] = 'x'; tn[3] = 'x'; tn[4] = (char)('0' + (nr_unbekannt++ % 10)); tn[5] = 0;
            treiber_eintragen(tn, "-", info, TR_KEIN_TREIBER, TK_LAUFWERKCONTROLLER);
            continue;
        }
        if (slot_anzahl >= RTSX_MAX_LAUFWERKE) break;
        uint64_t phys = pci_bar_mmio_adresse(d, 0);
        if (!phys) continue;
        struct rtsx_slot* s = &slots[slot_anzahl];
        memset(s, 0, sizeof(*s));
        s->dev = d; s->pid = d->device_id;
        s->tname[0] = 'r'; s->tname[1] = 't'; s->tname[2] = 's'; s->tname[3] = (char)('0' + slot_anzahl); s->tname[4] = 0;
        { int p = 0; text_an(s->name, &p, cn); s->name[p] = 0; }
        uint16_t cmd = pci_read16(d->bus, d->device, d->function, 0x04);
        pci_write16(d->bus, d->device, d->function, 0x04, (uint16_t)((cmd | 0x06 | 0x400)));   /* Speicher + Bus-Master, INTx aus */
        mmio_mappen(phys, 0x1000);
        s->reg = (volatile uint8_t*)(uintptr_t)phys;
        if (rd32(s, BIPR) == 0xFFFFFFFFu) continue;
        s->cmdseite = (uint8_t*)dma_alloc_page();
        int ok = s->cmdseite != 0;
        for (int k = 0; ok && k < SEITEN; k++) { s->seite[k] = (uint8_t*)dma_alloc_page(); if (!s->seite[k]) ok = 0; }
        if (!ok) { serial_debug_print("[rtsx] Kein DMA-Speicher.\n"); continue; }
        memset(s->cmdseite, 0, 4096);
        s->belegt = 1;
        if (chip_einrichten(s) != 0) {
            serial_debug_print("[rtsx] Chip-Einrichtung fehlgeschlagen.\n");
            char info[80]; int p = 0;
            text_an(info, &p, s->name); text_an(info, &p, ", Einrichtung fehlgeschlagen (Stufe "); zahl_an(info, &p, (uint64_t)s->stufe); text_an(info, &p, ")"); info[p] = 0;
            treiber_eintragen(s->tname, "1.0", info, TR_FEHLER, TK_LAUFWERKCONTROLLER);
            s->belegt = 0;
            continue;
        }
        pci_beanspruchen(d);
        slot_anzahl++;
    }
    for (int i = 0; i < slot_anzahl; i++) eintrag(&slots[i]);
    if (slot_anzahl) serial_debug_print("[rtsx] Realtek-Kartenleser eingerichtet.\n");
}
