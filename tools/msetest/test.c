/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Host-Test: Ringpuffer, remove() und Aufloesungswechsel (mse.c + mp4.c + h264.c).
 * Aufruf: msetest strom.mp4 ausgabe.yuv [kapazitaet_bytes] */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "mse.h"
#include "h264.h"

int programm_videoplayer_mse_laeuft(void) { return 0; }
void programm_videoplayer_mse_stop(void) {}

static uint8_t* d; static long dn;
static uint32_t be32(const uint8_t* p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }

static FILE* out; static int frames = 0, wechsel_n = 0; static int sizes[2][2]; static long fr_by_size[8][3]; static int nsz = 0;
static void ausgeben(struct h264_ctx* hc) {
    struct h264_bild b;
    while (h264_ausgabe(hc, &b)) {
        for (int y = 0; y < b.hoehe; y++) fwrite(b.y + y * b.stride_y, 1, b.breite, out);
        for (int y = 0; y < b.hoehe / 2; y++) fwrite(b.u + y * b.stride_c, 1, b.breite / 2, out);
        for (int y = 0; y < b.hoehe / 2; y++) fwrite(b.v + y * b.stride_c, 1, b.breite / 2, out);
        frames++;
        int k = 0; while (k < nsz && !(fr_by_size[k][0] == b.breite && fr_by_size[k][1] == b.hoehe)) k++;
        if (k == nsz) { fr_by_size[k][0] = b.breite; fr_by_size[k][1] = b.hoehe; fr_by_size[k][2] = 0; nsz++; }
        fr_by_size[k][2]++;
    }
}

int main(int argc, char** argv) {
    FILE* f = fopen(argv[1], "rb"); fseek(f, 0, SEEK_END); dn = ftell(f); fseek(f, 0, SEEK_SET); d = malloc(dn); fread(d, 1, dn, f); fclose(f);
    out = fopen(argv[2], "wb");
    int id = mse_puffer_neu(MSE_VIDEO);
    /* in Boxen zerlegen */
    long pos = 0; int quota = 0, entf = 0;
    struct h264_ctx* hc = h264_neu();
    uint32_t idx = 0; uint32_t ep_cur = 0xFFFFFFFFu; int gestartet = 0;
    uint32_t pts_tab[256];
    int maxbelegt = 0;
    while (pos < dn) {
        uint32_t sz = be32(d + pos);
        /* moof+mdat als eine Einheit, sonst einzeln */
        long einheit = sz;
        if (be32(d + pos + 4) == 0x6d6f6f66 /* moof */) einheit += be32(d + pos + sz);
        /* in 7000-Byte-Haeppchen anhaengen (wie ein Netzwerkstrom) */
        long o = 0;
        while (o < einheit) {
            long n = einheit - o; if (n > 7000) n = 7000;
            int r = mse_anhaengen(id, d + pos + o, (uint32_t)n);
            if (r == -1) {      /* voll: den Player laufen lassen und alles Gesehene entfernen */
                quota++;
                struct mp4* m = mse_mp4(id);
                if (!m) { printf("FEHLER: voll vor dem Init-Segment\n"); return 1; }
                /* alles bis zum Ende der Samples dekodieren */
                goto spielen;
            }
            if (r != 0) { printf("FEHLER: anhaengen -> %d (%s)\n", r, mse_fehlertext()); return 1; }
            o += n;
            continue;
        spielen: ;
            {
                struct mp4* m = mse_mp4(id);
                for (; idx < m->video.n; ) {
                    if (idx < m->video.erste) { printf("FEHLER: idx %u < erste %u\n", idx, m->video.erste); return 1; }
                    const struct mp4_epoche* e = mp4_epoche(&m->video, idx);
                    if (!gestartet) { h264_avcc(hc, e->konfig, e->konfig_len); ep_cur = e->id; gestartet = 1; }
                    else if (e->id != ep_cur) { h264_leeren(hc); ausgeben(hc); h264_avcc(hc, e->konfig, e->konfig_len); ep_cur = e->id; wechsel_n++; }
                    uint32_t gr = mp4_sample_groesse(&m->video, idx);
                    uint8_t* buf = malloc(gr);
                    if (mp4_sample(m, &m->video, idx, buf)) { printf("FEHLER: Sample %u nicht lesbar\n", idx); return 1; }
                    h264_sample(hc, buf, (int)gr); free(buf);
                    pts_tab[h264_serial(hc) & 255] = mp4_pts_ms(&m->video, idx);
                    idx++;
                    ausgeben(hc);
                }
                uint32_t a, b; mse_bereich(id, &a, &b);
                uint32_t gesehen = mp4_dts_ms(&m->video, idx - 1);
                mse_entfernen(id, 0, gesehen > 300 ? gesehen - 300 : 0); entf++;
                if ((int)mse_belegt(id) > maxbelegt) maxbelegt = mse_belegt(id);
            }
            /* nochmal versuchen */
            r = mse_anhaengen(id, d + pos + o, (uint32_t)n);
            if (r == -1) { uint32_t a2,b2; mse_bereich(id,&a2,&b2); printf("FEHLER: auch nach remove() noch voll (belegt %u) erste=%u n=%u idx=%u bereich %u..%u gesehen\n", mse_belegt(id), mse_mp4(id)->video.erste, mse_mp4(id)->video.n, idx, a2, b2); return 1; }
            if (r != 0) { printf("FEHLER: anhaengen -> %d\n", r); return 1; }
            o += n;
        }
        pos += einheit;
    }
    struct mp4* m = mse_mp4(id);
    for (; idx < m->video.n; ) {
        const struct mp4_epoche* e = mp4_epoche(&m->video, idx);
        if (!gestartet) { h264_avcc(hc, e->konfig, e->konfig_len); ep_cur = e->id; gestartet = 1; }
        else if (e->id != ep_cur) { h264_leeren(hc); ausgeben(hc); h264_avcc(hc, e->konfig, e->konfig_len); ep_cur = e->id; wechsel_n++; }
        uint32_t gr = mp4_sample_groesse(&m->video, idx); uint8_t* buf = malloc(gr);
        if (mp4_sample(m, &m->video, idx, buf)) { printf("FEHLER: Sample %u\n", idx); return 1; }
        h264_sample(hc, buf, (int)gr); free(buf); idx++; ausgeben(hc);
    }
    h264_leeren(hc); ausgeben(hc);
    fclose(out);
    printf("Bilder %d, Samples %u, Wechsel %d, Quota-Ereignisse %d, remove-Aufrufe %d, max belegt %d\n", frames, m->video.n, wechsel_n, quota, entf, maxbelegt);
    for (int k = 0; k < nsz; k++) printf("  %ldx%ld: %ld Bilder\n", fr_by_size[k][0], fr_by_size[k][1], fr_by_size[k][2]);
    uint32_t a, b; if (mse_bereich(id, &a, &b)) printf("buffered %u..%u ms, erste=%u n=%u\n", a, b, m->video.erste, m->video.n);
    {   /* Ende und alles entfernen */
        uint32_t a2, b2;
        mse_entfernen(id, 17000, 0xFFFFFFFFu);
        if (mse_bereich(id, &a2, &b2)) printf("nach remove(17000, inf): %u..%u ms, n=%u erste=%u belegt=%u\n", a2, b2, m->video.n, m->video.erste, mse_belegt(id));
        mse_entfernen(id, 0, 0xFFFFFFFFu);
        printf("nach remove(0, inf): bereich=%d, erste=%u n=%u belegt=%u\n", mse_bereich(id, &a2, &b2), m->video.erste, m->video.n, mse_belegt(id));
    }
    return 0;
}
