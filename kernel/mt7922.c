/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "mt7922.h"
#include "pci.h"
#include "vmm.h"
#include "serial.h"
#include "string.h"
#include "dma.h"
#include "timer.h"
#include "netdev.h"
#include "wlan80211.h"
#include "smp_lock.h"
#include "task.h"

/* 1 = Aufruf aus der Hintergrund-Task (wlan_ui.c): beim Warten die Kernel-Sperre freigeben, damit die Oberflaeche weiterlaeuft */
int mt7922_kooperativ = 0;

#define MT_VENDOR_ID_MEDIATEK 0x14C3
#define MT7922_DEVICE_ID      0x0616

/* ─── Register — 1:1 aus regs.h/mt792x_regs.h des Linux-mt76-Treibers
 * (siehe mt7922.h fuer die genaue Fundstelle). Nur die fuer Schritt 1
 * gebrauchten. */

/* Chip-Identifikation — weit ausserhalb jeder normalen BAR-Groesse,
 * deshalb NUR ueber das L1-Remap-Fenster erreichbar (siehe unten). */
#define MT_HW_CHIPID 0x70010200
#define MT_HW_REV    0x70010204
#define MT_HW_BOUND  0x70010020

/* L1-Remap-Fenster selbst — DAS liegt innerhalb der normalen BAR
 * (MT_INFRA_CFG_BASE = 0xFE000, regs.h), wird also ganz normal direkt
 * per MMIO angesprochen, nicht ueber sich selbst umgeleitet. */
#define MT_INFRA_CFG_BASE  0xFE000u
#define MT_HIF_REMAP_L1    (MT_INFRA_CFG_BASE + 0x24Cu)
#define MT_HIF_REMAP_BASE_L1 0x40000u

/* ─── Schritt 3: WFSYS-Reset + WFDMA-Ringe ───
 * Alle folgenden Register/Konstanten 1:1 aus vom Nutzer hochgeladenen
 * echten Treiberdateien uebernommen (mt792x_regs.h, mt792x_dma.c,
 * mt7921/{mt7921.h,pci.c}, dma.h, mt76_connac_mcu.{c,h}) -- siehe
 * WLAN_STATUS.md fuer die genaue Herkunft jeder Datei. */

/* WFSYS-Subsystem-Reset (mt792x_wfsys_reset_default(), CONNAC2-Zweig --
 * MT7922 ist CONNAC2, deshalb 0x18000140 statt 0x7c000140). Muss laut
 * echtem Treiber VOR jeglichem WFDMA-Zugriff laufen (mt7921_pci_probe()
 * ruft mt792x_wfsys_reset() klar vor mt7921_dma_init() auf). */
#define MT_WFSYS_RESET_ADDR   0x18000140u
#define WFSYS_SW_RST_B        (1u << 0)
#define WFSYS_SW_INIT_DONE    (1u << 4)

/* MDP (Packet-Processor)-Basis (mt7921/regs.h: MT_MDP_BASE) -- wie
 * MT_WFSYS_RESET_ADDR weit ausserhalb der gemappten BAR0-Seite, deshalb
 * ueber das L1-Remap-Fenster gelesen/geschrieben (Schritt 7, siehe
 * mt7922_wfdma_init()). */
#define MT_MDP_DCR0                  0x820cd000u
#define MT_MDP_DCR0_RX_HDR_TRANS_EN  (1u << 19)

/* WFDMA0 -- Basis 0xd4000 (mt792x_regs.h). Anders als der WFSYS-Reset
 * oben liegt diese Basis UNTER 0x100000 und ist deshalb (wie schon das
 * L1-Remap-Register selbst bei 0xFE000, Schritt 1) direkt per normalem
 * MMIO erreichbar -- KEIN L1-Remap noetig (siehe __mt7921_reg_addr() im
 * echten Treiber: "if (addr < 0x100000) return addr;"). */
#define MT_WFDMA0(ofs)            (0xd4000u + (ofs))
#define MT_WFDMA0_RST             MT_WFDMA0(0x100)
#define MT_WFDMA0_RST_LOGIC_RST         (1u << 4)
#define MT_WFDMA0_RST_DMASHDL_ALL_RST   (1u << 5)
#define MT_WFDMA0_GLO_CFG         MT_WFDMA0(0x208)
#define MT_WFDMA0_GLO_CFG_TX_DMA_EN        (1u << 0)
#define MT_WFDMA0_GLO_CFG_TX_DMA_BUSY      (1u << 1)
#define MT_WFDMA0_GLO_CFG_RX_DMA_EN        (1u << 2)
#define MT_WFDMA0_GLO_CFG_RX_DMA_BUSY      (1u << 3)
#define MT_WFDMA0_GLO_CFG_TX_WB_DDONE      (1u << 6)
#define MT_WFDMA0_GLO_CFG_FIFO_DIS_CHECK   (1u << 11)
#define MT_WFDMA0_GLO_CFG_FIFO_LITTLE_ENDIAN (1u << 12)
#define MT_WFDMA0_GLO_CFG_RX_WB_DDONE      (1u << 13)
#define MT_WFDMA0_GLO_CFG_CSR_DISP_BASE_PTR_CHAIN_EN (1u << 15)
#define MT_WFDMA0_GLO_CFG_OMIT_RX_INFO_PFET2 (1u << 21)
#define MT_WFDMA0_GLO_CFG_OMIT_TX_INFO     (1u << 28)
#define MT_WFDMA0_GLO_CFG_CLK_GAT_DIS      (1u << 30)
#define MT_WFDMA0_GLO_CFG_DMA_SIZE_SHIFT   4u  /* GENMASK(5,4) */
#define MT_WFDMA0_RST_DTX_PTR     MT_WFDMA0(0x20c)
#define MT_WFDMA0_PRI_DLY_INT_CFG0 MT_WFDMA0(0x2f0)
#define MT_MCU2HOST_SW_INT_ENA    MT_WFDMA0(0x1f4)
#define MT_MCU_CMD_WAKE_RX_PCIE   (1u << 0)

/* Ring-Basisadressen (mt792x_regs.h) -- Register jedes einzelnen Rings
 * liegen bei Basis + qid*MT_RING_SIZE (dma.h: MT_RING_SIZE=0x10), Feld-
 * reihenfolge innerhalb dieser 16 Byte (desc_base/ring_cnt/cpu_idx/
 * dma_idx je 4 Byte) folgt dem seit vielen mt76-Chipgenerationen
 * identischen, oeffentlich dokumentierten PDMA-Schema -- nicht woertlich
 * aus einer hochgeladenen Datei bestaetigt (struct mt76_queue_regs war
 * nicht dabei), aber mit sehr hoher Sicherheit korrekt. Falls Schritt 4
 * (echter MCU-Befehlsaustausch) auf echter Hardware haengt, ist dies die
 * erste Stelle zum Gegenpruefen. */
#define MT_TX_RING_BASE           MT_WFDMA0(0x300)
#define MT_RX_EVENT_RING_BASE     MT_WFDMA0(0x500)
#define MT_RING_SIZE              0x10u
#define MT_RING_REG_DESC_BASE     0x00u
#define MT_RING_REG_RING_CNT      0x04u
#define MT_RING_REG_CPU_IDX       0x08u
#define MT_RING_REG_DMA_IDX       0x0Cu

/* Queue-IDs (mt7921/mt7921.h: enum mt7921_txq_id/rxq_id) -- Schritt 3
 * nur den MCU-Pfad, Schritt 5 (siehe unten) ergaenzt den Datenpfad
 * (Band0). WICHTIG, per echtem enum bestaetigt: MT7921_TXQ_BAND0=0 UND
 * MT7921_RXQ_MCU_WM=0 sind DIESELBE Zahl -- das ist kein Widerspruch,
 * weil TX- und RX-Ringe unterschiedliche Basisadressen benutzen (siehe
 * MT_TX_RING_BASE vs. MT_RX_EVENT_RING_BASE/MT_RX_DATA_RING_BASE
 * unten) und die qid nur INNERHALB der jeweiligen Basis eindeutig sein
 * muss, nicht global. */
#define MT7921_TXQ_FWDL           16
#define MT7921_TXQ_MCU_WM         17
#define MT7921_RXQ_MCU_WM         0

#define MT7921_TX_MCU_RING_SIZE   256
#define MT7921_TX_FWDL_RING_SIZE  128
#define MT7921_RX_MCU_RING_SIZE   8
/* Zweiter Empfangsring der Firmware (mt7921_dma_init(): MT_RXQ_MCU_WA, Ring 4 bei MT_WFDMA0(0x540), "has_mcu_wa" gilt fuer MT7921/MT7922):
 * TX-Done-/TXFREE-Meldungen und Firmware-Ereignisse. Ohne diesen Ring konnte der Chip sie nirgends ablegen. */
#define MT_RX_WA_RING_BASE        MT_WFDMA0(0x540)
#define MT7921_RX_MCU_WA_RING_SIZE 256
#define MT7922_WA_RX_BUF_SIZE     2048u
#define MT7922_MCU_RX_BUF_SIZE    2048u /* grosszuegiger Puffer je RX-Deskriptor fuer MCU-Antworten/Events */

/* ─── Schritt 5: Band0-Datenpfad-Ringe ───
 * Register/Konstanten diesmal aus einer vom Nutzer gezielt
 * nachgeforderten vierten Datei (mt7921/regs.h, die MT7921/MT7922-
 * spezifische Registerdatei -- getrennt von der chipfamilien-weiten
 * mt792x_regs.h aus Schritt 3, dort fehlte MT_RX_DATA_RING_BASE) sowie
 * aus mt7921_dma_init() in pci.c (bereits hochgeladen, Schritt 3) fuer
 * den genauen Ablauf. */
#define MT7921_TXQ_BAND0          0
#define MT7921_RXQ_BAND0          0
#define MT7921_TX_RING_SIZE       2048
#define MT7921_RX_RING_SIZE       1536
#define MT_RX_DATA_RING_BASE      MT_WFDMA0(0x520)
#define MT_WFDMA0_TX_RING0_EXT_CTRL MT_WFDMA0(0x600)

/* MT_RX_BUF_SIZE selbst stand in keiner hochgeladenen Datei (lebt im
 * mt76-Kernstueck mt76.h, das nicht hochgeladen wurde) -- anders als
 * die Registeradressen oben ist das aber reine SOFTWARE-Pufferwahl
 * (wie schon MT7922_MCU_RX_BUF_SIZE oben), keine Hardware-Vorgabe:
 * ein zu kleiner Wert wuerde nur groessere Rahmen abschneiden, kein
 * Hardware-Fehlverhalten. 2048 ist der in der mt76-Familie ueblich
 * verwendete Wert (deckt reguläre 802.11/Ethernet-Rahmen bequem ab). */
#define MT7922_DATA_RX_BUF_SIZE   2048u

/* ─── Schritt 6a: TxWI (Hardware-TX-Deskriptor fuer Datenrahmen) ───
 * ANDERE Kopf-Ebene als der MCU-Kommando-Kopf aus Schritt 4 (der nur
 * fuer MCU_CMD_*-Kommandos gilt) -- das hier ist der Kopf, den JEDER
 * ueber den Band0-TX-Ring geschickte echte 802.11-Rahmen (Management
 * UND Daten) zusaetzlich braucht. Diesmal nicht aus einer hochgeladenen
 * Datei, sondern per `curl` DIREKT von raw.githubusercontent.com
 * geholt (mt76_connac_mac.c -- der Dateiname der .c-Datei weicht vom
 * Header mt76_connac2_mac.h ab, reiner Namens-Historie-Zufall im
 * echten Kernelbaum) und `mt7921/mac.c` -- funktioniert genauso
 * zuverlaessig wie ein Nutzer-Upload, da hier die rohe Datei gelesen
 * wird, nicht die (laut frueherer Sitzung unzuverlaessige) KI-
 * Zusammenfassung von WebFetch. Alle Feldnamen/-masken 1:1 aus
 * mt76_connac2_mac.h (bereits vorher hochgeladen), die Kombinationslogik
 * 1:1 aus `mt76_connac2_mac_write_txwi()`/`_80211()`.
 *
 * BEWUSSTE VEREINFACHUNGEN gegenueber dem echten Treiber (bislang kein
 * Rate-Control/AMPDU/WMM in diesem Projekt, siehe wlan80211.h):
 *   - Feste, niedrigste Rate (1 MBit/s CCK, Rate-Modus 0, Index 0) fuer
 *     JEDEN Rahmen (MT_TXD2_FIX_RATE immer gesetzt) -- langsam, aber
 *     unabhaengig von jeder HT/VHT/HE-Faehigkeitsaushandlung, die
 *     dieser Treiber ohnehin nicht implementiert.
 *   - Immer dieselbe feste Sende-Queue MT_LMAC_ALTX0 (keine WMM/AC-
 *     Unterscheidung, passt zu wlan80211.h: "kein QoS (802.11e)").
 *   - Fester WLAN-Index 0 (genau ein Stations-Eintrag/WTBL-Zeile fuer
 *     den gesamten Treiber -- ausreichend fuer "mit genau einem Access
 *     Point verbunden", siehe wlan80211.h-Vereinfachung "nur
 *     Infrastruktur-Modus"). Der zugehoerige WTBL/STA_REC-Firmware-
 *     Eintrag selbst ist noch NICHT Teil dieses Schritts (Schritt 7). */
#define MT7922_TXWI_SIZE          32u  /* 8 x 32-Bit-Wort, wie Schritt 4s txd[8] */
#define MT7922_WLAN_IDX           0u   /* Platzhalter -- echter WTBL-Eintrag folgt in Schritt 7 */

/* Groesster von wlan80211.c ueberhaupt erzeugter Rahmen (802.11-Kopf +
 * LLC/SNAP + Ethernet-MTU-Nutzlast, keine Fragmentierung/AMSDU laut
 * wlan80211.h) liegt weit unter 2048 Byte -- derselbe grosszuegige
 * Wert wie schon bei den RX-Puffern (MT7922_DATA_RX_BUF_SIZE). */
#define MT7922_TX_FRAME_MAX       2048u
#define MT7922_TXP_SIZE           32u  /* mt76_connac_hw_txp: msdu_id[4] (8 B) + ptr[2] {buf0,len0,len1,buf1} (24 B) */
#define MT7922_TX_BUF_SIZE        (MT7922_TXWI_SIZE + MT7922_TXP_SIZE + MT7922_TX_FRAME_MAX)

/* Zusaetzliche TXD-Feldmasken (mt76_connac2_mac.h) -- MT_TXD0_* und
 * MT_TXD1_LONG_FORMAT/MT_HDR_FORMAT_CMD stehen bereits im Schritt-4-
 * Block weiter unten (MCU-Kommando-Kopf) und werden hier mitbenutzt,
 * nicht doppelt definiert. */
#define MT_TXD1_HDR_FORMAT   0x00030000u /* GENMASK(17,16) */
#define MT_TXD1_HDR_INFO     0x0000F800u /* GENMASK(15,11) */
#define MT_TXD1_WLAN_IDX     0x000003FFu /* GENMASK(9,0) */
#define MT_HDR_FORMAT_802_11 2u

#define MT_TXD2_FIX_RATE     (1u << 31)
#define MT_TXD2_HTC_VLD      (1u << 13)
#define MT_TXD2_MULTICAST    (1u << 10)
#define MT_TXD2_FRAME_TYPE   0x00000030u /* GENMASK(5,4) */
#define MT_TXD2_SUB_TYPE     0x0000000Fu /* GENMASK(3,0) */

#define MT_TXD3_REM_TX_COUNT 0x0000F800u /* GENMASK(15,11) */

#define MT_TXD6_FIXED_BW     (1u << 2)

#define MT_TX_TYPE_CT        0u /* enum tx_pkt_type: normaler Host->Chip-Pfad */
#define MT_LMAC_ALTX0        0x10u /* enum: feste "andere TX"-Queue, keine WMM/AC-Unterscheidung */

/* Deskriptorformat -- 1:1 struct mt76_desc (dma.h): vier 32-Bit-Felder,
 * 16 Byte, 4-Byte-ausgerichtet. */
struct mt7922_desc {
    uint32_t buf0;
    uint32_t ctrl;
    uint32_t buf1;
    uint32_t info;
};
#define MT_DMA_CTL_SD_LEN0     0x3FFF0000u /* GENMASK(29,16) */
#define MT_DMA_CTL_SD_LEN0_SHIFT 16u
#define MT_DMA_CTL_LAST_SEC0   (1u << 30)
#define MT_DMA_CTL_DMA_DONE    (1u << 31)

/* Ein einzelner MCU-Ring (TX MCU_WM, TX FWDL oder RX MCU-Events) -- eigene
 * Deskriptor-Seite + (nur RX) eigene Datenpuffer, je Ring ein eigener
 * Schreib-/Lesezeiger fuer Schritt 4. */
struct mt7922_ring {
    struct mt7922_desc* deskriptoren; /* DMA-Speicher, dma_alloc() */
    uint8_t** puffer;                 /* nur RX: ein Datenpuffer je Deskriptor */
    uint16_t anzahl;
    uint16_t naechster;                /* naechster von uns zu benutzender/gefuellter Index */
};

struct mt7922_karte {
    uint8_t* mmio_basis;
    uint32_t chip_id;
    uint32_t revision;
    struct mt7922_ring tx_mcu;
    struct mt7922_ring tx_fwdl;
    struct mt7922_ring rx_mcu;
    struct mt7922_ring rx_wa;      /* MCU_WA-Ring (Ring 4) */
    struct mt7922_ring tx_band0;
    struct mt7922_ring rx_band0;
    int wfdma_bereit;
    int datenpfad_bereit;
    struct wlan80211_karte wlan;   /* Schritt 7 -- Anbindung an wlan80211.c */
};

static struct mt7922_karte g_karte;
static int g_vorhanden = 0;

/* Zaehler fuer die Anzeige unter WLAN -> Details (Fehlersuche an echter Hardware) */
static struct {
    uint32_t antw_ueber_daten, tx_gesperrt, tx, kanal_ok, kanal_fehl, mcu_antw_ok, mcu_antw_zeit;
    uint32_t rx_roh, rx_gut, rx_verworfen;
    const char* letzter_grund;
    uint32_t lp_direkt_vor, lp_direkt_nach, lp_l1_vor, lp_l1_nach, chip_id_roh, bar_phys_lo, besitz_weg;
    uint32_t besitz_versuche, rettung;   /* rettung: Bit0 = WF-Reset, Bit1 = FLR, Bit2 = kompletter zweiter Anlauf */
    uint32_t conn[4];                      /* CONN_ON_MISC: vor Restart, nach Restart, nach Patch, nach RAM */
    uint32_t wa_rx, wa_evt, wa_typ;        /* MCU_WA-Ring: Meldungen gesamt, davon Firmware-Antworten, letzte Paketart */
    uint32_t wf_lpcr_vor, wf_lpcr_nach, swdef_vorher, wf_besitz_ok;   /* zweiter Besitz-Handshake (TOP LPCR), Betriebsart-Register */
    const char* fw_schritt; int fw_wert;   /* wo der ROM-Patch-Download scheiterte */
    const char* fw_schritt1;               /* dasselbe fuer den ERSTEN Anlauf, falls ein zweiter folgte */
    /* Patch-Schritte (0x7FFFFFFF = nicht erreicht, -1 = keine Antwort): Semaphore-Status, Ziel-Adresse, Stuecke gesendet/gesamt, Finish-Status, Release-Status */
    int pa_sem, pa_init, pa_chunks, pa_chunks_soll, pa_finish, pa_release;
    uint16_t pci[6];   /* Kommando vorher/nachher, PMCSR vorher/nachher, Link-Control vorher/nachher (siehe pci_geraet_aufwecken) */
} g_diag;

/* Ehrlicher Zustand fuer den Geraete-Manager: die ERSTE fehlgeschlagene Stufe (0 = alles ok). */
static int g_stufe_fehler = 0;
static void stufe_fehler(int stufe) { if (!g_stufe_fehler) g_stufe_fehler = stufe; }
enum { MT_F_BESITZ = 1, MT_F_RESET, MT_F_DMA, MT_F_PATCH, MT_F_RAM, MT_F_FW_FEHLT };
const char* mt7922_zustand_text(void) {
    switch (g_stufe_fehler) {
    case MT_F_BESITZ: return "MediaTek MT7922 erkannt, antwortet nicht (Treiber-Besitz wird nicht uebergeben)";
    case MT_F_RESET:  return "MediaTek MT7922 erkannt, Chip-Reset ohne Antwort";
    case MT_F_DMA:    return "MediaTek MT7922 erkannt, DMA-Ringe nicht anlegbar";
    case MT_F_PATCH:  return "MediaTek MT7922: ROM-Patch wurde vom Chip nicht angenommen";
    case MT_F_RAM:    return "MediaTek MT7922: Firmware (RAM-Code) wurde vom Chip nicht angenommen";
    case MT_F_FW_FEHLT: return "MediaTek MT7922: Firmwaredateien nicht eingebunden";
    default: return 0;
    }
}

static uint32_t reg_r32(uint32_t offset) {
    return *(volatile uint32_t*)(g_karte.mmio_basis + offset);
}
static void reg_w32(uint32_t offset, uint32_t wert) {
    *(volatile uint32_t*)(g_karte.mmio_basis + offset) = wert;
}

/* ─── L1-Remap-Zugriff ───
 * 1:1 nachgebaut aus mt7921_reg_map_l1()/mt7921_l1_rr() (mt7921.h):
 * die oberen 16 Bit der gewuenschten (chip-internen, weit ausserhalb
 * der BAR liegenden) Adresse werden ins MT_HIF_REMAP_L1-Register
 * geschrieben — danach ist genau diese 64-KB-Seite unter der festen
 * BAR-Adresse MT_HIF_REMAP_BASE_L1 sichtbar, adressiert ueber die
 * unteren 16 Bit der urspruenglichen Adresse. Der lesende Zugriff nach
 * dem Schreiben (im Original explizit kommentiert "use read to push
 * write") stellt sicher, dass der Registerschreibvorgang wirklich bei
 * der Hardware angekommen ist, bevor die eigentliche Adresse benutzt
 * wird — bei reinem MMIO ohne Posted-Write-Pufferungsprobleme bei uns
 * vermutlich unkritisch, aber schadet nicht und haelt sich exakt an
 * die Vorlage. */
/* ─── Treiber-Besitz (Low-Power-Handshake) ───
 * mt792xe_mcu_drv_pmctrl(): Der Chip startet im "Firmware-Besitz" (Schlafzustand). Vor jedem anderen
 * Zugriff muss der Treiber ihn uebernehmen: MT_CONN_ON_LPCTL (0x7c060010, ueber die feste Abbildung
 * der Registerseite 0x7c060000 -> BAR-Offset 0xe0000, also direkt bei 0xe0010) bekommt
 * PCIE_LPCR_HOST_CLR_OWN (Bit 1); danach muss PCIE_LPCR_HOST_OWN_SYNC (Bit 2) auf 0 fallen.
 * Linux versucht das bis zu 10 Mal, je 50 ms. */
#define MT_CONN_ON_LPCTL_BAR  0xE0010u
#define PCIE_LPCR_HOST_CLR_OWN (1u << 1)
#define PCIE_LPCR_HOST_OWN_SYNC (1u << 2)
static uint32_t mt7922_l1_lesen(uint32_t addr);
static void mt7922_l1_schreiben(uint32_t addr, uint32_t wert);
/* Besitzuebergabe wie __mt792xe_mcu_drv_pmctrl() (mt792x_core.c): CLR_OWN schreiben, bis zu 50 ms warten, dass OWN_SYNC auf 0 faellt, bis zu
 * zehnmal. Nur die FESTE Abbildung (BAR 0xE0010) zaehlt -- genau wie Linux, wo 0x7c060000 in der Tabelle fixed_map[] steht und nie ueber
 * das L1-Fenster geht. (Frueher gab es hier einen L1-Ersatzweg; der las eine andere Seite, meldete nach einem gescheiterten Handshake
 * trotzdem "Besitz uebernommen" und liess danach alles an der schlafenden MCU scheitern.)
 * Ist OWN_SYNC schon 0, gehoert der Chip dem Treiber: dann wird NICHTS geschrieben (Linux' vorgeschaltetes SET_OWN wuerde einen wachen
 * Chip erst in den Schlaf schicken, den eine haengende MCU nicht mehr beendet). Rueckgabe 1 = Chip gehoert dem Treiber. */
/* CONN_ON_MISC (0x7c0600f0): wie bei LPCTL liegt die Seite 0x7c060000 in der festen Abbildung (BAR 0xE0000) -- dort lesen, nicht ueber L1. */
#define MT_CONN_ON_MISC_BAR 0xE00F0u
static uint32_t conn_on_misc_lesen(void) { return reg_r32(MT_CONN_ON_MISC_BAR); }

static int mt7922_treiber_besitz(void) {
    volatile uint32_t* lp = (volatile uint32_t*)(g_karte.mmio_basis + MT_CONN_ON_LPCTL_BAR);
    g_diag.lp_direkt_vor = *lp;
    g_diag.besitz_versuche = 0;
    if (!(g_diag.lp_direkt_vor & PCIE_LPCR_HOST_OWN_SYNC) && g_diag.lp_direkt_vor != 0xFFFFFFFFu) {
        g_diag.lp_direkt_nach = g_diag.lp_direkt_vor; g_diag.besitz_weg = 1; return 1;
    }
    for (int versuch = 0; versuch < 10; versuch++) {
        g_diag.besitz_versuche++;
        *lp = PCIE_LPCR_HOST_CLR_OWN;
        timer_busy_delay_ms(3);   /* Linux wartet hier 2-3 ms, wenn ASPM unterstuetzt wird */
        for (int ms = 0; ms < 50; ms++) {
            uint32_t v = *lp;
            if (v != 0xFFFFFFFFu && !(v & PCIE_LPCR_HOST_OWN_SYNC)) { g_diag.lp_direkt_nach = v; g_diag.besitz_weg = 1; return 1; }
            timer_busy_delay_ms(1);
        }
    }
    g_diag.lp_direkt_nach = *lp;
    /* nur zur Anzeige: wie sieht dieselbe Adresse ueber das L1-Fenster aus? (zaehlt NICHT als Besitz) */
    g_diag.lp_l1_vor = mt7922_l1_lesen(0x7c060010u);
    return 0;
}

