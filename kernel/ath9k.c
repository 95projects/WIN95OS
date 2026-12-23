/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "ath9k.h"
#include "wlan80211.h"
#include "pci.h"
#include "dma.h"
#include "vmm.h"
#include "timer.h"
#include "serial.h"
#include "string.h"

#define ATHEROS_VENDOR_ID 0x168C

/* AR5416 bis AR9287 — die "Legacy-Deskriptor-nahe" ath9k-Generation
 * (802.11n, Nicht-AR9003). Liste ist best-effort aus allgemeinem
 * Wissen zusammengestellt, NICHT aus einer bestaetigten Quelle wie
 * der reg.h-Registerliste — siehe ath9k.h. AR9300+ (anderes
 * Deskriptor-Format) bewusst nicht gelistet. */
static const uint16_t ATH9K_BEKANNTE_GERAETE[] = { 0x0023, 0x0024, 0x0027, 0x0029, 0x002A, 0x002B };
#define ATH9K_BEKANNTE_GERAETE_ANZAHL (sizeof(ATH9K_BEKANNTE_GERAETE) / sizeof(ATH9K_BEKANNTE_GERAETE[0]))

/* Register — die MAC-DMA-Basisregister (CR/RXDP/ISR/IMR) sind aus
 * der oeffentlichen ath9k-reg.h BESTAETIGT identisch zu ath5k. Die
 * QCU/DCU- und PCU-Register (Stations-ID, RX-Filter) sind dagegen
 * NUR ANGENOMMEN identisch (aus der ath5k-Registerdatei uebernommen,
 * fuer ath9k selbst nicht einzeln bestaetigt) — siehe ath9k.h und
 * ATH9K_REAL_HARDWARE.md fuer die Zuversicht im Detail. */
#define REG_CR          0x0008
#define REG_RXDP        0x000C
#define REG_ISR         0x001C
#define REG_IMR         0x0020
#define REG_RX_FILTER   0x803C   /* angenommen wie ath5k, nicht einzeln bestaetigt */
#define REG_STA_ID0     0x8000   /* angenommen wie ath5k, nicht einzeln bestaetigt */
#define REG_STA_ID1     0x8004   /* angenommen wie ath5k, nicht einzeln bestaetigt */
#define REG_RESET_CTL   0x4000   /* angenommen wie ath5k, nicht einzeln bestaetigt */
#define REG_SLEEP_CTL   0x4004   /* angenommen wie ath5k, nicht einzeln bestaetigt */
#define REG_PHY_ACT     0x981C   /* angenommen wie ath5k, nicht einzeln bestaetigt */

#define REG_QCU_TXDP_BASE 0x0800   /* angenommen wie ath5k, nicht einzeln bestaetigt */
#define REG_QCU_TXE       0x0840   /* angenommen wie ath5k, nicht einzeln bestaetigt */
#define REG_QCU_TXD       0x0880   /* angenommen wie ath5k, nicht einzeln bestaetigt */
#define REG_DCU_QCUMASK_BASE   0x1000   /* angenommen wie ath5k, nicht einzeln bestaetigt */
#define REG_DCU_LCL_IFS_BASE   0x1040   /* angenommen wie ath5k, nicht einzeln bestaetigt */
#define REG_DCU_RETRY_LMT_BASE 0x1080   /* angenommen wie ath5k, nicht einzeln bestaetigt */
#define REG_DCU_MISC_BASE      0x1100   /* angenommen wie ath5k, nicht einzeln bestaetigt */

#define QUEUE_REG(basis, q) ((uint32_t)(basis) + ((uint32_t)(q) << 2))

#define CR_RXE  0x00000004
#define CR_RXD  0x00000020

#define RESET_CTL_PCU      0x00000001
#define RESET_CTL_BASEBAND 0x00000002   /* [5211+] — hiess bei 5210 "DMA reset" */

#define SLEEP_CTL_SLE_WAKE 0x00000000

#define PHY_ACT_ENABLE 0x00000001

