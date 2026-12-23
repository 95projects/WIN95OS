/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "ahci.h"
#include "trim.h"
#include "pci.h"
#include "dma.h"
#include "vmm.h"
#include "timer.h"
#include "serial.h"
#include "string.h"
#include "blockdev.h"

/*
 * Siehe ahci.h fuer die Einordnung und bewussten Vereinfachungen.
 */

/* ─── HBA-weite Register (Offsets ab ABAR) ─── */
#define AHCI_HBA_CAP   0x00
#define AHCI_HBA_GHC   0x04
#define AHCI_HBA_IS    0x08
#define AHCI_HBA_PI    0x0C
#define AHCI_HBA_VS    0x10
#define AHCI_HBA_BOHC  0x28   /* BIOS/OS Handoff Control and Status */

#define AHCI_GHC_AE (1u << 31)   /* AHCI Enable */
#define AHCI_GHC_HR (1u << 0)    /* HBA Reset */

#define AHCI_BOHC_BOS (1u << 0)   /* BIOS Owned Semaphore */
#define AHCI_BOHC_OOS (1u << 1)   /* OS Owned Semaphore */

/* ─── Port-Register (Offsets relativ zu Portbasis = 0x100 + port*0x80) ─── */
#define AHCI_PORT_BASIS   0x100
#define AHCI_PORT_GROESSE 0x80

#define AHCI_PxCLB  0x00
#define AHCI_PxCLBU 0x04
#define AHCI_PxFB   0x08
#define AHCI_PxFBU  0x0C
#define AHCI_PxIS   0x10
#define AHCI_PxIE   0x14
#define AHCI_PxCMD  0x18
#define AHCI_PxTFD  0x20
#define AHCI_PxSIG  0x24
#define AHCI_PxSSTS 0x28
#define AHCI_PxSCTL 0x2C
#define AHCI_PxSERR 0x30
#define AHCI_PxCI   0x38

#define AHCI_PxCMD_ST  (1u << 0)   /* Start */
#define AHCI_PxCMD_FRE (1u << 4)   /* FIS Receive Enable */
#define AHCI_PxCMD_FR  (1u << 14)  /* FIS Receive Running */
#define AHCI_PxCMD_CR  (1u << 15)  /* Command List Running */

#define AHCI_SIG_SATA   0x00000101u   /* echte SATA-Festplatte/-SSD */
#define AHCI_SIG_SATAPI 0xEB140101u   /* CD/DVD — wird erkannt, aber nicht bedient */

#define AHCI_FIS_TYPE_REG_H2D 0x27

#define AHCI_CMD_IDENTIFY       0xEC
#define AHCI_CMD_READ_DMA_EXT   0x25
#define AHCI_CMD_WRITE_DMA_EXT  0x35
#define AHCI_CMD_FLUSH_EXT      0xEA
#define AHCI_CMD_STANDBY_NOW    0xE0
#define AHCI_CMD_DSM            0x06   /* DATA SET MANAGEMENT (Feature 1 = TRIM) */

#define AHCI_SEKTOR_GROESSE 512u

struct ahci_port {
    int      vorhanden;         /* SATA-Laufwerk erkannt (nicht SATAPI) */
    uint8_t* port_basis;        /* mmio_basis + AHCI_PORT_BASIS + idx*AHCI_PORT_GROESSE */
    uint8_t* hba;               /* mmio_basis des zugehoerigen Controllers (Ruhezustand) */
    uint8_t* command_list;      /* 1KB, 1KB-ausgerichtet — 32 Eintraege */
    uint8_t* fis_bereich;       /* 256 Byte, 256-Byte-ausgerichtet */
    uint8_t* command_table;     /* Command-Slot 0 — 128-Byte-ausgerichtet */
    uint64_t sektor_anzahl;
    int      trim;              /* IDENTIFY Wort 169 Bit 0: DATA SET MANAGEMENT/TRIM */
    uint32_t sb;                /* logische Sektorgroesse (IDENTIFY Wort 106/117-118): 512 oder 4096 "4Kn", Nov 2026 */
};

static uint8_t* mmio_basis = 0;
static struct ahci_port ports[AHCI_MAX_LAUFWERKE];
static int ports_gesamt = 0;   /* wie viele Eintraege in ports[] tatsaechlich benutzt werden */

