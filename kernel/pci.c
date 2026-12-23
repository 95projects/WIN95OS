/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "pci.h"
#include "io.h"
#include "timer.h"
#include "vmm.h"
#include "serial.h"

/*
 * Siehe pci.h. Konfigurationsraum-Zugriff: Adresse in Port 0xCF8
 * schreiben, dann an Port 0xCFC lesen/schreiben — mit Byte-Genauigkeit,
 * weil 0xCFC selbst 8/16/32-Bit-Zugriffe erlaubt (die unteren zwei Bits
 * des Offsets waehlen die Byte-Lane innerhalb des 32-Bit-Worts).
 *
 * Adressformat (32 Bit):
 *   Bit 31    Enable-Bit (muss 1 sein)
 *   Bit 23-16 Bus
 *   Bit 15-11 Device
 *   Bit 10-8  Function
 *   Bit 7-2   Register (Doppelwort-Index, unterste 2 Bit immer 0)
 */

#define PCI_CONFIG_ADDRESS 0xCF8
#define PCI_CONFIG_DATA    0xCFC

static uint32_t pci_adresse_bauen(uint8_t bus, uint8_t dev, uint8_t func, uint8_t offset) {
    return (uint32_t)0x80000000
         | ((uint32_t)bus  << 16)
         | ((uint32_t)dev  << 11)
         | ((uint32_t)func << 8)
         | ((uint32_t)offset & 0xFC);
}

uint8_t pci_read8(uint8_t bus, uint8_t dev, uint8_t func, uint8_t offset) {
    outl(PCI_CONFIG_ADDRESS, pci_adresse_bauen(bus, dev, func, offset));
    return inb(PCI_CONFIG_DATA + (offset & 3));
}

uint16_t pci_read16(uint8_t bus, uint8_t dev, uint8_t func, uint8_t offset) {
    outl(PCI_CONFIG_ADDRESS, pci_adresse_bauen(bus, dev, func, offset));
    return inw(PCI_CONFIG_DATA + (offset & 2));
}

uint32_t pci_read32(uint8_t bus, uint8_t dev, uint8_t func, uint8_t offset) {
    outl(PCI_CONFIG_ADDRESS, pci_adresse_bauen(bus, dev, func, offset));
    return inl(PCI_CONFIG_DATA);
}

void pci_write8(uint8_t bus, uint8_t dev, uint8_t func, uint8_t offset, uint8_t wert) {
    outl(PCI_CONFIG_ADDRESS, pci_adresse_bauen(bus, dev, func, offset));
    outb(PCI_CONFIG_DATA + (offset & 3), wert);
}

void pci_write16(uint8_t bus, uint8_t dev, uint8_t func, uint8_t offset, uint16_t wert) {
    outl(PCI_CONFIG_ADDRESS, pci_adresse_bauen(bus, dev, func, offset));
    outw(PCI_CONFIG_DATA + (offset & 2), wert);
}

void pci_write32(uint8_t bus, uint8_t dev, uint8_t func, uint8_t offset, uint32_t wert) {
    outl(PCI_CONFIG_ADDRESS, pci_adresse_bauen(bus, dev, func, offset));
    outl(PCI_CONFIG_DATA, wert);
}

/* ─── Konfigurationsraum je Geraet (Port-Zugriff, VMD-ECAM oder keiner) ─── */

static uint32_t d_r32(struct pci_device* d, uint16_t off) {
    if (d->ecam) return *(volatile uint32_t*)(d->ecam + (off & 0xFFC));
    if (d->eltern >= 0) return 0xFFFFFFFFu;
    return pci_read32(d->bus, d->device, d->function, (uint8_t)off);
}
static uint16_t d_r16(struct pci_device* d, uint16_t off) {
    if (d->ecam) return *(volatile uint16_t*)(d->ecam + (off & 0xFFE));
    if (d->eltern >= 0) return 0xFFFF;
    return pci_read16(d->bus, d->device, d->function, (uint8_t)off);
}
static uint8_t d_r8(struct pci_device* d, uint16_t off) {
    if (d->ecam) return *(volatile uint8_t*)(d->ecam + (off & 0xFFF));
    if (d->eltern >= 0) return 0xFF;
    return pci_read8(d->bus, d->device, d->function, (uint8_t)off);
}
static void d_w32(struct pci_device* d, uint16_t off, uint32_t v) {
    if (d->ecam) { *(volatile uint32_t*)(d->ecam + (off & 0xFFC)) = v; (void)*(volatile uint32_t*)d->ecam; return; }
    if (d->eltern >= 0) return;
    pci_write32(d->bus, d->device, d->function, (uint8_t)off, v);
}
static void d_w16(struct pci_device* d, uint16_t off, uint16_t v) {
    if (d->ecam) { *(volatile uint16_t*)(d->ecam + (off & 0xFFE)) = v; (void)*(volatile uint32_t*)d->ecam; return; }
    if (d->eltern >= 0) return;
    pci_write16(d->bus, d->device, d->function, (uint8_t)off, v);
}

/* ─── Geraeteliste ─── */

static struct pci_device geraete[PCI_MAX_GERAETE];
static int geraete_anzahl = 0;

int pci_geraete_anzahl(void) { return geraete_anzahl; }

struct pci_device* pci_geraet_get(int index) {
    if (index < 0 || index >= geraete_anzahl) return 0;
    return &geraete[index];
}

struct pci_device* pci_finde_klasse(uint8_t class_code, uint8_t subclass, int ab_index) {
    for (int i = ab_index; i < geraete_anzahl; i++) {
        if (geraete[i].class_code == class_code && geraete[i].subclass == subclass) {
            return &geraete[i];
        }
    }
    return 0;
}

int pci_geraet_index(const struct pci_device* dev) {
    if (!dev) return -1;
    long diff = dev - geraete;   /* Zeigerarithmetik auf demselben Array */
    if (diff < 0 || diff >= geraete_anzahl) return -1;
    return (int)diff;
}

