/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef ETH_H
#define ETH_H

#include <stdint.h>
#include "netdev.h"

/*
 * Ethernet + ARP (Phase 8b, Plan-Abschnitt 12)
 *
 * Ethernet selbst ist nur ein 14-Byte-Header vor jedem IP-Paket —
 * Ziel-MAC, Quell-MAC, EtherType. Die eigentliche Arbeit hier ist
 * ARP: bevor irgendein IP-Paket rausgehen kann, muss die MAC-Adresse
 * des naechsten Sprungs (Ziel im gleichen Subnetz, sonst Gateway)
 * bekannt sein.
 */

#define ETH_TYPE_ARP  0x0806
#define ETH_TYPE_IPV4 0x0800
#define ETH_TYPE_IPV6 0x86DD

#define ETH_HEADER_LEN 14
#define ETH_ADDR_LEN   6

struct eth_header {
    uint8_t  ziel_mac[6];
    uint8_t  quell_mac[6];
    uint16_t ethertype;   /* Netzwerk-Byte-Reihenfolge (big endian) */
} __attribute__((packed));

void eth_init(void);

/* Von netdev_empfangen() fuer jeden ankommenden Rahmen aufgerufen. */
void eth_empfangen(struct netdev* dev, const uint8_t* data, uint16_t len);

/* IP-Nutzlast in einen Ethernet-Rahmen verpacken und senden. Die
 * Ziel-MAC wird intern per ARP aufgeloest (blockierend, mit Timeout —
 * siehe eth.c). Rueckgabe: 1 = gesendet, 0 = Fehler (z.B. ARP-Aufloesung
 * fehlgeschlagen, kein netdev vorhanden). */
int eth_senden(struct netdev* dev, const uint8_t ziel_ip[4], uint16_t ethertype,
               const void* nutzlast, uint16_t nutzlast_len);

/* ARP-Anfrage fuer eine IP-Adresse verschicken und auf Antwort warten
 * (Polling ueber netdev_poll_alle(), Timeout siehe eth.c). Schreibt
 * bei Erfolg die MAC nach ziel_mac_out und gibt 1 zurueck. Bei
 * bereits vorhandenem, nicht abgelaufenem Tabelleneintrag sofort
 * ohne Netzwerkzugriff. */
/* Rahmen mit bekannter Ziel-MAC senden (IPv6: Nachbarerkennung loest die MAC selbst auf). 1 = gesendet. */
int eth_senden_mac(struct netdev* dev, const uint8_t ziel_mac[6], uint16_t ethertype, const void* nutzlast, uint16_t nutzlast_len);

int arp_aufloesen(struct netdev* dev, const uint8_t ip[4], uint8_t ziel_mac_out[6]);

/* Kartenneustart (Wartung; wird immer in "Details >>" gemeldet, hoechstens alle 30 s je Karte). */
#define ETH_NEUSTART_GESPERRT     0    /* erst kuerzlich neu gestartet */
#define ETH_NEUSTART_KEIN_TREIBER (-1) /* der Treiber bietet keinen Neustart an */
#define ETH_NEUSTART_KEIN_LINK    (-2) /* die Karte meldet keinen Link */
int eth_karte_neu_starten(struct netdev* dev);   /* 1 = neu gestartet, sonst ETH_NEUSTART_* */

/* Adresspruefung vor der Benutzung einer IP (siehe eth.c). */
#define ARP_PRUEFUNG_KEINE_ANTWORT  0
#define ARP_PRUEFUNG_BELEGT         1
#define ARP_PRUEFUNG_KEIN_SENDEN  (-1)
#define ARP_PRUEFUNG_ABBRUCH      (-2)
int  arp_adresse_pruefen(struct netdev* dev, const uint8_t ip[4], uint8_t beleger_mac[6], void (*warte)(void));
void arp_ankuendigen(struct netdev* dev, const uint8_t ip[4]);

/* Eigene IP-Adresse fuers ARP-Antworten (0.0.0.0 = noch nicht
 * konfiguriert, ARP antwortet dann auf keine Anfrage). Wird von
 * ip.c beim Setzen der Konfiguration aufgerufen. */
void eth_set_eigene_ip(const uint8_t ip[4]);

#endif /* ETH_H */
