/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "dns.h"
#include "udp.h"
#include "ip.h"
#include "netorder.h"
#include "string.h"
#include "serial.h"
#include "timer.h"
#include "http.h"
#include "heap.h"
#include "eth.h"
#include "ip6.h"

#define DNS_PORT 53
#define DNS_LOKALER_PORT 33433   /* fest statt ephemeral-inkrementierend —
                                   * reicht, weil dns_aufloesen() immer
                                   * blockierend ist: nie zwei Anfragen
                                   * gleichzeitig unterwegs (wie arp/icmp). */
#define DNS_TIMEOUT_TICKS 300    /* 3s bei 100 Hz */

#define DNS_CACHE_GROESSE 64
#define DNS_HOSTNAME_MAXLEN 63   /* wie ARP-Tabelle: einfaches Ersetzungsschema statt LRU */
#define DNS_CACHE_TTL_TICKS (300u * 100u)   /* 5 Minuten, unabhaengig von der echten Antwort-TTL — siehe Kommentar unten */

struct dns_header {
    uint16_t id;
    uint16_t flags;
    uint16_t qdcount;
    uint16_t ancount;
    uint16_t nscount;
    uint16_t arcount;
} __attribute__((packed));

#define DNS_FLAG_RD (1u << 8)   /* Recursion Desired, im flags-Feld vor htons() */
#define DNS_QTYPE_A  1
#define DNS_QTYPE_AAAA 28
#define DNS_QCLASS_IN 1

struct dns_cache_eintrag {
    char     hostname[DNS_HOSTNAME_MAXLEN + 1];
    uint8_t  ip[4];
    uint64_t ablauf_ticks;
    int      belegt;
};

static volatile int g_dns_besetzt = 0;
static struct dns_cache_eintrag g_cache[DNS_CACHE_GROESSE];
static uint16_t g_naechste_id = 1;

/* Antwort-Polling-Zustand, analog zu icmp.c — kein Callback nach
 * aussen, dns_aufloesen() blockiert selbst per netdev_poll_alle(). */
static volatile int g_warte_auf_antwort = 0;
static uint16_t     g_erwartete_id = 0;
static volatile int g_antwort_da = 0;
static int          g_antwort_erfolg = 0;
static uint8_t      g_antwort_ip[4];
static uint8_t      g_antwort_ip6[16];
static uint16_t     g_erwartet_typ = DNS_QTYPE_A;   /* 1 = A, 28 = AAAA */

void dns_init(void) {
    memset(g_cache, 0, sizeof(g_cache));
    g_warte_auf_antwort = 0;
}

static struct dns_cache_eintrag* cache_suchen(const char* hostname) {
    uint64_t jetzt = timer_get_ticks();
    for (int i = 0; i < DNS_CACHE_GROESSE; i++) {
        if (!g_cache[i].belegt) continue;
        if (g_cache[i].ablauf_ticks < jetzt) { g_cache[i].belegt = 0; continue; }
        if (strcmp(g_cache[i].hostname, hostname) == 0) return &g_cache[i];
    }
    return 0;
}

static void cache_eintragen(const char* hostname, const uint8_t ip[4]) {
    struct dns_cache_eintrag* ziel = cache_suchen(hostname);
    if (!ziel) {
        for (int i = 0; i < DNS_CACHE_GROESSE; i++) {
            if (!g_cache[i].belegt) { ziel = &g_cache[i]; break; }
        }
        if (!ziel) { static int rr = 0; ziel = &g_cache[rr++ % DNS_CACHE_GROESSE]; }   /* voll — aeltesten Slot (Index 0) verdraengen, wie eth.c's ARP-Tabelle */
    }
    int len = (int)strlen(hostname);
    if (len > DNS_HOSTNAME_MAXLEN) len = DNS_HOSTNAME_MAXLEN;
    memcpy(ziel->hostname, hostname, (uint32_t)len);
    ziel->hostname[len] = 0;
    for (int i = 0; i < 4; i++) ziel->ip[i] = ip[i];
    ziel->ablauf_ticks = timer_get_ticks() + DNS_CACHE_TTL_TICKS;
    ziel->belegt = 1;
}

