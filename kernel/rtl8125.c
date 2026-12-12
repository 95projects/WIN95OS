#include "rtl8125.h"
#include "pci.h"
#include "dma.h"
#include "vmm.h"
#include "netdev.h"
#include "timer.h"
#include "io.h"
#include "serial.h"
#include "string.h"

#define RTL_VENDOR_ID 0x10EC
#define RTL8125_DEVICE_ID 0x8125   /* deckt die gesamte 8125A/B/BP/CP/D-Familie ab —
                                     * PCI-Geraete-ID ist identisch, die genaue
                                     * Revision zeigt sich erst in einem Register
                                     * (siehe RTL8125_REAL_HARDWARE.md); wir
                                     * unterscheiden bewusst nicht danach. */
/* Nov 2026: dieselbe Registerbelegung (Sende-Doorbell 0x90, IntrMask 0x38, 16-Byte-Deskriptoren) haben auch
 * die Killer E3000 (= RTL8125, eigene ID), der RTL8126 (5GbE) und der RTL8127 (10GbE) - Linux r8169 faehrt sie
 * mit demselben Grundablauf (rtl_hw_start_8125_common). Firmware ist bei Linux auch dort nur ein PHY-Feinschliff. */
const char* rtl8125_chip_name(void);
static int geraet_passt(uint16_t id) { return id == 0x8125 || id == 0x3000 || id == 0x8126 || id == 0x8127; }
static uint16_t g_geraet_id = 0;     /* der ersten Karte, fuer Anzeige/Treiberliste */
static uint32_t g_xid = 0;           /* Chip-Kennung aus TxConfig (Bits 30:20), wie r8169 */

/* Nur die ueber die GESAMTE RTL8168/8169/8125-Familie geteilte
 * Basis-Registermenge (enum "rtl_registers" im Linux-Treiber) —
 * siehe rtl8125.h fuer die Begruendung. Namen an das Projekt
 * angepasst, Offsets 1:1 aus dem GPL-Treiber uebernommen (Zahlen
 * sind Fakten, keine schuetzbare Ausdrucksform). */
#define REG_MAC0      0x00   /* MAC-Adresse, 6 Byte, direkt lesbar */
#define REG_MAR0      0x08   /* Multicast-Filter, 8 Byte */
#define REG_TX_DESC_LO 0x20
#define REG_TX_DESC_HI 0x24
#define REG_CHIPCMD   0x37
#define REG_TXPOLL_8125 0x90   /* RTL8125: Sende-Doorbell (16 Bit, Bit 0) — das alte 0x38 ist hier IntrMask! */
#define REG_INTRMASK_8125 0x38
#define REG_PHYSTATUS 0x6C
#define REG_PMCH      0x6F
#define REG_TXPOLL    0x38   /* Basis-/Legacy-TxPoll — bewusst NICHT das 8125-
                              * spezifische TxPoll_8125 (0x90), siehe rtl8125.h */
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
#define RXCFG_FETCH_8125    (8u << 27)   /* RX_FETCH_DFLT_8125 im Linux-Treiber */
#define RXCFG_FIFO_KEIN_SCHWELLENWERT (7u << 13)   /* wartet auf das komplette Paket vor dem DMA-Transfer — einfachste, sicherste Option */

#define TXCFG_IFG_KUERZESTE (3u << 24)
#define TXCFG_DMA_UNLIMITED (7u << 8)

/* Deskriptor-Layout (16 Byte): opts1(4)+opts2(4)+addr(8) — ANDERS
 * herum als beim e1000-Treiber (dort Adresse zuerst)! Bit-Bedeutung
 * in opts1 aus dem Linux-Treiber (enum rtl_desc_bit) plus
 * unabhaengig gegengeprueft mit der OSDev-Wiki-Beschreibung von
 * RTL8169 (dieselben Bitwerte fuer DescOwn/RingEnd dort bestaetigt —
 * das ist der Teil, dem wir am meisten trauen). */
struct rtl8125_desc {
    uint32_t opts1;
    uint32_t opts2;
    uint64_t addr;
} __attribute__((packed));

#define DESC_OWN       (1u << 31)   /* 1 = Deskriptor gehoert der NIC (TX: noch nicht gesendet: RX: noch nicht gefuellt/wird gerade gefuellt) */
#define DESC_RING_END  (1u << 30)   /* EOR — permanent auf dem letzten physischen Slot des Rings gesetzt, nie wieder angefasst */
#define DESC_FIRST_FRAG (1u << 29)
#define DESC_LAST_FRAG  (1u << 28)
#define DESC_LEN_MASK   0x3FFFu     /* untere 16 Bit: Puffer-/Rahmenlaenge */

#define RTL8125_RX_DESKRIPTOREN 1024  /* Nov 2026: war 256 - bei vielen parallelen Downloads (Steam) und Pausen beim Abholen lief er voll, Rahmen gingen verloren ("Luecken"). Der Ring darf bei dieser Familie bis 1024 Eintraege haben. Davor war 32: bei Polling (Seitenaufbau/JS pollt nicht) laeuft ein 32er-Ring in Sekundenbruchteilen voll; Linux: 256 */
#define RTL8125_TX_DESKRIPTOREN 32
#define RTL8125_PUFFERGROESSE 1600

struct rtl8125_karte {
    uint8_t* mmio_basis;

    struct rtl8125_desc* rx_ring;
    uint8_t* rx_puffer[RTL8125_RX_DESKRIPTOREN];
    uint16_t rx_naechster;

