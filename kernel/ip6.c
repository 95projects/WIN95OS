/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "ip6.h"
#include "eth.h"
#include "netorder.h"
#include "timer.h"
#include "netdev.h"
#include "tcp.h"
#include "string.h"
#include "serial.h"
#include "config.h"

extern void serial_debug_print(const char* s);
extern void timer_lebenszeichen(void);
extern int  netdev_bg_abbruch(void);

#define ICMP6_NS   135
#define ICMP6_NA   136
#define ICMP6_RS   133
#define ICMP6_RA   134
#define ICMP6_ECHO_ANFRAGE 128
#define ICMP6_ECHO_ANTWORT 129

#define NACHBARN 16
struct nachbar { uint8_t ip[16]; uint8_t mac[6]; uint64_t ablauf; int belegt; };
static struct nachbar g_nb[NACHBARN];

static uint8_t g_ll[16];
static int     g_ll_ok = 0;
static uint8_t g_glob[16];
static int     g_glob_ok = 0;
static uint8_t g_praefix[8];
static uint8_t g_router[16];
static int     g_router_ok = 0;
static uint64_t g_router_ablauf = 0;
static uint64_t g_rs_gesperrt_bis = 0;
static uint8_t g_mac[6];
static struct netdev* g_dev = 0;
static volatile int g_echo_da = 0;
static uint16_t g_echo_id = 0x6a6a, g_echo_seq = 0;

struct ip6_kopf {
    uint32_t vtf;
    uint16_t laenge;
    uint8_t  next, hop;
    uint8_t  quell[16];
    uint8_t  ziel[16];
} __attribute__((packed));

static int gleich16(const uint8_t* a, const uint8_t* b) { for (int i = 0; i < 16; i++) if (a[i] != b[i]) return 0; return 1; }
int ip6_ist_linklokal(const uint8_t a[16]) { return a[0] == 0xfe && (a[1] & 0xc0) == 0x80; }
static int ist_multicast(const uint8_t* a) { return a[0] == 0xff; }

void ip6_init(void) {
    memset(g_nb, 0, sizeof(g_nb)); g_ll_ok = g_glob_ok = g_router_ok = 0; g_dev = 0;
}

static void eigene_ll_setzen(struct netdev* dev) {
    if (g_ll_ok && g_dev == dev) return;
    g_dev = dev;
    for (int i = 0; i < 6; i++) g_mac[i] = dev->mac[i];
    memset(g_ll, 0, 16); g_ll[0] = 0xfe; g_ll[1] = 0x80;
    g_ll[8] = g_mac[0] ^ 2; g_ll[9] = g_mac[1]; g_ll[10] = g_mac[2]; g_ll[11] = 0xff; g_ll[12] = 0xfe;
    g_ll[13] = g_mac[3]; g_ll[14] = g_mac[4]; g_ll[15] = g_mac[5];
    g_ll_ok = 1;
}

int ip6_bereit(void) { return g_glob_ok && g_router_ok; }
int ip6_eigene_adresse(int global, uint8_t out[16]) {
    if (global) {
        if (!g_glob_ok) return 0;
        memcpy(out, g_glob, 16); return 1;
    }
    if (!g_ll_ok) return 0;
    memcpy(out, g_ll, 16); return 1;
}
int ip6_router(uint8_t out[16]) { if (!g_router_ok) return 0; memcpy(out, g_router, 16); return 1; }

uint16_t ip6_pseudo_pruefsumme(const uint8_t quell[16], const uint8_t ziel[16], uint8_t proto, const void* daten, uint32_t laenge) {
    uint32_t s = 0;
    for (int i = 0; i < 16; i += 2) s += (uint32_t)((quell[i] << 8) | quell[i + 1]);
    for (int i = 0; i < 16; i += 2) s += (uint32_t)((ziel[i] << 8) | ziel[i + 1]);
    s += (laenge >> 16) + (laenge & 0xffff);
    s += proto;
    const uint8_t* p = (const uint8_t*)daten; uint32_t n = laenge;
    while (n > 1) { s += (uint32_t)((p[0] << 8) | p[1]); p += 2; n -= 2; }
    if (n) s += (uint32_t)(p[0] << 8);
    while (s >> 16) s = (s & 0xffff) + (s >> 16);
    uint16_t r = (uint16_t)~s;
    return r ? r : 0xffff;   /* nur bei UDP noetig; fuer TCP/ICMPv6 ist 0xffff dasselbe wie 0 in Einerkomplement */
}

void ip6_quelladresse_waehlen(const uint8_t ziel[16], uint8_t out[16]) {
    if (ip6_ist_linklokal(ziel) || ist_multicast(ziel) || !g_glob_ok) memcpy(out, g_ll, 16); else memcpy(out, g_glob, 16);
}

