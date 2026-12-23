/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "config.h"
#include "ip.h"
#include "eth.h"
#include "netorder.h"
#include "string.h"
#include "serial.h"
#include "icmp.h"
#include "udp.h"
#include "tcp.h"
#include "vfs.h"

static struct ip_konfig g_konfig;
static uint16_t g_naechste_id = 1;
static uint8_t g_dns2[4];
static int g_dns2_da = 0;   /* zweiter DNS-Server (nur DHCP, nicht in NETWORK.CFG: deren Format bleibt unveraendert) */

void ip_init(void) {
    memset(&g_konfig, 0, sizeof(g_konfig));
}

void ip_konfig_setzen(const uint8_t ip[4], const uint8_t netzmaske[4],
                       const uint8_t gateway[4], const uint8_t dns[4]) {
    for (int i = 0; i < 4; i++) g_konfig.ip[i] = ip[i];
    for (int i = 0; i < 4; i++) g_konfig.netzmaske[i] = netzmaske[i];
    for (int i = 0; i < 4; i++) g_konfig.gateway[i] = gateway[i];
    for (int i = 0; i < 4; i++) g_konfig.dns[i] = dns[i];
    g_konfig.konfiguriert = 1;
    g_dns2_da = 0;   /* eine neue Konfiguration bringt ihren zweiten DNS-Server selbst mit (ip_dns2_setzen) */
    eth_set_eigene_ip(ip);   /* ARP muss die eigene IP fuer Antworten kennen */

    serial_debug_print("[ip] Konfiguration gesetzt.\n");
}

void ip_dns2_setzen(const uint8_t dns2[4]) {
    g_dns2_da = 0;
    if (!dns2 || !(dns2[0] || dns2[1] || dns2[2] || dns2[3])) return;
    for (int i = 0; i < 4; i++) g_dns2[i] = dns2[i];
    g_dns2_da = 1;
}

const uint8_t* ip_dns2_get(void) {
    return g_dns2_da ? g_dns2 : 0;
}

const struct ip_konfig* ip_konfig_get(void) {
    return &g_konfig;
}

uint16_t ip_pruefsumme(const void* data, uint32_t len) {
    const uint8_t* bytes = (const uint8_t*)data;
    uint32_t summe = 0;
    while (len > 1) {
        uint16_t wort = (uint16_t)((bytes[0] << 8) | bytes[1]);
        summe += wort;
        bytes += 2;
        len -= 2;
    }
    if (len == 1) {
        summe += (uint16_t)(bytes[0] << 8);
    }
    while (summe >> 16) {
        summe = (summe & 0xFFFF) + (summe >> 16);
    }
    return (uint16_t)~summe;
}

int ip_aus_string(const char* text, uint8_t ip_out[4]) {
    uint8_t werte[4];
    int teil = 0;
    int wert = -1;   /* -1 = noch keine Ziffer in diesem Teil gesehen */

    for (const char* p = text; ; p++) {
        char c = *p;
        if (c >= '0' && c <= '9') {
            if (wert < 0) wert = 0;
            wert = wert * 10 + (c - '0');
            if (wert > 255) return 0;
        } else if (c == '.' || c == 0) {
            if (wert < 0) return 0;   /* z.B. "..", oder Text endet mit Punkt */
            if (teil >= 4) return 0;
            werte[teil++] = (uint8_t)wert;
            wert = -1;
            if (c == 0) break;
        } else {
            return 0;   /* ungueltiges Zeichen */
        }
    }
    if (teil != 4) return 0;

    for (int i = 0; i < 4; i++) ip_out[i] = werte[i];
    return 1;
}

void ip_zu_string(const uint8_t ip[4], char* puffer) {
    int pos = 0;
    for (int i = 0; i < 4; i++) {
        uint8_t v = ip[i];
        char t[3];
        int n = 0;
        if (v == 0) {
            t[n++] = '0';
        } else {
            while (v > 0) { t[n++] = (char)('0' + v % 10); v /= 10; }
        }
        for (int j = n - 1; j >= 0; j--) puffer[pos++] = t[j];
        if (i < 3) puffer[pos++] = '.';
    }
    puffer[pos] = 0;
}

static int im_eigenen_subnetz(const uint8_t ziel_ip[4]) {
    for (int i = 0; i < 4; i++) {
        if ((g_konfig.ip[i] & g_konfig.netzmaske[i]) != (ziel_ip[i] & g_konfig.netzmaske[i])) {
            return 0;
        }
    }
    return 1;
}

