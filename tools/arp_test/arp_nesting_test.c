/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Rechnertest (nicht im Kernel): verschachtelte ARP-Wartezeiten in der Empfangsschleife (Stack-Tiefe).
 * Bauen und starten, im Verzeichnis win95os/:
 *   gcc -w -std=gnu11 -Ikernel -o /tmp/arptest tools/arp_test/arp_nesting_test.c kernel/eth.c && /tmp/arptest
 * Erwartet: "ALLE TESTS OK" (groesste Verschachtelung 1). Vor der Korrektur vom 17.10.2026: 22 bei 22 Segmenten (ca. 66 KB Stack). */
/* Rechnertest: verschachtelte ARP-Wartezeiten in der Empfangsschleife (Stack-Tiefe).
 * Modell: Der Router-ARP-Eintrag ist abgelaufen; in der Empfangswarteschlange liegen N TCP-Segmente VOR der ARP-Antwort.
 * Jedes Segment loest beim Verarbeiten ein ACK aus (-> eth_senden -> arp_aufloesen), wie tcp_empfangen -> segment_senden. */
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include "eth.h"
#include "ip.h"
#include "netdev.h"
#include "http.h"

static uint64_t g_ticks = 0;
static int g_in_poll = 0, g_tiefe = 0, g_max_tiefe = 0, g_warteschlange = 0, g_arp_antwort_bereit = 0, g_arp_anfragen = 0;
static struct netdev g_dev;
static uint8_t gw[4] = {192, 168, 0, 1};

uint64_t timer_get_ticks(void) { return g_ticks++; }
void timer_lebenszeichen(void) {}
void netzwerk_wegpunkt_setzen(const char* s) { (void)s; }
int netdev_bg_abbruch(void) { return 0; }
void serial_debug_print(const char* s) { (void)s; }
void netz_diag(const char* a, const char* b, long x, long y) { (void)a; (void)b; (void)x; (void)y; }
void ip_empfangen(struct netdev* d, const uint8_t* p, uint16_t l) { (void)d; (void)p; (void)l; }
int netdev_in_poll(void) { return g_in_poll; }

/* "Empfangsschleife": verarbeitet die Warteschlange; jedes TCP-Segment braucht ein ACK (eth_senden an das Gateway) */
static void rx_segment_verarbeiten(void) {
    uint8_t nutzlast[20] = {0};
    eth_senden(&g_dev, gw, ETH_TYPE_IPV4, nutzlast, sizeof nutzlast);   /* ACK */
}
void netdev_poll_alle(void) {
    g_in_poll++;
    while (g_warteschlange > 0) { g_warteschlange--; g_tiefe++; if (g_tiefe > g_max_tiefe) g_max_tiefe = g_tiefe; rx_segment_verarbeiten(); g_tiefe--; }
    if (g_arp_antwort_bereit) {   /* die ARP-Antwort liegt HINTER den Segmenten in der Warteschlange */
        g_arp_antwort_bereit = 0;
        uint8_t f[14 + 28] = {0};
        memcpy(f, g_dev.mac, 6); f[12] = 0x08; f[13] = 0x06;
        uint8_t* a = f + 14;
        a[1] = 1; a[2] = 8; a[3] = 0; a[4] = 6; a[5] = 4; a[7] = 2;   /* Ethernet, IPv4, Antwort */
        a[8] = 0xAA; a[9] = 0xBB; a[10] = 0xCC; a[11] = 0xDD; a[12] = 0xEE; a[13] = 0xFF;   /* Router-MAC */
        a[14] = 192; a[15] = 168; a[16] = 0; a[17] = 1;
        eth_empfangen(&g_dev, f, sizeof f);
    }
    g_in_poll--;
}

static int sende(struct netdev* d, const void* data, uint16_t len) {
    (void)d; (void)len;
    const uint8_t* b = (const uint8_t*)data;
    if (b[12] == 0x08 && b[13] == 0x06) g_arp_anfragen++;
    return 1;
}

static int lauf(const char* name, int segmente, int erwartet_max_tiefe_hoechstens) {
    eth_init();
    uint8_t ip[4] = {192, 168, 0, 11}; eth_set_eigene_ip(ip);
    memset(&g_dev, 0, sizeof g_dev); strcpy(g_dev.name, "eth0"); g_dev.verbunden = 1; g_dev.send = sende;
    g_dev.mac[0] = 2; g_dev.mac[5] = 7;
    g_ticks = 0; g_in_poll = 0; g_tiefe = 0; g_max_tiefe = 0; g_arp_anfragen = 0;
    g_warteschlange = segmente; g_arp_antwort_bereit = 1;
    uint8_t mac[6];
    int r = arp_aufloesen(&g_dev, gw, mac);
    int ok = r == 1 && g_max_tiefe <= erwartet_max_tiefe_hoechstens;
    printf("%s: %d Segmente vor der ARP-Antwort -> aufgeloest=%d, groesste Verschachtelung=%d (erlaubt <= %d), ARP-Anfragen=%d  %s\n",
           name, segmente, r, g_max_tiefe, erwartet_max_tiefe_hoechstens, g_arp_anfragen, ok ? "ok" : "FEHLER");
    return ok;
}

int main(void) {
    int ok = 1;
    ok &= lauf("kurzer Burst  ", 4, 1);
    ok &= lauf("Fenster 32 KB  ", 22, 1);
    ok &= lauf("Ring 256       ", 255, 1);
    printf(ok ? "ALLE TESTS OK\n" : "TESTS FEHLGESCHLAGEN\n");
    printf("Stack je Ebene ca. 3 KB -> bei Verschachtelung 22 = ca. %d KB (Task-Stack: 64 KB)\n", 22 * 3);
    return ok ? 0 : 1;
}
