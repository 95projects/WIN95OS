/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "i2c_designware.h"
#include "pci.h"
#include "timer.h"
#include "serial.h"
#include "vmm.h"

/* ─── Registeroffsets (siehe i2c_designware.h fuer die Quelle) ─── */
#define DW_IC_CON             0x00
#define DW_IC_TAR             0x04
#define DW_IC_DATA_CMD        0x10
#define DW_IC_RAW_INTR_STAT   0x34
#define DW_IC_CLR_TX_ABRT     0x54
#define DW_IC_ENABLE          0x6C
#define DW_IC_STATUS          0x70
#define DW_IC_ENABLE_STATUS   0x9C

/* IC_CON-Bits */
#define DW_IC_CON_MASTER          (1u << 0)
#define DW_IC_CON_SPEED_FAST      (2u << 1)
#define DW_IC_CON_RESTART_EN      (1u << 5)
#define DW_IC_CON_SLAVE_DISABLE   (1u << 6)

/* IC_DATA_CMD-Bits (zusaetzlich zu den unteren 8 Datenbits) */
#define DW_IC_DATA_CMD_CMD_READ   (1u << 8)
#define DW_IC_DATA_CMD_STOP       (1u << 9)
#define DW_IC_DATA_CMD_RESTART    (1u << 10)

/* IC_STATUS-Bits */
#define DW_IC_STATUS_TFNF   (1u << 1)   /* TX-FIFO nicht voll */
#define DW_IC_STATUS_TFE    (1u << 2)   /* TX-FIFO leer */
#define DW_IC_STATUS_RFNE   (1u << 3)   /* RX-FIFO nicht leer */

/* IC_RAW_INTR_STAT-Bits */
#define DW_IC_INTR_TX_ABRT  (1u << 6)

/* Grosszuegiges, aber begrenztes Zeitlimit je Warteschleife — auf
 * echter Hardware sollte jede dieser Operationen binnen weniger
 * Mikrosekunden fertig sein; die Grenze ist nur ein Sicherheitsnetz
 * gegen ein haengendes/nicht vorhandenes Geraet (wichtig, weil wir
 * beim Sondieren gezielt VIELE nicht-existente Adressen probieren,
 * siehe i2c_hid_touchpad.c). */
#define DW_IC_WARTE_VERSUCHE 200000

static inline uint32_t dw_read(uint64_t basis, uint32_t off) {
    return *(volatile uint32_t*)(uintptr_t)(basis + off);
}
static inline void dw_write(uint64_t basis, uint32_t off, uint32_t wert) {
    *(volatile uint32_t*)(uintptr_t)(basis + off) = wert;
}

static int dw_warte_bis(uint64_t basis, uint32_t off, uint32_t maske, uint32_t erwartet) {
    for (int i = 0; i < DW_IC_WARTE_VERSUCHE; i++) {
        if ((dw_read(basis, off) & maske) == erwartet) return 1;
    }
    return 0;
}

static int dw_controller_initialisieren(struct i2c_dw_controller* c) {
    uint64_t b = c->mmio_basis;

    /* Disable, warten bis wirklich aus (Register duerfen laut
     * Dokumentation nur im deaktivierten Zustand beschrieben
     * werden). */
    dw_write(b, DW_IC_ENABLE, 0);
    dw_warte_bis(b, DW_IC_ENABLE_STATUS, 0x01, 0);

    /* Master, Fast Mode (400 kHz -- die Taktzaehler selbst lassen
     * wir unangetastet, siehe i2c_designware.h), dynamischer Restart
     * erlaubt (fuer "Register schreiben, dann OHNE Stop lesen"),
     * eigener Slave-Modus aus (wir sind nur Master). */
    dw_write(b, DW_IC_CON, DW_IC_CON_MASTER | DW_IC_CON_SPEED_FAST |
                          DW_IC_CON_RESTART_EN | DW_IC_CON_SLAVE_DISABLE);

    dw_write(b, DW_IC_ENABLE, 1);
    return 1;
}

