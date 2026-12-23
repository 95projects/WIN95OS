/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Rechnertest (nicht im Kernel): DHCP mit Adresspruefung, DECLINE, mehreren DNS-Servern, Lease und Erneuerung.
 * Ein simulierter Server antwortet ueber dev->send direkt in den UDP-Handler.
 *   gcc -w -std=gnu11 -DSMP_LOCK_H -Ikernel -o /tmp/dhcptest tools/dhcp_test/dhcp_test.c kernel/dhcp.c && /tmp/dhcptest
 * Erwartet: "ALLE TESTS OK". */
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include "dhcp.h"
#include "ip.h"
#include "eth.h"
#include "udp.h"
#include "http.h"

static uint64_t g_ticks = 0;
uint64_t timer_get_ticks(void) { return g_ticks += 1; }
void timer_lebenszeichen(void) {}
void netzwerk_wegpunkt_setzen(const char* s) { (void)s; }
void serial_debug_print(const char* s) { (void)s; }
static char g_diag[20][120]; static int g_diag_n = 0;
void netz_diag(const char* a, const char* b, long x, long y) { (void)b; (void)x; (void)y; if (g_diag_n < 20) strncpy(g_diag[g_diag_n++], a, 119); }
int kernel_lock_ganz_freigeben(void) { return 0; }
void kernel_lock_wieder_holen(int x) { (void)x; }
void task_yield(void) {}
int netdev_bg_abbruch(void) { return 0; }
void netdev_poll_alle(void) {}
uint16_t ip_pruefsumme(const void* d, uint32_t l) { (void)d; (void)l; return 0; }

static udp_handler_fn g_handler;
int udp_port_registrieren(uint16_t port, udp_handler_fn h) { g_handler = h; return 1; }
void udp_port_freigeben(uint16_t port) { g_handler = 0; }

/* ip.c-Ersatz */
static struct ip_konfig g_k; static int g_quelle; static uint8_t g_dns2[4]; static int g_dns2_da;
void ip_konfig_setzen(const uint8_t* ip, const uint8_t* m, const uint8_t* g, const uint8_t* d) {
    memcpy(g_k.ip, ip, 4); memcpy(g_k.netzmaske, m, 4); memcpy(g_k.gateway, g, 4); memcpy(g_k.dns, d, 4); g_k.konfiguriert = 1; g_dns2_da = 0; }
const struct ip_konfig* ip_konfig_get(void) { return &g_k; }
void ip_dns2_setzen(const uint8_t* d) { g_dns2_da = 0; if (d && (d[0]|d[1]|d[2]|d[3])) { memcpy(g_dns2, d, 4); g_dns2_da = 1; } }
int ip_quelle_get(void) { return g_quelle; }
void ip_quelle_setzen(int q) { g_quelle = q; }

/* eth.c-Ersatz: Adresspruefung skriptbar */
static int g_pruef_ergebnisse[4]; static int g_pruef_n = 0, g_pruef_aufrufe = 0, g_gratis = 0;
int arp_adresse_pruefen(struct netdev* d, const uint8_t* ip, uint8_t* mac, void (*w)(void)) {
    int r = g_pruef_ergebnisse[g_pruef_n < 3 ? g_pruef_n : 3]; g_pruef_n++; g_pruef_aufrufe++;
    if (mac) { memset(mac, 0, 6); mac[4] = 0xAB; mac[5] = 0xCD; }
    if (w) w();
    return r;
}
void arp_ankuendigen(struct netdev* d, const uint8_t* ip) { g_gratis++; }

/* Simulierter Server */
static int g_discover = 0, g_request = 0, g_decline = 0, g_renew = 0, g_nak_bei_renew = 0, g_stumm = 0, g_naechste_ip = 100;
static uint8_t g_hostname_gesehen = 0, g_clientid_gesehen = 0, g_prl_gesehen = 0;
static const uint8_t* opt(const uint8_t* p, uint32_t len, int code, int* olen) {
    for (uint32_t pos = 240; pos + 1 < len;) { if (p[pos] == 255) break; if (p[pos] == 0) { pos++; continue; }
        if (p[pos] == code) { *olen = p[pos + 1]; return p + pos + 2; } pos += 2 + p[pos + 1]; } return 0; }