/* Hostname (z.B. "example.com") in DNS-Label-Kodierung schreiben:
 * ein Laengenbyte pro Teilstueck, mit 0x00 abgeschlossen. Gibt die
 * Anzahl geschriebener Bytes zurueck, oder 0 bei einem zu langen
 * Namen/Label (63 Byte Maximum pro Label, DNS-Spezifikation). */
static int name_kodieren(const char* hostname, uint8_t* out, uint32_t out_max) {
    uint32_t pos = 0;
    const char* label_start = hostname;

    while (1) {
        const char* p = label_start;
        while (*p && *p != '.') p++;
        uint32_t label_len = (uint32_t)(p - label_start);
        if (label_len == 0 || label_len > 63) return 0;
        if (pos + 1 + label_len + 1 > out_max) return 0;   /* +1 Laengenbyte, +1 abschliessende Null */

        out[pos++] = (uint8_t)label_len;
        memcpy(out + pos, label_start, label_len);
        pos += label_len;

        if (*p == 0) break;
        label_start = p + 1;
    }
    out[pos++] = 0;   /* Wurzel-Label */
    return (int)pos;
}

/* Ein NAME-Feld in einer Antwort ueberspringen (Frage- oder
 * Ressourcen-Eintrag) — behandelt DNS-Kompression (ein Zeiger, oberste
 * zwei Bits 11, zeigt auf eine frueher im Paket schon vorhandene
 * Namensdarstellung). Gibt die Anzahl der in DIESEM Feld verbrauchten
 * Bytes zurueck (ein Zeiger ist immer genau 2 Byte lang, unabhaengig
 * davon, wie lang der Name ist, auf den er zeigt — wir muessen den
 * Namen selbst nie auflösen, nur wissen, wo das naechste Feld
 * anfaengt). 0 bei einem beschaedigten/zu kurzen Paket. */
static int name_ueberspringen(const uint8_t* paket, uint32_t paket_len, uint32_t offset) {
    uint32_t start = offset;
    while (offset < paket_len) {
        uint8_t laenge = paket[offset];
        if ((laenge & 0xC0) == 0xC0) {
            if (offset + 2 > paket_len) return 0;
            return (int)(offset + 2 - start);
        }
        if (laenge == 0) {
            return (int)(offset + 1 - start);
        }
        offset += 1 + laenge;
    }
    return 0;
}

/* Diagnose (unter "Details >>"): was kam wirklich an? */
static volatile uint32_t g_dns_h_alle, g_dns_h_spaet, g_dns_h_falsche_id;
static volatile uint32_t g_dns_h_rcode, g_dns_h_ancount, g_dns_h_len, g_dns_h_flags;

static void dns_antwort_handler(const uint8_t quell_ip[4], uint16_t quell_port,
                                const uint8_t* daten, uint16_t len) {
    (void)quell_ip; (void)quell_port;
    g_dns_h_alle++;
    if (!g_warte_auf_antwort) { g_dns_h_spaet++; return; }
    if (len < sizeof(struct dns_header)) return;

    const struct dns_header* hdr = (const struct dns_header*)daten;
    if (ntohs(hdr->id) != g_erwartete_id) { g_dns_h_falsche_id++; return; }   /* nicht unsere Anfrage — z.B. verspaetete alte Antwort */

    uint16_t flags = ntohs(hdr->flags);
    uint8_t rcode = (uint8_t)(flags & 0x0F);
    uint16_t ancount = ntohs(hdr->ancount);
    g_dns_h_rcode = rcode; g_dns_h_ancount = ancount; g_dns_h_len = len; g_dns_h_flags = flags;

    if (rcode != 0 || ancount == 0) {
        g_antwort_erfolg = 0;
        g_antwort_da = 1;
        return;
    }

    /* Ueber die Fragen hinweg zum Antwortbereich springen. QDCOUNT
     * ist bei uns immer 1 (wir stellen genau eine Frage). */
    uint32_t offset = sizeof(struct dns_header);
    uint16_t qdcount = ntohs(hdr->qdcount);
    for (int i = 0; i < qdcount; i++) {
        int verbraucht = name_ueberspringen(daten, len, offset);
        if (verbraucht == 0 || offset + (uint32_t)verbraucht + 4 > len) return;
        offset += (uint32_t)verbraucht + 4;   /* +4 = QTYPE(2) + QCLASS(2) */
    }

    /* Antworten durchgehen, bis ein A-Record (Typ 1) gefunden ist —
     * CNAME-Ketten (Typ 5) werden uebersprungen, nicht aufgeloest
     * (Plan-Umfang: "nur A-Records"). Reicht fuer die allermeisten
     * Domains, aber nicht fuer reine CNAME-ohne-A-Antworten. */
    for (int i = 0; i < ancount; i++) {
        int verbraucht = name_ueberspringen(daten, len, offset);
        if (verbraucht == 0) return;
        offset += (uint32_t)verbraucht;
        if (offset + 10 > len) return;   /* TYPE(2)+CLASS(2)+TTL(4)+RDLENGTH(2) */

        uint16_t typ = (uint16_t)((daten[offset] << 8) | daten[offset + 1]);
        uint16_t rdlength = (uint16_t)((daten[offset + 8] << 8) | daten[offset + 9]);
        offset += 10;
        if (offset + rdlength > len) return;

        if (typ == DNS_QTYPE_AAAA && g_erwartet_typ == DNS_QTYPE_AAAA && rdlength == 16) {
            for (int b = 0; b < 16; b++) g_antwort_ip6[b] = daten[offset + (uint32_t)b];
            g_antwort_erfolg = 1;
            g_antwort_da = 1;
            return;
        }
        if (typ == DNS_QTYPE_A && g_erwartet_typ == DNS_QTYPE_A && rdlength == 4) {
            for (int b = 0; b < 4; b++) g_antwort_ip[b] = daten[offset + (uint32_t)b];
            g_antwort_erfolg = 1;
            g_antwort_da = 1;
            return;
        }
        offset += rdlength;
    }

    g_antwort_erfolg = 0;
    g_antwort_da = 1;
}