static uint32_t mt7922_reg_map_l1(uint32_t addr) {
    uint32_t offset = addr & 0xFFFFu;
    uint32_t basis  = (addr >> 16) & 0xFFFFu;
    /* mt76_rmw_field(MT_HIF_REMAP_L1, GENMASK(15,0), base): nur die unteren 16 Bit setzen, die oberen bleiben, wie sie sind. */
    reg_w32(MT_HIF_REMAP_L1, (reg_r32(MT_HIF_REMAP_L1) & 0xFFFF0000u) | basis);
    (void)reg_r32(MT_HIF_REMAP_L1);   /* "use read to push write", siehe oben */
    return MT_HIF_REMAP_BASE_L1 + offset;
}

static uint32_t mt7922_l1_lesen(uint32_t addr) {
    return reg_r32(mt7922_reg_map_l1(addr));
}
static void mt7922_l1_schreiben(uint32_t addr, uint32_t wert) {
    reg_w32(mt7922_reg_map_l1(addr), wert);
}

/* Gleiche Vorgehensweise wie bei rtl8822be.c/ath5k.c: MMIO-Bereich
 * seitenweise als "nicht zwischenspeicherbar" abbilden. */
static void mmio_bereich_mappen(uint64_t phys_basis, uint64_t groesse) {
    uint64_t start = phys_basis & ~0xFFFULL;
    uint64_t ende = (phys_basis + groesse + 0xFFF) & ~0xFFFULL;
    for (uint64_t addr = start; addr < ende; addr += 0x1000ULL) {
        vmm_map_page(addr, addr, PTE_PRESENT | PTE_WRITABLE | PTE_NOCACHE | PTE_WRITETHROUGH);
    }
}

static void hex32_anhaengen(char* puffer, int* p, uint32_t wert) {
    const char* hex = "0123456789ABCDEF";
    for (int nib = 7; nib >= 0; nib--) puffer[(*p)++] = hex[(wert >> (nib * 4)) & 0xF];
}

/* ─── Schritt 3a: WFSYS-Subsystem-Reset ───
 * 1:1 mt792x_wfsys_reset_default() (mt792x_dma.c): Reset-Bit loeschen,
 * 50ms warten, Reset-Bit setzen, dann mit Timeout auf "Init fertig"
 * pollen. MT7922 ist CONNAC2 -> Registeradresse 0x18000140, per
 * L1-Remap erreicht (liegt weit ausserhalb 0x100000). Muss laut echtem
 * Treiber VOR jedem WFDMA-Zugriff laufen. */
static int mt7922_wfsys_reset(void) {
    mt7922_l1_schreiben(MT_WFSYS_RESET_ADDR,
                        mt7922_l1_lesen(MT_WFSYS_RESET_ADDR) & ~WFSYS_SW_RST_B);
    timer_busy_delay_ms(50);
    mt7922_l1_schreiben(MT_WFSYS_RESET_ADDR,
                        mt7922_l1_lesen(MT_WFSYS_RESET_ADDR) | WFSYS_SW_RST_B);

    /* Original pollt mit __mt76_poll_msec (500ms Gesamt-Timeout) --
     * hier 1ms-Schritte bis 500 Versuche, gleiche Zeitspanne. */
    for (int versuch = 0; versuch < 500; versuch++) {
        if (mt7922_l1_lesen(MT_WFSYS_RESET_ADDR) & WFSYS_SW_INIT_DONE) return 1;
        timer_busy_delay_ms(1);
    }
    return 0;
}

/* Schreibt die drei Register eines einzelnen Rings (Basis+qid*0x10):
 * physische Deskriptor-Adresse, Anzahl Deskriptoren, CPU-Index auf 0
 * zuruecksetzen (siehe Kommentar bei MT_RING_REG_* oben zur Unsicherheit
 * bei der Feldreihenfolge). */
static void mt7922_ring_register_schreiben(uint32_t ring_basis, int qid,
                                            uint32_t deskriptor_phys, uint16_t anzahl) {
    uint32_t regs = ring_basis + (uint32_t)qid * MT_RING_SIZE;
    reg_w32(regs + MT_RING_REG_DESC_BASE, deskriptor_phys);
    reg_w32(regs + MT_RING_REG_RING_CNT, anzahl);
    reg_w32(regs + MT_RING_REG_CPU_IDX, 0);
}

/* Legt Deskriptor-Seite (+ bei RX-Ringen Datenpuffer) fuer einen Ring an
 * und traegt ihn in die Hardware-Register ein. Gibt 0 zurueck und laesst
 * den Ring leer, falls die Speicherreservierung fehlschlaegt (dma_alloc/
 * dma_alloc_page koennen 0 liefern, siehe dma.h) -- Aufrufer MUSS das
 * pruefen, genau wie an jeder anderen Stelle, die dma_alloc() benutzt. */
static int mt7922_ring_anlegen(struct mt7922_ring* ring, uint32_t ring_basis, int qid,
                                uint16_t anzahl, int mit_puffern, uint32_t puffer_groesse) {
    /* Zweiter Anlauf (Rettung nach einem Fehlschlag): schon reservierte Speicherbloecke wiederverwenden (dma_alloc() gibt nie frei). */
    int wiederverwenden = (ring->deskriptoren != 0 && ring->anzahl == anzahl);
    if (!wiederverwenden) {
        memset(ring, 0, sizeof(*ring));
        ring->deskriptoren = (struct mt7922_desc*)dma_alloc(sizeof(struct mt7922_desc) * anzahl, 16);
        if (!ring->deskriptoren) return 0;
    }
    memset(ring->deskriptoren, 0, sizeof(struct mt7922_desc) * anzahl);
    ring->anzahl = anzahl;
    ring->naechster = 0;

    if (mit_puffern) {
        if (!wiederverwenden) {
            ring->puffer = (uint8_t**)dma_alloc(sizeof(uint8_t*) * anzahl, 8);
            if (!ring->puffer) return 0;
        }
        for (uint16_t i = 0; i < anzahl; i++) {
            if (!wiederverwenden) ring->puffer[i] = (uint8_t*)dma_alloc(puffer_groesse, 4);
            if (!ring->puffer[i]) return 0;
            uint32_t buf_phys = dma_phys(ring->puffer[i]);
            /* RX-Deskriptor vorab mit Pufferadresse + Laenge befuellen,
             * DMA_DONE(31) zunaechst 0 -- Hardware setzt es beim
             * Empfang, Schritt 4 wertet das dann aus. */
            ring->deskriptoren[i].buf0 = buf_phys;
            ring->deskriptoren[i].ctrl = (puffer_groesse << MT_DMA_CTL_SD_LEN0_SHIFT) & MT_DMA_CTL_SD_LEN0;
        }
    }

    mt7922_ring_register_schreiben(ring_basis, qid, dma_phys(ring->deskriptoren), anzahl);
    /* RX-Ring SCHARF schalten: Die Hardware darf nur Deskriptoren im Bereich [DMA_IDX, CPU_IDX) fuellen.
     * Bei CPU_IDX = DMA_IDX = 0 (Ausgangslage) ist der Ring aus Sicht des Chips leer -- es kaeme nie ein
     * Rahmen oder eine Firmware-Antwort an. mt76_dma_rx_fill() setzt CPU_IDX auf anzahl-1 (ein Platz bleibt frei). */
    if (mit_puffern && ring_basis != MT_TX_RING_BASE)
        reg_w32(ring_basis + (uint32_t)qid * MT_RING_SIZE + MT_RING_REG_CPU_IDX, (uint32_t)(anzahl - 1));
    return 1;
}

/* ─── Schritt 3b: WFDMA-Ringe (nur MCU-Pfad: TX MCU_WM, TX FWDL,
 * RX MCU-Events) ───
 * 1:1 Ablauf aus mt7921_dma_init()/mt792x_dma_enable() (nicht-MT7928-
 * Zweig, da unser Chip MT7922 ist): DMA aus, Ringe anlegen, ausgewaehlte
 * GLO_CFG-Bits setzen, DMA an. Band0-Daten-TX/RX-Ringe (viel groesser,
 * fuer echten WLAN-Datenverkehr) sind bewusst NICHT Teil dieses Schritts
 * -- fuer Firmware-Download/MCU-Kommandos (Schritt 4) unnoetig. */
static void mt7922_interrupts_sperren(void);
#define MT_PCIE_MAC_INT_ENABLE_BAR 0x10188u
#define MT_WFDMA_DUMMY_CR_BAR      0x02120u
#define MT_MCU_CMD_REG             MT_WFDMA0(0x1f0)   /* Firmware -> Host Meldungen (WAKE_RX_PCIE Bit 0, Fehler Bit 1..5, NORMAL_STATE Bit 5); Linux quittiert durch Zurueckschreiben */
#define MT_HOST_INT_STA_REG        MT_WFDMA0(0x200)
#define MT_WF_RFCR_BAR             0x21400u           /* MT_WF_RFCR(0) = 0x820e5000, feste Abbildung -> BAR 0x21400 */
#define MT_WF_RFCR_DROP_OTHER_BEACON_BIT (1u << 11)
/* Empfangsfilter weit oeffnen (wie mt7921_configure_filter beim Scannen): nur FCS-Fehler (Bit 1) und Steuerrahmen (CTL_RSV/CTS/RTS, Bits 13-15) bleiben
 * verworfen; Adresse-2/3-Pruefung, fremde Beacons, fremde BSS, Broadcast usw. werden durchgelassen. Die Firmware setzt das Register bei Kanalwechsel/
 * BSS-Anlage zurueck, deshalb vor jedem Scan neu. */
#define MT_WF_RFCR_OFFEN_WERT 0x0000E002u
static uint32_t g_dbg_rfcr_zaehler = 0, g_dbg_rfcr_gefunden = 0;
static void mt7922_rx_filter_oeffnen(void);
static uint32_t g_dbg_mcu_cmd_erst = 0, g_dbg_mcu_cmd_or = 0, g_dbg_int_sta = 0, g_dbg_rfcr_vor = 0, g_dbg_rfcr_nach = 0;
static int g_dbg_mcu_cmd_n = 0;
/* Wie mt792x_irq_tasklet(): MT_MCU_CMD lesen und durch Zurueckschreiben quittieren. */
static void mcu_cmd_quittieren(void) {
    uint32_t v = reg_r32(MT_MCU_CMD_REG);
    if (!v) return;
    reg_w32(MT_MCU_CMD_REG, v);
    if (!g_dbg_mcu_cmd_n) g_dbg_mcu_cmd_erst = v;
    g_dbg_mcu_cmd_or |= v; g_dbg_mcu_cmd_n++;
}
#define MT_WFDMA_NEED_REINIT       2u
static int mt7922_wfdma_init(void) {
    /* mt7921_pci_probe(): "mt76_wr(dev, MT_PCIE_MAC_INT_ENABLE, 0xff)" vor dem DMA-Aufbau. Die Leitung selbst bleibt zu (HOST_INT_ENA = 0, INTx im
     * PCI-Kommandoregister gesperrt, kein MSI), es wird also kein Interrupt zugestellt. */
    reg_w32(MT_PCIE_MAC_INT_ENABLE_BAR, 0xFFu);
    /* DMA aus, wie mt792x_dma_disable(force=true): Bits loeschen, auf
     * TX/RX_DMA_BUSY=0 warten (100 Versuche * 1ms wie im Original),
     * dann Logic-/DMASHDL-Reset toggeln. */
    reg_w32(MT_WFDMA0_GLO_CFG, reg_r32(MT_WFDMA0_GLO_CFG) &
            ~(MT_WFDMA0_GLO_CFG_TX_DMA_EN | MT_WFDMA0_GLO_CFG_RX_DMA_EN |
              MT_WFDMA0_GLO_CFG_CSR_DISP_BASE_PTR_CHAIN_EN |
              MT_WFDMA0_GLO_CFG_OMIT_TX_INFO | MT_WFDMA0_GLO_CFG_OMIT_RX_INFO_PFET2 | (1u << 27) /* OMIT_RX_INFO */));
    int busy_frei = 0;
    for (int versuch = 0; versuch < 100; versuch++) {
        if (!(reg_r32(MT_WFDMA0_GLO_CFG) & (MT_WFDMA0_GLO_CFG_TX_DMA_BUSY | MT_WFDMA0_GLO_CFG_RX_DMA_BUSY))) {
            busy_frei = 1;
            break;
        }
        timer_busy_delay_ms(1);
    }
    if (!busy_frei) {
        serial_debug_print("[mt7922] WFDMA-Deaktivierung Timeout (TX/RX_DMA_BUSY haengt).\n");
        return 0;
    }
    /* mt792x_dma_disable(): "disable dmashdl" -- Scheduler abschalten und umgehen. Ohne das kann der DMA-Scheduler
     * Sende-Ringe zurueckhalten (mt792x_dma.c). GLO_CFG_EXT0 = MT_WFDMA0(0x2b0) Bit 6; MT_DMASHDL_SW_CONTROL = 0x7c026004 Bit 28. */
    reg_w32(MT_WFDMA0(0x2b0), reg_r32(MT_WFDMA0(0x2b0)) & ~(1u << 6));
    mt7922_l1_schreiben(0x7c026004u, mt7922_l1_lesen(0x7c026004u) | (1u << 28));
    reg_w32(MT_WFDMA0_RST, reg_r32(MT_WFDMA0_RST) &
            ~(MT_WFDMA0_RST_DMASHDL_ALL_RST | MT_WFDMA0_RST_LOGIC_RST));
    reg_w32(MT_WFDMA0_RST, reg_r32(MT_WFDMA0_RST) |
            (MT_WFDMA0_RST_DMASHDL_ALL_RST | MT_WFDMA0_RST_LOGIC_RST));

    /* Ringe anlegen -- Reihenfolge/Groessen wie mt7921_dma_init(): erst
     * TX Band0 (Schritt 5, Datenpfad) samt seinem EXT_CTRL-Register,
     * dann die Schritt-3-MCU-Ringe, zuletzt RX Band0. */
    /* mit_puffern=1 (anders als die MCU-TX-Ringe oben/unten): fuer den
     * Datenpfad werden potenziell tausende Rahmen pro Sitzung verschickt
     * -- ein dma_alloc() pro Rahmen waere ein echtes Speicherleck (siehe
     * dma.h: kein Einzel-Free). Stattdessen wird je Deskriptor EIN fester
     * Puffer vorab angelegt und in mt7922_band0_roh_senden() jedes Mal
     * wiederverwendet/ueberschrieben. */
    if (!mt7922_ring_anlegen(&g_karte.tx_band0, MT_TX_RING_BASE, MT7921_TXQ_BAND0,
                             MT7921_TX_RING_SIZE, 1, MT7922_TX_BUF_SIZE)) {
        serial_debug_print("[mt7922] TX-Band0-Ring: Speicherreservierung fehlgeschlagen.\n");
        return 0;
    }
    /* 1:1 mt7921_dma_init(): "mt76_wr(dev, MT_WFDMA0_TX_RING0_EXT_CTRL, 0x4);"
     * -- Bedeutung des Werts 0x4 nicht im Detail dokumentiert vorgefunden,
     * aber woertlich aus dem echten Treiber uebernommen (kein eigener
     * Rateversuch). */
    reg_w32(MT_WFDMA0_TX_RING0_EXT_CTRL, 0x4);

    if (!mt7922_ring_anlegen(&g_karte.tx_mcu, MT_TX_RING_BASE, MT7921_TXQ_MCU_WM,
                             MT7921_TX_MCU_RING_SIZE, 0, 0)) {
        serial_debug_print("[mt7922] TX-MCU-Ring: Speicherreservierung fehlgeschlagen.\n");
        return 0;
    }
    if (!mt7922_ring_anlegen(&g_karte.tx_fwdl, MT_TX_RING_BASE, MT7921_TXQ_FWDL,
                             MT7921_TX_FWDL_RING_SIZE, 0, 0)) {
        serial_debug_print("[mt7922] TX-FWDL-Ring: Speicherreservierung fehlgeschlagen.\n");
        return 0;
    }
    if (!mt7922_ring_anlegen(&g_karte.rx_mcu, MT_RX_EVENT_RING_BASE, MT7921_RXQ_MCU_WM,
                             MT7921_RX_MCU_RING_SIZE, 1, MT7922_MCU_RX_BUF_SIZE)) {
        serial_debug_print("[mt7922] RX-MCU-Ring: Speicherreservierung fehlgeschlagen.\n");
        return 0;
    }
    /* mt7921_dma_init(): nach dem Ereignisring der MCU_WA-Ring ("Change mcu queue after firmware download"). Schlaegt nur die
     * Speicherreservierung fehl, laeuft der Rest ohne ihn weiter (rx_wa.deskriptoren bleibt 0, der Abruf ueberspringt ihn). */
    if (!mt7922_ring_anlegen(&g_karte.rx_wa, MT_RX_WA_RING_BASE, MT7921_RXQ_MCU_WM,
                             MT7921_RX_MCU_WA_RING_SIZE, 1, MT7922_WA_RX_BUF_SIZE)) {
        serial_debug_print("[mt7922] RX-MCU_WA-Ring: Speicherreservierung fehlgeschlagen (weiter ohne).\n");
        g_karte.rx_wa.deskriptoren = 0;
    }
    if (!mt7922_ring_anlegen(&g_karte.rx_band0, MT_RX_DATA_RING_BASE, MT7921_RXQ_BAND0,
                             MT7921_RX_RING_SIZE, 1, MT7922_DATA_RX_BUF_SIZE)) {
        serial_debug_print("[mt7922] RX-Band0-Ring: Speicherreservierung fehlgeschlagen.\n");
        return 0;
    }
    g_karte.datenpfad_bereit = 1;

    /* HDR_TRANS (Hardware-Kopf-Uebersetzung 802.11<->Ethernet) bewusst
     * ABSCHALTEN (mt7921/regs.h, per curl direkt von
     * raw.githubusercontent.com nachgeladen und bestaetigt -- dieselbe
     * Vorgehensweise wie fuer mt76_connac_mac.c/mt7921_mac.c in
     * Schritt 6, siehe WLAN_STATUS.md): MT_MDP_DCR0 = MT_MDP_BASE(0x820cd000),
     * Bit 19 = RX_HDR_TRANS_EN. Ohne diese Abschaltung wuerde die
     * Firmware empfangene 802.11-Rahmen selbst in Ethernet-Rahmen
     * umbauen (inkl. AMSDU-Aufsplittung) -- ein komplett anderer,
     * hier NICHT nachgebauter RX-Pfad. Mit abgeschaltetem HDR_TRANS
     * kommt immer der volle rohe 802.11-Rahmen an, passend zu
     * wlan80211.c, das exakt das erwartet (siehe
     * mt7922_rxd_ueberspringen() unten: prueft das sicherheitshalber
     * trotzdem noch einmal pro Rahmen). MT_MDP_DCR0 liegt (wie
     * MT_HW_CHIPID) weit ausserhalb der gemappten BAR0-Seite -- Zugriff
     * deshalb ueber das L1-Remap-Fenster, nicht ueber reg_r32/reg_w32. */
    mt7922_l1_schreiben(MT_MDP_DCR0, mt7922_l1_lesen(MT_MDP_DCR0) & ~MT_MDP_DCR0_RX_HDR_TRANS_EN);

    /* mt792x_dma_prefetch() (Chips ausser 7902/7925/7927/7928): je Ring (Basis << 16) | Tiefe 4. Ohne diese Werte
     * holt der Chip die Deskriptoren der Firmware-/MCU-Ringe nicht zuverlaessig. RX: Ring 0, 2, 3, 4, 5;
     * TX: Ring 0..6, 16 (FWDL), 17 (MCU_WM). TX_RINGn_EXT_CTRL = MT_WFDMA0(0x600 + 4n), RX = MT_WFDMA0(0x680 + 4n). */
    {
        static const uint16_t rx_n[] = { 0, 2, 3, 4, 5 };
        static const uint16_t rx_b[] = { 0x000, 0x040, 0x080, 0x0c0, 0x100 };
        for (int i = 0; i < 5; i++) reg_w32(MT_WFDMA0(0x680u + 4u * rx_n[i]), ((uint32_t)rx_b[i] << 16) | 4u);
        static const uint16_t tx_n[] = { 0, 1, 2, 3, 4, 5, 6, 16, 17 };
        static const uint16_t tx_b[] = { 0x140, 0x180, 0x1c0, 0x200, 0x240, 0x280, 0x2c0, 0x340, 0x380 };
        for (int i = 0; i < 9; i++) reg_w32(MT_WFDMA0(0x600u + 4u * tx_n[i]), ((uint32_t)tx_b[i] << 16) | 4u);
    }
    reg_w32(MT_WFDMA0_RST_DTX_PTR, 0xFFFFFFFFu);
    reg_w32(MT_WFDMA0_PRI_DLY_INT_CFG0, 0);

    /* GLO_CFG -- nicht-MT7928-Zweig aus mt792x_dma_enable(), DMA_SIZE=3. */
    reg_w32(MT_WFDMA0_GLO_CFG, reg_r32(MT_WFDMA0_GLO_CFG) |
            MT_WFDMA0_GLO_CFG_TX_WB_DDONE | MT_WFDMA0_GLO_CFG_FIFO_LITTLE_ENDIAN |
            MT_WFDMA0_GLO_CFG_CLK_GAT_DIS | MT_WFDMA0_GLO_CFG_OMIT_TX_INFO |
            (3u << MT_WFDMA0_GLO_CFG_DMA_SIZE_SHIFT) | MT_WFDMA0_GLO_CFG_FIFO_DIS_CHECK |
            MT_WFDMA0_GLO_CFG_RX_WB_DDONE | MT_WFDMA0_GLO_CFG_CSR_DISP_BASE_PTR_CHAIN_EN |
            MT_WFDMA0_GLO_CFG_OMIT_RX_INFO_PFET2);

    reg_w32(MT_WFDMA0_GLO_CFG, reg_r32(MT_WFDMA0_GLO_CFG) |
            MT_WFDMA0_GLO_CFG_TX_DMA_EN | MT_WFDMA0_GLO_CFG_RX_DMA_EN);

    reg_w32(MT_MCU2HOST_SW_INT_ENA, reg_r32(MT_MCU2HOST_SW_INT_ENA) | MT_MCU_CMD_WAKE_RX_PCIE);
    /* mt792x_dma_enable(): mt76_set(MT_WFDMA_DUMMY_CR, MT_WFDMA_NEED_REINIT). MT_WFDMA_DUMMY_CR = MT_MCU_WPDMA0(0x120) = Bus 0x54000120, im BAR ueber
     * die feste Abbildung 0x54000000 -> 0x02000 (mt7921 pci.c, aus dem Gedaechtnis -- Tabelle nicht geladen, daher in Details angezeigt). */
    reg_w32(MT_WFDMA_DUMMY_CR_BAR, reg_r32(MT_WFDMA_DUMMY_CR_BAR) | MT_WFDMA_NEED_REINIT);
    mt7922_interrupts_sperren();   /* siehe dort: kein Handler -> keine Interrupts */

    return 1;
}

/* ─── Schritt 4: MCU-Kommando-Protokoll + Firmware-Download ───
 * Alle Konstanten wieder 1:1 aus vom Nutzer hochgeladenen echten
 * Treiberdateien (diesmal zusaetzlich mt76_connac2_mac.h fuer das
 * Hardware-TXD[8]-Format, gezielt nachgefordert, weil es in der
 * ersten Upload-Runde fehlte -- siehe WLAN_STATUS.md). Drei getrennte
 * Kopf-Ebenen, nicht zu verwechseln:
 *   1. Der DMA-Ring-Deskriptor (struct mt7922_desc, Schritt 3) --
 *      "wo im Speicher liegt das Paket, wie lang ist es".
 *   2. Das Hardware-TXD[8] (die ersten 32 Byte JEDES ueber WFDMA
 *      gesendeten Pakets, txd[0]/txd[1] unten befuellt) -- sagt der
 *      MAC-Hardware, wie sie das Paket einsortieren soll (Port/Queue,
 *      Format, Byteanzahl).
 *   3. Der Software-MCU-Kopf (struct mt7922_mcu_txd, direkt nach dem
 *      TXD[8] eingebettet) -- sagt der MCU-Firmware selbst, welcher
 *      Befehl (cid) das ist und mit welcher Sequenznummer geantwortet
 *      werden soll. */

/* Port/Queue-Auswahl (mt76_connac2_mac.h: enum tx_port_idx/
 * tx_mcu_port_q_idx) -- normale MCU-Kommandos ueber RX_Q0, Firmware-
 * Haeppchen ueber die eigene FWDL-Queue. */
#define MT_TX_PORT_IDX_MCU        1u
#define MT_TX_MCU_PORT_RX_Q0      0x20u
#define MT_TX_MCU_PORT_RX_FWDL    0x3eu
#define MCU_PQ_ID(port, queue)    ((((uint32_t)(port)) << 15) | (((uint32_t)(queue)) << 10))

/* Hardware-TXD[0]/[1] (mt76_connac2_mac.h) -- nur die fuer MCU-
 * Kommandopakete relevanten Felder, der Rest (TID/AMSDU/Rate-Control/
 * etc. in txd[1]-txd[7]) betrifft ausschliesslich echte 802.11-
 * Datenrahmen und bleibt bei uns absichtlich 0. */
#define MT_TXD0_TX_BYTES   0x0000FFFFu /* GENMASK(15,0) */
#define MT_TXD0_PKT_FMT    0x01800000u /* GENMASK(24,23) */
#define MT_TXD0_Q_IDX      0xFE000000u /* GENMASK(31,25) */
#define MT_HDR_FORMAT_CMD  1u
#define MT_TX_TYPE_CMD     2u   /* enum tx_pkt_type (CT=0, SF=1, CMD=2, FW=3) -- PKT_FMT in TXD[0]; NICHT dasselbe wie HDR_FORMAT_CMD (TXD[1]) */
#define MT_TXD1_LONG_FORMAT (1u << 31)

/* Software-MCU-Kopf (mt76_connac_mcu.h: struct mt76_connac2_mcu_txd/
 * _rxd) -- 1:1 als gepackte C-Structs uebernommen, gleiche Vorgehens-
 * weise wie schon fuer elf.h/eth.h/fat32.h in diesem Projekt
 * (__attribute__((packed)), keine Compiler-Ausrichtungsannahmen). */
#define MCU_PKT_ID     0xa0u  /* "cmd packet by long format" */
#define MCU_S2D_H2N    0u     /* Host -> WM-Firmware */