static void antwort(const uint8_t* req, int typ, const uint8_t yi[4]) {
    uint8_t a[400]; memset(a, 0, sizeof a); a[0] = 2; memcpy(a + 4, req + 4, 4); memcpy(a + 16, yi, 4);
    a[236] = 0x63; a[237] = 0x82; a[238] = 0x53; a[239] = 0x63; int p = 240;
    a[p++] = 53; a[p++] = 1; a[p++] = (uint8_t)typ;
    a[p++] = 54; a[p++] = 4; a[p++] = 192; a[p++] = 168; a[p++] = 0; a[p++] = 1;
    a[p++] = 1; a[p++] = 4; a[p++] = 255; a[p++] = 255; a[p++] = 255; a[p++] = 0;
    a[p++] = 3; a[p++] = 4; a[p++] = 192; a[p++] = 168; a[p++] = 0; a[p++] = 1;
    a[p++] = 6; a[p++] = 8; a[p++] = 192; a[p++] = 168; a[p++] = 0; a[p++] = 1; a[p++] = 9; a[p++] = 9; a[p++] = 9; a[p++] = 9;
    a[p++] = 15; a[p++] = 8; memcpy(a + p, "heim.lan", 8); p += 8;
    a[p++] = 51; a[p++] = 4; a[p++] = 0; a[p++] = 0; a[p++] = 0x0E; a[p++] = 0x10;   /* 3600 s */
    a[p++] = 255;
    uint8_t q[4] = {192,168,0,1}; g_handler(q, 67, a, (uint16_t)p);
}
static int sende(struct netdev* d, const void* data, uint16_t len) {
    const uint8_t* f = (const uint8_t*)data; const uint8_t* m = f + 14 + 20 + 8; uint32_t ml = len - 42; int ol;
    int t = 0; const uint8_t* o = opt(m, ml, 53, &ol); if (o) t = o[0];
    if (opt(m, ml, 12, &ol)) g_hostname_gesehen = 1;
    if ((o = opt(m, ml, 61, &ol)) && ol == 7 && o[0] == 1) g_clientid_gesehen = 1;
    if ((o = opt(m, ml, 55, &ol)) && ol == 7) g_prl_gesehen = 1;
    uint8_t ip[4] = {192, 168, 0, (uint8_t)g_naechste_ip};
    if (g_stumm) return 1;
    if (t == 1) { g_discover++; antwort(m, 2, ip); }
    else if (t == 3) {
        int is_renew = m[12] || m[13] || m[14] || m[15];
        if (is_renew) { g_renew++; if (g_nak_bei_renew) { antwort(m, 6, (uint8_t[4]){0,0,0,0}); } else { antwort(m, 5, m + 12); } }
        else { g_request++; antwort(m, 5, o = opt(m, ml, 50, &ol)); }
    }
    else if (t == 4) { g_decline++; g_naechste_ip++; }
    return 1;
}

static int fehler = 0;
#define PRUEFE(c, msg) do { if (!(c)) { printf("FEHLER: %s\n", msg); fehler++; } else printf("ok: %s\n", msg); } while (0)

