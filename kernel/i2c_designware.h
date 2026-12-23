/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef I2C_DESIGNWARE_H
#define I2C_DESIGNWARE_H

#include <stdint.h>

/*
 * DesignWare-I2C-Controller (Synopsys DW_apb_i2c IP-Kern) — bei
 * Intel- UND vielen AMD-Plattformen die Hardware hinter "Serial IO
 * I2C" (PCI-Klasse 0x0C80, "Serial bus controller"), an der ein
 * modernes I2C-HID-Touchpad haengt. Siehe i2c_hid_touchpad.h fuer
 * den Gesamtzusammenhang.
 *
 * Registeroffsets aus dem oeffentlich dokumentierten DW_apb_i2c-
 * Registersatz (Synopsys, auch in vielen Open-Source-Treibern
 * identisch wiedergefunden, z.B. Linux drivers/i2c/busses/
 * i2c-designware-*).
 *
 * BEWUSST NUR POLLEND, kein Interrupt-Betrieb — ein GPIO-Interrupt-
 * Controller-Treiber (fuer die INT-Leitung des Touchpads) waere ein
 * komplett eigenes, weiteres Vorhaben. Fuer HID-over-I2C reicht
 * Polling: wir fragen das Eingaberegister periodisch selbst ab,
 * statt auf eine Interrupt-Benachrichtigung zu warten (siehe
 * i2c_hid_touchpad.c) — etwas ineffizienter, aber funktional
 * gleichwertig fuer unsere Zwecke.
 *
 * TAKTFREQUENZ BEWUSST NICHT NEU PROGRAMMIERT — welche SCL-High-/
 * Low-Count-Werte fuer die tatsaechliche Referenztakt-Frequenz
 * dieser Plattform richtig waeren, wissen wir nicht (das variiert
 * pro Generation/Board und wird normalerweise aus einer ACPI-
 * Eigenschaft oder Firmware-Kalibrierung uebernommen). Wir lassen
 * IC_xS_SCL_HCNT/LCNT unangetastet und uebernehmen, was die Firmware
 * beim Boot bereits eingestellt hat — auf den allermeisten Systemen
 * funktioniert der Bus dann bereits vor unserem Zugriff (er wird ja
 * schon von der Firmware/dem EC fuer andere Zwecke benutzt).
 * DOKUMENTIERTE UNSICHERHEIT, siehe HID_TOUCHPAD_STATUS.md.
 */

#define I2C_DW_SICHERUNG_N 16
struct i2c_dw_controller {
    int aktiv;
    uint64_t mmio_basis;
    uint32_t sicherung[I2C_DW_SICHERUNG_N];   /* S3: gesicherte Registerwerte */
    int      sicherung_gueltig;
    uint16_t vendor, device;                   /* PCI-Kennung (Hardwarebericht) */
    uint8_t  pci_bus, pci_dev, pci_fn;
    int      war_im_reset;                     /* Firmware hatte den Controller im Reset gelassen */
};
/* Wie viele PCI-Geraete als moegliche I2C-Controller in Frage kamen (vor der DesignWare-Pruefung). */
int i2c_dw_kandidaten(void);

#define I2C_DW_MAX_CONTROLLER 8

/* Alle PCI-Geraete der Klasse 0x0C80 ("Serial bus controller",
 * Intel/AMD Serial-IO-I2C) finden, deren MMIO-Speicherbereich
 * aktivieren und den Controller in den Master-Grundzustand
 * versetzen (Disable -> IC_CON setzen -> Enable). Fuellt
 * controllers[] (Kapazitaet I2C_DW_MAX_CONTROLLER), gibt die
 * tatsaechliche Anzahl zurueck. Ein einzelner fehlgeschlagener
 * Controller wird uebersprungen (aktiv bleibt 0 fuer ihn), kein
 * Abbruch der uebrigen. */
int i2c_dw_alle_initialisieren(struct i2c_dw_controller controllers[I2C_DW_MAX_CONTROLLER]);

/* Registerpointer (2 Byte, little-endian) an slave_adresse
 * schreiben, dann (mit I2C-Repeated-Start, kein Stop dazwischen)
 * laenge Byte zurücklesen — die uebliche I2C-Grundtransaktion fuer
 * praktisch jedes einfache Peripheriegeraet, hier speziell fuer
 * HID-over-I2C benutzt (siehe i2c_hid_touchpad.c: HID-Deskriptor,
 * Report-Deskriptor und Eingabeberichte werden alle genau so
 * abgeholt). Rein pollend mit kurzem Zeitlimit (siehe .c) — ein
 * NACK (kein Geraet an dieser Adresse) schlaegt schnell fehl, kein
 * langes Haengen. Gibt 1 bei Erfolg zurueck, 0 bei Zeitueberschreitung
 * oder NACK/Abbruch. */
/* Rohbytes an slave_adresse schreiben (mit STOP am Ende) -- fuer HID-over-I2C-Kommandos (SET_POWER, RESET). */
int i2c_dw_schreiben(struct i2c_dw_controller* c, uint8_t slave_adresse, const uint8_t* daten, uint32_t laenge);

int i2c_dw_register_lesen(struct i2c_dw_controller* c, uint8_t slave_adresse,
                          uint16_t reg, uint8_t* puffer, uint32_t laenge);

/* Ruhezustand (S3): die Register des Controllers (Takt-Zaehler, Schwellen, SDA-Haltezeit, Intel-LPSS-Privatregister) werden
 * vor dem Schlafen gesichert und nach dem Aufwachen zurueckgeschrieben -- die Firmware stellt sie nicht fuer uns wieder her,
 * und ohne die Takt-Zaehler laeuft der Bus nicht. Danach ist der Controller wie nach i2c_dw_alle_initialisieren() bereit. */
void i2c_dw_s3_sichern(struct i2c_dw_controller* c);
void i2c_dw_s3_wiederherstellen(struct i2c_dw_controller* c);

#endif /* I2C_DESIGNWARE_H */