static uint32_t mmio_r32(uint32_t offset) {
    return *(volatile uint32_t*)(mmio_basis + offset);
}
static void mmio_w32(uint32_t offset, uint32_t wert) {
    *(volatile uint32_t*)(mmio_basis + offset) = wert;
}
static uint32_t port_r32(struct ahci_port* p, uint32_t offset) {
    return *(volatile uint32_t*)(p->port_basis + offset);
}
static void port_w32(struct ahci_port* p, uint32_t offset, uint32_t wert) {
    *(volatile uint32_t*)(p->port_basis + offset) = wert;
}

/* Dieselbe robuste NOCACHE-Behandlung wie bei xHCI (siehe dort,
 * XHCI_REAL_HARDWARE_BUG.md) — PCD+PWT zusammen statt nur PCD, damit
 * MTRRs den Bereich nicht doch wieder cachen koennen. Klein genug,
 * um hier zu duplizieren statt eine gemeinsame Funktion zu exportieren
 * (passt zum bisherigen Projektstil, siehe uhci.c/xhci.c). */
static void mmio_bereich_mappen(uint64_t phys_basis, uint64_t groesse) {
    uint64_t start = phys_basis & ~0xFFFULL;
    uint64_t ende = (phys_basis + groesse + 0xFFF) & ~0xFFFULL;
    for (uint64_t addr = start; addr < ende; addr += 0x1000ULL) {
        vmm_map_page(addr, addr, PTE_PRESENT | PTE_WRITABLE | PTE_NOCACHE | PTE_WRITETHROUGH);
    }
}

/* ─── Ein Kommando ueber Slot 0 ausfuehren (blockierend/Polling) ───
 * cfis: 20 Byte Register-H2D-FIS, schon fertig aufgebaut.
 * daten/laenge: Datenpuffer (Lesen ODER Schreiben, siehe schreiben).
 * Gibt 0 bei Erfolg zurueck, -1 bei Fehler/Zeitlimit. */
static int ahci_kommando(struct ahci_port* p, const uint8_t* cfis,
                         void* daten, uint32_t laenge, int schreiben) {
    /* Command-Header fuer Slot 0 (erste 32 Byte der Command-List). */
    uint32_t* hdr = (uint32_t*)p->command_list;
    memset(hdr, 0, 32);
    hdr[0] = (5u)                    /* CFL: Register-H2D-FIS = 5 DWORDs */
           | (schreiben ? (1u << 6) : 0)   /* W: Schreibrichtung */
           | (laenge ? (1u << 16) : 0);     /* PRDTL = 1 PRDT-Eintrag (0 bei Kommandos ohne Daten) */

    uint64_t ct_phys = dma_phys(p->command_table);
    hdr[2] = (uint32_t)(ct_phys & 0xFFFFFFFF);
    hdr[3] = (uint32_t)(ct_phys >> 32);

    /* Command-Table: CFIS an Offset 0, PRDT an Offset 0x80 (siehe
     * AHCI-Spezifikation — ACMD/Reserved dazwischen bleiben ungenutzt,
     * da wir kein ATAPI unterstuetzen). */
    memset(p->command_table, 0, 0x90);
    memcpy(p->command_table, cfis, 20);

    if (laenge > 0 && daten) {
        uint32_t* prdt = (uint32_t*)(p->command_table + 0x80);
        uint64_t daten_phys = dma_phys(daten);
        prdt[0] = (uint32_t)(daten_phys & 0xFFFFFFFF);
        prdt[1] = (uint32_t)(daten_phys >> 32);
        prdt[2] = 0;
        prdt[3] = (laenge - 1) & 0x3FFFFFu;   /* DBC: Byte-Anzahl minus 1, Bits 21:0 */
    }

    /* PxIS vollstaendig loeschen (RW1C — alle Bits schreiben loescht
     * alle anstehenden), bevor das Kommando losgeschickt wird. */
    port_w32(p, AHCI_PxIS, 0xFFFFFFFFu);

    port_w32(p, AHCI_PxCI, 1u);   /* Slot 0 ausloesen */

    /* Polling statt Interrupt, wie bei UHCI/xHCI — auf PxCI-Bit 0
     * warten, bis die Hardware es selbst wieder loescht. */
    int erfolg = 0;
    for (uint32_t i = 0; i < 20000000u; i++) {
        if (!(port_r32(p, AHCI_PxCI) & 1u)) { erfolg = 1; break; }
        /* TFD Bit 0 (ERR) waehrenddessen pruefen — manche Controller
         * loeschen PxCI trotz Fehler, das TFD bleibt aber gesetzt. */
        if (port_r32(p, AHCI_PxTFD) & 0x01u) break;
    }

    if (!erfolg) {
        serial_debug_print("[ahci] Kommando: Zeitlimit oder Fehler (TFD).\n");
        return -1;
    }
    if (port_r32(p, AHCI_PxTFD) & 0x01u) {
        serial_debug_print("[ahci] Kommando: Fehlerbit im Task File gesetzt.\n");
        return -1;
    }
    return 0;
}