struct mt7922_mcu_txd {
    uint32_t txd[8];
    uint16_t len;
    uint16_t pq_id;
    uint8_t  cid;
    uint8_t  pkt_type;
    uint8_t  set_query;
    uint8_t  seq;
    uint8_t  uc_d2b0_rev;
    uint8_t  ext_cid;
    uint8_t  s2d_index;
    uint8_t  ext_cid_ack;
    uint32_t rsv[5];
} __attribute__((packed));

struct mt7922_mcu_rxd {
    uint32_t rxd[6];
    uint16_t len;
    uint16_t pkt_type_id;
    uint8_t  eid;
    uint8_t  seq;
    uint8_t  option;
    uint8_t  rsv;
    uint8_t  ext_eid;
    uint8_t  rsv1[2];
    uint8_t  s2d_index;
} __attribute__((packed));

/* Numerische Kommando-IDs (mt76_connac_mcu.h: MCU_CMD_*, MCU_CMD()-
 * Makro = nur das untere Byte, keine UNI/EXT/CE-Bits -- Patch-/
 * Firmware-Kommandos benutzen das einfache Format). */
#define MCU_CMD_TARGET_ADDRESS_LEN_REQ  0x01u
#define MCU_CMD_FW_START_REQ            0x02u
#define MCU_CMD_PATCH_START_REQ         0x05u
#define MCU_CMD_PATCH_FINISH_REQ        0x07u
#define MCU_CMD_PATCH_SEM_CONTROL       0x10u
#define MCU_CMD_FW_SCATTER              0xeeu

#define PATCH_SEM_RELEASE          0u
#define PATCH_SEM_GET              1u
#define PATCH_NOT_DL_SEM_FAIL      0u
#define PATCH_IS_DL                1u
#define PATCH_NOT_DL_SEM_SUCCESS   2u
#define PATCH_REL_SEM_SUCCESS      3u

#define DL_MODE_NEED_RSP    (1u << 31)

/* CONNAC2-Sonderadresse fuer den ROM-Patch (mt76_connac_mcu_init_
 * download(): "addr == 0x900000" entscheidet PATCH_START_REQ statt
 * TARGET_ADDRESS_LEN_REQ). */
#define MT7922_MCU_PATCH_ADDR   0x900000u

#define MT7922_MCU_TIMEOUT_MS   2000u

/* Chunkgroesse fuer FW_SCATTER -- ANNAHME (4 KB, ueblicher Seiten-
 * groessenwert), NICHT woertlich aus einer hochgeladenen Datei
 * bestaetigt (mt76_connac_mcu_send_firmware() selbst wurde in dieser
 * Sitzung nicht mehr gelesen, nur bis mt76_connac_mcu_init_download()).
 * Da unsere Firmwaredateien aktuell nur 0-Byte-Platzhalter sind, ist
 * dieser Pfad ohnehin nicht auf echter Hardware pruefbar -- erste
 * Stelle zum Gegenpruefen, sobald echte Firmware + echte Hardware
 * verfuegbar sind. */
#define MT7922_MCU_FWDL_CHUNK   4096u

struct mt7922_mcu_init_download_req {
    uint32_t addr;
    uint32_t len;
    uint32_t mode;
} __attribute__((packed));

struct mt7922_mcu_patch_sem_req {
    uint32_t op;
} __attribute__((packed));

struct mt7922_mcu_fw_start_req {
    uint32_t option;
    uint32_t addr;
} __attribute__((packed));

static uint8_t g_mcu_seq = 0;
/* Ergebnisbyte der zuletzt angenommenen MCU-Antwort: bei PATCH_SEM_CONTROL und PATCH_FINISH_REQ steht der Status im Kopf der Antwort
 * (Byte 32 = Feld ext_eid), NICHT in der Nutzlast dahinter -- mt7921_mcu_parse_response(): "skb_pull(skb, sizeof(*rxd) - 4); ret = *skb->data". */
static uint8_t g_mcu_status32 = 0;
/* Gesetzt, sobald ein Kanalwechsel-Kommando unbeantwortet blieb: die Firmware nimmt dann (noch) keine Kommandos an. Ab da werden weder
 * weitere Kommandos in den MCU-Ring geschrieben (er laeuft sonst nach 15 Eintraegen ueber) noch Rahmen gesendet (ohne lauffaehige
 * Firmware-Seite bleibt der Sendering stehen), und es wird nicht je Kanal 2 s unter der Kernel-Sperre gewartet. */
static int g_mcu_tot = 0;
/* Sende-Zuordnung (TXD1 WLAN_IDX): vor dem Verbinden der Broadcast-Eintrag des virtuellen Anschlusses (Linux: MT792x_WTBL_RESERVED - vif-Index
 * = 19), nach dem Anlegen des Eintrags fuer den Access Point (MT7922_WLAN_IDX) dieser. g_kanal_aktuell: zuletzt eingestellter Kanal (Rate). */
#define MT7922_VIF_WLAN_IDX 19u
static uint16_t g_tx_wlan_idx = MT7922_VIF_WLAN_IDX;
static uint8_t g_kanal_aktuell = 1;
static int g_vif_stufe = 0;   /* Diagnose: 0 nicht versucht, 1 DEV_INFO ok, 2 +BSS ok, 3 +BC-STA ok; negativ = Schritt (1..3) ohne Antwort */
/* Letztes MCU-Ereignis, das NICHT zur erwarteten Sequenznummer passte (und erwartete Nummer) -- Diagnose fuer unbeantwortete Kommandos. */
static int g_ev_n = 0, g_ev_erw = 0, g_ev_seq = 0, g_ev_eid = 0, g_ev_ext = 0, g_ev_len = 0;
/* Firmware-Antworten koennen nach dem Start auch ueber den Datenring kommen (Paketart RX_EVENT in rxd[0] Bit 27..31; bei Linux verteilt
 * mt7921_queue_rx_skb() jede RX-Warteschlange nach Paketart). Der Datenring-Poll legt sie hier ab, mt7922_mcu_antwort_warten() holt sie
 * von dort. g_rx_typ[] zaehlt die Paketarten des Datenrings (Diagnose). */
#define MT_RXD0_PKT_TYPE_SHIFT 27u
#define PKT_TYPE_RX_EVENT_ID   7u
#define PKT_TYPE_NORMAL_ID     2u
#define PKT_TYPE_NORMAL_MCU_ID 8u
static uint32_t g_rx_typ[32];
/* Rahmenarten der als Rahmen ausgewerteten Pakete (Diagnose): [0] Beacon, [1] Probe-Response, [2] sonstige Management, [3] Daten, [4] Steuerung;
 * dazu Kopf des letzten Beacons/Rahmens (RXD-Anfang 16 Byte, 802.11-Kopf 24 Byte). */
static uint32_t g_fr_art[5];
static uint8_t g_fr_rxd[16], g_fr_kopf[24];
static uint16_t g_fr_len, g_fr_offset;
static int g_fw_laeuft = 0;
static int g_evt_da = 0;
static uint16_t g_evt_len = 0;
static uint8_t g_evt_puffer[1024];
/* SCAN_DONE-Ereignis der Firmware (MCU_EVENT_SCAN_DONE = 0x0d, struct mt76_connac_hw_scan_done, 476 Byte Nutzlast hinter dem 36-Byte-Kopf):
 * zeigt je Kanal, wie viele Beacons/Probe-Antworten die Firmware gehoert hat -- unabhaengig davon, ob sie den Host erreichen. */
static uint8_t g_scandone[512]; static int g_scandone_len = 0; static uint32_t g_scandone_n = 0;
static void mt7922_ereignis_pruefen(const uint8_t* puf, uint16_t n) {
    if (n >= 36 + 20 && puf[28] == 0x0d) {
        uint16_t k = n < sizeof(g_scandone) ? n : (uint16_t)sizeof(g_scandone);
        memcpy(g_scandone, puf, k); g_scandone_len = k; g_scandone_n++;
    }
}
static void mt7922_band0_poll(struct netdev* dev);
#define PA_NICHT 0x7FFFFFFF

/* Nur den CPU-Index eines bereits eingerichteten Rings weiterschieben
 * (Doorbell) -- anders als mt7922_ring_register_schreiben() (Schritt 3,
 * einmaliger Ring-Aufbau) NICHT die Basis-/Anzahl-Register anfassen. */
static void mt7922_ring_cpu_idx_setzen(uint32_t ring_basis, int qid, uint16_t idx) {
    uint32_t regs = ring_basis + (uint32_t)qid * MT_RING_SIZE;
    reg_w32(regs + MT_RING_REG_CPU_IDX, idx);
}

/* 1, wenn im Ring noch mindestens ein Platz frei ist (der Chip hat DMA_IDX bis auf einen Eintrag Abstand zu naechster abgeholt). */
static int mt7922_ring_platz_frei(const struct mt7922_ring* ring, uint32_t ring_basis, int qid) {
    uint32_t regs = ring_basis + (uint32_t)qid * MT_RING_SIZE;
    uint16_t dma = (uint16_t)(reg_r32(regs + MT_RING_REG_DMA_IDX) & 0xFFFFu);
    return (uint16_t)((ring->naechster + 1) % ring->anzahl) != dma;
}

/* ─── Schritt 6a: Rohen 802.11-Rahmen ueber den Band0-TX-Ring senden ───
 * Wird als wlan80211_karte.roh_senden eingetragen (Schritt 7, noch
 * nicht Teil dieser Funktion selbst). Baut die TxWI (siehe Konstanten-
 * Kommentar oben) direkt vor den unveraendert uebernommenen Rahmen,
 * schreibt beides in den naechsten wiederverwendeten Ringpuffer,
 * schiebt den Doorbell.
 *
 * WICHTIG, noch NICHT Teil dieser Funktion (siehe Schritt 7): ohne
 * einen zur WLAN_IDX passenden WTBL/STA_REC-Firmware-Eintrag wird die
 * Firmware vermutlich JEDEN hierueber gesendeten Rahmen verwerfen --
 * diese Funktion ist die Transport-Schicht, nicht das vollstaendige
 * Protokoll. */
static int mt7922_band0_roh_senden(void* chip_kontext, const void* rahmen, uint16_t laenge) {
    (void)chip_kontext; /* noch ungenutzt -- Signatur passt bereits zu wlan80211_karte.roh_senden (Schritt 7) */
    if (!g_karte.datenpfad_bereit) return 0;
    if (g_mcu_tot) { g_diag.tx_gesperrt++; return 0; }
    if (!mt7922_ring_platz_frei(&g_karte.tx_band0, MT_TX_RING_BASE, MT7921_TXQ_BAND0)) { g_diag.tx_gesperrt++; return 0; }
    if (laenge < 24 || laenge > MT7922_TX_FRAME_MAX) return 0; /* kleinster 802.11-Kopf / Puffergrenze */

    struct mt7922_ring* ring = &g_karte.tx_band0;
    uint16_t idx = ring->naechster;
    uint8_t* puffer = ring->puffer[idx];
    uint16_t gesamt_len = (uint16_t)(MT7922_TXWI_SIZE + laenge);

    /* Pufferaufbau wie Linux (mt7921e_tx_prepare_skb): [TxWI 32 B][hw_txp 32 B] -- der Ring-Deskriptor zeigt NUR auf diese 64 Byte, der Rahmen
     * selbst liegt dahinter und wird ueber den Zeiger in der hw_txp gelesen (Cut-Through, Paketart CT). Vorher lag der Rahmen direkt hinter der
     * TxWI ohne hw_txp, so wie es der Chip nicht erwartet. */
    memset(puffer, 0, MT7922_TXWI_SIZE + MT7922_TXP_SIZE);
    uint8_t* rahmen_ziel = puffer + MT7922_TXWI_SIZE + MT7922_TXP_SIZE;
    memcpy(rahmen_ziel, rahmen, laenge);
    {
        static uint16_t token = 0;
        token = (uint16_t)((token + 1) & 0x1FFFu);
        uint8_t* txp = puffer + MT7922_TXWI_SIZE;
        uint16_t msdu = (uint16_t)(token | 0x8000u);                     /* MT_MSDU_ID_VALID */
        txp[0] = (uint8_t)msdu; txp[1] = (uint8_t)(msdu >> 8);
        uint32_t adr = (uint32_t)dma_phys(rahmen_ziel);
        uint16_t l0 = (uint16_t)((laenge & 0x0FFFu) | 0x8000u);          /* MT_TXD_LEN_MASK | MT_TXD_LEN_LAST */
        txp[8] = (uint8_t)adr; txp[9] = (uint8_t)(adr >> 8); txp[10] = (uint8_t)(adr >> 16); txp[11] = (uint8_t)(adr >> 24);
        txp[12] = (uint8_t)l0; txp[13] = (uint8_t)(l0 >> 8);
    }

    uint32_t* txwi = (uint32_t*)puffer;
    const uint8_t* r = (const uint8_t*)rahmen;
    uint16_t fc = (uint16_t)r[0] | ((uint16_t)r[1] << 8);
    uint8_t fc_type = (uint8_t)((fc & 0x000Cu) >> 2);   /* IEEE80211_FCTL_FTYPE >> 2 */
    uint8_t fc_stype = (uint8_t)((fc & 0x00F0u) >> 4);  /* IEEE80211_FCTL_STYPE >> 4 */
    int ist_multicast = (r[4] & 0x01u) != 0;            /* addr1 Bit 0 = Gruppenadresse */

    /* txwi[0]: Gesamtlaenge (TxWI+Rahmen), Paketformat CT (normaler
     * Host->Chip-Pfad, kein Firmware-Weg), feste Queue MT_LMAC_ALTX0. */
    txwi[0] = ((uint32_t)gesamt_len & MT_TXD0_TX_BYTES) |
              (((uint32_t)MT_TX_TYPE_CT << 23) & MT_TXD0_PKT_FMT) |
              (((uint32_t)MT_LMAC_ALTX0 << 25) & MT_TXD0_Q_IDX);

    /* txwi[1]: Long-Format, fester WLAN-Index (Schritt 7 belegt den
     * zugehoerigen WTBL-Eintrag), 802.11-Kopfformat, Kopf-Laenge in
     * 16-Bit-Worten (immer 24 Byte -- kein QoS/HT-Kopf, siehe
     * wlan80211.h-Vereinfachung). */
    txwi[1] = MT_TXD1_LONG_FORMAT |
              (((uint32_t)g_tx_wlan_idx) & MT_TXD1_WLAN_IDX) |
              (((uint32_t)MT_HDR_FORMAT_802_11 << 16) & MT_TXD1_HDR_FORMAT) |
              ((((uint32_t)24u / 2u) << 11) & MT_TXD1_HDR_INFO);

    /* txwi[2]: Rahmentyp (Management/Daten) + Multicast-Flag + feste
     * Rate (siehe Konstanten-Kommentar: kein echtes Rate-Control). */
    txwi[2] = (((uint32_t)fc_type << 4) & MT_TXD2_FRAME_TYPE) |
              ((uint32_t)fc_stype & MT_TXD2_SUB_TYPE) |
              (ist_multicast ? MT_TXD2_MULTICAST : 0u) |
              MT_TXD2_FIX_RATE | MT_TXD2_HTC_VLD;

    /* txwi[3]: 15 automatische Wiederholungen (Standardwert des echten
     * Treibers). Die eigentliche WPA2-Verschluesselung passiert bereits
     * VOR dieser Funktion in Software (wpa2.c) -- das Hardware-Protect-
     * Bit betrifft nur einen Hardware-Schluesseleintrag, den es hier
     * nicht gibt, deshalb bewusst nicht gesetzt. */
    txwi[3] = ((15u << 11) & MT_TXD3_REM_TX_COUNT);

    /* txwi[6]: feste, niedrigste Rate (1 MBit/s CCK = Modus 0/Index 0,
     * TX_RATE-Feld bleibt dafuer 0). */
    /* Rate wie mt76_connac2_mac_tx_rate_val() ohne vif: 2,4 GHz -> mt76_rates[0] = CCK 1 MBit (Modus 0, Index 0); sonst Offset 4 = OFDM 6 MBit
     * (Modus 1 in Bit 9..6, hw-Index 11 in Bit 5..0). TXD6: TX_RATE in Bit 29..16. */
    uint32_t rate = (g_kanal_aktuell > 14) ? ((1u << 6) | 11u) : 0u;
    txwi[6] = MT_TXD6_FIXED_BW | ((rate << 16) & 0x3FFF0000u);

    ring->deskriptoren[idx].ctrl = ((MT7922_TXWI_SIZE + MT7922_TXP_SIZE) << MT_DMA_CTL_SD_LEN0_SHIFT) & MT_DMA_CTL_SD_LEN0;
    ring->deskriptoren[idx].ctrl |= MT_DMA_CTL_LAST_SEC0;

    ring->naechster = (uint16_t)((idx + 1) % ring->anzahl);
    mt7922_ring_cpu_idx_setzen(MT_TX_RING_BASE, MT7921_TXQ_BAND0, ring->naechster);
    g_diag.tx++;

    return 1;
}

/* ─── Schritt 7: RX-Deskriptor (RXD) fuer empfangene Datenrahmen ───
 * mt7921_mac_fill_rx() (mt7921/mac.c, per curl geladen -- siehe
 * WLAN_STATUS.md) legt offen: die RXD besteht immer aus einem 6-Dword-
 * Basiskopf (24 Byte), gefolgt von BIS ZU FUENF optionalen "Gruppen"
 * unterschiedlicher Groesse, deren Anwesenheit einzeln ueber Bits in
 * rxd[1] (GROUP_1..5) angezeigt wird -- NICHT alle Gruppen sind bei
 * jedem Rahmen dabei, und ihre Groessen unterscheiden sich. Diese
 * Funktion bildet exakt dieselbe Ueberspring-Logik nach (Reihenfolge:
 * 4, 1, 2, 3, verschachtelt 5), OHNE den Inhalt der uebersprungenen
 * Gruppen selbst auszuwerten (Rate/RSSI/AMPDU-Zeitstempel -- fuer uns
 * ohne eigenes Rate-Control/Monitor-Modus irrelevant, siehe Schritt 6a).
 * Ziel ist einzig, den Byte-Offset zu finden, an dem der eigentliche
 * rohe 802.11-Rahmen beginnt, damit wlan80211_rahmen_verarbeiten() ihn
 * bekommt. */
#define MT_RXD1_NORMAL_WLAN_IDX    0x000003FFu
#define MT_RXD1_NORMAL_GROUP_1     (1u << 11)
#define MT_RXD1_NORMAL_GROUP_2     (1u << 12)
#define MT_RXD1_NORMAL_GROUP_3     (1u << 13)
#define MT_RXD1_NORMAL_GROUP_4     (1u << 14)
#define MT_RXD1_NORMAL_GROUP_5     (1u << 15)
#define MT_RXD1_NORMAL_FCS_ERR     (1u << 27)
#define MT_RXD1_NORMAL_BAND_IDX    (1u << 28)

#define MT_RXD2_NORMAL_HDR_TRANS       (1u << 13)
#define MT_RXD2_NORMAL_HDR_OFFSET      0x0000C000u  /* GENMASK(15,14) */
#define MT_RXD2_NORMAL_HDR_OFFSET_SHIFT 14u
#define MT_RXD2_NORMAL_AMSDU_ERR       (1u << 23)
#define MT_RXD2_NORMAL_MAX_LEN_ERROR   (1u << 24)

#define MT_RXD_BASIS_DWORDS   6u  /* 24 Byte, immer vorhanden */

/* Findet den Byte-Offset des eigentlichen 802.11-Rahmens innerhalb
 * eines empfangenen Band0-Pakets. Gibt 0 bei Erfolg (offset_out/
 * fehler_grund_out gesetzt), sonst -1 (Rahmen verwerfen) zurueck. */
static int mt7922_rxd_ueberspringen(const uint8_t* paket, uint16_t paket_len,
                                     uint32_t* offset_out, const char** fehler_grund_out) {
    if (paket_len < MT_RXD_BASIS_DWORDS * 4u) { *fehler_grund_out = "zu kurz fuer RXD-Basiskopf"; return -1; }

    uint32_t rxd0 = ((uint32_t*)paket)[0];
    uint32_t rxd1 = ((uint32_t*)paket)[1];
    uint32_t rxd2 = ((uint32_t*)paket)[2];
    (void)rxd0;

    if (rxd1 & MT_RXD1_NORMAL_BAND_IDX) { *fehler_grund_out = "Band1-Rahmen (wir nutzen nur Band0)"; return -1; }
    if (rxd1 & MT_RXD1_NORMAL_FCS_ERR) { *fehler_grund_out = "FCS-Fehler"; return -1; }
    if (rxd2 & MT_RXD2_NORMAL_AMSDU_ERR) { *fehler_grund_out = "AMSDU-Fehler"; return -1; }
    if (rxd2 & MT_RXD2_NORMAL_MAX_LEN_ERROR) { *fehler_grund_out = "Laengenfehler"; return -1; }
    if (rxd2 & MT_RXD2_NORMAL_HDR_TRANS) {
        /* Sollte nicht vorkommen -- wir haben HDR_TRANS beim Init
         * abgeschaltet (siehe mt7922_wfdma_init()), damit immer der
         * volle rohe 802.11-Rahmen ankommt. Falls die Firmware es
         * trotzdem setzt, verwerfen statt einen von uns nie gebauten
         * Ethernet-Rahmen an wlan80211.c weiterzureichen. */
        *fehler_grund_out = "HDR_TRANS unerwartet gesetzt (sollte deaktiviert sein)";
        return -1;
    }

    uint32_t dworte = MT_RXD_BASIS_DWORDS;

    if (rxd1 & MT_RXD1_NORMAL_GROUP_4) dworte += 4;
    if (paket_len < dworte * 4u) { *fehler_grund_out = "zu kurz fuer Gruppe 4"; return -1; }

    if (rxd1 & MT_RXD1_NORMAL_GROUP_1) dworte += 4;
    if (paket_len < dworte * 4u) { *fehler_grund_out = "zu kurz fuer Gruppe 1"; return -1; }

    if (rxd1 & MT_RXD1_NORMAL_GROUP_2) dworte += 2;
    if (paket_len < dworte * 4u) { *fehler_grund_out = "zu kurz fuer Gruppe 2"; return -1; }

    if (rxd1 & MT_RXD1_NORMAL_GROUP_3) {
        dworte += 2;
        if (paket_len < dworte * 4u) { *fehler_grund_out = "zu kurz fuer Gruppe 3"; return -1; }
        if (rxd1 & MT_RXD1_NORMAL_GROUP_5) {
            dworte += 6;
            if (paket_len < dworte * 4u) { *fehler_grund_out = "zu kurz fuer Gruppe 5 (Teil 1)"; return -1; }
            dworte += 12;
            if (paket_len < dworte * 4u) { *fehler_grund_out = "zu kurz fuer Gruppe 5 (Teil 2)"; return -1; }
        }
    }

    uint32_t remove_pad = (rxd2 & MT_RXD2_NORMAL_HDR_OFFSET) >> MT_RXD2_NORMAL_HDR_OFFSET_SHIFT;
    uint32_t offset = dworte * 4u + 2u * remove_pad;
    if (offset >= paket_len) { *fehler_grund_out = "Rahmenstart liegt hinter Paketende"; return -1; }

    *offset_out = offset;
    return 0;
}

/* Wird als netdev->poll eingetragen (siehe mt7922_wlan_einrichten()) --
 * gleiches Grundmuster wie mt7922_mcu_antwort_warten()s Ringdurchlauf,
 * nur ohne Sequenznummer-Filter (JEDER fertige Deskriptor ist ein
 * empfangener Rahmen) und mit RXD-Parsing (s.o.) statt Firmware-
 * Antwort-Kopf. */
#define MT7922_POLL_BUDGET 16
/* MCU_WA-Ring leeren: Meldungen zaehlen, Firmware-Antworten (Paketart RX_EVENT) wie auf dem Datenring in g_evt_puffer ablegen, Deskriptoren
 * sofort wieder scharf schalten. Wer die Antwort auf ein Kommando wartet, sieht sie so egal auf welchem der Ringe sie ankommt. */
static void mt7922_wa_poll(void) {
    struct mt7922_ring* ring = &g_karte.rx_wa;
    if (!ring->deskriptoren) return;
    for (int budget = 0; budget < MT7922_POLL_BUDGET; budget++) {
        uint16_t idx = ring->naechster;
        struct mt7922_desc* d = &ring->deskriptoren[idx];
        if (!(d->ctrl & MT_DMA_CTL_DMA_DONE)) break;
        uint8_t* puffer = ring->puffer[idx];
        uint16_t len = (uint16_t)((d->ctrl & MT_DMA_CTL_SD_LEN0) >> MT_DMA_CTL_SD_LEN0_SHIFT);
        uint32_t rxd0 = len >= 4 ? ((uint32_t*)puffer)[0] : 0;
        uint32_t typ = len >= 4 ? (rxd0 >> MT_RXD0_PKT_TYPE_SHIFT) & 31u : 31u;
        g_diag.wa_rx++; g_diag.wa_typ = typ;
        if (typ == PKT_TYPE_RX_EVENT_ID && !(rxd0 & (1u << 16))) {
            uint16_t n = len < sizeof(g_evt_puffer) ? len : (uint16_t)sizeof(g_evt_puffer);
            memcpy(g_evt_puffer, puffer, n); g_evt_len = n; g_evt_da = 1; mt7922_ereignis_pruefen(puffer, n);
            g_diag.wa_evt++;
        }
        d->ctrl = (MT7922_WA_RX_BUF_SIZE << MT_DMA_CTL_SD_LEN0_SHIFT) & MT_DMA_CTL_SD_LEN0;
        ring->naechster = (uint16_t)((idx + 1) % ring->anzahl);
        mt7922_ring_cpu_idx_setzen(MT_RX_WA_RING_BASE, MT7921_RXQ_MCU_WM, idx);
    }
}

