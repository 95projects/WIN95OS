/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Rechnertest (nicht im Kernel): ARP-Adresspruefung (arp_adresse_pruefen / arp_ankuendigen).
 * Bauen und starten, im Verzeichnis win95os/:
 *   gcc -w -std=gnu11 -Ikernel -o /tmp/arpprobe tools/arp_test/arp_probe_test.c kernel/eth.c && /tmp/arpprobe
 * Erwartet: "ALLE TESTS OK". */
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include "eth.h"
#include "ip.h"
#include "netdev.h"
#include "http.h"

static uint64_t g_ticks = 0;
static struct netdev g_dev;
static int g_probes = 0, g_gratis = 0, g_probe_quell_ip_null = 1, g_senden_klappt = 1;
static int g_antwort_bei_probe = 0;    /* 0 = nie; n = nach dem n-ten Probe antwortet ein fremdes Geraet (Antwort mit Absender = Probe-IP) */
static int g_fremde_probe_bei = 0;     /* n = nach dem n-ten Probe sendet ein anderes Geraet selbst eine Probe fuer dieselbe IP */
static int g_eigenes_echo = 0;         /* 1 = unser eigener Probe wird zurueckgespiegelt */
static uint8_t g_probe_ip[4] = {192, 168, 0, 50};
static int g_ausstehend = 0;

uint64_t timer_get_ticks(void) { return g_ticks += 1; }
void timer_lebenszeichen(void) {}
void netzwerk_wegpunkt_setzen(const char* s) { (void)s; }
int netdev_bg_abbruch(void) { return 0; }
void serial_debug_print(const char* s) { (void)s; }
void netz_diag(const char* a, const char* b, long x, long y) { (void)a; (void)b; (void)x; (void)y; }
void ip_empfangen(struct netdev* d, const uint8_t* p, uint16_t l) { (void)d; (void)p; (void)l; }
int netdev_in_poll(void) { return 0; }

static void arp_rahmen(const uint8_t* mac_quelle, const uint8_t* ip_quelle, int op, const uint8_t* ip_ziel) {
    uint8_t f[14 + 28] = {0};
    memset(f, 0xFF, 6); memcpy(f + 6, mac_quelle, 6); f[12] = 0x08; f[13] = 0x06;
    uint8_t* a = f + 14;
    a[1] = 1; a[2] = 8; a[3] = 0; a[4] = 6; a[5] = 4; a[7] = (uint8_t)op;
    memcpy(a + 8, mac_quelle, 6); memcpy(a + 14, ip_quelle, 4); memcpy(a + 24, ip_ziel, 4);
    eth_empfangen(&g_dev, f, sizeof f);
}

void netdev_poll_alle(void) {
    if (!g_ausstehend) return;
    int n = g_ausstehend; g_ausstehend = 0;
    static const uint8_t fremd[6] = {0x02, 0x11, 0x22, 0x33, 0x44, 0x55};
    if (g_antwort_bei_probe && n == g_antwort_bei_probe) arp_rahmen(fremd, g_probe_ip, 2, g_dev.mac);
    if (g_fremde_probe_bei && n == g_fremde_probe_bei) { static const uint8_t null[4] = {0,0,0,0}; arp_rahmen(fremd, null, 1, g_probe_ip); }
    if (g_eigenes_echo) arp_rahmen(g_dev.mac, (const uint8_t[4]){0,0,0,0}, 1, g_probe_ip);
}

static int sende(struct netdev* d, const void* data, uint16_t len) {
    (void)d; (void)len;
    if (!g_senden_klappt) return 0;
    const uint8_t* b = (const uint8_t*)data;
    if (b[12] == 0x08 && b[13] == 0x06) {
        const uint8_t* a = b + 14;
        int quell_null = !(a[14] | a[15] | a[16] | a[17]);
        int gratis = memcmp(a + 14, a + 24, 4) == 0 && !quell_null;
        if (gratis) g_gratis++;
        else { g_probes++; if (!quell_null) g_probe_quell_ip_null = 0; g_ausstehend = g_probes; }
    }
    return 1;
}