    struct rtl8125_desc* tx_ring;
    uint8_t* tx_puffer[RTL8125_TX_DESKRIPTOREN];
    uint16_t tx_naechster;
};

static struct rtl8125_karte g_karten[NETDEV_MAX_KARTEN];
/* Diagnose (Netzwerk -> Details): PCI vor/nach pci_geraet_aufwecken(), Staus des Senderings, verworfene Rahmen */
static uint16_t g_pci_diag[6] = { 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF };
static uint32_t g_tx_haengt = 0, g_tx_haengt_folge = 0, g_rx_unplausibel = 0;
/* Zustand beim ersten Stau (Netzwerk -> Details): Kommando, Doorbell, IntrStatus (TDU/TER), Deskriptor, Slot, Rettung durch erneutes Anstossen */
static uint32_t g_stau_ist = 0, g_stau_opts1 = 0, g_stau_slot = 0, g_stau_rettung = 0; static uint8_t g_stau_cmd = 0; static uint16_t g_stau_poll = 0; static int g_stau_da = 0;
static struct netdev* g_nd0 = 0;
static int g_karten_anzahl = 0;
static uint32_t g_rx_uni = 0, g_rx_bc = 0, g_rx_mc = 0, g_rx_fremd = 0;   /* Diagnose: Ziel-MAC der empfangenen Rahmen */
static int g_link_ms = -1;   /* Wartezeit bis Link beim Start (ms), Diagnose */
static int g_s3_modus = 0;   /* 1 = init laeuft als Wiederherstellung nach dem Ruhezustand */

static void reg_w32(struct rtl8125_karte* k, uint32_t offset, uint32_t wert) {
    *(volatile uint32_t*)(k->mmio_basis + offset) = wert;
}
static void reg_w16(struct rtl8125_karte* k, uint32_t offset, uint16_t wert) {
    *(volatile uint16_t*)(k->mmio_basis + offset) = wert;
}
static uint8_t reg_r8(struct rtl8125_karte* k, uint32_t offset) {
    return *(volatile uint8_t*)(k->mmio_basis + offset);
}
static void reg_w8(struct rtl8125_karte* k, uint32_t offset, uint8_t wert) {
    *(volatile uint8_t*)(k->mmio_basis + offset) = wert;
}
static uint32_t reg_r32(struct rtl8125_karte* k, uint32_t offset) {
    return *(volatile uint32_t*)(k->mmio_basis + offset);
}

/* PHY-Zugriff ueber das OCP-Fenster (GPHY_OCP 0xB8), wie r8169 (r8168_phy_ocp_read/_write): Standard-PHY-Register n liegen
   bei OCP 0xA400 + 2n. Bit 31 = Auftrag laeuft (Schreiben) bzw. Daten bereit (Lesen). */
#define REG_GPHY_OCP 0xB8
static void warte_us(int n) { for (int i = 0; i < n; i++) io_wait(); }   /* io_wait ~1 us */
static int phy_ocp_lesen(struct rtl8125_karte* k, uint32_t ocp, uint16_t* wert) {
    reg_w32(k, REG_GPHY_OCP, ocp << 15);
    for (int i = 0; i < 100; i++) { uint32_t v = reg_r32(k, REG_GPHY_OCP); if (v & 0x80000000u) { *wert = (uint16_t)v; return 1; } warte_us(25); }
    return 0;
}
static int phy_ocp_schreiben(struct rtl8125_karte* k, uint32_t ocp, uint16_t wert) {
    reg_w32(k, REG_GPHY_OCP, 0x80000000u | (ocp << 15) | wert);
    for (int i = 0; i < 100; i++) { if (!(reg_r32(k, REG_GPHY_OCP) & 0x80000000u)) return 1; warte_us(25); }
    return 0;
}
/* PHY aufwecken (Nov 2026): Linux (r8169) schaltet beim Herunterfahren/Neustart den PHY ab (BMCR Power-Down); ohne Strom-
   unterbrechung bleibt er aus -> kein Link. Wie rtl_pll_power_up + genphy_resume: Power-Down/Isolate aus, Autoneg neu. */
static uint16_t g_bmcr_vorher = 0xFFFF;
/* Zustand, den das vorherige System hinterlassen hat (Netzwerk -> Details): RX-Sperre, PMCH, PHY */
static uint32_t g_misc_vorher = 0xFFFFFFFFu;
static uint8_t g_pmch_vorher = 0xFF;
static uint16_t g_bmcr_nachher = 0xFFFF;
static void phy_aufwecken(struct rtl8125_karte* k) {
    uint16_t bmcr;
    if (!phy_ocp_lesen(k, 0xA400, &bmcr)) { serial_debug_print("[rtl8125] PHY nicht lesbar (OCP).\n"); return; }
    g_bmcr_vorher = bmcr;
    uint16_t neu = (uint16_t)((bmcr & ~((1u << 11) | (1u << 10))) | (1u << 12) | (1u << 9));
    if (bmcr & (1u << 11)) serial_debug_print("[rtl8125] PHY war abgeschaltet (Power-Down), wird eingeschaltet.\n");
    phy_ocp_schreiben(k, 0xA400, neu);
    warte_us(20000);   /* wie rtlgen_resume: 20 ms nach dem Einschalten */
    if (!phy_ocp_lesen(k, 0xA400, &g_bmcr_nachher)) g_bmcr_nachher = 0xFFFF;
}