/* ───── Nachbarn ───── */
static struct nachbar* nb_suchen(const uint8_t ip[16]) {
    uint64_t jetzt = timer_get_ticks();
    for (int i = 0; i < NACHBARN; i++) if (g_nb[i].belegt && gleich16(g_nb[i].ip, ip) && g_nb[i].ablauf > jetzt) return &g_nb[i];
    return 0;
}
static void nb_eintragen(const uint8_t ip[16], const uint8_t mac[6]) {
    struct nachbar* z = 0;
    for (int i = 0; i < NACHBARN; i++) if (g_nb[i].belegt && gleich16(g_nb[i].ip, ip)) { z = &g_nb[i]; break; }
    if (!z) for (int i = 0; i < NACHBARN; i++) if (!g_nb[i].belegt) { z = &g_nb[i]; break; }
    if (!z) { z = &g_nb[0]; for (int i = 1; i < NACHBARN; i++) if (g_nb[i].ablauf < z->ablauf) z = &g_nb[i]; }
    memcpy(z->ip, ip, 16); memcpy(z->mac, mac, 6); z->ablauf = timer_get_ticks() + 30u * 100u * 10u; z->belegt = 1;   /* 5 Minuten */
}

/* ICMPv6-Nachricht (mit Pruefsumme) senden; ziel_mac optional (sonst Multicast-MAC aus der Zieladresse). Hop-Limit 255 (ND) oder 64. */
static int ip6_roh_senden(struct netdev* dev, const uint8_t quell[16], const uint8_t ziel[16], uint8_t proto, uint8_t hop,
                          const uint8_t* mac, const void* nutzlast, uint16_t laenge) {
    uint8_t puf[sizeof(struct ip6_kopf) + IP6_MAX_NUTZLAST];
    if (laenge > IP6_MAX_NUTZLAST) return 0;
    struct ip6_kopf* h = (struct ip6_kopf*)puf;
    h->vtf = htonl(0x60000000u); h->laenge = htons(laenge); h->next = proto; h->hop = hop;
    memcpy(h->quell, quell, 16); memcpy(h->ziel, ziel, 16);
    memcpy(puf + sizeof(*h), nutzlast, laenge);
    uint8_t m[6];
    if (mac) memcpy(m, mac, 6);
    else if (ist_multicast(ziel)) { m[0] = 0x33; m[1] = 0x33; m[2] = ziel[12]; m[3] = ziel[13]; m[4] = ziel[14]; m[5] = ziel[15]; }
    else return 0;
    return eth_senden_mac(dev, m, ETH_TYPE_IPV6, puf, (uint16_t)(sizeof(*h) + laenge));
}

static int icmp6_senden(struct netdev* dev, const uint8_t quell[16], const uint8_t ziel[16], uint8_t hop, const uint8_t* mac, uint8_t* nachricht, uint16_t laenge) {
    nachricht[2] = nachricht[3] = 0;
    uint16_t s = ip6_pseudo_pruefsumme(quell, ziel, IP6_PROTO_ICMPV6, nachricht, laenge);
    nachricht[2] = (uint8_t)(s >> 8); nachricht[3] = (uint8_t)s;
    return ip6_roh_senden(dev, quell, ziel, IP6_PROTO_ICMPV6, hop, mac, nachricht, laenge);
}

static void ns_senden(struct netdev* dev, const uint8_t ziel[16]) {
    uint8_t m[32]; memset(m, 0, sizeof(m));
    m[0] = ICMP6_NS; memcpy(m + 8, ziel, 16);
    m[24] = 1; m[25] = 1; memcpy(m + 26, g_mac, 6);   /* Option: Quell-Linkadresse */
    uint8_t dst[16] = { 0xff, 0x02, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0xff, ziel[13], ziel[14], ziel[15] };
    uint8_t src[16]; ip6_quelladresse_waehlen(ziel, src);
    if (!g_glob_ok || ip6_ist_linklokal(ziel)) memcpy(src, g_ll, 16);
    icmp6_senden(dev, src, dst, 255, 0, m, 32);
}

static int nachbar_aufloesen(struct netdev* dev, const uint8_t ip[16], uint8_t mac[6]) {
    struct nachbar* n = nb_suchen(ip);
    if (n) { memcpy(mac, n->mac, 6); return 1; }
    for (int versuch = 0; versuch < 3; versuch++) {
        ns_senden(dev, ip);
        uint64_t t0 = timer_get_ticks();
        while (timer_get_ticks() - t0 < 80) {
            netdev_poll_alle(); timer_lebenszeichen();
            n = nb_suchen(ip);
            if (n) { memcpy(mac, n->mac, 6); return 1; }
            if (netdev_bg_abbruch()) return 0;
        }
    }
    return 0;
}

