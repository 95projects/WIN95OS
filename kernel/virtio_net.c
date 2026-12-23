/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "virtio_net.h"
#include "pci.h"
#include "dma.h"
#include "netdev.h"
#include "io.h"
#include "timer.h"
#include "serial.h"
#include "string.h"

#define VIRTIO_VENDOR_ID 0x1AF4
#define VIRTIO_NET_LEGACY_DEVICE_ID 0x1000   /* "transitional" virtio-net — siehe virtio_net.h */

/* Legacy-Virtio-PCI-Register (I/O-Port-BAR, kein MSI-X) — 1:1 aus
 * der oeffentlichen VirtIO-1.0-Spezifikation, Abschnitt "Legacy
 * Interface: A Note on Virtio 0.9.5 Compatibility". */
#define REG_HOST_FEATURES  0x00   /* 32-Bit, R */
#define REG_GUEST_FEATURES 0x04   /* 32-Bit, W */
#define REG_QUEUE_PFN      0x08   /* 32-Bit, RW — Seitenrahmennummer (Adresse >> 12) */
#define REG_QUEUE_NUM      0x0C   /* 16-Bit, R */
#define REG_QUEUE_SEL      0x0E   /* 16-Bit, W */
#define REG_QUEUE_NOTIFY   0x10   /* 16-Bit, W */
#define REG_STATUS         0x12   /* 8-Bit, RW */
#define REG_ISR            0x13   /* 8-Bit, R (Lesen loescht) */
#define REG_CONFIG         0x14   /* Geraetespezifischer Konfigurationsraum (ohne MSI-X) */

#define STATUS_ACKNOWLEDGE 0x01
#define STATUS_DRIVER      0x02
#define STATUS_DRIVER_OK   0x04
#define STATUS_FAILED      0x80

#define VIRTIO_NET_F_MAC (1u << 5)

#define VRING_DESC_F_NEXT  0x0001
#define VRING_DESC_F_WRITE 0x0002

#define VIRTQ_RX 0
#define VIRTQ_TX 1

#define VIRTIO_SEITENGROESSE 4096

/* Split-Virtqueue-Deskriptor — exakt das von der Spezifikation
 * vorgegebene 16-Byte-Layout, nicht verhandelbar/nicht projektspezifisch. */
struct vring_desc {
    uint64_t addr;
    uint32_t len;
    uint16_t flags;
    uint16_t next;
} __attribute__((packed));

/* Jedem gesendeten/empfangenen Rahmen wird dieser 10-Byte-Header
 * vorangestellt (Spezifikation: "Legacy Interface", ohne
 * VIRTIO_NET_F_MRG_RXBUF/VIRTIO_NET_F_HASH_REPORT — beide von uns
 * nicht ausgehandelt, siehe virtio_net.h). Da wir weder
 * VIRTIO_NET_F_CSUM noch VIRTIO_NET_F_GUEST_CSUM anbieten, bleibt er
 * bei uns immer komplett auf 0 (siehe virtio_net.h). */
struct virtio_net_hdr {
    uint8_t  flags;
    uint8_t  gso_type;
    uint16_t hdr_len;
    uint16_t gso_size;
    uint16_t csum_start;
    uint16_t csum_offset;
} __attribute__((packed));

#define VIRTIO_NET_HDR_LEN 10   /* sizeof(struct virtio_net_hdr) — als Konstante, um Missverstaendnisse durch Padding auszuschliessen */

#define VIRTIO_PUFFERGROESSE 1560   /* 10 Byte Header + bis zu 1550 Byte Rahmen, siehe virtio_net.h */
#define VIRTIO_VERWENDETE_DESKRIPTOREN 32   /* siehe virtio_net.c: nur ein Ausschnitt der vom Geraet gemeldeten Ringgroesse wird tatsaechlich benutzt */

struct virtio_queue {
    uint8_t* speicher;             /* DMA-Speicher fuer die gesamte Ringstruktur, seitenausgerichtet */
    struct vring_desc* desc;
    volatile uint16_t* avail_flags;
    volatile uint16_t* avail_idx;
    volatile uint16_t* avail_ring;
    volatile uint16_t* used_flags;
    volatile uint16_t* used_idx;
    struct { uint32_t id; uint32_t len; } volatile * used_ring;

    uint16_t geraet_groesse;       /* vom Geraet gemeldete, tatsaechliche Ringgroesse */
    uint16_t verwendet;            /* min(geraet_groesse, VIRTIO_VERWENDETE_DESKRIPTOREN) — siehe virtio_net.h */
    uint16_t naechster_avail_idx;  /* unsere eigene fortlaufende Zaehlung, nicht zurueckgesetzt */
    uint16_t letzter_used_idx;     /* zuletzt von uns gesehener used.idx-Stand */