/* RX-Sperre loesen (Nov 2026): Linux (r8169, rtl8169_cleanup) setzt beim Herunterfahren MISC.RXDV_GATED_EN (Bit 19),
   damit waehrend des Abschaltens nichts mehr in den Speicher geschrieben wird. Erst der Linux-Treiber selbst loest sie beim
   naechsten Start (rtl_disable_rxdvgate); ein Reset der Karte nicht, nur Strom weg. Folge ohne das hier: Senden geht,
   Empfangen nicht -> keine DHCP-Antwort nach einem Neustart aus Linux. */
#define REG_MISC 0xF0
#define MISC_RXDV_GATED (1u << 19)
static void rx_sperre_loesen(struct rtl8125_karte* k) {
    uint32_t m = reg_r32(k, REG_MISC);
    if (!g_s3_modus) g_misc_vorher = m;
    if (m & MISC_RXDV_GATED) {
        serial_debug_print("[rtl8125] RX-Sperre (RXDV gated) vom vorherigen System aktiv, wird geloest.\n");
        reg_w32(k, REG_MISC, m & ~MISC_RXDV_GATED);
    }
}

/* Chip-Einstellungen der RTL8125A/B (Dez 2026, Vergleich mit dem Linux-Treiber r8169, rtl_hw_start_8125*): der Chip hat nach dem
   Reset Voreinstellungen, die fuer den Betrieb mit dem Treiber geaendert werden (u.a. "neues Sendedeskriptor-Format" aus,
   Ringpuffer/Warteschlangen-Steuerung, interne MAC-Register ueber das OCP-Fenster 0xB0). Eigene Umsetzung der dort belegten
   Registerfolge; ohne sie blieben Sendedeskriptoren belegt (Stau) und Antworten fehlten. */
#define REG_OCPDR 0xB0
static void mac_ocp_w(struct rtl8125_karte* k, uint32_t reg, uint16_t wert) { reg_w32(k, REG_OCPDR, 0x80000000u | (reg << 15) | wert); }
static uint16_t mac_ocp_r(struct rtl8125_karte* k, uint32_t reg) { reg_w32(k, REG_OCPDR, reg << 15); return (uint16_t)reg_r32(k, REG_OCPDR); }
static void mac_ocp_m(struct rtl8125_karte* k, uint32_t reg, uint16_t maske, uint16_t setzen) { mac_ocp_w(k, reg, (uint16_t)((mac_ocp_r(k, reg) & ~maske) | setzen)); }
#define REG_EPHYAR 0x80
static uint16_t ephy_r(struct rtl8125_karte* k, int reg) {
    reg_w32(k, REG_EPHYAR, (uint32_t)(reg & 0x1F) << 16);
    for (int i = 0; i < 100; i++) { uint32_t v = reg_r32(k, REG_EPHYAR); if (v & 0x80000000u) return (uint16_t)v; warte_us(10); }
    return 0xFFFF;
}
static void ephy_w(struct rtl8125_karte* k, int reg, uint16_t wert) {
    reg_w32(k, REG_EPHYAR, 0x80000000u | wert | ((uint32_t)(reg & 0x1F) << 16));
    for (int i = 0; i < 100; i++) { if (!(reg_r32(k, REG_EPHYAR) & 0x80000000u)) break; warte_us(10); }
    warte_us(10);
}
static int g_hwstart_angewandt = 0;
static void rtl8125_hw_start(struct rtl8125_karte* k) {
    int b = g_xid == 0x641, a = g_xid == 0x609;
    if (!a && !b) return;   /* andere Chips (8125BP/D): Folge nicht belegt, Verhalten wie bisher */
    reg_w8(k, 0x34, 0x00);                                   /* INT_CFG0_8125 */
    if (b) {   /* EPHY-Tabelle 8125B */
        static const uint16_t t[6][3] = { {0x0b,0xffff,0xa908}, {0x1e,0xffff,0x20eb}, {0x4b,0xffff,0xa908}, {0x5e,0xffff,0x20eb}, {0x22,0x0030,0x0020}, {0x62,0x0030,0x0020} };
        for (int i = 0; i < 6; i++) ephy_w(k, t[i][0], (uint16_t)((ephy_r(k, t[i][0]) & ~t[i][1]) | t[i][2]));
    } else {   /* 8125A (Revision 2) */
        static const uint16_t t[12][3] = { {0x04,0xffff,0xd000}, {0x0a,0xffff,0x8653}, {0x23,0xffff,0xab66}, {0x20,0xffff,0x9455}, {0x21,0xffff,0x99ff}, {0x29,0xffff,0xfe04},
                                           {0x44,0xffff,0xd000}, {0x4a,0xffff,0x8653}, {0x63,0xffff,0xab66}, {0x60,0xffff,0x9455}, {0x61,0xffff,0x99ff}, {0x69,0xffff,0xfe04} };
        for (int i = 0; i < 12; i++) ephy_w(k, t[i][0], (uint16_t)((ephy_r(k, t[i][0]) & ~t[i][1]) | t[i][2]));
    }
    reg_w8(k, 0x54, (uint8_t)(reg_r8(k, 0x54) & ~0x02));    /* Config3: Rdy_to_L23 aus */
    reg_w16(k, 0x382, 0x221b);
    reg_w32(k, 0x4500, 0);                                   /* RSS_CTRL_8125 */
    reg_w16(k, 0x4800, 0);                                   /* Q_NUM_CTRL_8125 */
    mac_ocp_m(k, 0xd40a, 0x0010, 0x0000);                    /* UPS aus */
    reg_w8(k, REG_CONFIG1, (uint8_t)(reg_r8(k, REG_CONFIG1) & ~0x10));
    mac_ocp_w(k, 0xc140, 0xffff); mac_ocp_w(k, 0xc142, 0xffff);
    mac_ocp_m(k, 0xd3e2, 0x0fff, 0x03a9); mac_ocp_m(k, 0xd3e4, 0x00ff, 0x0000); mac_ocp_m(k, 0xe860, 0x0000, 0x0080);
    mac_ocp_m(k, 0xeb58, 0x0001, 0x0000);                    /* neues Sendedeskriptor-Format AUS (wir nutzen das alte, 16 Byte) */
    mac_ocp_m(k, 0xe614, 0x0700, b ? 0x0200 : 0x0300);
    mac_ocp_m(k, 0xe63e, 0x0c30, b ? 0x0000 : 0x0020);
    mac_ocp_m(k, 0xc0b4, 0x0000, 0x000c); mac_ocp_m(k, 0xeb6a, 0x00ff, 0x0033); mac_ocp_m(k, 0xeb50, 0x03e0, 0x0040);
    mac_ocp_m(k, 0xe056, 0x00f0, 0x0000); mac_ocp_m(k, 0xe040, 0x1000, 0x0000); mac_ocp_m(k, 0xea1c, 0x0003, 0x0001);
    mac_ocp_m(k, 0xea1c, 0x0004, 0x0000); mac_ocp_m(k, 0xe0c0, 0x4f0f, 0x4403); mac_ocp_m(k, 0xe052, 0x0080, 0x0068); mac_ocp_m(k, 0xd430, 0x0fff, 0x047f);
    mac_ocp_m(k, 0xea1c, 0x0004, 0x0000);
    mac_ocp_m(k, 0xeb54, 0x0000, 0x0001); warte_us(1); mac_ocp_m(k, 0xeb54, 0x0001, 0x0000);
    reg_w16(k, 0x1880, (uint16_t)((uint16_t)reg_r32(k, 0x1880) & ~0x0030));
    mac_ocp_w(k, 0xe098, 0xc302);
    for (int i = 0; i < 1000 && (mac_ocp_r(k, 0xe00e) & (1u << 13)); i++) warte_us(10);
    g_hwstart_angewandt = 1;
}