/* Register-H2D-FIS fuer einen ATA-Befehl mit 48-Bit-LBA aufbauen. */
static void h2d_fis_bauen(uint8_t* fis, uint8_t befehl, uint64_t lba, uint16_t count) {
    memset(fis, 0, 20);
    fis[0] = AHCI_FIS_TYPE_REG_H2D;
    fis[1] = (1u << 7);   /* C = 1 (das ist ein Kommando, keine Kontrollanfrage) */
    fis[2] = befehl;
    fis[4] = (uint8_t)(lba & 0xFF);
    fis[5] = (uint8_t)((lba >> 8) & 0xFF);
    fis[6] = (uint8_t)((lba >> 16) & 0xFF);
    fis[7] = 0x40;   /* Device: Bit 6 = LBA-Modus */
    fis[8] = (uint8_t)((lba >> 24) & 0xFF);
    fis[9] = (uint8_t)((lba >> 32) & 0xFF);
    fis[10] = (uint8_t)((lba >> 40) & 0xFF);
    fis[12] = (uint8_t)(count & 0xFF);
    fis[13] = (uint8_t)((count >> 8) & 0xFF);
}

static int port_initialisieren(struct ahci_port* p, int idx) {
    p->port_basis = mmio_basis + AHCI_PORT_BASIS + (uint32_t)idx * AHCI_PORT_GROESSE;
    p->hba = mmio_basis;

    /* Laufwerk ueberhaupt angeschlossen? PxSSTS Bits 3:0 = DET
     * (Device Detection): 3 = Geraet erkannt UND PHY-Kommunikation
     * hergestellt. */
    uint32_t ssts = port_r32(p, AHCI_PxSSTS);
    if ((ssts & 0x0F) != 3) return 0;

    uint32_t sig = port_r32(p, AHCI_PxSIG);
    if (sig == AHCI_SIG_SATAPI) {
        serial_debug_print("[ahci] Port meldet SATAPI (CD/DVD) - wird nicht unterstuetzt.\n");
        return 0;
    }
    if (sig != AHCI_SIG_SATA) {
        serial_debug_print("[ahci] Port meldet unbekannte Signatur, ueberspringe.\n");
        return 0;
    }

    /* Kommandoverarbeitung stoppen, bevor Command-List/FIS-Bereich
     * neu zugewiesen werden — Pflicht laut Spezifikation, sonst kann
     * die Hardware waehrenddessen noch drauf zugreifen. */
    uint32_t cmd = port_r32(p, AHCI_PxCMD);
    port_w32(p, AHCI_PxCMD, cmd & ~(AHCI_PxCMD_ST | AHCI_PxCMD_FRE));
    for (uint32_t i = 0; i < 1000000u; i++) {
        if (!(port_r32(p, AHCI_PxCMD) & (AHCI_PxCMD_CR | AHCI_PxCMD_FR))) break;
    }

    p->command_list = (uint8_t*)dma_alloc(1024, 1024);
    p->fis_bereich = (uint8_t*)dma_alloc(256, 256);
    p->command_table = (uint8_t*)dma_alloc(256, 128);
    if (!p->command_list || !p->fis_bereich || !p->command_table) {
        serial_debug_print("[ahci] Speicherallokation fuer Port fehlgeschlagen.\n");
        return 0;
    }
    memset(p->command_list, 0, 1024);
    memset(p->fis_bereich, 0, 256);
    memset(p->command_table, 0, 256);

    uint64_t cl_phys = dma_phys(p->command_list);
    port_w32(p, AHCI_PxCLB, (uint32_t)(cl_phys & 0xFFFFFFFF));
    port_w32(p, AHCI_PxCLBU, (uint32_t)(cl_phys >> 32));

    uint64_t fb_phys = dma_phys(p->fis_bereich);
    port_w32(p, AHCI_PxFB, (uint32_t)(fb_phys & 0xFFFFFFFF));
    port_w32(p, AHCI_PxFBU, (uint32_t)(fb_phys >> 32));

    /* Fehleranzeigen loeschen (RW1C, alle Bits), bevor der Port
     * wieder gestartet wird — Altzustand vom BIOS/vorherigen Boot
     * soll nicht als "neuer" Fehler erscheinen. */
    port_w32(p, AHCI_PxSERR, 0xFFFFFFFFu);

    /* FIS-Empfang, dann Kommandoverarbeitung wieder einschalten —
     * Reihenfolge laut Spezifikation (FRE muss vor ST gesetzt sein). */
    cmd = port_r32(p, AHCI_PxCMD);
    port_w32(p, AHCI_PxCMD, cmd | AHCI_PxCMD_FRE);
    timer_busy_delay_ms(10);
    cmd = port_r32(p, AHCI_PxCMD);
    port_w32(p, AHCI_PxCMD, cmd | AHCI_PxCMD_ST);

    /* IDENTIFY DEVICE — liefert u.a. die Sektoranzahl (Worte 100-103
     * fuer 48-Bit-LBA, Little-Endian je Wort). */
    static uint8_t identify_puffer[512] __attribute__((aligned(4)));
    uint8_t fis[20];
    h2d_fis_bauen(fis, AHCI_CMD_IDENTIFY, 0, 0);
    if (ahci_kommando(p, fis, identify_puffer, sizeof(identify_puffer), 0) != 0) {
        serial_debug_print("[ahci] IDENTIFY DEVICE fehlgeschlagen, ueberspringe Laufwerk.\n");
        return 0;
    }

    uint16_t* worte = (uint16_t*)identify_puffer;
    uint64_t sektoren = (uint64_t)worte[100]
                      | ((uint64_t)worte[101] << 16)
                      | ((uint64_t)worte[102] << 32)
                      | ((uint64_t)worte[103] << 48);
    if (sektoren == 0) {
        /* Kein 48-Bit-LBA-Support (sehr alte/kleine Platte) — Woerter
         * 60-61 (28-Bit-LBA) als Rueckfall. */
        sektoren = (uint64_t)worte[60] | ((uint64_t)worte[61] << 16);
    }
    p->sektor_anzahl = sektoren;
    /* Wort 106: Bit 14 gesetzt/15 frei = gueltig; Bit 12 = logischer Sektor groesser als 256 Worte, Groesse (in Worten)
     * in Wort 117-118. Vorher fest 512 Byte. */
    p->sb = AHCI_SEKTOR_GROESSE;
    if ((worte[106] & 0xC000) == 0x4000 && (worte[106] & 0x1000)) {
        uint32_t w = (uint32_t)worte[117] | ((uint32_t)worte[118] << 16);
        if (w >= 256 && w <= 32768) p->sb = w * 2u;
    }
    p->trim = (worte[169] & 1) ? 1 : 0;
    p->vorhanden = 1;
    return 1;
}

