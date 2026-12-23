/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef AML_CRS_H
#define AML_CRS_H

#include <stdint.h>
#include "aml.h"

/*
 * _CRS-Ressourcenbeschreibungen — Stufe 4 (siehe AML_STATUS.md und
 * Chat-Verlauf). Wertet die rohen _CRS-Bufferbytes aus, die Stufe 1
 * bereits in struct aml_geraet.crs_daten/crs_laenge gesammelt hat.
 *
 * GRUNDLAGE: Byte-Layouts stammen aus mehreren unabhaengigen, sich
 * gegenseitig bestaetigenden Quellen — der GenericSerialBus/I2C-Teil
 * 1:1 aus Microsofts PNP_SERIAL_BUS_DESCRIPTOR/PNP_I2C_SERIAL_BUS_
 * DESCRIPTOR-Treiberdokumentation (reshub.h), der GPIO-Teil aus der
 * Feldreihenfolge des echten ACPICA-Referenzquellcodes (rsserial.c,
 * acpi_rs_convert_gpio[]) UND unabhaengig davon aus EDK2/UEFI-Headern
 * (Acpi50.h) gegengeprueft. Beim GPIO-Deskriptor bleibt eine kleine
 * Rest-Unsicherheit bei der exakten Byte-Auffuellung der festen
 * Kopfdaten (die FeldREIHENFOLGE ist zweifach bestaetigt, die exakte
 * Gesamtlaenge in Byte war zwischen den Quellen nicht ganz deckungs-
 * gleich) — deshalb wird das Ergebnis vor der Uebernahme mit einer
 * Plausibilitaetspruefung gegengecheckt (siehe aml_crs.c); schlaegt
 * die fehl, wird "nicht gefunden" zurueckgegeben statt falscher Daten.
 *
 * Unterstuetzt: GenericSerialBus (I2C, SPI erkannt aber nur I2C-Felder
 * ausgewertet — SPI fuer dieses Projekt aktuell nicht gebraucht),
 * GpioInt (Interrupt-Verbindung), GpioIo (Ein-/Ausgabe-Verbindung —
 * gleiches Deskriptor-Kopflayout wie GpioInt, siehe aml_crs.c, nur
 * per GpioConnectionType unterschieden). NICHT unterstuetzt: UART,
 * klassische IRQ/DMA/Memory/IO-Deskriptoren (fuer Akku/Deckel/
 * Touchpad nicht gebraucht) — werden beim Durchlaufen sauber
 * uebersprungen.
 */

struct aml_crs_i2c {
    int      gefunden;
    uint16_t slave_adresse;
    uint32_t geschwindigkeit_hz;
    char     bus_controller_pfad[128];   /* z.B. "\_SB.PCI0.I2C1" -- (relativ, wie im _CRS angegeben) */
};

struct aml_crs_gpio_interrupt {
    int      gefunden;
    uint16_t pin_nummer;        /* erste (ueblicherweise einzige) Pin-Nummer der Liste */
    uint8_t  polaritaet;        /* 0=ActiveHigh, 1=ActiveLow, 2=ActiveBoth */
    uint8_t  modus;             /* 0=Level, 1=Edge */
    char     gpio_controller_pfad[128];
};

struct aml_crs_gpio_io {
    int      gefunden;
    uint16_t pin_nummer;        /* erste (ueblicherweise einzige) Pin-Nummer der Liste */
    uint8_t  io_restriction;    /* ACPI 6.5 Tab. 19.10: 0=Keine,1=NurEingabe,2=NurAusgabe,3=Keine+Erhalten */
    char     gpio_controller_pfad[128];
};

/* Durchsucht geraet->crs_daten nach dem ERSTEN GenericSerialBus-I2C-
 * Deskriptor bzw. dem ERSTEN GpioInt-/GpioIo-Deskriptor. Gibt 1 zurueck
 * und fuellt *out, wenn gefunden UND plausibel, sonst 0 (out->gefunden
 * bleibt dann 0). */
int aml_crs_i2c_suchen(const struct aml_geraet* geraet, struct aml_crs_i2c* out);
int aml_crs_gpio_interrupt_suchen(const struct aml_geraet* geraet, struct aml_crs_gpio_interrupt* out);
int aml_crs_gpio_io_suchen(const struct aml_geraet* geraet, struct aml_crs_gpio_io* out);

#endif /* AML_CRS_H */
