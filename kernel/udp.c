/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "udp.h"
#include "ip.h"
#include "netorder.h"
#include "string.h"
#include "serial.h"

struct udp_header {
    uint16_t quell_port;
    uint16_t ziel_port;
    uint16_t laenge;      /* Header + Daten, in Byte */
    uint16_t pruefsumme;
} __attribute__((packed));

/* Pseudo-Header nur zur Pruefsummenberechnung (RFC 768) — wird nie
 * so auf den Draht gelegt, existiert nur im Speicher fuer die
 * Internet-Pruefsumme ueber IP-Adressen + Protokoll + UDP-Laenge. */
struct udp_pseudo_header {
    uint8_t  quell_ip[4];
    uint8_t  ziel_ip[4];
    uint8_t  null;
    uint8_t  protokoll;
    uint16_t udp_laenge;
} __attribute__((packed));

struct udp_handler_eintrag {
    uint16_t port;
    udp_handler_fn handler;
    int belegt;
};

static struct udp_handler_eintrag g_handler[UDP_MAX_HANDLER];

void udp_init(void) {
    memset(g_handler, 0, sizeof(g_handler));
}

int udp_port_registrieren(uint16_t lokaler_port, udp_handler_fn handler) {
    for (int i = 0; i < UDP_MAX_HANDLER; i++) {
        if (g_handler[i].belegt && g_handler[i].port == lokaler_port) {
            g_handler[i].handler = handler;   /* vorhandenen Eintrag ueberschreiben */
            return 1;
        }
    }
    for (int i = 0; i < UDP_MAX_HANDLER; i++) {
        if (!g_handler[i].belegt) {
            g_handler[i].port = lokaler_port;
            g_handler[i].handler = handler;
            g_handler[i].belegt = 1;
            return 1;
        }
    }
    serial_debug_print("[udp] Maximale Handlerzahl erreicht, Registrierung abgelehnt.\n");
    return 0;
}

void udp_port_freigeben(uint16_t lokaler_port) {
    for (int i = 0; i < UDP_MAX_HANDLER; i++) {
        if (g_handler[i].belegt && g_handler[i].port == lokaler_port) {
            g_handler[i].belegt = 0;
            return;
        }
    }
}

/* Zweiteilige Internet-Pruefsumme (Pseudo-Header + eigentliches
 * Paket) — ip_pruefsumme() nimmt nur einen zusammenhaengenden Block,
 * deshalb wird hier "von Hand" ueber zwei Bloecke aufsummiert statt
 * sie erst in einen gemeinsamen Puffer zu kopieren (spart eine
 * Kopie, exakt dasselbe Ergebnis wie RFC 1071's Kombinationsregel:
 * Teilsummen addieren, erst am Ende falten). */
static uint16_t udp_pruefsumme_mit_pseudo(const struct udp_pseudo_header* pseudo,
                                          const void* udp_paket, uint32_t udp_len) {
    uint32_t summe = 0;

    /* ip_pruefsumme() liefert bereits das fertig gefaltete Einerkomplement
     * (~summe) — fuer die Kombination zweier Bloecke wird die
     * UNGEFALTETE 32-Bit-Zwischensumme gebraucht. Deshalb hier die
     * Faltung selbst nachgebaut statt ip_pruefsumme() zweimal
     * aufzurufen und deren Endergebnisse (fälschlich) zu addieren. */
    const uint8_t* p1 = (const uint8_t*)pseudo;
    uint32_t len1 = sizeof(*pseudo);
    while (len1 > 1) { summe += (uint16_t)((p1[0] << 8) | p1[1]); p1 += 2; len1 -= 2; }
    if (len1 == 1) summe += (uint16_t)(p1[0] << 8);

    const uint8_t* p2 = (const uint8_t*)udp_paket;
    uint32_t len2 = udp_len;
    while (len2 > 1) { summe += (uint16_t)((p2[0] << 8) | p2[1]); p2 += 2; len2 -= 2; }
    if (len2 == 1) summe += (uint16_t)(p2[0] << 8);

    while (summe >> 16) summe = (summe & 0xFFFF) + (summe >> 16);
    return (uint16_t)~summe;
}