static void mt7922_band0_poll(struct netdev* dev) {
    (void)dev;
    if (!g_karte.datenpfad_bereit) return;
    mt7922_wa_poll();

    struct mt7922_ring* ring = &g_karte.rx_band0;
    /* Hoechstens MT7922_POLL_BUDGET Rahmen je Aufruf: netdev_poll_alle() laeuft beim Seitenladen in sehr vielen engen
     * Schleifen (TCP/DNS/ARP-Warten). Eine unbegrenzte Schleife hier haelt bei viel WLAN-Verkehr (Beacons aller Nachbarn)
     * die Kernel-Sperre und friert das System ein. Der Rest bleibt im Ring und kommt beim naechsten Aufruf dran. */
    for (int budget = 0; budget < MT7922_POLL_BUDGET; budget++) {
        uint16_t idx = ring->naechster;
        struct mt7922_desc* d = &ring->deskriptoren[idx];
        if (!(d->ctrl & MT_DMA_CTL_DMA_DONE)) break;

        uint8_t* puffer = ring->puffer[idx];
        uint16_t empfangen_len = (uint16_t)((d->ctrl & MT_DMA_CTL_SD_LEN0) >> MT_DMA_CTL_SD_LEN0_SHIFT);

        uint32_t offset;
        const char* fehler_grund = 0;
        g_diag.rx_roh++;
        uint32_t pkt_typ = empfangen_len >= 4 ? (((uint32_t*)puffer)[0] >> MT_RXD0_PKT_TYPE_SHIFT) & 31u : 31u;
        g_rx_typ[pkt_typ]++;
        if (pkt_typ == PKT_TYPE_RX_EVENT_ID && !(((uint32_t*)puffer)[0] & (1u << 16))) {
            /* Firmware-Antwort/-Ereignis: ablegen statt als WLAN-Rahmen auswerten */
            uint16_t n = empfangen_len < sizeof(g_evt_puffer) ? empfangen_len : (uint16_t)sizeof(g_evt_puffer);
            memcpy(g_evt_puffer, puffer, n); g_evt_len = n; g_evt_da = 1; mt7922_ereignis_pruefen(puffer, n);
        } else if (pkt_typ != PKT_TYPE_NORMAL_ID && pkt_typ != PKT_TYPE_NORMAL_MCU_ID && pkt_typ != PKT_TYPE_RX_EVENT_ID) {
            /* TX-Status, TXRXV, TX-Free-Meldung usw.: keine Rahmen, nicht an wlan80211 weiterreichen */
        } else if (mt7922_rxd_ueberspringen(puffer, empfangen_len, &offset, &fehler_grund) == 0) {
            g_diag.rx_gut++;
            {
                const uint8_t* fr = puffer + offset;
                uint8_t ft = (uint8_t)((fr[0] >> 2) & 3), fs = (uint8_t)(fr[0] >> 4);
                if (ft == 0) g_fr_art[fs == 8 ? 0 : fs == 5 ? 1 : 2]++; else if (ft == 2) g_fr_art[3]++; else g_fr_art[4]++;
                if (ft == 0 || !g_fr_len) {
                    for (int i = 0; i < 16; i++) g_fr_rxd[i] = puffer[i];
                    for (int i = 0; i < 24 && offset + i < empfangen_len; i++) g_fr_kopf[i] = fr[i];
                    g_fr_len = empfangen_len; g_fr_offset = (uint16_t)offset;
                }
            }
            wlan80211_rahmen_verarbeiten(&g_karte.wlan, puffer + offset, (uint16_t)(empfangen_len - offset));
        } else if (fehler_grund) {
            g_diag.rx_verworfen++; g_diag.letzter_grund = fehler_grund;
            /* Kein Log je Rahmen (das Log spiegelt auf den Bildschirm und ist langsam): nur die ersten drei, danach zaehlt
             * WLAN -> Details ("Empfangen ... verworfen", "Letzter Verwurf"). */
            if (g_diag.rx_verworfen <= 3) {
                serial_debug_print("[mt7922] RX-Rahmen verworfen: ");
                serial_debug_print(fehler_grund);
                serial_debug_print("\n");
            }
        }

        /* Deskriptor neu bewaffnen -- gleiches Muster wie
         * mt7922_mcu_antwort_warten(). ANMERKUNG (wie schon dort): kein
         * CPU_IDX-Registerschreibvorgang nach dem Verarbeiten -- ob das
         * fuer RX-Ringe noetig ist (anders als beim reinen TX-Doorbell),
         * ist noch nicht anhand einer echten Registerbeschreibung
         * bestaetigt, derselbe offene Punkt wie beim MCU-RX-Ring seit
         * Schritt 4. */
        d->ctrl = (MT7922_DATA_RX_BUF_SIZE << MT_DMA_CTL_SD_LEN0_SHIFT) & MT_DMA_CTL_SD_LEN0;
        ring->naechster = (uint16_t)((idx + 1) % ring->anzahl);
        mt7922_ring_cpu_idx_setzen(MT_RX_DATA_RING_BASE, MT7921_RXQ_BAND0, idx);   /* Platz an den Chip zurueckgeben */
    }
}

/* Ein einzelnes MCU-Kommando (oder ein FW_SCATTER-Datenhaeppchen)
 * versenden: TXD[8] + Software-MCU-Kopf + Nutzlast in einen frischen
 * DMA-Puffer schreiben, in den naechsten freien Deskriptor des
 * angegebenen TX-Rings eintragen, Doorbell schieben.
 *
 * HINWEIS Speicherverwaltung: jeder Aufruf reserviert per dma_alloc()
 * einen neuen Puffer, der nie wieder freigegeben wird (dma.h hat
 * bewusst kein dma_free() fuer einzelne Bloecke, siehe dortiger
 * Kommentar) -- fuer den seltenen, einmaligen Firmware-Download-
 * Vorgang beim Boot unkritisch, genau die gleiche Abwaegung wie an
 * jeder anderen dma_alloc()-Stelle in diesem Projekt. */
static int mt7922_mcu_senden(struct mt7922_ring* ring, uint32_t ring_basis, int qid,
                              uint8_t cid, uint8_t queue_idx, uint8_t s2d_index,
                              const void* nutzlast, uint16_t nutzlast_len, uint8_t* seq_out) {
    uint16_t gesamt_len = (uint16_t)(sizeof(struct mt7922_mcu_txd) + nutzlast_len);
    uint8_t* paket = (uint8_t*)dma_alloc(gesamt_len, 4);
    if (!paket) {
        serial_debug_print("[mt7922] MCU-Kommando: Speicherreservierung fuer Sendepaket fehlgeschlagen.\n");
        return 0;
    }
    memset(paket, 0, gesamt_len);
    struct mt7922_mcu_txd* txd = (struct mt7922_mcu_txd*)paket;

    g_mcu_seq = (uint8_t)((g_mcu_seq + 1) & 0xf);
    if (g_mcu_seq == 0) g_mcu_seq = 1; /* 0 als "keine Sequenznummer" vermeiden (Linux: ++msg_seq & 0xf) */
    uint8_t seq = g_mcu_seq;

    txd->txd[0] = (((uint32_t)queue_idx << 25) & MT_TXD0_Q_IDX) |
                  (((uint32_t)MT_TX_TYPE_CMD << 23) & MT_TXD0_PKT_FMT) |
                  ((uint32_t)gesamt_len & MT_TXD0_TX_BYTES);
    txd->txd[1] = MT_TXD1_LONG_FORMAT | (((uint32_t)MT_HDR_FORMAT_CMD << 16) & MT_TXD1_HDR_FORMAT);

    /* KORREKTUR (Schritt 7 entdeckt, siehe WLAN_STATUS.md): txd->len ist
     * NICHT die Gesamtlaenge des Pakets, sondern die Laenge OHNE das
     * TXD[8] davor -- 1:1 bestaetigt in mt76_connac2_mcu_fill_message():
     * "uni_txd->len = cpu_to_le16(skb->len - sizeof(uni_txd->txd));" bzw.
     * dieselbe Zeile fuer mcu_txd->len. txd[0]s TX_BYTES-Feld dagegen IST
     * die volle Laenge (skb->len, txd[8] eingerechnet) -- zwei
     * verschiedene Konventionen im selben Paket. War hier bisher falsch
     * (gesamt_len statt gesamt_len-sizeof(txd->txd)) -- auf echter
     * Hardware haette das der Firmware vermutlich eine falsche
     * Nutzlastlaenge vorgegaukelt; in QEMU nie aufgefallen, da dort ohne
     * echten Chip nie eine Firmware-Antwort geprueft wird. */
    txd->len = (uint16_t)(gesamt_len - sizeof(txd->txd));
    txd->pq_id = (uint16_t)MCU_PQ_ID(MT_TX_PORT_IDX_MCU, queue_idx);
    txd->cid = cid;
    txd->pkt_type = MCU_PKT_ID;
    txd->set_query = 3; /* MCU_Q_NA: Linux setzt das fuer alle Befehle ohne CE/EXT-Kennung (Semaphore, Download-Start, Patch-Start, Restart); 0 hiesse "Query" */
    txd->seq = seq;
    txd->s2d_index = s2d_index;

    if (nutzlast_len && nutzlast) memcpy(paket + sizeof(struct mt7922_mcu_txd), nutzlast, nutzlast_len);

    uint16_t idx = ring->naechster;
    ring->deskriptoren[idx].buf0 = dma_phys(paket);
    ring->deskriptoren[idx].ctrl = (((uint32_t)gesamt_len << MT_DMA_CTL_SD_LEN0_SHIFT) & MT_DMA_CTL_SD_LEN0) |
                                   MT_DMA_CTL_LAST_SEC0;

    ring->naechster = (uint16_t)((idx + 1) % ring->anzahl);
    mt7922_ring_cpu_idx_setzen(ring_basis, qid, ring->naechster);

    if (seq_out) *seq_out = seq;
    return 1;
}

/* Auf die MCU-Antwort mit der angegebenen Sequenznummer warten (RX-
 * MCU-Ring aus Schritt 3). Deskriptoren werden IMMER neu bewaffnet,
 * auch bei falscher Sequenznummer (z.B. ein asynchrones Event
 * dazwischen) -- sonst blockiert der Ring dauerhaft. antwort_puffer
 * darf 0 sein, wenn die Nutzlast der Antwort nicht interessiert
 * (die meisten Firmware-Download-Kommandos brauchen nur "kam
 * ueberhaupt eine Antwort", nicht deren Inhalt). */
static int mt7922_mcu_antwort_warten(uint8_t erwartete_seq, void* antwort_puffer,
                                      uint16_t antwort_puffer_groesse,
                                      uint16_t* antwort_len_out, uint32_t timeout_ms) {
    for (uint32_t ms = 0; ms < timeout_ms; ms++) {
        if (g_fw_laeuft) {
            mcu_cmd_quittieren();
            mt7922_band0_poll(0);
            if (g_evt_da) {
                struct mt7922_mcu_rxd* er = (struct mt7922_mcu_rxd*)g_evt_puffer;
                g_evt_da = 0;
                if (g_evt_len >= sizeof(*er) && er->seq == erwartete_seq) {
                    if (antwort_puffer && antwort_len_out) {
                        uint16_t nl = (uint16_t)(g_evt_len - sizeof(*er));
                        uint16_t k = nl < antwort_puffer_groesse ? nl : antwort_puffer_groesse;
                        memcpy(antwort_puffer, g_evt_puffer + sizeof(*er), k);
                        *antwort_len_out = k;
                    }
                    g_diag.mcu_antw_ok++; g_diag.antw_ueber_daten++;
                    return 1;
                }
                if (g_evt_len >= sizeof(*er)) { g_ev_n++; g_ev_erw = erwartete_seq; g_ev_seq = er->seq; g_ev_eid = er->eid; g_ev_ext = er->ext_eid; g_ev_len = g_evt_len; }
            }
        }
        uint16_t idx = g_karte.rx_mcu.naechster;
        struct mt7922_desc* d = &g_karte.rx_mcu.deskriptoren[idx];
        if (d->ctrl & MT_DMA_CTL_DMA_DONE) {
            uint8_t* puffer = g_karte.rx_mcu.puffer[idx];
            uint16_t empfangen_len = (uint16_t)((d->ctrl & MT_DMA_CTL_SD_LEN0) >> MT_DMA_CTL_SD_LEN0_SHIFT);
            struct mt7922_mcu_rxd* rxd = (struct mt7922_mcu_rxd*)puffer;
            int passt = (empfangen_len >= sizeof(struct mt7922_mcu_rxd)) && (rxd->seq == erwartete_seq);

            if (passt) g_mcu_status32 = puffer[32];
            if (passt && antwort_puffer && antwort_len_out) {
                uint16_t nutzlast_len = (uint16_t)(empfangen_len - sizeof(struct mt7922_mcu_rxd));
                uint16_t kopieren = nutzlast_len < antwort_puffer_groesse ? nutzlast_len : antwort_puffer_groesse;
                memcpy(antwort_puffer, puffer + sizeof(struct mt7922_mcu_rxd), kopieren);
                *antwort_len_out = kopieren;
            }

            /* Deskriptor neu bewaffnen: DMA_DONE loeschen, urspruengliche
             * Puffergroesse wiederherstellen (siehe mt7922_ring_anlegen()). */
            d->ctrl = (MT7922_MCU_RX_BUF_SIZE << MT_DMA_CTL_SD_LEN0_SHIFT) & MT_DMA_CTL_SD_LEN0;
            g_karte.rx_mcu.naechster = (uint16_t)((idx + 1) % g_karte.rx_mcu.anzahl);
            mt7922_ring_cpu_idx_setzen(MT_RX_EVENT_RING_BASE, MT7921_RXQ_MCU_WM, idx);   /* Platz an den Chip zurueckgeben */

            if (passt) { g_diag.mcu_antw_ok++; return 1; }
            g_ev_n++; g_ev_erw = erwartete_seq; g_ev_seq = rxd->seq; g_ev_eid = rxd->eid; g_ev_ext = rxd->ext_eid; g_ev_len = empfangen_len;
            continue; /* falsche Sequenznummer (z.B. veraltetes Event) -- weiter warten */
        }
        if (mt7922_kooperativ) {
            timer_lebenszeichen();
            int lt = kernel_lock_ganz_freigeben();
            task_yield();
            timer_busy_delay_ms(1);
            kernel_lock_wieder_holen(lt);
        } else timer_busy_delay_ms(1);
    }
    g_diag.mcu_antw_zeit++;
    return 0;
}

/* ─── Schritt 7: UNI-MCU-Kommandos (BSS_INFO_UPDATE/STA_REC_UPDATE) ───
 * Die "UNI"-Kommandofamilie (mt76_connac_mcu.h: struct
 * mt76_connac2_mcu_uni_txd) ist ein zweites, schlankeres Kopfformat
 * neben dem in Schritt 4 gebauten mt7922_mcu_txd -- andere Feld-
 * Reihenfolge (cid direkt nach len, kein pq_id/queue-Konzept, dafuer
 * ein "option"-Bitfeld: ACK anfordern / UNI-Kommando / SET-statt-QUERY),
 * aber DIESELBE Antwort-Struktur (mt7922_mcu_rxd, s.o.) -- deshalb kann
 * mt7922_mcu_antwort_warten() unveraendert wiederverwendet werden. Wird
 * ausschliesslich fuer BSS_INFO_UPDATE/STA_REC_UPDATE gebraucht (siehe
 * unten), nicht fuer den Firmware-Download aus Schritt 4. */
struct mt7922_mcu_uni_txd {
    uint32_t txd[8];
    uint16_t len;         /* wie mt7922_mcu_txd->len: OHNE txd[8] selbst */
    uint16_t cid;
    uint8_t  rsv;
    uint8_t  pkt_type;
    uint8_t  frag_n;
    uint8_t  seq;
    uint16_t checksum;     /* 0 = keine Pruefsumme (mt76_connac_mcu.h-Kommentar) */
    uint8_t  s2d_index;
    uint8_t  option;
    uint8_t  rsv1[4];
} __attribute__((packed));

#define MCU_UNI_CMD_BSS_INFO_UPDATE  0x02u
#define MCU_UNI_CMD_STA_REC_UPDATE   0x03u

/* option-Bitfeld (mt76_connac_mcu.h-Kommentar an struct
 * mt76_connac2_mcu_uni_txd): BIT0 = FW-Antwort anfordern, BIT1 = "ist
 * ein UNI-Kommando" (immer 1 hier, sonst waer's kein UNI-Kommando),
 * BIT2 = SET (1) statt QUERY (0). Wir stellen ausschliesslich SET-
 * Kommandos mit angeforderter Antwort -- entspricht real
 * MCU_CMD_UNI_EXT_ACK. */
#define MCU_CMD_UNI_EXT_ACK   0x07u

/* CONNECTION_INFRA_STA = STA_TYPE_STA(BIT0) | NETWORK_INFRA(BIT16) --
 * die einzige Verbindungsart, die wlan80211.h ueberhaupt kennt
 * (Infrastruktur-Modus, siehe dortige Vereinfachungsliste). */
#define MT7922_CONN_TYPE_INFRA_STA  0x00010001u

/* CONN_STATE_* (mt76_connac_mcu.h) -- bewusst dieselben Zahlenwerte wie
 * wlan80211_karte.firmware_verbindung_setzen()s conn_state-Parameter
 * (siehe wlan80211.h), keine Umrechnung noetig. */
#define MT7922_CONN_STATE_DISCONNECT   0u
#define MT7922_CONN_STATE_CONNECT      1u
#define MT7922_CONN_STATE_PORT_SECURE  2u

/* Ein UNI-Kommando versenden -- gleiches Speicherverwaltungsmuster wie
 * mt7922_mcu_senden() (dma_alloc() ohne Free, hier unkritisch: nur beim
 * Verbindungsauf-/-abbau aufgerufen, nicht pro Datenrahmen). Immer ueber
 * den TX_MCU_WM-Ring/-Queue -- UNI-Kommandos gibt es bei uns nur fuer
 * BSS/STA-Konfiguration, nie fuer FWDL. */
static int mt7922_mcu_uni_senden(uint16_t cid, const void* nutzlast, uint16_t nutzlast_len, uint8_t* seq_out) {
    uint16_t gesamt_len = (uint16_t)(sizeof(struct mt7922_mcu_uni_txd) + nutzlast_len);
    uint8_t* paket = (uint8_t*)dma_alloc(gesamt_len, 4);
    if (!paket) {
        serial_debug_print("[mt7922] UNI-MCU-Kommando: Speicherreservierung fehlgeschlagen.\n");
        return 0;
    }
    memset(paket, 0, gesamt_len);
    struct mt7922_mcu_uni_txd* txd = (struct mt7922_mcu_uni_txd*)paket;

    g_mcu_seq = (uint8_t)((g_mcu_seq + 1) & 0xf);
    if (g_mcu_seq == 0) g_mcu_seq = 1;
    uint8_t seq = g_mcu_seq;

    txd->txd[0] = (((uint32_t)MT_TX_MCU_PORT_RX_Q0 << 25) & MT_TXD0_Q_IDX) |
                  (((uint32_t)MT_TX_TYPE_CMD << 23) & MT_TXD0_PKT_FMT) |
                  ((uint32_t)gesamt_len & MT_TXD0_TX_BYTES);
    txd->txd[1] = MT_TXD1_LONG_FORMAT | (((uint32_t)MT_HDR_FORMAT_CMD << 16) & MT_TXD1_HDR_FORMAT);

    txd->len = (uint16_t)(gesamt_len - sizeof(txd->txd));
    txd->cid = cid;
    txd->pkt_type = MCU_PKT_ID;
    txd->seq = seq;
    txd->s2d_index = MCU_S2D_H2N;
    txd->option = MCU_CMD_UNI_EXT_ACK;

    if (nutzlast_len && nutzlast) memcpy(paket + sizeof(struct mt7922_mcu_uni_txd), nutzlast, nutzlast_len);

    struct mt7922_ring* ring = &g_karte.tx_mcu;
    uint16_t idx = ring->naechster;
    ring->deskriptoren[idx].buf0 = dma_phys(paket);
    ring->deskriptoren[idx].ctrl = (((uint32_t)gesamt_len << MT_DMA_CTL_SD_LEN0_SHIFT) & MT_DMA_CTL_SD_LEN0) |
                                   MT_DMA_CTL_LAST_SEC0;

    ring->naechster = (uint16_t)((idx + 1) % ring->anzahl);
    mt7922_ring_cpu_idx_setzen(MT_TX_RING_BASE, MT7921_TXQ_MCU_WM, ring->naechster);

    if (seq_out) *seq_out = seq;
    return 1;
}

/* mt76_connac_bss_basic_tlv (mt76_connac_mcu.h) -- Feldreihenfolge 1:1
 * uebernommen. UNI_BSS_INFO_BASIC = 0 (Tag-Enum in derselben Datei). */
#define UNI_BSS_INFO_BASIC  0u

struct mt7922_bss_basic_tlv {
    uint16_t tag;
    uint16_t len;
    uint8_t  active;
    uint8_t  omac_idx;
    uint8_t  hw_bss_idx;
    uint8_t  band_idx;
    uint32_t conn_type;
    uint8_t  conn_state;
    uint8_t  wmm_idx;
    uint8_t  bssid[6];
    uint16_t bmc_tx_wlan_idx;
    uint16_t bcn_interval;
    uint8_t  dtim_period;
    uint8_t  phymode;
    uint16_t sta_idx;
    uint16_t nonht_basic_phy;
    uint8_t  phymode_ext;
    uint8_t  link_idx;
} __attribute__((packed));

struct mt7922_bss_info_req {
    uint8_t  bss_idx;
    uint8_t  pad[3];
    struct mt7922_bss_basic_tlv basic;
} __attribute__((packed));

/* BSS_INFO_UPDATE senden -- richtet unsere (einzige) BSS-Instanz Idx 0
 * in der Firmware ein bzw. aktualisiert ihren Verbindungsstatus. Wird
 * von wlan80211.c ueber firmware_verbindung_setzen() aufgerufen (siehe
 * wlan80211.h/.c), NICHT direkt.
 *
 * BEWUSSTE VEREINFACHUNGEN (ehrlich benannt, siehe WLAN_STATUS.md):
 *   - omac_idx/hw_bss_idx/band_idx immer 0 -- wir haben nur eine
 *     BSS-Instanz auf Band0, kein Multi-BSSID/AP-Modus.
 *   - phymode/nonht_basic_phy bleiben 0 (kein "echter" PHY-Modus-Wert
 *     wie im Original per Bitmaske aus den Sender-Faehigkeiten
 *     berechnet) -- ungewiss, ob die Firmware das so unkommentiert
 *     akzeptiert oder eine Mindestangabe (z.B. "G" fuer 2,4GHz)
 *     erwartet; naechste Stelle zum Gegenpruefen auf echter Hardware.
 *   - bcn_interval/dtim_period bleiben 0 (wir sind Station, keine
 *     eigene Bake -- der echte Treiber uebernimmt hier eigentlich die
 *     Werte AUS der Bake des Access Points, die wir zwar beim Scan
 *     sehen, aber in wlan80211_netzwerk nicht mitspeichern). */
static int mt7922_mcu_bss_info_setzen(const uint8_t bssid[6], uint8_t conn_state) {
    if (!g_karte.wfdma_bereit || g_stufe_fehler) return 0;

    struct mt7922_bss_info_req req;
    memset(&req, 0, sizeof(req));
    req.basic.tag = UNI_BSS_INFO_BASIC;
    req.basic.len = sizeof(req.basic);
    req.basic.active = 1;
    req.basic.conn_type = MT7922_CONN_TYPE_INFRA_STA;
    req.basic.conn_state = conn_state;
    memcpy(req.basic.bssid, bssid, 6);
    req.basic.bmc_tx_wlan_idx = MT7922_WLAN_IDX;
    req.basic.sta_idx = MT7922_WLAN_IDX;

    uint8_t seq;
    if (!mt7922_mcu_uni_senden(MCU_UNI_CMD_BSS_INFO_UPDATE, &req, sizeof(req), &seq)) return 0;
    if (!mt7922_mcu_antwort_warten(seq, 0, 0, 0, MT7922_MCU_TIMEOUT_MS)) {
        serial_debug_print("[mt7922] BSS_INFO_UPDATE: keine Firmware-Antwort (Timeout).\n");
        return 0;
    }
    return 1;
}

/* sta_req_hdr + sta_rec_basic (mt76_connac_mcu.h) -- Feldreihenfolge
 * 1:1 uebernommen. STA_REC_BASIC = 0, STA_REC_WTBL = 13 (Tag-Enum in
 * derselben Datei). */
#define STA_REC_BASIC  0u
#define STA_REC_WTBL   13u

struct mt7922_sta_req_hdr {
    uint8_t  bss_idx;
    uint8_t  wlan_idx_lo;
    uint16_t tlv_num;
    uint8_t  is_tlv_append;
    uint8_t  muar_idx;
    uint8_t  wlan_idx_hi;
    uint8_t  rsv;
} __attribute__((packed));

struct mt7922_sta_rec_basic {
    uint16_t tag;
    uint16_t len;
    uint32_t conn_type;
    uint8_t  conn_state;
    uint8_t  qos;
    uint16_t aid;
    uint8_t  peer_addr[6];
    uint16_t extra_info;
} __attribute__((packed));

/* ─── Schritt 8: STA_REC_WTBL (Hardware-Stationstabelle, WTBL) ───
 * wtbl_req_hdr/wtbl_generic/wtbl_rx/wtbl_hdr_trans (mt76_connac_mcu.h)
 * -- Feldreihenfolge 1:1 uebernommen. WTBL_GENERIC=0, WTBL_RX=1,
 * WTBL_HDR_TRANS=6 (eigener Tag-Enum, NICHT derselbe wie STA_REC_*).
 * Anders als die uebrigen WTBL_*-TLVs (HT/VHT/BA/SMPS/...) sind
 * GENERIC/RX/HDR_TRANS die einzigen drei, die der echte Treiber in
 * mt76_connac_mcu_sta_cmd() IMMER (nicht bedingt durch Sender-
 * Faehigkeiten) anhaengt -- HT/VHT/SMPS/BA haengen an 802.11n/ac-
 * Faehigkeiten, die wlan80211.h bewusst nicht unterstuetzt (siehe
 * dortige Vereinfachungsliste), deshalb bleiben sie hier weg. */
#define WTBL_GENERIC    0u
#define WTBL_RX         1u
#define WTBL_HDR_TRANS  6u
#define WTBL_RESET_AND_SET  1u  /* wtbl_req_hdr.operation -- 1:1 mt76_connac_mcu_sta_cmd() */

struct mt7922_wtbl_req_hdr {
    uint8_t  wlan_idx_lo;
    uint8_t  operation;
    uint16_t tlv_num;
    uint8_t  wlan_idx_hi;
    uint8_t  rsv[3];
} __attribute__((packed));

struct mt7922_wtbl_generic_tlv {
    uint16_t tag;
    uint16_t len;
    uint8_t  peer_addr[6];
    uint8_t  muar_idx;
    uint8_t  skip_tx;
    uint8_t  cf_ack;
    uint8_t  qos;
    uint8_t  mesh;
    uint8_t  adm;
    uint16_t partial_aid;
    uint8_t  baf_en;
    uint8_t  aad_om;
} __attribute__((packed));

