/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef H3_H
#define H3_H

#include <stdint.h>
#include "netdev.h"

/*
 * HTTP/3 (RFC 9114) mit QPACK (RFC 9204) ueber QUIC (quic.c). Gleiche Schnittstelle wie h2.c: http.c baut die Anfrage als
 * HTTP/1.1-Text, h3_strom_anfrage() wandelt sie in HEADERS/DATA um, h3_lesen() liefert die Antwort als HTTP/1.1-artigen Strom.
 * Die Nummern gehen ueber h2.c (Verbindung 100 + i, Strom 1000 + i), damit http.c/netstrom.c unveraendert damit arbeiten.
 *
 * Alt-Svc (RFC 7838): aus "Alt-Svc: h3=\":443\"; ma=86400" einer HTTP/1.1- oder HTTP/2-Antwort wird gemerkt, dass dieser Ursprung
 * HTTP/3 spricht; die naechste Verbindung dorthin versucht QUIC. Scheitert der Aufbau (UDP gesperrt, Zertifikatsfehler ...),
 * wird 5 Minuten lang nur TCP versucht; bei Zertifikatsproblemen sieht der Nutzer danach die gewohnte Meldung der TCP-Verbindung.
 * QPACK: dynamische Tabelle abgeschaltet (Kapazitaet 0), nur statische Tabelle und Literale; Huffman beim Entpacken.
 * Nicht umgesetzt: Server-Push, WebTransport, Datagramme, Priorisierung (RFC 9218), dynamische QPACK-Tabelle.
 */

#define H3_V_MAX 4
#define H3_STROEME_JE_VERB 8

void h3_alt_lernen(const char* host, uint16_t port, const char* wert, int len);     /* Wert der Alt-Svc-Kopfzeile */
int  h3_alt_bekannt(const char* host, uint16_t port, uint16_t* alt_port);           /* 1 = HTTP/3 versuchen */
int  h3_verbindung_finden(struct netdev* dev, const char* host, uint16_t port);     /* offene Verbindung mit Platz, sonst -1 */
int  h3_verbindung_neu(struct netdev* dev, const uint8_t ip[4], const char* host, uint16_t port);   /* QUIC aufbauen; -1 = nicht moeglich (Alt-Svc-Eintrag wird gesperrt) */
int  h3_strom_anfrage(int v, const char* anfrage_text, int len, const void* body, uint32_t body_len);
int  h3_lesen(int s, void* puf, uint16_t max);
void h3_strom_fertig(int s);
void h3_alle_schliessen(void);
void h3_aufraeumen(void);
int  h3_statistik(int* verbindungen, int* stroeme, int* gesamt);

#endif
