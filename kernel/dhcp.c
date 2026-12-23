/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "smp_lock.h"
#include "task.h"
#include "dhcp.h"
#include "udp.h"
#include "ip.h"
#include "netorder.h"
#include "string.h"
#include "serial.h"
#include "timer.h"
#include "eth.h"
#include "http.h"   /* netz_diag() */

#define DHCP_KLIENT_PORT 68
#define DHCP_SERVER_PORT 67
#define DHCP_FRAME_MAX 600
#define DHCP_NACHRICHT_FIXTEIL 240   /* op..magic_cookie, siehe dhcp_kopf_schreiben() */

#define DHCP_OP_BOOTREQUEST 1
#define DHCP_OP_BOOTREPLY   2

#define DHCP_TYP_DISCOVER 1
#define DHCP_TYP_OFFER    2
#define DHCP_TYP_REQUEST  3
#define DHCP_TYP_DECLINE  4
#define DHCP_TYP_ACK      5
#define DHCP_TYP_NAK      6

/* Antwort-Polling-Zustand, gleiches Muster wie arp.c/icmp.c/dns.c —
 * kein Callback nach aussen, dhcp_konfigurieren() blockiert selbst. */
static volatile int g_dhcp_aktiv = 0;
static volatile int g_warte_typ = 0;      /* welcher DHCPTYP gerade erwartet wird (OFFER oder ACK/NAK) */
static uint32_t     g_erwartete_xid = 0;
static volatile int g_antwort_da = 0;
static int          g_antwort_typ = 0;
static uint8_t      g_angebotene_ip[4];
static uint8_t      g_server_id[4];
static uint8_t      g_netzmaske[4];
static uint8_t      g_gateway[4];
static uint8_t      g_dns[4];
static int          g_hat_netzmaske, g_hat_gateway, g_hat_dns;
static uint8_t      g_dns2[4];
static int          g_hat_dns2;
static char         g_domain[64];
static uint32_t     g_lease_s, g_t1_s, g_t2_s;   /* Sekunden; 0 = vom Server nicht mitgeteilt */
static int          g_hat_lease;

/* Lease-Zustand fuer Erneuerung/Anzeige (siehe dhcp.h). */
static struct dhcp_lease g_lease;
static uint8_t g_lease_server[4];
const struct dhcp_lease* dhcp_lease_get(void) { return &g_lease; }

#define DHCP_HOSTNAME "win95os"

void dhcp_init(void) {
    g_warte_typ = 0;
    g_antwort_da = 0;
}

/* Ethernet+IP+UDP-Broadcast von Hand zusammensetzen und DIREKT ueber
 * dev->send() verschicken — bewusst UNTER Umgehung von udp_senden()/
 * ip_senden(), die eine bereits konfigurierte eigene IP voraussetzen
 * (genau die wir hier erst noch bekommen wollen). Siehe dhcp.h fuer
 * die volle Begruendung inkl. der Pruefsumme-0-Entscheidung. */
