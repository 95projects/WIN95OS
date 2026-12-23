/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef NETORDER_H
#define NETORDER_H

#include <stdint.h>

/*
 * Netzwerk-Byte-Reihenfolge ist big-endian, x86 ist little-endian —
 * jedes Mehrbyte-Feld in Ethernet/ARP/IP/TCP/UDP-Headern muss beim
 * Schreiben und Lesen getauscht werden. Win95OS laeuft ausschliesslich
 * auf x86-64, deshalb hier bewusst kein Erkennungscode fuer die eigene
 * Byte-Reihenfolge — waere totes Gewicht.
 */

static inline uint16_t htons(uint16_t v) {
    return (uint16_t)((v << 8) | (v >> 8));
}
static inline uint16_t ntohs(uint16_t v) {
    return htons(v);
}
static inline uint32_t htonl(uint32_t v) {
    return ((v & 0x000000FFu) << 24) |
           ((v & 0x0000FF00u) << 8)  |
           ((v & 0x00FF0000u) >> 8)  |
           ((v & 0xFF000000u) >> 24);
}
static inline uint32_t ntohl(uint32_t v) {
    return htonl(v);
}

#endif /* NETORDER_H */