/* AHCI-faehig: Klasse 0x0106, sowie Intel-SATA im RAID-Modus (Klasse 0x0104, AHCI-Registersatz in
 * BAR5). Intel VMD (ebenfalls 0x0104) ist KEIN SATA-Controller und wird uebersprungen --
 * die Laufwerke dahinter stehen als eigene Eintraege in der PCI-Liste (siehe pci.c). */
static int ist_ahci_kandidat(const struct pci_device* d) {
    if (d->class_code != 0x01) return 0;
    if (d->subclass == 0x06) return 1;
    if (d->subclass == 0x04 && d->vendor_id == 0x8086 && d->vmd == 0 && d->ecam == 0 && d->eltern < 0) {
        /* RAID-Modus-Controller hat einen AHCI-BAR5; VMD hat dort keinen */
        return d->bar[5] != 0 && pci_bar_ist_mmio(d->bar[5]) && d->device_id != 0x201D
            && d->device_id != 0x28C0 && d->device_id != 0x28C1 && d->device_id != 0x467F
            && d->device_id != 0x4C3D && d->device_id != 0xA77F && d->device_id != 0x7D0B
            && d->device_id != 0xAD0B && d->device_id != 0x9A0B && d->device_id != 0xB60B
            && d->device_id != 0xB06F && d->device_id != 0xB07F && d->device_id != 0xD70B
            && d->device_id != 0xD73B;
    }
    return 0;
}