static void pci_geraet_erfassen(uint8_t bus, uint8_t dev, uint8_t func) {
    if (geraete_anzahl >= PCI_MAX_GERAETE) return;   /* Liste voll — sehr unwahrscheinlich */

    struct pci_device* g = &geraete[geraete_anzahl];
    g->bus = bus; g->device = dev; g->function = func;
    g->beansprucht = 0;
    g->ecam = 0; g->eltern = -1; g->vmd = 0;

    uint32_t w0 = pci_read32(bus, dev, func, 0x00);
    g->vendor_id = (uint16_t)(w0 & 0xFFFF);
    g->device_id = (uint16_t)(w0 >> 16);

    uint32_t w2 = pci_read32(bus, dev, func, 0x08);
    g->revision   = (uint8_t)(w2 & 0xFF);
    g->prog_if    = (uint8_t)((w2 >> 8) & 0xFF);
    g->subclass   = (uint8_t)((w2 >> 16) & 0xFF);
    g->class_code = (uint8_t)((w2 >> 24) & 0xFF);

    g->header_type = pci_read8(bus, dev, func, 0x0E);
    g->irq_line    = pci_read8(bus, dev, func, 0x3C);

    /* Nur Header-Typ 0x00 (normales Geraet) hat BARs an diesen
     * Offsets — Bruecken (Typ 0x01) und CardBus (Typ 0x02) legen dort
     * andere Dinge ab. Fuer die (seltenen) anderen Typen bleiben die
     * BARs einfach auf 0 — kein Geraet, das wir aktuell brauchen
     * (USB/AHCI/NVMe/Netzwerkkarten), liegt hinter einer PCI-Bruecke
     * mit eigenem Konfigurationsformat. */
    if ((g->header_type & 0x7F) == 0x00) {
        for (int i = 0; i < 6; i++) {
            g->bar[i] = pci_read32(bus, dev, func, (uint8_t)(0x10 + i * 4));
        }
    } else {
        for (int i = 0; i < 6; i++) g->bar[i] = 0;
    }

    geraete_anzahl++;
}


/* ─── Intel RST: VMD und RAID-Modus ──────────────────────────────────────
 * Zwei Wege, auf denen Intel Platten vor dem Betriebssystem "versteckt":
 *
 * 1) VMD (Volume Management Device). Der Controller (Klasse 0x0104, Intel)
 *    blendet eine eigene PCIe-Domaene ein. BAR0 (CFGBAR) ist ihr Konfigurations-
 *    raum als MMIO-Fenster im ECAM-Format, BAR2/BAR4 sind die Speicherfenster
 *    der Geraete dahinter. Die Firmware hat die Geraete dort schon eingerichtet
 *    (Linux vmd.c: "all VMD endpoints must be initially configured by platform
 *    BIOS"), wir lesen also Konfiguration und BARs aus dem ECAM-Fenster.
 *    Es werden nur Speichergeraete (Klasse 0x01) in die Liste aufgenommen --
 *    NVMe und AHCI pollen und brauchen keine VMD-Interrupt-Umleitung.
 *
 * 2) RAID-Modus ("RAID On") am SATA-Controller: die SATA-Ports erscheinen unter
 *    Klasse 0x0104 statt 0x0106 (AHCI-Registersatz bleibt), und NVMe-Platten
 *    werden in den AHCI-BAR "remappt": ab ABAR+0x4000 je 16 KB ein NVMe-
 *    Registersatz (Linux ahci-remap.h). Dafuer werden synthetische NVMe-Eintraege
 *    ohne eigenen Konfigurationsraum angelegt.
 */
#define PTE_MMIO_FLAGS (PTE_PRESENT | PTE_WRITABLE | PTE_NOCACHE | PTE_WRITETHROUGH)

static int g_vmd_controller = 0, g_vmd_geraete = 0, g_vmd_andere = 0, g_remap_nvme = 0, g_raid_sata = 0;
static int g_vmd_selbst = 0;   /* VMD-Controller, deren Domaene Win95OS selbst eingerichtet hat */
int pci_vmd_selbst_eingerichtet(void) { return g_vmd_selbst; }
int pci_vmd_controller(void) { return g_vmd_controller; }
int pci_vmd_geraete(void)    { return g_vmd_geraete; }
int pci_vmd_andere(void)     { return g_vmd_andere; }
int pci_remap_nvme(void)     { return g_remap_nvme; }
int pci_raid_modus_sata(void){ return g_raid_sata; }

static const uint16_t VMD_IDS[] = {
    0x201D, 0x28C0, 0x28C1, 0x467F, 0x4C3D, 0xA77F, 0x7D0B,
    0xAD0B, 0x9A0B, 0xB60B, 0xB06F, 0xB07F, 0xD70B, 0xD73B,
};
static int ist_vmd_id(uint16_t id) {
    for (unsigned i = 0; i < sizeof(VMD_IDS) / sizeof(VMD_IDS[0]); i++) if (VMD_IDS[i] == id) return 1;
    return 0;
}
static int ist_vmd(const struct pci_device* d) {
    return d->vendor_id == 0x8086 && d->class_code == 0x01 && d->subclass == 0x04 && ist_vmd_id(d->device_id);
}

/* Groesse eines BAR (Standard-Verfahren: Einsen schreiben, Maske lesen, Wert zurueck).
 * Die Speicherdecodierung des Geraets ist dabei kurz aus. 0 = unbekannt/ungueltig. */
static uint64_t bar_groesse(struct pci_device* d, int idx) {
    uint16_t off = (uint16_t)(0x10 + idx * 4);
    uint16_t cmd = d_r16(d, 0x04);
    d_w16(d, 0x04, (uint16_t)(cmd & ~0x7u));
    uint32_t lo = d_r32(d, off);
    int is64 = !(lo & 1) && (((lo >> 1) & 3) == 2);
    uint32_t hi = is64 ? d_r32(d, (uint16_t)(off + 4)) : 0;
    d_w32(d, off, 0xFFFFFFFFu);
    uint32_t mlo = d_r32(d, off);
    d_w32(d, off, lo);
    uint32_t mhi = 0;
    if (is64) {
        d_w32(d, (uint16_t)(off + 4), 0xFFFFFFFFu);
        mhi = d_r32(d, (uint16_t)(off + 4));
        d_w32(d, (uint16_t)(off + 4), hi);
    }
    d_w16(d, 0x04, cmd);
    uint64_t maske = (uint64_t)(mlo & 0xFFFFFFF0u) | ((uint64_t)mhi << 32);
    if (!is64) maske |= 0xFFFFFFFF00000000ULL;
    if (maske == 0 || maske == 0xFFFFFFFFFFFFFFF0ULL) return 0;
    return (~maske) + 1;
}

