/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef DNS_H
#define DNS_H

#include <stdint.h>
#include "netdev.h"

/*
 * DNS (Phase 8b, Plan-Abschnitt 12) — "nur der Client-Teil, nur
 * A-Records (IPv4). Anfrage bauen, Antwort zerlegen, kleiner
 * Zwischenspeicher."
 *
 * Nutzt den DNS-Server aus der IP-Konfiguration (ip_konfig_get()->dns,
 * siehe Netzwerk-Systemsteuerung-Applet/'ipconfig'). Blockierendes
 * Modell wie arp_aufloesen()/icmp_ping(): sendet die Anfrage, pollt
 * bis zur Antwort oder zum Timeout, kein Callback nach aussen.
 */

void dns_init(void);

/* Hostname (z.B. "example.com") in eine IPv4-Adresse aufloesen.
 * Prueft zuerst den Cache (siehe dns.c), fragt sonst den konfigurierten
 * DNS-Server per UDP/Port 53. Gibt 1 bei Erfolg zurueck (ip_out
 * gefuellt), 0 bei Timeout, NXDOMAIN oder fehlender DNS-Konfiguration. */
int dns_aufloesen(struct netdev* dev, const char* hostname, uint8_t ip_out[4]);

/* IPv6 (Etappe 8b): AAAA-Anfrage ueber den (IPv4-)DNS-Server. 1 = Adresse in ip_out; 0 = keine (Ergebnis, auch "keine", wird 5 Minuten gemerkt). */
int dns_aufloesen6(struct netdev* dev, const char* hostname, uint8_t ip_out[16]);

/* Zieladresse waehlen: IPv6-Literal -> 6, IPv4-Literal -> 4, sonst per DNS. Gibt es eine AAAA-Adresse und ist IPv6 verfuegbar
 * (Router-Advertisement), wird 6 geliefert (hat4 = 1, wenn zusaetzlich eine IPv4-Adresse da ist: Rueckfall bei Fehlschlag),
 * sonst 4. 0 = nicht aufloesbar. */
int dns_ziel_aufloesen(struct netdev* dev, const char* host, uint8_t ip4[4], uint8_t ip6[16], int* hat4);

#endif /* DNS_H */
