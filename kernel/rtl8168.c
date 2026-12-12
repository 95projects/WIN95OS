#include "rtl8168.h"
#include "pci.h"
#include "dma.h"
#include "vmm.h"
#include "netdev.h"
#include "timer.h"
#include "io.h"
#include "serial.h"
#include "string.h"

#define RTL_VENDOR_ID 0x10EC

/* Zwei Geraete-IDs: 0x8168 fuer die RTL8168/8111-Hauptfamilie
 * (mehrere interne Revisionen, alle unter derselben PCI-ID — siehe
 * rtl8168.h), 0x8169 fuer den aelteren, eigenstaendigen RTL8169
 * (selbe Basis-Architektur, separate PCI-ID). */
static const uint16_t RTL8168_BEKANNTE_GERAETE[] = { 0x8168, 0x8169 };
#define RTL8168_BEKANNTE_GERAETE_ANZAHL (sizeof(RTL8168_BEKANNTE_GERAETE) / sizeof(RTL8168_BEKANNTE_GERAETE[0]))

static int rtl8168_ist_bekanntes_geraet(uint16_t device_id) {
    for (uint32_t i = 0; i < RTL8168_BEKANNTE_GERAETE_ANZAHL; i++) {
        if (RTL8168_BEKANNTE_GERAETE[i] == device_id) return 1;
    }
    return 0;
}

/* Nur die ueber die GESAMTE RTL8168/8169/8125-Familie geteilte
 * Basis-Registermenge (enum "rtl_registers" im Linux-Treiber) —
 * siehe rtl8168.h fuer die Begruendung. Namen an das Projekt
 * angepasst, Offsets 1:1 aus dem GPL-Treiber uebernommen (Zahlen
 * sind Fakten, keine schuetzbare Ausdrucksform). */
#define REG_MAC0      0x00   /* MAC-Adresse, 6 Byte, direkt lesbar */
#define REG_MAR0      0x08   /* Multicast-Filter, 8 Byte */
#define REG_TX_DESC_LO 0x20
#define REG_TX_DESC_HI 0x24
#define REG_CHIPCMD   0x37
#define REG_TXPOLL    0x38   /* Basis-/Legacy-TxPoll — bewusst NICHT das 8125-
                              * spezifische TxPoll_8125 (0x90), siehe rtl8168.h */
#define REG_INTRMASK  0x3C
#define REG_INTRSTATUS 0x3E
#define REG_TXCONFIG  0x40
#define REG_RXCONFIG  0x44
#define REG_CFG9346   0x50
#define REG_CONFIG1   0x52
#define REG_RXMAXSIZE 0xDA   /* 16-Bit */
#define REG_CPLUSCMD  0xE0   /* 16-Bit */
#define REG_RX_DESC_LO 0xE4
#define REG_RX_DESC_HI 0xE8

#define CHIPCMD_RESET  0x10
#define CHIPCMD_RX_EN  0x08
#define CHIPCMD_TX_EN  0x04

#define CFG9346_UNLOCK 0xC0
#define CFG9346_LOCK   0x00

#define TXPOLL_NPQ 0x40

#define RXCFG_ACCEPT_BROADCAST (1u << 3)
#define RXCFG_ACCEPT_MULTICAST (1u << 2)
#define RXCFG_ACCEPT_MYPHYS    (1u << 1)
#define RXCFG_DMA_UNLIMITED    (7u << 8)
#define RXCFG_FIFO_KEIN_SCHWELLENWERT (7u << 13)   /* wartet auf das komplette Paket vor dem DMA-Transfer — einfachste, sicherste Option */

#define TXCFG_IFG_KUERZESTE (3u << 24)
#define TXCFG_DMA_UNLIMITED (7u << 8)

/* Deskriptor-Layout (16 Byte): opts1(4)+opts2(4)+addr(8) — ANDERS
 * herum als beim e1000-Treiber (dort Adresse zuerst)! Bit-Bedeutung
 * in opts1 aus dem Linux-Treiber (enum rtl_desc_bit) plus
 * unabhaengig gegengeprueft mit der OSDev-Wiki-Beschreibung von
 * RTL8169 (dieselben Bitwerte fuer DescOwn/RingEnd dort bestaetigt —
 * das ist der Teil, dem wir am meisten trauen). */
struct rtl8168_desc {
    uint32_t opts1;
    uint32_t opts2;
    uint64_t addr;
} __attribute__((packed));

