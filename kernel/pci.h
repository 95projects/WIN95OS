/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef PCI_H
#define PCI_H

#include <stdint.h>

/*
 * PCI-Enumeration (Phase 8a, Abschnitt 2 des Plans)
 *
 * Wird von USB (8a), Netzwerkkarte (8b) und AHCI/NVMe (8c) gleichermassen
 * gebraucht — "einmal bauen, mehrfach nutzen" (Plan-Formulierung fuer die
 * DMA-Verwaltung, gilt hier genauso).
 *
 * Zugriff ueber Ports 0xCF8 (Adresse) / 0xCFC (Daten) — der klassische
 * "Configuration Access Mechanism #1", auf jedem x86-System vorhanden,
 * auch ohne PCIe/MMCONFIG. Reicht fuer alles, was wir brauchen.
 *
 * Enumeration ist ein flacher Scan aller 256 Busse x 32 Geraete x
 * (1 oder 8) Funktionen — kein Abklettern der Bruecken-Hierarchie.
 * Busnummern sind auf x86 systemweit eindeutig und werden von der
 * Firmware schon vergeben, bevor der Kernel startet — der flache Scan
 * findet deshalb alles, ohne die Bruecken selbst verstehen zu muessen.
 * Uebliche Vereinfachung, kein Sonderfall.
 */

#define PCI_MAX_GERAETE 256   /* war 64: echte Mainboards haben mit Bruecken/Root-Ports
                                * schnell 40-80 Funktionen; ueberzaehlige wurden still verworfen */

struct pci_device {
    uint8_t  bus;
    uint8_t  device;
    uint8_t  function;

    uint16_t vendor_id;
    uint16_t device_id;

    uint8_t  revision;
    uint8_t  prog_if;      /* Programmierschnittstelle — bei USB z.B.
                             * 0x00=UHCI, 0x10=OHCI, 0x20=EHCI, 0x30=xHCI */
    uint8_t  subclass;
    uint8_t  class_code;   /* 0x0C = Serial Bus Controller (USB liegt hier) */

    uint8_t  header_type;
    uint8_t  irq_line;
    uint8_t  beansprucht;  /* 1 = ein Treiber hat dieses Geraet uebernommen */

    /* Rohe BAR-Werte — siehe pci_bar_* unten fuer die Interpretation.
     * Bei einer 64-Bit-MMIO-BAR liegt die obere Haelfte im jeweils
     * naechsten Index (Standard-PCI-Konvention). */
    uint32_t bar[6];

    /* Geraete ausserhalb des normalen Konfigurationsraums (Intel RST/VMD):
     *  ecam   != 0 : Konfigurationsraum liegt als MMIO-Fenster im Speicher
     *                (Geraet hinter einem VMD-Controller; bus/device/function
     *                 gelten nur innerhalb dieser versteckten Domaene).
     *  eltern >= 0 : Geraet hat KEINEN eigenen Konfigurationsraum (NVMe-Platte,
     *                die der RAID-Modus hinter dem SATA-Controller einblendet);
     *                eltern = Listenindex dieses SATA-Controllers.
     *  vmd         : 0 = normales PCI, 1..n = hinter VMD-Controller n, 0x80 = Remap-NVMe. */
    uint8_t* ecam;
    int16_t  eltern;
    uint8_t  vmd;
};

void pci_init(void);

/* Ergebnis der RST/VMD-Erkennung (siehe pci_init) -- fuer den Geraete-Manager. */
int pci_vmd_controller(void);     /* Zahl der Intel-VMD-Controller */
int pci_vmd_geraete(void);        /* Speichergeraete hinter VMD, die als Geraet eingetragen wurden */
int pci_vmd_andere(void);         /* weitere Geraete hinter VMD (nicht ansprechbar) */
int pci_vmd_selbst_eingerichtet(void);   /* VMD-Domaenen, die Win95OS selbst eingerichtet hat (Firmware liess sie roh) */
int pci_remap_nvme(void);         /* NVMe-Platten hinter dem SATA-Controller im RAID-Modus */
int pci_raid_modus_sata(void);    /* Intel-SATA-Controller im RAID-Modus (Klasse 0x0104) */

/* Ein Treiber meldet: dieses Geraet gehoert mir (Geraete-Manager: nicht "Unbekannt"). */
void pci_beanspruchen(struct pci_device* dev);

int pci_geraete_anzahl(void);
int pci_pme_setzen(uint8_t bus, uint8_t dev, uint8_t func, int an, int* status_war);   /* PME-Weckfreigabe, siehe pci.c */
struct pci_device* pci_geraet_get(int index);

/* Erstes Geraet mit passender Klasse/Subklasse finden (oder NULL).
 * ab_index erlaubt eine Fortsetzungssuche nach weiteren Treffern
 * (z.B. mehrere USB-Controller im selben System). */
struct pci_device* pci_finde_klasse(uint8_t class_code, uint8_t subclass, int ab_index);

/* Konfigurationsraum direkt lesen/schreiben — fuer Faelle ausserhalb
 * der pci_device-Struktur (z.B. Command-Register aendern). offset
 * muss nicht ausgerichtet sein, wird intern korrekt behandelt. */
