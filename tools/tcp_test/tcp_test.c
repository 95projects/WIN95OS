/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Rechnertest (nicht im Kernel): TCP-Empfang mit Luecken, Duplikaten, Ueberlappung und Lesen mitten in einer Luecke; MSS-Option im SYN.
 *   gcc -w -std=gnu11 -DSMP_LOCK_H -Ikernel -o /tmp/tcptest tools/tcp_test/tcp_test.c kernel/tcp.c && /tmp/tcptest
 * Erwartet: "ALLE TESTS OK". */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "tcp.h"
#include "ip.h"
#include "netdev.h"
#include "netorder.h"

static uint64_t g_ticks = 0;
uint64_t timer_get_ticks(void) { return g_ticks += 1; }
void timer_lebenszeichen(void) {}
void serial_debug_print(const char* s) { (void)s; }
void netz_diag(const char* a, const char* b, long x, long y) {}
int kernel_lock_ganz_freigeben(void) { return 0; }
void kernel_lock_wieder_holen(int x) { (void)x; }
void task_yield(void) {}
int netdev_bg_abbruch(void) { return 0; }
void netzwerk_wegpunkt_setzen(const char* s) {}
static struct ip_konfig g_k;
const struct ip_konfig* ip_konfig_get(void) { return &g_k; }

static struct netdev g_dev;
static uint8_t g_peer[4] = {10, 0, 2, 2};
static uint32_t g_srv_seq = 5000, g_cli_next;
static uint32_t g_letzte_ack; static uint16_t g_letztes_fenster; static int g_acks, g_syn_mss, g_syn_gesehen;
static uint16_t g_cli_port;

static void server_segment(uint32_t seq, uint8_t flags, const uint8_t* d, uint16_t len) {
    uint8_t b[20 + 1600]; memset(b, 0, 20);
    struct { uint16_t sp, dp; uint32_t seq, ack; uint8_t off, fl; uint16_t win, ck, urg; } __attribute__((packed)) *h = (void*)b;
    h->sp = htons(8080); h->dp = htons(g_cli_port); h->seq = htonl(seq); h->ack = htonl(g_cli_next); h->off = 5 << 4; h->fl = flags; h->win = htons(60000);
    if (len) memcpy(b + 20, d, len);
    tcp_empfangen(&g_dev, g_peer, b, (uint16_t)(20 + len));
}

void netdev_poll_alle(void) {}
int ip_senden(struct netdev* dev, const uint8_t* ziel, uint8_t proto, const void* data, uint16_t len) {
    const uint8_t* p = data;
    uint8_t fl = p[13]; uint32_t seq = ((uint32_t)p[4] << 24) | (p[5] << 16) | (p[6] << 8) | p[7];
    uint32_t ack = ((uint32_t)p[8] << 24) | (p[9] << 16) | (p[10] << 8) | p[11];
    g_cli_port = (uint16_t)((p[0] << 8) | p[1]);
    if (fl & 2) {   /* SYN: MSS-Option pruefen und beantworten */
        g_syn_gesehen = 1; int hl = (p[12] >> 4) * 4;
        if (hl == 24 && p[20] == 2 && p[21] == 4) g_syn_mss = (p[22] << 8) | p[23];
        g_cli_next = seq + 1;
        server_segment(g_srv_seq, 0x12, 0, 0); g_srv_seq++;
        return 1;
    }
    if (fl & 0x10) { g_letzte_ack = ack; g_letztes_fenster = (uint16_t)((p[14] << 8) | p[15]); g_acks++; }
    return 1;
}

static int fehler = 0;
#define PRUEFE(b, msg) do { if (!(b)) { printf("FEHLER: %s (Zeile %d)\n", msg, __LINE__); fehler++; } } while (0)
static uint8_t g_daten[40000];

