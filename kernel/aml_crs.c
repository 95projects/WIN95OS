/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "aml_crs.h"
#include "string.h"

/*
 * Siehe aml_crs.h fuer die Gesamteinordnung und Quellenlage.
 */

#define TAG_END        0x79   /* Small Item, Name=0xF, Laenge=1 */
#define TAG_SERIALBUS  0x8E   /* Large Item, Name=0xE */
#define TAG_GPIO       0x8C   /* Large Item, Name=0xC */

static void pfad_kopieren(char* ziel, uint32_t ziel_kap, const char* quelle, uint32_t laenge) {
    uint32_t n = laenge;
    if (n >= ziel_kap) n = ziel_kap - 1;
    memcpy(ziel, quelle, n);
    ziel[n] = 0;
}

/* GenericSerialBus-Deskriptor (Tag 0x8E) -- Byte-Layout 1:1 aus
 * Microsofts PNP_SERIAL_BUS_DESCRIPTOR/PNP_I2C_SERIAL_BUS_DESCRIPTOR
 * (reshub.h), siehe aml_crs.h. "body" beginnt NACH Tag(1)+Length(2). */
static void serialbus_i2c_pruefen(const uint8_t* body, uint16_t body_len, struct aml_crs_i2c* out) {
    if (out->gefunden) return;
    if (body_len < 9) return;

    uint8_t serialbustype = body[2];
    if (serialbustype != 1) return;   /* nur I2C (1) -- SPI(2)/UART(3) hier nicht ausgewertet */

    uint16_t typedatalen = (uint16_t)body[7] | ((uint16_t)body[8] << 8);
    if ((uint32_t)9 + typedatalen > body_len) return;
    if (typedatalen < 6) return;   /* ConnectionSpeed(4)+SlaveAddress(2) minimum */

    const uint8_t* td = body + 9;
    uint32_t geschwindigkeit = (uint32_t)td[0] | ((uint32_t)td[1] << 8) |
                              ((uint32_t)td[2] << 16) | ((uint32_t)td[3] << 24);
    uint16_t slave_adresse = (uint16_t)td[4] | ((uint16_t)td[5] << 8);

    uint32_t rs_start = (uint32_t)9 + typedatalen;
    if (rs_start >= body_len) return;
    const char* rs = (const char*)(body + rs_start);
    uint32_t maxlen = body_len - rs_start;
    uint32_t slen = 0;
    while (slen < maxlen && rs[slen] != 0) slen++;
    if (slen == 0 || slen >= maxlen) return;   /* kein Nullterminator gefunden -- unplausibel */

    out->slave_adresse = slave_adresse;
    out->geschwindigkeit_hz = geschwindigkeit;
    pfad_kopieren(out->bus_controller_pfad, sizeof(out->bus_controller_pfad), rs, slen);
    out->gefunden = 1;
}

/* Gemeinsamer Kopf fuer GpioInt UND GpioIo (Tag 0x8C) -- beide teilen
 * sich exakt dasselbe Byte-Layout (ACPICA-Quellcode + EDK2/UEFI-Header
 * gegengeprueft, siehe aml_crs.h), nur GpioConnectionType (body[1])
 * und die Bedeutung der General-/Interrupt-oder-IO-Flags (body[4..5])
 * unterscheiden sich. Liefert 1 bei plausibel gefundenem Deskriptor
 * des gewuenschten Typs (0=Interrupt, 1=Io) und setzt *pin_out,
 * *flags_out, *pfad_out, sonst 0 -- Plausibilitaetspruefung wie gehabt:
 * lieber "nicht gefunden" als falsche Werte uebernehmen. */
static int gpio_kopf_pruefen(const uint8_t* body, uint16_t body_len, uint8_t gesuchter_typ,
                             uint16_t* pin_out, uint16_t* flags_out,
                             char* pfad_out, uint32_t pfad_kap) {
    if (body_len < 20) return 0;

    uint8_t verbindungstyp = body[1];
    if (verbindungstyp != gesuchter_typ) return 0;

    uint16_t flags = (uint16_t)body[4] | ((uint16_t)body[5] << 8);
    uint16_t pintable_offset = (uint16_t)body[11] | ((uint16_t)body[12] << 8);
    uint16_t quellname_offset = (uint16_t)body[14] | ((uint16_t)body[15] << 8);

    /* Plausibilitaetspruefung statt blind zu vertrauen (siehe aml_crs.h):
     * die Pin-Tabelle muss NACH dem festen 20-Byte-Kopf liegen, der
     * Quellname NACH der Pin-Tabelle, beides innerhalb der Deskriptor-
     * grenzen. Verletzt eine dieser Bedingungen die Erwartung, ist
     * entweder unser angenommenes Layout an dieser Stelle falsch oder
     * der Deskriptor selbst kaputt -- in beiden Faellen lieber sauber
     * "nicht gefunden" als falsche Werte uebernehmen. */
    if (pintable_offset < 20 || pintable_offset + 2 > body_len) return 0;
    if (quellname_offset < pintable_offset || quellname_offset >= body_len) return 0;

    uint16_t pin = (uint16_t)body[pintable_offset] | ((uint16_t)body[pintable_offset + 1] << 8);

    const char* rs = (const char*)(body + quellname_offset);
    uint32_t maxlen = body_len - quellname_offset;
    uint32_t slen = 0;
    while (slen < maxlen && rs[slen] != 0) slen++;
    if (slen == 0 || slen >= maxlen) return 0;

    *pin_out = pin;
    *flags_out = flags;
    pfad_kopieren(pfad_out, pfad_kap, rs, slen);
    return 1;
}