/* Ein Aufloesungsversuch ueber alle Server. *empfang_tot = 1, wenn etwas gesendet wurde, waehrend der ganzen Wartezeit
 * aber KEIN einziger Rahmen (von keinem Absender) bei der Karte ankam: dann ist die Karte taub, nicht der Server stumm. */
static int dns_aufloesen_einmal(struct netdev* dev, const char* hostname, uint8_t ip_out[4], int* empfang_tot) {
    *empfang_tot = 0;
    if (!dev || !hostname || !hostname[0]) return 0;

    struct dns_cache_eintrag* im_cache = cache_suchen(hostname);
    if (im_cache) {
        for (int i = 0; i < 4; i++) ip_out[i] = im_cache->ip[i];
        return 1;
    }

    const struct ip_konfig* konfig = ip_konfig_get();
    if (!konfig->konfiguriert ||
        (konfig->dns[0] == 0 && konfig->dns[1] == 0 && konfig->dns[2] == 0 && konfig->dns[3] == 0)) {
        serial_debug_print("[dns] Kein DNS-Server konfiguriert.\n");
        netz_diag("DNS: kein Server konfiguriert,", hostname, -1, -1);
        return 0;
    }

    uint8_t paket[512];   /* klassische DNS-ueber-UDP-Grenze ohne EDNS0, reicht fuer A-Anfragen bei weitem */
    struct dns_header* hdr = (struct dns_header*)paket;
    memset(hdr, 0, sizeof(*hdr));
    hdr->id = htons(g_naechste_id);
    hdr->flags = htons(DNS_FLAG_RD);
    hdr->qdcount = htons(1);

    int name_len = name_kodieren(hostname, paket + sizeof(*hdr), sizeof(paket) - sizeof(*hdr) - 4);
    if (name_len == 0) {
        serial_debug_print("[dns] Hostname ungueltig oder zu lang.\n");
        return 0;
    }
    uint32_t pos = sizeof(*hdr) + (uint32_t)name_len;
    paket[pos++] = 0x00; paket[pos++] = DNS_QTYPE_A;    /* QTYPE = A, big-endian, oberes Byte immer 0 bei Typ<256 */
    paket[pos++] = 0x00; paket[pos++] = DNS_QCLASS_IN;  /* QCLASS = IN, dito */

    /* Antwortzustand und erwartete ID werden erst gesetzt, wenn wir die Aufloesung "besitzen" (unten): sonst
     * wuerde eine wartende Aufloesung den Zustand der laufenden zerstoeren. */

    /* Nur eine Aufloesung gleichzeitig: Antwortzustand und Port sind global (Seiten-, Bild- und Skript-Tasks
     * koennen gleichzeitig Namen brauchen -- sonst loeschte der eine die Antwort des anderen). */
    {
        uint64_t w0 = timer_get_ticks();
        while (g_dns_besetzt && timer_get_ticks() - w0 < 1500) {
            netdev_poll_alle(); timer_lebenszeichen();
            if (netdev_bg_abbruch()) return 0;
        }
        /* nach dem Warten kann der Name inzwischen im Cache stehen */
        struct dns_cache_eintrag* c2 = cache_suchen(hostname);
        if (c2) { for (int i = 0; i < 4; i++) ip_out[i] = c2->ip[i]; return 1; }
    }
    g_dns_besetzt = 1;

    /* Server-Reihenfolge: der konfigurierte (zweimal), dann das Gateway (Router-DNS), dann ein oeffentlicher
     * Ersatz. Ein ueberlasteter Router-DNS-Proxy (viele Anfragen nach grossen Seiten) soll nicht jede
     * weitere Seite scheitern lassen. */
    uint8_t server[5][4]; int ns = 0;
    for (int i = 0; i < 4; i++) server[ns][i] = konfig->dns[i];
    ns++;
    for (int i = 0; i < 4; i++) server[ns][i] = konfig->dns[i];
    ns++;
    { const uint8_t* d2 = ip_dns2_get(); if (d2) { for (int i = 0; i < 4; i++) server[ns][i] = d2[i]; ns++; } }
    if (konfig->gateway[0] || konfig->gateway[1] || konfig->gateway[2] || konfig->gateway[3]) {
        int gleich = 1; for (int i = 0; i < 4; i++) if (konfig->gateway[i] != konfig->dns[i]) gleich = 0;
        if (!gleich) { for (int i = 0; i < 4; i++) server[ns][i] = konfig->gateway[i]; ns++; }
    }
    { static const uint8_t ersatz[4] = { 1, 1, 1, 1 }; for (int i = 0; i < 4; i++) server[ns][i] = ersatz[i]; ns++; }

    /* Die ID im Paket und die erwartete ID MUESSEN dieselbe sein. Frueher wurde hier die erwartete ID noch einmal
     * erhoeht, waehrend das Paket schon die alte trug: jede echte Antwort wurde als "nicht unsere" verworfen. */
    hdr->id = htons(g_naechste_id);
    g_erwartete_id = g_naechste_id;
    g_naechste_id++;
    g_antwort_da = 0;
    g_antwort_erfolg = 0;
    g_warte_auf_antwort = 1;

    int ergebnis = 0; int grund = 4, gesendet = 0, sendefehler = 0;
    uint32_t rx_vorher = dev->rx_rahmen;
    if (udp_port_registrieren(DNS_LOKALER_PORT, dns_antwort_handler)) {
        for (int v = 0; v < ns && !ergebnis; v++) {
            if (!udp_senden(dev, server[v], DNS_PORT, DNS_LOKALER_PORT, paket, (uint16_t)pos)) { sendefehler++; continue; }
            gesendet++;
            uint64_t start = timer_get_ticks();
            netzwerk_wegpunkt_setzen("dns: warte auf Antwort");
            while (timer_get_ticks() - start < (v == 0 ? 200u : 150u)) {
                netdev_poll_alle();
                timer_lebenszeichen();   /* wir warten legitim, kein echter Haenger -- siehe Notbremse in timer.h */
                if (netdev_bg_abbruch()) { grund = 3; v = ns; break; }
                if (g_antwort_da) { ergebnis = g_antwort_erfolg; break; }
            }
            if (g_antwort_da && !ergebnis) {
                /* "Gibt es nicht" von EINEM Server ist nicht endgueltig: ein ueberlasteter oder filternder Router-Proxy
                 * antwortet gelegentlich mit NXDOMAIN fuer Namen, die es gibt (z.B. Videoserver). Erst die anderen Server fragen. */
                grund = 5; g_antwort_da = 0; g_antwort_erfolg = 0;
                while (v + 1 < ns && server[v + 1][0] == server[v][0] && server[v + 1][1] == server[v][1] && server[v + 1][2] == server[v][2] && server[v + 1][3] == server[v][3]) v++;
                continue;
            }
            if (!ergebnis && v < ns) { char z[64]; int zn = 0; const char* m = "[dns] keine Antwort von Server "; while (*m) z[zn++] = *m++; z[zn++] = (char)('1' + v); z[zn++] = '\n'; z[zn] = 0; serial_debug_print(z); }
        }
        udp_port_freigeben(DNS_LOKALER_PORT);
    } else grund = 2;
    g_warte_auf_antwort = 0;
    g_dns_besetzt = 0;

    /* "Zeit" ist nur wahr, wenn wirklich etwas gesendet wurde und keine Antwort kam. Ging gar nichts raus
     * (z.B. ARP zum Gateway ohne Antwort), ist der Grund "Senden". */
    if (!ergebnis && grund == 4 && gesendet == 0 && sendefehler > 0) grund = 6;

    if (!ergebnis) {
        netz_diag("DNS fehl. Grund, gesendet:", 0, grund, gesendet);
        netz_diag("  (Grund 2=Port 3=Abbr 4=Zeit 5=Antwort ohne Adresse 6=Senden)", hostname, -1, -1);
        netz_diag("  Sendefehler / Heap frei KB:", 0, sendefehler, (long)(heap_free_bytes() >> 10));
        netz_diag("  Rahmen beim Warten / gesamt:", 0, (long)(dev->rx_rahmen - rx_vorher), (long)dev->rx_rahmen);
        netz_diag("  DNS-Antworten: alle / zu spaet:", 0, (long)g_dns_h_alle, (long)g_dns_h_spaet);
        netz_diag("  falsche ID / letzte Flags:", 0, (long)g_dns_h_falsche_id, (long)g_dns_h_flags);
        netz_diag("  letzte Antwort rcode / Antworten (ancount):", 0, (long)g_dns_h_rcode, (long)g_dns_h_ancount);
        if (gesendet > 0 && grund == 4 && dev->rx_rahmen == rx_vorher) *empfang_tot = 1;
        serial_debug_print("[dns] Aufloesung fehlgeschlagen (Timeout oder NXDOMAIN).\n");
        return 0;
    }

    for (int i = 0; i < 4; i++) ip_out[i] = g_antwort_ip[i];
    cache_eintragen(hostname, g_antwort_ip);
    return 1;
}

