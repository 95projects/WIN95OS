/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef WEBTRANSPORT_H
#define WEBTRANSPORT_H

#include <stdint.h>

/*
 * WebTransport ueber HTTP/3 (draft-ietf-webtrans-http3): je Sitzung eine eigene QUIC-Verbindung (quic.c), erweitertes CONNECT mit :protocol webtransport,
 * bidirektionale/unidirektionale Strome (Praefix 0x41 / 0x54 + Sitzungs-ID) und Datagramme (RFC 9297, Viertel-Strom-ID). Operationen >= 80 (D.geraet).
 * Eine Sitzung je Verbindung (kein Poolen), hoechstens WT_SITZUNGEN gleichzeitig. Ohne dynamische QPACK-Tabelle, ohne Server-Settings-Auswertung,
 * ohne Flusskontroll-Capsules (WT_MAX_DATA ...), ohne Zertifikats-Hashes (serverCertificateHashes).
 */
enum {
    WT_NEU = 80,          /* a = Port ; in = "host\npfad" ; Rueckgabe Sitzung (0..) oder -1 (Aufbau gescheitert) ; out = ggf. IP (nicht benutzt) */
    WT_STAND = 81,        /* a = Sitzung ; Rueckgabe 0 wartet auf Antwort, 1 offen, 2 geschlossen/Fehler */
    WT_STROM_NEU = 82,    /* a = Sitzung, b = 1 bidi / 0 uni ; Rueckgabe Strom-Nr oder -1 */
    WT_SENDEN = 83,       /* a = Sitzung, b = Strom | (ende << 8) ; in = Daten ; Rueckgabe angenommene Bytes, -1 Fehler */
    WT_LESEN = 84,        /* a = Sitzung, b = Strom ; out = Daten ; Rueckgabe Bytes, 0 nichts, -1 Strom komplett gelesen, -2 zurueckgesetzt */
    WT_NEUER_STROM = 85,  /* a = Sitzung ; Rueckgabe Strom-Nr * 2 + (bidi ? 1 : 0), -1 = keiner */
    WT_DG_SENDEN = 86,    /* a = Sitzung ; in = Daten ; Rueckgabe 1 eingereiht, 0 voll, -1 nicht moeglich */
    WT_DG_LESEN = 87,     /* a = Sitzung ; out = Daten ; Rueckgabe Laenge (>= 1; leere Datagramme werden verworfen), 0 = keins */
    WT_SCHLIESSEN = 88,   /* a = Sitzung, b = Code ; in = Grund */
    WT_STROM_ABBRECHEN = 89, /* a = Sitzung, b = Strom | (Code << 8) */
    WT_STROM_FREI = 90,   /* a = Sitzung, b = Strom */
    WT_INFO = 91,         /* a = Sitzung ; Rueckgabe groesste Datagramm-Nutzlast */
    WT_SCHLUSS = 92       /* a = Sitzung ; out = 4 Byte Code (BE) + Grund (UTF-8) der Gegenseite ; Rueckgabe Laenge */
};

int wt_aufruf(int op, int a, int b, const uint8_t* in, uint32_t in_len, uint8_t* out, uint32_t out_max);

#endif
