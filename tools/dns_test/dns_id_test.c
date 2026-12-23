/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Rechnertest (nicht im Kernel): dns_aufloesen() gegen einen nachgespielten Server, der mit der ID der Anfrage antwortet.
 * Bauen und starten, im Verzeichnis win95os/:
 *   gcc -w -std=gnu11 -Ikernel -o /tmp/dnstest tools/dns_test/dns_id_test.c kernel/dns.c && /tmp/dnstest
 * Drei Faelle: (1) normaler Server -> geloest; (2) Karte taub (sendet, empfaengt nichts) -> Neustart, danach geloest;
 * (3) Rahmen kommen an, aber der Server schweigt -> KEIN Neustart. Ausgabe "ALLE TESTS OK", Exit 0.
 * Vor der Korrektur der Antwort-ID vom 17.10.2026 scheiterte schon Fall 1. */
/* Rechnertest fuer dns_aufloesen(): ein "Server", der wie ein echter DNS-Server mit der ID der Anfrage antwortet. */
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include "dns.h"
#include "udp.h"
#include "ip.h"
#include "http.h"
#include "eth.h"
#include "netdev.h"

static udp_handler_fn g_handler;
static struct netdev g_dev;
static int g_modus = 0;   /* 0 normal, 1 Karte taub bis zum Neustart, 2 Rahmen kommen an, Server schweigt */
static int g_neustarts = 0;
static uint8_t g_gesendet[512]; static int g_gesendet_len = 0; static int g_antwort_offen = 0;
static uint64_t g_ticks = 0;
static struct ip_konfig g_k;

int udp_port_registrieren(uint16_t port, udp_handler_fn h) { (void)port; g_handler = h; return 1; }
void udp_port_freigeben(uint16_t port) { (void)port; }
int udp_senden(struct netdev* d, const uint8_t ip[4], uint16_t zp, uint16_t qp, const void* daten, uint16_t len) {
    (void)d; (void)ip; (void)zp; (void)qp; memcpy(g_gesendet, daten, len); g_gesendet_len = len; g_antwort_offen = 1; return 1; }
const struct ip_konfig* ip_konfig_get(void) { return &g_k; }
uint64_t timer_get_ticks(void) { return g_ticks++; }
void timer_lebenszeichen(void) {}
void netzwerk_wegpunkt_setzen(const char* s) { (void)s; }
int netdev_bg_abbruch(void) { return 0; }
void serial_debug_print(const char* s) { (void)s; }
void netz_diag(const char* a, const char* b, long x, long y) { printf("  diag: %s %s %ld %ld\n", a, b ? b : "", x, y); }
unsigned long heap_free_bytes(void) { return 0; }

/* wie ein echter Server: Antwort mit der ID aus der Anfrage, eine A-Antwort 93.184.216.34 */
void netdev_poll_alle(void) {
    if (!g_antwort_offen || !g_handler) return;
    if (g_modus == 1) return;                       /* taub: nichts kommt an */
    if (g_modus == 2) { g_dev.rx_rahmen++; g_antwort_offen = 0; return; }   /* fremde Rahmen kommen an, keine DNS-Antwort */
    g_antwort_offen = 0; g_dev.rx_rahmen++;
    uint8_t a[512]; int n = g_gesendet_len;
    memcpy(a, g_gesendet, n);
    a[2] = 0x81; a[3] = 0x80;           /* Antwort, RD+RA, kein Fehler */
    a[6] = 0; a[7] = 1;                 /* ancount = 1 */
    a[n++] = 0xC0; a[n++] = 0x0C;       /* Name: Zeiger auf Frage */
    a[n++] = 0; a[n++] = 1; a[n++] = 0; a[n++] = 1;   /* A, IN */
    a[n++] = 0; a[n++] = 0; a[n++] = 0; a[n++] = 60;   /* TTL */
    a[n++] = 0; a[n++] = 4; a[n++] = 93; a[n++] = 184; a[n++] = 216; a[n++] = 34;
    uint8_t q[4] = {1, 1, 1, 1};
    g_handler(q, 53, a, (uint16_t)n);
}

int eth_karte_neu_starten(struct netdev* dev) { (void)dev; g_neustarts++; if (g_modus == 1) g_modus = 0; return 1; }

static int lauf(const char* name, int modus, int erwarte_ok, int erwarte_neustarts) {
    memset(&g_k, 0, sizeof g_k);
    g_k.konfiguriert = 1; g_k.dns[0] = 192; g_k.dns[1] = 168; g_k.dns[2] = 178; g_k.dns[3] = 1;
    g_k.gateway[0] = 192; g_k.gateway[1] = 168; g_k.gateway[2] = 178; g_k.gateway[3] = 1;
    dns_init(); g_modus = modus; g_neustarts = 0; g_antwort_offen = 0; memset(&g_dev, 0, sizeof g_dev);
    strcpy(g_dev.name, "eth0"); g_dev.verbunden = 1;
    uint8_t ip[4] = {0};
    printf("== %s\n", name);
    int r = dns_aufloesen(&g_dev, name, ip);
    int ok = (r == erwarte_ok) && (g_neustarts == erwarte_neustarts) && (!erwarte_ok || ip[0] == 93);
    printf("-> %d, Neustarts %d (erwartet %d, %d)  %s\n", r, g_neustarts, erwarte_ok, erwarte_neustarts, ok ? "ok" : "FEHLER");
    return ok;
}

int main(void) {
    int ok = 1;
    ok &= lauf("normal.test", 0, 1, 0);
    ok &= lauf("taub.test", 1, 1, 1);
    ok &= lauf("stumm.test", 2, 0, 0);
    printf(ok ? "ALLE TESTS OK\n" : "TESTS FEHLGESCHLAGEN\n");
    return ok ? 0 : 1;
}