static void dhcp_broadcast_senden(struct netdev* dev, const uint8_t* nachricht, uint16_t nachricht_len) {
    uint8_t frame[DHCP_FRAME_MAX];
    if ((uint32_t)14 + 20 + 8 + nachricht_len > sizeof(frame)) {
        serial_debug_print("[dhcp] Nachricht zu gross fuer den Sendepuffer.\n");
        return;
    }

    uint16_t udp_len = (uint16_t)(8 + nachricht_len);
    uint16_t ip_len = (uint16_t)(20 + udp_len);

    uint8_t* eth = frame;
    uint8_t* ip = frame + 14;
    uint8_t* udp = ip + 20;
    uint8_t* nutzlast = udp + 8;

    for (int i = 0; i < 6; i++) eth[i] = 0xFF;   /* Ziel-MAC: Broadcast */
    memcpy(eth + 6, dev->mac, 6);
    eth[12] = 0x08; eth[13] = 0x00;              /* EtherType IPv4 */

    ip[0] = (4 << 4) | 5;
    ip[1] = 0;
    ip[2] = (uint8_t)(ip_len >> 8); ip[3] = (uint8_t)ip_len;
    ip[4] = 0; ip[5] = 0;
    ip[6] = 0; ip[7] = 0;
    ip[8] = 64;
    ip[9] = IP_PROTO_UDP;
    ip[10] = 0; ip[11] = 0;
    ip[12] = 0; ip[13] = 0; ip[14] = 0; ip[15] = 0;            /* Quelle 0.0.0.0 */
    ip[16] = 255; ip[17] = 255; ip[18] = 255; ip[19] = 255;    /* Ziel 255.255.255.255 */
    uint16_t ip_summe = ip_pruefsumme(ip, 20);
    ip[10] = (uint8_t)(ip_summe >> 8); ip[11] = (uint8_t)ip_summe;

    udp[0] = 0; udp[1] = DHCP_KLIENT_PORT;
    udp[2] = 0; udp[3] = DHCP_SERVER_PORT;
    udp[4] = (uint8_t)(udp_len >> 8); udp[5] = (uint8_t)udp_len;
    udp[6] = 0; udp[7] = 0;   /* Pruefsumme 0 — siehe dhcp.h */

    memcpy(nutzlast, nachricht, nachricht_len);

    if (dev->send(dev, frame, (uint16_t)(14 + ip_len))) { dev->tx_ok++; dev->tx_bytes += 14u + ip_len; } else dev->tx_fehl++;   /* Zaehler der Netzdiagnose (geht an eth_frame_senden vorbei) */
}

static void dhcp_kopf_schreiben(uint8_t* puffer, uint32_t xid, const uint8_t mac[6]) {
    memset(puffer, 0, DHCP_NACHRICHT_FIXTEIL);
    puffer[0] = DHCP_OP_BOOTREQUEST;
    puffer[1] = 1;   /* htype = Ethernet */
    puffer[2] = 6;   /* hlen */
    puffer[3] = 0;   /* hops */
    puffer[4] = (uint8_t)(xid >> 24); puffer[5] = (uint8_t)(xid >> 16);
    puffer[6] = (uint8_t)(xid >> 8);  puffer[7] = (uint8_t)xid;
    /* secs (8-9) = 0, flags (10-11): Broadcast-Bit gesetzt — ohne
     * eigene IP koennten wir eine unicast geschickte Antwort noch
     * gar nicht sauber entgegennehmen. */
    puffer[10] = 0x80; puffer[11] = 0x00;
    /* ciaddr/yiaddr/siaddr/giaddr (12-27) bleiben 0 */
    memcpy(puffer + 28, mac, 6);   /* chaddr, Rest des 16-Byte-Feldes bleibt 0 */
    /* sname (44-107), file (108-235) bleiben 0 */
    puffer[236] = 0x63; puffer[237] = 0x82; puffer[238] = 0x53; puffer[239] = 0x63;   /* Magic Cookie */
}

/* Gemeinsame Optionen: Hostname (12), Client-ID (61 = Hardwaretyp + MAC), Parameterliste (Maske, Router, DNS, Domain, Lease, T1, T2). */
static uint32_t dhcp_optionen_gemeinsam(uint8_t* puffer, uint32_t pos, const uint8_t mac[6]) {
    puffer[pos++] = 12; puffer[pos++] = (uint8_t)(sizeof(DHCP_HOSTNAME) - 1);
    for (unsigned i = 0; i < sizeof(DHCP_HOSTNAME) - 1; i++) puffer[pos++] = (uint8_t)DHCP_HOSTNAME[i];
    puffer[pos++] = 61; puffer[pos++] = 7; puffer[pos++] = 1;
    for (int i = 0; i < 6; i++) puffer[pos++] = mac[i];
    puffer[pos++] = 55; puffer[pos++] = 7;
    puffer[pos++] = 1; puffer[pos++] = 3; puffer[pos++] = 6; puffer[pos++] = 15; puffer[pos++] = 51; puffer[pos++] = 58; puffer[pos++] = 59;
    return pos;
}