/* ECAM-Zugriff innerhalb eines VMD-Fensters */
struct vmd_ctx {
    uint64_t cfg_phys;
    uint64_t cfg_groesse;
    int      nr;           /* 1..n */
    int      busn_start;
    int      busn_start_bekannt;
    /* Selbst einrichten (Nov 2026), wenn die Firmware nichts konfiguriert hat: */
    int      bus_naechst;      /* zuletzt vergebene (absolute) Busnummer */
    int      bus_max;
    uint64_t mem_naechst, mem_ende;   /* frei in MEMBAR1 */
    int      mem_hoch;         /* MEMBAR1 liegt ueber 4 GB -> Prefetch-Fenster (64 Bit) der Bruecken */
};

static uint8_t* vmd_ecam(struct vmd_ctx* v, int idx, int dev, int fn) {
    uint64_t off = ((uint64_t)idx << 20) | ((uint64_t)dev << 15) | ((uint64_t)fn << 12);
    if (off + 0x1000 > v->cfg_groesse) return 0;
    uint64_t phys = v->cfg_phys + off;
    vmm_map_page(phys, phys, PTE_MMIO_FLAGS);
    return (uint8_t*)(uintptr_t)phys;
}

static void vmd_bus_scannen(struct vmd_ctx* v, int idx, int tiefe) {
    if (tiefe > 4) return;
    for (int dev = 0; dev < 32; dev++) {
        uint8_t* e0 = vmd_ecam(v, idx, dev, 0);
        if (!e0) return;
        uint32_t id0 = *(volatile uint32_t*)e0;
        if ((id0 & 0xFFFF) == 0xFFFF || id0 == 0) continue;
        int multi = (*(volatile uint8_t*)(e0 + 0x0E) & 0x80) != 0;
        for (int fn = 0; fn < (multi ? 8 : 1); fn++) {
            uint8_t* e = fn == 0 ? e0 : vmd_ecam(v, idx, dev, fn);
            if (!e) break;
            uint32_t w0 = *(volatile uint32_t*)e;
            if ((w0 & 0xFFFF) == 0xFFFF || w0 == 0) continue;
            uint32_t w2 = *(volatile uint32_t*)(e + 0x08);
            uint8_t ht = *(volatile uint8_t*)(e + 0x0E) & 0x7F;
            uint8_t kl = (uint8_t)(w2 >> 24), sk = (uint8_t)(w2 >> 16);

            if (ht == 1) {   /* Bruecke / Root-Port */
                uint16_t cmd = *(volatile uint16_t*)(e + 0x04);
                *(volatile uint16_t*)(e + 0x04) = (uint16_t)(cmd | 0x0007);
                int prim = *(volatile uint8_t*)(e + 0x18);
                int sek = *(volatile uint8_t*)(e + 0x19);
                if (!v->busn_start_bekannt && idx == 0) { v->busn_start = prim; v->busn_start_bekannt = 1; }
                if (sek != 0 && sek - v->busn_start > idx && sek - v->busn_start >= 0)
                    vmd_bus_scannen(v, sek - v->busn_start, tiefe + 1);
                continue;
            }
            if (ht != 0) continue;

            if (kl != 0x01) { g_vmd_andere++; continue; }   /* nur Speichergeraete aufnehmen */
            if (geraete_anzahl >= PCI_MAX_GERAETE) return;

            struct pci_device* g = &geraete[geraete_anzahl];
            g->bus = (uint8_t)(idx + v->busn_start); g->device = (uint8_t)dev; g->function = (uint8_t)fn;
            g->beansprucht = 0;
            g->vendor_id = (uint16_t)(w0 & 0xFFFF);
            g->device_id = (uint16_t)(w0 >> 16);
            g->revision = (uint8_t)w2;
            g->prog_if = (uint8_t)(w2 >> 8);
            g->subclass = sk;
            g->class_code = kl;
            g->header_type = *(volatile uint8_t*)(e + 0x0E);
            g->irq_line = 0;
            g->ecam = e; g->eltern = -1; g->vmd = (uint8_t)v->nr;
            for (int i = 0; i < 6; i++) g->bar[i] = *(volatile uint32_t*)(e + 0x10 + i * 4);
            uint16_t cmd = *(volatile uint16_t*)(e + 0x04);
            *(volatile uint16_t*)(e + 0x04) = (uint16_t)(cmd | 0x0006);   /* Speicher + Busmaster */
            geraete_anzahl++;
            g_vmd_geraete++;
        }
    }
}

/* ── Domaene selbst einrichten ──
 * Bootet die Firmware nicht von einer Platte hinter VMD, laesst sie die Domaene oft roh liegen: Root-Ports
 * ohne Busnummern, Platten ohne BAR. Linux (vmd.c) scannt und vergibt dann selbst (pci_scan_child_bus +
 * pci_assign_unassigned_bus_resources) aus MEMBAR1 - dasselbe hier, aber nur, wenn KEIN Root-Port auf
 * dem Wurzelbus eingerichtet ist (Mischzustaende bleiben unberuehrt). Ohne IOMMU-Umsetzung gilt:
 * Busadresse = physische Adresse im MEMBAR1-Fenster. I/O-BARs bekommen nichts (VMD leitet kein I/O). */
static int vmd_wurzel_roh(struct vmd_ctx* v) {
    int bruecken = 0, roh = 0;
    for (int dev = 0; dev < 32; dev++) {
        uint8_t* e = vmd_ecam(v, 0, dev, 0);
        if (!e) break;
        uint32_t id = *(volatile uint32_t*)e;
        if ((id & 0xFFFF) == 0xFFFF || id == 0) continue;
        int multi = (*(volatile uint8_t*)(e + 0x0E) & 0x80) != 0;
        for (int fn = 0; fn < (multi ? 8 : 1); fn++) {
            uint8_t* f = fn ? vmd_ecam(v, 0, dev, fn) : e;
            if (!f) break;
            uint32_t w = *(volatile uint32_t*)f;
            if ((w & 0xFFFF) == 0xFFFF || w == 0) continue;
            if ((*(volatile uint8_t*)(f + 0x0E) & 0x7F) != 1) continue;
            bruecken++;
            if (*(volatile uint8_t*)(f + 0x19) == 0) roh++;
        }
    }
    return bruecken > 0 && roh == bruecken;
}