/* Gleiches Muster wie ahci.c/nvme.c/xhci.c/e1000.c. */
static void mmio_bereich_mappen(uint64_t phys_basis, uint64_t groesse) {
    uint64_t start = phys_basis & ~0xFFFULL;
    uint64_t ende = (phys_basis + groesse + 0xFFF) & ~0xFFFULL;
    for (uint64_t addr = start; addr < ende; addr += 0x1000ULL) {
        vmm_map_page(addr, addr, PTE_PRESENT | PTE_WRITABLE | PTE_NOCACHE | PTE_WRITETHROUGH);
    }
}

static int rtl8125_send(struct netdev* dev, const void* data, uint16_t len) {
    struct rtl8125_karte* k = (struct rtl8125_karte*)dev->priv;
    if (len > RTL8125_PUFFERGROESSE) {
        serial_debug_print("[rtl8125] Rahmen groesser als Sendepuffer, verworfen.\n");
        return 0;
    }

    uint16_t slot = k->tx_naechster;
    struct rtl8125_desc* d = &k->tx_ring[slot];

    /* DESC_OWN muss 0 sein (Deskriptor frei) — sonst haengt vom
     * letzten Sendevorgang noch etwas an. Gleiches Timeout-Muster
     * wie rtl8139.c/e1000.c. */
    /* Frueher 500 ms Busy-Wait JE RAHMEN unter gehaltener Kernel-Sperre: hing der Sender, stand die Oberflaeche bei jedem
     * Rahmen eine halbe Sekunde still ("friert ein"). Jetzt 20 ms; danach wird der Rahmen verworfen (TCP/DNS wiederholen), das
     * Ereignis gezaehlt, und nach vier Staus in Folge wird ein Kartenneustart angefordert (laeuft ausserhalb der Empfangsschleife,
     * hoechstens alle 30 s, immer in "Details >>" gemeldet). */
    uint64_t start = timer_get_ticks();
    uint64_t letzter_stoss = start; int gestossen = 0;
    while (d->opts1 & DESC_OWN) {
        if (timer_get_ticks() != letzter_stoss) { letzter_stoss = timer_get_ticks(); gestossen++; reg_w16(k, REG_TXPOLL_8125, 1); }   /* Doorbell erneut (ging sie verloren, laeuft der Ring weiter) */
        if (timer_get_ticks() - start > 2) {
            g_tx_haengt++;
            if (!g_stau_da) { g_stau_da = 1; g_stau_cmd = reg_r8(k, REG_CHIPCMD); g_stau_poll = (uint16_t)reg_r32(k, REG_TXPOLL_8125); g_stau_ist = reg_r32(k, REG_INTRMASK); g_stau_opts1 = d->opts1; g_stau_slot = slot; }
            if (++g_tx_haengt_folge >= 4) dev->neustart_offen = 1;
            if (g_tx_haengt <= 3) serial_debug_print("[rtl8125] TX-Deskriptor blieb belegt, Rahmen verworfen.\n");
            return 0;
        }
    }
    if (gestossen) g_stau_rettung++;   /* Slot wurde nach erneutem Anstossen doch noch frei */
    g_tx_haengt_folge = 0;

    memcpy(k->tx_puffer[slot], data, len);
    d->addr = dma_phys(k->tx_puffer[slot]);
    d->opts2 = 0;

    uint32_t neue_opts1 = DESC_OWN | DESC_FIRST_FRAG | DESC_LAST_FRAG | ((uint32_t)len & DESC_LEN_MASK);
    if (slot == RTL8125_TX_DESKRIPTOREN - 1) neue_opts1 |= DESC_RING_END;
    __asm__ volatile("" ::: "memory");
    d->opts1 = neue_opts1;

    k->tx_naechster = (uint16_t)((slot + 1) % RTL8125_TX_DESKRIPTOREN);

    __asm__ volatile("" ::: "memory");
    reg_w16(k, REG_TXPOLL_8125, 1);
    return 1;
}

