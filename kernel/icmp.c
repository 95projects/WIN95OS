/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "icmp.h"
#include "ip.h"
#include "netdev.h"
#include "netorder.h"
#include "string.h"
#include "serial.h"
#include "timer.h"

#define ICMP_TYPE_ECHO_REPLY   0
#define ICMP_TYPE_ECHO_REQUEST 8

struct icmp_header {
    uint8_t  typ;
    uint8_t  code;
    uint16_t pruefsumme;
    uint16_t kennung;      /* "identifier" — pro Ping-Lauf konstant */
    uint16_t sequenz;
} __attribute__((packed));

#define ICMP_PING_DATENLEN 32   /* wie klassisches ping unter Windows/Linux */

static uint16_t g_naechste_kennung = 1;

/* Antwort auf eine laufende eigene Anfrage (icmp_ping) — Polling-
 * Zustand, da wir keine Callbacks/Sockets haben. */
static volatile int     g_warte_auf_antwort = 0;
static uint16_t         g_erwartete_kennung = 0;
static uint16_t         g_erwartete_sequenz = 0;
static volatile int     g_antwort_da = 0;

void icmp_init(void) {
    g_warte_auf_antwort = 0;
    g_antwort_da = 0;
}

void icmp_empfangen(struct netdev* dev, const uint8_t quell_ip[4],
                     const uint8_t* data, uint16_t len) {
    if (len < sizeof(struct icmp_header)) return;
    const struct icmp_header* hdr = (const struct icmp_header*)data;

    if (hdr->typ == ICMP_TYPE_ECHO_REQUEST) {
        /* Ping-Antwort: gleiche Nutzlast, Typ auf Reply umschreiben,
         * Pruefsumme neu berechnen — Rest 1:1 zurueckspiegeln. */
        uint8_t antwort[IP_MAX_NUTZLAST];
        if (len > sizeof(antwort)) return;
        memcpy(antwort, data, len);

        struct icmp_header* ahdr = (struct icmp_header*)antwort;
        ahdr->typ = ICMP_TYPE_ECHO_REPLY;
        ahdr->pruefsumme = 0;
        ahdr->pruefsumme = htons(ip_pruefsumme(antwort, len));

        ip_senden(dev, quell_ip, IP_PROTO_ICMP, antwort, len);
        return;
    }

    if (hdr->typ == ICMP_TYPE_ECHO_REPLY) {
        if (!g_warte_auf_antwort) return;
        if (ntohs(hdr->kennung) == g_erwartete_kennung && ntohs(hdr->sequenz) == g_erwartete_sequenz) {
            g_antwort_da = 1;
        }
        return;
    }
    /* Andere ICMP-Typen (Destination Unreachable, Time Exceeded, ...)
     * bewusst nicht ausgewertet — ausserhalb des Plan-Umfangs fuer 8b. */
}

int icmp_ping(struct netdev* dev, const uint8_t ziel_ip[4], uint64_t timeout_ticks,
              uint64_t* rtt_ticks_out) {
    if (!dev) return 0;

    uint8_t paket[sizeof(struct icmp_header) + ICMP_PING_DATENLEN];
    struct icmp_header* hdr = (struct icmp_header*)paket;
    hdr->typ = ICMP_TYPE_ECHO_REQUEST;
    hdr->code = 0;
    hdr->kennung = htons(g_naechste_kennung);
    hdr->sequenz = htons(1);
    /* Nutzlast mit einem einfachen, wiedererkennbaren Muster fuellen
     * (wie klassische Ping-Implementierungen — reiner Fuellwert, keine
     * funktionale Bedeutung). */
    for (int i = 0; i < ICMP_PING_DATENLEN; i++) paket[sizeof(struct icmp_header) + i] = (uint8_t)(0x61 + (i % 23));
    hdr->pruefsumme = 0;
    hdr->pruefsumme = htons(ip_pruefsumme(paket, sizeof(paket)));

    g_erwartete_kennung = g_naechste_kennung;
    g_erwartete_sequenz = 1;
    g_naechste_kennung++;
    g_antwort_da = 0;
    g_warte_auf_antwort = 1;

    if (!ip_senden(dev, ziel_ip, IP_PROTO_ICMP, paket, sizeof(paket))) {
        g_warte_auf_antwort = 0;
        return 0;
    }

    uint64_t start = timer_get_ticks();
    while (timer_get_ticks() - start < timeout_ticks) {
        netdev_poll_alle();
        timer_lebenszeichen();   /* wir warten legitim, kein echter Haenger -- siehe Notbremse in timer.h */
        if (g_antwort_da) {
            g_warte_auf_antwort = 0;
            if (rtt_ticks_out) *rtt_ticks_out = timer_get_ticks() - start;
            return 1;
        }
    }
    g_warte_auf_antwort = 0;
    return 0;
}