/* ── Nov 2026: Controller finden und einschalten (Hardware-Befund Surface Go 2: Touchscreen tot) ──
 *
 * 1. Intel-Serial-IO-I2C der Generationen Skylake/Kaby Lake (Sunrise Point, Kaby Point: auch Surface Go/Go 2) melden
 *    sich NICHT mit PCI-Klasse 0x0C80, sondern 0x1180 ("Signal processing controller") -- sie wurden gar nicht
 *    gefunden. Erst ab Cannon Lake ist es 0x0C80. Klasse 0x1180 teilen sie sich aber z. B. mit dem Thermal-Subsystem,
 *    deshalb dort nur bekannte Geraetenummern.
 * 2. Klasse 0x0C80 enthaelt auch SPI-/UART-Controller. Bevor etwas geschrieben wird, muss IC_COMP_TYPE (0xFC) den
 *    DesignWare-I2C-Wert 0x44570140 zeigen (vorher wurden auch SPI-Controller "eingerichtet").
 * 3. Die Firmware laesst unbenutzte Controller oft im Stromsparzustand D3 und/oder im Reset: dann antworten die
 *    Register nicht. Wie der Linux-Treiber intel-lpss: PCI-Energiezustand D0, Intel-LPSS-Privatregister: Resets
 *    loslassen (0x204 = 7), Takt einschalten (0x200 Bit 0). Nur wenn der Controller wirklich im Reset war, werden die
 *    400-kHz-Taktzaehler fuer bekannte Eingangstakte gesetzt (sonst gelten die Werte der Firmware). */
#define DW_IC_COMP_TYPE      0xFC
#define DW_IC_COMP_TYPE_WERT 0x44570140u
#define DW_IC_FS_SCL_HCNT    0x1C
#define DW_IC_FS_SCL_LCNT    0x20
#define LPSS_PRIV_TAKT       0x200
#define LPSS_PRIV_RESETS     0x204

/* Eingangstakt in kHz fuer bekannte Intel-I2C-Controller (0 = unbekannt/kein Intel-LPSS-I2C) */
static uint32_t intel_i2c_takt_khz(uint16_t ven, uint16_t dev) {
    if (ven != 0x8086) return 0;
    if (dev >= 0x9D60 && dev <= 0x9D65) return 120000;   /* Sunrise Point-LP (Skylake/Kaby Lake U/Y, Amber Lake) */
    if (dev >= 0xA160 && dev <= 0xA163) return 120000;   /* Sunrise Point-H */
    if (dev >= 0xA2E0 && dev <= 0xA2E3) return 120000;   /* Kaby Point-H (200er-Chipsatz) */
    if (dev >= 0x9DE8 && dev <= 0x9DEB) return 216000;   /* Cannon Point-LP */
    if (dev == 0x9DC5 || dev == 0x9DC6) return 216000;
    if (dev >= 0xA368 && dev <= 0xA36B) return 216000;   /* Cannon Point-H (300er-Chipsatz) */
    if (dev >= 0x02E8 && dev <= 0x02EB) return 216000;   /* Comet Lake-LP */
    if (dev == 0x02C5 || dev == 0x02C6) return 216000;
    if (dev >= 0x06E8 && dev <= 0x06EB) return 216000;   /* Comet Lake-H */
    return 1;   /* anderer Intel-Controller: Takt unbekannt, Zaehler der Firmware bleiben */
}

static void pci_d0(struct pci_device* dev) {
    int cap = pci_find_capability(dev, 0x01);   /* Power Management */
    if (cap <= 0) return;
    uint16_t pmcsr = pci_read16(dev->bus, dev->device, dev->function, (uint8_t)(cap + 4));
    if ((pmcsr & 3) == 0) return;
    /* D3hot -> D0 kann die Konfiguration zuruecksetzen: BARs und Kommando vorher sichern, danach zurueckschreiben */
    uint32_t bar0 = pci_read32(dev->bus, dev->device, dev->function, 0x10);
    uint32_t bar1 = pci_read32(dev->bus, dev->device, dev->function, 0x14);
    uint16_t cmd = pci_read16(dev->bus, dev->device, dev->function, 0x04);
    pci_write16(dev->bus, dev->device, dev->function, (uint8_t)(cap + 4), (uint16_t)(pmcsr & ~3u));
    timer_busy_delay_ms(10);
    pci_write32(dev->bus, dev->device, dev->function, 0x10, bar0);
    pci_write32(dev->bus, dev->device, dev->function, 0x14, bar1);
    pci_write16(dev->bus, dev->device, dev->function, 0x04, cmd);
    serial_debug_print("[i2c_dw] Controller war im Stromsparzustand, jetzt D0.\n");
}