int dns_aufloesen(struct netdev* dev, const char* hostname, uint8_t ip_out[4]) {
    int tot = 0;
    if (dns_aufloesen_einmal(dev, hostname, ip_out, &tot)) return 1;
    if (!tot) return 0;
    /* Gesendet, aber kein einziger Rahmen angekommen: Karte neu starten und genau einmal neu versuchen. */
    int nr = eth_karte_neu_starten(dev);
    if (nr == ETH_NEUSTART_KEIN_TREIBER) { netz_diag("  Kein Neustart: dieser Treiber kann die Karte nicht neu starten:", dev->name, -1, -1); return 0; }
    if (nr == ETH_NEUSTART_KEIN_LINK)    { netz_diag("  Kein Neustart: Karte meldet keinen Link (Kabel?):", dev->name, -1, -1); return 0; }
    if (nr != 1) return 0;
    netz_diag("  Grund des Neustarts: DNS gesendet, aber nichts empfangen", 0, -1, -1);
    int ok = dns_aufloesen_einmal(dev, hostname, ip_out, &tot);
    netz_diag(ok ? "  Nach dem Neustart: Namensaufloesung geht wieder:" : "  Nach dem Neustart: weiter keine Antwort:", hostname, -1, -1);
    return ok;
}


/* ───── IPv6 (Etappe 8b) ───── */
#define DNS6_CACHE 16
static struct { char name[DNS_HOSTNAME_MAXLEN + 1]; uint8_t ip[16]; int gefunden; uint64_t ablauf; int belegt; } g_cache6[DNS6_CACHE];