/* ───── Senden ───── */
int ip6_senden(struct netdev* dev, const uint8_t ziel[16], uint8_t proto, const void* nutzlast, uint16_t laenge) {
    if (!dev) return 0;
    eigene_ll_setzen(dev);
    uint8_t quell[16]; ip6_quelladresse_waehlen(ziel, quell);
    const uint8_t* sprung = ziel;
    if (!ip6_ist_linklokal(ziel)) {
        int im_netz = g_glob_ok;
        for (int i = 0; i < 8 && im_netz; i++) if (ziel[i] != g_praefix[i]) im_netz = 0;
        if (!im_netz) {
            if (!g_router_ok) { serial_debug_print("[ip6] kein Router, Senden abgebrochen.\n"); return 0; }
            sprung = g_router;
        }
    }
    uint8_t mac[6];
    if (!nachbar_aufloesen(dev, sprung, mac)) { serial_debug_print("[ip6] Nachbar nicht aufgeloest.\n"); return 0; }
    return ip6_roh_senden(dev, quell, ziel, proto, 64, mac, nutzlast, laenge);
}

int ip6_bereit_machen(struct netdev* dev) {
    if (!dev) return 0;
    eigene_ll_setzen(dev);
    if (g_glob_ok && g_router_ok) return 1;
    if (timer_get_ticks() < g_rs_gesperrt_bis) return 0;
    uint8_t m[16]; memset(m, 0, sizeof(m));
    m[0] = ICMP6_RS; m[8] = 1; m[9] = 1; memcpy(m + 10, g_mac, 6);
    uint8_t alle_router[16] = { 0xff, 0x02, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2 };
    for (int versuch = 0; versuch < 2; versuch++) {
        icmp6_senden(dev, g_ll, alle_router, 255, 0, m, 16);
        uint64_t t0 = timer_get_ticks();
        while (timer_get_ticks() - t0 < 50) {
            netdev_poll_alle(); timer_lebenszeichen();
            if (g_glob_ok && g_router_ok) return 1;
            if (netdev_bg_abbruch()) return 0;
        }
    }
    g_rs_gesperrt_bis = timer_get_ticks() + 30000;   /* kein IPv6 im Netz: 5 Minuten nicht erneut warten */
    return g_glob_ok && g_router_ok;
}

/* ───── Empfangen ───── */
static void ra_auswerten(const uint8_t* quell, const uint8_t* m, uint16_t n, const uint8_t quell_mac[6]) {
    if (n < 16) return;
    uint16_t lebensdauer = (uint16_t)((m[6] << 8) | m[7]);
    uint8_t smac[6]; int hat_mac = 0;
    uint16_t i = 16;
    uint8_t praefix[16]; int hat_praefix = 0;
    while (i + 2 <= n) {
        uint8_t art = m[i], l = m[i + 1];
        if (!l || i + (uint16_t)l * 8 > n) break;
        if (art == 1 && l == 1) { memcpy(smac, m + i + 2, 6); hat_mac = 1; }
        else if (art == 3 && l == 4 && m[i + 2] == 64 && (m[i + 3] & 0x40)) { memcpy(praefix, m + i + 16, 16); hat_praefix = 1; }
        i += (uint16_t)(l * 8);
    }
    if (!hat_mac) memcpy(smac, quell_mac, 6);
    nb_eintragen(quell, smac);
    if (lebensdauer) { memcpy(g_router, quell, 16); g_router_ok = 1; g_router_ablauf = timer_get_ticks() + (uint64_t)lebensdauer * 100u; }
    else if (g_router_ok && gleich16(g_router, quell)) g_router_ok = 0;
    if (hat_praefix) {
        memcpy(g_praefix, praefix, 8);
        memcpy(g_glob, praefix, 8);
        g_glob[8] = g_mac[0] ^ 2; g_glob[9] = g_mac[1]; g_glob[10] = g_mac[2]; g_glob[11] = 0xff; g_glob[12] = 0xfe;
        g_glob[13] = g_mac[3]; g_glob[14] = g_mac[4]; g_glob[15] = g_mac[5];
        g_glob_ok = 1;
    }
}