    uint8_t* puffer[VIRTIO_VERWENDETE_DESKRIPTOREN];
};

struct virtio_net_karte {
    uint16_t io_basis;
    struct virtio_queue rx;
    struct virtio_queue tx;
};

static struct virtio_net_karte g_karten[NETDEV_MAX_KARTEN];
static int g_karten_anzahl = 0;
static int g_s3_modus = 0;   /* 1 = virtio_net_init() laeuft als Wiederherstellung nach dem Ruhezustand */

/* Groesse einer Split-Virtqueue nach Spezifikationsformel (Abschnitt
 * "Legacy Interface", vring_size-Berechnung): Deskriptor-Tabelle,
 * dann Available-Ring, dann auf eine Seitengrenze aufgerundet der
 * Used-Ring. Kein used_event/avail_event, da VIRTIO_RING_F_EVENT_IDX
 * nicht ausgehandelt wird (siehe virtio_net.h). */
static uint32_t virtqueue_used_offset(uint16_t groesse) {
    uint32_t desc_len = (uint32_t)groesse * (uint32_t)sizeof(struct vring_desc);
    uint32_t avail_len = 4 + (uint32_t)groesse * 2;
    uint32_t roh = desc_len + avail_len;
    return (roh + VIRTIO_SEITENGROESSE - 1) & ~((uint32_t)VIRTIO_SEITENGROESSE - 1);
}
static uint32_t virtqueue_gesamtgroesse(uint16_t groesse) {
    uint32_t used_len = 4 + (uint32_t)groesse * 8;
    return virtqueue_used_offset(groesse) + used_len;
}

static int virtqueue_einrichten(struct virtio_net_karte* k, struct virtio_queue* q, uint16_t index) {
    outw(k->io_basis + REG_QUEUE_SEL, index);
    uint16_t groesse = inw(k->io_basis + REG_QUEUE_NUM);
    if (groesse == 0) {
        serial_debug_print("[virtio-net] Warteschlange nicht vorhanden (Groesse 0).\n");
        return 0;
    }

    uint32_t gesamt = virtqueue_gesamtgroesse(groesse);
    if (!q->speicher) q->speicher = (uint8_t*)dma_alloc(gesamt, VIRTIO_SEITENGROESSE);
    if (!q->speicher) {
        serial_debug_print("[virtio-net] DMA-Speicher fuer Warteschlange fehlgeschlagen.\n");
        return 0;
    }
    memset(q->speicher, 0, gesamt);

    q->desc = (struct vring_desc*)q->speicher;
    q->avail_flags = (volatile uint16_t*)(q->speicher + (uint32_t)groesse * sizeof(struct vring_desc));
    q->avail_idx = q->avail_flags + 1;
    q->avail_ring = q->avail_flags + 2;

    uint8_t* used_basis = q->speicher + virtqueue_used_offset(groesse);
    q->used_flags = (volatile uint16_t*)used_basis;
    q->used_idx = q->used_flags + 1;
    q->used_ring = (void volatile*)(used_basis + 4);

    q->geraet_groesse = groesse;
    q->verwendet = (groesse < VIRTIO_VERWENDETE_DESKRIPTOREN) ? groesse : VIRTIO_VERWENDETE_DESKRIPTOREN;
    q->naechster_avail_idx = 0;
    q->letzter_used_idx = 0;

    uint32_t pfn = (uint32_t)(dma_phys(q->speicher) / VIRTIO_SEITENGROESSE);
    outl(k->io_basis + REG_QUEUE_PFN, pfn);
    return 1;
}

static int virtio_net_send(struct netdev* dev, const void* data, uint16_t len) {
    struct virtio_net_karte* k = (struct virtio_net_karte*)dev->priv;
    struct virtio_queue* q = &k->tx;

    if ((uint32_t)VIRTIO_NET_HDR_LEN + len > VIRTIO_PUFFERGROESSE) {
        serial_debug_print("[virtio-net] Rahmen groesser als Sendepuffer, verworfen.\n");
        return 0;
    }

    uint16_t slot = (uint16_t)(q->naechster_avail_idx % q->verwendet);

    /* Puffer wiederverwenden: Header immer neu auf 0 (siehe
     * virtio_net.h — wir handeln nie Pruefsummen-/GSO-Features aus,
     * der Header bleibt also immer bedeutungslos-leer), Nutzdaten
     * direkt dahinter. */
    memset(q->puffer[slot], 0, VIRTIO_NET_HDR_LEN);
    memcpy(q->puffer[slot] + VIRTIO_NET_HDR_LEN, data, len);

    q->desc[slot].addr = dma_phys(q->puffer[slot]);
    q->desc[slot].len = (uint32_t)VIRTIO_NET_HDR_LEN + len;
    q->desc[slot].flags = 0;   /* Geraet liest nur, keine Verkettung */
    q->desc[slot].next = 0;

    uint16_t avail_pos = (uint16_t)(q->naechster_avail_idx % q->geraet_groesse);
    q->avail_ring[avail_pos] = slot;
    mfence();
    *q->avail_idx = (uint16_t)(*q->avail_idx + 1);
    mfence();

    q->naechster_avail_idx++;
    outw(k->io_basis + REG_QUEUE_NOTIFY, VIRTQ_TX);
    return 1;
}