struct mt7922_wtbl_rx_tlv {
    uint16_t tag;
    uint16_t len;
    uint8_t  rcid;
    uint8_t  rca1;
    uint8_t  rca2;
    uint8_t  rv;
    uint8_t  rsv[4];
} __attribute__((packed));

struct mt7922_wtbl_hdr_trans_tlv {
    uint16_t tag;
    uint16_t len;
    uint8_t  to_ds;
    uint8_t  from_ds;
    uint8_t  no_rx_trans;
    uint8_t  rsv;
} __attribute__((packed));

/* Das aeussere STA_REC_WTBL-TLV selbst -- seine eigene "len" umfasst
 * (wie bei jedem TLV in diesem Protokoll) sich selbst UND alles darin
 * Verschachtelte: 4 (eigener Tag/Len) + 8 (wtbl_req_hdr) + 20 (generic)
 * + 12 (rx) + 8 (hdr_trans) = 52 Byte, 1:1 nachvollzogen aus
 * mt76_connac_mcu_add_nested_tlv()s "sta_hdr->len += len"-Aufsummierung
 * im echten Treiber -- bei uns als fester C-Struct statt dynamisch
 * ueber ein sk_buff aufgebaut, da wir IMMER genau dieselben drei
 * verschachtelten TLVs senden (kein bedingter HT/VHT/SMPS/BA-Anteil,
 * siehe Kommentar oben). */
struct mt7922_sta_rec_wtbl_tlv {
    uint16_t tag;
    uint16_t len;
    struct mt7922_wtbl_req_hdr wtbl_hdr;
    struct mt7922_wtbl_generic_tlv generic;
    struct mt7922_wtbl_rx_tlv rx;
    struct mt7922_wtbl_hdr_trans_tlv hdr_trans;
} __attribute__((packed));

struct mt7922_sta_rec_req {
    struct mt7922_sta_req_hdr hdr;
    struct mt7922_sta_rec_basic basic;
    struct mt7922_sta_rec_wtbl_tlv wtbl;
} __attribute__((packed));

/* STA_REC_UPDATE senden -- legt/aktualisiert den einzigen Firmware-
 * Stationseintrag (WLAN_IDX 0, siehe MT7922_WLAN_IDX) fuer den Access
 * Point, mit dem wir gerade verbunden sind/werden, JETZT MIT
 * STA_REC_WTBL (Schritt 8) -- die zuvor (Schritt 7) fehlende
 * Hardware-Stationstabellen-Konfiguration. Ohne WTBL_GENERIC/WTBL_RX
 * war unklar, ob die Firmware fuer diesen WLAN_IDX ueberhaupt Rahmen
 * annimmt/weiterleitet -- das ist jetzt die groesste bekannte Luecke
 * NICHT mehr.
 *
 * BEWUSST WEGGELASSEN (siehe Tag-Kommentar oben): WTBL_HT/VHT/SMPS/BA
 * (haengen an 802.11n/ac-Faehigkeiten, die wlan80211.h nicht anbietet)
 * und STA_REC_KEY/KEY_V2 (Hardware-Verschluesselung -- wir machen WPA2
 * komplett in Software ueber rohe CCMP-Rahmen, siehe wpa2.c, die
 * Firmware soll hier NICHT selbst ent-/verschluesseln). */
#define MT7922_CONN_TYPE_INFRA_AP  0x00010002u   /* CONNECTION_INFRA_AP: Gegenstelle eines Stations-Anschlusses ist der Access Point */
#define MT7922_CONN_TYPE_INFRA_BC  0x00010020u   /* CONNECTION_INFRA_BC */
static int mt7922_mcu_sta_rec_senden(uint16_t wlan_idx, uint32_t conn_type, const uint8_t peer_addr[6], uint16_t aid, uint8_t conn_state) {
    if (!g_karte.wfdma_bereit || g_stufe_fehler) return 0;

    struct mt7922_sta_rec_req req;
    memset(&req, 0, sizeof(req));
    req.hdr.bss_idx = 0;
    req.hdr.wlan_idx_lo = (uint8_t)(wlan_idx & 0xFFu);
    req.hdr.wlan_idx_hi = (uint8_t)((wlan_idx >> 8) & 0xFFu);
    req.hdr.tlv_num = 2;           /* STA_REC_BASIC + STA_REC_WTBL */
    req.hdr.is_tlv_append = 1;     /* 1:1 __mt76_connac_mcu_alloc_sta_req() -- war in Schritt 7 faelschlich 0 */

    req.basic.tag = STA_REC_BASIC;
    req.basic.len = sizeof(req.basic);
    req.basic.conn_type = conn_type;
    req.basic.conn_state = conn_state;
    req.basic.qos = 0;
    req.basic.aid = aid;
    memcpy(req.basic.peer_addr, peer_addr, 6);

    req.wtbl.tag = STA_REC_WTBL;
    req.wtbl.len = sizeof(req.wtbl);

    req.wtbl.wtbl_hdr.wlan_idx_lo = (uint8_t)(wlan_idx & 0xFFu);
    req.wtbl.wtbl_hdr.wlan_idx_hi = (uint8_t)((wlan_idx >> 8) & 0xFFu);
    req.wtbl.wtbl_hdr.operation = WTBL_RESET_AND_SET;
    req.wtbl.wtbl_hdr.tlv_num = 3;   /* GENERIC + RX + HDR_TRANS */

    req.wtbl.generic.tag = WTBL_GENERIC;
    req.wtbl.generic.len = sizeof(req.wtbl.generic);
    memcpy(req.wtbl.generic.peer_addr, peer_addr, 6);
    req.wtbl.generic.muar_idx = 0;          /* unsere einzige BSS-Instanz, siehe BSS_INFO */
    req.wtbl.generic.qos = 0;               /* kein WMM/QoS, siehe wlan80211.h-Vereinfachung */
    req.wtbl.generic.partial_aid = aid;     /* UNSERE eigene AID (vom AP zugewiesen), nicht die des Peers */

    req.wtbl.rx.tag = WTBL_RX;
    req.wtbl.rx.len = sizeof(req.wtbl.rx);
    req.wtbl.rx.rca1 = 1;   /* wir sind Station, nie Access Point (vif->type != AP im echten Treiber) */
    req.wtbl.rx.rca2 = 1;
    req.wtbl.rx.rv = 1;

    req.wtbl.hdr_trans.tag = WTBL_HDR_TRANS;
    req.wtbl.hdr_trans.len = sizeof(req.wtbl.hdr_trans);
    req.wtbl.hdr_trans.to_ds = 1;         /* Station-Modus: Rahmen gehen Richtung Distribution System */
    req.wtbl.hdr_trans.from_ds = 0;
    req.wtbl.hdr_trans.no_rx_trans = 1;   /* HDR_TRANS ist chipweit abgeschaltet, siehe mt7922_wfdma_init() -- konsistent auch pro Station */

    uint8_t seq;
    if (!mt7922_mcu_uni_senden(MCU_UNI_CMD_STA_REC_UPDATE, &req, sizeof(req), &seq)) return 0;
    if (!mt7922_mcu_antwort_warten(seq, 0, 0, 0, MT7922_MCU_TIMEOUT_MS)) {
        serial_debug_print("[mt7922] STA_REC_UPDATE: keine Firmware-Antwort (Timeout).\n");
        return 0;
    }
    return 1;
}

static int mt7922_mcu_sta_rec_setzen(const uint8_t peer_addr[6], uint16_t aid, uint8_t conn_state) {
    return mt7922_mcu_sta_rec_senden(MT7922_WLAN_IDX, MT7922_CONN_TYPE_INFRA_AP, peer_addr, aid, conn_state);
}

/* Wird als wlan80211_karte.firmware_verbindung_setzen eingetragen (siehe
 * wlan80211.h/mt7922_wlan_einrichten() unten). Setzt BSS_INFO und
 * STA_REC IMMER zusammen -- reicht bei einer einzigen BSS-Instanz/einem
 * einzigen Stationseintrag (siehe MT7922_WLAN_IDX). Ein Fehlschlag wird
 * nur geloggt, nicht an wlan80211.c zurueckgemeldet: der eigentliche
 * Verbindungsaufbau laeuft weiterhin komplett softwareseitig (siehe
 * Schritt 6a-Kommentar bei mt7922_band0_roh_senden -- diese Funktion ist
 * eine Zusatzmassnahme fuer die Firmware, kein Ersatz fuer die 802.11-
 * Zustandsmaschine in wlan80211.c). */
static int mt7922_firmware_verbindung_setzen(void* chip_kontext, const uint8_t bssid[6],
                                              uint16_t aid, uint8_t conn_state) {
    (void)chip_kontext;
    int ok1 = mt7922_mcu_bss_info_setzen(bssid, conn_state);
    int ok2 = mt7922_mcu_sta_rec_setzen(bssid, aid, conn_state);
    if (ok2) g_tx_wlan_idx = MT7922_WLAN_IDX;   /* ab jetzt Rahmen ueber den Eintrag des Access Points senden */
    if (!ok1 || !ok2) {
        serial_debug_print("[mt7922] BSS_INFO/STA_REC-Aktualisierung teilweise fehlgeschlagen (siehe vorherige Zeile(n)).\n");
    }
    return ok1 && ok2;
}

/* ─── Schritt 9: Kanalwechsel (MCU_EXT_CMD(CHANNEL_SWITCH)) ───
 * Anders als BSS_INFO/STA_REC_UPDATE (UNI-Kommandos, Schritt 7) ist
 * CHANNEL_SWITCH ein "erweitertes" Kommando im PLAIN mcu_txd-Format aus
 * Schritt 4 (struct mt7922_mcu_txd) -- das Format hat dafuer extra Felder
 * (ext_cid/ext_cid_ack/set_query), die Schritt 4 selbst nie befuellt hat
 * (nur fuer einfache Firmware-Download-Kommandos gebraucht). cid ist
 * dabei IMMER der feste Sammelwert MCU_CMD_EXT_CID (0xed) -- das
 * eigentliche Kommando steckt im separaten ext_cid-Feld
 * (MCU_EXT_CMD_CHANNEL_SWITCH = 0x08), 1:1 mt76_connac_mcu.h. */
#define MCU_CMD_EXT_CID              0xedu
#define MCU_EXT_CMD_CHANNEL_SWITCH   0x08u
#define MCU_Q_SET                    1u

/* Ein erweitertes (ext_cid) MCU-Kommando versenden -- gleiches
 * Speicherverwaltungs-/Ringmuster wie mt7922_mcu_senden()/
 * mt7922_mcu_uni_senden(), diesmal mit dem Schritt-4-Kopfformat, aber
 * MIT den dort ungenutzt gebliebenen ext_cid/ext_cid_ack/set_query-
 * Feldern befuellt -- 1:1 mt76_connac2_mcu_fill_message()s "else"-Zweig
 * (nicht der UNI-Zweig). */
static int mt7922_mcu_ext_senden(uint8_t ext_cid, const void* nutzlast, uint16_t nutzlast_len, uint8_t* seq_out) {
    if (!mt7922_ring_platz_frei(&g_karte.tx_mcu, MT_TX_RING_BASE, MT7921_TXQ_MCU_WM)) return 0;
    uint16_t gesamt_len = (uint16_t)(sizeof(struct mt7922_mcu_txd) + nutzlast_len);
    uint8_t* paket = (uint8_t*)dma_alloc(gesamt_len, 4);
    if (!paket) {
        serial_debug_print("[mt7922] Erweitertes MCU-Kommando: Speicherreservierung fehlgeschlagen.\n");
        return 0;
    }
    memset(paket, 0, gesamt_len);
    struct mt7922_mcu_txd* txd = (struct mt7922_mcu_txd*)paket;

    g_mcu_seq = (uint8_t)((g_mcu_seq + 1) & 0xf);
    if (g_mcu_seq == 0) g_mcu_seq = 1;
    uint8_t seq = g_mcu_seq;

    txd->txd[0] = (((uint32_t)MT_TX_MCU_PORT_RX_Q0 << 25) & MT_TXD0_Q_IDX) |
                  (((uint32_t)MT_TX_TYPE_CMD << 23) & MT_TXD0_PKT_FMT) |
                  ((uint32_t)gesamt_len & MT_TXD0_TX_BYTES);
    txd->txd[1] = MT_TXD1_LONG_FORMAT | (((uint32_t)MT_HDR_FORMAT_CMD << 16) & MT_TXD1_HDR_FORMAT);

    txd->len = (uint16_t)(gesamt_len - sizeof(txd->txd));
    txd->pq_id = (uint16_t)MCU_PQ_ID(MT_TX_PORT_IDX_MCU, MT_TX_MCU_PORT_RX_Q0);
    txd->cid = MCU_CMD_EXT_CID;
    txd->pkt_type = MCU_PKT_ID;
    txd->set_query = MCU_Q_SET;
    txd->seq = seq;
    txd->ext_cid = ext_cid;
    txd->s2d_index = MCU_S2D_H2N;
    txd->ext_cid_ack = 1;

    if (nutzlast_len && nutzlast) memcpy(paket + sizeof(struct mt7922_mcu_txd), nutzlast, nutzlast_len);

    struct mt7922_ring* ring = &g_karte.tx_mcu;
    uint16_t idx = ring->naechster;
    ring->deskriptoren[idx].buf0 = dma_phys(paket);
    ring->deskriptoren[idx].ctrl = (((uint32_t)gesamt_len << MT_DMA_CTL_SD_LEN0_SHIFT) & MT_DMA_CTL_SD_LEN0) |
                                   MT_DMA_CTL_LAST_SEC0;

    ring->naechster = (uint16_t)((idx + 1) % ring->anzahl);
    mt7922_ring_cpu_idx_setzen(MT_TX_RING_BASE, MT7921_TXQ_MCU_WM, ring->naechster);

    if (seq_out) *seq_out = seq;
    return 1;
}

/* mt7921_mcu_set_chan_info()s Request-Struct (mt7921/mcu.c, per Upload
 * vorhanden) -- Feldreihenfolge UND Gesamtgroesse (76 Byte, inkl.
 * rsv1[57]-Fuellfeld) 1:1 uebernommen, auch wenn die meisten Felder bei
 * uns bewusst auf einem festen Wert bleiben (siehe Funktion unten). */
struct mt7922_chan_info_req {
    uint8_t  control_ch;
    uint8_t  center_ch;
    uint8_t  bw;
    uint8_t  tx_streams_num;
    uint8_t  rx_streams;
    uint8_t  switch_reason;
    uint8_t  band_idx;
    uint8_t  center_ch2;
    uint16_t cac_case;
    uint8_t  channel_band;
    uint8_t  rsv0;
    uint32_t outband_freq;
    uint8_t  txpower_drop;
    uint8_t  ap_bw;
    uint8_t  ap_center_ch;
    uint8_t  rsv1[57];
} __attribute__((packed));

#define MT7922_CH_BW_20        0u  /* mt76_connac_chan_bw(): 20 MHz -- die einzige Bandbreite, die wlan80211.h anbietet (kein HT/VHT) */
#define MT7922_CH_SWITCH_NORMAL 0u /* CH_SWITCH_NORMAL, mt76_connac_mcu.h */
#define MT7922_CH_BAND_2G      0u  /* NL80211_BAND_2GHZ */
#define MT7922_CH_BAND_5G      1u  /* NL80211_BAND_5GHZ */

/* Wird als wlan80211_karte.kanal_setzen eingetragen (Schritt 9). Anders
 * als kanal_setzen() bei ath5k/ath9k/RTL8822BE (direkte Baseband-/RF-
 * Registerschreibvorgaenge) laeuft der komplette Kanalwechsel bei
 * MT7922 ausschliesslich ueber dieses eine MCU-Kommando -- das Chip-
 * interne Baseband/RF wird von der Firmware selbst umgeschaltet, wir
 * geben ihr nur die Zielparameter vor.
 *
 * Band wird aus der Kanalnummer selbst abgeleitet (<=14 -> 2,4GHz,
 * sonst 5GHz) -- wlan80211_karte.kanal_setzen() bekommt nur die nackte
 * Kanalnummer ohne Bandangabe, aber wlan80211.c scannt beide Baender
 * (1-14 und die feste 5GHz-Liste in g_scan_kanaele_5g[], keine
 * Ueberschneidung der Zahlenbereiche moeglich).
 *
 * BEWUSSTE VEREINFACHUNGEN: immer 20 MHz Bandbreite (kein HT/VHT, siehe
 * wlan80211.h), immer ein Sende-/Empfangspfad (kein MIMO/antenna_mask-
 * Konzept in diesem Betriebssystem), band_idx immer 0 (nur eine
 * physische Band-Instanz angesprochen). KEIN 6-GHz-Kanal moeglich --
 * das beschraenkt sich hier nicht auf diese Funktion, wlan80211.c
 * scannt 6GHz ueberhaupt nicht (siehe dortige g_scan_kanaele_5g[]/
 * Kanalschleifen) -- fuer einen WiFi-6E-Chip wie MT7922 der groesste
 * ungenutzte Teil seiner eigentlichen Faehigkeiten, aber ausserhalb
 * des Umfangs eines reinen Kanalwechsel-Kommandos (braeuchte Aenderungen
 * an wlan80211.c/.h selbst, u.a. eine dritte Kanalliste und
 * MT7922_CH_BAND_6G-Behandlung dort). outband_freq/ap_bw/ap_center_ch/
 * cac_case bleiben 0 (nur fuer Access-Point-/DFS-/80+80-Betrieb
 * relevant, den dieses Betriebssystem nicht anbietet). */
static int mt7922_mcu_kanal_setzen(uint8_t kanal) {
    g_kanal_aktuell = kanal;
    if (!g_karte.wfdma_bereit) return 0;
    if (g_stufe_fehler || g_mcu_tot) { g_diag.kanal_fehl++; return 0; }   /* Firmware nicht geladen: nicht 2 s je Kanal auf eine Antwort warten, die nie kommt */

    struct mt7922_chan_info_req req;
    memset(&req, 0, sizeof(req));
    req.control_ch = kanal;
    req.center_ch = kanal;   /* 20 MHz: Kontroll- und Mittenkanal sind identisch */
    req.bw = MT7922_CH_BW_20;
    req.tx_streams_num = 1;
    req.rx_streams = 1;
    req.switch_reason = MT7922_CH_SWITCH_NORMAL;
    req.band_idx = 0;
    req.channel_band = (kanal <= 14) ? MT7922_CH_BAND_2G : MT7922_CH_BAND_5G;

    uint8_t seq;
    if (!mt7922_mcu_ext_senden(MCU_EXT_CMD_CHANNEL_SWITCH, &req, sizeof(req), &seq)) { g_mcu_tot = 1; g_diag.kanal_fehl++; return 0; }
    if (!mt7922_mcu_antwort_warten(seq, 0, 0, 0, MT7922_MCU_TIMEOUT_MS)) {
        serial_debug_print("[mt7922] CHANNEL_SWITCH: keine Firmware-Antwort (Timeout).\n");
        g_diag.kanal_fehl++;
        if (!g_diag.kanal_ok) g_mcu_tot = 1;   /* noch nie ein Kanalwechsel beantwortet: Firmware nimmt keine Kommandos an */
        return 0;
    }
    g_diag.kanal_ok++;
    return 1;
}

/* Wird als wlan80211_karte.kanal_setzen eingetragen -- Signatur passt
 * bereits (int(*)(void*, uint8_t)), siehe wlan80211.h. */
static void mt7922_rx_filter_oeffnen(void) {
    if (!g_karte.datenpfad_bereit) return;
    uint32_t v = reg_r32(MT_WF_RFCR_BAR);
    if (v != MT_WF_RFCR_OFFEN_WERT) { g_dbg_rfcr_gefunden = v; reg_w32(MT_WF_RFCR_BAR, MT_WF_RFCR_OFFEN_WERT); g_dbg_rfcr_zaehler++; }
}

static int mt7922_kanal_setzen(void* chip_kontext, uint8_t kanal) {
    (void)chip_kontext;
    mt7922_rx_filter_oeffnen();
    return mt7922_mcu_kanal_setzen(kanal);
}

/* Patch-Semaphore holen/freigeben (mt76_connac_mcu_patch_sem_ctrl(),
 * MCU_CMD_PATCH_SEM_CONTROL) -- muss laut echtem Treiber vor jedem
 * Patch-Download geholt und danach wieder freigegeben werden. */
static int mt7922_mcu_patch_sem_status(int holen) {
    struct mt7922_mcu_patch_sem_req req;
    req.op = holen ? PATCH_SEM_GET : PATCH_SEM_RELEASE;
    uint8_t seq;
    if (!mt7922_mcu_senden(&g_karte.tx_mcu, MT_TX_RING_BASE, MT7921_TXQ_MCU_WM,
                            MCU_CMD_PATCH_SEM_CONTROL, MT_TX_MCU_PORT_RX_Q0, MCU_S2D_H2N,
                            &req, sizeof(req), &seq))
        return -1;
    if (!mt7922_mcu_antwort_warten(seq, 0, 0, 0, MT7922_MCU_TIMEOUT_MS))
        return -1;
    return (int)g_mcu_status32;   /* 0 = Semaphore belegt, 1 = Patch schon geladen, 2 = Semaphore erhalten, 3 = freigegeben */
}

static int mt7922_mcu_patch_sem_ctrl(int holen) {
    int status = mt7922_mcu_patch_sem_status(holen);
    if (status < 0) return 0;
    return holen ? (status == PATCH_IS_DL || status == PATCH_NOT_DL_SEM_SUCCESS)
                 : (status == PATCH_REL_SEM_SUCCESS);
}

/* mt76_connac_mcu_init_download(): Kommando-ID haengt davon ab, ob die
 * CONNAC2-Patch-Sonderadresse gemeint ist. */
static int mt7922_mcu_init_download(uint32_t addr, uint32_t laenge, uint32_t modus) {
    struct mt7922_mcu_init_download_req req;
    req.addr = addr;
    req.len = laenge;
    req.mode = modus;
    uint8_t cid = (addr == MT7922_MCU_PATCH_ADDR) ? MCU_CMD_PATCH_START_REQ : MCU_CMD_TARGET_ADDRESS_LEN_REQ;
    uint8_t seq;
    if (!mt7922_mcu_senden(&g_karte.tx_mcu, MT_TX_RING_BASE, MT7921_TXQ_MCU_WM,
                            cid, MT_TX_MCU_PORT_RX_Q0, MCU_S2D_H2N, &req, sizeof(req), &seq))
        return 0;
    return mt7922_mcu_antwort_warten(seq, 0, 0, 0, MT7922_MCU_TIMEOUT_MS);
}

/* Firmware in MT7922_MCU_FWDL_CHUNK-grossen Haeppchen ueber die
 * TX-FWDL-Ring/Queue verschicken (MCU_CMD_FW_SCATTER). Laut echtem
 * Treiber reine Datenuebertragung ohne Antwort je Haeppchen. */
static int mt7922_mcu_fw_scatter(const uint8_t* daten, uint32_t laenge) {
    g_diag.pa_chunks_soll += (int)((laenge + MT7922_MCU_FWDL_CHUNK - 1) / MT7922_MCU_FWDL_CHUNK);
    /* Linux (mt76_connac2_mcu_fill_message): FW_SCATTER bekommt KEINEN TXD/MCU-Kopf -- die Firmwarebytes gehen roh
     * in die FWDL-Queue (max. 4096 Byte je Stueck). Ein Puffer wird wiederverwendet; vor dem Neubefuellen wartet
     * die Funktion, bis der Chip den Eintrag abgeholt hat (DMA_IDX == CPU_IDX). */
    static uint8_t* puffer = 0;
    if (!puffer) { puffer = (uint8_t*)dma_alloc(MT7922_MCU_FWDL_CHUNK, 4); if (!puffer) return 0; }
    struct mt7922_ring* ring = &g_karte.tx_fwdl;
    uint32_t regs = MT_TX_RING_BASE + (uint32_t)MT7921_TXQ_FWDL * MT_RING_SIZE;
    uint32_t versendet = 0;
    while (versendet < laenge) {
        uint32_t chunk = laenge - versendet;
        if (chunk > MT7922_MCU_FWDL_CHUNK) chunk = MT7922_MCU_FWDL_CHUNK;
        memcpy(puffer, daten + versendet, chunk);
        uint16_t idx = ring->naechster;
        ring->deskriptoren[idx].buf0 = dma_phys(puffer);
        ring->deskriptoren[idx].ctrl = (((uint32_t)chunk << MT_DMA_CTL_SD_LEN0_SHIFT) & MT_DMA_CTL_SD_LEN0) | MT_DMA_CTL_LAST_SEC0;
        ring->naechster = (uint16_t)((idx + 1) % ring->anzahl);
        mt7922_ring_cpu_idx_setzen(MT_TX_RING_BASE, MT7921_TXQ_FWDL, ring->naechster);
        int abgeholt = 0;
        for (int ms = 0; ms < 1000; ms++) {
            if ((reg_r32(regs + MT_RING_REG_DMA_IDX) & 0xFFFFu) == ring->naechster) { abgeholt = 1; break; }
            if (mt7922_kooperativ) { timer_lebenszeichen(); int lt = kernel_lock_ganz_freigeben(); task_yield(); timer_busy_delay_ms(1); kernel_lock_wieder_holen(lt); }
            else timer_busy_delay_ms(1);
        }
        if (!abgeholt) { g_diag.fw_schritt = "FWDL-Ring: Chip holt nicht ab"; g_diag.fw_wert = (int)reg_r32(regs + MT_RING_REG_DMA_IDX); return 0; }
        versendet += chunk;
        g_diag.pa_chunks++;
        /* __mt76_mcu_send_firmware(): "if (mt76_is_mmio(dev)) mdelay(5);" -- die MCU braucht Zeit, jedes Stueck zu verarbeiten. Ohne die
         * Pause staut sich der Chip nach etwa 34 Stuecken (der DMA nimmt nichts mehr ab). */
        if (mt7922_kooperativ) { timer_lebenszeichen(); int lt = kernel_lock_ganz_freigeben(); task_yield(); timer_busy_delay_ms(5); kernel_lock_wieder_holen(lt); }
        else timer_busy_delay_ms(5);
    }
    return 1;
}

/* MCU_CMD_PATCH_FINISH_REQ -- Patch-Download abschliessen, Firmware
 * darf danach anlaufen. */
