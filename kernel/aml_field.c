/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "aml_field.h"
#include "aml.h"
#include "io.h"
#include "serial.h"
#include "string.h"
#include "pci.h"

/*
 * Siehe aml_field.h fuer die Gesamteinordnung.
 */

#define EC_DATA_PORT 0x62
#define EC_SC_PORT   0x66
#define EC_SC_OBF    (1u << 0)
#define EC_SC_IBF    (1u << 1)
#define EC_CMD_READ  0x80
#define EC_CMD_WRITE 0x81

/* Sicherheitsobergrenze fuer die EC-Wartepolling-Schleifen -- siehe
 * aml_field.h/SMP_STATUS.md: NIE unbegrenzt auf Hardware warten. Ein
 * funktionierender EC antwortet innerhalb weniger Mikrosekunden, diese
 * Grenze ist also grosszuegig und sollte in der Praxis nie ausgereizt
 * werden -- ein wirklich haengender/fehlender EC bricht damit sauber
 * mit einem Fehler ab statt das System einzufrieren. */
#define EC_TIMEOUT_VERSUCHE 100000

static int ec_warte_ibf_frei(void) {
    for (uint32_t i = 0; i < EC_TIMEOUT_VERSUCHE; i++) {
        if (!(inb(EC_SC_PORT) & EC_SC_IBF)) return 1;
    }
    serial_debug_print("[aml_field] EC-Zeitlimit ueberschritten (IBF wird nicht frei) -- Zugriff abgebrochen.\n");
    return 0;
}

static int ec_warte_obf_voll(void) {
    for (uint32_t i = 0; i < EC_TIMEOUT_VERSUCHE; i++) {
        if (inb(EC_SC_PORT) & EC_SC_OBF) return 1;
    }
    serial_debug_print("[aml_field] EC-Zeitlimit ueberschritten (OBF wird nicht voll) -- Zugriff abgebrochen.\n");
    return 0;
}

static int ec_byte_lesen(uint8_t adresse, uint8_t* wert_out) {
    if (!ec_warte_ibf_frei()) return 0;
    outb(EC_SC_PORT, EC_CMD_READ);
    if (!ec_warte_ibf_frei()) return 0;
    outb(EC_DATA_PORT, adresse);
    if (!ec_warte_obf_voll()) return 0;
    *wert_out = inb(EC_DATA_PORT);
    return 1;
}

static int ec_byte_schreiben(uint8_t adresse, uint8_t wert) {
    if (!ec_warte_ibf_frei()) return 0;
    outb(EC_SC_PORT, EC_CMD_WRITE);
    if (!ec_warte_ibf_frei()) return 0;
    outb(EC_DATA_PORT, adresse);
    if (!ec_warte_ibf_frei()) return 0;
    outb(EC_DATA_PORT, wert);
    return 1;
}

/* PCI_Config-Adressraum: die OperationRegion selbst traegt nur den
 * Konfigurationsraum-BYTE-OFFSET (in r->offset/adresse) -- Bus/Device/
 * Function stehen nach ACPI 6.5 Tabelle 19.6 NICHT im Deskriptor,
 * sondern werden aus dem _ADR des UMSCHLIESSENDEN Geraets abgeleitet
 * (siehe aml.h: struct aml_region.geraet_pfad). _ADR ist fuer PCI-
 * Funktionen als (Device << 16) | Function kodiert (ACPI 6.5, 6.1.1).
 *
 * BEWUSSTE VEREINFACHUNG: die Busnummer wird IMMER als 0 angenommen
 * (kein Aufloesen einer PCI-zu-PCI-Bruecken-Kette wie in xhci.c). Das
 * deckt den weit ueberwiegenden Praxisfall ab -- PCI_Config-Regionen
 * in echter Firmware sitzen so gut wie immer auf Geraeten direkt unter
 * der Root-Bridge (Chipsatz-/LPC-/ISA-Bruecken-Register) -- ist aber
 * fuer ein Geraet hinter einer echten PCI-zu-PCI-Bruecke (Bus != 0)
 * FALSCH. Ein vollstaendiger Loesungsweg gaebe es (die in xhci.c schon
 * vorhandene Bruecken-Kettenermittlung liesse sich rueckwaerts
 * anwenden), ist aber fuer den hier gebrauchten Anwendungsfall
 * (Akku/Deckel/Netzteil/Thermik -- keines davon braucht bisher
 * PCI_Config) nicht notwendig gewesen und deshalb bewusst nicht
 * gebaut. Schlaegt die _ADR-Aufloesung fehl, wird sauber "nicht
 * gefunden" zurueckgegeben statt geraten. */