static uint32_t dhcp_discover_bauen(uint8_t* puffer, uint32_t xid, const uint8_t mac[6]) {
    dhcp_kopf_schreiben(puffer, xid, mac);
    uint32_t pos = DHCP_NACHRICHT_FIXTEIL;
    puffer[pos++] = 53; puffer[pos++] = 1; puffer[pos++] = DHCP_TYP_DISCOVER;
    pos = dhcp_optionen_gemeinsam(puffer, pos, mac);
    puffer[pos++] = 255;
    return pos;
}

/* erneuern_ip != NULL: Verlaengerung (RFC 2131 RENEWING/REBINDING): ciaddr = aktuelle IP, KEINE Optionen 50/54. */
static uint32_t dhcp_request_bauen(uint8_t* puffer, uint32_t xid, const uint8_t mac[6],
                                   const uint8_t angebotene_ip[4], const uint8_t server_id[4], const uint8_t* erneuern_ip) {
    dhcp_kopf_schreiben(puffer, xid, mac);
    if (erneuern_ip) for (int i = 0; i < 4; i++) puffer[12 + i] = erneuern_ip[i];
    uint32_t pos = DHCP_NACHRICHT_FIXTEIL;
    puffer[pos++] = 53; puffer[pos++] = 1; puffer[pos++] = DHCP_TYP_REQUEST;
    if (!erneuern_ip) {
        puffer[pos++] = 50; puffer[pos++] = 4;
        for (int i = 0; i < 4; i++) puffer[pos++] = angebotene_ip[i];
        puffer[pos++] = 54; puffer[pos++] = 4;
        for (int i = 0; i < 4; i++) puffer[pos++] = server_id[i];
    }
    pos = dhcp_optionen_gemeinsam(puffer, pos, mac);
    puffer[pos++] = 255;
    return pos;
}

/* DHCPDECLINE: "diese Adresse ist bei mir nicht benutzbar" (hier: ein anderes Geraet im Netz hat sie schon). */
static uint32_t dhcp_decline_bauen(uint8_t* puffer, uint32_t xid, const uint8_t mac[6],
                                   const uint8_t ip[4], const uint8_t server_id[4]) {
    dhcp_kopf_schreiben(puffer, xid, mac);
    uint32_t pos = DHCP_NACHRICHT_FIXTEIL;
    puffer[pos++] = 53; puffer[pos++] = 1; puffer[pos++] = DHCP_TYP_DECLINE;
    puffer[pos++] = 50; puffer[pos++] = 4;
    for (int i = 0; i < 4; i++) puffer[pos++] = ip[i];
    puffer[pos++] = 54; puffer[pos++] = 4;
    for (int i = 0; i < 4; i++) puffer[pos++] = server_id[i];
    puffer[pos++] = 255;
    return pos;
}