#define DESC_OWN       (1u << 31)   /* 1 = Deskriptor gehoert der NIC (TX: noch nicht gesendet: RX: noch nicht gefuellt/wird gerade gefuellt) */
#define DESC_RING_END  (1u << 30)   /* EOR — permanent auf dem letzten physischen Slot des Rings gesetzt, nie wieder angefasst */
#define DESC_FIRST_FRAG (1u << 29)
#define DESC_LAST_FRAG  (1u << 28)
#define DESC_LEN_MASK   0xFFFFu     /* untere 16 Bit: Puffer-/Rahmenlaenge */

#define RTL8168_RX_DESKRIPTOREN 1024   /* Nov 2026: war 32 (wie RTL8125, siehe dort) */
#define RTL8168_TX_DESKRIPTOREN 32
#define RTL8168_PUFFERGROESSE 1600

struct rtl8168_karte {
    uint8_t* mmio_basis;

    struct rtl8168_desc* rx_ring;
    uint8_t* rx_puffer[RTL8168_RX_DESKRIPTOREN];
    uint16_t rx_naechster;

    struct rtl8168_desc* tx_ring;
    uint8_t* tx_puffer[RTL8168_TX_DESKRIPTOREN];
    uint16_t tx_naechster;
};

static struct rtl8168_karte g_karten[NETDEV_MAX_KARTEN];
static int g_karten_anzahl = 0;
static int g_s3_modus = 0;   /* 1 = init laeuft als Wiederherstellung nach dem Ruhezustand */

static void reg_w32(struct rtl8168_karte* k, uint32_t offset, uint32_t wert) {
    *(volatile uint32_t*)(k->mmio_basis + offset) = wert;
}
static void reg_w16(struct rtl8168_karte* k, uint32_t offset, uint16_t wert) {
    *(volatile uint16_t*)(k->mmio_basis + offset) = wert;
}
static uint8_t reg_r8(struct rtl8168_karte* k, uint32_t offset) {
    return *(volatile uint8_t*)(k->mmio_basis + offset);
}
static void reg_w8(struct rtl8168_karte* k, uint32_t offset, uint8_t wert) {
    *(volatile uint8_t*)(k->mmio_basis + offset) = wert;
}
static uint32_t reg_r32(struct rtl8168_karte* k, uint32_t offset) {
    return *(volatile uint32_t*)(k->mmio_basis + offset);
}
static void warte_us(int n) { for (int i = 0; i < n; i++) io_wait(); }   /* io_wait ~1 us */

/* PHY-Zugriff wie r8169: ab RTL8168g (XID >= 0x4C0, Linux MAC_VER_40+) ueber das OCP-Fenster GPHY_OCP (0xB8, Standard-
   Register n bei OCP 0xA400 + 2n), aeltere Chips ueber PHYAR (0x60, Register 0x1F = Seitenwahl). Bit 31 = Auftrag/Daten bereit. */
#define REG_PHYAR    0x60
#define REG_GPHY_OCP 0xB8
#define REG_PMCH     0x6F
static int phy_lesen(struct rtl8168_karte* k, int ocp, uint8_t reg, uint16_t* wert) {
    uint32_t r = ocp ? REG_GPHY_OCP : REG_PHYAR;
    reg_w32(k, r, ocp ? ((0xA400u + 2u * reg) << 15) : ((uint32_t)(reg & 0x1F) << 16));
    for (int i = 0; i < 100; i++) { uint32_t v = reg_r32(k, r); if (v & 0x80000000u) { *wert = (uint16_t)v; warte_us(20); return 1; } warte_us(25); }
    return 0;
}
static int phy_schreiben(struct rtl8168_karte* k, int ocp, uint8_t reg, uint16_t wert) {
    uint32_t r = ocp ? REG_GPHY_OCP : REG_PHYAR;
    reg_w32(k, r, 0x80000000u | (ocp ? ((0xA400u + 2u * reg) << 15) : ((uint32_t)(reg & 0x1F) << 16)) | wert);
    for (int i = 0; i < 100; i++) { if (!(reg_r32(k, r) & 0x80000000u)) { warte_us(20); return 1; } warte_us(25); }
    return 0;
}
/* PHY aufwecken (Nov 2026): Linux (r8169) schaltet beim Herunterfahren/Neustart den PHY ab (BMCR Power-Down); ohne Strom-
   unterbrechung bleibt er aus -> kein Link. Wie rtl_pll_power_up + genphy_resume. */
