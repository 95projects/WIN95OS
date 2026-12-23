/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "rtl8139.h"
#include "pci.h"
#include "dma.h"
#include "netdev.h"
#include "io.h"
#include "timer.h"
#include "serial.h"
#include "string.h"

#define RTL_VENDOR_ID 0x10EC
#define RTL_DEVICE_ID 0x8139

/* Register-Offsets (I/O-Space — RTL8139 nutzt klassische Ports, kein
 * MMIO, siehe BAR0-Interpretation unten). Quelle: OSDev-Wiki
 * RTL8139-Artikel, deckungsgleich mit dem Originaldatenblatt. */
#define REG_IDR0     0x00   /* MAC-Adresse, 6 Byte */
#define REG_TSAD0    0x20   /* Transmit Start Address Descriptor 0-3, je 4 Byte */
#define REG_TSD0     0x10   /* Transmit Status of Descriptor 0-3, je 4 Byte */
#define REG_RBSTART  0x30
#define REG_CMD      0x37
#define REG_CAPR     0x38
#define REG_IMR      0x3C
#define REG_ISR      0x3E
#define REG_RCR      0x44
#define REG_CONFIG1  0x52
#define REG_MSR      0x58   /* Media Status Register — Bit 2 (LinkB) fuer Link-Erkennung */

#define CMD_RESET       0x10
#define CMD_RX_ENABLE   0x08
#define CMD_TX_ENABLE   0x04
#define CMD_RX_BUF_EMPTY 0x01

#define RCR_AAP  (1u << 0)   /* Accept All Packets */
#define RCR_APM  (1u << 1)   /* Accept Physical Match */
#define RCR_AM   (1u << 2)   /* Accept Multicast */
#define RCR_AB   (1u << 3)   /* Accept Broadcast */
#define RCR_WRAP (1u << 7)   /* Ring darf ueber Bufferende hinaus in den Reservepuffer schreiben */

#define TSD_OWN (1u << 13)   /* 1 = Deskriptor frei/fertig, vom Treiber vor dem Fuellen zu pruefen */
#define MSR_LINKB (1u << 2)  /* 1 = Link ausgefallen/nicht verbunden, 0 = verbunden (aktiv-invertiert, Datenblatt-Eigenheit) */

#define RTL_RX_BUF_SIZE  8192
#define RTL_RX_BUF_PAD   1600   /* WRAP-Reserve fuer den groessten Rahmen, der ueber das Ende laufen darf */
#define RTL_RX_BUF_TOTAL (RTL_RX_BUF_SIZE + 16 + RTL_RX_BUF_PAD)

#define RTL_TX_DESKRIPTOREN 4
#define RTL_TX_PUFFER_GROESSE 1792   /* laut Datenblatt maximale Groesse pro TX-Deskriptor */

struct rtl8139_karte {
    uint16_t io_basis;
    uint8_t* rx_puffer;      /* DMA-Speicher, < 4 GB, siehe dma.c */
    uint32_t rx_puffer_phys;
    uint16_t rx_lesepos;     /* "cur_rx" in der ueblichen Referenzimplementierung */

    uint8_t* tx_puffer[RTL_TX_DESKRIPTOREN];
    uint32_t tx_puffer_phys[RTL_TX_DESKRIPTOREN];
    int      tx_naechster;
};

static struct rtl8139_karte g_karten[NETDEV_MAX_KARTEN];
static int g_karten_anzahl = 0;
static int g_s3_modus = 0;

static void rtl_reset(uint16_t io) {
    outb(io + REG_CMD, CMD_RESET);
    /* Laut Datenblatt kehrt das RESET-Bit selbststaendig auf 0 zurueck,
     * sobald der Reset abgeschlossen ist — mit Timeout warten, falls
     * eine emulierte oder defekte Karte nie zurueckmeldet. */
    uint64_t start = timer_get_ticks();
    while (inb(io + REG_CMD) & CMD_RESET) {
        if (timer_get_ticks() - start > 100) {   /* 1s bei 100 Hz */
            serial_debug_print("[rtl8139] Reset-Timeout.\n");
            break;
        }
    }
}