static int mt7922_mcu_start_patch(void) {
    uint8_t seq;
    uint8_t req[4] = {0, 0, 0, 0};   /* check_crc = 0 + 3 reservierte Byte */
    if (!mt7922_mcu_senden(&g_karte.tx_mcu, MT_TX_RING_BASE, MT7921_TXQ_MCU_WM,
                            MCU_CMD_PATCH_FINISH_REQ, MT_TX_MCU_PORT_RX_Q0, MCU_S2D_H2N,
                            req, sizeof(req), &seq))
        return 0;
    if (!mt7922_mcu_antwort_warten(seq, 0, 0, 0, MT7922_MCU_TIMEOUT_MS)) { g_diag.pa_finish = -1; return 0; }
    g_diag.pa_finish = (int)g_mcu_status32;
    return g_mcu_status32 == 0;   /* Linux: ret = Statusbyte, ungleich 0 = "Failed to start patch" */
}

/* mt76_connac_mcu_start_firmware(): MCU_CMD_FW_START_REQ, startet den
 * geladenen RAM-Code. */
static int mt7922_mcu_start_firmware(uint32_t addr, uint32_t option) {
    struct mt7922_mcu_fw_start_req req;
    req.option = option;
    req.addr = addr;
    uint8_t seq;
    if (!mt7922_mcu_senden(&g_karte.tx_mcu, MT_TX_RING_BASE, MT7921_TXQ_MCU_WM,
                            MCU_CMD_FW_START_REQ, MT_TX_MCU_PORT_RX_Q0, MCU_S2D_H2N,
                            &req, sizeof(req), &seq))
        return 0;
    return mt7922_mcu_antwort_warten(seq, 0, 0, 0, MT7922_MCU_TIMEOUT_MS);
}

/* ─── Schritt 4 Orchestrierung ───
 * Die echten Firmwaredateien bestehen aus mehreren Regionen mit je eigener Zieladresse und
 * Verschluesselungsangabe. Aufbau nach mt76_connac2_load_patch() / mt76_connac_mcu_send_ram_firmware()
 * (Linux, mt76_connac_mcu.c), gegen die echten Dateien geprueft:
 *  - Patch (WIFI_MT7922_patch_mcu_1_1_hdr.bin): 96-Byte-Kopf (Big Endian, n_region bei Byte 44), danach
 *    je Region ein 64-Byte-Eintrag (Typ, Offset, Groesse, Zieladresse, Laenge, Schluesselinfo).
 *  - RAM-Code (WIFI_RAM_CODE_MT7922_1.bin): 36-Byte-Trailer am Dateiende (n_region bei Byte 2), davor je
 *    Region ein 40-Byte-Eintrag (Little Endian: Zieladresse, Laenge, Feature-Byte); die Nutzdaten stehen am
 *    Dateianfang hintereinander, in Regionsreihenfolge. Regionen mit Feature-Bit 6 werden nicht geladen
 *    (ihre Laenge zaehlt trotzdem), Feature-Bit 5 setzt die Startadresse ("override"). */
static uint32_t be32f(const uint8_t* p) { return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]; }
static uint32_t le32f(const uint8_t* p) { return ((uint32_t)p[3] << 24) | ((uint32_t)p[2] << 16) | ((uint32_t)p[1] << 8) | p[0]; }

#define DL_MODE_ENCRYPT          (1u << 0)
#define DL_MODE_KEY_IDX_MASK     (3u << 1)
#define DL_MODE_RESET_SEC_IV     (1u << 3)
#define DL_CONFIG_ENCRY_MODE_SEL (1u << 6)
#define FW_START_OVERRIDE        (1u << 0)

static int mt7922_patch_laden(const uint8_t* d, uint32_t len) {
    if (len < 96 + 64) { serial_debug_print("[mt7922] ROM-Patch: Datei zu kurz.\n"); g_diag.fw_schritt = "Datei zu kurz"; return 0; }
    uint32_t n = be32f(d + 44);
    if (n == 0 || n > 8 || 96 + n * 64 > len) { serial_debug_print("[mt7922] ROM-Patch: unerwartete Regionszahl.\n"); g_diag.fw_schritt = "Regionszahl"; g_diag.fw_wert = (int)n; return 0; }
    int sem = mt7922_mcu_patch_sem_status(1);
    g_diag.pa_sem = sem;
    if (sem == (int)PATCH_NOT_DL_SEM_FAIL) {
        /* Semaphore belegt (z.B. von einem frueheren, nicht sauber beendeten Lauf, der Chip behielt den Strom): einmal freigeben und neu holen. */
        (void)mt7922_mcu_patch_sem_status(0);
        sem = mt7922_mcu_patch_sem_status(1);
        g_diag.pa_sem = 100 + sem;   /* 100+ = nach Freigabe-Versuch */
    }
    if (sem == (int)PATCH_IS_DL) { serial_debug_print("[mt7922] ROM-Patch: Chip hat ihn schon (uebersprungen).\n"); return 1; }
    if (sem != (int)PATCH_NOT_DL_SEM_SUCCESS) { serial_debug_print("[mt7922] ROM-Patch: Semaphore nicht erhalten.\n"); g_diag.fw_schritt = sem < 0 ? "Semaphore: keine Antwort" : "Semaphore: Status"; g_diag.fw_wert = sem; return 0; }
    int ok = 1;
    for (uint32_t i = 0; i < n && ok; i++) {
        const uint8_t* sec = d + 96 + i * 64;
        if ((be32f(sec) & 0xFFFFu) != 2) { serial_debug_print("[mt7922] ROM-Patch: unerwarteter Regionstyp.\n"); g_diag.fw_schritt = "Regionstyp"; g_diag.fw_wert = (int)be32f(sec); ok = 0; break; }
        uint32_t offs = be32f(sec + 4), addr = be32f(sec + 12), rlen = be32f(sec + 16), key = be32f(sec + 20);
        if ((uint64_t)offs + rlen > len) { serial_debug_print("[mt7922] ROM-Patch: Region ausserhalb der Datei.\n"); ok = 0; break; }
        uint32_t mode = DL_MODE_NEED_RSP;
        if (key != 0xFFFFFFFFu) {
            uint32_t typ = key >> 24;
            if (typ == 1) mode |= DL_MODE_ENCRYPT | ((key & 0xFFu) << 1 & DL_MODE_KEY_IDX_MASK) | DL_MODE_RESET_SEC_IV;
            else if (typ == 2) mode |= DL_MODE_ENCRYPT | DL_CONFIG_ENCRY_MODE_SEL | DL_MODE_RESET_SEC_IV;
            else if (typ != 0) serial_debug_print("[mt7922] ROM-Patch: unbekannte Verschluesselungsart.\n");
        }
        ok = mt7922_mcu_init_download(addr, rlen, mode);
        g_diag.pa_init = ok ? 1 : -1;
        if (!ok) { g_diag.fw_schritt = "Ziel-Adresse: keine Antwort"; g_diag.fw_wert = (int)addr; }
        else { ok = mt7922_mcu_fw_scatter(d + offs, rlen); if (!ok) { g_diag.fw_schritt = "Datenuebertragung"; g_diag.fw_wert = (int)rlen; } }
        if (!ok) serial_debug_print("[mt7922] ROM-Patch: Region konnte nicht uebertragen werden.\n");
    }
    if (ok) {
        ok = mt7922_mcu_start_patch();
        if (!ok) { g_diag.fw_schritt = "Patch-Finish: keine Antwort"; serial_debug_print("[mt7922] ROM-Patch geladen, aber Patch-Finish fehlgeschlagen.\n"); }
    }
    {
        int rel = mt7922_mcu_patch_sem_status(0);
        g_diag.pa_release = rel;   /* Linux erwartet 3 (PATCH_REL_SEM_SUCCESS) */
    }
    return ok;
}

static int mt7922_ram_laden(const uint8_t* d, uint32_t len) {
    if (len < 36) { serial_debug_print("[mt7922] RAM-Code: Datei zu kurz.\n"); return 0; }
    const uint8_t* tr = d + len - 36;
    uint32_t n = tr[2];
    if (n == 0 || n > 16 || 36 + n * 40 > len) { serial_debug_print("[mt7922] RAM-Code: unerwartete Regionszahl.\n"); return 0; }
    uint32_t offset = 0, override = 0;
    for (uint32_t i = 0; i < n; i++) {
        const uint8_t* reg = tr - (n - i) * 40;
        uint32_t addr = le32f(reg + 16), rlen = le32f(reg + 20);
        uint8_t fs = reg[24];
        if (!(fs & 0x40)) {
            if (fs & 0x20) override = addr;
            if ((uint64_t)offset + rlen > len) { serial_debug_print("[mt7922] RAM-Code: Region ausserhalb der Datei.\n"); return 0; }
            uint32_t mode = DL_MODE_NEED_RSP;
            if (fs & 0x01) mode |= DL_MODE_ENCRYPT | DL_MODE_RESET_SEC_IV;
            if (fs & 0x10) mode |= DL_CONFIG_ENCRY_MODE_SEL;
            mode |= ((uint32_t)(fs >> 1) & 3u) << 1;
            if (!mt7922_mcu_init_download(addr, rlen, mode) || !mt7922_mcu_fw_scatter(d + offset, rlen)) {
                serial_debug_print("[mt7922] RAM-Code: Region konnte nicht uebertragen werden.\n");
                return 0;
            }
        }
        offset += rlen;
    }
    return mt7922_mcu_start_firmware(override, override ? FW_START_OVERRIDE : 0);
}

/* Was Linux zwischen DMA-Init und Firmware-Download noch tut und wir bisher nicht taten (mt7921_init.c / pci_mcu.c):
 *  1. __mt7921_init_hardware(): MT_SWDEF_MODE = NORMAL ("force firmware operation mode into normal state, which should
 *     be set before firmware download stage"). 0x41f23c liegt in der festen Abbildung 0x00410000 -> BAR 0x90000.
 *  2. mt7921e_driver_own(): ZWEITER Besitz-Handshake, anders als der CONN_ON_LPCTL-Handshake im Probe: MT_TOP_LPCR_HOST_BAND0
 *     (0x18060010, ueber das L1-Fenster) bekommt DRV_OWN (Bit 1); danach muss FW_OWN (Bit 0) in bis zu 500 ms auf 0 fallen.
 *     Solange die WF-Seite "Firmware-Besitz" meldet, schlaeft die MCU und beantwortet keine Kommandos.
 *  3. mt7921e_mcu_init(): MT_PCIE_MAC_PM (0x74030194, feste Abbildung -> BAR 0x10194) Bit 8 (L0S_DIS) = 1.
 * Nicht uebernommen (bewusst): MT_PCIE_MAC_INT_ENABLE = 0xff und die Host-Interrupt-Freigabe -- wir pollen und haben keinen
 * Interrupt-Handler fuer diese Karte; eine freigegebene Leitung ohne Handler koennte das ganze System stoeren. */
/* Wir pollen und haben fuer diese Karte KEINEN Interrupt-Handler. Laeuft die Firmware, kann der Chip Interrupts ausloesen; ein
 * (Level-)INTx ohne Handler friert das System ein. Linux schreibt HOST_INT_ENA nach dem WFSYS-Reset ebenfalls auf 0. Zusaetzlich
 * wird INTx im PCI-Kommandoregister (Bit 10) gesperrt: pci_geraet_aufwecken() hat es freigegeben. */
#define MT_WFDMA0_HOST_INT_ENA_REG  MT_WFDMA0(0x204)
static struct pci_device* g_pci_dev = 0;
static void mt7922_interrupts_sperren(void) {
    reg_w32(MT_WFDMA0_HOST_INT_ENA_REG, 0);
    if (g_pci_dev) {
        uint16_t cmd = pci_read16(g_pci_dev->bus, g_pci_dev->device, g_pci_dev->function, 0x04);
        if (!(cmd & (1u << 10))) pci_write16(g_pci_dev->bus, g_pci_dev->device, g_pci_dev->function, 0x04, (uint16_t)(cmd | (1u << 10)));
    }
}

#define MT_TOP_LPCR_HOST_BAND0   0x18060010u
#define MT_TOP_LPCR_HOST_FW_OWN  (1u << 0)
#define MT_TOP_LPCR_HOST_DRV_OWN (1u << 1)
#define MT_SWDEF_MODE_BAR        0x9F23Cu
#define MT_PCIE_MAC_PM_BAR       0x10194u
#define MT_PCIE_MAC_PM_L0S_DIS   (1u << 8)
static void mt7922_vor_firmware_vorbereiten(void) {
    g_diag.pa_sem = g_diag.pa_init = g_diag.pa_finish = g_diag.pa_release = PA_NICHT;
    g_diag.pa_chunks = 0; g_diag.pa_chunks_soll = 0;
    g_diag.swdef_vorher = reg_r32(MT_SWDEF_MODE_BAR);
    reg_w32(MT_SWDEF_MODE_BAR, 0);   /* MT_SWDEF_NORMAL_MODE */

    g_diag.wf_lpcr_vor = mt7922_l1_lesen(MT_TOP_LPCR_HOST_BAND0);
    mt7922_l1_schreiben(MT_TOP_LPCR_HOST_BAND0, MT_TOP_LPCR_HOST_DRV_OWN);
    g_diag.wf_besitz_ok = 0;
    for (int ms = 0; ms < 500; ms++) {
        if (!(mt7922_l1_lesen(MT_TOP_LPCR_HOST_BAND0) & MT_TOP_LPCR_HOST_FW_OWN)) { g_diag.wf_besitz_ok = 1; break; }
        timer_busy_delay_ms(1);
    }
    g_diag.wf_lpcr_nach = mt7922_l1_lesen(MT_TOP_LPCR_HOST_BAND0);
    serial_debug_print(g_diag.wf_besitz_ok ? "[mt7922] WF-Besitz uebernommen (TOP LPCR).\n"
                                           : "[mt7922] WF-Besitz NICHT uebernommen (TOP LPCR, FW_OWN bleibt gesetzt).\n");

    reg_w32(MT_PCIE_MAC_PM_BAR, reg_r32(MT_PCIE_MAC_PM_BAR) | MT_PCIE_MAC_PM_L0S_DIS);
}

int mt7922_firmware_herunterladen(void) {
    if (!g_karte.wfdma_bereit) {
        serial_debug_print("[mt7922] Firmware-Download uebersprungen -- WFDMA nicht bereit (Schritt 3 fehlgeschlagen).\n");
        return 0;
    }

    mt7922_vor_firmware_vorbereiten();

    /* mt792x_load_firmware(): erst mt76_connac_mcu_restart() = NIC_POWER_CTRL (power_mode 1, keine Antwort), dann auf
     * FW_STATE == FW_PWR_ON (CONN_ON_MISC 0x7c0600f0, Bits 2..0 == 1) warten (bis 1000 ms; nur Warnung). */
    g_diag.conn[0] = conn_on_misc_lesen();
    {
        uint8_t rst[4] = { 1, 0, 0, 0 }; uint8_t seq;
        mt7922_mcu_senden(&g_karte.tx_mcu, MT_TX_RING_BASE, MT7921_TXQ_MCU_WM, 0x04, MT_TX_MCU_PORT_RX_Q0, MCU_S2D_H2N, rst, sizeof rst, &seq);
        for (int ms = 0; ms < 1000; ms++) { if ((conn_on_misc_lesen() & 7u) == 1u) break; timer_busy_delay_ms(1); }
    }
    g_diag.conn[1] = conn_on_misc_lesen();

    if (mt7922_patch_firmware_vorhanden()) {
        if (mt7922_patch_laden(mt7922_patch_firmware_daten(), mt7922_patch_firmware_laenge()))
            serial_debug_print("[mt7922] ROM-Patch geladen und gestartet.\n");
        else
            stufe_fehler(MT_F_PATCH);
    } else {
        stufe_fehler(MT_F_FW_FEHLT);
        serial_debug_print("[mt7922] ROM-Patch: nur Platzhalter vorhanden, Download uebersprungen.\n");
    }

    g_diag.conn[2] = conn_on_misc_lesen();
    if (g_stufe_fehler == MT_F_PATCH) {
        /* Linux bricht bei einem Patch-Fehler ab (mt792x_load_firmware(): "if (ret) return ret"); der RAM-Code wuerde nur die Fehlerangabe ueberschreiben. */
        serial_debug_print("[mt7922] Patch fehlgeschlagen -- RAM-Code wird nicht geladen.\n");
        g_diag.conn[3] = conn_on_misc_lesen();
        mt7922_interrupts_sperren();
        return 1;
    }
    if (mt7922_ram_firmware_vorhanden()) {
        if (mt7922_ram_laden(mt7922_ram_firmware_daten(), mt7922_ram_firmware_laenge()))
            serial_debug_print("[mt7922] RAM-Code geladen und gestartet.\n");
        else {
            serial_debug_print("[mt7922] RAM-Code: Laden oder Start fehlgeschlagen.\n");
            stufe_fehler(MT_F_RAM);
        }
    } else {
        stufe_fehler(MT_F_FW_FEHLT);
        serial_debug_print("[mt7922] RAM-Code: nur Platzhalter vorhanden, Download uebersprungen.\n");
    }
    /* Linux wartet danach bis 1500 ms auf FW_N9_RDY (CONN_ON_MISC Bits 1..0 == 3) */
    for (int ms = 0; ms < 1500 && !g_stufe_fehler; ms++) { if ((conn_on_misc_lesen() & 3u) == 3u) break; timer_busy_delay_ms(1); }
    g_diag.conn[3] = conn_on_misc_lesen();
    mt7922_interrupts_sperren();   /* die laufende Firmware darf keine Interrupt-Leitung belegen */

    return 1;
}

/* PCIe-FLR mit Konfigurationsraum-Wiederherstellung, danach Bus-Master/Speicherzugriff/INTx-Sperre wie beim ersten Aufsetzen. */
static int mt7922_flr_neu_aufsetzen(struct pci_device* dev) {
    if (!pci_flr_mit_zustand(dev)) return 0;
    uint16_t tmp[6];
    pci_geraet_aufwecken(dev, tmp);
    pci_bus_mastering_aktivieren(dev);
    return 1;
}

/* Von WFSYS-Reset bis Firmware-Download (Schritt 3 + 4); wird bei der Rettung ein zweites Mal durchlaufen. */

/* ─── Schritte nach dem Firmwarestart, wie mt7921_run_firmware()/mt7921_pci_mcu: GET_NIC_CAPAB (CE-Abfrage, liefert u.a. die echte MAC),
 * FWLOG_2_HOST, EFUSE_BUFFER_MODE. Die Firmware hat auf den Kanalwechsel nicht geantwortet, obwohl der Chip das Kommando abholte;
 * Linux schickt VOR jedem Kanalwechsel genau diese Kommandos. Ob sie die Ursache sind, ist nicht bestaetigt -- das Ergebnis jedes
 * Schritts steht unter WLAN -> Details ("Nach-Start"). */
#define MCU_CE_CMD_GET_NIC_CAPAB   0x8au
#define MCU_CE_CMD_FWLOG_2_HOST    0xc5u
#define MCU_EXT_CMD_EFUSE_BUFFER_MODE 0x21u
#define MCU_Q_QUERY                0u
static int g_nach_nic = 0, g_nach_log = 0, g_nach_efuse = 0, g_nach_nic_len = 0, g_nach_mac_da = 0;
static uint8_t g_nach_mac[6];

static int mt7922_mcu_ce_senden(uint8_t cid, uint8_t abfrage, const void* nutzlast, uint16_t nutzlast_len, uint8_t* seq_out) {
    if (!mt7922_ring_platz_frei(&g_karte.tx_mcu, MT_TX_RING_BASE, MT7921_TXQ_MCU_WM)) return 0;
    uint16_t gesamt_len = (uint16_t)(sizeof(struct mt7922_mcu_txd) + nutzlast_len);
    uint8_t* paket = (uint8_t*)dma_alloc(gesamt_len, 4);
    if (!paket) return 0;
    memset(paket, 0, gesamt_len);
    struct mt7922_mcu_txd* txd = (struct mt7922_mcu_txd*)paket;
    g_mcu_seq = (uint8_t)((g_mcu_seq + 1) & 0xf);
    if (g_mcu_seq == 0) g_mcu_seq = 1;
    uint8_t seq = g_mcu_seq;
    txd->txd[0] = (((uint32_t)MT_TX_MCU_PORT_RX_Q0 << 25) & MT_TXD0_Q_IDX) |
                  (((uint32_t)MT_TX_TYPE_CMD << 23) & MT_TXD0_PKT_FMT) |
                  ((uint32_t)gesamt_len & MT_TXD0_TX_BYTES);
    txd->txd[1] = MT_TXD1_LONG_FORMAT | (((uint32_t)MT_HDR_FORMAT_CMD << 16) & MT_TXD1_HDR_FORMAT);
    txd->len = (uint16_t)(gesamt_len - sizeof(txd->txd));
    txd->pq_id = (uint16_t)MCU_PQ_ID(MT_TX_PORT_IDX_MCU, MT_TX_MCU_PORT_RX_Q0);
    txd->cid = cid;
    txd->pkt_type = MCU_PKT_ID;
    txd->set_query = abfrage ? MCU_Q_QUERY : MCU_Q_SET;
    txd->seq = seq;
    txd->s2d_index = MCU_S2D_H2N;
    if (nutzlast_len && nutzlast) memcpy(paket + sizeof(struct mt7922_mcu_txd), nutzlast, nutzlast_len);
    struct mt7922_ring* ring = &g_karte.tx_mcu;
    uint16_t idx = ring->naechster;
    ring->deskriptoren[idx].buf0 = dma_phys(paket);
    ring->deskriptoren[idx].ctrl = (((uint32_t)gesamt_len << MT_DMA_CTL_SD_LEN0_SHIFT) & MT_DMA_CTL_SD_LEN0) | MT_DMA_CTL_LAST_SEC0;
    ring->naechster = (uint16_t)((idx + 1) % ring->anzahl);
    mt7922_ring_cpu_idx_setzen(MT_TX_RING_BASE, MT7921_TXQ_MCU_WM, ring->naechster);
    if (seq_out) *seq_out = seq;
    return 1;
}

/* ─── Firmware-Scan (mt76_connac_mcu_hw_scan(), MCU_CE_CMD(START_HW_SCAN) = 0x03) ───
 * Die Firmware schaltet die Kanaele selbst und leitet Beacons/Probe-Antworten an den Host. Aufbau 1:1 aus
 * struct mt76_connac_hw_scan_req (mt76_connac_mcu.h). Wie bei connac2 ueblich: Dwell-Zeiten 0 (Firmwarevorgabe),
 * SPLIT_SCAN gesetzt, Wildcard-Probe (aktiv, 2 Anfragen je Kanal). */
struct mt7922_scan_ssid { uint32_t ssid_len; uint8_t ssid[32]; } __attribute__((packed));
struct mt7922_scan_kanal { uint8_t band, kanal; } __attribute__((packed));
struct mt7922_hw_scan_req {
    uint8_t seq_num, bss_idx, scan_type, ssid_type, ssids_num, probe_req_num, scan_func, version;
    struct mt7922_scan_ssid ssids[4];
    uint16_t probe_delay_time, channel_dwell_time, timeout_value;
    uint8_t channel_type, channels_num;
    struct mt7922_scan_kanal channels[32];
    uint16_t ies_len;
    uint8_t ies[600];
    uint8_t ext_channels_num, ext_ssids_num;
    uint16_t channel_min_dwell_time;
    struct mt7922_scan_kanal ext_channels[32];
    struct mt7922_scan_ssid ext_ssids[6];
    uint8_t bssid[6], random_mac[6];
    uint8_t pad[63];
    uint8_t ssid_type_ext;
} __attribute__((packed));
static uint32_t g_scan_fw_gesendet = 0, g_scan_fw_fehl = 0;
static int mt7922_firmware_scan(void* chip_kontext) {
    (void)chip_kontext;
    mt7922_rx_filter_oeffnen();
    if (!g_karte.wfdma_bereit || g_stufe_fehler || g_mcu_tot) return 0;
    static const uint8_t k24[] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13 };
    static const uint8_t k5[] = { 36, 40, 44, 48, 52, 56, 60, 64, 100, 104, 108, 112, 116, 120, 124, 128, 132, 136, 140, 144, 149, 153, 157, 161, 165 };
    static struct mt7922_hw_scan_req r;
    static uint8_t scan_seq;
    memset(&r, 0, sizeof(r));
    scan_seq = (uint8_t)((scan_seq + 1) & 0x7f);
    r.seq_num = scan_seq;
    r.bss_idx = 0;
    r.scan_type = 1;                 /* aktiv */
    r.probe_req_num = 2;
    r.version = 1;
    r.ssid_type = 1u << 0;           /* nur Wildcard-SSID */
    r.scan_func = 1u << 5;           /* SCAN_FUNC_SPLIT_SCAN (connac2) */
    r.channel_type = 4;              /* angegebene Kanaele */
    int n = 0;
    for (unsigned i = 0; i < sizeof(k24); i++, n++) {
        struct mt7922_scan_kanal* c = n < 32 ? &r.channels[n] : &r.ext_channels[n - 32];
        c->band = 1; c->kanal = k24[i];
    }
    for (unsigned i = 0; i < sizeof(k5); i++, n++) {
        struct mt7922_scan_kanal* c = n < 32 ? &r.channels[n] : &r.ext_channels[n - 32];
        c->band = 2; c->kanal = k5[i];
    }
    r.channels_num = 32;
    r.ext_channels_num = (uint8_t)(n - 32);
    memset(r.bssid, 0xff, 6);
    uint8_t seq;
    if (!mt7922_mcu_ce_senden(0x03 /* MCU_CE_CMD_START_HW_SCAN */, 0, &r, sizeof(r), &seq)) { g_scan_fw_fehl++; return 0; }
    g_scan_fw_gesendet++;
    return 1;
}

/* Schritte wie bei Linux nach dem Firmwarestart (mt7921_run_firmware, __mt7921_init_hardware, mt7921_mac_init, __mt7921_start,
 * mt7921_configure_filter). Ergebnis je Schritt in g_nach_s[] (0 nicht versucht, 2 keine Antwort, 3 nicht gesendet, 4 Antwort, 5 ohne
 * Antwortpruefung gesendet) -- Anzeige in WLAN -> Details. */