int main(void) {
    struct netdev dev; memset(&dev, 0, sizeof dev); strcpy(dev.name, "eth0"); dev.send = sende; dev.mac[0] = 2; dev.mac[5] = 9;
    dhcp_init();

    /* 1: Adresse frei (keine Antwort) */
    g_pruef_ergebnisse[0] = ARP_PRUEFUNG_KEINE_ANTWORT;
    int ok = dhcp_konfigurieren(&dev, 1400);
    PRUEFE(ok == 1, "DHCP erfolgreich");
    PRUEFE(g_k.ip[3] == 100 && g_k.dns[3] == 1, "IP .100, DNS 1 = 192.168.0.1");
    PRUEFE(g_dns2_da && g_dns2[0] == 9, "zweiter DNS-Server 9.9.9.9 uebernommen");
    PRUEFE(strcmp(dhcp_lease_get()->domain, "heim.lan") == 0, "Domain heim.lan");
    PRUEFE(dhcp_lease_get()->lease_s == 3600 && dhcp_lease_get()->t1_s == 1800 && dhcp_lease_get()->t2_s == 3150, "Lease 3600 s, T1=1800, T2=3150 (Standard 1/2 und 7/8)");
    PRUEFE(g_hostname_gesehen && g_clientid_gesehen && g_prl_gesehen, "Hostname, Client-ID, Parameterliste gesendet");
    PRUEFE(g_gratis == 1 && g_decline == 0, "Gratis-ARP nach Uebernahme, kein DECLINE");

    /* 2: erste Adresse belegt -> DECLINE, zweite Runde */
    g_k.konfiguriert = 0; g_pruef_n = 0; g_gratis = 0; g_decline = 0;
    g_pruef_ergebnisse[0] = ARP_PRUEFUNG_BELEGT; g_pruef_ergebnisse[1] = ARP_PRUEFUNG_KEINE_ANTWORT;
    ok = dhcp_konfigurieren(&dev, 1400);
    PRUEFE(ok == 1 && g_decline == 1 && g_k.ip[3] == 101, "belegte Adresse: DECLINE gesendet, danach .101 uebernommen");
    PRUEFE(g_pruef_aufrufe == 3, "Adresspruefung je Angebot");

    /* 3: alle Angebote belegt */
    g_k.konfiguriert = 0; g_pruef_n = 0; g_decline = 0; g_naechste_ip = 110;
    for (int i = 0; i < 4; i++) g_pruef_ergebnisse[i] = ARP_PRUEFUNG_BELEGT;
    memset(&g_k, 0, sizeof g_k);
    ok = dhcp_konfigurieren(&dev, 1400);
    PRUEFE(ok == 0 && g_decline == 3 && !g_k.konfiguriert, "3 belegte Angebote: nichts konfiguriert, 3x DECLINE");

    /* 4: Erneuerung */
    g_pruef_n = 0; g_pruef_ergebnisse[0] = ARP_PRUEFUNG_KEINE_ANTWORT; g_naechste_ip = 120;
    dhcp_konfigurieren(&dev, 1400);
    PRUEFE(!dhcp_erneuerung_faellig(), "direkt nach Lease: Erneuerung nicht faellig");
    g_ticks += 1800 * 100;
    PRUEFE(dhcp_erneuerung_faellig(), "nach T1: Erneuerung faellig");
    int r = dhcp_erneuern(&dev, 300);
    PRUEFE(r == 1 && g_renew >= 1 && g_k.ip[3] == 120, "Erneuerung per ACK, IP bleibt .120");
    PRUEFE(dhcp_lease_get()->erneuerungen == 1 && !dhcp_erneuerung_faellig(), "Zaehler 1, nicht mehr faellig");

    /* 5: NAK bei Erneuerung -> Adresse bleibt */
    g_ticks += 1800 * 100; g_nak_bei_renew = 1;
    r = dhcp_erneuern(&dev, 300);
    PRUEFE(r == -1 && g_k.ip[3] == 120 && g_k.konfiguriert, "NAK: Adresse bleibt in Benutzung");
    PRUEFE(!dhcp_erneuerung_faellig(), "nach NAK 5 Minuten gesperrt");

    /* 6: Server stumm, Lease abgelaufen -> Adresse bleibt, Meldung */
    g_nak_bei_renew = 0; g_stumm = 1; g_ticks += 400000;
    g_diag_n = 0;
    r = dhcp_erneuern(&dev, 300);
    int abgelaufen = 0; for (int i = 0; i < g_diag_n; i++) if (strstr(g_diag[i], "Lease abgelaufen")) abgelaufen = 1;
    PRUEFE(r == 0 && g_k.ip[3] == 120 && abgelaufen, "keine Antwort + Lease abgelaufen: Adresse bleibt, Meldung ausgegeben");

    printf(fehler ? "TESTS FEHLGESCHLAGEN\n" : "ALLE TESTS OK\n");
    return fehler != 0;
}