static void phy_aufwecken(struct rtl8168_karte* k) {
    uint32_t xid = (reg_r32(k, REG_TXCONFIG) >> 20) & 0xFCF;
    int ocp = xid >= 0x4C0;
    if (xid >= 0x500) reg_w8(k, REG_PMCH, reg_r8(k, REG_PMCH) | 0xC0);   /* Linux MAC_VER_44+: PLL/PHY-Strom an */
    if (!ocp) phy_schreiben(k, 0, 0x1F, 0);   /* Seite 0 */
    uint16_t bmcr;
    if (!phy_lesen(k, ocp, 0, &bmcr)) { serial_debug_print("[rtl8168] PHY nicht lesbar.\n"); return; }
    if (bmcr & (1u << 11)) serial_debug_print("[rtl8168] PHY war abgeschaltet (Power-Down), wird eingeschaltet.\n");
    phy_schreiben(k, ocp, 0, (uint16_t)((bmcr & ~((1u << 11) | (1u << 10))) | (1u << 12) | (1u << 9)));
}

/* Gleiches Muster wie ahci.c/nvme.c/xhci.c/e1000.c. */
static void mmio_bereich_mappen(uint64_t phys_basis, uint64_t groesse) {
    uint64_t start = phys_basis & ~0xFFFULL;
    uint64_t ende = (phys_basis + groesse + 0xFFF) & ~0xFFFULL;
    for (uint64_t addr = start; addr < ende; addr += 0x1000ULL) {
        vmm_map_page(addr, addr, PTE_PRESENT | PTE_WRITABLE | PTE_NOCACHE | PTE_WRITETHROUGH);
    }
}

static int rtl8168_send(struct netdev* dev, const void* data, uint16_t len) {
    struct rtl8168_karte* k = (struct rtl8168_karte*)dev->priv;
    if (len > RTL8168_PUFFERGROESSE) {
        serial_debug_print("[rtl8168] Rahmen groesser als Sendepuffer, verworfen.\n");
        return 0;
    }

    uint16_t slot = k->tx_naechster;
    struct rtl8168_desc* d = &k->tx_ring[slot];

    /* DESC_OWN muss 0 sein (Deskriptor frei) — sonst haengt vom
     * letzten Sendevorgang noch etwas an. Gleiches Timeout-Muster
     * wie rtl8139.c/e1000.c. */
    uint64_t start = timer_get_ticks();
    while (d->opts1 & DESC_OWN) {
        if (timer_get_ticks() - start > 50) {
            serial_debug_print("[rtl8168] TX-Deskriptor blieb belegt, Rahmen verworfen.\n");
            return 0;
        }
    }

    memcpy(k->tx_puffer[slot], data, len);
    d->addr = dma_phys(k->tx_puffer[slot]);
    d->opts2 = 0;

    uint32_t neue_opts1 = DESC_OWN | DESC_FIRST_FRAG | DESC_LAST_FRAG | ((uint32_t)len & DESC_LEN_MASK);
    if (slot == RTL8168_TX_DESKRIPTOREN - 1) neue_opts1 |= DESC_RING_END;
    d->opts1 = neue_opts1;

    k->tx_naechster = (uint16_t)((slot + 1) % RTL8168_TX_DESKRIPTOREN);

    reg_w8(k, REG_TXPOLL, TXPOLL_NPQ);
    return 1;
}

static void rtl8168_poll(struct netdev* dev) {
    struct rtl8168_karte* k = (struct rtl8168_karte*)dev->priv;
    uint32_t abgeholt = 0;
    dev->rx_ring_groesse = RTL8168_RX_DESKRIPTOREN;

    while (1) {
        struct rtl8168_desc* d = &k->rx_ring[k->rx_naechster];
        if (d->opts1 & DESC_OWN) break;   /* noch bei der NIC — nichts Neues */
        if (++abgeholt == RTL8168_RX_DESKRIPTOREN) dev->rx_ring_voll++;   /* ganzer Ring war gefuellt: die Karte hat verworfen */

        uint32_t laenge = d->opts1 & DESC_LEN_MASK;
        if ((d->opts1 & DESC_FIRST_FRAG) && (d->opts1 & DESC_LAST_FRAG) && laenge >= 4 && laenge <= RTL8168_PUFFERGROESSE) {
            /* -4: Ethernet-CRC ist laut Familienkonvention (wie bei
             * RTL8139) mit in der gemeldeten Laenge enthalten — hier
             * NICHT unabhaengig bestaetigt, siehe RTL8125_REAL_HARDWARE.md, gleiche Annahmen. */
            netdev_empfangen(dev, k->rx_puffer[k->rx_naechster], (uint16_t)(laenge - 4));
        } else {
            serial_debug_print("[rtl8168] Unplausibler oder fragmentierter Rahmen, uebersprungen.\n");
        }

        uint32_t neue_opts1 = DESC_OWN | RTL8168_PUFFERGROESSE;
        if (k->rx_naechster == RTL8168_RX_DESKRIPTOREN - 1) neue_opts1 |= DESC_RING_END;
        d->opts1 = neue_opts1;

        k->rx_naechster = (uint16_t)((k->rx_naechster + 1) % RTL8168_RX_DESKRIPTOREN);
    }
}

