/* SPDX-License-Identifier: MPL-2.0 */
/* Copyright (c) 2026 Quadrat */
#ifndef ZUSATZGERAETE_H
#define ZUSATZGERAETE_H
/*
 * Zusatzgeraete (Dez 2026): Fingerabdruckleser, Intel Integrated Sensor Hub (ISH), Thunderbolt/USB4, USB-C (UCSI) und Stifte.
 * Stand: ERKENNUNG und Anzeige (Geraete-Manager, Systemsteuerung > Fingerabdruck / USB / Maus). Treiber gibt es nur fuer Stifte
 * (USB-HID und I2C-HID, siehe hid_report_parser.c). Fuer den Rest steht im Geraete-Manager ehrlich "Treiber fehlt noch".
 */
enum zg_art { ZG_FINGER = 0, ZG_ISH, ZG_THUNDERBOLT, ZG_USBC, ZG_STIFT, ZG_ANZ };
void zusatzgeraete_init(void);    /* nach pci_init(), acpi_init() und treiber-Liste */
void zusatzgeraete_tick(void);    /* aus der Hauptschleife; scannt USB alle paar Sekunden neu (Einstecken/Abziehen) */
int  zg_anzahl(enum zg_art art);
const char* zg_zeile(enum zg_art art, int i);   /* Anzeigetext, z.B. "Goodix (27C6:55B4) - USB" */
int  zg_treiber(enum zg_art art);               /* 1 = es gibt einen laufenden Treiber (nur Stifte) */
#endif