static int rtl8139_send(struct netdev* dev, const void* data, uint16_t len) {
    struct rtl8139_karte* k = (struct rtl8139_karte*)dev->priv;
    if (len > RTL_TX_PUFFER_GROESSE) {
        serial_debug_print("[rtl8139] Rahmen groesser als TX-Puffer, verworfen.\n");
        return 0;
    }

    int slot = k->tx_naechster;
    uint32_t tsd = inl(k->io_basis + REG_TSD0 + slot * 4);
    if (!(tsd & TSD_OWN)) {
        /* Alle vier Deskriptoren sind reihum sehr schnell wieder frei
         * (QEMU/reale Karten senden im Mikrosekundenbereich) — ein
         * kurzes aktives Warten statt sofort aufzugeben, analog zum
         * bereits etablierten Muster in xhci.c (busy-poll mit
         * Timeout statt Interrupt-Callback). */
        uint64_t start = timer_get_ticks();
        while (!(inl(k->io_basis + REG_TSD0 + slot * 4) & TSD_OWN)) {
            if (timer_get_ticks() - start > 50) {   /* 500ms */
                serial_debug_print("[rtl8139] TX-Deskriptor blieb belegt, Rahmen verworfen.\n");
                return 0;
            }
        }
    }

    memcpy(k->tx_puffer[slot], data, len);
    /* RTL8139 verlangt laut Datenblatt mindestens 64 Byte Nutzlast im
     * TX-Deskriptor (kleinere Rahmen werden sonst mit Muell aufgefuellt
     * uebertragen) — eth.c polstert bereits auf 60 Byte vor der CRC,
     * hier zusaetzlich defensiv genullt, falls eth_senden() umgangen wird. */
    if (len < 64) {
        memset(k->tx_puffer[slot] + len, 0, 64 - len);
        len = 64;
    }

    outl(k->io_basis + REG_TSAD0 + slot * 4, k->tx_puffer_phys[slot]);
    outl(k->io_basis + REG_TSD0 + slot * 4, len);   /* startet die Uebertragung, loescht OWN */

    k->tx_naechster = (slot + 1) % RTL_TX_DESKRIPTOREN;
    return 1;
}

static void rtl8139_poll(struct netdev* dev) {
    struct rtl8139_karte* k = (struct rtl8139_karte*)dev->priv;

    /* Echter Link-Status statt fest auf 1 (siehe netdev_registrieren())
     * — QEMUs Emulation und reale Karten melden hier unterschiedlich
     * zuverlaessig, deshalb bewusst als "bester verfuegbarer Stand",
     * nicht als Garantie dokumentiert (Taskleisten-Symbol, siehe wm.c). */
    dev->verbunden = (inb(k->io_basis + REG_MSR) & MSR_LINKB) == 0;

    /* CMD-Register Bit 0 (BUFE): 1 = Empfangspuffer leer, nichts zu tun. */
    while (!(inb(k->io_basis + REG_CMD) & CMD_RX_BUF_EMPTY)) {
        uint32_t* header_ptr = (uint32_t*)(k->rx_puffer + k->rx_lesepos);
        uint32_t roh = *header_ptr;
        uint16_t rx_status = (uint16_t)(roh & 0xFFFF);
        uint16_t rx_size = (uint16_t)(roh >> 16);   /* inkl. 4 Byte CRC, exkl. 4 Byte Header */

        /* ROK-Bit (bit 0) im Status: 1 = Rahmen fehlerfrei empfangen.
         * Bei 0 (z.B. CRC-Fehler, zu kurz) den Rahmen ueberspringen,
         * nicht an die obere Schicht weiterreichen. */
        if ((rx_status & 0x01) && rx_size >= 4 && rx_size <= (RTL_RX_BUF_PAD + RTL_RX_BUF_SIZE)) {
            const uint8_t* rahmen = k->rx_puffer + k->rx_lesepos + 4;
            uint16_t rahmen_len = (uint16_t)(rx_size - 4);   /* CRC nicht an eth.c weiterreichen */
            netdev_empfangen(dev, rahmen, rahmen_len);
        } else {
            serial_debug_print("[rtl8139] Fehlerhafter oder unplausibler Rahmen, uebersprungen.\n");
        }

        /* Naechste Leseposition: Header(4) + Daten(rx_size), auf
         * 4-Byte-Grenze aufgerundet — exakter, allgemein referenzierter
         * RTL8139-Ringpuffer-Algorithmus (OSDev-Wiki). */
        k->rx_lesepos = (uint16_t)((k->rx_lesepos + rx_size + 4 + 3) & ~3u);
        if (k->rx_lesepos >= RTL_RX_BUF_SIZE) {
            k->rx_lesepos -= RTL_RX_BUF_SIZE;
        }
        /* CAPR erwartet laut Datenblatt einen um 16 Byte VERSETZTEN
         * Wert (dokumentierte Hardware-Eigenheit, kein Bug) — bewusst
         * mit vorzeichenbehafteter Zwischenrechnung, da rx_lesepos
         * kleiner als 16 sein kann. */
        outw(k->io_basis + REG_CAPR, (uint16_t)(k->rx_lesepos - 16));
    }
}

/* Neustart durch die Netzdiagnose (eth.c): derselbe Weg wie nach dem Ruhezustand. */
static void rtl8139_neu_starten(struct netdev* d) { (void)d; rtl8139_s3_wecken(); }