static void dhcp_antwort_handler(const uint8_t quell_ip[4], uint16_t quell_port,
                                 const uint8_t* daten, uint16_t len) {
    (void)quell_ip; (void)quell_port;
    if (!g_warte_typ) return;
    if (len < DHCP_NACHRICHT_FIXTEIL) return;
    if (daten[0] != DHCP_OP_BOOTREPLY) return;

    uint32_t xid = ((uint32_t)daten[4] << 24) | ((uint32_t)daten[5] << 16) |
                   ((uint32_t)daten[6] << 8) | (uint32_t)daten[7];
    if (xid != g_erwartete_xid) return;

    if (!(daten[236] == 0x63 && daten[237] == 0x82 && daten[238] == 0x53 && daten[239] == 0x63)) return;

    uint8_t yiaddr[4];
    for (int i = 0; i < 4; i++) yiaddr[i] = daten[16 + i];

    int typ = 0;
    int hat_maske = 0, hat_gw = 0, hat_dns = 0, hat_server_id = 0, hat_dns2 = 0, hat_lease = 0;
    uint8_t maske[4] = {0,0,0,0}, gw[4] = {0,0,0,0}, dns[4] = {0,0,0,0}, dns2[4] = {0,0,0,0}, server_id[4] = {0,0,0,0};
    uint32_t lease = 0, t1 = 0, t2 = 0;
    char domain[64]; domain[0] = 0;

    uint32_t pos = DHCP_NACHRICHT_FIXTEIL;
    while (pos < len) {
        uint8_t code = daten[pos];
        if (code == 255) break;
        if (code == 0) { pos++; continue; }
        if (pos + 1 >= len) break;
        uint8_t opt_len = daten[pos + 1];
        if (pos + 2 + opt_len > len) break;
        const uint8_t* wert = daten + pos + 2;

        if (code == 53 && opt_len >= 1) typ = wert[0];
        else if (code == 1 && opt_len >= 4) { for (int i = 0; i < 4; i++) maske[i] = wert[i]; hat_maske = 1; }
        else if (code == 3 && opt_len >= 4) { for (int i = 0; i < 4; i++) gw[i] = wert[i]; hat_gw = 1; }
        else if (code == 6 && opt_len >= 4) {
            for (int i = 0; i < 4; i++) dns[i] = wert[i];
            hat_dns = 1;
            if (opt_len >= 8) { for (int i = 0; i < 4; i++) dns2[i] = wert[4 + i]; hat_dns2 = 1; }
        }
        else if (code == 15 && opt_len >= 1) {
            uint32_t n = opt_len < sizeof(domain) - 1 ? opt_len : sizeof(domain) - 1;
            for (uint32_t i = 0; i < n; i++) { char c = (char)wert[i]; domain[i] = (c >= 32 && c < 127) ? c : '?'; }
            domain[n] = 0;
        }
        else if (code == 51 && opt_len >= 4) { lease = ((uint32_t)wert[0] << 24) | ((uint32_t)wert[1] << 16) | ((uint32_t)wert[2] << 8) | wert[3]; hat_lease = 1; }
        else if (code == 58 && opt_len >= 4) t1 = ((uint32_t)wert[0] << 24) | ((uint32_t)wert[1] << 16) | ((uint32_t)wert[2] << 8) | wert[3];
        else if (code == 59 && opt_len >= 4) t2 = ((uint32_t)wert[0] << 24) | ((uint32_t)wert[1] << 16) | ((uint32_t)wert[2] << 8) | wert[3];
        else if (code == 54 && opt_len >= 4) { for (int i = 0; i < 4; i++) server_id[i] = wert[i]; hat_server_id = 1; }

        pos += (uint32_t)2 + opt_len;
    }

    if (typ != g_warte_typ && !(g_warte_typ == DHCP_TYP_ACK && typ == DHCP_TYP_NAK)) return;

    for (int i = 0; i < 4; i++) g_angebotene_ip[i] = yiaddr[i];
    if (hat_server_id) for (int i = 0; i < 4; i++) g_server_id[i] = server_id[i];
    if (hat_maske) { for (int i = 0; i < 4; i++) g_netzmaske[i] = maske[i]; g_hat_netzmaske = 1; }
    if (hat_gw) { for (int i = 0; i < 4; i++) g_gateway[i] = gw[i]; g_hat_gateway = 1; }
    if (hat_dns) { for (int i = 0; i < 4; i++) g_dns[i] = dns[i]; g_hat_dns = 1; }
    if (hat_dns2) { for (int i = 0; i < 4; i++) g_dns2[i] = dns2[i]; g_hat_dns2 = 1; }
    if (domain[0]) { int i = 0; for (; domain[i]; i++) g_domain[i] = domain[i]; g_domain[i] = 0; }
    if (hat_lease) { g_lease_s = lease; g_t1_s = t1; g_t2_s = t2; g_hat_lease = 1; }

    g_antwort_typ = typ;
    g_antwort_da = 1;
}

/* Kooperativer Betrieb (Aufruf aus einer Hintergrund-Task, siehe programme.c): zwischen den Abfragen die Kernel-Sperre
 * freigeben und die CPU abgeben, damit Desktop/Maus waehrend der (bis zu 6 s langen) Wartezeit weiterlaufen. */