static void controller_einrichten(struct pci_device* controller) {
    uint64_t abar_phys = pci_bar_mmio_adresse(controller, 5);   /* ABAR = BAR5 */
    if (abar_phys == 0) {
        serial_debug_print("[ahci] ABAR (BAR5) ungueltig.\n");
        return;
    }

    mmio_basis = (uint8_t*)(uintptr_t)abar_phys;   /* Identity-Map, siehe dma.h */
    mmio_bereich_mappen(abar_phys, 0x1100);   /* HBA-Register + bis zu 32 Ports */

    pci_bus_mastering_aktivieren(controller);
    pci_beanspruchen(controller);

    /* BIOS/OS-Handoff (BOHC) — genau dasselbe Prinzip wie die
     * USBLEGCTLSTS-Behandlung bei xHCI: der Firmware sagen, dass jetzt
     * das Betriebssystem die Kontrolle uebernimmt, bevor irgendwas
     * anderes am Controller angefasst wird. Manche Systeme brauchen
     * das nicht (BOHC existiert nicht auf jeder Implementierung,
     * CAP.SAM-Bit wuerde das eigentlich anzeigen) — wird hier trotzdem
     * versucht, kostet nichts, wenn nicht unterstuetzt. */
    {
        uint32_t bohc = mmio_r32(AHCI_HBA_BOHC);
        if (bohc & AHCI_BOHC_BOS) {
            mmio_w32(AHCI_HBA_BOHC, bohc | AHCI_BOHC_OOS);
            for (uint32_t i = 0; i < 1000000u; i++) {
                if (!(mmio_r32(AHCI_HBA_BOHC) & AHCI_BOHC_BOS)) break;
            }
        }
    }

    /* AHCI-Modus aktivieren (GHC.AE) — manche Controller starten im
     * reinen IDE-Kompatibilitaetsmodus, ohne dieses Bit sehen die
     * Port-Register wie hier angenommen gar nicht aus. */
    mmio_w32(AHCI_HBA_GHC, mmio_r32(AHCI_HBA_GHC) | AHCI_GHC_AE);

    uint32_t pi = mmio_r32(AHCI_HBA_PI);   /* Ports Implemented — Bitmaske */
    static const char* namen[AHCI_MAX_LAUFWERKE] = { "ahci0", "ahci1", "ahci2", "ahci3" };

    for (int i = 0; i < 32 && ports_gesamt < AHCI_MAX_LAUFWERKE; i++) {
        if (!(pi & (1u << i))) continue;

        struct ahci_port* p = &ports[ports_gesamt];
        if (port_initialisieren(p, i)) {
            blockdev_registrieren(namen[ports_gesamt], p->sektor_anzahl,
                                  p->sb, AHCI_DRIVE_BASIS + ports_gesamt);
            ports_gesamt++;
        }
    }
}

void ahci_init(void) {
    memset(ports, 0, sizeof(ports));
    ports_gesamt = 0;

    int gefunden = 0;
    for (int i = 0; i < pci_geraete_anzahl() && ports_gesamt < AHCI_MAX_LAUFWERKE; i++) {
        struct pci_device* c = pci_geraet_get(i);
        if (!c || !ist_ahci_kandidat(c)) continue;
        gefunden++;
        controller_einrichten(c);
    }

    if (!gefunden) {
        serial_debug_print("[ahci] Kein AHCI-Controller gefunden.\n");
        return;
    }
    if (ports_gesamt == 0) {
        serial_debug_print("[ahci] Controller gefunden, aber keine SATA-Laufwerke erkannt.\n");
    }
}

int ahci_device_present(int drive) {
    int idx = drive - AHCI_DRIVE_BASIS;
    if (idx < 0 || idx >= ports_gesamt) return 0;
    return ports[idx].vorhanden;
}

uint64_t ahci_sektor_anzahl(int drive) {
    int idx = drive - AHCI_DRIVE_BASIS;
    if (idx < 0 || idx >= ports_gesamt) return 0;
    return ports[idx].sektor_anzahl * (ports[idx].sb / AHCI_SEKTOR_GROESSE);   /* in 512-Byte-Einheiten */
}

