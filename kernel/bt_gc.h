/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef BT_GC_H
#define BT_GC_H

#include <stdint.h>

/*
 * Allgemeiner GATT-Client (Dez 2026), neben dem HID-Pfad in bt_gatt.c (der unveraendert bleibt).
 * Eine Sitzung gehoert zu einer LE-Verbindung. bt_gc_start() tauscht die MTU aus und liest alle Dienste, Merkmale und
 * Benachrichtigungs-Deskriptoren (CCCD) in eine Tabelle. Danach: Merkmal per 128-Bit-UUID suchen, lesen, schreiben
 * (mit und ohne Antwort), Benachrichtigungen/Anzeigen abonnieren und abholen. Alles nicht blockierend: eine Operation
 * wird gestartet, ihr Ergebnis fragt man mit bt_gc_ergebnis() ab (die Hauptschleife treibt die Sitzung). Es laeuft
 * hoechstens eine Anfrage je Sitzung (ATT erlaubt nur eine offene Anfrage).
 * UUIDs: immer 16 Byte in ATT-Reihenfolge (little-endian). 16-Bit-UUIDs werden mit der Bluetooth-Basis-UUID erweitert
 * (bt_gc_uuid16()).
 */
#define BT_GC_DIENSTE  8
#define BT_GC_MERKMALE 24

enum { BT_GC_AUS = 0, BT_GC_LAEUFT = 1, BT_GC_BEREIT = 2, BT_GC_FEHLER = -1 };
enum { BT_GC_EIG_LESEN = 0x02, BT_GC_EIG_OHNE_ANTWORT = 0x04, BT_GC_EIG_SCHREIBEN = 0x08, BT_GC_EIG_BENACHRICHTIGEN = 0x10, BT_GC_EIG_ANZEIGEN = 0x20 };

struct bt_gc_merkmal {
    uint8_t  uuid[16];
    uint16_t wert_h;        /* Handle des Werts */
    uint16_t cccd_h;        /* Handle des CCCD, 0 = keiner */
    uint8_t  eig;           /* Eigenschaften (BT_GC_EIG_*) */
};

void bt_gc_uuid16(uint16_t u, uint8_t* uuid128);
int  bt_gc_start(uint16_t handle);                 /* 0 = Sitzung angelegt, Entdeckung laeuft */
void bt_gc_ende(uint16_t handle);
int  bt_gc_zustand(uint16_t handle);               /* BT_GC_* */
const char* bt_gc_fehlertext(uint16_t handle);     /* "" ohne Fehler */
uint16_t bt_gc_mtu(uint16_t handle);               /* 23 bis 185 */
int  bt_gc_dienst_da(uint16_t handle, const uint8_t* uuid128);
int  bt_gc_merkmal_suchen(uint16_t handle, const uint8_t* dienst128, const uint8_t* merkmal128, struct bt_gc_merkmal* aus);   /* 1 gefunden */
int  bt_gc_dienste_anzahl(uint16_t handle);
int  bt_gc_merkmale_anzahl(uint16_t handle);

int  bt_gc_lesen(uint16_t handle, uint16_t wert_h);                                     /* 0 = gestartet */
int  bt_gc_schreiben(uint16_t handle, uint16_t wert_h, const void* daten, int n, int mit_antwort);   /* ohne Antwort: sofort gesendet; mit: gestartet; 0 = ok */
int  bt_gc_abonnieren(uint16_t handle, const struct bt_gc_merkmal* m, int anzeige);   /* schreibt den CCCD; 0 = gestartet */
/* Ergebnis der gestarteten Anfrage: 0 = laeuft, 1 = fertig (Antwortdaten in puf, n = Laenge), -1 = Fehler (att_fehler: ATT-Fehlercode oder 0 bei Zeitablauf) */
int  bt_gc_ergebnis(uint16_t handle, void* puf, int max, int* n, int* att_fehler);
/* Benachrichtigung/Anzeige abholen: Laenge (>= 0) und Handle des Werts, -1 = keine */
int  bt_gc_benachrichtigung(uint16_t handle, uint16_t* wert_h, void* puf, int max);

/* Haken fuer bt_gatt.c */
int  bt_gc_att_rx(uint16_t handle, const uint8_t* d, uint16_t n);   /* 1 = gehoert zu einer Sitzung */
void bt_gc_weg(uint16_t handle);
void bt_gc_tick(void);

#endif