uint8_t  pci_read8(uint8_t bus, uint8_t dev, uint8_t func, uint8_t offset);
uint16_t pci_read16(uint8_t bus, uint8_t dev, uint8_t func, uint8_t offset);
uint32_t pci_read32(uint8_t bus, uint8_t dev, uint8_t func, uint8_t offset);
void     pci_write8(uint8_t bus, uint8_t dev, uint8_t func, uint8_t offset, uint8_t wert);
void     pci_write16(uint8_t bus, uint8_t dev, uint8_t func, uint8_t offset, uint16_t wert);
void     pci_write32(uint8_t bus, uint8_t dev, uint8_t func, uint8_t offset, uint32_t wert);

/* BAR-Interpretation. bar_roh ist der unveraenderte Wert aus
 * pci_device.bar[i] (Typ-Bits noch enthalten). */
int      pci_bar_ist_mmio(uint32_t bar_roh);     /* 0 = I/O-Space-BAR */

/* Den rohen Index eines schon gefundenen Geraets in der internen
 * Liste zurueckgeben — fuer eine Fortsetzungssuche mit
 * pci_finde_klasse(..., index+1), wenn nach WEITEREN Treffern gesucht
 * werden soll. -1, falls dev NULL ist oder nicht aus dieser Liste
 * stammt (sollte praktisch nie vorkommen). */
int      pci_geraet_index(const struct pci_device* dev);
int      pci_bar_ist_64bit(uint32_t bar_roh);    /* nur relevant wenn MMIO */
uint32_t pci_bar_io_port(uint32_t bar_roh);       /* fuer I/O-Space-BARs */

/* Vollstaendige (ggf. 64-Bit) MMIO-Adresse einer BAR — behandelt die
 * automatisch die zweite Haelfte bei 64-Bit-BARs. */
uint64_t pci_bar_mmio_adresse(struct pci_device* dev, int bar_index);

/* Bus Mastering aktivieren (Command-Register Bit 2) — ohne das kein
 * DMA moeglich, siehe Plan. */
void pci_bus_mastering_aktivieren(struct pci_device* dev);

/* Karte fuer MMIO-Zugriff vorbereiten: Energiezustand D0 (falls D1-D3), Memory Space + Bus Master an, ASPM/Clock-PM aus.
 * Werte (Kommandoregister, PMCSR, Link-Control) vorher/nachher in out[0..5] (0xFFFF = nicht vorhanden). */
void pci_geraet_aufwecken(struct pci_device* dev, uint16_t out[6]);

/* Generischer PCI-Capability-Walker (verschieden von den xHCI-eigenen
 * Extended Capabilities in xhci.c — das hier ist die Capabilities-
 * Liste im PCI-Konfigurationsraum selbst, Kette ab Offset 0x34).
 * Gibt den Config-Space-Offset der Capability mit gegebener cap_id
 * zurueck, oder -1 falls nicht vorhanden. */
int pci_find_capability(struct pci_device* dev, uint8_t cap_id);

/* MSI-X-Capability global aktivieren (Bit 15 im Message-Control-Wort),
 * ohne Function-Mask oder einzelne Vektoren anzufassen. Manche
 * Chipsatz-xHCI-Controller mit interner Firmware starten offenbar
 * erst dann vollstaendig (inkl. Frame-Timer), wenn dieses Bit gesetzt
 * ist — auch wenn man die Interrupts selbst gar nicht bedient (siehe
 * XHCI_REAL_HARDWARE_BUG.md, Linux-Vergleichsdump zeigt "MSI-X:
 * Enable+" auf einem nachweislich laufenden System). Gibt 1 zurueck,
 * wenn eine MSI-X-Capability gefunden und aktiviert wurde, sonst 0. */
int pci_msix_aktivieren(struct pci_device* dev);

/* Echter PCI-Power-State-Zyklus (D0 -> D3hot -> D0) ueber die
 * Power-Management-Capability. Siehe Implementierung in pci.c fuer
 * Hintergrund. Gibt 1 zurueck, wenn eine PM-Capability gefunden und
 * der Zyklus durchgefuehrt wurde. */
int pci_power_cycle_d3_d0(struct pci_device* dev);

/* PCIe Function-Level-Reset (FLR) — haerter als pci_power_cycle_d3_d0().
 * Siehe pci.c fuer Details. 1 = durchgefuehrt, 0 = keine PCIe-Capability
 * oder Funktion nicht FLR-faehig. */
int pci_flr_versuchen(struct pci_device* dev);
int pci_flr_mit_zustand(struct pci_device* dev);   /* FLR + Konfigurationskopf (BARs, Command) wiederherstellen */

/* Ruhezustand (S3): Konfigurationsraum aller Geraete sichern / nach dem Aufwachen zurueckschreiben.
 * Rueckgabe von pci_s3_wiederherstellen(): Zahl der Geraete, an denen etwas zu tun war. */
void pci_s3_sichern(void);
int  pci_s3_wiederherstellen(void);

#endif /* PCI_H */