static int g_dw_gefunden_roh = 0;      /* Kandidaten (fuer den Hardwarebericht) */

int i2c_dw_alle_initialisieren(struct i2c_dw_controller controllers[I2C_DW_MAX_CONTROLLER]) {
    int anzahl = 0;
    g_dw_gefunden_roh = 0;
    for (int i = 0; i < pci_geraete_anzahl() && anzahl < I2C_DW_MAX_CONTROLLER; i++) {
        struct pci_device* dev = pci_geraet_get(i);
        if (!dev) continue;
        int klasse_0c80 = dev->class_code == 0x0C && dev->subclass == 0x80;
        uint32_t takt = intel_i2c_takt_khz(dev->vendor_id, dev->device_id);
        int klasse_1180 = dev->class_code == 0x11 && dev->subclass == 0x80 && takt > 1;
        if (!klasse_0c80 && !klasse_1180) continue;
        g_dw_gefunden_roh++;

        uint64_t mmio = pci_bar_mmio_adresse(dev, 0);
        if (!mmio) continue;
        for (uint64_t a = mmio & ~0xFFFull; a < mmio + 0x1000; a += 0x1000)
            vmm_map_page(a, a, PTE_PRESENT | PTE_WRITABLE | PTE_NOCACHE | PTE_WRITETHROUGH);

        uint16_t cmd = pci_read16(dev->bus, dev->device, dev->function, 0x04);
        cmd |= (1u << 1);   /* Memory Space */
        pci_write16(dev->bus, dev->device, dev->function, 0x04, cmd);

        int war_im_reset = 0;
        if (dev->vendor_id == 0x8086) {
            pci_d0(dev);
            uint32_t r = dw_read(mmio, LPSS_PRIV_RESETS);
            if (r != 0xFFFFFFFFu && (r & 7u) != 7u) {
                dw_write(mmio, LPSS_PRIV_RESETS, 7u);   /* FUNC (Bits 0-1) und IDMA (Bit 2) aus dem Reset */
                timer_busy_delay_ms(1);
                war_im_reset = 1;
            }
            uint32_t t = dw_read(mmio, LPSS_PRIV_TAKT);
            if (t != 0xFFFFFFFFu && !(t & 1u)) dw_write(mmio, LPSS_PRIV_TAKT, t | 1u);   /* Takt an */
        }

        uint32_t typ = dw_read(mmio, DW_IC_COMP_TYPE);
        if (typ != DW_IC_COMP_TYPE_WERT) continue;   /* kein DesignWare-I2C (SPI/UART/anderes) -- nichts schreiben */

        controllers[anzahl].mmio_basis = mmio;
        controllers[anzahl].vendor = dev->vendor_id;
        controllers[anzahl].device = dev->device_id;
        controllers[anzahl].pci_bus = dev->bus; controllers[anzahl].pci_dev = dev->device; controllers[anzahl].pci_fn = dev->function;
        controllers[anzahl].war_im_reset = war_im_reset;
        if (war_im_reset && takt >= 1000) {
            /* 400 kHz nach den Formeln des Linux-Treibers (i2c-designware-common.c): tHIGH 600 ns, tLOW 1300 ns,
             * Fallzeiten je 300 ns. */
            uint32_t hcnt = (takt * 900u + 500000u) / 1000000u - 3u;
            uint32_t lcnt = (takt * 1600u + 500000u) / 1000000u - 1u;
            dw_write(mmio, DW_IC_ENABLE, 0);
            dw_warte_bis(mmio, DW_IC_ENABLE_STATUS, 0x01, 0);
            dw_write(mmio, DW_IC_FS_SCL_HCNT, hcnt);
            dw_write(mmio, DW_IC_FS_SCL_LCNT, lcnt);
        }
        controllers[anzahl].aktiv = dw_controller_initialisieren(&controllers[anzahl]);
        anzahl++;
    }
    return anzahl;
}