int dhcp_kooperativ = 0;

static int dhcp_ip_gleich(const uint8_t* a, const uint8_t* b) { for (int i = 0; i < 4; i++) if (a[i] != b[i]) return 0; return 1; }

static void dhcp_warte_schritt(void) {
    netdev_poll_alle();
    timer_lebenszeichen();   /* wir warten legitim, kein echter Haenger -- siehe Notbremse in timer.h */
    if (dhcp_kooperativ) {
        int lt = kernel_lock_ganz_freigeben();
        task_yield();
        __asm__ volatile("pause");
        kernel_lock_wieder_holen(lt);
    }
}

/* Ein Durchlauf Discover -> Offer -> Request -> Ack. 1 = ACK erhalten (Werte in g_*, noch NICHT angewendet), 0 = Fehler. */
static int dhcp_runde(struct netdev* dev, uint64_t timeout_ticks, uint8_t server_id_out[4]) {
    if (!dev) return 0;

    uint32_t xid = (uint32_t)(timer_get_ticks() * 2654435761u + 0x9E3779B9u);
    g_erwartete_xid = xid;
    g_hat_netzmaske = g_hat_gateway = g_hat_dns = g_hat_dns2 = 0;
    g_hat_lease = 0; g_domain[0] = 0;

    if (!udp_port_registrieren(DHCP_KLIENT_PORT, dhcp_antwort_handler)) {
        serial_debug_print("[dhcp] Konnte Port 68 nicht registrieren.\n");
        return 0;
    }

    /* ─── Phase 1: DISCOVER -> OFFER ─── */
    uint8_t nachricht[DHCP_FRAME_MAX - 14 - 20 - 8];
    uint32_t nachricht_len = dhcp_discover_bauen(nachricht, xid, dev->mac);

    g_warte_typ = DHCP_TYP_OFFER;
    g_antwort_da = 0;
    dhcp_broadcast_senden(dev, nachricht, (uint16_t)nachricht_len);

    uint64_t start = timer_get_ticks();
    uint64_t halbes_budget = timeout_ticks / 2;   /* Discover und Request teilen sich das Gesamtbudget */
    netzwerk_wegpunkt_setzen("dhcp: warte auf DHCPOFFER");
    uint64_t letzter_versand = start;
    while (timer_get_ticks() - start < halbes_budget && !g_antwort_da) {
        dhcp_warte_schritt();
        /* Pakete gehen gerade nach Link-Aufbau oft verloren: jede Sekunde neu senden */
        if (!g_antwort_da && timer_get_ticks() - letzter_versand >= 100) {
            letzter_versand = timer_get_ticks();
            dhcp_broadcast_senden(dev, nachricht, (uint16_t)nachricht_len);
        }
    }
    if (!g_antwort_da) {
        serial_debug_print("[dhcp] Kein DHCPOFFER erhalten (Timeout).\n");
        udp_port_freigeben(DHCP_KLIENT_PORT);
        g_warte_typ = 0;
        return 0;
    }

    uint8_t angebotene_ip[4], server_id[4];
    for (int i = 0; i < 4; i++) { angebotene_ip[i] = g_angebotene_ip[i]; server_id[i] = g_server_id[i]; }

    /* ─── Phase 2: REQUEST -> ACK/NAK ─── */
    nachricht_len = dhcp_request_bauen(nachricht, xid, dev->mac, angebotene_ip, server_id, 0);

    g_warte_typ = DHCP_TYP_ACK;
    g_antwort_da = 0;
    dhcp_broadcast_senden(dev, nachricht, (uint16_t)nachricht_len);

    start = timer_get_ticks();
    netzwerk_wegpunkt_setzen("dhcp: warte auf DHCPACK");
    letzter_versand = start;
    while (timer_get_ticks() - start < timeout_ticks - halbes_budget && !g_antwort_da) {
        dhcp_warte_schritt();
        if (!g_antwort_da && timer_get_ticks() - letzter_versand >= 100) {
            letzter_versand = timer_get_ticks();
            dhcp_broadcast_senden(dev, nachricht, (uint16_t)nachricht_len);
        }
    }

    udp_port_freigeben(DHCP_KLIENT_PORT);
    g_warte_typ = 0;

    if (!g_antwort_da) {
        serial_debug_print("[dhcp] Keine Antwort auf DHCPREQUEST (Timeout).\n");
        return 0;
    }
    if (g_antwort_typ == DHCP_TYP_NAK) {
        serial_debug_print("[dhcp] Server hat mit DHCPNAK abgelehnt.\n");
        return 0;
    }

    if (!g_hat_netzmaske) { g_netzmaske[0]=255; g_netzmaske[1]=255; g_netzmaske[2]=255; g_netzmaske[3]=0; }   /* /24 als bloße Notreserve, falls der Server sie ausnahmsweise nicht mitschickt */
    if (!g_hat_gateway) { for (int i=0;i<4;i++) g_gateway[i] = server_id[i]; }   /* uebliche Annahme: DHCP-Server ist oft auch das Gateway */
    if (!g_hat_dns) { for (int i=0;i<4;i++) g_dns[i] = g_gateway[i]; }

    for (int i = 0; i < 4; i++) server_id_out[i] = server_id[i];
    return 1;
}