static void gpio_interrupt_pruefen(const uint8_t* body, uint16_t body_len, struct aml_crs_gpio_interrupt* out) {
    if (out->gefunden) return;
    uint16_t pin, flags;
    if (!gpio_kopf_pruefen(body, body_len, 0 /* GpioInt */, &pin, &flags,
                           out->gpio_controller_pfad, sizeof(out->gpio_controller_pfad))) return;
    out->pin_nummer = pin;
    out->modus = (uint8_t)(flags & 0x1);          /* Bit 0: 0=Level, 1=Edge */
    out->polaritaet = (uint8_t)((flags >> 1) & 0x3);   /* Bits 1-2: Polarity */
    out->gefunden = 1;
}

/* GpioIo -- gleicher Kopf wie GpioInt (siehe oben), GpioConnectionType
 * 1 statt 0. Die "Interrupt and IO Flags" bedeuten hier IoRestriction
 * (Bits 0-1) und Sharing (Bit 3), siehe ACPI 6.5 Tabelle 19.10 -- fuer
 * dieses Projekt reicht IoRestriction, Sharing wird nicht gebraucht. */
static void gpio_io_pruefen(const uint8_t* body, uint16_t body_len, struct aml_crs_gpio_io* out) {
    if (out->gefunden) return;
    uint16_t pin, flags;
    if (!gpio_kopf_pruefen(body, body_len, 1 /* GpioIo */, &pin, &flags,
                           out->gpio_controller_pfad, sizeof(out->gpio_controller_pfad))) return;
    out->pin_nummer = pin;
    out->io_restriction = (uint8_t)(flags & 0x3);
    out->gefunden = 1;
}

static void crs_durchlaufen(const uint8_t* daten, uint32_t laenge,
                            struct aml_crs_i2c* i2c_out, struct aml_crs_gpio_interrupt* gpio_int_out,
                            struct aml_crs_gpio_io* gpio_io_out) {
    uint32_t pos = 0;
    while (pos < laenge) {
        uint8_t b = daten[pos];

        if (b & 0x80) {
            /* Large Item: Tag(1) Length(2, LE) Body(Length Byte) */
            if (pos + 3 > laenge) return;
            uint16_t item_len = (uint16_t)daten[pos + 1] | ((uint16_t)daten[pos + 2] << 8);
            if ((uint32_t)pos + 3 + item_len > laenge) return;
            const uint8_t* body = daten + pos + 3;

            if (b == TAG_SERIALBUS && i2c_out) serialbus_i2c_pruefen(body, item_len, i2c_out);
            if (b == TAG_GPIO && gpio_int_out) gpio_interrupt_pruefen(body, item_len, gpio_int_out);
            if (b == TAG_GPIO && gpio_io_out) gpio_io_pruefen(body, item_len, gpio_io_out);

            pos += 3 + item_len;
        } else {
            /* Small Item: Tag(1) Body(Laenge aus unteren 3 Bits) */
            if (b == TAG_END) return;
            uint8_t ilen = b & 0x07;
            pos += 1 + ilen;
        }
    }
}

int aml_crs_i2c_suchen(const struct aml_geraet* geraet, struct aml_crs_i2c* out) {
    memset(out, 0, sizeof(*out));
    if (!geraet->crs_daten || geraet->crs_laenge == 0) return 0;
    crs_durchlaufen(geraet->crs_daten, geraet->crs_laenge, out, NULL, NULL);
    return out->gefunden;
}

int aml_crs_gpio_interrupt_suchen(const struct aml_geraet* geraet, struct aml_crs_gpio_interrupt* out) {
    memset(out, 0, sizeof(*out));
    if (!geraet->crs_daten || geraet->crs_laenge == 0) return 0;
    crs_durchlaufen(geraet->crs_daten, geraet->crs_laenge, NULL, out, NULL);
    return out->gefunden;
}

int aml_crs_gpio_io_suchen(const struct aml_geraet* geraet, struct aml_crs_gpio_io* out) {
    memset(out, 0, sizeof(*out));
    if (!geraet->crs_daten || geraet->crs_laenge == 0) return 0;
    crs_durchlaufen(geraet->crs_daten, geraet->crs_laenge, NULL, NULL, out);
    return out->gefunden;
}