static int pci_config_devfn_ermitteln(const struct aml_region* r, uint8_t* dev_out, uint8_t* func_out) {
    if (r->geraet_pfad[0] == 0) return 0;
    char adr_pfad[AML_MAX_PFAD_LAENGE];
    size_t n = strlen(r->geraet_pfad);
    if (n + 5 >= sizeof(adr_pfad)) return 0;   /* Platz fuer ".\_ADR" */
    memcpy(adr_pfad, r->geraet_pfad, n);
    adr_pfad[n] = '.';
    memcpy(adr_pfad + n + 1, "_ADR", 4);
    adr_pfad[n + 5] = 0;

    uint64_t adr;
    if (!aml_namensvariable_lesen(adr_pfad, &adr)) return 0;
    *dev_out = (uint8_t)((adr >> 16) & 0xFF);
    *func_out = (uint8_t)(adr & 0xFF);
    return 1;
}

static int region_byte_lesen(const struct aml_region* r, uint64_t adresse, uint8_t* wert_out) {
    switch (r->space) {
        case AML_REGION_SYSTEMMEMORY:
            *wert_out = *(volatile uint8_t*)(uintptr_t)adresse;
            return 1;
        case AML_REGION_SYSTEMIO:
            if (adresse > 0xFFFF) return 0;
            *wert_out = inb((uint16_t)adresse);
            return 1;
        case AML_REGION_EMBEDDEDCONTROL:
            if (adresse > 0xFF) return 0;
            return ec_byte_lesen((uint8_t)adresse, wert_out);
        case AML_REGION_PCI_CONFIG: {
            uint8_t dev, func;
            if (adresse > 0xFF) return 0;   /* nur klassischer 256-Byte-Konfigurationsraum, siehe oben */
            if (!pci_config_devfn_ermitteln(r, &dev, &func)) return 0;
            *wert_out = pci_read8(0, dev, func, (uint8_t)adresse);
            return 1;
        }
        default:
            /* SMBus/CMOS/PCIBarTarget/IPMI/... -- siehe aml_field.h,
             * bewusst nicht unterstuetzt (SMBus z.B. mangels eigenem
             * SMBus-Host-Controller-Treiber in diesem Projekt). */
            return 0;
    }
}

static int region_byte_schreiben(const struct aml_region* r, uint64_t adresse, uint8_t wert) {
    switch (r->space) {
        case AML_REGION_SYSTEMMEMORY:
            *(volatile uint8_t*)(uintptr_t)adresse = wert;
            return 1;
        case AML_REGION_SYSTEMIO:
            if (adresse > 0xFFFF) return 0;
            outb((uint16_t)adresse, wert);
            return 1;
        case AML_REGION_EMBEDDEDCONTROL:
            if (adresse > 0xFF) return 0;
            return ec_byte_schreiben((uint8_t)adresse, wert);
        case AML_REGION_PCI_CONFIG: {
            uint8_t dev, func;
            if (adresse > 0xFF) return 0;
            if (!pci_config_devfn_ermitteln(r, &dev, &func)) return 0;
            pci_write8(0, dev, func, (uint8_t)adresse, wert);
            return 1;
        }
        default:
            return 0;
    }
}

/* Liest EIN Byte an "byte_index" innerhalb des vom Feld benutzten
 * Adressraums -- entweder direkt aus dessen Region (normales Field())
 * oder ueber die Index/Data-Register-Choreografie (IndexField()). */
