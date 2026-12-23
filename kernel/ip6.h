/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef IP6_H
#define IP6_H

#include <stdint.h>
#include "netdev.h"

/*
 * IPv6 (Etappe 8b): Header senden/empfangen, ICMPv6 (Echo, Nachbarerkennung NS/NA, Router-Advertisement), SLAAC (Adresse aus dem
 * Praefix des Routers + EUI-64 der MAC), Nachbar-Zwischenspeicher. TCP laeuft ueber tcp_verbinden6(); DNS-Namen werden weiter
 * ueber den IPv4-Resolver aufgeloest (AAAA-Anfrage, dns_aufloesen6()).
 *
 * Vereinfachungen (siehe BROWSER_STATUS.md): keine Erweiterungsheader (ausser Hop-by-Hop wird ein Paket mit Erweiterungsheadern
 * verworfen), keine Fragmentierung (weder senden noch zusammensetzen), kein DHCPv6, keine Adresspruefung (DAD), keine
 * Datenschutzadressen (RFC 4941), kein UDP ueber IPv6, kein Servermodus (nur ausgehende Verbindungen), Pfad-MTU fest 1500.
 */

#define IP6_PROTO_TCP    6
#define IP6_PROTO_ICMPV6 58
#ifndef ETH_TYPE_IPV6
#define ETH_TYPE_IPV6    0x86DD
#endif
#define IP6_MAX_NUTZLAST (1500 - 40)

void ip6_init(void);

/* Von eth_empfangen() fuer jeden IPv6-Rahmen. */
void ip6_empfangen(struct netdev* dev, const uint8_t* data, uint16_t len, const uint8_t quell_mac[6]);

/* Nutzlast senden (Quelladresse und naechster Sprung werden gewaehlt). 1 = gesendet, 0 = Fehler (keine Adresse/Router, Nachbar unbekannt). */
int ip6_senden(struct netdev* dev, const uint8_t ziel[16], uint8_t proto, const void* nutzlast, uint16_t laenge);

/* Eigene Adressen: nach einem Router-Advertisement gibt es eine globale/ULA-Adresse. ip6_bereit_machen() sendet bei Bedarf eine
 * Router-Solicitation und wartet kurz (hoechstens ~1,5 s; danach 30 s lang nicht erneut). 1 = globale Adresse + Router vorhanden. */
int  ip6_bereit_machen(struct netdev* dev);
int  ip6_bereit(void);
int  ip6_eigene_adresse(int global, uint8_t out[16]);   /* global=0: link-lokal; 1 = global/ULA; Rueckgabe 1 = vorhanden */
int  ip6_router(uint8_t out[16]);                        /* Adresse des Standardrouters, 1 = vorhanden */

/* Pruefsumme ueber IPv6-Pseudoheader + Daten (fuer TCP und ICMPv6). */
uint16_t ip6_pseudo_pruefsumme(const uint8_t quell[16], const uint8_t ziel[16], uint8_t proto, const void* daten, uint32_t laenge);
void ip6_quelladresse_waehlen(const uint8_t ziel[16], uint8_t out[16]);

/* Textform. ip6_aus_text akzeptiert "fec0::2", "::1", "2001:db8::1", voll ausgeschrieben, ohne Klammern und mit "::ffff:a.b.c.d" nicht. 1 = ok. */
int  ip6_aus_text(const char* text, uint8_t out[16]);
void ip6_zu_text(const uint8_t a[16], char* out, int max);   /* kuerzeste Schreibweise (RFC 5952) */
int  ip6_ist_linklokal(const uint8_t a[16]);

/* Ping (Echo-Anfrage), Rueckgabe: 1 = Antwort, 0 = keine */
int  ip6_ping(struct netdev* dev, const uint8_t ziel[16], uint32_t timeout_ticks);

#endif