int ip_senden(struct netdev* dev, const uint8_t ziel_ip[4], uint8_t protokoll,
              const void* nutzlast, uint16_t nutzlast_len) {
    if (!dev) return 0;
    if (!g_konfig.konfiguriert) {
        serial_debug_print("[ip] Keine IP-Konfiguration, Senden abgebrochen.\n");
        return 0;
    }
    if (nutzlast_len > IP_MAX_NUTZLAST) {
        serial_debug_print("[ip] Nutzlast zu gross (keine Fragmentierung), verworfen.\n");
        return 0;
    }

    uint8_t puffer[IP_HEADER_LEN + IP_MAX_NUTZLAST];
    struct ip_header* hdr = (struct ip_header*)puffer;
    hdr->version_ihl = (4 << 4) | (IP_HEADER_LEN / 4);
    hdr->tos = 0;
    hdr->gesamtlaenge = htons((uint16_t)(IP_HEADER_LEN + nutzlast_len));
    hdr->id = htons(g_naechste_id++);
    hdr->flags_fragment = htons(0x4000);   /* Don't-Fragment-Bit gesetzt — wir fragmentieren nie */
    hdr->ttl = 64;
    hdr->protokoll = protokoll;
    hdr->pruefsumme = 0;
    for (int i = 0; i < 4; i++) hdr->quell_ip[i] = g_konfig.ip[i];
    for (int i = 0; i < 4; i++) hdr->ziel_ip[i] = ziel_ip[i];
    hdr->pruefsumme = htons(ip_pruefsumme(hdr, IP_HEADER_LEN));

    memcpy(puffer + IP_HEADER_LEN, nutzlast, nutzlast_len);

    /* Einfaches Routing (Plan-Vorgabe): Ziel im eigenen Subnetz? Dann
     * direkt per ARP aufloesen. Sonst geht der Ethernet-Rahmen an den
     * Gateway, aber der IP-Header behaelt immer die echte Endziel-IP —
     * genau wie bei echtem Routing (der naechste Sprung aendert nur
     * die MAC-Adresse, nie die IP-Zieladresse). */
    const uint8_t* naechster_sprung = im_eigenen_subnetz(ziel_ip) ? ziel_ip : g_konfig.gateway;

    return eth_senden(dev, naechster_sprung, ETH_TYPE_IPV4, puffer, IP_HEADER_LEN + nutzlast_len);
}

void ip_empfangen(struct netdev* dev, const uint8_t* data, uint16_t len) {
    if (len < IP_HEADER_LEN) return;
    const struct ip_header* hdr = (const struct ip_header*)data;

    uint8_t version = hdr->version_ihl >> 4;
    if (version != 4) return;

    uint8_t ihl_worte = hdr->version_ihl & 0x0F;
    uint16_t header_len = (uint16_t)(ihl_worte * 4);
    if (header_len < IP_HEADER_LEN || header_len > len) return;

    uint16_t gesamtlaenge = ntohs(hdr->gesamtlaenge);
    if (gesamtlaenge > len) return;   /* abgeschnittener Rahmen, nicht vertrauenswuerdig */

    /* Fragmentierung: weder MF-Bit noch ein Fragment-Offset != 0
     * werden unterstuetzt — beides bewusst laut Plan verworfen statt
     * (falsch) einzeln verarbeitet. */
    uint16_t flags_fragment = ntohs(hdr->flags_fragment);
    uint16_t fragment_offset = flags_fragment & 0x1FFF;
    int mf_gesetzt = (flags_fragment & 0x2000) != 0;
    if (fragment_offset != 0 || mf_gesetzt) {
        serial_debug_print("[ip] Fragmentiertes Paket erhalten, nicht unterstuetzt - verworfen.\n");
        return;
    }

    if (g_konfig.konfiguriert) {
        int an_uns = 1;
        for (int i = 0; i < 4; i++) {
            if (hdr->ziel_ip[i] != g_konfig.ip[i]) { an_uns = 0; break; }
        }
        /* Broadcast (255.255.255.255) fuer spaeteres DHCP zusaetzlich
         * durchlassen. */
        int broadcast = hdr->ziel_ip[0] == 255 && hdr->ziel_ip[1] == 255 &&
                         hdr->ziel_ip[2] == 255 && hdr->ziel_ip[3] == 255;
        /* DHCP-Antworten (UDP-Zielport 68) immer durchlassen: Viele Router schicken Offer/Ack an die angebotene Adresse (yiaddr) oder an
         * den Subnetz-Broadcast statt an 255.255.255.255. Ist schon eine (feste oder alte) Adresse gesetzt, wurden solche Antworten
         * hier verworfen und DHCP scheiterte trotz Link und empfangener Frames. */
        int dhcp_antwort = 0;
        if (hdr->protokoll == IP_PROTO_UDP && gesamtlaenge >= (uint16_t)(header_len + 4)) {
            const uint8_t* u = data + header_len;
            dhcp_antwort = (u[2] == 0 && u[3] == 68);
        }
        if (!an_uns && !broadcast && !dhcp_antwort) return;
    }

    const uint8_t* nutzlast = data + header_len;
    uint16_t nutzlast_len = gesamtlaenge - header_len;

    switch (hdr->protokoll) {
        case IP_PROTO_ICMP:
            icmp_empfangen(dev, hdr->quell_ip, nutzlast, nutzlast_len);
            break;
        case IP_PROTO_UDP:
            udp_empfangen(dev, hdr->quell_ip, hdr->ziel_ip, nutzlast, nutzlast_len);
            break;
        case IP_PROTO_TCP:
            tcp_empfangen(dev, hdr->quell_ip, nutzlast, nutzlast_len);
            break;
        default:
            break;   /* unbekanntes Protokoll, ignorieren */
    }
}