#define RX_FILTER_UCAST  0x00000001
#define RX_FILTER_MCAST  0x00000002
#define RX_FILTER_BCAST  0x00000004
#define RX_FILTER_BEACON 0x00000010   /* Beacons durchlassen — wir muessen sie fuers Scannen sehen */

#define ATH9K_TX_QUEUE 0   /* Nur eine einzige Datenwarteschlange — kein Beacon/CAB/Prioritaeten */

/*
 * Deskriptor-Layout — NIEDRIGSTE Zuversicht in diesem Treiber, siehe
 * ath9k.h. Das ECHTE ath9k-Deskriptor-Format heisst "ar5416_desc"
 * und ist laut Linux-Treiber-Datenstrukturuebersicht deutlich
 * komplexer (802.11n-Ratenserien, Aggregation) als das hier
 * verwendete vereinfachte Layout — wir bauen bewusst NICHT das echte
 * Format nach (siehe ath9k.h), sondern uebernehmen das verkettete-
 * Listen-Grundprinzip (wie bei ath5k.c) mit einem stark vereinfachten
 * Control-/Status-Wort. Das ist ein Analogieschluss, KEINE fuer
 * ath9k bestaetigte Quelle.
 */
struct ath9k_desc {
    uint32_t naechster_phys;   /* Link zum naechsten Deskriptor im Ring (0 = letzter, zeigt auf ersten) */
    uint32_t puffer_phys;
    uint32_t control;          /* Bits 0-11: Laenge; Bit 31: "fertig" (best-effort Annahme) */
    uint32_t status;           /* reserviert/ungenutzt in diesem Basisbetrieb */
} __attribute__((packed));

#define DESC_CONTROL_LEN_MASK 0x00000FFFu
#define DESC_CONTROL_FERTIG   (1u << 31)

#define ATH9K_RX_DESKRIPTOREN 16
#define ATH9K_TX_DESKRIPTOREN 16
#define ATH9K_PUFFERGROESSE 1600

struct ath9k_karte {
    uint8_t* mmio_basis;

    struct ath9k_desc* rx_ring;
    uint8_t* rx_puffer[ATH9K_RX_DESKRIPTOREN];
    uint16_t rx_naechster;

    struct ath9k_desc* tx_ring;
    uint8_t* tx_puffer[ATH9K_TX_DESKRIPTOREN];
    uint16_t tx_naechster;

    struct wlan80211_karte wlan;
};

static struct ath9k_karte g_karten[NETDEV_MAX_KARTEN];
static int g_karten_anzahl = 0;

static void reg_w32(struct ath9k_karte* k, uint32_t offset, uint32_t wert) {
    *(volatile uint32_t*)(k->mmio_basis + offset) = wert;
}

static void mmio_bereich_mappen(uint64_t phys_basis, uint64_t groesse) {
    uint64_t start = phys_basis & ~0xFFFULL;
    uint64_t ende = (phys_basis + groesse + 0xFFF) & ~0xFFFULL;
    for (uint64_t addr = start; addr < ende; addr += 0x1000ULL) {
        vmm_map_page(addr, addr, PTE_PRESENT | PTE_WRITABLE | PTE_NOCACHE | PTE_WRITETHROUGH);
    }
}

static int ist_bekanntes_geraet(uint16_t device_id) {
    for (uint32_t i = 0; i < ATH9K_BEKANNTE_GERAETE_ANZAHL; i++) {
        if (ATH9K_BEKANNTE_GERAETE[i] == device_id) return 1;
    }
    return 0;
}