static void virtio_net_poll(struct netdev* dev) {
    struct virtio_net_karte* k = (struct virtio_net_karte*)dev->priv;
    struct virtio_queue* q = &k->rx;

    mfence();
    int neu_bestueckt = 0;
    while (q->letzter_used_idx != *q->used_idx) {
        uint16_t used_pos = (uint16_t)(q->letzter_used_idx % q->geraet_groesse);
        uint32_t slot = q->used_ring[used_pos].id;
        uint32_t gesamtlaenge = q->used_ring[used_pos].len;

        if (slot < q->verwendet && gesamtlaenge >= VIRTIO_NET_HDR_LEN &&
            gesamtlaenge <= VIRTIO_PUFFERGROESSE) {
            uint16_t rahmen_len = (uint16_t)(gesamtlaenge - VIRTIO_NET_HDR_LEN);
            netdev_empfangen(dev, q->puffer[slot] + VIRTIO_NET_HDR_LEN, rahmen_len);
        } else {
            serial_debug_print("[virtio-net] Unplausibler RX-Eintrag, uebersprungen.\n");
        }

        /* Denselben Deskriptor sofort wieder als verfuegbar melden —
         * derselbe Puffer wird fuer den naechsten ankommenden Rahmen
         * wiederverwendet (kein Neu-Allozieren pro Paket). */
        if (slot < q->verwendet) {
            uint16_t avail_pos = (uint16_t)(q->naechster_avail_idx % q->geraet_groesse);
            q->avail_ring[avail_pos] = (uint16_t)slot;
            mfence();
            *q->avail_idx = (uint16_t)(*q->avail_idx + 1);
            q->naechster_avail_idx++;
            neu_bestueckt = 1;
        }

        q->letzter_used_idx++;
    }
    mfence();
    /* Geraet anstossen: ist der Empfangsring waehrend eines grossen Schubs (z. B. 4-MB-Download) leergelaufen, wartet QEMU/virtio auf
     * eine Meldung ueber neue Puffer und liefert sonst nie wieder einen Rahmen (alle spaeteren Verbindungen scheiterten per Timeout). */
    if (neu_bestueckt) outw(k->io_basis + REG_QUEUE_NOTIFY, VIRTQ_RX);
}

static void rx_ring_befuellen(struct virtio_net_karte* k) {
    struct virtio_queue* q = &k->rx;
    for (uint16_t i = 0; i < q->verwendet; i++) {
        q->desc[i].addr = dma_phys(q->puffer[i]);
        q->desc[i].len = VIRTIO_PUFFERGROESSE;
        q->desc[i].flags = VRING_DESC_F_WRITE;   /* Geraet schreibt hinein */
        q->desc[i].next = 0;

        q->avail_ring[i] = i;
    }
    mfence();
    *q->avail_idx = q->verwendet;
    q->naechster_avail_idx = q->verwendet;
    mfence();
}

/* Neustart durch die Netzdiagnose (eth.c): derselbe Weg wie nach dem Ruhezustand. */
static void virtio_net_neu_starten(struct netdev* d) { (void)d; virtio_net_s3_wecken(); }