int udp_senden(struct netdev* dev, const uint8_t ziel_ip[4], uint16_t ziel_port,
               uint16_t quell_port, const void* daten, uint16_t len) {
    if (!dev) return 0;
    if ((uint32_t)sizeof(struct udp_header) + len > IP_MAX_NUTZLAST) {
        serial_debug_print("[udp] Nutzlast zu gross, verworfen.\n");
        return 0;
    }

    uint8_t puffer[sizeof(struct udp_header) + 1500];   /* IP_MAX_NUTZLAST als Obergrenze, siehe Pruefung oben */
    struct udp_header* hdr = (struct udp_header*)puffer;
    hdr->quell_port = htons(quell_port);
    hdr->ziel_port = htons(ziel_port);
    hdr->laenge = htons((uint16_t)(sizeof(struct udp_header) + len));
    hdr->pruefsumme = 0;
    memcpy(puffer + sizeof(struct udp_header), daten, len);

    const struct ip_konfig* konfig = ip_konfig_get();
    struct udp_pseudo_header pseudo;
    for (int i = 0; i < 4; i++) pseudo.quell_ip[i] = konfig->ip[i];
    for (int i = 0; i < 4; i++) pseudo.ziel_ip[i] = ziel_ip[i];
    pseudo.null = 0;
    pseudo.protokoll = IP_PROTO_UDP;
    pseudo.udp_laenge = htons((uint16_t)(sizeof(struct udp_header) + len));

    uint16_t summe = udp_pruefsumme_mit_pseudo(&pseudo, puffer, sizeof(struct udp_header) + len);
    /* RFC 768: eine berechnete Pruefsumme von exakt 0x0000 wird als
     * 0xFFFF gesendet (0x0000 im Feld bedeutet "keine Pruefsumme
     * berechnet", nicht "Summe ist zufaellig 0"). */
    hdr->pruefsumme = htons(summe == 0 ? 0xFFFF : summe);

    return ip_senden(dev, ziel_ip, IP_PROTO_UDP, puffer, (uint16_t)(sizeof(struct udp_header) + len));
}

void udp_empfangen(struct netdev* dev, const uint8_t quell_ip[4], const uint8_t ziel_ip[4],
                    const uint8_t* data, uint16_t len) {
    (void)dev;
    if (len < sizeof(struct udp_header)) return;
    const struct udp_header* hdr = (const struct udp_header*)data;

    uint16_t udp_len = ntohs(hdr->laenge);
    if (udp_len < sizeof(struct udp_header) || udp_len > len) return;

    /* Pruefsumme optional bei UDP (0x0000 im Feld = nicht berechnet,
     * RFC 768) — nur validieren, wenn der Absender ueberhaupt eine
     * mitgeschickt hat. */
    if (hdr->pruefsumme != 0) {
        /* Pseudo-Header mit der Zieladresse des PAKETS, nicht mit unserer eigenen IP. Frueher stand hier konfig->ip: bei einem Broadcast
         * (DHCP-Antwort an 255.255.255.255) mit gesetzter Pruefsumme passte das nur, solange wir noch 0.0.0.0 hatten (255.255.255.255 und
         * 0.0.0.0 ergeben im Einerkomplement dieselbe Summe). Mit schon konfigurierter IP -- "ipconfig dhcp" nach fester Adresse, DHCP-
         * Verlaengerung -- wurde jede Antwort als "Pruefsumme ungueltig" verworfen (im QEMU-Test gefunden). */
        struct udp_pseudo_header pseudo;
        for (int i = 0; i < 4; i++) pseudo.quell_ip[i] = quell_ip[i];
        for (int i = 0; i < 4; i++) pseudo.ziel_ip[i] = ziel_ip[i];
        pseudo.null = 0;
        pseudo.protokoll = IP_PROTO_UDP;
        pseudo.udp_laenge = hdr->laenge;

        uint16_t erwartet = udp_pruefsumme_mit_pseudo(&pseudo, data, udp_len);
        /* Bei einer eingehenden Pruefsumme von 0xFFFF (gesendete
         * Darstellung von "Ergebnis war 0") muss die Neuberechnung
         * ebenfalls 0 ergeben — die Faltung liefert dafuer 0xFFFF,
         * nicht 0x0000 (Einerkomplement kennt +0 und -0 als
         * unterschiedliche Bitmuster). */
        if (erwartet != 0 && erwartet != 0xFFFF) {
            serial_debug_print("[udp] Pruefsumme ungueltig, Paket verworfen.\n");
            return;
        }
    }

    uint16_t quell_port = ntohs(hdr->quell_port);
    uint16_t ziel_port = ntohs(hdr->ziel_port);
    const uint8_t* nutzlast = data + sizeof(struct udp_header);
    uint16_t nutzlast_len = (uint16_t)(udp_len - sizeof(struct udp_header));

    for (int i = 0; i < UDP_MAX_HANDLER; i++) {
        if (g_handler[i].belegt && g_handler[i].port == ziel_port) {
            g_handler[i].handler(quell_ip, quell_port, nutzlast, nutzlast_len);
            return;
        }
    }
    /* Kein Handler fuer diesen Port registriert — stilles Verwerfen,
     * kein ICMP Port Unreachable (Plan-Umfang deckt das nicht ab). */
}