static void icmp6_empfangen(struct netdev* dev, const uint8_t* quell, const uint8_t* ziel, uint8_t hop, const uint8_t* m, uint16_t n, const uint8_t quell_mac[6]) {
    if (n < 4) return;
    if (ip6_pseudo_pruefsumme(quell, ziel, IP6_PROTO_ICMPV6, m, n) != 0xffff) {
        /* Einerkomplement: gueltig, wenn die Summe ueber alles (inkl. Pruefsumme) 0xffff ergibt, d.h. ~summe == 0 -> hier als 0xffff geliefert */
        return;
    }
    switch (m[0]) {
        case ICMP6_NS: {
            if (n < 24 || hop != 255) return;
            const uint8_t* ziel_adr = m + 8;
            int fuer_uns = (g_ll_ok && gleich16(ziel_adr, g_ll)) || (g_glob_ok && gleich16(ziel_adr, g_glob));
            /* Quell-Linkadresse lernen (nur bei bestimmter Absenderadresse) */
            int unbestimmt = 1; for (int i = 0; i < 16; i++) if (quell[i]) unbestimmt = 0;
            for (uint16_t i = 24; i + 8 <= n && !unbestimmt; ) { uint8_t l = m[i + 1]; if (!l) break; if (m[i] == 1 && l == 1) { nb_eintragen(quell, m + i + 2); break; } i += (uint16_t)(l * 8); }
            if (!fuer_uns || unbestimmt) return;
            uint8_t a[32]; memset(a, 0, sizeof(a));
            a[0] = ICMP6_NA; a[4] = 0x60;   /* Solicited + Override */
            memcpy(a + 8, ziel_adr, 16); a[24] = 2; a[25] = 1; memcpy(a + 26, g_mac, 6);
            icmp6_senden(dev, ziel_adr, quell, 255, quell_mac, a, 32);
            break;
        }
        case ICMP6_NA: {
            if (n < 24) return;
            const uint8_t* adr = m + 8;
            for (uint16_t i = 24; i + 8 <= n; ) { uint8_t l = m[i + 1]; if (!l) break; if (m[i] == 2 && l == 1) { nb_eintragen(adr, m + i + 2); return; } i += (uint16_t)(l * 8); }
            nb_eintragen(adr, quell_mac);
            break;
        }
        case ICMP6_RA:
            if (hop == 255 && ip6_ist_linklokal(quell)) ra_auswerten(quell, m, n, quell_mac);
            break;
        case ICMP6_ECHO_ANFRAGE: {
            if (n < 8 || n > IP6_MAX_NUTZLAST) return;
            uint8_t a[IP6_MAX_NUTZLAST]; memcpy(a, m, n); a[0] = ICMP6_ECHO_ANTWORT;
            uint8_t src[16]; if (ist_multicast(ziel)) ip6_quelladresse_waehlen(quell, src); else memcpy(src, ziel, 16);
            nb_eintragen(quell, quell_mac);
            icmp6_senden(dev, src, quell, 64, quell_mac, a, n);
            break;
        }
        case ICMP6_ECHO_ANTWORT:
            if (n >= 8 && m[4] == (g_echo_id >> 8) && m[5] == (g_echo_id & 0xff)) g_echo_da = 1;
            break;
        default: break;
    }
}

void ip6_empfangen(struct netdev* dev, const uint8_t* data, uint16_t len, const uint8_t quell_mac[6]) {
    if (len < sizeof(struct ip6_kopf)) return;
    const struct ip6_kopf* h = (const struct ip6_kopf*)data;
    if ((ntohl(h->vtf) >> 28) != 6) return;
    eigene_ll_setzen(dev);
    uint16_t pl = ntohs(h->laenge);
    if ((uint32_t)pl + sizeof(*h) > len) return;
    const uint8_t* nutz = data + sizeof(*h);
    /* An uns? (eigene Adresse, alle Knoten ff02::1, Solicited-Node-Multicast ff02::1:ffXX:XXXX unserer Adressen) */
    int an_uns = gleich16(h->ziel, g_ll) || (g_glob_ok && gleich16(h->ziel, g_glob));
    if (!an_uns && ist_multicast(h->ziel)) {
        if (h->ziel[1] == 2 && h->ziel[15] == 1 && !h->ziel[2] && !h->ziel[14]) an_uns = 1;   /* ff02::1 */
        else if (h->ziel[1] == 2 && h->ziel[11] == 1 && h->ziel[12] == 0xff && h->ziel[13] == g_mac[3] && h->ziel[14] == g_mac[4] && h->ziel[15] == g_mac[5]) an_uns = 1;
    }
    if (!an_uns) return;
    switch (h->next) {
        case IP6_PROTO_ICMPV6: icmp6_empfangen(dev, h->quell, h->ziel, h->hop, nutz, pl, quell_mac); break;
        case IP6_PROTO_TCP:    tcp_empfangen6(dev, h->quell, h->ziel, nutz, pl); break;
        default: break;   /* Erweiterungsheader, UDP usw.: nicht unterstuetzt */
    }
}