#define DHCP_MAX_RUNDEN 3

static int dhcp_konfigurieren_innen(struct netdev* dev, uint64_t timeout_ticks) {
    for (int runde = 0; runde < DHCP_MAX_RUNDEN; runde++) {
        uint8_t server_id[4];
        if (!dhcp_runde(dev, timeout_ticks, server_id)) return 0;

        /* Adresspruefung (ARP-Probe), bevor die Adresse benutzt wird. "Keine Antwort" heisst nur: keiner hat sich gemeldet. */
        uint8_t angebot[4], beleger[6];
        for (int i = 0; i < 4; i++) angebot[i] = g_angebotene_ip[i];
        int pr = arp_adresse_pruefen(dev, angebot, beleger, dhcp_warte_schritt);
        if (pr == ARP_PRUEFUNG_ABBRUCH) return 0;
        if (pr == ARP_PRUEFUNG_BELEGT) {
            netz_diag("DHCP: angebotene Adresse ist belegt (letztes Byte, MAC-Bytes 4/5 des antwortenden Geraets):", 0, angebot[3],
                      (long)(beleger[4] * 256 + beleger[5]));
            uint8_t nachricht[DHCP_FRAME_MAX - 14 - 20 - 8];
            uint32_t xid = (uint32_t)(timer_get_ticks() * 2654435761u + 0x7F4A7C15u);
            uint32_t n = dhcp_decline_bauen(nachricht, xid, dev->mac, angebot, server_id);
            dhcp_broadcast_senden(dev, nachricht, (uint16_t)n);
            netz_diag("DHCP: DHCPDECLINE an den Server gesendet, neuer Versuch (Durchlauf):", 0, runde + 1, DHCP_MAX_RUNDEN);
            uint64_t t0 = timer_get_ticks();
            while (timer_get_ticks() - t0 < 300) dhcp_warte_schritt();   /* der Server soll die Adresse nicht sofort wieder anbieten */
            continue;
        }
        if (pr == ARP_PRUEFUNG_KEIN_SENDEN)
            netz_diag("DHCP: Adresspruefung nicht moeglich (die Karte hat nichts gesendet), Adresse ohne Pruefung uebernommen", 0, -1, -1);
        else
            netz_diag("DHCP: Adresspruefung ohne Antwort (beweist nicht, dass die Adresse frei ist)", 0, -1, -1);

        if (!g_hat_netzmaske) { g_netzmaske[0]=255; g_netzmaske[1]=255; g_netzmaske[2]=255; g_netzmaske[3]=0; }   /* /24 als bloße Notreserve, falls der Server sie ausnahmsweise nicht mitschickt */
        if (!g_hat_gateway) { for (int i=0;i<4;i++) g_gateway[i] = server_id[i]; }   /* uebliche Annahme: DHCP-Server ist oft auch das Gateway */
        if (!g_hat_dns) { for (int i=0;i<4;i++) g_dns[i] = g_gateway[i]; }

        /* NUR Laufzeit-Konfiguration, bewusst nicht gespeichert — siehe dhcp.h. */
        ip_konfig_setzen(g_angebotene_ip, g_netzmaske, g_gateway, g_dns);
        ip_dns2_setzen(g_hat_dns2 ? g_dns2 : 0);
        ip_quelle_setzen(IP_QUELLE_DHCP);

        memset(&g_lease, 0, sizeof(g_lease));
        g_lease.aktiv = 1;
        g_lease.beginn_tick = timer_get_ticks();
        if (g_hat_lease) {
            g_lease.lease_s = g_lease_s;
            g_lease.t1_s = g_t1_s ? g_t1_s : g_lease_s / 2;
            g_lease.t2_s = g_t2_s ? g_t2_s : (uint32_t)((uint64_t)g_lease_s * 7 / 8);
        }
        for (int i = 0; i < 4; i++) g_lease.server[i] = server_id[i];
        for (int i = 0; i < 63 && g_domain[i]; i++) g_lease.domain[i] = g_domain[i];
        arp_ankuendigen(dev, g_angebotene_ip);
        serial_debug_print("[dhcp] Konfiguration per DHCP erhalten.\n");
        return 1;
    }
    netz_diag("DHCP: alle angebotenen Adressen waren belegt, nichts konfiguriert", 0, DHCP_MAX_RUNDEN, -1);
    return 0;
}