int virtio_net_init(void) {
    int gefunden = 0;
    int i = 0;
    while (1) {
        struct pci_device* dev = 0;
        for (; i < pci_geraete_anzahl(); i++) {
            struct pci_device* kandidat = pci_geraet_get(i);
            if (kandidat->vendor_id == VIRTIO_VENDOR_ID && kandidat->device_id == VIRTIO_NET_LEGACY_DEVICE_ID) {
                dev = kandidat; pci_beanspruchen(kandidat);
                break;
            }
        }
        if (!dev) break;
        i++;

        if (g_karten_anzahl >= NETDEV_MAX_KARTEN) {
            serial_debug_print("[virtio-net] Maximale Kartenzahl erreicht, weitere Karte ignoriert.\n");
            break;
        }

        if (pci_bar_ist_mmio(dev->bar[0])) {
            serial_debug_print("[virtio-net] Unerwartete MMIO-BAR0 (Modern-Only-Geraet?), uebersprungen.\n");
            continue;
        }
        uint16_t io = (uint16_t)pci_bar_io_port(dev->bar[0]);

        pci_bus_mastering_aktivieren(dev);

        struct virtio_net_karte* k = &g_karten[g_karten_anzahl];
        if (!g_s3_modus) memset(k, 0, sizeof(*k));
        k->io_basis = io;

        /* Handshake laut Spezifikation, Legacy-Variante (ohne
         * FEATURES_OK — das ist ein reines Virtio-1.0-"Modern"-Konzept). */
        outb(io + REG_STATUS, 0x00);   /* Reset */
        outb(io + REG_STATUS, STATUS_ACKNOWLEDGE);
        outb(io + REG_STATUS, STATUS_ACKNOWLEDGE | STATUS_DRIVER);

        uint32_t host_features = inl(io + REG_HOST_FEATURES);
        uint32_t gewaehlt = host_features & VIRTIO_NET_F_MAC;
        outl(io + REG_GUEST_FEATURES, gewaehlt);

        if (!virtqueue_einrichten(k, &k->rx, VIRTQ_RX)) {
            outb(io + REG_STATUS, STATUS_FAILED);
            continue;
        }
        if (!virtqueue_einrichten(k, &k->tx, VIRTQ_TX)) {
            outb(io + REG_STATUS, STATUS_FAILED);
            continue;
        }

        int puffer_fehler = 0;
        for (uint16_t r = 0; r < k->rx.verwendet; r++) {
            if (!k->rx.puffer[r]) k->rx.puffer[r] = (uint8_t*)dma_alloc(VIRTIO_PUFFERGROESSE, 8);
            if (!k->rx.puffer[r]) { puffer_fehler = 1; break; }
        }
        for (uint16_t t = 0; t < k->tx.verwendet; t++) {
            if (!k->tx.puffer[t]) k->tx.puffer[t] = (uint8_t*)dma_alloc(VIRTIO_PUFFERGROESSE, 8);
            if (!k->tx.puffer[t]) { puffer_fehler = 1; break; }
        }
        if (puffer_fehler) {
            serial_debug_print("[virtio-net] DMA-Speicher fuer Puffer fehlgeschlagen.\n");
            outb(io + REG_STATUS, STATUS_FAILED);
            continue;
        }

        rx_ring_befuellen(k);

        outb(io + REG_STATUS, STATUS_ACKNOWLEDGE | STATUS_DRIVER | STATUS_DRIVER_OK);

        uint8_t mac[6];
        if (gewaehlt & VIRTIO_NET_F_MAC) {
            for (int m = 0; m < 6; m++) mac[m] = inb(io + REG_CONFIG + (uint32_t)m);
        } else {
            /* Geraet bietet keine MAC-Konfiguration an (theoretisch
             * moeglich, in QEMU praktisch nie) — Ersatzadresse wie
             * beim e1000-Pfad, um nicht mit einer Nulladresse
             * weiterzumachen. */
            serial_debug_print("[virtio-net] Geraet bietet VIRTIO_NET_F_MAC nicht an, verwende Ersatzadresse.\n");
            mac[0] = 0x02; mac[1] = 0x00; mac[2] = 0x00; mac[3] = 0x00; mac[4] = 0x00;
            mac[5] = (uint8_t)(0xF0 + g_karten_anzahl);
        }

        char name[16];
        name[0] = 'e'; name[1] = 't'; name[2] = 'h'; name[3] = (char)('0' + g_karten_anzahl); name[4] = 0;

        if (g_s3_modus) { g_karten_anzahl++; gefunden++; continue; }
        struct netdev* nd = netdev_registrieren(name, mac);
        if (!nd) break;
        nd->send = virtio_net_send;
        nd->poll = virtio_net_poll;
        nd->neu_starten = virtio_net_neu_starten;
        nd->priv = k;

        serial_debug_print("[virtio-net] Karte initialisiert (Legacy-Transport).\n");
        g_karten_anzahl++;
        gefunden++;
    }
    return gefunden;
}

void virtio_net_s3_wecken(void) {
    int vorher = g_karten_anzahl;
    g_karten_anzahl = 0; g_s3_modus = 1;
    virtio_net_init();
    g_s3_modus = 0; g_karten_anzahl = vorher;
}