static uint64_t ecam_bar_groesse(uint8_t* e, int idx, int* is64, int* io) {
    volatile uint32_t* b = (volatile uint32_t*)(e + 0x10 + idx * 4);
    uint32_t lo = *b;
    *io = lo & 1;
    *is64 = !*io && (((lo >> 1) & 3) == 2);
    *b = 0xFFFFFFFFu;
    uint32_t mlo = *b;
    *b = lo;
    uint32_t mhi = 0xFFFFFFFFu;
    if (*is64) { volatile uint32_t* h = b + 1; uint32_t hi = *h; *h = 0xFFFFFFFFu; mhi = *h; *h = hi; }
    if (*io) return 0;
    uint64_t m = (uint64_t)(mlo & 0xFFFFFFF0u) | ((uint64_t)mhi << 32);
    if ((mlo & 0xFFFFFFF0u) == 0 && (!*is64 || mhi == 0)) return 0;
    return (~m) + 1;
}

static void vmd_einrichten(struct vmd_ctx* v, int idx, int tiefe) {
    if (tiefe > 4) return;
    for (int dev = 0; dev < 32; dev++) {
        uint8_t* e0 = vmd_ecam(v, idx, dev, 0);
        if (!e0) return;
        uint32_t id0 = *(volatile uint32_t*)e0;
        if ((id0 & 0xFFFF) == 0xFFFF || id0 == 0) continue;
        int multi = (*(volatile uint8_t*)(e0 + 0x0E) & 0x80) != 0;
        for (int fn = 0; fn < (multi ? 8 : 1); fn++) {
            uint8_t* e = fn == 0 ? e0 : vmd_ecam(v, idx, dev, fn);
            if (!e) break;
            uint32_t w0 = *(volatile uint32_t*)e;
            if ((w0 & 0xFFFF) == 0xFFFF || w0 == 0) continue;
            uint8_t ht = *(volatile uint8_t*)(e + 0x0E) & 0x7F;
            volatile uint16_t* cmd = (volatile uint16_t*)(e + 0x04);
            *cmd = (uint16_t)(*cmd & ~0x7u);
            if (ht == 1) {
                if (v->bus_naechst >= v->bus_max) continue;
                int sek = ++v->bus_naechst;
                *(volatile uint8_t*)(e + 0x18) = (uint8_t)(idx + v->busn_start);
                *(volatile uint8_t*)(e + 0x19) = (uint8_t)sek;
                *(volatile uint8_t*)(e + 0x1A) = (uint8_t)v->bus_max;   /* vorlaeufig, damit der Scan durchkommt */
                v->mem_naechst = (v->mem_naechst + 0xFFFFF) & ~0xFFFFFULL;     /* Fenster: 1-MB-Raster */
                uint64_t von = v->mem_naechst;
                vmd_einrichten(v, sek - v->busn_start, tiefe + 1);
                *(volatile uint8_t*)(e + 0x1A) = (uint8_t)v->bus_naechst;
                v->mem_naechst = (v->mem_naechst + 0xFFFFF) & ~0xFFFFFULL;
                uint64_t bis = v->mem_naechst;
                *(volatile uint8_t*)(e + 0x1C) = 0xF0; *(volatile uint8_t*)(e + 0x1D) = 0x00;   /* kein I/O */
                *(volatile uint16_t*)(e + 0x30) = 0xFFFF; *(volatile uint16_t*)(e + 0x32) = 0;
                if (bis > von && !v->mem_hoch) {
                    *(volatile uint16_t*)(e + 0x20) = (uint16_t)((von >> 16) & 0xFFF0);
                    *(volatile uint16_t*)(e + 0x22) = (uint16_t)(((bis - 1) >> 16) & 0xFFF0);
                    *(volatile uint16_t*)(e + 0x24) = 0xFFF0; *(volatile uint16_t*)(e + 0x26) = 0;
                    *(volatile uint32_t*)(e + 0x28) = 0; *(volatile uint32_t*)(e + 0x2C) = 0;
                } else if (bis > von) {
                    /* ueber 4 GB: nur das Prefetch-Fenster kann 64 Bit (PCIe erlaubt dort auch Register-BARs) */
                    *(volatile uint16_t*)(e + 0x20) = 0xFFF0; *(volatile uint16_t*)(e + 0x22) = 0;
                    *(volatile uint16_t*)(e + 0x24) = (uint16_t)(((von >> 16) & 0xFFF0) | 1);
                    *(volatile uint16_t*)(e + 0x26) = (uint16_t)((((bis - 1) >> 16) & 0xFFF0) | 1);
                    *(volatile uint32_t*)(e + 0x28) = (uint32_t)(von >> 32);
                    *(volatile uint32_t*)(e + 0x2C) = (uint32_t)((bis - 1) >> 32);
                } else {
                    *(volatile uint16_t*)(e + 0x20) = 0xFFF0; *(volatile uint16_t*)(e + 0x22) = 0;
                    *(volatile uint16_t*)(e + 0x24) = 0xFFF0; *(volatile uint16_t*)(e + 0x26) = 0;
                }
                *cmd = (uint16_t)(*cmd | 0x0006);
                continue;
            }
            if (ht != 0) continue;
            int belegt = 0;
            for (int b = 0; b < 6; b++) {
                int is64, io;
                uint64_t g = ecam_bar_groesse(e, b, &is64, &io);
                if (g && g <= (64ULL << 20)) {
                    uint64_t a = (v->mem_naechst + g - 1) & ~(g - 1);
                    if (a + g <= v->mem_ende && (is64 || a + g <= 0x100000000ULL)) {
                        *(volatile uint32_t*)(e + 0x10 + b * 4) = (uint32_t)a | (*(volatile uint32_t*)(e + 0x10 + b * 4) & 0xF);
                        if (is64) *(volatile uint32_t*)(e + 0x14 + b * 4) = (uint32_t)(a >> 32);
                        v->mem_naechst = a + g;
                        belegt = 1;
                    }
                }
                if (is64) b++;
            }
            if (belegt) *cmd = (uint16_t)(*cmd | 0x0006);
        }
    }
}