/* Die Antwort-Zustaende oben sind global: nur EIN Lauf gleichzeitig (Start beim Booten, Knopf im Applet und Shell-Befehl duerfen
 * sich nicht gegenseitig die Antwort wegnehmen). Wer waehrenddessen ruft, wartet auf das Ende des laufenden Laufs und meldet
 * dessen Ergebnis (konfiguriert ja/nein). */
int dhcp_konfigurieren(struct netdev* dev, uint64_t timeout_ticks) {
    if (g_dhcp_aktiv) {
        uint64_t w0 = timer_get_ticks();
        while (g_dhcp_aktiv && timer_get_ticks() - w0 < timeout_ticks) dhcp_warte_schritt();
        return ip_konfig_get()->konfiguriert;
    }
    g_dhcp_aktiv = 1;
    int ok = dhcp_konfigurieren_innen(dev, timeout_ticks);
    g_dhcp_aktiv = 0;
    return ok;
}

/* ─── Lease-Erneuerung ─── */
int dhcp_erneuerung_faellig(void) {
    if (!g_lease.aktiv || ip_quelle_get() != IP_QUELLE_DHCP) return 0;
    if (g_lease.lease_s == 0 || g_lease.lease_s == 0xFFFFFFFFu) return 0;   /* kein Ablauf mitgeteilt / unbegrenzt */
    uint64_t jetzt = timer_get_ticks();
    if (jetzt < g_lease.beginn_tick + (uint64_t)g_lease.t1_s * 100) return 0;
    if (jetzt < g_lease.naechster_versuch_tick) return 0;
    return 1;
}

/* Verlaengerung per Broadcast-REQUEST mit ciaddr (RFC 2131: RENEWING/REBINDING; ein Unicast an den Server braucht ARP und waere
 * bei Ausfall des Servers ohnehin zu einem Broadcast geworden). Die Adresse bleibt in JEDEM Fall in Benutzung -- auch nach NAK
 * oder Ablauf; das wird in "Details >>" ehrlich gemeldet. 1 = verlaengert, 0 = keine Antwort / Abbruch, -1 = NAK. */