static int ath9k_roh_senden(void* chip_kontext, const void* frame, uint16_t len) {
    struct ath9k_karte* k = (struct ath9k_karte*)chip_kontext;
    if (len > ATH9K_PUFFERGROESSE) {
        serial_debug_print("[ath9k] Rahmen groesser als Sendepuffer, verworfen.\n");
        return 0;
    }

    uint16_t slot = k->tx_naechster;
    struct ath9k_desc* d = &k->tx_ring[slot];

    uint64_t start = timer_get_ticks();
    while (d->control & DESC_CONTROL_FERTIG) {
        /* siehe Kommentar oben: "fertig"-Bit-Bedeutung ist ein
         * best-effort Analogieschluss, nicht bestaetigt. */
        if (timer_get_ticks() - start > 50) {
            serial_debug_print("[ath9k] TX-Deskriptor blieb belegt, Rahmen verworfen.\n");
            return 0;
        }
    }

    memcpy(k->tx_puffer[slot], frame, len);
    d->puffer_phys = dma_phys(k->tx_puffer[slot]);
    d->control = (uint32_t)len & DESC_CONTROL_LEN_MASK;
    d->status = 0;

    k->tx_naechster = (uint16_t)((slot + 1) % ATH9K_TX_DESKRIPTOREN);

    /* Warteschlange antriggern — QCU_TXE ist die bestaetigte
     * Registeradresse, das "Aufwecken" der DMA fuer bereits im Ring
     * liegende Deskriptoren gehoert aber eher zum unsicheren Teil
     * (echte ath9k-Hardware braucht dafuer ggf. ein explizites
     * Setzen des "link"-Feldes im VORHERIGEN Deskriptor statt eines
     * reinen Registerschreibens — siehe ATH9K_REAL_HARDWARE.md). */
    reg_w32(k, REG_QCU_TXE, (1u << ATH9K_TX_QUEUE));
    return 1;
}

static void ath9k_poll(struct ath9k_karte* k) {
    while (1) {
        struct ath9k_desc* d = &k->rx_ring[k->rx_naechster];
        if (!(d->control & DESC_CONTROL_FERTIG)) break;

        uint32_t laenge = d->control & DESC_CONTROL_LEN_MASK;
        if (laenge >= 4 && laenge <= ATH9K_PUFFERGROESSE) {
            wlan80211_rahmen_verarbeiten(&k->wlan, k->rx_puffer[k->rx_naechster], (uint16_t)laenge);
        } else {
            serial_debug_print("[ath9k] Unplausibler RX-Rahmen, uebersprungen.\n");
        }

        d->control = (uint32_t)ATH9K_PUFFERGROESSE & DESC_CONTROL_LEN_MASK;   /* FERTIG-Bit geloescht = wieder frei fuer die Hardware */
        k->rx_naechster = (uint16_t)((k->rx_naechster + 1) % ATH9K_RX_DESKRIPTOREN);
    }
}

/* Wird als netdev->poll eingetragen — netdev.h erwartet
 * void(*poll)(struct netdev*), deshalb dieser kleine Wrapper statt
 * ath9k_poll() direkt einzutragen (die braucht die struct ath9k_karte,
 * nicht den netdev). */
static void ath9k_netdev_poll(struct netdev* dev) {
    struct wlan80211_karte* wlan = (struct wlan80211_karte*)dev->priv;
    struct ath9k_karte* k = (struct ath9k_karte*)wlan->chip_kontext;
    ath9k_poll(k);
}

static void ring_verketten(struct ath9k_desc* ring, uint32_t anzahl, uint64_t basis_phys) {
    /* Jeder Deskriptor zeigt per "naechster_phys" auf den naechsten,
     * der letzte zurueck auf den ersten — siehe Struct-Kommentar. */
    for (uint32_t i = 0; i < anzahl; i++) {
        uint64_t naechste_phys = basis_phys + (uint64_t)((i + 1) % anzahl) * sizeof(struct ath9k_desc);
        ring[i].naechster_phys = (uint32_t)(naechste_phys & 0xFFFFFFFFu);
    }
}