static void vmd_erkennen(void) {
    int n = geraete_anzahl;
    for (int i = 0; i < n; i++) {
        struct pci_device* d = &geraete[i];
        if (!ist_vmd(d)) continue;
        uint64_t cfg = pci_bar_mmio_adresse(d, 0);
        if (cfg == 0) continue;
        g_vmd_controller++;
        d->beansprucht = 1;

        uint16_t cmd = d_r16(d, 0x04);
        if (!(cmd & 0x2)) d_w16(d, 0x04, (uint16_t)(cmd | 0x2));

        struct vmd_ctx v;
        v.cfg_phys = cfg;
        v.cfg_groesse = bar_groesse(d, 0);
        v.nr = g_vmd_controller;
        v.busn_start = 0; v.busn_start_bekannt = 0;
        if (v.cfg_groesse < (1ULL << 20)) continue;
        if (v.cfg_groesse > (256ULL << 20)) v.cfg_groesse = 256ULL << 20;

        /* Busnummer der Wurzel: laut VMCAP/VMCONFIG (Linux vmd.c) -- wird beim Scan der
         * Root-Ports ueber deren "Primary Bus"-Register bestaetigt bzw. ersetzt. */
        uint16_t vmcap = d_r16(d, 0x40);
        if (vmcap & 1) {
            switch ((d_r16(d, 0x44) >> 8) & 3) {
            case 1: v.busn_start = 128; break;
            case 2: case 3: v.busn_start = 224; break;
            default: v.busn_start = 0; break;
            }
        }
        v.bus_naechst = v.busn_start;
        v.bus_max = v.busn_start + (int)(v.cfg_groesse >> 20) - 1;
        if (v.bus_max > 255) v.bus_max = 255;
        v.mem_naechst = pci_bar_mmio_adresse(d, 2);
        { uint64_t g = bar_groesse(d, 2); v.mem_ende = v.mem_naechst ? v.mem_naechst + g : 0; }
        v.mem_hoch = v.mem_ende > 0x100000000ULL;
        if (v.mem_naechst && v.mem_ende > v.mem_naechst && vmd_wurzel_roh(&v)) {
            serial_debug_print("[pci] VMD: Domaene von der Firmware nicht eingerichtet, Win95OS vergibt Busse und Speicher selbst\n");
            d_w16(d, 0x04, (uint16_t)(d_r16(d, 0x04) | 0x6));
            vmd_einrichten(&v, 0, 0);
            g_vmd_selbst++;
        }
        vmd_bus_scannen(&v, 0, 0);
    }
}

static void raid_remap_erkennen(void) {
    int n = geraete_anzahl;
    for (int i = 0; i < n; i++) {
        struct pci_device* d = &geraete[i];
        if (d->vendor_id != 0x8086 || d->class_code != 0x01 || d->ecam) continue;
        if (d->subclass != 0x04 && d->subclass != 0x06) continue;
        if (ist_vmd(d)) continue;
        uint64_t abar = pci_bar_mmio_adresse(d, 5);
        if (abar == 0) continue;
        if (d->subclass == 0x04) { g_raid_sata++; d->beansprucht = 1; }

        uint64_t gr = bar_groesse(d, 5);
        if (gr < (512ULL << 10)) continue;   /* Remap nur bei grossem ABAR (>= 512 KB) */

        uint16_t cmd = d_r16(d, 0x04);
        if (!(cmd & 0x2)) d_w16(d, 0x04, (uint16_t)(cmd | 0x2));
        vmm_map_page(abar, abar, PTE_MMIO_FLAGS);
        volatile uint8_t* m = (volatile uint8_t*)(uintptr_t)abar;
        if (!(*(volatile uint32_t*)(m + 0xA4) & 1)) continue;         /* AHCI_VSCAP: Remap vorhanden? */
        uint32_t cap = *(volatile uint32_t*)(m + 0x800);             /* AHCI_REMAP_CAP (Bits 0..2) */
        for (int r = 0; r < 3; r++) {
            if (!(cap & (1u << r))) continue;
            if (*(volatile uint32_t*)(m + 0x880 + r * 0x80) != 0x010802u) continue;   /* NVMe-Klasse */
            if (geraete_anzahl >= PCI_MAX_GERAETE) return;

            uint64_t basis = abar + 0x4000ULL + (uint64_t)r * 0x4000ULL;
            struct pci_device* g = &geraete[geraete_anzahl];
            g->bus = 0; g->device = 0; g->function = 0;
            g->beansprucht = 1;
            g->vendor_id = 0x8086; g->device_id = 0;
            g->revision = 0; g->prog_if = 0x02; g->subclass = 0x08; g->class_code = 0x01;
            g->header_type = 0; g->irq_line = 0;
            g->bar[0] = (uint32_t)(basis & 0xFFFFFFF0u) | 0x4u;   /* 64-Bit-MMIO */
            g->bar[1] = (uint32_t)(basis >> 32);
            for (int b = 2; b < 6; b++) g->bar[b] = 0;
            g->ecam = 0; g->eltern = (int16_t)i; g->vmd = 0x80;
            geraete_anzahl++;
            g_remap_nvme++;
        }
    }
}

void pci_init(void) {
    geraete_anzahl = 0;

    for (int bus = 0; bus < 256; bus++) {
        for (int dev = 0; dev < 32; dev++) {
            uint16_t vendor = pci_read16((uint8_t)bus, (uint8_t)dev, 0, 0x00);
            if (vendor == 0xFFFF) continue;   /* kein Geraet an diesem Slot */

            uint8_t header_type = pci_read8((uint8_t)bus, (uint8_t)dev, 0, 0x0E);
            int multi = (header_type & 0x80) != 0;
            int max_func = multi ? 8 : 1;

            for (int func = 0; func < max_func; func++) {
                uint16_t v2 = pci_read16((uint8_t)bus, (uint8_t)dev, (uint8_t)func, 0x00);
                if (v2 == 0xFFFF) continue;   /* diese Funktion existiert nicht */
                pci_geraet_erfassen((uint8_t)bus, (uint8_t)dev, (uint8_t)func);
            }
        }
    }

    g_vmd_controller = g_vmd_geraete = g_vmd_andere = g_remap_nvme = g_raid_sata = 0;
    raid_remap_erkennen();
    vmd_erkennen();
}

/* ─── BAR-Interpretation ─── */

int pci_bar_ist_mmio(uint32_t bar_roh) {
    return (bar_roh & 0x1) == 0;   /* Bit 0: 0 = Memory Space, 1 = I/O Space */
}

int pci_bar_ist_64bit(uint32_t bar_roh) {
    if (!pci_bar_ist_mmio(bar_roh)) return 0;
    return ((bar_roh >> 1) & 0x3) == 2;   /* Bits 1-2: Typ, 2 = 64-Bit */
}

uint32_t pci_bar_io_port(uint32_t bar_roh) {
    return bar_roh & 0xFFFFFFFC;   /* untere 2 Bit sind Typ-Kennung, kein Teil der Adresse */
}