/* Neustart durch die Netzdiagnose (eth.c): derselbe Weg wie nach dem Ruhezustand. */
static void rtl8168_neu_starten(struct netdev* d) { (void)d; rtl8168_s3_wecken(); }

/* ---- Chip-spezifische Startfolgen ab RTL8168g (Dez 2026, Vergleich mit Linux r8169: rtl_hw_start_8168g/_h/_ep/_8117) ----
   Eigene Umsetzung der dort belegten Registerfolge: ERI-Fenster (0x70/0x74), EPHY (0x80), MAC-OCP (0xB0), FIFO-/Pause-
   Schwellen, Paketfilter-Reset. Aelteren Chips (8168b..f) fehlt diese Folge weiterhin (nur Basisbetrieb); 8411b ebenfalls. */
static int g_hwstart = 0;   /* 0 = keine Folge fuer diesen Chip, sonst die XID */
static void eri_w(struct rtl8168_karte* k, uint32_t adr, uint32_t maske, uint32_t wert) {
    reg_w32(k, 0x70, wert);
    reg_w32(k, 0x74, 0x80000000u | (maske << 12) | adr);
    for (int i = 0; i < 100; i++) { if (!(reg_r32(k, 0x74) & 0x80000000u)) break; warte_us(100); }
}
static uint32_t eri_r(struct rtl8168_karte* k, uint32_t adr) {
    reg_w32(k, 0x74, (0xFu << 12) | adr);
    for (int i = 0; i < 100; i++) { if (reg_r32(k, 0x74) & 0x80000000u) return reg_r32(k, 0x70); warte_us(100); }
    return 0xFFFFFFFFu;
}
static void eri_m(struct rtl8168_karte* k, uint32_t adr, uint32_t setzen, uint32_t loeschen) { eri_w(k, adr, 0xF, (eri_r(k, adr) & ~loeschen) | setzen); }
static void mocp_w(struct rtl8168_karte* k, uint32_t reg, uint16_t v) { reg_w32(k, 0xB0, 0x80000000u | (reg << 15) | v); }
static uint16_t mocp_r(struct rtl8168_karte* k, uint32_t reg) { reg_w32(k, 0xB0, reg << 15); return (uint16_t)reg_r32(k, 0xB0); }
static void mocp_m(struct rtl8168_karte* k, uint32_t reg, uint16_t maske, uint16_t setzen) { mocp_w(k, reg, (uint16_t)((mocp_r(k, reg) & ~maske) | setzen)); }
static uint16_t ephy_r8168(struct rtl8168_karte* k, int reg) {
    reg_w32(k, 0x80, (uint32_t)(reg & 0x1F) << 16);
    for (int i = 0; i < 100; i++) { uint32_t v = reg_r32(k, 0x80); if (v & 0x80000000u) return (uint16_t)v; warte_us(10); }
    return 0xFFFF;
}
static void ephy_w8168(struct rtl8168_karte* k, int reg, uint16_t v) {
    reg_w32(k, 0x80, 0x80000000u | v | ((uint32_t)(reg & 0x1F) << 16));
    for (int i = 0; i < 100; i++) { if (!(reg_r32(k, 0x80) & 0x80000000u)) break; warte_us(10); }
    warte_us(10);
}
struct ephy_e { uint8_t reg; uint16_t maske, setzen; };
static void ephy_tabelle(struct rtl8168_karte* k, const struct ephy_e* t, int n) {
    for (int i = 0; i < n; i++) ephy_w8168(k, t[i].reg, (uint16_t)((ephy_r8168(k, t[i].reg) & ~t[i].maske) | t[i].setzen));
}
static void g_gemeinsam(struct rtl8168_karte* k, int ep, uint8_t pause_lo, uint8_t pause_hi) {
    eri_w(k, 0xc8, 0xF, (0x08u << 16) | 0x02); eri_w(k, 0xe8, 0xF, (0x10u << 16) | 0x06);   /* FIFO-Groessen */
    eri_w(k, 0xcc, 0x1, pause_lo); eri_w(k, 0xd0, 0x1, pause_hi);                            /* Pause-Schwellen */
    eri_m(k, 0xdc, 0, 1); eri_m(k, 0xdc, 1, 0);                                              /* Paketfilter zuruecksetzen */
    (void)ep;
}
static void rtl8168_hw_start(struct rtl8168_karte* k) {
    uint32_t x = (reg_r32(k, REG_TXCONFIG) >> 20) & 0x7CF;
    g_hwstart = 0;
    if (x == 0x4C0) {   /* 8168g */
        g_gemeinsam(k, 0, 0x38, 0x48); eri_w(k, 0x2f8, 0x3, 0x1d8f);
        eri_w(k, 0xc0, 0x3, 0); eri_w(k, 0xb8, 0x3, 0);
        eri_m(k, 0x2fc, 0x01, 0x06); eri_m(k, 0x1b0, 0, 1u << 12);
        reg_w8(k, 0x54, (uint8_t)(reg_r8(k, 0x54) & ~0x02));
        static const struct ephy_e t[] = { {0x00,0x0008,0x0000}, {0x0c,0x3ff0,0x0820}, {0x1e,0x0000,0x0001}, {0x19,0x8000,0x0000} };
        ephy_tabelle(k, t, 4); g_hwstart = x;
    } else if (x == 0x509) {   /* 8168gu */
        g_gemeinsam(k, 0, 0x38, 0x48); eri_w(k, 0x2f8, 0x3, 0x1d8f);
        eri_w(k, 0xc0, 0x3, 0); eri_w(k, 0xb8, 0x3, 0);
        eri_m(k, 0x2fc, 0x01, 0x06); eri_m(k, 0x1b0, 0, 1u << 12);
        reg_w8(k, 0x54, (uint8_t)(reg_r8(k, 0x54) & ~0x02));
        static const struct ephy_e t[] = { {0x00,0x0008,0x0000}, {0x0c,0x3ff0,0x0820}, {0x19,0xffff,0x7c00}, {0x1e,0xffff,0x20eb}, {0x0d,0xffff,0x1666},
                                           {0x00,0xffff,0x10a3}, {0x06,0xffff,0xf050}, {0x04,0x0000,0x0010}, {0x1d,0x4000,0x0000} };
        ephy_tabelle(k, t, 9); g_hwstart = x;
    } else if (x == 0x541 || x == 0x6C0 || x == 0x54A || x == 0x54B) {   /* 8168h/8168M, 8117/8168fp */
        int h117 = x == 0x54A || x == 0x54B;
        if (h117) {   /* CMAC anhalten (rtl8168ep_stop_cmac) */
            reg_w8(k, 0xF9, (uint8_t)(reg_r8(k, 0xF9) & ~0x01));
            for (int i = 0; i < 50 && !(reg_r8(k, 0xFB) & 0x20); i++) warte_us(2000);
            reg_w8(k, 0xFB, (uint8_t)(reg_r8(k, 0xFB) | 0x20)); reg_w8(k, 0xF8, (uint8_t)(reg_r8(k, 0xF8) & ~0x01));
            static const struct ephy_e t[] = { {0x19,0x0040,0x1100}, {0x59,0x0040,0x1100} }; ephy_tabelle(k, t, 2);
        } else {
            static const struct ephy_e t[] = { {0x1e,0x0800,0x0001}, {0x1d,0x0000,0x0800}, {0x05,0xffff,0x2089}, {0x06,0xffff,0x5881}, {0x04,0xffff,0x854a}, {0x01,0xffff,0x068b} };
            ephy_tabelle(k, t, 6);
        }
        g_gemeinsam(k, 0, h117 ? 0x2f : 0x38, h117 ? 0x5f : 0x48);
        if (h117) eri_m(k, 0xd4, 0x0010, 0); else eri_m(k, 0xdc, 0x001c, 0);
        eri_w(k, 0x5f0, 0x3, 0x4f87);
        eri_w(k, 0xc0, 0x3, 0); eri_w(k, 0xb8, 0x3, 0);
        reg_w8(k, 0xD0, (uint8_t)(reg_r8(k, 0xD0) & ~0x40)); reg_w8(k, 0xF2, (uint8_t)(reg_r8(k, 0xF2) & ~0x40)); reg_w8(k, 0xD0, (uint8_t)(reg_r8(k, 0xD0) & ~0x80));
        eri_m(k, 0x1b0, 0, 1u << 12);
        reg_w8(k, 0x54, (uint8_t)(reg_r8(k, 0x54) & ~0x02));
        {   /* PHY-Takt: Seite 0x0c42, Register 0x13 (OCP 0xc426) */
            reg_w32(k, 0xB8, 0xc426u << 15);
            uint16_t saw = 0; int ok = 0;
            for (int i = 0; i < 100; i++) { uint32_t v = reg_r32(k, 0xB8); if (v & 0x80000000u) { saw = (uint16_t)(v & 0x3fff); ok = 1; break; } warte_us(25); }
            if (ok && saw > 0) mocp_m(k, 0xd412, 0x0fff, (uint16_t)((16000000u / saw) & 0x0fff));
        }
        mocp_m(k, 0xe056, 0x00f0, 0x0000);
        if (h117) { mocp_w(k, 0xea80, 0x0003); mocp_m(k, 0xe052, 0x0000, 0x0009); } else { mocp_m(k, 0xe052, 0x6000, 0x8008); mocp_m(k, 0xe0d6, 0x01ff, 0x017f); }
        mocp_m(k, 0xd420, 0x0fff, 0x047f);
        mocp_w(k, 0xe63e, 0x0001); mocp_w(k, 0xe63e, 0x0000); mocp_w(k, 0xc094, 0x0000); mocp_w(k, 0xc09e, 0x0000);
        g_hwstart = x;
    } else if (x == 0x502) {   /* 8168ep */
        reg_w8(k, 0xF9, (uint8_t)(reg_r8(k, 0xF9) & ~0x01));
        for (int i = 0; i < 50 && !(reg_r8(k, 0xFB) & 0x20); i++) warte_us(2000);
        reg_w8(k, 0xFB, (uint8_t)(reg_r8(k, 0xFB) | 0x20)); reg_w8(k, 0xF8, (uint8_t)(reg_r8(k, 0xF8) & ~0x01));
        static const struct ephy_e t[] = { {0x00,0x0000,0x0080}, {0x0d,0x0100,0x0200}, {0x19,0x8021,0x0000}, {0x1e,0x0000,0x2000} };
        ephy_tabelle(k, t, 4);
        g_gemeinsam(k, 1, 0x2f, 0x5f);
        eri_w(k, 0x5f0, 0x3, 0x4f87); eri_w(k, 0xc0, 0x3, 0); eri_w(k, 0xb8, 0x3, 0);
        eri_m(k, 0x2fc, 0x01, 0x06);
        reg_w8(k, 0xD0, (uint8_t)(reg_r8(k, 0xD0) & ~0x80)); reg_w8(k, 0x54, (uint8_t)(reg_r8(k, 0x54) & ~0x02));
        reg_w8(k, 0xD0, (uint8_t)(reg_r8(k, 0xD0) & ~0x40)); reg_w8(k, 0xF2, (uint8_t)(reg_r8(k, 0xF2) & ~0x40));
        mocp_m(k, 0xd3e2, 0x0fff, 0x0271); mocp_m(k, 0xd3e4, 0x00ff, 0x0000); mocp_m(k, 0xe860, 0x0000, 0x0080);
        g_hwstart = x;
    }
}