static void rtl8125_poll(struct netdev* dev) {
    struct rtl8125_karte* k = (struct rtl8125_karte*)dev->priv;
    uint32_t abgeholt = 0;
    dev->rx_ring_groesse = RTL8125_RX_DESKRIPTOREN;

    while (1) {   /* ganzer Ring war gefuellt: die Karte hat verworfen */
        struct rtl8125_desc* d = &k->rx_ring[k->rx_naechster];
        if (d->opts1 & DESC_OWN) break;   /* noch bei der NIC — nichts Neues */
        if (++abgeholt == RTL8125_RX_DESKRIPTOREN) dev->rx_ring_voll++;   /* ganzer Ring war gefuellt: die Karte hat verworfen */

        uint32_t laenge = d->opts1 & DESC_LEN_MASK;
        if ((d->opts1 & DESC_FIRST_FRAG) && (d->opts1 & DESC_LAST_FRAG) && laenge >= 4 && laenge <= RTL8125_PUFFERGROESSE) {
            /* -4: Ethernet-CRC ist laut Familienkonvention (wie bei
             * RTL8139) mit in der gemeldeten Laenge enthalten — hier
             * NICHT unabhaengig bestaetigt, siehe RTL8125_REAL_HARDWARE.md. */
            { const uint8_t* z = k->rx_puffer[k->rx_naechster]; int bc = 1, wir = 1;
              for (int q = 0; q < 6; q++) { if (z[q] != 0xFF) bc = 0; if (z[q] != dev->mac[q]) wir = 0; }
              if (wir) g_rx_uni++; else if (bc) g_rx_bc++; else if (z[0] & 1) g_rx_mc++; else g_rx_fremd++; }
            netdev_empfangen(dev, k->rx_puffer[k->rx_naechster], (uint16_t)(laenge - 4));
        } else {
            if (++g_rx_unplausibel <= 3) serial_debug_print("[rtl8125] Unplausibler oder fragmentierter Rahmen, uebersprungen (weitere nur gezaehlt).\n");
        }

        uint32_t neue_opts1 = DESC_OWN | RTL8125_PUFFERGROESSE;
        if (k->rx_naechster == RTL8125_RX_DESKRIPTOREN - 1) neue_opts1 |= DESC_RING_END;
        d->opts1 = neue_opts1;

        k->rx_naechster = (uint16_t)((k->rx_naechster + 1) % RTL8125_RX_DESKRIPTOREN);
    }
}

/* Neustart durch die Netzdiagnose (eth.c): derselbe Weg wie nach dem Ruhezustand. */
static void rtl8125_neu_starten(struct netdev* d) { (void)d; rtl8125_s3_wecken(); }

