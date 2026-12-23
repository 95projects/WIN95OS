/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef WEBRTC_H
#define WEBRTC_H

#include <stdint.h>

/*
 * Unterbau fuer WebRTC-Datenkanaele (und WebTransport-Hilfen): UDP-Sockets ueber den vorhandenen UDP-Stapel und DTLS 1.2 ueber mbedTLS.
 * ICE (STUN), SDP, SCTP und die Datenkanal-Verwaltung laufen im JS (qjs_prelude.js). Ein einziger Einstieg wrtc_aufruf(); Operationen >= 50
 * (D.geraet mit op >= 50 wird hierher durchgereicht).
 */
enum {
    WRT_LOKALE_IP = 50,     /* out = "a.b.c.d" ; Rueckgabe Laenge, 0 = keine Adresse */
    WRT_UDP_OEFFNEN = 51,   /* Rueckgabe Slot (0..3) oder -1 ; out = lokaler Port als 2 Byte (hoch, tief) */
    WRT_UDP_SENDEN = 52,    /* a = Slot, b = Zielport ; in = 4 Byte IPv4 + Daten ; Rueckgabe 1 = ok */
    WRT_UDP_EMPFANGEN = 53, /* a = Slot ; out = 4 Byte IPv4 + 2 Byte Port (hoch, tief) + Daten ; Rueckgabe Gesamtlaenge, 0 = nichts */
    WRT_UDP_SCHLIESSEN = 54,
    WRT_DNS = 55,           /* in = Hostname ; out = 4 Byte IPv4 ; Rueckgabe 4 / 0 (blockiert bis zur Antwort oder Zeitablauf) */
    WRT_DTLS_NEU = 60,      /* a = Slot (frei waehlbar 0..3), Zertifikat erzeugen ; out = SHA-256 des eigenen Zertifikats (32 Byte) ; Rueckgabe 32 / negativ */
    WRT_DTLS_EIN = 61,      /* a = Slot ; in = Datagramm */
    WRT_DTLS_SCHRITT = 62,  /* a = Slot ; Rueckgabe 0 = Handshake laeuft, 1 = steht, -1 = Fehler/geschlossen */
    WRT_DTLS_AUS = 63,      /* a = Slot ; naechstes zu sendendes Datagramm (out) ; Rueckgabe Laenge, 0 = keins */
    WRT_DTLS_SCHREIBEN = 64,/* a = Slot ; in = Daten ; Rueckgabe 1 = ok */
    WRT_DTLS_LESEN = 65,    /* a = Slot ; out = empfangene Anwendungsdaten (ein Datensatz) ; Rueckgabe Laenge, 0 = nichts */
    WRT_DTLS_PEER = 66,     /* a = Slot ; out = SHA-256 des Zertifikats der Gegenstelle (32 Byte) ; Rueckgabe 32 / 0 */
    WRT_DTLS_START = 68,    /* a = Slot, b = Rolle (0 Client, 1 Server): Sitzung aufbauen, Handshake beginnt beim naechsten Schritt */
    WRT_DTLS_ENDE = 67      /* a = Slot */
};

int wrtc_aufruf(int op, int a, int b, const uint8_t* in, uint32_t in_len, uint8_t* out, uint32_t out_max);

#endif