static int g_unvollstaendig_gelesen = 0;
int ip_konfig_unvollstaendig_gelesen(void) { return g_unvollstaendig_gelesen; }

int ip_konfig_laden(void) {
    config_datei_verlegen(IP_KONFIG_PFAD, IP_KONFIG_PFAD_ALT);
    int fd = vfs_open(IP_KONFIG_PFAD);
    if (fd < 0) {
        /* Kein Fehler — Zustand vor der ersten Einrichtung, genau wie
         * bei update_einstellungen_laden() in update.c. */
        return 0;
    }
    struct ip_konfig gelesen;
    int n = vfs_read(fd, &gelesen, sizeof(gelesen));
    vfs_close(fd);
    if (n != (int)sizeof(gelesen)) return -1;

    int vollstaendig = (gelesen.ip[0] || gelesen.ip[1] || gelesen.ip[2] || gelesen.ip[3]) &&
                       (gelesen.netzmaske[0] || gelesen.netzmaske[1] || gelesen.netzmaske[2] || gelesen.netzmaske[3]);
    if (gelesen.konfiguriert && !vollstaendig) g_unvollstaendig_gelesen = 1;   /* aeltere Versionen speicherten schon nach dem ersten Feld */
    if (gelesen.konfiguriert && vollstaendig) {
        ip_konfig_setzen(gelesen.ip, gelesen.netzmaske, gelesen.gateway, gelesen.dns);
        ip_quelle_setzen(IP_QUELLE_FEST);
    }
    return 0;
}

static int g_ip_quelle = IP_QUELLE_KEINE;
int  ip_quelle_get(void) { return g_ip_quelle; }
void ip_quelle_setzen(int quelle) { g_ip_quelle = quelle; }

int ip_konfig_gespeichert(void) {
    config_datei_verlegen(IP_KONFIG_PFAD, IP_KONFIG_PFAD_ALT);
    int fd = vfs_open(IP_KONFIG_PFAD);
    if (fd < 0) return 0;
    vfs_close(fd);
    return 1;
}
int ip_konfig_gespeicherte_loeschen(void) {
    config_datei_verlegen(IP_KONFIG_PFAD, IP_KONFIG_PFAD_ALT);
    int r = vfs_delete(IP_KONFIG_PFAD);
    /* Die laufende feste Konfiguration gilt weiter, ist aber nicht mehr gespeichert -- die Anzeige soll das nicht verschweigen. */
    if (r == 0 && g_ip_quelle == IP_QUELLE_FEST) g_ip_quelle = IP_QUELLE_FEST_OHNE_DATEI;
    return r;
}

int ip_konfig_speichern(void) {
    vfs_mkdir("C:\\WIN95OS");
    vfs_delete(IP_KONFIG_PFAD);
    if (vfs_create(IP_KONFIG_PFAD) != 0) return -1;

    int fd = vfs_open(IP_KONFIG_PFAD);
    if (fd < 0) return -1;
    int n = vfs_write(fd, &g_konfig, sizeof(g_konfig));
    vfs_close(fd);
    if (n == (int)sizeof(g_konfig)) { ip_quelle_setzen(IP_QUELLE_FEST); return 0; }
    return -1;
}
