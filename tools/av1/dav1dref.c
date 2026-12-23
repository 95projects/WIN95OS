/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Referenzdekodierung ueber die System-libdav1d (ohne Header, Strukturen von Hand nachgebaut; Layout dav1d 1.x, API 7).
 * Aufruf: dav1dref in.ivf out.yuv [filtermaske 0..7] [grain 0/1]
 * Ausgabe wie av1test: 8 Bit = Bytes, sonst 16 Bit little endian, planar. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
int dav1d_open(void** c, const void* s);
void dav1d_default_settings(void* s);
uint8_t* dav1d_data_create(void* d, size_t sz);
int dav1d_send_data(void* c, void* d);
int dav1d_get_picture(void* c, void* p);
void dav1d_picture_unref(void* p);
void dav1d_close(void** c);
int main(int argc, char** argv) {
    if (argc < 3) return 2;
    FILE* f = fopen(argv[1], "rb"); FILE* o = fopen(argv[2], "wb");
    int mask = argc > 3 ? atoi(argv[3]) : 7, grain = argc > 4 ? atoi(argv[4]) : 1;
    if (!f || !o) return 2;
    unsigned char hdr[32]; if (fread(hdr, 1, 32, f) != 32) return 2;
    unsigned char s[256]; memset(s, 0, sizeof s);
    dav1d_default_settings(s);
    int* si = (int*)s;
    if (si[18] != 7) fprintf(stderr, "Warnung: inloop_filters Standard=%d (erwartet 7)\n", si[18]);
    si[0] = 1; si[1] = 1; si[2] = grain; si[18] = mask;
    void* ctx = 0;
    if (dav1d_open(&ctx, s)) { fprintf(stderr, "dav1d_open\n"); return 1; }
    int shown = 0;
    for (;;) {
        unsigned char fh[12];
        if (fread(fh, 1, 12, f) != 12) break;
        uint32_t sz = fh[0] | fh[1] << 8 | fh[2] << 16 | (uint32_t)fh[3] << 24;
        unsigned char data[256]; memset(data, 0, sizeof data);
        uint8_t* buf = dav1d_data_create(data, sz);
        if (fread(buf, 1, sz, f) != sz) break;
        int r = 0;
        while (*(size_t*)(data + 8) > 0) {
            r = dav1d_send_data(ctx, data);
            if (r < 0 && r != -11) { fprintf(stderr, "send_data %d\n", r); break; }
            unsigned char pic[512]; memset(pic, 0, sizeof pic);
            while (dav1d_get_picture(ctx, pic) == 0) {
                void** pd = (void**)(pic + 16); intptr_t* st = (intptr_t*)(pic + 40);
                int* pp = (int*)(pic + 56); int w = pp[0], h = pp[1], layout = pp[2], bpc = pp[3];
                int np = layout == 0 ? 1 : 3;
                for (int p = 0; p < np; p++) {
                    int pw = w, ph = h;
                    if (p && layout == 1) { pw = (w + 1) >> 1; ph = (h + 1) >> 1; }
                    else if (p && layout == 2) { pw = (w + 1) >> 1; }
                    for (int y = 0; y < ph; y++) {
                        const uint8_t* row = (const uint8_t*)pd[p] + (intptr_t)y * st[p ? 1 : 0];
                        if (bpc == 8) fwrite(row, 1, pw, o); else fwrite(row, 2, pw, o);
                    }
                }
                dav1d_picture_unref(pic); memset(pic, 0, sizeof pic); shown++;
            }
            if (r < 0 && r != -11) break;
        }
    }
    fprintf(stderr, "dav1d: %d Bilder\n", shown);
    dav1d_close(&ctx); fclose(o); return 0;
}
