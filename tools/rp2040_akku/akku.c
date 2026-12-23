/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/*
 * Win95OS Akku-Firmware fuer den RP2040 (Stufe 4, Dez 2026).
 *
 * Liest den INA219 des Waveshare UPS Module 3S ueber I2C und schickt jede Sekunde eine Textzeile ueber USB (CDC):
 *
 *     W95AKKU 1 <Spannung in mV> <Strom in mA>\n          Strom: positiv = laedt, negativ = entlaedt
 *
 * Eigene Umsetzung nach dem oeffentlichen INA219-Datenblatt (Texas Instruments) und mit dem offiziellen Raspberry-Pi-Pico-SDK
 * (BSD-3-Clause). Das SDK liegt NICHT in diesem Repository (siehe README.md: Version und Bezug).
 *
 * UNGETESTET: Diese Datei wurde weder gebaut noch auf einem RP2040 oder dem UPS-Modul ausprobiert. Die mit "UNGEPRUEFT" markierten
 * Werte (I2C-Adresse, Pins, Messwiderstand, Stromrichtung) stammen nicht aus einer eigenen Messung und muessen am Geraet kontrolliert
 * werden, bevor man den Zahlen traut.
 *
 * Eingaben ueber USB werden ignoriert (Win95OS schickt beim Anschluss ggf. ein "AT" an unbekannte Geraete).
 * GP26 bis GP28 werden NICHT benutzt.
 */
#include <stdio.h>
#include <stdint.h>
#include "pico/stdlib.h"
#include "hardware/i2c.h"

#ifndef AKKU_I2C_PORT
#define AKKU_I2C_PORT   i2c0
#endif
#ifndef AKKU_PIN_SDA
#define AKKU_PIN_SDA    4          /* UNGEPRUEFT: je nach Platine/Herausfuehrung am IOTA anpassen; nicht GP26..GP28 */
#endif
#ifndef AKKU_PIN_SCL
#define AKKU_PIN_SCL    5          /* UNGEPRUEFT */
#endif
#ifndef AKKU_INA219_ADRESSE
#define AKKU_INA219_ADRESSE 0x41   /* UNGEPRUEFT: Adresse laut Hersteller des UPS-Moduls pruefen (A0/A1) */
#endif
#ifndef AKKU_SHUNT_MILLIOHM
#define AKKU_SHUNT_MILLIOHM 10     /* UNGEPRUEFT: Messwiderstand des Moduls in Milliohm */
#endif
#ifndef AKKU_STROM_VORZEICHEN
#define AKKU_STROM_VORZEICHEN 1    /* UNGEPRUEFT: -1 drehen, falls "laedt" und "entlaedt" vertauscht erscheinen */
#endif

/* INA219-Register (Datenblatt): 0x00 Konfiguration, 0x02 Busspannung, 0x04 Strom, 0x05 Kalibrierung */
#define REG_KONFIG   0x00
#define REG_BUS      0x02
#define REG_STROM    0x04
#define REG_KALIB    0x05

/* Strom-LSB = 0,1 mA (100 uA). Kalibrierwert nach Datenblatt: Cal = 0,04096 / (Strom_LSB[A] * R_shunt[Ohm])
 *   = 0,04096 / (0,0001 * R_mohm / 1000) = 409600 / R_mohm   (bei 10 mOhm: 40960) */
#define STROM_LSB_UA  100
#define KALIB_WERT    ((uint16_t)(409600u / (uint32_t)AKKU_SHUNT_MILLIOHM))

static int ina_schreiben(uint8_t reg, uint16_t wert) {
    uint8_t b[3] = { reg, (uint8_t)(wert >> 8), (uint8_t)wert };
    return i2c_write_blocking(AKKU_I2C_PORT, AKKU_INA219_ADRESSE, b, 3, false) == 3;
}
static int ina_lesen(uint8_t reg, uint16_t* wert) {
    uint8_t b[2];
    if (i2c_write_blocking(AKKU_I2C_PORT, AKKU_INA219_ADRESSE, &reg, 1, true) != 1) return 0;
    if (i2c_read_blocking(AKKU_I2C_PORT, AKKU_INA219_ADRESSE, b, 2, false) != 2) return 0;
    *wert = (uint16_t)((b[0] << 8) | b[1]);
    return 1;
}

int main(void) {
    stdio_init_all();                       /* USB-CDC (im CMake: pico_enable_stdio_usb) */
    i2c_init(AKKU_I2C_PORT, 100 * 1000);
    gpio_set_function(AKKU_PIN_SDA, GPIO_FUNC_I2C);
    gpio_set_function(AKKU_PIN_SCL, GPIO_FUNC_I2C);
    gpio_pull_up(AKKU_PIN_SDA);
    gpio_pull_up(AKKU_PIN_SCL);

    int bereit = 0;
    for (;;) {
        sleep_ms(1000);
        if (!bereit) bereit = ina_schreiben(REG_KALIB, KALIB_WERT);   /* Konfiguration bleibt beim Standardwert (32 V, +-320 mV) */
        if (!bereit) continue;                                         /* INA219 antwortet nicht: nichts senden */
        uint16_t bus, strom;
        if (!ina_lesen(REG_BUS, &bus) || !ina_lesen(REG_STROM, &strom)) { bereit = 0; continue; }
        int mv = (int)(bus >> 3) * 4;                                  /* Bits 15..3, 4 mV je Schritt */
        int ma = (((int)(int16_t)strom * STROM_LSB_UA) / 1000) * AKKU_STROM_VORZEICHEN;   /* Register * 0,1 mA */
        printf("W95AKKU 1 %d %d\n", mv, ma);
    }
}