uint64_t pci_bar_mmio_adresse(struct pci_device* dev, int bar_index) {
    if (bar_index < 0 || bar_index > 5) return 0;

    uint32_t roh = dev->bar[bar_index];
    if (!pci_bar_ist_mmio(roh)) return 0;   /* falscher Aufruf — das ist eine I/O-BAR */

    uint64_t adresse = roh & 0xFFFFFFF0;   /* untere 4 Bit sind Typ-/Praefetch-Flags */

    if (pci_bar_ist_64bit(roh) && bar_index < 5) {
        uint64_t obere_haelfte = dev->bar[bar_index + 1];
        adresse |= (obere_haelfte << 32);
    }
    return adresse;
}

void pci_bus_mastering_aktivieren(struct pci_device* dev) {
    if (dev->eltern >= 0) {   /* Remap-NVMe: DMA laeuft ueber den SATA-Controller */
        struct pci_device* el = pci_geraet_get(dev->eltern);
        if (el) pci_bus_mastering_aktivieren(el);
        return;
    }
    /* Energiezustand D0 sicherstellen (Nov 2026): Das vorherige System (z. B. Linux beim Herunterfahren) kann das Geraet in
       D3hot zurueckgelassen haben; dann antwortet es nicht. Gilt fuer alle Treiber, die hierueber Bus-Mastering einschalten. */
    {
        int pm = pci_find_capability(dev, 0x01);
        if (pm >= 0) {
            uint16_t pmcsr = d_r16(dev, (uint16_t)(pm + 4));
            if (pmcsr & 3) {
                d_w16(dev, (uint16_t)(pm + 4), (uint16_t)(pmcsr & ~3u));
                timer_busy_delay_ms(20);   /* Spezifikation: mind. 10 ms nach D3hot -> D0 */
                serial_debug_print("[pci] Geraet aus Stromsparzustand D"); serial_debug_putc((char)('0' + (pmcsr & 3))); serial_debug_print(" nach D0 geholt.\n");
            }
        }
    }
    uint16_t cmd = d_r16(dev, 0x04);
    cmd |= (1 << 2);   /* Bit 2: Bus Master Enable */
    d_w16(dev, 0x04, cmd);
}

void pci_geraet_aufwecken(struct pci_device* dev, uint16_t out[6]) {
    for (int i = 0; i < 6; i++) out[i] = 0xFFFF;
    if (dev->eltern >= 0) return;
    out[0] = d_r16(dev, 0x04);
    int pm = pci_find_capability(dev, 0x01);
    if (pm >= 0) {
        out[1] = d_r16(dev, (uint16_t)(pm + 4));
        if (out[1] & 3) {
            d_w16(dev, (uint16_t)(pm + 4), (uint16_t)(out[1] & ~3u));
            timer_busy_delay_ms(20);   /* Spezifikation: mind. 10 ms nach D3hot -> D0 */
        }
        out[4] = d_r16(dev, (uint16_t)(pm + 4));
    }
    int pe = pci_find_capability(dev, 0x10);
    if (pe >= 0) {
        uint16_t lc = d_r16(dev, (uint16_t)(pe + 0x10));
        out[2] = lc;
        if (lc & 0x103) d_w16(dev, (uint16_t)(pe + 0x10), (uint16_t)(lc & ~0x103u));   /* ASPM L0s/L1 und Clock-PM aus */
        out[5] = d_r16(dev, (uint16_t)(pe + 0x10));
    }
    uint16_t cmd = d_r16(dev, 0x04);
    cmd |= 0x0006;                 /* Memory Space + Bus Master */
    cmd &= (uint16_t)~(1u << 10);  /* Interrupt-Disable aus */
    d_w16(dev, 0x04, cmd);
    out[3] = d_r16(dev, 0x04);
}

int pci_find_capability(struct pci_device* dev, uint8_t cap_id) {
    uint16_t status = d_r16(dev, 0x06);
    if (!(status & (1u << 4))) return -1;   /* "Capabilities List" nicht vorhanden */

    uint8_t offset = d_r8(dev, 0x34) & 0xFC;
    for (int sicherung = 0; sicherung < 48 && offset != 0; sicherung++) {
        uint8_t gefundene_id = d_r8(dev, offset);
        if (gefundene_id == cap_id) return offset;
        offset = d_r8(dev, offset + 1) & 0xFC;
    }
    return -1;
}

int pci_msix_aktivieren(struct pci_device* dev) {
    #define PCI_CAP_ID_MSIX 0x11
    int offset = pci_find_capability(dev, PCI_CAP_ID_MSIX);
    if (offset < 0) return 0;

    /* Message-Control-Wort liegt bei Capability-Offset + 2. Bit 15 =
     * MSI-X Enable, Bit 14 = Function Mask (bewusst unangetastet
     * lassen — 0 bedeutet "nicht global maskiert"), Bits 10:0 =
     * Table Size - 1 (read-only, nicht veraendern). */
    uint16_t msgctl = d_r16(dev, (uint8_t)(offset + 2));
    msgctl |= (1u << 15);
    d_w16(dev, (uint8_t)(offset + 2), msgctl);
    return 1;
}

/* Echter PCI-Power-State-Zyklus (D0 -> D3hot -> D0) ueber die
 * Power-Management-Capability (Cap-ID 0x01). Geht tiefer als ein
 * reiner xHCI-eigener HCRST: schaltet die Funktion aus PCI-Bus-Sicht
 * komplett aus und wieder ein, inklusive Power-Domains, die der
 * eigentliche Geraetetreiber gar nicht direkt ansprechen kann (z.B.
 * gemeinsame Takt-/PLL-Versorgung fuer den ganzen Controller, nicht
 * nur einzelne Ports). Hintergrund: auf echter Hardware beobachtet,
 * dass eine angeschlossene Maus-LED beim OS-Handoff ausgeht und mit
 * unserem OS nie wieder angeht, waehrend Windows/Linux sie zuverlaessig
 * reaktivieren — siehe XHCI_REAL_HARDWARE_BUG.md. Gibt 1 zurueck, wenn
 * eine PM-Capability gefunden und der Zyklus durchgefuehrt wurde. */
