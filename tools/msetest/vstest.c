/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Host-Test fuer vidstream.c: echter Server (rangesrv.py), die Browser-Tick-Schleife wird in task_yield() nachgebildet.
 * Aufruf: vstest url ausgabe.yuv [seek_ms] */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <time.h>
#include "http.h"
#include "vidstream.h"
#include "mp4.h"
#include "h264.h"

static struct netdev nd; struct netdev* netdev_default(void) { return &nd; }
int netdev_bg_abbruch(void) { return 0; }
static uint64_t ticks; uint64_t timer_get_ticks(void) { return ticks; }
static char zusatz[256], kopf[4096]; static int kopf_n; static char letzte[1024];
void http_zusatz_setzen(const char* z) { snprintf(zusatz, sizeof zusatz, "%s", z ? z : ""); }
int http_antwort_kopf(char* out, int max) { int n = kopf_n < max - 1 ? kopf_n : max - 1; memcpy(out, kopf, n); out[n] = 0; return n; }
const char* http_letzte_url(void) { return letzte; }
int http_get(struct netdev* dev, const char* url, uint8_t* p, uint32_t cap, struct http_antwort* a) {
    int port = 0; char pfad[512];
    if (sscanf(url, "http://127.0.0.1:%d%511s", &port, pfad) != 2) return 0;
    snprintf(letzte, sizeof letzte, "%s", url);
    for (int hop = 0; hop < 3; hop++) {
        int s = socket(AF_INET, SOCK_STREAM, 0); struct sockaddr_in sa = { 0 }; sa.sin_family = AF_INET; sa.sin_port = htons(port); sa.sin_addr.s_addr = inet_addr("127.0.0.1");
        if (connect(s, (struct sockaddr*)&sa, sizeof sa)) return 0;
        char rq[1024]; int n = snprintf(rq, sizeof rq, "GET %s HTTP/1.1\r\nHost: 127.0.0.1\r\n%sConnection: close\r\n\r\n", pfad, hop == 0 ? zusatz : "");
        send(s, rq, n, 0);
        static uint8_t buf[4 << 20]; long got = 0, r;
        while ((r = recv(s, buf + got, sizeof buf - got, 0)) > 0) got += r;
        close(s);
        uint8_t* e = memmem(buf, got, "\r\n\r\n", 4); if (!e) return 0;
        int hl = (int)(e - buf) + 4; kopf_n = hl < (int)sizeof kopf ? hl : (int)sizeof kopf - 1; memcpy(kopf, buf, kopf_n); kopf[kopf_n] = 0;
        a->status_code = atoi((char*)buf + 9);
        char* loc = strstr(kopf, "Location: ");
        if (a->status_code == 302 && loc) { sscanf(loc + 10, "http://127.0.0.1:%d%511s", &port, pfad); snprintf(letzte, sizeof letzte, "http://127.0.0.1:%d%s", port, pfad); continue; }
        uint32_t bl = (uint32_t)(got - hl); a->body_abgeschnitten = bl > cap; a->body_len = bl > cap ? cap : bl;
        memcpy(p, buf + hl, a->body_len);
        return 1;
    }
    return 0;
}
static int tickzaehler;
void task_yield(void) {      /* Browser-Tick: Abruf, wenn faellig */
    ticks += 2; tickzaehler++;
    if (vs_abruf_noetig()) vs_abrufen();
    if (tickzaehler > 2000000) { fprintf(stderr, "Zeitueberschreitung\n"); exit(2); }
}

int main(int argc, char** argv) {
    if (vs_neu(argv[1]) != 1) return 1;
    while (vs_zustand() == VS_SONDIERT) task_yield();
    printf("Zustand %d (%s), Groesse %llu\n", vs_zustand(), vs_text(), (unsigned long long)vs_groesse());
    if (vs_zustand() != VS_BEREIT) return vs_zustand() == VS_KEIN_RANGE ? 3 : 1;
    struct mp4* m = calloc(1, sizeof *m);
    int rc = mp4_oeffnen(m, vs_lese, 0, vs_groesse());
    if (rc) { printf("mp4_oeffnen: %s\n", mp4_fehlertext(rc)); return 1; }
    printf("mp4: %dx%d, %u Samples, %u ms\n", m->video.breite, m->video.hoehe, m->video.n, m->dauer_ms);
    struct h264_ctx* hc = h264_neu(); h264_avcc(hc, m->video.konfig, m->video.konfig_len);
    FILE* out = fopen(argv[2], "wb"); uint32_t idx = 0; int frames = 0;
    if (argc > 3) idx = mp4_suche_sync(&m->video, (uint32_t)atoi(argv[3]));
    for (; idx < m->video.n; idx++) {
        uint32_t gr = mp4_sample_groesse(&m->video, idx); uint8_t* b = malloc(gr);
        if (mp4_sample(m, &m->video, idx, b)) { printf("Lesefehler bei %u\n", idx); return 1; }
        h264_sample(hc, b, (int)gr); free(b);
        struct h264_bild o;
        while (h264_ausgabe(hc, &o)) { for (int y = 0; y < o.hoehe; y++) fwrite(o.y + y * o.stride_y, 1, o.breite, out); frames++; }
    }
    h264_leeren(hc); { struct h264_bild o; while (h264_ausgabe(hc, &o)) { for (int y = 0; y < o.hoehe; y++) fwrite(o.y + y * o.stride_y, 1, o.breite, out); frames++; } }
    fclose(out); printf("%d Bilder, geladen %u%%\n", frames, vs_geladen_prozent());
    return 0;
}