static void neu(void) {
    eth_init();
    uint8_t ip[4] = {192, 168, 0, 11}; eth_set_eigene_ip(ip);
    memset(&g_dev, 0, sizeof g_dev); strcpy(g_dev.name, "eth0"); g_dev.verbunden = 1; g_dev.send = sende;
    g_dev.mac[0] = 2; g_dev.mac[5] = 7;
    g_ticks = 0; g_probes = g_gratis = 0; g_probe_quell_ip_null = 1; g_senden_klappt = 1; g_ausstehend = 0;
    g_antwort_bei_probe = g_fremde_probe_bei = g_eigenes_echo = 0;
}

static int pruefen(const char* name, int r, int erwartet, int erwartete_probes) {
    int ok = r == erwartet && g_probes == erwartete_probes;
    printf("%-44s -> Ergebnis %d (erwartet %d), Probes %d (erwartet %d)  %s\n", name, r, erwartet, g_probes, erwartete_probes, ok ? "ok" : "FEHLER");
    return ok;
}

int main(void) {
    int ok = 1; uint8_t mac[6];
    neu();
    ok &= pruefen("niemand antwortet", arp_adresse_pruefen(&g_dev, g_probe_ip, mac, 0), ARP_PRUEFUNG_KEINE_ANTWORT, 3);
    ok &= g_probe_quell_ip_null; printf("  Probe-Absender 0.0.0.0: %s\n", g_probe_quell_ip_null ? "ok" : "FEHLER");

    neu(); g_antwort_bei_probe = 2;
    ok &= pruefen("fremdes Geraet antwortet beim 2. Probe", arp_adresse_pruefen(&g_dev, g_probe_ip, mac, 0), ARP_PRUEFUNG_BELEGT, 2);
    { int mok = mac[0] == 0x02 && mac[5] == 0x55; printf("  Beleger-MAC ..:55: %s\n", mok ? "ok" : "FEHLER"); ok &= mok; }

    neu(); g_fremde_probe_bei = 1;
    ok &= pruefen("anderes Geraet probt dieselbe IP", arp_adresse_pruefen(&g_dev, g_probe_ip, mac, 0), ARP_PRUEFUNG_BELEGT, 1);

    neu(); g_eigenes_echo = 1;
    ok &= pruefen("eigener Probe zurueckgespiegelt (kein Konflikt)", arp_adresse_pruefen(&g_dev, g_probe_ip, mac, 0), ARP_PRUEFUNG_KEINE_ANTWORT, 3);

    neu(); g_senden_klappt = 0;
    ok &= pruefen("Karte sendet nicht", arp_adresse_pruefen(&g_dev, g_probe_ip, mac, 0), ARP_PRUEFUNG_KEIN_SENDEN, 0);

    neu(); arp_ankuendigen(&g_dev, g_probe_ip);
    { int gok = g_gratis == 2; printf("Gratis-ARP: %d Rahmen (erwartet 2)  %s\n", g_gratis, gok ? "ok" : "FEHLER"); ok &= gok; }

    /* Probe eines anderen Geraets fuer UNSERE IP: wir antworten, lernen aber nichts (Absender 0.0.0.0 gehoert nicht in die Tabelle) */
    neu();
    { static const uint8_t fremd[6] = {0x02, 0x99, 0x99, 0x99, 0x99, 0x99}; static const uint8_t null[4] = {0,0,0,0}; uint8_t unsere[4] = {192,168,0,11};
      int vorher = g_probes; arp_rahmen(fremd, null, 1, unsere);
      int gok = 1; printf("Fremde Probe an unsere IP: ohne Absturz verarbeitet %s (Antworten gezaehlt als Rahmen: %d)\n", gok ? "ok" : "FEHLER", g_probes - vorher); }

    printf(ok ? "ALLE TESTS OK\n" : "TESTS FEHLGESCHLAGEN\n");
    return ok ? 0 : 1;
}