int rtl8125_init(void) {
    int gefunden = 0;
    int i = 0;
    while (1) {
        struct pci_device* dev = 0;
        for (; i < pci_geraete_anzahl(); i++) {
            struct pci_device* kandidat = pci_geraet_get(i);
            if (kandidat->vendor_id == RTL_VENDOR_ID && geraet_passt(kandidat->device_id)) {
                dev = kandidat; pci_beanspruchen(kandidat);
                break;
            }
        }
        if (!dev) break;
        i++;

        if (g_karten_anzahl >= NETDEV_MAX_KARTEN) {
            serial_debug_print("[rtl8125] Maximale Kartenzahl erreicht, weitere RTL8125 ignoriert.\n");
            break;
        }

        /* Welche BAR die MMIO-Registerbank ist, steht uns nicht aus
         * einer Spezifikation zur Verfuegung (siehe rtl8125.h) —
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
            serial_debug_print("[rtl8125] Keine MMIO-BAR gefunden, Karte uebersprungen.\n");
            continue;
        }

        /* Wie Linux (r8169: pci_disable_link_state(L1), "ASPM L1 ... random device stop working"): ASPM L0s/L1 und Clock-PM der
         * Karte abschalten, D0 sicherstellen. Bisher unberuehrt: es galt, was das BIOS eingestellt hatte. */
        { uint16_t t[6]; pci_geraet_aufwecken(dev, g_s3_modus ? t : g_pci_diag); }
        pci_bus_mastering_aktivieren(dev);

        struct rtl8125_karte* k = &g_karten[g_karten_anzahl];
        if (!g_s3_modus) memset(k, 0, sizeof(*k));
        k->mmio_basis = (uint8_t*)(uintptr_t)mmio_phys;
        mmio_bereich_mappen(mmio_phys, 0x2000);

        if (!g_s3_modus && g_karten_anzahl == 0) { g_geraet_id = dev->device_id; g_xid = (reg_r32(k, REG_TXCONFIG) >> 20) & 0xFCF; }
        if (!g_s3_modus) g_pmch_vorher = reg_r8(k, REG_PMCH);
        reg_w8(k, REG_PMCH, reg_r8(k, REG_PMCH) | 0xC0);   /* PHY/PLL nicht abschalten (wie r8169 rtl_pll_power_up fuer 8125: 0xC0) */
        reg_w8(k, REG_CHIPCMD, CHIPCMD_RESET);
        uint64_t start = timer_get_ticks();
        while (reg_r8(k, REG_CHIPCMD) & CHIPCMD_RESET) {
            if (timer_get_ticks() - start > 100) {
                serial_debug_print("[rtl8125] Reset-Timeout.\n");
                break;
            }
        }

        reg_w8(k, REG_CFG9346, CFG9346_UNLOCK);
        reg_w8(k, REG_CONFIG1, 0x00);   /* aus einem eventuellen Stromsparzustand holen, wie bei rtl8139.c */
        phy_aufwecken(k);

        if (!k->rx_ring) k->rx_ring = (struct rtl8125_desc*)dma_alloc(sizeof(struct rtl8125_desc) * RTL8125_RX_DESKRIPTOREN, 256);
        if (!k->rx_ring) { serial_debug_print("[rtl8125] DMA-Speicher fuer RX-Ring fehlgeschlagen.\n"); reg_w8(k, REG_CFG9346, CFG9346_LOCK); continue; }
        memset(k->rx_ring, 0, sizeof(struct rtl8125_desc) * RTL8125_RX_DESKRIPTOREN);
        for (int r = 0; r < RTL8125_RX_DESKRIPTOREN; r++) {
            if (!k->rx_puffer[r]) k->rx_puffer[r] = (uint8_t*)dma_alloc(RTL8125_PUFFERGROESSE, 8);
            if (!k->rx_puffer[r]) { serial_debug_print("[rtl8125] DMA-Speicher fuer RX-Puffer fehlgeschlagen.\n"); break; }
            k->rx_ring[r].addr = dma_phys(k->rx_puffer[r]);
            uint32_t opts1 = DESC_OWN | RTL8125_PUFFERGROESSE;
            if (r == RTL8125_RX_DESKRIPTOREN - 1) opts1 |= DESC_RING_END;
            k->rx_ring[r].opts1 = opts1;
        }
        k->rx_naechster = 0;

        if (!k->tx_ring) k->tx_ring = (struct rtl8125_desc*)dma_alloc(sizeof(struct rtl8125_desc) * RTL8125_TX_DESKRIPTOREN, 256);
        if (!k->tx_ring) { serial_debug_print("[rtl8125] DMA-Speicher fuer TX-Ring fehlgeschlagen.\n"); reg_w8(k, REG_CFG9346, CFG9346_LOCK); continue; }
        memset(k->tx_ring, 0, sizeof(struct rtl8125_desc) * RTL8125_TX_DESKRIPTOREN);
        for (int t = 0; t < RTL8125_TX_DESKRIPTOREN; t++) {
            if (!k->tx_puffer[t]) k->tx_puffer[t] = (uint8_t*)dma_alloc(RTL8125_PUFFERGROESSE, 8);
            if (!k->tx_puffer[t]) { serial_debug_print("[rtl8125] DMA-Speicher fuer TX-Puffer fehlgeschlagen.\n"); break; }
            if (t == RTL8125_TX_DESKRIPTOREN - 1) k->tx_ring[t].opts1 = DESC_RING_END;   /* OWN=0: frei, wie alle anderen Slots per memset schon sind */
        }
        k->tx_naechster = 0;

        rtl8125_hw_start(k);
        uint64_t rx_phys = dma_phys(k->rx_ring);
        reg_w32(k, REG_RX_DESC_LO, (uint32_t)(rx_phys & 0xFFFFFFFFu));
        reg_w32(k, REG_RX_DESC_HI, 0);

        uint64_t tx_phys = dma_phys(k->tx_ring);
        reg_w32(k, REG_TX_DESC_LO, (uint32_t)(tx_phys & 0xFFFFFFFFu));
        reg_w32(k, REG_TX_DESC_HI, 0);

        reg_w16(k, REG_RXMAXSIZE, RTL8125_PUFFERGROESSE);
        reg_w16(k, REG_CPLUSCMD, 0x0000);   /* keine Hardware-Pruefsummen/-Beschleunigung — wir pruefen/bauen alles selbst in ip.c/tcp.c/udp.c */

        /* Wie Linux (rtl_rar_set / rtl_set_rx_mode): die eigene MAC-Adresse ausdruecklich in die Adressfilter schreiben und den
         * Multicast-Hashfilter oeffnen, statt sich auf den Stand nach dem Reset zu verlassen. */
        { uint32_t lo = 0, hi = 0; for (int m = 0; m < 4; m++) lo |= (uint32_t)reg_r8(k, REG_MAC0 + (uint32_t)m) << (8 * m);
          for (int m = 4; m < 6; m++) hi |= (uint32_t)reg_r8(k, REG_MAC0 + (uint32_t)m) << (8 * (m - 4));
          reg_w32(k, REG_MAC0, lo); reg_w32(k, REG_MAC0 + 4, hi);
          reg_w32(k, 0x08, 0xFFFFFFFFu); reg_w32(k, 0x0C, 0xFFFFFFFFu); }
        reg_w32(k, REG_RXCONFIG, RXCFG_ACCEPT_BROADCAST | RXCFG_ACCEPT_MULTICAST | RXCFG_ACCEPT_MYPHYS |
                                  RXCFG_DMA_UNLIMITED | RXCFG_FETCH_8125 | (g_xid == 0x641 ? (1u << 11) : 0));   /* RX_PAUSE_SLOT_ON ab 8125B wie Linux */
        reg_w32(k, REG_TXCONFIG, TXCFG_IFG_KUERZESTE | TXCFG_DMA_UNLIMITED);

        reg_w8(k, REG_CFG9346, CFG9346_LOCK);

        /* Beim ersten Start hat der PHY eben erst aufgeweckt (Autoneg bis 2,5 Gbit/s dauert Sekunden). Wurden RX/TX schon waehrend
         * der Aushandlung eingeschaltet, blieben Sendeeintraege belegt (Stau) und Antworten fehlten, bis die Netzdiagnose die Karte
         * neu startete. Darum erst auf Link warten (hoechstens 5 s, ohne Kabel bleibt es dabei); beim Neustart steht der Link schon. */
        if (!g_s3_modus) {
            int ms = 0;
            while (!(reg_r8(k, REG_PHYSTATUS) & 0x02) && ms < 5000) { warte_us(10000); ms += 10; }
            if (reg_r8(k, REG_PHYSTATUS) & 0x02) { warte_us(100000); ms += 100; }   /* Link stabil werden lassen */
            g_link_ms = ms;
        }
        rx_sperre_loesen(k);   /* wie Linux rtl_disable_rxdvgate vor dem Einschalten von RX/TX */
        reg_w8(k, REG_CHIPCMD, CHIPCMD_RX_EN | CHIPCMD_TX_EN);
        reg_w32(k, REG_INTRMASK_8125, 0);   /* 8125: IntrMask liegt bei 0x38 (32 Bit) */
        reg_w32(k, REG_INTRMASK, 0xFFFFFFFFu);   /* IntrStatus_8125 (0x3C) loeschen */   /* wir pollen, keine physische Interrupt-Leitung bedient */

        uint8_t mac[6];
        for (int m = 0; m < 6; m++) mac[m] = reg_r8(k, REG_MAC0 + (uint32_t)m);

        char name[16];
        name[0] = 'e'; name[1] = 't'; name[2] = 'h'; name[3] = (char)('0' + g_karten_anzahl); name[4] = 0;

        if (g_s3_modus) { g_karten_anzahl++; gefunden++; continue; }
        struct netdev* nd = netdev_registrieren(name, mac);
        if (!nd) break;
        nd->send = rtl8125_send;
        nd->poll = rtl8125_poll;
        nd->neu_starten = rtl8125_neu_starten;
        nd->priv = k;
        if (!g_nd0) g_nd0 = nd;

        {
            uint8_t ps = reg_r8(k, REG_PHYSTATUS);
            serial_debug_print((ps & 0x02) ? "[rtl8125] Link: OK\n" : "[rtl8125] Link: KEIN Link (Kabel/Gegenstelle?)\n");
        }
        serial_debug_print("[rtl8125] Chip: "); serial_debug_print(rtl8125_chip_name()); serial_debug_print("\n");
        serial_debug_print("[rtl8125] Karte initialisiert (Basisbetrieb, siehe RTL8125_REAL_HARDWARE.md).\n");
        g_karten_anzahl++;
        gefunden++;
    }
    return gefunden;
}