int pci_power_cycle_d3_d0(struct pci_device* dev) {
    #define PCI_CAP_ID_PM 0x01
    int offset = pci_find_capability(dev, PCI_CAP_ID_PM);
    if (offset < 0) return 0;

    uint8_t pmcsr_offset = (uint8_t)(offset + 4);   /* PMCSR: 16-Bit, Bits 1:0 = Power State */

    uint16_t pmcsr = d_r16(dev, pmcsr_offset);
    pmcsr = (uint16_t)((pmcsr & ~0x3u) | 0x3u);   /* D3hot */
    d_w16(dev, pmcsr_offset, pmcsr);
    timer_busy_delay_ms(20);   /* xHCI-/PCI-PM-Spezifikation: min. 10ms Aufenthalt in D3hot */

    pmcsr = d_r16(dev, pmcsr_offset);
    pmcsr = (uint16_t)(pmcsr & ~0x3u);   /* zurueck nach D0 */
    d_w16(dev, pmcsr_offset, pmcsr);
    timer_busy_delay_ms(20);   /* PCI-PM-Spezifikation: bis zu 10ms Erholzeit nach D0 */

    return 1;
}

/* PCIe Function-Level-Reset (FLR) — deutlich haerter als der PCI-
 * Power-Zyklus oben. Der Power-Zyklus schaltet nur die Power-
 * Management-Zustaende der Funktion um; FLR ist architektonisch
 * dazu gedacht, WIRKLICH JEDEN internen Zustand der PCIe-Funktion
 * zurueckzusetzen — vergleichbar mit einem echten Neustecken der
 * Karte, nur ohne physisch den Slot anzufassen. Hintergrund: nach
 * Power-Zyklus UND xHCI-eigenem HCRST bleibt der MFINDEX-Zaehler auf
 * dem AMD-Board trotzdem eingefroren, waehrend administrative
 * Kommandos (Enable Slot, Address Device mit BSR=1) normal
 * funktionieren — das riecht nach einem tieferen, von HCRST nicht
 * erfassten Ausfuehrungszustand, den nur FLR erreichen koennte.
 * Noch UNBESTAETIGT, siehe XHCI_REAL_HARDWARE_BUG.md.
 *
 * WICHTIG: FLR kann die Command-Register-Bits (Bus Master Enable,
 * Memory Space Enable) auf ihre Power-on-Standardwerte zuruecksetzen.
 * Aufrufer MUSS pci_bus_mastering_aktivieren() (und jede sonstige
 * Command-Register-Einstellung) danach erneut aufrufen — bei uns
 * passiert das ohnehin schon spaeter im xHCI-Bringup, aber das gilt
 * es im Hinterkopf zu behalten, falls FLR anderswo wiederverwendet
 * wird. BAR-Werte selbst werden von FLR laut Spezifikation NICHT
 * garantiert zurueckgesetzt (in der Praxis behalten die meisten
 * Implementierungen sie), pruefen kostet aber nichts. Gibt 1 zurueck,
 * wenn die Funktion FLR-faehig ist und der Reset durchgefuehrt wurde,
 * 0 wenn keine PCIe-Capability oder keine FLR-Unterstuetzung
 * gefunden wurde. */
int pci_flr_versuchen(struct pci_device* dev) {
    #define PCI_CAP_ID_PCIE 0x10
    int offset = pci_find_capability(dev, PCI_CAP_ID_PCIE);
    if (offset < 0) return 0;

    uint8_t devcap_offset = (uint8_t)(offset + 0x04);
    uint8_t devctl_offset = (uint8_t)(offset + 0x08);

    uint32_t devcap = d_r32(dev, devcap_offset);
    if (!(devcap & (1u << 28))) return 0;   /* FLR Capable Bit nicht gesetzt */

    uint16_t devctl = d_r16(dev, devctl_offset);
    devctl |= (1u << 15);   /* Initiate Function Level Reset */
    d_w16(dev, devctl_offset, devctl);

    /* PCIe-Spezifikation: kein eigenes "FLR fertig"-Bit in Device
     * Control/Status — Software MUSS eine feste Mindestzeit warten,
     * bevor die Funktion wieder angesprochen wird. 100ms ist der in
     * der Spezifikation empfohlene sichere Wert. */
    timer_busy_delay_ms(100);

    return 1;
}

/* FLR mit Zustandssicherung: Der Konfigurationskopf (BARs, Command, Interrupt-Zeile) wird vorher gelesen und danach zurueckgeschrieben,
 * weil eine Funktion nach FLR ihre Konfigurationsregister auf Standardwerte hat (wie Linux' pci_reset_function() + pci_restore_state()).
 * Bus-Master wird vorher abgeschaltet, damit keine DMA-Zugriffe mehr laufen. 1 = durchgefuehrt und Kopf wieder da, 0 = nicht moeglich. */
int pci_flr_mit_zustand(struct pci_device* dev) {
    if (!dev || dev->eltern >= 0) return 0;
    uint32_t kopf[16];
    for (int j = 0; j < 16; j++) kopf[j] = d_r32(dev, (uint16_t)(4 * j));
    uint16_t cmd = (uint16_t)kopf[1];
    d_w16(dev, 0x04, (uint16_t)(cmd & ~0x4u));
    timer_busy_delay_ms(20);
    if (!pci_flr_versuchen(dev)) { d_w16(dev, 0x04, cmd); return 0; }
    for (int i = 0; i < 1000; i++) {                       /* bis die Funktion wieder antwortet (Vendor-ID lesbar) */
        if ((d_r32(dev, 0) & 0xFFFFu) == (kopf[0] & 0xFFFFu)) break;
        timer_busy_delay_ms(1);
    }
    for (uint16_t off = 0x10; off <= 0x24; off += 4) d_w32(dev, off, kopf[off / 4]);   /* BAR0..5 */
    d_w32(dev, 0x30, kopf[12]);                            /* Erweiterungs-ROM-BAR */
    d_w16(dev, 0x3C, (uint16_t)kopf[15]);                  /* Interrupt-Zeile/-Pin */
    d_w16(dev, 0x0C, (uint16_t)kopf[3]);                   /* Cache-Line-Size/Latenz */
    d_w16(dev, 0x04, cmd);
    return 1;
}

void pci_beanspruchen(struct pci_device* dev) {
    if (dev) dev->beansprucht = 1;
}

/* ─── Ruhezustand (S3, siehe s3.c): Konfigurationsraum sichern/zurueckschreiben ───────────
 *
 * Nach dem Aufwachen sind BARs/Command-Register vieler Geraete zurueckgesetzt, sofern die
 * Firmware sie nicht selbst wiederherstellt. Vorgehen wie Linux' pci_restore_state(): nur
 * Dwords, die vom gesicherten Wert abweichen, zuerst die BARs/Bruecken-Fenster, das
 * Command-Register ganz zuletzt (16-Bit-Zugriff, damit die RW1C-Statusbits unberuehrt bleiben).
 * Geraete in D3 werden zurueck nach D0 geholt. Es wird nur der Standard-Kopf (0x00..0x3F)
 * behandelt, keine Capabilities (MSI/PCIe) -- die Treiber benutzen weder MSI noch MSI-X. */