enum { NS_CAPS, NS_LOG, NS_EFUSE, NS_RTS, NS_MAC, NS_DOMAIN, NS_RXPFAD, NS_LED, NS_FILTER, NS_ANZAHL };
static uint8_t g_nach_s[NS_ANZAHL];
#define MCU_EXT_CMD_RADIO_ONOFF   0x05u
#define MCU_EXT_CMD_PROTECT_CTRL  0x3eu
#define MCU_EXT_CMD_MAC_INIT_CTRL 0x46u
#define MCU_EXT_CMD_SET_RX_PATH   0x4eu
#define MCU_CE_CMD_SET_RX_FILTER  0x0au
#define MCU_CE_CMD_SET_CHAN_DOMAIN 0x0fu

/* Hat die Firmware einmal nicht geantwortet, werden die uebrigen Schritte trotzdem noch versucht (damit WLAN -> Details zeigt, welche
 * Kommandos durchkommen), aber nur noch kurz abgewartet. */
static int g_nach_kurz = 0;
#define NS_WARTEN_ERSTES_MS 2000u
#define NS_WARTEN_KURZ_MS   300u
static uint32_t ns_warten(void) { return g_nach_kurz ? NS_WARTEN_KURZ_MS : 1500u; }

static int nach_ext(int schritt, uint8_t id, const void* nutzlast, uint16_t len, int antwort) {
    uint8_t seq;
    if (!mt7922_mcu_ext_senden(id, nutzlast, len, &seq)) { g_nach_s[schritt] = 3; return 0; }
    if (!antwort) { g_nach_s[schritt] = 5; return 1; }
    if (!mt7922_mcu_antwort_warten(seq, 0, 0, 0, ns_warten())) { g_nach_s[schritt] = 2; g_nach_kurz = 1; return 0; }
    g_nach_s[schritt] = 4; return 1;
}

static int nach_ce(int schritt, uint8_t cid, uint8_t abfrage, const void* nutzlast, uint16_t len) {
    uint8_t seq;
    if (!mt7922_mcu_ce_senden(cid, abfrage, nutzlast, len, &seq)) { g_nach_s[schritt] = 3; return 0; }
    g_nach_s[schritt] = 5;
    return 1;
}

static void mt7922_nach_start(void) {
    static uint8_t antwort[1024];
    uint8_t seq; uint16_t alen = 0;
    g_fw_laeuft = 1;
    g_nach_kurz = 0;
    g_dbg_int_sta = reg_r32(MT_HOST_INT_STA_REG);
    mcu_cmd_quittieren();
    /* Empfangsfilter direkt im Chip: "Beacons fremder Netze verwerfen" (Bit 11) loeschen, solange die MCU-Kommandos nicht beantwortet werden. */
    g_dbg_rfcr_vor = reg_r32(MT_WF_RFCR_BAR);
    reg_w32(MT_WF_RFCR_BAR, MT_WF_RFCR_OFFEN_WERT);
    g_dbg_rfcr_nach = reg_r32(MT_WF_RFCR_BAR);
    g_nach_nic = 1; g_nach_s[NS_CAPS] = 3;
    /* Linux sendet GET_NIC_CAPAB als MCU_CE_CMD() -- ohne QUERY-Kennung --, im Kopf steht also set_query = SET (mt76_connac2_mcu_fill_message:
     * "if (cmd & __MCU_CMD_FIELD_QUERY) MCU_Q_QUERY else MCU_Q_SET"). Bisher stand hier QUERY. Timeout wie Linux (3 s), hier 2 s. */
    int caps_ok = 0;
    if (!mt7922_mcu_ce_senden(MCU_CE_CMD_GET_NIC_CAPAB, 0, 0, 0, &seq)) { g_nach_nic = 3; g_nach_kurz = 1; }
    else if (!mt7922_mcu_antwort_warten(seq, antwort, sizeof(antwort), &alen, NS_WARTEN_ERSTES_MS)) { g_nach_nic = 2; g_nach_s[NS_CAPS] = 2; g_nach_kurz = 1; }
    else { g_nach_nic = 4; g_nach_nic_len = alen; g_nach_s[NS_CAPS] = 4; caps_ok = 1; }
    /* Nutzlast: Kopf {u16 Anzahl, 2 Byte}, dann TLVs {u32 Typ, u32 Laenge, Daten}. Typ 7 = MAC-Adresse. */
    if (caps_ok && alen >= 4) {
        uint16_t n = (uint16_t)(antwort[0] | (antwort[1] << 8));
        uint32_t off = 4;
        for (uint16_t i = 0; i < n && off + 8 <= alen; i++) {
            uint32_t typ = antwort[off] | (antwort[off+1] << 8) | ((uint32_t)antwort[off+2] << 16) | ((uint32_t)antwort[off+3] << 24);
            uint32_t len = antwort[off+4] | (antwort[off+5] << 8) | ((uint32_t)antwort[off+6] << 16) | ((uint32_t)antwort[off+7] << 24);
            off += 8;
            if (off + len > alen) break;
            if (typ == 7 && len >= 6) { for (int b = 0; b < 6; b++) g_nach_mac[b] = antwort[off + b]; g_nach_mac_da = 1; }
            off += len;
        }
    }
    uint8_t logreq[4] = {1, 0, 0, 0};
    nach_ce(NS_LOG, MCU_CE_CMD_FWLOG_2_HOST, 0, logreq, sizeof(logreq));

    uint8_t efuse[4] = {0 /* EE_MODE_EFUSE */, 1 /* EE_FORMAT_WHOLE */, 0, 0};
    g_nach_efuse = nach_ext(NS_EFUSE, MCU_EXT_CMD_EFUSE_BUFFER_MODE, efuse, sizeof(efuse), 1) ? 4 : 2;

    /* mt76_connac_mcu_set_rts_thresh(0x92b, band 0) */
    uint8_t rts[12] = {1, 0, 0, 0, 0x2b, 0x09, 0, 0, 2, 0, 0, 0};
    nach_ext(NS_RTS, MCU_EXT_CMD_PROTECT_CTRL, rts, sizeof(rts), 1);

    /* mt76_connac_mcu_set_mac_enable(band 0, enable) */
    uint8_t mac_en[4] = {1, 0, 0, 0};
    nach_ext(NS_MAC, MCU_EXT_CMD_MAC_INIT_CTRL, mac_en, sizeof(mac_en), 1);

    /* mt76_connac_mcu_set_channel_domain(): Kopf {alpha2[4], bw_2g, bw_5g, bw_6g, pad, n_2ch, n_5ch, n_6ch, pad} + je Kanal {u16 Kanal, u16 0, u32 Flags}.
     * Welt-Regelwerk "00", Flags 0 (keine Einschraenkung). */
    {
        static uint8_t dom[12 + 8 * 48];
        memset(dom, 0, sizeof(dom));
        dom[0] = '0'; dom[1] = '0'; dom[5] = 3; dom[6] = 3;
        int n2 = 0, n5 = 0, pos = 12;
        for (int k = 1; k <= 14; k++) { dom[pos] = (uint8_t)k; pos += 8; n2++; }
        static const uint8_t k5[] = {36,40,44,48,52,56,60,64,100,104,108,112,116,120,124,128,132,136,140,144,149,153,157,161,165};
        for (unsigned i = 0; i < sizeof(k5); i++) { dom[pos] = k5[i]; pos += 8; n5++; }
        dom[8] = (uint8_t)n2; dom[9] = (uint8_t)n5; dom[10] = 0;
        nach_ce(NS_DOMAIN, MCU_CE_CMD_SET_CHAN_DOMAIN, 0, dom, (uint16_t)pos);
    }

    /* mt7921_mcu_set_chan_info(phy, MCU_EXT_CMD(SET_RX_PATH)): Kanal 1, 20 MHz, 2,4 GHz */
    {
        struct mt7922_chan_info_req rq;
        memset(&rq, 0, sizeof(rq));
        rq.control_ch = 1; rq.center_ch = 1; rq.bw = MT7922_CH_BW_20; rq.tx_streams_num = 1; rq.rx_streams = 1;
        rq.switch_reason = MT7922_CH_SWITCH_NORMAL; rq.band_idx = 0; rq.channel_band = MT7922_CH_BAND_2G;
        nach_ext(NS_RXPFAD, MCU_EXT_CMD_SET_RX_PATH, &rq, sizeof(rq), 1);
    }

    /* mt7921_mcu_radio_led_ctrl(ENABLE), (ON_LED) */
    uint8_t led1[4] = {1, 0, 0, 0}, led2[4] = {2, 0, 0, 0};
    nach_ext(NS_LED, MCU_EXT_CMD_RADIO_ONOFF, led1, sizeof(led1), 0);
    nach_ext(NS_LED, MCU_EXT_CMD_RADIO_ONOFF, led2, sizeof(led2), 0);

    /* mt7921_configure_filter(): fif = ENABLE (Bit 31); danach DROP_OTHER_BEACON (Bit 11) loeschen, damit Beacons fremder Netze ankommen
     * (mt7921_mcu_set_beacon_filter(enable=false)). */
    uint8_t rf[64]; memset(rf, 0, sizeof(rf));
    rf[4] = 1; rf[11] = 0x80;   /* mode 1, fif = 0x80000000 */
    nach_ce(NS_FILTER, MCU_CE_CMD_SET_RX_FILTER, 0, rf, sizeof(rf));
    memset(rf, 0, sizeof(rf));
    rf[4] = 2; rf[13] = 0x08; rf[16] = 2;   /* mode 2, bit_map = BIT(11), bit_op = CLR (BIT(1)) */
    nach_ce(NS_FILTER, MCU_CE_CMD_SET_RX_FILTER, 0, rf, sizeof(rf));
}

static int mt7922_stufen_ablauf(void) {
    if (!mt7922_wfsys_reset()) {
        serial_debug_print("[mt7922] WFSYS-Reset Timeout (WFSYS_SW_INIT_DONE nie gesetzt).\n");
        stufe_fehler(MT_F_RESET);
        return 0;
    }
    mt7922_interrupts_sperren();
    if (!mt7922_wfdma_init()) {
        serial_debug_print("[mt7922] WFDMA-Ring-Aufbau fehlgeschlagen -- siehe vorherige Zeile(n).\n");
        stufe_fehler(MT_F_DMA);
        return 0;
    }
    g_karte.wfdma_bereit = 1;
    serial_debug_print("[mt7922] WFSYS-Reset + WFDMA-Ringe (MCU: TX_MCU/TX_FWDL/RX_MCU, Datenpfad: TX_BAND0/RX_BAND0) bereit.\n");
    mt7922_firmware_herunterladen();
    if (!g_stufe_fehler && g_karte.datenpfad_bereit) mt7922_nach_start();
    return 1;
}

int mt7922_init(void) {
    g_vorhanden = 0;

    struct pci_device* dev = 0;
    for (int i = 0; i < pci_geraete_anzahl(); i++) {
        struct pci_device* kandidat = pci_geraet_get(i);
        if (kandidat->vendor_id == MT_VENDOR_ID_MEDIATEK && kandidat->device_id == MT7922_DEVICE_ID) {
            dev = kandidat; pci_beanspruchen(kandidat);
            break;
        }
    }
    if (!dev) {
        serial_debug_print("[mt7922] Kein Geraet 14c3:0616 gefunden.\n");
        return 0;
    }

    /* BAR0 — 1:1 mt7921_pci_probe(): pcim_iomap_region(pdev, 0, ...).
     * Anders als bei RTL8822BE (das erste MMIO-BAR nehmen, welcher
     * Index auch immer) wird hier bewusst gezielt BAR0 gesucht, wie im
     * echten Treiber fest verdrahtet — falls BAR0 aus irgendeinem
     * Grund keine MMIO-BAR waere, ist das ein klarer Fehlerfall, kein
     * Fallback auf ein anderes BAR. */
    if (!pci_bar_ist_mmio(dev->bar[0])) {
        serial_debug_print("[mt7922] BAR0 ist keine MMIO-BAR (unerwartet).\n");
        return 0;
    }
    uint64_t mmio_phys = pci_bar_mmio_adresse(dev, 0);
    if (mmio_phys == 0) {
        serial_debug_print("[mt7922] BAR0-Adresse ist 0.\n");
        return 0;
    }

    pci_geraet_aufwecken(dev, g_diag.pci);
    g_pci_dev = dev;
    pci_bus_mastering_aktivieren(dev);

    memset(&g_karte, 0, sizeof(g_karte));
    g_karte.mmio_basis = (uint8_t*)(uintptr_t)mmio_phys;
    /* MT_HIF_REMAP_BASE_L1 (0x40000) + eine volle 64-KB-Remap-Seite
     * muss hineinpassen, ebenso MT_INFRA_CFG_BASE (0xFE000) fuer das
     * Remap-Register selbst -- 1 MB ist grosszuegig fuer beides, die
     * reale BAR0-Groesse dieses Chips liegt laut mt76-Treiberquellen
     * typischerweise deutlich darueber. */
    mmio_bereich_mappen(mmio_phys, 0x100000);

    g_stufe_fehler = 0;
    int besitz = mt7922_treiber_besitz();
    if (besitz) {
        serial_debug_print("[mt7922] Treiber-Besitz uebernommen (LPCTL).\n");
    } else {
        /* Rettung 1: WF-Subsystem zuruecksetzen (die MCU startet neu), dann noch einmal.
         * Rettung 2: PCIe-Funktions-Reset (FLR), danach Konfigurationsraum und Besitz neu. */
        serial_debug_print("[mt7922] Treiber-Besitz NICHT uebernommen -- Rettung: WF-Reset.\n");
        g_diag.rettung |= 1u;
        (void)mt7922_wfsys_reset();
        besitz = mt7922_treiber_besitz();
        if (!besitz) {
            serial_debug_print("[mt7922] Besitz weiter nicht uebernommen -- Rettung: PCIe-FLR.\n");
            if (mt7922_flr_neu_aufsetzen(dev)) { g_diag.rettung |= 2u; besitz = mt7922_treiber_besitz(); }
        }
        if (!besitz) {
            serial_debug_print("[mt7922] Treiber-Besitz NICHT uebernommen (LPCTL OWN_SYNC bleibt gesetzt) -- weiter, Zugriffe koennen scheitern.\n");
            stufe_fehler(MT_F_BESITZ);
        }
    }

    /* ─── Smoke-Test: Chip-ID/Revision ueber das L1-Remap-Fenster
     * lesen — 1:1 mt7921_pci_probe()s eigener erster Schritt nach dem
     * Mapping. Der chipid==0x7961/MT_HW_BOUND-Sonderfall aus dem
     * Original behandelt die Verwechslung mit dem eng verwandten
     * MT7920 (dessen Chip-ID sich erst ueber ein zusaetzliches Bit von
     * MT7921 unterscheidet) -- fuer uns irrelevant, da wir gezielt nach
     * PCI-ID 0x0616 (MT7922) gesucht haben, nicht nach der generischen
     * 0x7961-Familien-ID. */
    g_karte.chip_id = mt7922_l1_lesen(MT_HW_CHIPID);
    g_diag.chip_id_roh = g_karte.chip_id;
    g_diag.bar_phys_lo = (uint32_t)mmio_phys;
    g_karte.revision = mt7922_l1_lesen(MT_HW_REV) & 0xFFu;

    char meldung[128];
    int p = 0;
    const char* praefix = "[mt7922] Gefunden. ChipID=0x";
    for (int i = 0; praefix[i]; i++) meldung[p++] = praefix[i];
    hex32_anhaengen(meldung, &p, g_karte.chip_id);
    const char* mitte = " Revision=0x";
    for (int i = 0; mitte[i]; i++) meldung[p++] = mitte[i];
    hex32_anhaengen(meldung, &p, g_karte.revision);
    meldung[p++] = ' ';
    if ((g_karte.chip_id & 0xFFFFu) == 0x7922u) {
        const char* txt = "(0x7922 wie erwartet)\n";
        for (int i = 0; txt[i]; i++) meldung[p++] = txt[i];
    } else {
        const char* txt = "(NICHT 0x7922 -- unerwartet, Remap-Fenster/MMIO-Zugriff pruefen)\n";
        for (int i = 0; txt[i]; i++) meldung[p++] = txt[i];
    }
    meldung[p] = 0;
    serial_debug_print(meldung);

    /* ─── Schritt 2: Firmware-Status ins Boot-Log ───
     * Gleiches Muster wie rtl8822be_init()s eigener Firmware-Status-
     * Block: nach dem Chip-Smoke-Test klar melden, ob echte Firmware-
     * Bytes vorliegen oder nur der Platzhalter -- fuer beide Dateien
     * einzeln, da sie unabhaengig voneinander per WHENCE.md installiert
     * werden koennen. Laenge 0 (bzw. <=512 Byte) ist ein GUELTIGER
     * Zustand in diesem Schritt, kein Fehler -- das eigentliche Laden
     * zum Chip ist erst Schritt 3. */
    {
        char fw_meldung[160];
        int fp = 0;
        uint32_t patch_len = mt7922_patch_firmware_laenge();
        if (mt7922_patch_firmware_vorhanden()) {
            const char* txt = "[mt7922] ROM-Patch-Firmware eingebettet (0x";
            for (int i = 0; txt[i]; i++) fw_meldung[fp++] = txt[i];
            hex32_anhaengen(fw_meldung, &fp, patch_len);
            const char* txt2 = " Byte) -- noch nicht zum Chip heruntergeladen (Schritt 4).\n";
            for (int i = 0; txt2[i]; i++) fw_meldung[fp++] = txt2[i];
        } else {
            const char* txt = "[mt7922] Nur ROM-Patch-PLATZHALTER vorhanden (0x";
            for (int i = 0; txt[i]; i++) fw_meldung[fp++] = txt[i];
            hex32_anhaengen(fw_meldung, &fp, patch_len);
            const char* txt2 = " Byte) -- siehe firmware/WHENCE.md.\n";
            for (int i = 0; txt2[i]; i++) fw_meldung[fp++] = txt2[i];
        }
        fw_meldung[fp] = 0;
        serial_debug_print(fw_meldung);
    }
    {
        char fw_meldung[160];
        int fp = 0;
        uint32_t ram_len = mt7922_ram_firmware_laenge();
        if (mt7922_ram_firmware_vorhanden()) {
            const char* txt = "[mt7922] RAM-Code-Firmware eingebettet (0x";
            for (int i = 0; txt[i]; i++) fw_meldung[fp++] = txt[i];
            hex32_anhaengen(fw_meldung, &fp, ram_len);
            const char* txt2 = " Byte) -- noch nicht zum Chip heruntergeladen (Schritt 4).\n";
            for (int i = 0; txt2[i]; i++) fw_meldung[fp++] = txt2[i];
        } else {
            const char* txt = "[mt7922] Nur RAM-Code-PLATZHALTER vorhanden (0x";
            for (int i = 0; txt[i]; i++) fw_meldung[fp++] = txt[i];
            hex32_anhaengen(fw_meldung, &fp, ram_len);
            const char* txt2 = " Byte) -- siehe firmware/WHENCE.md.\n";
            for (int i = 0; txt2[i]; i++) fw_meldung[fp++] = txt2[i];
        }
        fw_meldung[fp] = 0;
        serial_debug_print(fw_meldung);
    }

    /* ─── Schritt 3: WFSYS-Reset + WFDMA-Ringe (MCU-Pfad) ───
     * Chip gilt hier bereits als "gefunden" (g_vorhanden=1 unten), auch
     * falls dieser Teil fehlschlaegt -- der Chip selbst wurde ja
     * erfolgreich identifiziert, nur der WFDMA-Unterbau fuer den
     * spaeteren Firmware-Download (Schritt 4) fehlt dann noch. Getrennt
     * geloggt statt den ganzen Init abzubrechen, gleiche Philosophie wie
     * die einzeln gemeldeten Firmware-Platzhalter oben. */
    mt7922_stufen_ablauf();
    /* Kam beim Patch-Download keine MCU-Antwort, einmal ganz von vorn nach einem PCIe-FLR (oder, ohne FLR-Faehigkeit, mit erneutem WF-Reset):
     * eine haengende MCU laesst sich so oft wieder starten. Der erste Fehlschlag bleibt in der Anzeige erhalten (fw_schritt1). */
    if (g_stufe_fehler == MT_F_PATCH && g_diag.fw_schritt && g_diag.fw_wert == -1) {
        g_diag.fw_schritt1 = g_diag.fw_schritt;
        serial_debug_print("[mt7922] Patch-Download ohne MCU-Antwort -- zweiter Anlauf nach FLR/WF-Reset.\n");
        g_stufe_fehler = 0; g_diag.fw_schritt = 0; g_diag.fw_wert = 0;
        if (mt7922_flr_neu_aufsetzen(dev)) g_diag.rettung |= 2u; else g_diag.rettung |= 1u;
        g_diag.rettung |= 4u;
        (void)mt7922_treiber_besitz();
        mt7922_stufen_ablauf();
    }

    g_vorhanden = 1;
    return 1;
}

int mt7922_vorhanden(void) { return g_vorhanden; }
uint32_t mt7922_chip_id(void) { return g_karte.chip_id; }
uint32_t mt7922_revision(void) { return g_karte.revision; }
int mt7922_wfdma_bereit(void) { return g_karte.wfdma_bereit; }
int mt7922_datenpfad_bereit(void) { return g_karte.datenpfad_bereit; }

/* Wird als netdev->poll eingetragen -- gleiches Wrapper-Muster wie
 * rtl8822be_netdev_poll()/ath5k_netdev_poll() (netdev.h erwartet
 * void(*poll)(struct netdev*), wir haben nur eine Karte, g_karte
 * reicht). */
static void mt7922_netdev_poll(struct netdev* dev) {
    mt7922_band0_poll(dev);
}

/* ─── Schritt 7: Anbindung an wlan80211.c ───
 * Oeffentlicher Einstiegspunkt, analog zu rtl8822be_wlan_einrichten()/
 * ath5k_init()s eigenem Registrierungsteil: registriert den netdev und
 * verdrahtet ihn mit wlan80211.c (roh_senden aus Schritt 6a, poll fuer
 * empfangene Rahmen aus diesem Schritt, firmware_verbindung_setzen fuer
 * BSS_INFO/STA_REC). Wird NICHT automatisch von mt7922_init() aufgerufen
 * (wie bei RTL8822BE auch getrennt gehalten), sondern von kernel.c nach
 * erfolgreichem mt7922_init() -- siehe dortigen Aufruf.
 *
 * kanal_setzen (Schritt 9): MCU_EXT_CMD(CHANNEL_SWITCH), siehe
 * mt7922_kanal_setzen() oben -- wlan80211.c kann damit jetzt auf jedem
 * gescannten Kanal (2,4GHz UND 5GHz, kein 6GHz, siehe dortiger
 * Kommentar) tatsaechlich senden/empfangen statt nur auf dem beim Boot
 * eingestellten Kanal. Lokal verwaltete MAC-Adresse (Bit 0x02) aus
 * demselben Grund wie bei RTL8822BE/ath5k: keine efuse.c/efuse.h in
 * diesem Projekt, um die echte, herstellervergebene Adresse
 * auszulesen. */
static int g_mac_herkunft = -1;   /* -1 noch nicht eingerichtet, 0 Notwert, 1 von Ethernet abgeleitet, 2 aus PCI-Position */
static uint8_t g_wlan_mac[6];

/* Virtueller Anschluss wie mt7921_add_interface(): DEV_INFO_UPDATE (mt76_connac_mcu_uni_add_dev), BSS_INFO_UPDATE (Basic-TLV, Broadcast-Eintrag 19),
 * dazu der Broadcast-STA-Eintrag (mt76_connac_mcu_sta_cmd ohne Station: conn_type INFRA_BC, Adresse ff:ff:ff:ff:ff:ff). Damit hat der Chip fuer
 * Sendungen vor dem Verbinden (Probe-Request, Authentifizierung) einen gueltigen Eintrag/Eigene-MAC-Zuordnung. */
static void mt7922_vif_anlegen(const uint8_t mac[6]) {
    if (!g_karte.wfdma_bereit || g_stufe_fehler || g_mcu_tot) return;
    uint8_t seq;
    struct { uint8_t omac_idx, band_idx; uint16_t pad; uint16_t tag, len; uint8_t active, link_idx; uint8_t omac_addr[6]; } __attribute__((packed)) dev;
    memset(&dev, 0, sizeof(dev));
    dev.tag = 0 /* DEV_INFO_ACTIVE */; dev.len = 12; dev.active = 1;
    for (int i = 0; i < 6; i++) dev.omac_addr[i] = mac[i];
    if (!mt7922_mcu_uni_senden(0x01 /* MCU_UNI_CMD_DEV_INFO_UPDATE */, &dev, sizeof(dev), &seq)) { g_vif_stufe = -1; return; }
    if (!mt7922_mcu_antwort_warten(seq, 0, 0, 0, 1500)) { g_vif_stufe = -1; return; }
    g_vif_stufe = 1;

    struct mt7922_bss_info_req b;
    memset(&b, 0, sizeof(b));
    b.basic.tag = UNI_BSS_INFO_BASIC; b.basic.len = sizeof(b.basic);
    b.basic.active = 1; b.basic.bmc_tx_wlan_idx = MT7922_VIF_WLAN_IDX; b.basic.sta_idx = MT7922_VIF_WLAN_IDX; b.basic.conn_state = 1;
    if (!mt7922_mcu_uni_senden(MCU_UNI_CMD_BSS_INFO_UPDATE, &b, sizeof(b), &seq)) { g_vif_stufe = -2; return; }
    if (!mt7922_mcu_antwort_warten(seq, 0, 0, 0, 1500)) { g_vif_stufe = -2; return; }
    g_vif_stufe = 2;

    static const uint8_t bc[6] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff};
    if (!mt7922_mcu_sta_rec_senden(MT7922_VIF_WLAN_IDX, MT7922_CONN_TYPE_INFRA_BC, bc, 0, 1)) { g_vif_stufe = -3; return; }
    g_vif_stufe = 3;
}