int rtl8139_init(void) {
    int gefunden = 0;
    int i = 0;
    while (1) {
        struct pci_device* dev = 0;
        for (; i < pci_geraete_anzahl(); i++) {
            struct pci_device* kandidat = pci_geraet_get(i);
            if (kandidat->vendor_id == RTL_VENDOR_ID && kandidat->device_id == RTL_DEVICE_ID) {
                dev = kandidat; pci_beanspruchen(kandidat);
                break;
            }
        }
        if (!dev) break;
        i++;   /* fuer die naechste Runde der aeusseren Schleife weiterruecken */

        if (g_karten_anzahl >= NETDEV_MAX_KARTEN) {
            serial_debug_print("[rtl8139] Maximale Kartenzahl erreicht, weitere RTL8139 ignoriert.\n");
            break;
        }

        /* BAR0 ist bei RTL8139 immer I/O-Space (keine MMIO-Variante). */
        if (pci_bar_ist_mmio(dev->bar[0])) {
            serial_debug_print("[rtl8139] Unerwartete MMIO-BAR0, Karte uebersprungen.\n");
            continue;
        }
        uint16_t io = (uint16_t)pci_bar_io_port(dev->bar[0]);

        pci_bus_mastering_aktivieren(dev);

        struct rtl8139_karte* k = &g_karten[g_karten_anzahl];
        if (!g_s3_modus) memset(k, 0, sizeof(*k));
        k->io_basis = io;

        /* Aus dem Soft-Power-Down aufwecken (Konfigurationsregister 1,
         * Bit fuer PMEn/Sleep — 0 schreiben aktiviert die Karte voll). */
        outb(io + REG_CONFIG1, 0x00);

        rtl_reset(io);

        if (!k->rx_puffer) k->rx_puffer = (uint8_t*)dma_alloc(RTL_RX_BUF_TOTAL, 4);
        if (!k->rx_puffer) {
            serial_debug_print("[rtl8139] DMA-Speicher fuer RX-Puffer fehlgeschlagen.\n");
            continue;
        }
        k->rx_puffer_phys = dma_phys(k->rx_puffer);
        k->rx_lesepos = 0;

        for (int t = 0; t < RTL_TX_DESKRIPTOREN; t++) {
            if (!k->tx_puffer[t]) k->tx_puffer[t] = (uint8_t*)dma_alloc(RTL_TX_PUFFER_GROESSE, 4);
            if (!k->tx_puffer[t]) {
                serial_debug_print("[rtl8139] DMA-Speicher fuer TX-Puffer fehlgeschlagen.\n");
                break;
            }
            k->tx_puffer_phys[t] = dma_phys(k->tx_puffer[t]);
        }
        k->tx_naechster = 0;

        outl(io + REG_RBSTART, k->rx_puffer_phys);

        /* IMR bewusst nicht scharf geschaltet — wir pollen (siehe
         * netdev.h-Kommentar zum Empfangsmodell), keine physische
         * PCI-Interrupt-Leitung wird bedient. ISR/CMD-Register
         * spiegeln den Zustand unabhaengig von IMR. */
        outw(io + REG_IMR, 0x0000);

        outl(io + REG_RCR, RCR_AAP | RCR_APM | RCR_AM | RCR_AB | RCR_WRAP);

        outb(io + REG_CMD, CMD_RX_ENABLE | CMD_TX_ENABLE);

        uint8_t mac[6];
        for (int m = 0; m < 6; m++) mac[m] = inb(io + REG_IDR0 + m);

        char name[16];
        name[0] = 'e'; name[1] = 't'; name[2] = 'h'; name[3] = (char)('0' + g_karten_anzahl); name[4] = 0;

        if (g_s3_modus) { g_karten_anzahl++; gefunden++; continue; }
        struct netdev* nd = netdev_registrieren(name, mac);
        if (!nd) break;
        nd->send = rtl8139_send;
        nd->poll = rtl8139_poll;
        nd->neu_starten = rtl8139_neu_starten;
        nd->priv = k;

        serial_debug_print("[rtl8139] Karte initialisiert (I/O-Basis siehe Diagnose, MAC aus IDR0-5 gelesen).\n");

        g_karten_anzahl++;
        gefunden++;
    }
    return gefunden;
}

/* Nach dem Ruhezustand: Karte(n) neu aufsetzen (Puffer und Registrierung bleiben). */
void rtl8139_s3_wecken(void) {
    int vorher = g_karten_anzahl;
    g_karten_anzahl = 0; g_s3_modus = 1;
    rtl8139_init();
    g_s3_modus = 0; g_karten_anzahl = vorher;
}
