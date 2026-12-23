/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef ACPI_H
#define ACPI_H

#include <stdint.h>

/*
 * ACPI — Advanced Configuration and Power Interface
 *
 * Liest die Firmware-Tabellen, um herauszufinden, wie dieser Rechner
 * ausgeschaltet werden will. Der Weg:
 *
 *   RSDP  (vom Bootloader)  → zeigt auf
 *   XSDT/RSDT               → Liste aller Tabellen, darin
 *   FADT                    → PM1a/PM1b-Control-Ports + DSDT-Adresse
 *   DSDT                    → enthaelt das \_S5_-Paket mit den
 *                             Sleep-Type-Werten fuer "aus"
 *
 * Ergebnis wird an power_set_acpi() uebergeben.
 */

/* ACPI initialisieren. rsdp_addr kommt aus boot_info.
 * Rueckgabe: 1 bei Erfolg (Shutdown-Werte gefunden), sonst 0. */
int acpi_init(uint64_t rsdp_addr);

/* Aufbereitete Werte (0 wenn acpi_init fehlschlug) */
uint32_t acpi_get_pm1a_ctrl(void);
/* PM1a-Ereignisblock (Status bei evt_port, Freigabe bei evt_port+evt_len/2), FADT-Flags,
 * SMI-Befehlsport und der Wert zum Einschalten des ACPI-Modus. 0 = unbekannt. */
void acpi_get_pm1_ereignis(uint32_t* evt_port, int* evt_len, uint32_t* fadt_flags, uint32_t* smi_port, uint8_t* acpi_enable_wert);
uint32_t acpi_get_pm1b_ctrl(void);
uint16_t acpi_get_slp_typa(void);
uint16_t acpi_get_slp_typb(void);

/* Kurzer Statustext fuer die Boot-Ausgabe */
const char* acpi_status_text(void);

/* Herstellerkennung aus der RSDP, z.B. "VBOX", "BOCHS" oder der
 * Name des Board-Herstellers. Verraet die Umgebung auch dann,
 * wenn CPUID kein Hypervisor-Bit meldet. */
const char* acpi_oem_id(void);

/* Beliebige ACPI-Tabelle anhand ihrer 4-Byte-Signatur suchen (z.B.
 * "APIC" fuer die MADT) — fuer apic.c, damit es nicht selbst nochmal
 * RSDP/XSDT/RSDT durchlaufen muss. Nutzt denselben XSDT/RSDT-Stand,
 * den acpi_init() beim Start ermittelt hat; gibt 0 zurueck, wenn
 * acpi_init() nie erfolgreich lief oder die Tabelle fehlt. */
uint64_t acpi_find_table(const char* signature);

/* Alle Tabellen mit dieser Signatur sammeln (anders als
 * acpi_find_table() oben, das nur die erste liefert) — fuer SSDT,
 * wovon es mehrere geben kann (siehe i2c_hid_touchpad.c). */
int acpi_alle_tabellen_sammeln(const char* signature, uint64_t* ergebnisse, int max);

/* Rohe DSDT-Adresse (physisch, identity-gemappt) — 0 wenn acpi_init()
 * nie so weit kam. Fuer akku.c, das selbst im AML nach der (optionalen)
 * QEMU-Batterie-OperationRegion sucht (siehe dort — dieselbe
 * "pragmatische Suche ohne vollstaendigen AML-Interpreter" wie beim
 * \_S5_-Paket oben). */
uint64_t acpi_get_dsdt(void);

/* Ruhezustand (S3): 1, wenn \_S3_ und FACS vorhanden (s3.c). */
int acpi_s3_info(uint16_t* typa, uint16_t* typb, uint64_t* facs, uint32_t* pm1a_evt, uint32_t* pm1b_evt);

#endif /* ACPI_H */