int i2c_dw_kandidaten(void) { return g_dw_gefunden_roh; }

int i2c_dw_register_lesen(struct i2c_dw_controller* c, uint8_t slave_adresse,
                          uint16_t reg, uint8_t* puffer, uint32_t laenge) {
    if (!c || !c->aktiv || laenge == 0) return 0;
    uint64_t b = c->mmio_basis;

    /* Ziel setzen -- laut Dokumentation nur schreibbar, waehrend die
     * Zieladresse gerade nicht mitten in einer Operation ist; da wir
     * hier immer von einer abgeschlossenen vorherigen Transaktion
     * ausgehen (streng sequentiell, keine Nebenlaeufigkeit), reicht
     * ein direktes Schreiben. */
    dw_write(b, DW_IC_TAR, slave_adresse & 0x7F);

    /* Alte Abbruch-/Interrupt-Reste dieses (evtl. vorherigen,
     * fehlgeschlagenen) Ziels loeschen, bevor wir neu anfangen. */
    (void)dw_read(b, DW_IC_CLR_TX_ABRT);

    /* Registerpointer schreiben: 2 Byte, little-endian (HID-over-I2C-
     * Konvention, siehe i2c_hid_touchpad.c) -- kein STOP, kein
     * RESTART, das kommt erst beim ersten Lesebefehl. */
    uint8_t schreib_bytes[2] = { (uint8_t)(reg & 0xFF), (uint8_t)(reg >> 8) };
    for (int i = 0; i < 2; i++) {
        if (!dw_warte_bis(b, DW_IC_STATUS, DW_IC_STATUS_TFNF, DW_IC_STATUS_TFNF)) return 0;
        dw_write(b, DW_IC_DATA_CMD, schreib_bytes[i]);
    }

    /* Lesebefehle: N mal "ein Byte lesen", RESTART auf dem ersten
     * (Wechsel von Schreiben zu Lesen ohne STOP dazwischen), STOP auf
     * dem letzten. */
    uint32_t gelesen = 0;
    for (uint32_t i = 0; i < laenge; i++) {
        uint32_t cmd = DW_IC_DATA_CMD_CMD_READ;
        if (i == 0) cmd |= DW_IC_DATA_CMD_RESTART;
        if (i == laenge - 1) cmd |= DW_IC_DATA_CMD_STOP;

        if (!dw_warte_bis(b, DW_IC_STATUS, DW_IC_STATUS_TFNF, DW_IC_STATUS_TFNF)) return 0;

        /* Abbruch (z.B. NACK, kein Geraet an dieser Adresse) VOR dem
         * naechsten Befehl pruefen -- genau der Fall, der beim
         * Sondieren vieler Adressen (siehe i2c_hid_touchpad.c) staendig
         * auftritt, und der schnell erkannt werden soll statt in ein
         * langes Zeitlimit zu laufen. */
        if (dw_read(b, DW_IC_RAW_INTR_STAT) & DW_IC_INTR_TX_ABRT) {
            (void)dw_read(b, DW_IC_CLR_TX_ABRT);
            return 0;
        }

        dw_write(b, DW_IC_DATA_CMD, cmd);

        if (!dw_warte_bis(b, DW_IC_STATUS, DW_IC_STATUS_RFNE, DW_IC_STATUS_RFNE)) {
            if (dw_read(b, DW_IC_RAW_INTR_STAT) & DW_IC_INTR_TX_ABRT) {
                (void)dw_read(b, DW_IC_CLR_TX_ABRT);
            }
            return 0;
        }

        puffer[gelesen++] = (uint8_t)(dw_read(b, DW_IC_DATA_CMD) & 0xFF);
    }

    return (gelesen == laenge);
}

