/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Host-Test: Sichern/Zurueckschreiben der DW-I2C-Register fuer den Ruhezustand (kernel/i2c_designware.c).
 * Der "MMIO"-Bereich ist ein gewoehnliches Feld; der Stromverlust wird durch Nullen simuliert.
 * Bauen: gcc -I../../kernel -Istubs -o i2c_s3_test i2c_s3_test.c ../../kernel/i2c_designware.c && ./i2c_s3_test */
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include "i2c_designware.h"

/* Stubs fuer das, was i2c_designware.c sonst braucht */
struct pci_device;
struct pci_device* pci_finde_klasse(int a, int b, int c) { (void)a; (void)b; (void)c; return 0; }
int pci_geraet_index(struct pci_device* d) { (void)d; return 0; }
uint64_t pci_bar_mmio_adresse(struct pci_device* d, int b) { (void)d; (void)b; return 0; }
uint16_t pci_read16(int a, int b, int c, int d) { (void)a; (void)b; (void)c; (void)d; return 0; }
void pci_write16(int a, int b, int c, int d, uint16_t v) { (void)a; (void)b; (void)c; (void)d; (void)v; }

#define PRUEFE(c) do { if (!(c)) { printf("FEHLER Zeile %d: %s\n", __LINE__, #c); return 1; } } while (0)
static uint32_t reg[0x400 / 4];
#define R(off) reg[(off) / 4]

int main(void) {
    struct i2c_dw_controller c; memset(&c, 0, sizeof c);
    c.aktiv = 1; c.mmio_basis = (uint64_t)(uintptr_t)reg;
    R(0x00) = 0x65; R(0x14) = 0x190; R(0x18) = 0x1D6; R(0x1C) = 0x3C; R(0x20) = 0x82; R(0x7C) = 0x1C; R(0x200) = 0x1234; R(0x204) = 3; R(0x6C) = 1;
    i2c_dw_s3_sichern(&c);
    PRUEFE(c.sicherung_gueltig);

    memset(reg, 0, sizeof reg);                          /* Strom weg: alles 0 */
    i2c_dw_s3_wiederherstellen(&c);
    PRUEFE(R(0x14) == 0x190 && R(0x18) == 0x1D6);        /* Takt-Zaehler */
    PRUEFE(R(0x1C) == 0x3C && R(0x20) == 0x82 && R(0x7C) == 0x1C);
    PRUEFE(R(0x200) == 0x1234 && R(0x204) == 3);         /* LPSS-Privatregister */
    PRUEFE(R(0x00) == 0x65);                             /* Betriebsart */
    PRUEFE(R(0x6C) == 1);                                /* wieder eingeschaltet */

    struct i2c_dw_controller leer; memset(&leer, 0, sizeof leer);   /* nie gesichert: nichts anfassen */
    leer.aktiv = 1; leer.mmio_basis = c.mmio_basis; memset(reg, 0, sizeof reg);
    i2c_dw_s3_wiederherstellen(&leer);
    PRUEFE(R(0x6C) == 0);

    printf("OK\n");
    return 0;
}
