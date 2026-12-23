/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef WEBGERAETE_H
#define WEBGERAETE_H

#include <stdint.h>

/*
 * Unterbau fuer WebUSB, WebHID, Web Serial und (spaeter) Web Bluetooth. Ein einziger Einstieg wgw_aufruf() mit Operationsnummer; Daten gehen als Bytefolgen hin
 * und her (Texte als UTF-8), damit die JS-Anbindung (qjs_dom.c, D.geraet) nur Puffer durchreichen muss.
 *
 * Auswahlfenster (alle requestDevice/requestPort-Aufrufe): Titelzeile + Eintraege getrennt durch '\n'; Nutzer waehlt oder bricht ab.
 * USB: Geraete werden ueber ihre USB-Adresse angesprochen; es gibt nur Geraete, die der Kernel nicht selbst benutzt (Tastaturen, Maeuse,
 * Speicher, Hubs, Audio, Kameras, Drucker, Bluetooth-Adapter, Netzwerkadapter bleiben unsichtbar). Serial: COM2 bis COM4 (COM1 ist die Debug-Konsole).
 */

enum {
    WGW_WAHL_START = 0,      /* in = Text: Titel '\n' Eintrag '\n' Eintrag ... ; a = Ziel: 0 USB, 1 HID, 2 Serial, 3 Bluetooth ; Rueckgabe 0 = gestartet, -1 = belegt */
    WGW_WAHL_STAND = 1,      /* Rueckgabe: -2 offen, -1 abgebrochen, >= 0 gewaehlter Eintrag */
    WGW_TOAST = 20,          /* in = Titel '\n' Text: Benachrichtigungsfenster unten rechts */
    WGW_TOAST_STAND = 21,    /* 0 keine, 1 offen, 2 angeklickt, 3 vom Nutzer geschlossen (2/3 werden einmal gemeldet) */
    WGW_TOAST_ZU = 22,
    WGW_USB_LISTE = 10,      /* a = 0 USB, 1 HID ; out = Zeilen "adresse|vid|pid|klasse|unterklasse|protokoll|usbver|geraeteVer|devKlasse|devUnter|devProto|hersteller|produkt|seriennr" */
    WGW_USB_KONFIG = 11,     /* a = Adresse ; out = Konfigurationsdeskriptor (komplett) */
    WGW_USB_STEUER = 12,     /* a = Adresse, b = Richtung (1 = IN) ; in = Setup-Paket (8 Byte) [+ Daten bei OUT] ; Rueckgabe Bytes, out = Antwort bei IN */
    WGW_USB_EP = 13,         /* a = Adresse, b = Endpunktadresse | (Typ << 8) | (maxPaket << 16) ; Typ 2 = Bulk, 3 = Interrupt ; Rueckgabe 1 = ok */
    WGW_USB_BULK_OUT = 14,   /* a = Adresse, b = Endpunktadresse ; in = Daten ; Rueckgabe gesendete Bytes */
    WGW_USB_IN_START = 15,   /* a = Adresse, b = Endpunktadresse ; in = 4 Byte Laenge (LE) ; Rueckgabe 1 = laeuft */
    WGW_USB_IN_ERG = 16,     /* a = Adresse, b = Endpunktadresse ; Rueckgabe >0 Bytes (out), 0 = laeuft noch, -1 = Fehler, -2 = leeres Paket */
    WGW_USB_INTR = 17,       /* a = Adresse, b = Endpunktadresse ; neuester Interrupt-Bericht ; Rueckgabe Bytes (out) oder 0 */
    WGW_USB_BELEGEN = 18,    /* a = Adresse, b = 1 (Web-Seite benutzt das Geraet: Kernel-HID-Abfrage ruht) / 0 */
    WGW_USB_DA = 19,         /* a = Adresse ; Rueckgabe 1 = Geraet noch angeschlossen */
    WGW_SER_LISTE = 30,      /* out = Zeilen "nr|Name" */
    WGW_SER_OEFFNEN = 31,    /* a = nr, b = Baudrate ; in = 3 Byte: Datenbits, Stoppbits, Paritaet (0 keine, 1 ungerade, 2 gerade) ; Rueckgabe 1 = ok */
    WGW_SER_SCHLIESSEN = 32, /* a = nr */
    WGW_SER_LESEN = 33,      /* a = nr ; out = verfuegbare Bytes (bis out_max) */
    WGW_SER_SCHREIBEN = 34,  /* a = nr ; in = Daten */
    WGW_SER_LEITUNGEN = 35,  /* a = nr, b = 0x100 | (RTS << 1) | DTR setzt Ausgaenge (b = 0: nur lesen) ; Rueckgabe Bits: 1 CTS, 2 DSR, 4 RI, 8 DCD */
    WGW_BT_LISTE = 40,       /* Bluetooth: gefundene LE-Geraete "adr|typ|name|rssi" ; a = 1: Suche starten, 2: Suche stoppen */
    WGW_BT_VERBINDEN = 41,   /* in = Adresse "AA:BB:..", b = Adresstyp ; aufrufen bis Rueckgabe 1 = verbunden, 0 = laeuft, -1 = gescheitert */
    WGW_BT_TRENNEN = 42,
    WGW_BT_ATT = 43          /* a = 0: senden (in = ATT-Anfrage), 1: Antwort holen (out), 2: Benachrichtigung holen (out) ; Rueckgabe Bytes, 0 = nichts, -1 = Fehler */
};

int  wgw_aufruf(int op, int a, int b, const uint8_t* in, uint32_t in_len, uint8_t* out, uint32_t out_max);
int  wgw_bt_att_rx(uint16_t handle, const uint8_t* d, uint16_t n);   /* 1 = ATT-Paket gehoert einer Web-Bluetooth-Verbindung */
int  wgw_hid_belegt(uint8_t usb_adresse);   /* 1 = eine Web-Seite benutzt dieses USB-HID-Geraet (usb_hid_poll lässt es aus) */
void wgw_tick(void);                         /* Hauptschleife: Seriell-Empfang puffern */

#endif