int rtl8168_init(void) {
    int gefunden = 0;
    int i = 0;
    while (1) {
        struct pci_device* dev = 0;
        for (; i < pci_geraete_anzahl(); i++) {
            struct pci_device* kandidat = pci_geraet_get(i);
            if (kandidat->vendor_id == RTL_VENDOR_ID && rtl8168_ist_bekanntes_geraet(kandidat->device_id)) {
                dev = kandidat; pci_beanspruchen(kandidat);
                break;
            }
        }
        if (!dev) break;
        i++;

        if (g_karten_anzahl >= NETDEV_MAX_KARTEN) {
            serial_debug_print("[rtl8168] Maximale Kartenzahl erreicht, weitere RTL8168 ignoriert.\n");
            break;
        }

        /* Welche BAR die MMIO-Registerbank ist, steht uns nicht aus
         * einer Spezifikation zur Verfuegung (siehe rtl8168.h) —
         * deshalb robust alle sechs durchsuchen statt einen Index zu
         * raten, statt wie bei e1000.c (dort per allgemeinem Wissen
         * sicher BAR0) einen festen Index anzunehmen. */
        uint64_t mmio_phys = 0;
        for (int b = 0; b < 6; b++) {
            if (pci_bar_ist_mmio(dev->bar[b])) {
                mmio_phys = pci_bar_mmio_adresse(dev, b);
                if (mmio_phys != 0) break;
            }
        }
        if (mmio_phys == 0) {
            serial_debug_print("[rtl8168] Keine MMIO-BAR gefunden, Karte uebersprungen.\n");
            continue;
        }

        pci_bus_mastering_aktivieren(dev);

        struct rtl8168_karte* k = &g_karten[g_karten_anzahl];
        if (!g_s3_modus) memset(k, 0, sizeof(*k));
        k->mmio_basis = (uint8_t*)(uintptr_t)mmio_phys;
        mmio_bereich_mappen(mmio_phys, 0x2000);

        reg_w8(k, REG_CHIPCMD, CHIPCMD_RESET);
        uint64_t start = timer_get_ticks();
        while (reg_r8(k, REG_CHIPCMD) & CHIPCMD_RESET) {
            if (timer_get_ticks() - start > 100) {
                serial_debug_print("[rtl8168] Reset-Timeout.\n");
                break;
            }
        }

        reg_w8(k, REG_CFG9346, CFG9346_UNLOCK);
        reg_w8(k, REG_CONFIG1, 0x00);   /* aus einem eventuellen Stromsparzustand holen, wie bei rtl8139.c */
        phy_aufwecken(k);

        if (!k->rx_ring) k->rx_ring = (struct rtl8168_desc*)dma_alloc(sizeof(struct rtl8168_desc) * RTL8168_RX_DESKRIPTOREN, 256);
        if (!k->rx_ring) { serial_debug_print("[rtl8168] DMA-Speicher fuer RX-Ring fehlgeschlagen.\n"); reg_w8(k, REG_CFG9346, CFG9346_LOCK); continue; }
        memset(k->rx_ring, 0, sizeof(struct rtl8168_desc) * RTL8168_RX_DESKRIPTOREN);
        for (int r = 0; r < RTL8168_RX_DESKRIPTOREN; r++) {
            if (!k->rx_puffer[r]) k->rx_puffer[r] = (uint8_t*)dma_alloc(RTL8168_PUFFERGROESSE, 8);
            if (!k->rx_puffer[r]) { serial_debug_print("[rtl8168] DMA-Speicher fuer RX-Puffer fehlgeschlagen.\n"); break; }
            k->rx_ring[r].addr = dma_phys(k->rx_puffer[r]);
            uint32_t opts1 = DESC_OWN | RTL8168_PUFFERGROESSE;
            if (r == RTL8168_RX_DESKRIPTOREN - 1) opts1 |= DESC_RING_END;
            k->rx_ring[r].opts1 = opts1;
        }
        k->rx_naechster = 0;

        if (!k->tx_ring) k->tx_ring = (struct rtl8168_desc*)dma_alloc(sizeof(struct rtl8168_desc) * RTL8168_TX_DESKRIPTOREN, 256);
        if (!k->tx_ring) { serial_debug_print("[rtl8168] DMA-Speicher fuer TX-Ring fehlgeschlagen.\n"); reg_w8(k, REG_CFG9346, CFG9346_LOCK); continue; }
        memset(k->tx_ring, 0, sizeof(struct rtl8168_desc) * RTL8168_TX_DESKRIPTOREN);
        for (int t = 0; t < RTL8168_TX_DESKRIPTOREN; t++) {
            if (!k->tx_puffer[t]) k->tx_puffer[t] = (uint8_t*)dma_alloc(RTL8168_PUFFERGROESSE, 8);
            if (!k->tx_puffer[t]) { serial_debug_print("[rtl8168] DMA-Speicher fuer TX-Puffer fehlgeschlagen.\n"); break; }
            if (t == RTL8168_TX_DESKRIPTOREN - 1) k->tx_ring[t].opts1 = DESC_RING_END;   /* OWN=0: frei, wie alle anderen Slots per memset schon sind */
        }
        k->tx_naechster = 0;

        rtl8168_hw_start(k);
        uint64_t rx_phys = dma_phys(k->rx_ring);
        reg_w32(k, REG_RX_DESC_LO, (uint32_t)(rx_phys & 0xFFFFFFFFu));
        reg_w32(k, REG_RX_DESC_HI, 0);

        uint64_t tx_phys = dma_phys(k->tx_ring);
        reg_w32(k, REG_TX_DESC_LO, (uint32_t)(tx_phys & 0xFFFFFFFFu));
        reg_w32(k, REG_TX_DESC_HI, 0);

        reg_w16(k, REG_RXMAXSIZE, RTL8168_PUFFERGROESSE);
        reg_w16(k, REG_CPLUSCMD, 0x0000);   /* keine Hardware-Pruefsummen/-Beschleunigung — wir pruefen/bauen alles selbst in ip.c/tcp.c/udp.c */

        reg_w32(k, REG_RXCONFIG, RXCFG_ACCEPT_BROADCAST | RXCFG_ACCEPT_MULTICAST | RXCFG_ACCEPT_MYPHYS |
                                  RXCFG_DMA_UNLIMITED | RXCFG_FIFO_KEIN_SCHWELLENWERT);
        {   /* Vergleich mit Linux r8169 (Dez 2026): ab RTL8168evl ("evl_up") TxConfig AUTO_FIFO (Bit 7) und MaxTxPacketSize 0x27,
               sonst 0x3F (TxPacketMax bzw. EarlyTxThres "aus"). Beides fehlte bisher. */
            uint32_t x = (reg_r32(k, REG_TXCONFIG) >> 20) & 0x7CF, x8 = x & 0x7C8;
            int evl = x8 == 0x2C8 || x == 0x480 || x == 0x481 || x8 == 0x488 || x == 0x4C0 || x == 0x502 || x == 0x509 || x == 0x541 ||
                      x == 0x54A || x == 0x54B || x == 0x5C8 || x == 0x6C0;
            reg_w32(k, REG_TXCONFIG, TXCFG_IFG_KUERZESTE | TXCFG_DMA_UNLIMITED | (evl ? (1u << 7) : 0));
            reg_w8(k, 0xEC, evl ? 0x27 : 0x3F);
        }

        reg_w8(k, REG_CFG9346, CFG9346_LOCK);

        /* RX-Sperre loesen (Nov 2026): Linux (r8169, rtl8169_cleanup) setzt ab RTL8168g (XID >= 0x4C0) beim Herunterfahren
           MISC.RXDV_GATED_EN (0xF0 Bit 19); ein Reset loest sie nicht -> nach einem Neustart aus Linux kein Empfang.
           Wie rtl_disable_rxdvgate. */
        if (((reg_r32(k, REG_TXCONFIG) >> 20) & 0xFCF) >= 0x4C0) {
            uint32_t m = reg_r32(k, 0xF0);
            if (m & (1u << 19)) { serial_debug_print("[rtl8168] RX-Sperre (RXDV gated) vom vorherigen System aktiv, wird geloest.\n"); reg_w32(k, 0xF0, m & ~(1u << 19)); }
        }
        reg_w8(k, REG_CHIPCMD, CHIPCMD_RX_EN | CHIPCMD_TX_EN);
        reg_w16(k, REG_INTRMASK, 0x0000);   /* wir pollen, keine physische Interrupt-Leitung bedient */

        uint8_t mac[6];
        for (int m = 0; m < 6; m++) mac[m] = reg_r8(k, REG_MAC0 + (uint32_t)m);

        char name[16];
        name[0] = 'e'; name[1] = 't'; name[2] = 'h'; name[3] = (char)('0' + g_karten_anzahl); name[4] = 0;

        if (g_s3_modus) { g_karten_anzahl++; gefunden++; continue; }
        struct netdev* nd = netdev_registrieren(name, mac);
        if (!nd) break;
        nd->send = rtl8168_send;
        nd->poll = rtl8168_poll;
        nd->neu_starten = rtl8168_neu_starten;
        nd->priv = k;

        serial_debug_print("[rtl8168] Karte initialisiert (Basisbetrieb, siehe RTL8125_REAL_HARDWARE.md, gleiche Annahmen).\n");
        g_karten_anzahl++;
        gefunden++;
    }
    return gefunden;
}

void rtl8168_s3_wecken(void) {
    int vorher = g_karten_anzahl;
    g_karten_anzahl = 0; g_s3_modus = 1;
    rtl8168_init();
    g_s3_modus = 0; g_karten_anzahl = vorher;
}
