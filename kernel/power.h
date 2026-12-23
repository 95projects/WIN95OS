/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef POWER_H
#define POWER_H

#include <stdint.h>

/*
 * Power-Management — Herunterfahren und Neustart
 *
 * Schaltet den Rechner aus bzw. startet ihn neu. Es werden mehrere
 * Verfahren nacheinander probiert, weil kein einzelnes auf allen
 * Systemen funktioniert (QEMU, VirtualBox, echte Hardware).
 */

/* ACPI-Daten aus der FADT übernehmen (vom Bootloader/ACPI-Parser).
 * Wird power_set_acpi() nie aufgerufen, nutzt power_off() die
 * bekannten Standard-Ports der Emulatoren. */
void power_set_acpi(uint32_t pm1a_ctrl, uint32_t pm1b_ctrl,
                    uint16_t slp_typa, uint16_t slp_typb);

/* Weitere FADT-Werte: PM1-Ereignisbloecke (Statusbits loeschen), GPE0-Block, Reset-Register (RESET_REG_SUP). */
void power_set_acpi_zusatz(uint32_t pm1a_evt, uint32_t pm1b_evt, int pm1_evt_len, uint32_t gpe0, int gpe0_len,
                           int reset_unterstuetzt, uint8_t raum, uint64_t adresse, uint8_t wert);

/* UEFI-Laufzeitdienst ResetSystem in der Speicherkarte suchen (einmal beim Start, nach acpi_init). */
struct boot_info;
void power_efi_suchen(const struct boot_info* b);
const char* power_efi_text(void);
const char* power_reset_text(void);   /* Reset-Register der FADT, fuer den Hardwarebericht */

/* Einzelne GPE des GPE0-Blocks als Weckquelle (Standby) setzen/loeschen, siehe power.c. 0 = ok. */
int power_gpe_wecken(int gpe, int an, int* war_gesetzt);

/* Rechner ausschalten. Kehrt im Erfolgsfall nicht zurueck. */
void power_off(void);

/* Rechner neu starten. Kehrt im Erfolgsfall nicht zurueck. */
void power_reboot(void);

/* Alle Interrupts aus und CPU anhalten — letzte Rettung, wenn
 * kein Ausschalt-Verfahren greift. Kehrt nie zurueck. */
void power_halt(void);

#endif /* POWER_H */