int ahci_read_sectors(int drive, uint64_t lba, uint32_t count, void* buf) {
    int idx = drive - AHCI_DRIVE_BASIS;
    if (idx < 0 || idx >= ports_gesamt || !ports[idx].vorhanden) return -1;

    uint8_t fis[20];
    h2d_fis_bauen(fis, AHCI_CMD_READ_DMA_EXT, lba, (uint16_t)count);
    return ahci_kommando(&ports[idx], fis, buf, count * ports[idx].sb, 0);   /* lba/count in echten Sektoren (ata.c rechnet um) */
}

int ahci_write_sectors(int drive, uint64_t lba, uint32_t count, const void* buf) {
    int idx = drive - AHCI_DRIVE_BASIS;
    if (idx < 0 || idx >= ports_gesamt || !ports[idx].vorhanden) return -1;

    uint8_t fis[20];
    h2d_fis_bauen(fis, AHCI_CMD_WRITE_DMA_EXT, lba, (uint16_t)count);
    return ahci_kommando(&ports[idx], fis, (void*)buf, count * ports[idx].sb, 1);
}


/* TRIM (Dez 2026): Bereiche in echten Sektoren des Geraets. Je Eintrag 8 Byte: LBA (Bits 47:0) + Laenge (Bits 63:48, hoechstens 65535).
 * Eigene Umsetzung nach ATA-Spezifikation (DATA SET MANAGEMENT, DMA). 0 = ok, -1 Fehler, -2 Geraet kann kein TRIM. */
int ahci_trim_unterstuetzt(int drive) {
    int idx = drive - AHCI_DRIVE_BASIS;
    return idx >= 0 && idx < ports_gesamt && ports[idx].vorhanden && ports[idx].trim;
}
int ahci_trim(int drive, const struct trim_bereich* r, int n) {
    int idx = drive - AHCI_DRIVE_BASIS;
    if (idx < 0 || idx >= ports_gesamt || !ports[idx].vorhanden) return -1;
    if (!ports[idx].trim) return -2;
    static uint64_t nutz[512] __attribute__((aligned(512)));   /* 8 Bloecke zu 512 Byte = 512 Eintraege */
    int e = 0;
    for (int i = 0; i < n; ) {
        e = 0;
        memset(nutz, 0, sizeof(nutz));
        while (i < n && e < 512) {
            uint64_t lba = r[i].lba, rest = r[i].anzahl;
            while (rest > 0 && e < 512) {
                uint64_t k = rest > 65535 ? 65535 : rest;
                nutz[e++] = (lba & 0xFFFFFFFFFFFFull) | (k << 48);
                lba += k; rest -= k;
            }
            if (rest > 0) { /* Eintrag nicht ganz untergebracht: Rest im naechsten Durchgang */
                struct trim_bereich teil = { lba, rest };
                uint8_t fis2[20];
                uint32_t blk2 = (uint32_t)((e + 63) / 64);
                h2d_fis_bauen(fis2, AHCI_CMD_DSM, 0, (uint16_t)blk2);
                fis2[3] = 1;
                if (ahci_kommando(&ports[idx], fis2, nutz, blk2 * 512u, 1) != 0) return -1;
                return ahci_trim(drive, &teil, 1) != 0 || (i + 1 < n && ahci_trim(drive, r + i + 1, n - i - 1) != 0) ? -1 : 0;
            }
            i++;
        }
        if (e == 0) break;
        uint32_t blk = (uint32_t)((e + 63) / 64);
        uint8_t fis[20];
        h2d_fis_bauen(fis, AHCI_CMD_DSM, 0, (uint16_t)blk);
        fis[3] = 1;   /* Feature: TRIM */
        if (ahci_kommando(&ports[idx], fis, nutz, blk * 512u, 1) != 0) return -1;
    }
    return 0;
}

/* ─── Ruhezustand (S3, siehe s3.c) ───────────────────────────────────────────
 * Vor dem Schlafen: Schreibcache der Laufwerke leeren (FLUSH CACHE EXT) und Platten in den
 * Standby schicken (STANDBY IMMEDIATE), damit der Stromverlust keine Schreib-/Lade-
 * zyklen-Probleme macht. Beim naechsten Zugriff laufen sie von selbst wieder an. */