int mt7922_wlan_einrichten(void) {
    if (!g_vorhanden) return 0;   /* Adapter immer anmelden; roh_senden/poll pruefen datenpfad_bereit selbst */

    /* Die herstellervergebene MAC steht im EEPROM/eFuse des Chips; sie laesst sich nur ueber die laufende Firmware (MCU-Abfrage)
     * auslesen. Bis das geht, bekommt der Adapter eine lokal verwaltete Adresse, die aus der MAC der ersten Ethernet-Karte
     * abgeleitet ist: stabil ueber Neustarts, im selben Netz eindeutig zur Ethernet-Karte (letztes Byte invertiert, Bit 0x02 gesetzt,
     * Multicast-Bit geloescht) und -- anders als die frueher feste Adresse -- nicht auf jedem Rechner dieselbe. Ohne Ethernet-Karte:
     * aus der PCI-Position. Welcher Fall zutraf, steht in WLAN -> Details. */
    uint8_t mac[6] = {0x02, 0x00, 0x00, 0x00, 0x00, 0xC7};
    g_mac_herkunft = 0;
    for (int i = 0; i < netdev_anzahl(); i++) {
        struct netdev* e = netdev_get(i);
        if (!e || e->name[0] == 'w') continue;
        int leer = 1;
        for (int b = 0; b < 6; b++) if (e->mac[b]) leer = 0;
        if (leer) continue;
        for (int b = 0; b < 6; b++) mac[b] = e->mac[b];
        mac[0] = (uint8_t)((mac[0] | 0x02) & ~0x01);
        mac[5] ^= 0xFF;
        g_mac_herkunft = 1;
        break;
    }
    if (!g_mac_herkunft && g_pci_dev) {
        mac[1] = 0x57; mac[2] = 0x22;
        mac[3] = g_pci_dev->bus; mac[4] = g_pci_dev->device; mac[5] = g_pci_dev->function;
        g_mac_herkunft = 2;
    }
    for (int b = 0; b < 6; b++) g_wlan_mac[b] = mac[b];

    struct netdev* nd = netdev_registrieren("wlan_mt7922", mac);
    if (!nd) {
        serial_debug_print("[mt7922] netdev-Registrierung fehlgeschlagen.\n");
        return 0;
    }
    nd->poll = mt7922_netdev_poll;

    /* Empfangsfilter oeffnen (mt7921: MT_WF_RFCR(0) = MT_WF_RMAC_BASE 0x820e5000 -> BAR-Offset 0x21400 ueber die feste
     * Abbildung). Standardmaessig verwirft der Chip fremde Beacons, Broadcast und alles, was nicht an uns
     * gerichtet ist -- ohne gehen Probe-Antworten verloren, solange die Firmware noch keinen Eintrag fuer
     * uns hat, und ein reines Mithoeren der Beacons ist nicht moeglich. Nur FCS-Fehler (Bit 1) bleiben verworfen.
     * Adresse/Bit aus dem Gedaechtnis der Linux-Quellen, nicht aus einer Datei bestaetigt. */
    if (g_karte.datenpfad_bereit) {
        reg_w32(0x21400u, MT_WF_RFCR_OFFEN_WERT);
        serial_debug_print("[mt7922] RX-Filter geoeffnet (RFCR=0x2).\n");
    }

    g_karte.wlan.chip_kontext = &g_karte;
    g_karte.wlan.roh_senden = mt7922_band0_roh_senden;
    mt7922_vif_anlegen(mac);
    g_karte.wlan.kanal_setzen = mt7922_kanal_setzen;
    g_karte.wlan.firmware_scan = mt7922_firmware_scan;
    g_karte.wlan.firmware_verbindung_setzen = mt7922_firmware_verbindung_setzen;
    wlan80211_karte_einrichten(&g_karte.wlan, nd);

    serial_debug_print("[mt7922] An wlan80211.c angebunden (Schritt 9/N) -- "
                       "BSS_INFO/STA_REC (inkl. STA_REC_WTBL), Kanalwechsel "
                       "UND RX/TX-Datenpfad vollstaendig, ABER nie auf echter "
                       "Hardware getestet -- siehe WLAN_STATUS.md.\n");
    return 1;
}

/* ─── Schritt 2: Firmware (siehe mt7922.h/firmware/WHENCE.md) ───
 * Marken aus kernel/mt7922_firmware_blob.asm (incbin) — "extern
 * uint8_t x[]" statt "extern uint8_t x" ist wichtig, siehe
 * rtl8822be.c fuer dieselbe Begruendung (die Marken selbst haben
 * keine Groesse). */
extern uint8_t mt7922_patch_fw_start[];
extern uint8_t mt7922_patch_fw_end[];
extern uint8_t mt7922_ram_fw_start[];
extern uint8_t mt7922_ram_fw_end[];

const uint8_t* mt7922_patch_firmware_daten(void) { return mt7922_patch_fw_start; }
uint32_t mt7922_patch_firmware_laenge(void) {
    return (uint32_t)(mt7922_patch_fw_end - mt7922_patch_fw_start);
}
int mt7922_patch_firmware_vorhanden(void) {
    /* Groesse 0 = nur der Platzhalter liegt vor (siehe WHENCE.md) --
     * kein Fehlerfall. Reale ROM-Patch-Dateien dieser Chipfamilie
     * liegen laut linux-firmware im Bereich von ~137KB, ein paar
     * hundert Byte als Untergrenze schuetzen vor einer winzigen,
     * kaputten Teildatei -- dieselbe Schwelle/Begruendung wie bei
     * RTL8822BE. */
    return mt7922_patch_firmware_laenge() > 512;
}

const uint8_t* mt7922_ram_firmware_daten(void) { return mt7922_ram_fw_start; }
uint32_t mt7922_ram_firmware_laenge(void) {
    return (uint32_t)(mt7922_ram_fw_end - mt7922_ram_fw_start);
}
int mt7922_ram_firmware_vorhanden(void) {
    /* Reale RAM-Code-Dateien liegen laut linux-firmware im Bereich
     * von ~1 MB -- dieselbe defensive Mindestgroesse wie oben, eine
     * winzige Datei waere ohnehin nie echt. */
    return mt7922_ram_firmware_laenge() > 512;
}


/* ─── Anzeige unter WLAN -> Details ─── */
static int d_an(char* b, int p, int max, const char* t) { while (*t && p < max - 1) b[p++] = *t++; b[p] = 0; return p; }
static int d_zahl(char* b, int p, int max, uint32_t v) {
    char t[11]; int n = 0;
    if (!v) t[n++] = '0';
    while (v && n < 11) { t[n++] = (char)('0' + v % 10); v /= 10; }
    while (n && p < max - 1) b[p++] = t[--n];
    b[p] = 0; return p;
}
int mt7922_zeile(int n, char* buf, int max) {
    if (!g_vorhanden || max < 8) return 0;
    int p = 0;
    switch (n) {
    case 0: {
        const char* z = mt7922_zustand_text();
        p = d_an(buf, p, max, "MediaTek MT7922: ");
        p = d_an(buf, p, max, z ? z : "Firmware geladen, Datenpfad bereit");
        return 1;
    }
    case 1:
        p = d_an(buf, p, max, "Kanalwechsel ok/ohne Antwort: ");
        p = d_zahl(buf, p, max, g_diag.kanal_ok); p = d_an(buf, p, max, " / "); p = d_zahl(buf, p, max, g_diag.kanal_fehl);
        p = d_an(buf, p, max, "   Gesendet: "); p = d_zahl(buf, p, max, g_diag.tx); p = d_an(buf, p, max, g_mcu_tot ? " (Senden gesperrt: Firmware antwortet nicht, abgewiesen: " : " (abgewiesen: "); p = d_zahl(buf, p, max, g_diag.tx_gesperrt); p = d_an(buf, p, max, ")");
        return 1;
    case 2:
        p = d_an(buf, p, max, "Empfangen roh/verwertbar/verworfen: ");
        p = d_zahl(buf, p, max, g_diag.rx_roh); p = d_an(buf, p, max, " / "); p = d_zahl(buf, p, max, g_diag.rx_gut);
        p = d_an(buf, p, max, " / "); p = d_zahl(buf, p, max, g_diag.rx_verworfen);
        return 1;
    case 3:
        if (!g_karte.datenpfad_bereit) return 0;
        p = d_an(buf, p, max, "Ring-Zeiger Empfang (Chip/Treiber): ");
        p = d_zahl(buf, p, max, reg_r32(MT_RX_DATA_RING_BASE + MT7921_RXQ_BAND0 * MT_RING_SIZE + MT_RING_REG_DMA_IDX));
        p = d_an(buf, p, max, " / "); p = d_zahl(buf, p, max, reg_r32(MT_RX_DATA_RING_BASE + MT7921_RXQ_BAND0 * MT_RING_SIZE + MT_RING_REG_CPU_IDX));
        p = d_an(buf, p, max, "   Senden: "); p = d_zahl(buf, p, max, reg_r32(MT_TX_RING_BASE + MT7921_TXQ_BAND0 * MT_RING_SIZE + MT_RING_REG_DMA_IDX));
        p = d_an(buf, p, max, " / "); p = d_zahl(buf, p, max, reg_r32(MT_TX_RING_BASE + MT7921_TXQ_BAND0 * MT_RING_SIZE + MT_RING_REG_CPU_IDX));
        return 1;
    case 5: {
        static const char hx[] = "0123456789ABCDEF";
        uint32_t w[2] = { g_diag.lp_direkt_vor, g_diag.lp_direkt_nach };
        p = d_an(buf, p, max, "Besitz (LPCTL, feste Abbildung) vor/nach: ");
        for (int i = 0; i < 2; i++) {
            for (int sh = 28; sh >= 0 && p < max - 2; sh -= 4) buf[p++] = hx[(w[i] >> sh) & 15];
            buf[p] = 0; if (i < 1) p = d_an(buf, p, max, " ");
        }
        p = d_an(buf, p, max, "  Versuche "); p = d_zahl(buf, p, max, g_diag.besitz_versuche);
        p = d_an(buf, p, max, "  Rettung "); p = d_zahl(buf, p, max, g_diag.rettung);
        p = d_an(buf, p, max, g_diag.besitz_weg ? "  (uebernommen)" : "  (NICHT uebernommen)");
        return 1;
    }
    case 12: {
        if (!g_karte.wfdma_bereit) return 0;
        static const char hx[] = "0123456789ABCDEF";
        uint32_t tx = MT_TX_RING_BASE + (uint32_t)MT7921_TXQ_MCU_WM * MT_RING_SIZE, rx = MT_RX_EVENT_RING_BASE + (uint32_t)MT7921_RXQ_MCU_WM * MT_RING_SIZE;
        p = d_an(buf, p, max, "MCU-Ring Senden Chip/Treiber: ");
        p = d_zahl(buf, p, max, reg_r32(tx + MT_RING_REG_DMA_IDX) & 0xFFFFu); p = d_an(buf, p, max, "/"); p = d_zahl(buf, p, max, reg_r32(tx + MT_RING_REG_CPU_IDX) & 0xFFFFu);
        p = d_an(buf, p, max, "  Empfang: ");
        p = d_zahl(buf, p, max, reg_r32(rx + MT_RING_REG_DMA_IDX) & 0xFFFFu); p = d_an(buf, p, max, "/"); p = d_zahl(buf, p, max, reg_r32(rx + MT_RING_REG_CPU_IDX) & 0xFFFFu);
        p = d_an(buf, p, max, "  GLO_CFG ");
        uint32_t g = reg_r32(MT_WFDMA0_GLO_CFG);
        for (int sh = 28; sh >= 0 && p < max - 2; sh -= 4) buf[p++] = hx[(g >> sh) & 15];
        buf[p] = 0;
        return 1;
    }
    case 13: {
        static const char hx[] = "0123456789ABCDEF";
        uint32_t m = reg_r32(MT_CONN_ON_MISC_BAR);
        p = d_an(buf, p, max, "CONN_ON_MISC (direkt, Zustand der MCU): ");
        for (int sh = 28; sh >= 0 && p < max - 2; sh -= 4) buf[p++] = hx[(m >> sh) & 15];
        buf[p] = 0;
        if (g_diag.fw_schritt1) { p = d_an(buf, p, max, "  1. Anlauf: "); p = d_an(buf, p, max, g_diag.fw_schritt1); }
        return 1;
    }
    case 18: {
        p = d_an(buf, p, max, "Rahmenarten: Beacon "); p = d_zahl(buf, p, max, g_fr_art[0]);
        p = d_an(buf, p, max, " Probe-Antw. "); p = d_zahl(buf, p, max, g_fr_art[1]);
        p = d_an(buf, p, max, " Mgmt sonst "); p = d_zahl(buf, p, max, g_fr_art[2]);
        p = d_an(buf, p, max, " Daten "); p = d_zahl(buf, p, max, g_fr_art[3]);
        p = d_an(buf, p, max, " Steuerung "); p = d_zahl(buf, p, max, g_fr_art[4]);
        p = d_an(buf, p, max, "  Netze in Liste: "); p = d_zahl(buf, p, max, (uint32_t)g_karte.wlan.gefundene_anzahl);
        return 1;
    }
    case 20: {
        static const char hx[] = "0123456789ABCDEF";
        #define HEX8(v) for (int i_ = 7; i_ >= 0 && p < max - 2; i_--) buf[p++] = hx[((v) >> (4 * i_)) & 15]
        p = d_an(buf, p, max, "MCU_CMD erst/Summe "); HEX8(g_dbg_mcu_cmd_erst); p = d_an(buf, p, max, "/"); HEX8(g_dbg_mcu_cmd_or);
        p = d_an(buf, p, max, " (x"); p = d_zahl(buf, p, max, (uint32_t)g_dbg_mcu_cmd_n); p = d_an(buf, p, max, ")  INT_STA "); HEX8(g_dbg_int_sta);
        p = d_an(buf, p, max, "  RFCR "); HEX8(g_dbg_rfcr_vor); p = d_an(buf, p, max, ">"); HEX8(g_dbg_rfcr_nach);
        p = d_an(buf, p, max, "  RFCR jetzt "); HEX8(reg_r32(MT_WF_RFCR_BAR)); p = d_an(buf, p, max, " (neu gesetzt x"); p = d_zahl(buf, p, max, g_dbg_rfcr_zaehler); p = d_an(buf, p, max, ", zuletzt vorgefunden "); HEX8(g_dbg_rfcr_gefunden); p = d_an(buf, p, max, ")  jetzt MCU_CMD "); HEX8(reg_r32(MT_MCU_CMD_REG)); p = d_an(buf, p, max, " INT "); HEX8(reg_r32(MT_HOST_INT_STA_REG));
        buf[p] = 0;
        return 1;
    }
    case 19: {
        static const char hx[] = "0123456789ABCDEF";
        if (!g_fr_len) return 0;
        p = d_an(buf, p, max, "Letzter Verwaltungsrahmen, sonst erster (Laenge/Versatz "); p = d_zahl(buf, p, max, g_fr_len); p = d_an(buf, p, max, "/"); p = d_zahl(buf, p, max, g_fr_offset);
        p = d_an(buf, p, max, ") RXD ");
        for (int i = 0; i < 16 && p < max - 3; i++) { buf[p++] = hx[g_fr_rxd[i] >> 4]; buf[p++] = hx[g_fr_rxd[i] & 15]; if ((i & 3) == 3) buf[p++] = ' '; }
        buf[p] = 0;
        return 1;
    }
    case 24: {
        if (!g_scandone_n) { p = d_an(buf, p, max, "Scan-Ende-Meldung der Firmware: noch keine erhalten"); return 1; }
        const uint8_t* pl = g_scandone + 36;
        uint32_t b2 = 0, b5 = 0; if (g_scandone_len >= 36 + 348) { b2 = pl[340] | (pl[341] << 8) | ((uint32_t)pl[342] << 16); b5 = pl[344] | (pl[345] << 8) | ((uint32_t)pl[346] << 16); }
        p = d_an(buf, p, max, "Scan-Ende (Firmware): Meldungen "); p = d_zahl(buf, p, max, g_scandone_n);
        p = d_an(buf, p, max, "  Kanaele fertig "); p = d_zahl(buf, p, max, pl[4]);
        p = d_an(buf, p, max, "  Zustand "); p = d_zahl(buf, p, max, pl[5]);
        p = d_an(buf, p, max, "  Beacons 2,4/5 GHz "); p = d_zahl(buf, p, max, b2); p = d_an(buf, p, max, "/"); p = d_zahl(buf, p, max, b5);
        return 1;
    }
    case 25: {
        if (!g_scandone_n || g_scandone_len < 36 + 340) return 0;
        const uint8_t* pl = g_scandone + 36;
        p = d_an(buf, p, max, "Scan: gehoerte Beacons je Kanal (Kanal:Anzahl): ");
        int n = 0;
        for (int i = 0; i < 64 && p < max - 10; i++) if (pl[20 + i] && pl[212 + i]) { p = d_zahl(buf, p, max, pl[20 + i]); p = d_an(buf, p, max, ":"); p = d_zahl(buf, p, max, pl[212 + i]); p = d_an(buf, p, max, " "); n++; }
        if (!n) p = d_an(buf, p, max, "keine");
        return 1;
    }
    case 23:
        p = d_an(buf, p, max, "Firmware-Scan gesendet/nicht gesendet: "); p = d_zahl(buf, p, max, g_scan_fw_gesendet);
        p = d_an(buf, p, max, " / "); p = d_zahl(buf, p, max, g_scan_fw_fehl);
        return 1;
    case 22: {
        static const char hx[] = "0123456789ABCDEF";
        if (!g_fr_len) return 0;
        p = d_an(buf, p, max, "Verwaltungsrahmen, 802.11-Kopf: ");
        for (int i = 0; i < 24 && p < max - 3; i++) { buf[p++] = hx[g_fr_kopf[i] >> 4]; buf[p++] = hx[g_fr_kopf[i] & 15]; if ((i & 3) == 3) buf[p++] = ' '; }
        buf[p] = 0;
        return 1;
    }
    case 17: {
        p = d_an(buf, p, max, "Datenring Paketarten (Art:Anzahl): ");
        for (int i = 0; i < 32; i++) if (g_rx_typ[i]) { p = d_zahl(buf, p, max, (uint32_t)i); p = d_an(buf, p, max, ":"); p = d_zahl(buf, p, max, g_rx_typ[i]); p = d_an(buf, p, max, " "); }
        p = d_an(buf, p, max, " Antworten ueber Datenring: "); p = d_zahl(buf, p, max, g_diag.antw_ueber_daten);
        p = d_an(buf, p, max, "  MCU_WA-Ring: "); p = d_zahl(buf, p, max, g_diag.wa_rx);
        p = d_an(buf, p, max, " Meldungen, davon Antworten "); p = d_zahl(buf, p, max, g_diag.wa_evt);
        p = d_an(buf, p, max, ", letzte Art "); p = d_zahl(buf, p, max, g_diag.wa_typ);
        return 1;
    }
    case 16: {
        static const char* const t[] = {"nicht versucht", "gesendet", "keine Antwort", "nicht gesendet", "Antwort erhalten"};
        p = d_an(buf, p, max, "Nach-Start: Faehigkeiten "); p = d_an(buf, p, max, t[g_nach_nic]);
        if (g_nach_nic == 4) { p = d_an(buf, p, max, " ("); p = d_zahl(buf, p, max, (uint32_t)g_nach_nic_len); p = d_an(buf, p, max, " B)"); }
        p = d_an(buf, p, max, "  EFUSE-Modus "); p = d_an(buf, p, max, t[g_nach_efuse]);
        p = d_an(buf, p, max, "  DUMMY_CR "); { static const char hx2[] = "0123456789ABCDEF"; uint32_t v = reg_r32(MT_WFDMA_DUMMY_CR_BAR); for (int i = 7; i >= 0 && p < max - 2; i--) buf[p++] = hx2[(v >> (4 * i)) & 15]; buf[p] = 0; }
        buf[p] = 0;
        return 1;
    }
    case 21: {
        p = d_an(buf, p, max, "Schritte [Caps Log EFUSE RTS MAC Domain RX-Pfad LED Filter]: ");
        for (int i = 0; i < NS_ANZAHL && p < max - 2; i++) buf[p++] = (char)('0' + g_nach_s[i]);
        buf[p] = 0;
        p = d_an(buf, p, max, "  Anschluss: "); p = d_an(buf, p, max, g_vif_stufe == 3 ? "angelegt" : g_vif_stufe == 0 ? "nicht versucht" : g_vif_stufe > 0 ? "teilweise" : "Schritt ohne Antwort");
        if (g_vif_stufe < 0) { p = d_an(buf, p, max, " "); p = d_zahl(buf, p, max, (uint32_t)(-g_vif_stufe)); }
        if (g_nach_mac_da) {
            static const char hx[] = "0123456789ABCDEF";
            p = d_an(buf, p, max, "  echte MAC ");
            for (int i = 0; i < 6 && p < max - 4; i++) { buf[p++] = hx[g_nach_mac[i] >> 4]; buf[p++] = hx[g_nach_mac[i] & 15]; if (i < 5) buf[p++] = ':'; }
            buf[p] = 0;
        }
        return 1;
    }
    case 15:
        p = d_an(buf, p, max, "Fremde MCU-Ereignisse: "); p = d_zahl(buf, p, max, (uint32_t)g_ev_n);
        if (g_ev_n) {
            p = d_an(buf, p, max, "  letztes: Seq "); p = d_zahl(buf, p, max, (uint32_t)g_ev_seq);
            p = d_an(buf, p, max, " (erwartet "); p = d_zahl(buf, p, max, (uint32_t)g_ev_erw);
            p = d_an(buf, p, max, ") EID "); p = d_zahl(buf, p, max, (uint32_t)g_ev_eid);
            p = d_an(buf, p, max, " Ext "); p = d_zahl(buf, p, max, (uint32_t)g_ev_ext);
            p = d_an(buf, p, max, " Laenge "); p = d_zahl(buf, p, max, (uint32_t)g_ev_len);
        }
        return 1;
    case 14: {
        if (g_diag.pa_sem == PA_NICHT) return 0;
        const int w[4] = { g_diag.pa_sem, g_diag.pa_init, g_diag.pa_finish, g_diag.pa_release };
        const char* nm[4] = { "Sem ", " Init ", " Stuecke ", "" };
        p = d_an(buf, p, max, "Patch-Schritte: ");
        for (int i = 0; i < 4; i++) {
            if (i == 2) { p = d_an(buf, p, max, " Stuecke "); p = d_zahl(buf, p, max, (uint32_t)g_diag.pa_chunks); p = d_an(buf, p, max, "/"); p = d_zahl(buf, p, max, (uint32_t)g_diag.pa_chunks_soll); p = d_an(buf, p, max, " Finish "); }
            else if (i == 3) p = d_an(buf, p, max, " Release ");
            else p = d_an(buf, p, max, nm[i]);
            if (w[i] == PA_NICHT) p = d_an(buf, p, max, "-");
            else if (w[i] < 0) p = d_an(buf, p, max, "keine Antwort");
            else p = d_zahl(buf, p, max, (uint32_t)w[i]);
        }
        return 1;
    }
    case 11: {
        if (g_mac_herkunft < 0) return 0;
        static const char hx[] = "0123456789ABCDEF";
        p = d_an(buf, p, max, "WLAN-MAC: ");
        for (int i = 0; i < 6 && p < max - 4; i++) { buf[p++] = hx[g_wlan_mac[i] >> 4]; buf[p++] = hx[g_wlan_mac[i] & 15]; if (i < 5) buf[p++] = ':'; }
        buf[p] = 0;
        p = d_an(buf, p, max, g_mac_herkunft == 1 ? " (von Ethernet abgeleitet, echte MAC ungelesen)"
                              : g_mac_herkunft == 2 ? " (aus PCI-Position, echte MAC ungelesen)"
                              : " (Notwert, echte MAC ungelesen)");
        return 1;
    }
    case 6: {
        static const char hx[] = "0123456789ABCDEF";
        uint32_t w[2] = { g_diag.chip_id_roh, g_diag.bar_phys_lo };
        p = d_an(buf, p, max, "Chip-Kennung (erwartet ....7922) / BAR0: ");
        for (int i = 0; i < 2; i++) {
            for (int sh = 28; sh >= 0 && p < max - 2; sh -= 4) buf[p++] = hx[(w[i] >> sh) & 15];
            buf[p] = 0; if (i < 1) p = d_an(buf, p, max, " / ");
        }
        return 1;
    }
    case 7: {
        static const char hx[] = "0123456789ABCDEF";
        const char* nm[3] = { "Kommando ", "Energie ", "Link " };
        const int idx[3][2] = { {0, 3}, {1, 4}, {2, 5} };
        p = d_an(buf, p, max, "PCI vor->nach: ");
        for (int g = 0; g < 3; g++) {
            p = d_an(buf, p, max, nm[g]);
            for (int k = 0; k < 2; k++) {
                for (int sh = 12; sh >= 0 && p < max - 2; sh -= 4) buf[p++] = hx[(g_diag.pci[idx[g][k]] >> sh) & 15];
                buf[p] = 0; if (k == 0) p = d_an(buf, p, max, ">");
            }
            p = d_an(buf, p, max, "  ");
        }
        return 1;
    }
    case 9: {
        static const char hx[] = "0123456789ABCDEF";
        p = d_an(buf, p, max, "Chip-Zustand (vor/nach Restart/Patch/RAM): ");
        for (int i = 0; i < 4; i++) {
            for (int sh = 28; sh >= 0 && p < max - 2; sh -= 4) buf[p++] = hx[(g_diag.conn[i] >> sh) & 15];
            buf[p] = 0; if (i < 3) p = d_an(buf, p, max, " ");
        }
        return 1;
    }
    case 10: {
        static const char hx[] = "0123456789ABCDEF";
        uint32_t w[3] = { g_diag.wf_lpcr_vor, g_diag.wf_lpcr_nach, g_diag.swdef_vorher };
        p = d_an(buf, p, max, "WF-Besitz vor/nach, Betriebsart vorher: ");
        for (int i = 0; i < 3; i++) {
            for (int sh = 28; sh >= 0 && p < max - 2; sh -= 4) buf[p++] = hx[(w[i] >> sh) & 15];
            buf[p] = 0; p = d_an(buf, p, max, " ");
        }
        p = d_an(buf, p, max, g_diag.wf_besitz_ok ? "ok" : "NICHT uebergeben");
        return 1;
    }
    case 8: {
        if (!g_diag.fw_schritt) return 0;
        static const char hx[] = "0123456789ABCDEF";
        p = d_an(buf, p, max, "Firmware-Download scheitert bei: "); p = d_an(buf, p, max, g_diag.fw_schritt);
        p = d_an(buf, p, max, " (Wert 0x");
        for (int sh = 28; sh >= 0 && p < max - 3; sh -= 4) buf[p++] = hx[((uint32_t)g_diag.fw_wert >> sh) & 15];
        buf[p] = 0; p = d_an(buf, p, max, ")");
        return 1;
    }
    case 4:
        if (!g_diag.letzter_grund) return 0;
        p = d_an(buf, p, max, "Letzter Verwurf: "); d_an(buf, p, max, g_diag.letzter_grund);
        return 1;
    }
    return 0;
}