int dhcp_erneuern(struct netdev* dev, uint64_t timeout_ticks) {
    if (!dev || !g_lease.aktiv || g_dhcp_aktiv) return 0;
    g_dhcp_aktiv = 1;
    const struct ip_konfig* k = ip_konfig_get();
    uint8_t meine_ip[4];
    for (int i = 0; i < 4; i++) meine_ip[i] = k->ip[i];

    int ergebnis = 0;
    uint32_t xid = (uint32_t)(timer_get_ticks() * 2654435761u + 0x51ED270Bu);
    g_erwartete_xid = xid;
    g_hat_lease = 0;
    if (udp_port_registrieren(DHCP_KLIENT_PORT, dhcp_antwort_handler)) {
        uint8_t nachricht[DHCP_FRAME_MAX - 14 - 20 - 8];
        uint32_t n = dhcp_request_bauen(nachricht, xid, dev->mac, meine_ip, g_lease.server, meine_ip);
        g_warte_typ = DHCP_TYP_ACK;
        g_antwort_da = 0;
        dhcp_broadcast_senden(dev, nachricht, (uint16_t)n);
        uint64_t start = timer_get_ticks(), letzter = start;
        netzwerk_wegpunkt_setzen("dhcp: warte auf DHCPACK (Verlaengerung)");
        while (timer_get_ticks() - start < timeout_ticks && !g_antwort_da) {
            dhcp_warte_schritt();
            if (!g_antwort_da && timer_get_ticks() - letzter >= 100) {
                letzter = timer_get_ticks();
                dhcp_broadcast_senden(dev, nachricht, (uint16_t)n);
            }
        }
        g_warte_typ = 0;
        udp_port_freigeben(DHCP_KLIENT_PORT);
        if (g_antwort_da) ergebnis = (g_antwort_typ == DHCP_TYP_NAK) ? -1 : 1;
    } else {
        netz_diag("DHCP: Verlaengerung nicht moeglich, Port 68 belegt", 0, -1, -1);
    }

    uint64_t jetzt = timer_get_ticks();
    static int fehl_gemeldet = 0;
    if (ergebnis == 1 && !dhcp_ip_gleich(g_angebotene_ip, meine_ip)) {
        netz_diag("DHCP: Server bietet bei der Verlaengerung eine andere Adresse an (letztes Byte); bisherige bleibt in Benutzung:", 0, g_angebotene_ip[3], -1);
        ergebnis = 0;
    }
    if (ergebnis == 1) {
        g_lease.beginn_tick = jetzt;
        if (g_hat_lease) {
            g_lease.lease_s = g_lease_s;
            g_lease.t1_s = g_t1_s ? g_t1_s : g_lease_s / 2;
            g_lease.t2_s = g_t2_s ? g_t2_s : (uint32_t)((uint64_t)g_lease_s * 7 / 8);
        }
        g_lease.erneuerungen++;
        g_lease.abgelaufen_gemeldet = 0;
        g_lease.naechster_versuch_tick = 0;
        fehl_gemeldet = 0;
        netz_diag("DHCP: Lease verlaengert, Dauer in Sekunden / Erneuerungen bisher:", 0, (long)g_lease.lease_s, g_lease.erneuerungen);
    } else {
        g_lease.naechster_versuch_tick = jetzt + (ergebnis == -1 ? 30000 : 6000);
        if (!fehl_gemeldet) {
            fehl_gemeldet = 1;
            netz_diag(ergebnis == -1 ? "DHCP: Server hat die Verlaengerung abgelehnt (NAK); Adresse bleibt in Benutzung"
                                     : "DHCP: Verlaengerung ohne Antwort; Adresse bleibt in Benutzung, naechster Versuch in 60 s", 0, -1, -1);
        }
        if (g_lease.lease_s && g_lease.lease_s != 0xFFFFFFFFu && !g_lease.abgelaufen_gemeldet &&
            jetzt >= g_lease.beginn_tick + (uint64_t)g_lease.lease_s * 100) {
            g_lease.abgelaufen_gemeldet = 1;
            netz_diag("DHCP: Lease abgelaufen; Adresse bleibt trotzdem in Benutzung", 0, -1, -1);
        }
    }
    g_dhcp_aktiv = 0;
    return ergebnis;
}