void ahci_s3_ruhen(void) {
    for (int i = 0; i < ports_gesamt; i++) {
        struct ahci_port* p = &ports[i];
        if (!p->vorhanden) continue;
        uint8_t fis[20];
        h2d_fis_bauen(fis, AHCI_CMD_FLUSH_EXT, 0, 0);
        if (ahci_kommando(p, fis, 0, 0, 0) != 0) serial_debug_print("[ahci] S3: FLUSH CACHE fehlgeschlagen.\n");
        h2d_fis_bauen(fis, AHCI_CMD_STANDBY_NOW, 0, 0);
        if (ahci_kommando(p, fis, 0, 0, 0) != 0) serial_debug_print("[ahci] S3: STANDBY IMMEDIATE fehlgeschlagen.\n");
    }
}

/* Nach dem Aufwachen: HBA und Ports wieder in Betrieb nehmen (CLB/FB neu eintragen, Verbindung
 * neu aufbauen, Port starten). Die bestehenden Puffer werden wiederverwendet. */
void ahci_s3_wecken(void) {
    uint8_t* fertig[AHCI_MAX_LAUFWERKE] = { 0 };
    int nf = 0;
    for (int i = 0; i < ports_gesamt; i++) {
        struct ahci_port* p = &ports[i];
        if (!p->vorhanden || !p->hba) continue;

        int schon = 0;
        for (int k = 0; k < nf; k++) if (fertig[k] == p->hba) schon = 1;
        if (!schon) {
            *(volatile uint32_t*)(p->hba + AHCI_HBA_GHC) |= AHCI_GHC_AE;
            fertig[nf++] = p->hba;
        }

        uint32_t cmd = port_r32(p, AHCI_PxCMD);
        port_w32(p, AHCI_PxCMD, cmd & ~(AHCI_PxCMD_ST | AHCI_PxCMD_FRE));
        for (int w = 0; w < 500; w++) {
            if (!(port_r32(p, AHCI_PxCMD) & (AHCI_PxCMD_CR | AHCI_PxCMD_FR))) break;
            timer_busy_delay_ms(1);
        }
        uint64_t cl = dma_phys(p->command_list), fb = dma_phys(p->fis_bereich);
        port_w32(p, AHCI_PxCLB,  (uint32_t)cl);  port_w32(p, AHCI_PxCLBU, (uint32_t)(cl >> 32));
        port_w32(p, AHCI_PxFB,   (uint32_t)fb);  port_w32(p, AHCI_PxFBU,  (uint32_t)(fb >> 32));
        port_w32(p, AHCI_PxSERR, 0xFFFFFFFFu);
        port_w32(p, AHCI_PxIS,   0xFFFFFFFFu);

        /* Verbindung pruefen; bei Bedarf COMRESET (PxSCTL.DET=1 fuer ~1 ms) */
        if ((port_r32(p, AHCI_PxSSTS) & 0x0F) != 3) {
            uint32_t sctl = port_r32(p, AHCI_PxSCTL);
            port_w32(p, AHCI_PxSCTL, (sctl & ~0xFu) | 1u);
            timer_busy_delay_ms(2);
            port_w32(p, AHCI_PxSCTL, sctl & ~0xFu);
            for (int w = 0; w < 1000; w++) {
                if ((port_r32(p, AHCI_PxSSTS) & 0x0F) == 3) break;
                timer_busy_delay_ms(1);
            }
            port_w32(p, AHCI_PxSERR, 0xFFFFFFFFu);
        }

        cmd = port_r32(p, AHCI_PxCMD);
        port_w32(p, AHCI_PxCMD, cmd | AHCI_PxCMD_FRE);
        timer_busy_delay_ms(10);
        /* Laufwerk muss wieder bereit sein (BSY/DRQ aus), bevor der Port gestartet wird */
        for (int w = 0; w < 3000; w++) {
            if (!(port_r32(p, AHCI_PxTFD) & 0x88u)) break;
            timer_busy_delay_ms(1);
        }
        cmd = port_r32(p, AHCI_PxCMD);
        port_w32(p, AHCI_PxCMD, cmd | AHCI_PxCMD_ST);
        serial_debug_print("[ahci] S3: Port wieder gestartet.\n");
    }
}