int ip6_ping(struct netdev* dev, const uint8_t ziel[16], uint32_t timeout_ticks) {
    uint8_t m[16]; memset(m, 0, sizeof(m));
    m[0] = ICMP6_ECHO_ANFRAGE; m[4] = (uint8_t)(g_echo_id >> 8); m[5] = (uint8_t)g_echo_id; m[7] = (uint8_t)++g_echo_seq;
    memcpy(m + 8, "Win95OS!", 8);
    g_echo_da = 0;
    uint8_t quell[16]; eigene_ll_setzen(dev); ip6_quelladresse_waehlen(ziel, quell);
    uint8_t mac[6], mac_ok = 0;
    const uint8_t* sprung = ziel;
    int im_netz = ip6_ist_linklokal(ziel);
    if (!im_netz && g_glob_ok) { im_netz = 1; for (int i = 0; i < 8; i++) if (ziel[i] != g_praefix[i]) im_netz = 0; }
    if (!im_netz) { if (!g_router_ok) return 0; sprung = g_router; }
    if (nachbar_aufloesen(dev, sprung, mac)) mac_ok = 1;
    if (!mac_ok) return 0;
    icmp6_senden(dev, quell, ziel, 64, mac, m, 16);
    uint64_t t0 = timer_get_ticks();
    while (timer_get_ticks() - t0 < timeout_ticks) { netdev_poll_alle(); timer_lebenszeichen(); if (g_echo_da) return 1; if (netdev_bg_abbruch()) return 0; }
    return 0;
}

/* ───── Text ───── */
static int hexw(char c) { if (c >= '0' && c <= '9') return c - '0'; if (c >= 'a' && c <= 'f') return c - 'a' + 10; if (c >= 'A' && c <= 'F') return c - 'A' + 10; return -1; }
int ip6_aus_text(const char* t, uint8_t out[16]) {
    uint16_t w[8]; int n = 0, luecke = -1;
    int i = 0;
    if (t[0] == ':' && t[1] == ':') { luecke = 0; i = 2; if (!t[i]) { memset(out, 0, 16); return 1; } }
    else if (t[0] == ':') return 0;
    while (t[i]) {
        if (n >= 8) return 0;
        int v = 0, z = 0, h;
        while ((h = hexw(t[i])) >= 0) { v = v * 16 + h; if (++z > 4) return 0; i++; }
        if (!z) return 0;
        w[n++] = (uint16_t)v;
        if (!t[i]) break;
        if (t[i] != ':') return 0;
        i++;
        if (t[i] == ':') { if (luecke >= 0) return 0; luecke = n; i++; if (!t[i]) break; }
        else if (!t[i]) return 0;
    }
    if (luecke < 0 && n != 8) return 0;
    if (luecke >= 0 && n > 7) return 0;
    uint16_t f[8]; memset(f, 0, sizeof(f));
    if (luecke < 0) for (int k = 0; k < 8; k++) f[k] = w[k];
    else { for (int k = 0; k < luecke; k++) f[k] = w[k]; int rest = n - luecke; for (int k = 0; k < rest; k++) f[8 - rest + k] = w[luecke + k]; }
    for (int k = 0; k < 8; k++) { out[2 * k] = (uint8_t)(f[k] >> 8); out[2 * k + 1] = (uint8_t)f[k]; }
    return 1;
}
void ip6_zu_text(const uint8_t a[16], char* out, int max) {
    uint16_t w[8]; for (int k = 0; k < 8; k++) w[k] = (uint16_t)((a[2 * k] << 8) | a[2 * k + 1]);
    int bs = -1, bl = 0;
    for (int k = 0; k < 8; ) { if (w[k]) { k++; continue; } int j = k; while (j < 8 && !w[j]) j++; if (j - k > bl && j - k >= 2) { bs = k; bl = j - k; } k = j; }
    int p = 0;
    for (int k = 0; k < 8 && p < max - 6; ) {
        if (k == bs) { out[p++] = ':'; if (k + bl == 8) out[p++] = ':'; k += bl; continue; }
        if (k > 0 && !(bs >= 0 && k == bs + bl)) out[p++] = ':';
        char t[5]; int tn = 0; uint16_t v = w[k]; if (!v) t[tn++] = '0'; while (v) { int d = v & 15; t[tn++] = (char)(d < 10 ? '0' + d : 'a' + d - 10); v >>= 4; }
        while (tn) out[p++] = t[--tn];
        k++;
    }
    out[p] = 0;
}