int main(void) {
    memset(&g_dev, 0, sizeof g_dev); g_k.konfiguriert = 1;
    for (int i = 0; i < (int)sizeof g_daten; i++) g_daten[i] = (uint8_t)(i * 7 + i / 251);
    tcp_init();
    tcp_handle h = tcp_verbinden(&g_dev, g_peer, 8080, 300);
    PRUEFE(h >= 0, "Verbindungsaufbau");
    PRUEFE(g_syn_mss == 1460, "SYN traegt MSS-Option 1460");
    uint32_t base = g_srv_seq;   /* erstes Datenbyte */
    const uint16_t M = 1460;
    /* Segmente 0..9; Reihenfolge mit Luecken: 0,1,3,4,6,2,5,7,8,9 */
    int ord[] = {0, 1, 3, 4, 6, 2, 5, 7, 8, 9};
    int dup_acks = 0; uint32_t vorher;
    for (int k = 0; k < 10; k++) {
        int s = ord[k]; vorher = g_letzte_ack; int a0 = g_acks;
        server_segment(base + (uint32_t)s * M, 0x18, g_daten + s * M, M);
        PRUEFE(g_acks == a0 + 1, "jedes Segment wird sofort bestaetigt");
        if (k == 2 || k == 3 || k == 4) { PRUEFE(g_letzte_ack == base + 2 * M, "Duplicate-ACK bei Luecke (ACK bleibt bei Segment 2)"); dup_acks++; }
    }
    PRUEFE(g_letzte_ack == base + 10 * M, "nach Fuellen aller Luecken ACK ueber alles");
    uint8_t puf[20000]; int gesamt = 0;
    /* in kleinen Stuecken lesen */
    for (;;) { int n = tcp_lesen(h, puf + gesamt, 1000); if (n <= 0) break; gesamt += n; }
    PRUEFE(gesamt == 10 * M, "alle Bytes lesbar");
    PRUEFE(memcmp(puf, g_daten, 10 * M) == 0, "Bytes in richtiger Reihenfolge");

    /* Teil 2: Lesen WAEHREND einer Luecke (memmove inklusive Bereiche dahinter), Ueberlappung und Duplikate */
    base += 10 * M; uint32_t b2 = base;
    server_segment(b2 + 0 * M, 0x18, g_daten, M);                 /* Segment 0 in Ordnung */
    server_segment(b2 + 2 * M, 0x18, g_daten + 2 * M, M);         /* Luecke bei 1 */
    server_segment(b2 + 3 * M + 500, 0x18, g_daten + 3 * M + 500, 700);   /* nicht direkt anschliessend, Teilstueck */
    uint8_t p2[3000]; int n = tcp_lesen(h, p2, 600);              /* liest mitten aus Segment 0, verschiebt die Bereiche dahinter */
    PRUEFE(n == 600, "Teil lesen");
    server_segment(b2 + 1 * M, 0x18, g_daten + M, M);             /* Luecke fuellen */
    PRUEFE(g_letzte_ack == b2 + 3 * M, "ACK bis vor das Teilstueck (Luecke bei 3.0..3.500)");
    server_segment(b2 + 3 * M - 200, 0x18, g_daten + 3 * M - 200, 700);    /* ueberlappt Ende von 2 und fuellt 3 bis +500 */
    PRUEFE(g_letzte_ack == b2 + 3 * M + 1200, "Ueberlappung angeschlossen, ACK ueber Teilstueck hinaus");
    server_segment(b2 + 0 * M, 0x18, g_daten, M);                 /* reines Duplikat */
    PRUEFE(g_letzte_ack == b2 + 3 * M + 1200, "Duplikat veraendert ACK nicht");
    int g2 = 0; memcpy(p2, p2, 0); uint8_t alle[8000]; memcpy(alle, p2, 0);
    uint8_t rest[8000]; int rn = 0;
    for (;;) { int k = tcp_lesen(h, rest + rn, 700); if (k <= 0) break; rn += k; }
    PRUEFE(n + rn == 3 * M + 1200, "Gesamtmenge nach Teil-Lesen");
    uint8_t zus[8000]; /* Lesen 1 (600 B) steckt in p2, Rest in rest */
    memcpy(zus, p2, 600); memcpy(zus + 600, rest, rn);
    PRUEFE(memcmp(zus, g_daten, 3 * M + 1200) == 0, "Bytes nach Teil-Lesen mit Luecken korrekt");
    PRUEFE(g_letztes_fenster > 30000, "Fenster gross");
    printf(fehler ? "FEHLER: %d\n" : "ALLE TESTS OK\n", fehler);
    return fehler != 0;
}
