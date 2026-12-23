/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef USB_SERIELL_H
#define USB_SERIELL_H
/*
 * USB-Seriell (Dez 2026): serielle Schnittstellen ueber USB fuer das Terminal (terminal.c).
 *   CDC-ACM (USB-Standard): Arduino Uno R3/Mega (16U2), Leonardo/Micro, Uno R4, ESP32-S2/S3/C3 (USB), Raspberry Pi Pico, viele Modems
 *   FTDI FT232R/FT232H/FT-X, FT2232/FT4232 (erster Anschluss)       - Baudraten-Teiler nach FTDI AN232B-05
 *   Silicon Labs CP2102/CP2104 (CP2105/CP2108: erster Anschluss)       - Befehle nach Silicon Labs AN571
 *   WCH CH340/CH341 (viele Arduino-Nachbauten, ESP-Platinen)          - Register nach dem Linux-Treiber ch341.c (siehe HERKUNFT.md)
 * Benutzt nur die vorhandenen Bulk-Funktionen des USB-Kerns (bulk_endpunkt_einrichten, bulk_transfer, bulk_in_starten/
 * _ergebnis), keine Aenderung am Host-Controller. Hoechstens USB_SER_MAX Geraete, Namen USB-COM1 ... USB-COM4.
 */
#include <stdint.h>
#include "usb.h"

#define USB_SER_MAX 8   /* die ersten 4 Plaetze sind im Terminal waehlbar, Modem-Schnittstellen kommen von hinten */

/* Vom USB-Kern (usb.c) fuer jedes neue Geraet gerufen: 1 = als serielles Geraet uebernommen */
int  usb_seriell_geraet_pruefen(struct usb_geraet* g);
int  usb_seriell_verbund_pruefen(struct usb_geraet* g);      /* CDC-Teil eines Verbundgeraets (andere erste Schnittstelle), ohne SET_CONFIGURATION */
void usb_seriell_geraet_entfernt(struct usb_geraet* g);

/* Fuer das Terminal. slot 0..USB_SER_MAX-1 */
int  usb_seriell_vorhanden(int slot);
int  usb_seriell_belegt(int slot);                           /* 1 = vom Modem-Treiber (modem.c) belegt, nicht fuers Terminal */
void usb_seriell_modem_markieren(int slot, int ein);
int  usb_seriell_offen(int slot);                            /* 1 = geoeffnet (z. B. vom Terminal) */
int  usb_seriell_geraet_adresse(int slot);                   /* USB-Adresse des Geraets, -1 = kein Platz */                       /* 1 = Geraet steckt */
int  usb_seriell_vid(int slot);                              /* USB-Herstellernummer, 0 = kein Geraet */
int  usb_seriell_schnittstelle(int slot);                    /* Nummer der USB-Schnittstelle mit den Datenendpunkten */
const char* usb_seriell_name(int slot);                     /* "USB-COM1" */
const char* usb_seriell_art(int slot);                      /* z. B. "CDC-ACM (2341:0043)" */
/* datenbits 7/8, paritaet 0 keine / 1 ungerade / 2 gerade, stopbits 1/2. 0 = ok */
int  usb_seriell_oeffnen(int slot, uint32_t baud, int datenbits, int paritaet, int stopbits);
void usb_seriell_schliessen(int slot);
int  usb_seriell_baud_setzen(int slot, uint32_t baud);        /* Baudrate eines offenen Anschlusses aendern, 0 = ok */
int  usb_seriell_status(int slot);                            /* Bit0 steckt, Bit1 offen, Bit2 vom Modem belegt; 0 = kein Geraet */
int  usb_seriell_dtr_rts(int slot, int dtr, int rts);
int  usb_seriell_senden(int slot, const void* daten, int n);   /* Bytes gesendet, -1 Fehler */
int  usb_seriell_lesen(int slot, void* ziel, int max);         /* Bytes (0 = nichts da), -1 = Geraet weg; blockiert nie */

#endif