int ath9k_init(void) {
    int gefunden = 0;
    int i = 0;
    while (1) {
        struct pci_device* dev = 0;
        for (; i < pci_geraete_anzahl(); i++) {
            struct pci_device* kandidat = pci_geraet_get(i);
            if (kandidat->vendor_id == ATHEROS_VENDOR_ID && ist_bekanntes_geraet(kandidat->device_id)) {
                dev = kandidat; pci_beanspruchen(kandidat);
                break;
            }
        }
        if (!dev) break;
        i++;

        if (g_karten_anzahl >= NETDEV_MAX_KARTEN) {
            serial_debug_print("[ath9k] Maximale Kartenzahl erreicht, weitere Karte ignoriert.\n");
            break;
        }

        uint64_t mmio_phys = 0;
        for (int b = 0; b < 6; b++) {
            if (pci_bar_ist_mmio(dev->bar[b])) {
                mmio_phys = pci_bar_mmio_adresse(dev, b);
                if (mmio_phys != 0) break;
            }
        }
        if (mmio_phys == 0) {
            serial_debug_print("[ath9k] Keine MMIO-BAR gefunden, Karte uebersprungen.\n");
            continue;
        }

        pci_bus_mastering_aktivieren(dev);

        struct ath9k_karte* k = &g_karten[g_karten_anzahl];
        memset(k, 0, sizeof(*k));
        k->mmio_basis = (uint8_t*)(uintptr_t)mmio_phys;
        mmio_bereich_mappen(mmio_phys, 0x2000);

        /* Reset (PCU + Baseband) — bestaetigte Register, siehe oben. */
        reg_w32(k, REG_RESET_CTL, RESET_CTL_PCU | RESET_CTL_BASEBAND);
        timer_busy_delay_ms(10);   /* MUSS busy_delay sein, laeuft vor sti(), siehe timer.h */
        reg_w32(k, REG_RESET_CTL, 0);
        timer_busy_delay_ms(10);

        reg_w32(k, REG_SLEEP_CTL, SLEEP_CTL_SLE_WAKE);

        reg_w32(k, REG_PHY_ACT, PHY_ACT_ENABLE);

        /* Ersatz-MAC — echtes EEPROM-Auslesen nicht implementiert,
         * siehe ath9k.h. */
        uint8_t mac[6] = {0x02, 0x00, 0x00, 0x00, 0x00, (uint8_t)(0xB0 + g_karten_anzahl)};

        uint32_t sta_id0 = (uint32_t)mac[0] | ((uint32_t)mac[1] << 8) | ((uint32_t)mac[2] << 16) | ((uint32_t)mac[3] << 24);
        uint32_t sta_id1 = (uint32_t)mac[4] | ((uint32_t)mac[5] << 8);
        reg_w32(k, REG_STA_ID0, sta_id0);
        reg_w32(k, REG_STA_ID1, sta_id1);

        /* RX-Ring */
        k->rx_ring = (struct ath9k_desc*)dma_alloc(sizeof(struct ath9k_desc) * ATH9K_RX_DESKRIPTOREN, 16);
        if (!k->rx_ring) { serial_debug_print("[ath9k] DMA-Speicher fuer RX-Ring fehlgeschlagen.\n"); continue; }
        memset(k->rx_ring, 0, sizeof(struct ath9k_desc) * ATH9K_RX_DESKRIPTOREN);
        uint64_t rx_ring_phys = dma_phys(k->rx_ring);
        ring_verketten(k->rx_ring, ATH9K_RX_DESKRIPTOREN, rx_ring_phys);
        for (int r = 0; r < ATH9K_RX_DESKRIPTOREN; r++) {
            k->rx_puffer[r] = (uint8_t*)dma_alloc(ATH9K_PUFFERGROESSE, 8);
            if (!k->rx_puffer[r]) { serial_debug_print("[ath9k] DMA-Speicher fuer RX-Puffer fehlgeschlagen.\n"); break; }
            k->rx_ring[r].puffer_phys = dma_phys(k->rx_puffer[r]);
            k->rx_ring[r].control = (uint32_t)ATH9K_PUFFERGROESSE & DESC_CONTROL_LEN_MASK;
        }
        k->rx_naechster = 0;

        reg_w32(k, REG_RXDP, (uint32_t)(rx_ring_phys & 0xFFFFFFFFu));
        reg_w32(k, REG_RX_FILTER, RX_FILTER_UCAST | RX_FILTER_MCAST | RX_FILTER_BCAST | RX_FILTER_BEACON);
        reg_w32(k, REG_CR, CR_RXE);

        /* TX-Ring + Warteschlange 0 einrichten */
        k->tx_ring = (struct ath9k_desc*)dma_alloc(sizeof(struct ath9k_desc) * ATH9K_TX_DESKRIPTOREN, 16);
        if (!k->tx_ring) { serial_debug_print("[ath9k] DMA-Speicher fuer TX-Ring fehlgeschlagen.\n"); continue; }
        memset(k->tx_ring, 0, sizeof(struct ath9k_desc) * ATH9K_TX_DESKRIPTOREN);
        uint64_t tx_ring_phys = dma_phys(k->tx_ring);
        ring_verketten(k->tx_ring, ATH9K_TX_DESKRIPTOREN, tx_ring_phys);
        for (int t = 0; t < ATH9K_TX_DESKRIPTOREN; t++) {
            k->tx_puffer[t] = (uint8_t*)dma_alloc(ATH9K_PUFFERGROESSE, 8);
            if (!k->tx_puffer[t]) { serial_debug_print("[ath9k] DMA-Speicher fuer TX-Puffer fehlgeschlagen.\n"); break; }
        }
        k->tx_naechster = 0;

        reg_w32(k, QUEUE_REG(REG_QCU_TXDP_BASE, ATH9K_TX_QUEUE), (uint32_t)(tx_ring_phys & 0xFFFFFFFFu));

        /* DCU-Grundeinstellung fuer Warteschlange 0 — Standard-DCF-
         * Werte (Best-Effort-Zugriffsklasse), keine Prioritaeten/QoS.
         * CW_MIN=15, CW_MAX=1023, AIFS=2 sind die klassischen 802.11-
         * Standardwerte fuer Best-Effort-Verkehr. */
        uint32_t lcl_ifs = (15u) | (1023u << 10) | (2u << 20);
        reg_w32(k, QUEUE_REG(REG_DCU_LCL_IFS_BASE, ATH9K_TX_QUEUE), lcl_ifs);

        /* Retry-Limits duerfen laut Registerbeschreibung nie 0 sein. */
        uint32_t retry_lmt = (4u) | (4u << 8) | (4u << 14);
        reg_w32(k, QUEUE_REG(REG_DCU_RETRY_LMT_BASE, ATH9K_TX_QUEUE), retry_lmt);

        reg_w32(k, QUEUE_REG(REG_DCU_QCUMASK_BASE, ATH9K_TX_QUEUE), (1u << ATH9K_TX_QUEUE));
        reg_w32(k, QUEUE_REG(REG_DCU_MISC_BASE, ATH9K_TX_QUEUE), 0);

        reg_w32(k, REG_IMR, 0);   /* keine physische Interrupt-Leitung bedient, siehe Projektkonvention */

        char name[16];
        name[0] = 'w'; name[1] = 'l'; name[2] = 'a'; name[3] = 'n'; name[4] = (char)('0' + g_karten_anzahl); name[5] = 0;

        struct netdev* nd = netdev_registrieren(name, mac);
        if (!nd) break;
        nd->poll = ath9k_netdev_poll;

        k->wlan.chip_kontext = k;
        k->wlan.roh_senden = ath9k_roh_senden;
        k->wlan.kanal_setzen = 0;   /* nicht implementiert, siehe ath9k.h */
        wlan80211_karte_einrichten(&k->wlan, nd);

        serial_debug_print("[ath9k] Karte initialisiert (Basisbetrieb ohne PHY-Kalibrierung, siehe ATH9K_REAL_HARDWARE.md).\n");
        g_karten_anzahl++;
        gefunden++;
    }
    return gefunden;
}