int i2c_dw_schreiben(struct i2c_dw_controller* c, uint8_t slave_adresse, const uint8_t* daten, uint32_t laenge) {
    if (!c || !c->aktiv || laenge == 0) return 0;
    uint64_t b = c->mmio_basis;
    dw_write(b, DW_IC_TAR, slave_adresse & 0x7F);
    (void)dw_read(b, DW_IC_CLR_TX_ABRT);
    for (uint32_t i = 0; i < laenge; i++) {
        uint32_t cmd = daten[i];
        if (i == laenge - 1) cmd |= DW_IC_DATA_CMD_STOP;
        if (!dw_warte_bis(b, DW_IC_STATUS, DW_IC_STATUS_TFNF, DW_IC_STATUS_TFNF)) return 0;
        if (dw_read(b, DW_IC_RAW_INTR_STAT) & DW_IC_INTR_TX_ABRT) { (void)dw_read(b, DW_IC_CLR_TX_ABRT); return 0; }
        dw_write(b, DW_IC_DATA_CMD, cmd);
    }
    /* Senden abwarten (TX-FIFO leer) und Abbruch pruefen */
    if (!dw_warte_bis(b, DW_IC_STATUS, DW_IC_STATUS_TFE, DW_IC_STATUS_TFE)) return 0;
    if (dw_read(b, DW_IC_RAW_INTR_STAT) & DW_IC_INTR_TX_ABRT) { (void)dw_read(b, DW_IC_CLR_TX_ABRT); return 0; }
    return 1;
}

/* ── Ruhezustand ──
 * Gesichert werden (Offset im DW_apb_i2c-Registersatz): CON 0x00, SS_SCL_HCNT/LCNT 0x14/0x18, FS_SCL_HCNT/LCNT 0x1C/0x20,
 * HS_SCL_HCNT/LCNT 0x24/0x28, INTR_MASK 0x30, RX_TL 0x38, TX_TL 0x3C, SDA_HOLD 0x7C, SDA_SETUP 0x94, FS_SPKLEN 0xA0, dazu die
 * Intel-LPSS-Privatregister (Clock-Parameter 0x200, Resets 0x204) -- bei den PCI-Controllern der Klasse 0x0C80 sind das die
 * einzigen, die der Treiber ueberhaupt kennen muss. Aus dem Aus kommen die Zaehler als 0 zurueck. */
static const uint16_t dw_s3_register[I2C_DW_SICHERUNG_N] = {
    0x00, 0x14, 0x18, 0x1C, 0x20, 0x24, 0x28, 0x30, 0x38, 0x3C, 0x7C, 0x94, 0xA0, 0x200, 0x204, 0x00
};
#define DW_S3_ANZAHL 15

void i2c_dw_s3_sichern(struct i2c_dw_controller* c) {
    if (!c || !c->aktiv) return;
    for (int i = 0; i < DW_S3_ANZAHL; i++) c->sicherung[i] = dw_read(c->mmio_basis, dw_s3_register[i]);
    c->sicherung_gueltig = 1;
}

void i2c_dw_s3_wiederherstellen(struct i2c_dw_controller* c) {
    if (!c || !c->aktiv || !c->sicherung_gueltig) return;
    uint64_t b = c->mmio_basis;
    /* LPSS: Resets loslassen und Takt zuerst (ohne sie antworten die DW-Register nicht), dann den Controller ausschalten und
     * konfigurieren, zuletzt einschalten. */
    dw_write(b, 0x200, c->sicherung[13]);
    dw_write(b, 0x204, c->sicherung[14]);
    dw_write(b, DW_IC_ENABLE, 0);
    dw_warte_bis(b, DW_IC_ENABLE_STATUS, 0x01, 0);
    for (int i = 1; i < DW_S3_ANZAHL - 2; i++) dw_write(b, dw_s3_register[i], c->sicherung[i]);   /* alles ausser CON und LPSS */
    dw_write(b, DW_IC_CON, c->sicherung[0]);
    dw_write(b, DW_IC_ENABLE, 1);
}