static uint32_t g_pci_s3_kopf[PCI_MAX_GERAETE][16];
static uint8_t  g_pci_s3_gueltig[PCI_MAX_GERAETE];
static int      g_pci_s3_geraete = 0;

void pci_s3_sichern(void) {
    g_pci_s3_geraete = geraete_anzahl;
    for (int i = 0; i < geraete_anzahl; i++) {
        struct pci_device* d = &geraete[i];
        g_pci_s3_gueltig[i] = 0;
        if (d->eltern >= 0) continue;                       /* kein eigener Konfigurationsraum */
        uint32_t id = d_r32(d, 0);
        if ((id & 0xFFFF) == 0xFFFF || (id & 0xFFFF) == 0) continue;
        for (int j = 0; j < 16; j++) g_pci_s3_kopf[i][j] = d_r32(d, (uint16_t)(4 * j));
        g_pci_s3_gueltig[i] = 1;
    }
}

int pci_s3_wiederherstellen(void) {
    int geaendert = 0;
    for (int i = 0; i < g_pci_s3_geraete && i < geraete_anzahl; i++) {
        struct pci_device* d = &geraete[i];
        if (!g_pci_s3_gueltig[i]) continue;
        const uint32_t* s = g_pci_s3_kopf[i];
        uint32_t id = d_r32(d, 0);
        if ((id & 0xFFFF) != (s[0] & 0xFFFF)) continue;     /* antwortet nicht mehr/anderes Geraet */

        /* aus D3 holen (Konfigurationsraum ist in D3hot nur eingeschraenkt gueltig) */
        int pm = pci_find_capability(d, 0x01);
        if (pm >= 0) {
            uint16_t p = d_r16(d, (uint16_t)(pm + 4));
            if (p & 3) { d_w16(d, (uint16_t)(pm + 4), (uint16_t)(p & ~3u)); timer_busy_delay_ms(10); geaendert++; }
        }

        int bruecke = ((s[3] >> 16) & 0x7F) == 1;
        int ndw = 0;
        /* Dwords von hinten nach vorn (0x3C .. 0x10), wie Linux */
        for (int j = 15; j >= 4; j--) {
            uint16_t off = (uint16_t)(4 * j);
            uint32_t soll = s[j];
            if (bruecke) {
                if (off == 0x1C) {                          /* obere Haelfte = Sekundaer-Status (RW1C) */
                    if ((d_r16(d, 0x1C)) != (uint16_t)soll) { d_w16(d, 0x1C, (uint16_t)soll); ndw++; }
                    continue;
                }
                if (off == 0x3C) {                          /* Bridge-Control (0x3E) getrennt */
                    if (d_r16(d, 0x3C) != (uint16_t)soll) { d_w16(d, 0x3C, (uint16_t)soll); ndw++; }
                    if (d_r16(d, 0x3E) != (uint16_t)(soll >> 16)) { d_w16(d, 0x3E, (uint16_t)(soll >> 16)); ndw++; }
                    continue;
                }
            } else {
                if (off == 0x28 || off == 0x2C || off == 0x34 || off == 0x38) continue;   /* nur lesbar bzw. reserviert */
                if (off == 0x3C) {
                    if (d_r16(d, 0x3C) != (uint16_t)soll) { d_w16(d, 0x3C, (uint16_t)soll); ndw++; }
                    continue;
                }
            }
            if (off == 0x34) continue;                       /* Capability-Zeiger: nur lesbar */
            if (d_r32(d, off) != soll) { d_w32(d, off, soll); ndw++; }
        }
        /* Cache-Line-Size / Latency-Timer */
        if (d_r8(d, 0x0C) != (uint8_t)s[3]) { d_w16(d, 0x0C, (uint16_t)(d_r16(d, 0x0C) & 0xFF00u) | (uint8_t)s[3]); ndw++; }
        /* Command-Register zuletzt (16 Bit) */
        if (d_r16(d, 0x04) != (uint16_t)s[1]) { d_w16(d, 0x04, (uint16_t)s[1]); ndw++; }
        if (ndw) {
            geaendert++;
            serial_debug_print("[pci] S3: Geraet "); serial_debug_put_hex(d->bus, 2); serial_debug_print(":");
            serial_debug_put_hex(d->device, 2); serial_debug_print(".");
            serial_debug_put_hex(d->function, 1); serial_debug_print(" Konfiguration wiederhergestellt (");
            serial_debug_put_hex((uint64_t)ndw, 2); serial_debug_print(" Felder)\n");
        }
    }
    return geaendert;
}

/* PME (Power Management Event) eines PCI-Geraets freigeben/sperren (PCI-PM-Capability, Konfigurationsregister PMCSR).
 * an=1: PME_En setzen, altes PME_Status loeschen. an=0: PME_En loeschen; *status_war = PME_Status vor dem Loeschen.
 * Rueckgabe: 0 = ok, -1 = keine PM-Capability, -2 = das Geraet meldet PME aus D0 nicht (PMC Bit 11). Das Geraet bleibt in D0. */
int pci_pme_setzen(uint8_t bus, uint8_t dev, uint8_t func, int an, int* status_war) {
    if (status_war) *status_war = 0;
    struct pci_device* d = 0;
    for (int i = 0; i < pci_geraete_anzahl(); i++) {
        struct pci_device* k = pci_geraet_get(i);
        if (k && k->bus == bus && k->device == dev && k->function == func) { d = k; break; }
    }
    if (!d) return -1;
    int pm = pci_find_capability(d, 0x01);
    if (pm <= 0) return -1;
    uint16_t pmc = pci_read16(bus, dev, func, (uint8_t)(pm + 2));
    if (an && !(pmc & (1u << 11))) return -2;
    uint16_t cs = pci_read16(bus, dev, func, (uint8_t)(pm + 4));
    if (status_war) *status_war = (cs & (1u << 15)) != 0;
    uint16_t neu = (uint16_t)(cs & ~(1u << 8));       /* PME_En aus; Bit 15 (RW1C) unten gezielt */
    if (an) neu |= (1u << 8);
    neu |= (1u << 15);                                 /* Status loeschen */
    pci_write16(bus, dev, func, (uint8_t)(pm + 4), neu);
    return 0;
}