int dns_aufloesen6(struct netdev* dev, const char* hostname, uint8_t ip_out[16]) {
    if (!dev || !hostname || !hostname[0]) return 0;
    uint64_t jetzt = timer_get_ticks();
    for (int i = 0; i < DNS6_CACHE; i++) if (g_cache6[i].belegt && g_cache6[i].ablauf > jetzt && strcmp(g_cache6[i].name, hostname) == 0) {
        if (g_cache6[i].gefunden) memcpy(ip_out, g_cache6[i].ip, 16);
        return g_cache6[i].gefunden;
    }
    const struct ip_konfig* konfig = ip_konfig_get();
    if (!konfig->konfiguriert || (!konfig->dns[0] && !konfig->dns[1] && !konfig->dns[2] && !konfig->dns[3])) return 0;
    if (strlen(hostname) > DNS_HOSTNAME_MAXLEN) return 0;

    uint8_t paket[512];
    struct dns_header* hdr = (struct dns_header*)paket;
    memset(hdr, 0, sizeof(*hdr));
    hdr->flags = htons(DNS_FLAG_RD);
    hdr->qdcount = htons(1);
    int name_len = name_kodieren(hostname, paket + sizeof(*hdr), sizeof(paket) - sizeof(*hdr) - 4);
    if (name_len == 0) return 0;
    uint32_t pos = sizeof(*hdr) + (uint32_t)name_len;
    paket[pos++] = 0x00; paket[pos++] = DNS_QTYPE_AAAA;
    paket[pos++] = 0x00; paket[pos++] = DNS_QCLASS_IN;

    uint64_t w0 = timer_get_ticks();
    while (g_dns_besetzt && timer_get_ticks() - w0 < 1500) { netdev_poll_alle(); timer_lebenszeichen(); if (netdev_bg_abbruch()) return 0; }
    g_dns_besetzt = 1;
    hdr->id = htons(g_naechste_id);
    g_erwartete_id = g_naechste_id++;
    g_erwartet_typ = DNS_QTYPE_AAAA;
    g_antwort_da = 0; g_antwort_erfolg = 0; g_warte_auf_antwort = 1;

    uint8_t server[2][4]; int ns = 0;
    for (int i = 0; i < 4; i++) server[ns][i] = konfig->dns[i];
    ns++;
    { const uint8_t* d2 = ip_dns2_get(); if (d2) { for (int i = 0; i < 4; i++) server[ns][i] = d2[i]; ns++; } }
    int ergebnis = 0, antwort = 0;
    if (udp_port_registrieren(DNS_LOKALER_PORT, dns_antwort_handler)) {
        for (int v = 0; v < ns && !antwort; v++) {
            if (!udp_senden(dev, server[v], DNS_PORT, DNS_LOKALER_PORT, paket, (uint16_t)pos)) continue;
            uint64_t start = timer_get_ticks();
            while (timer_get_ticks() - start < 150u) {
                netdev_poll_alle(); timer_lebenszeichen();
                if (netdev_bg_abbruch()) { v = ns; break; }
                if (g_antwort_da) { ergebnis = g_antwort_erfolg; antwort = 1; break; }
            }
        }
        udp_port_freigeben(DNS_LOKALER_PORT);
    }
    g_warte_auf_antwort = 0; g_erwartet_typ = DNS_QTYPE_A; g_dns_besetzt = 0;
    if (!antwort) return 0;   /* kein Server hat geantwortet: nichts merken */
    int z = 0; for (int i = 0; i < DNS6_CACHE; i++) { if (!g_cache6[i].belegt) { z = i; break; } if (g_cache6[i].ablauf < g_cache6[z].ablauf) z = i; }
    strcpy(g_cache6[z].name, hostname); g_cache6[z].gefunden = ergebnis; g_cache6[z].belegt = 1; g_cache6[z].ablauf = timer_get_ticks() + DNS_CACHE_TTL_TICKS;
    if (ergebnis) { memcpy(g_cache6[z].ip, g_antwort_ip6, 16); memcpy(ip_out, g_antwort_ip6, 16); }
    return ergebnis;
}

int dns_ziel_aufloesen(struct netdev* dev, const char* host, uint8_t ip4[4], uint8_t ip6[16], int* hat4) {
    *hat4 = 0;
    int doppelpunkt = 0; for (const char* p = host; *p; p++) if (*p == ':') doppelpunkt = 1;
    if (doppelpunkt) return ip6_aus_text(host, ip6) ? 6 : 0;
    if (ip_aus_string(host, ip4)) { *hat4 = 1; return 4; }
    int ok4 = dns_aufloesen(dev, host, ip4);
    *hat4 = ok4;
    if (ip6_bereit_machen(dev) && dns_aufloesen6(dev, host, ip6)) return 6;
    return ok4 ? 4 : 0;
}