void rtl8125_s3_wecken(void) {
    int vorher = g_karten_anzahl;
    g_karten_anzahl = 0; g_s3_modus = 1;
    rtl8125_init();
    g_s3_modus = 0; g_karten_anzahl = vorher;
}

/* ---- Diagnose (Netzwerk-Dialog, "Details >>") ----------------------- */
static int hx(char* b, int p, uint32_t v, int stellen, int max) {
    static const char h[] = "0123456789ABCDEF";
    for (int i = stellen - 1; i >= 0 && p < max - 1; i--) b[p++] = h[(v >> (i * 4)) & 0xF];
    b[p] = 0; return p;
}
static int tx_(char* b, int p, const char* t, int max) { while (*t && p < max - 1) b[p++] = *t++; b[p] = 0; return p; }
static int dz(char* b, int p, uint32_t v, int max) {
    char t[12];
    int n = 0;
    if (!v) t[n++] = '0';
    while (v && n < 11) {
        t[n++] = (char)('0' + v % 10);
        v /= 10;
    }
    while (n && p < max - 1) b[p++] = t[--n];
    b[p] = 0;
    return p;
}
int rtl8125_diagnose_zeile(int n, char* buf, int max) {
    if (g_karten_anzahl == 0 || n < 0 || n > 7) return 0;
    struct rtl8125_karte* k = &g_karten[0];
    int p = 0; buf[0] = 0;
    switch (n) {
    case 0:   /* Kommando vor>nach, Link-Control (Bits 0/1 = ASPM) vor>nach */
        p = tx_(buf, p, rtl8125_chip_name(), max); p = tx_(buf, p, " XID ", max); p = hx(buf, p, g_xid, 3, max);
        p = tx_(buf, p, " PCI Kmd ", max); p = hx(buf, p, g_pci_diag[0], 4, max); p = tx_(buf, p, ">", max); p = hx(buf, p, g_pci_diag[3], 4, max);
        p = tx_(buf, p, " ASPM/Lnk ", max); p = hx(buf, p, g_pci_diag[2], 4, max); p = tx_(buf, p, ">", max); p = hx(buf, p, g_pci_diag[5], 4, max);
        break;
    case 1: {
        uint8_t ps = reg_r8(k, REG_PHYSTATUS);
        p = tx_(buf, p, (ps & 0x02) ? "Link OK" : "KEIN Link", max); p = tx_(buf, p, " PHYST=", max); p = hx(buf, p, ps, 2, max);
        if (g_link_ms >= 0) { p = tx_(buf, p, " Wartezeit ", max); p = dz(buf, p, (uint32_t)g_link_ms, max); p = tx_(buf, p, " ms", max); }
        break;
    }
    case 2:
        if (!g_nd0) return 0;
        p = tx_(buf, p, "RX ", max); p = dz(buf, p, g_nd0->rx_rahmen, max);
        p = tx_(buf, p, " unplausibel ", max); p = dz(buf, p, g_rx_unplausibel, max);
        p = tx_(buf, p, " seit ", max); p = dz(buf, p, g_nd0->rx_tick ? (uint32_t)(timer_get_ticks() - g_nd0->rx_tick) : 0, max); p = tx_(buf, p, "/100s", max);
        break;
    case 4:   /* was das vorherige System (z.B. Linux beim Neustart) hinterlassen hat */
        p = tx_(buf, p, "Vorher: RX-Sperre ", max); p = tx_(buf, p, g_misc_vorher == 0xFFFFFFFFu ? "?" : (g_misc_vorher & MISC_RXDV_GATED) ? "AN>geloest" : "aus", max);
        p = tx_(buf, p, " PHY ", max); p = tx_(buf, p, g_bmcr_vorher == 0xFFFF ? "?" : (g_bmcr_vorher & (1u << 11)) ? "AUS>an" : "an", max);
        break;
    case 5:
        p = tx_(buf, p, "Vorher: PMCH ", max); p = hx(buf, p, g_pmch_vorher, 2, max);
        p = tx_(buf, p, " BMCR ", max); p = hx(buf, p, g_bmcr_vorher, 4, max); p = tx_(buf, p, ">", max); p = hx(buf, p, g_bmcr_nachher, 4, max);
        break;
    case 6:
        p = tx_(buf, p, "RX an uns/Broadcast/Multicast/fremd: ", max); p = dz(buf, p, g_rx_uni, max); p = tx_(buf, p, "/", max);
        p = dz(buf, p, g_rx_bc, max); p = tx_(buf, p, "/", max); p = dz(buf, p, g_rx_mc, max); p = tx_(buf, p, "/", max); p = dz(buf, p, g_rx_fremd, max);
        break;
    case 7:
        if (!g_stau_da) { p = tx_(buf, p, g_hwstart_angewandt ? "Chipfolge (Linux-Vergleich) angewandt, kein Stau" : "Chipfolge (Linux-Vergleich) NICHT angewandt", max); break; }
        p = tx_(buf, p, g_hwstart_angewandt ? "Chipfolge an. " : "Chipfolge aus. ", max); p = tx_(buf, p, "Beim ersten Stau: Kmd ", max); p = hx(buf, p, g_stau_cmd, 2, max); p = tx_(buf, p, " Doorbell ", max); p = hx(buf, p, g_stau_poll, 4, max);
        p = tx_(buf, p, " IntrSt ", max); p = hx(buf, p, g_stau_ist, 8, max); p = tx_(buf, p, " Slot ", max); p = dz(buf, p, g_stau_slot, max);
        p = tx_(buf, p, " Opts1 ", max); p = hx(buf, p, g_stau_opts1, 8, max); p = tx_(buf, p, " gerettet ", max); p = dz(buf, p, g_stau_rettung, max);
        break;
    case 3:
        if (!g_nd0) return 0;
        p = tx_(buf, p, "TX ok/fehl/Stau ", max); p = dz(buf, p, g_nd0->tx_ok, max); p = tx_(buf, p, "/", max); p = dz(buf, p, g_nd0->tx_fehl, max);
        p = tx_(buf, p, "/", max); p = dz(buf, p, g_tx_haengt, max); p = tx_(buf, p, " Neustarts ", max); p = dz(buf, p, g_nd0->neustarts, max);
        break;
    }
    return 1;
}

/* Name fuer Treiberliste/Details. XID-Werte wie in r8169 (rtl8169_get_mac_version). */
const char* rtl8125_chip_name(void) {
    switch (g_xid) {
    case 0x609: return "RTL8125A";
    case 0x641: return "RTL8125B";
    case 0x681: return "RTL8125BP";
    case 0x688: case 0x689: return "RTL8125D";
    case 0x64a: case 0x649: return "RTL8126A";
    case 0x6c9: return "RTL8127A";
    }
    return g_geraet_id == 0x8126 ? "RTL8126" : g_geraet_id == 0x8127 ? "RTL8127" : "RTL8125";
}
const char* rtl8125_treiber_text(void) {
    if (g_geraet_id == 0x8126) return "Realtek RTL8126 (5GbE), Basisbetrieb ohne Firmware";
    if (g_geraet_id == 0x8127) return "Realtek RTL8127 (10GbE), Basisbetrieb ohne Firmware";
    if (g_geraet_id == 0x3000) return "Killer E3000 / Realtek RTL8125 (2.5GbE), Basisbetrieb ohne Firmware";
    return "Realtek RTL8125 (2.5GbE), Basisbetrieb ohne Firmware";
}