static int feld_byte_lesen(const struct aml_feld* f, uint64_t byte_index, uint8_t* wert_out) {
    if (f->ist_indexfeld) {
        if (!aml_feldwert_schreiben(f->region_oder_index_pfad, byte_index)) return 0;
        uint64_t w;
        if (!aml_feldwert_lesen(f->data_pfad, &w)) return 0;
        *wert_out = (uint8_t)w;
        return 1;
    }
    if (f->ist_bankfeld) {
        /* Bank-Auswahlregister IMMER vor dem eigentlichen Zugriff auf
         * den festen BankValue setzen (siehe aml.h) -- danach ganz
         * normaler Field()-Zugriff auf dieselbe Region. */
        if (!aml_feldwert_schreiben(f->bank_auswahl_pfad, f->bank_wert)) return 0;
    }
    struct aml_region r;
    if (!aml_region_suchen(f->region_oder_index_pfad, &r)) return 0;
    return region_byte_lesen(&r, r.offset + byte_index, wert_out);
}

static int feld_byte_schreiben(const struct aml_feld* f, uint64_t byte_index, uint8_t wert) {
    if (f->ist_indexfeld) {
        if (!aml_feldwert_schreiben(f->region_oder_index_pfad, byte_index)) return 0;
        return aml_feldwert_schreiben(f->data_pfad, wert);
    }
    if (f->ist_bankfeld) {
        if (!aml_feldwert_schreiben(f->bank_auswahl_pfad, f->bank_wert)) return 0;
    }
    struct aml_region r;
    if (!aml_region_suchen(f->region_oder_index_pfad, &r)) return 0;
    return region_byte_schreiben(&r, r.offset + byte_index, wert);
}

int aml_feldwert_lesen(const char* pfad, uint64_t* wert_out) {
    struct aml_feld f;
    if (!aml_feld_suchen(pfad, &f)) return 0;
    if (f.bit_breite > 64) return 0;

    uint32_t bit_in_byte = f.bit_offset % 8;
    uint32_t start_byte = f.bit_offset / 8;
    uint32_t bytes_noetig = (bit_in_byte + f.bit_breite + 7) / 8;
    if (bytes_noetig > 8) return 0;   /* ueberschreitet unseren 64-Bit-Rohwert-Puffer */

    uint64_t rohwert = 0;
    for (uint32_t i = 0; i < bytes_noetig; i++) {
        uint8_t b;
        if (!feld_byte_lesen(&f, start_byte + i, &b)) return 0;
        rohwert |= (uint64_t)b << (8 * i);
    }

    uint64_t maske = (f.bit_breite >= 64) ? 0xFFFFFFFFFFFFFFFFULL : ((1ULL << f.bit_breite) - 1);
    *wert_out = (rohwert >> bit_in_byte) & maske;
    return 1;
}

int aml_feldwert_schreiben(const char* pfad, uint64_t wert) {
    struct aml_feld f;
    if (!aml_feld_suchen(pfad, &f)) return 0;
    if (f.bit_breite > 64) return 0;

    uint32_t bit_in_byte = f.bit_offset % 8;
    uint32_t start_byte = f.bit_offset / 8;
    uint32_t bytes_noetig = (bit_in_byte + f.bit_breite + 7) / 8;
    if (bytes_noetig > 8) return 0;

    /* Read-Modify-Write ueber die betroffenen Bytes -- auch wenn das
     * Feld sie eigentlich vollstaendig ausfuellt, ist das Lesen davor
     * billig und macht die Logik fuer beide Faelle einheitlich statt
     * einen Sonderfall "bitgenau ausgerichtet" extra zu behandeln. */
    uint64_t rohwert = 0;
    for (uint32_t i = 0; i < bytes_noetig; i++) {
        uint8_t b;
        if (!feld_byte_lesen(&f, start_byte + i, &b)) return 0;
        rohwert |= (uint64_t)b << (8 * i);
    }

    uint64_t feldmaske = (f.bit_breite >= 64) ? 0xFFFFFFFFFFFFFFFFULL : ((1ULL << f.bit_breite) - 1);
    uint64_t maske_in_rohwert = feldmaske << bit_in_byte;
    rohwert = (rohwert & ~maske_in_rohwert) | ((wert << bit_in_byte) & maske_in_rohwert);

    for (uint32_t i = 0; i < bytes_noetig; i++) {
        uint8_t b = (uint8_t)(rohwert >> (8 * i));
        if (!feld_byte_schreiben(&f, start_byte + i, b)) return 0;
    }
    return 1;
}
