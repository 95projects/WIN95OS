/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef QUIC_H
#define QUIC_H

#include <stdint.h>
#include "netdev.h"

/*
 * QUIC (RFC 9000/9002) als Client ueber IPv4-UDP, Unterbau fuer HTTP/3 (h3.c). TLS 1.3 siehe quic_tls.c.
 *
 * Umfang: Version 1, Initial/Handshake/1-RTT, CRYPTO- und STREAM-Rahmen mit Neuordnung, ACK-Ranges, Verlusterkennung
 * (Paketschwelle 3, Zeitschwelle 9/8 RTT, PTO) mit Neuuebertragung, NewReno-Stauvermeidung (Anfangsfenster 10 Pakete),
 * Flusskontrolle je Strom und je Verbindung, PATH_CHALLENGE-Antwort, CONNECTION_CLOSE.
 * Nicht umgesetzt: Retry, Versionsaushandlung, 0-RTT/Sitzungswiederaufnahme, Schluesselwechsel (Key Update), Verbindungsmigration,
 * Pfad-MTU-Erkennung (feste Datagrammgroesse 1200), IPv6, ECN, Pacing.
 *
 * Aufrufkonvention wie h2.c: E/A einer Verbindung geschieht unter ihrer Sperre; Lesen aus Stromspeichern braucht sie nicht.
 */

#define QUIC_V_MAX 4

int  quic_verbinden(struct netdev* dev, const uint8_t ip[4], uint16_t port, const char* host, uint32_t timeout_ticks);   /* Verbindungsnummer oder -1 (Handshake fertig) */
int  quic_fehler(void);                       /* Grund des letzten Fehlschlags (QTLS_FEHLER_*, 100 = Zeitueberschreitung, 101 = Retry/Version, 102 = Transportfehler) */
void quic_sperre_nehmen(int q);
int  quic_sperre_versuch(int q);
void quic_sperre_frei(int q);
void quic_pumpen(int q);                      /* Sperre gehalten: Pakete empfangen, Zeitgeber, senden */
int  quic_tot(int q);
void quic_schliessen(int q);                  /* CONNECTION_CLOSE senden und freigeben */
int  quic_belegt(int q);
int  quic_strom_oeffnen(int q, int uni);      /* Sperre gehalten; Stromplatz oder -1 */
uint64_t quic_strom_id(int q, int s);
int  quic_senden(int q, int s, const void* d, uint32_t n, int ende);   /* Sperre gehalten; angenommene Bytes (kann 0 sein), -1 Fehler */
int  quic_lesen(int q, int s, void* puf, uint32_t max, int* ende);     /* Bytes (0 = nichts da); *ende = 1 wenn der Strom komplett gelesen ist; -1 = Strom/Verbindung zurueckgesetzt */
void quic_strom_abbrechen(int q, int s, uint32_t code);                /* Sperre gehalten: STOP_SENDING + RESET_STREAM */
void quic_strom_freigeben(int q, int s);
int  quic_sende_frei(int q, int s);           /* freier Platz im Sendepuffer */
int  quic_senden_fertig(int q, int s);        /* 1 = alles (inkl. FIN) uebertragen und bestaetigt */
uint64_t quic_zuletzt(int q);
void quic_adresse(int q, uint8_t ip[4], uint16_t* port);
void quic_alle_schliessen(void);
struct netdev* quic_dev(int q);
int  quic_strom_max(void);                    /* Zahl der Stromplaetze */
int  quic_strom_art(int q, int s);            /* -1 unbenutzt, 0 Anfrage, 1 eigener Uni-Strom, 2 Uni-Strom des Servers, 3 Bidi-Strom des Servers */

int  quic_dg_max(int q);                       /* groesste sendbare Datagramm-Nutzlast (0 = nicht unterstuetzt) */
int  quic_dg_senden(int q, const void* d, uint32_t n);   /* Sperre gehalten: 1 eingereiht, 0 voll, -1 nicht moeglich */
int  quic_dg_empfangen(int q, void* puf, uint32_t max);  /* Laenge, -1 = nichts da */
#define QUIC_ART_SERVER_BIDI 3                /* quic_strom_art: vom Server geoeffneter Bidi-Strom (WebTransport) */

#endif
