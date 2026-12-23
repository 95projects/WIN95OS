/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include <stdint.h>
#include <string.h>
#include "webcodecs.h"
#include "h264.h"
#include "vp9.h"
#include "av1.h"
#include "opusdec.h"
#include "aac.h"
#include "mpa.h"
#include "heap.h"
#include "browserbild.h"

#define SLOTS 4

struct vd { int belegt, codec; struct h264_ctx* h; struct vp9_ctx* v; struct av1_ctx* a; };
static struct vd V[SLOTS];
struct ad { int belegt, codec, kan; struct opusdec* o; struct aac* a; };
static struct ad A[SLOTS];

static inline uint8_t kl(int v) { return (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v); }

/* ein Bildpunkt YUV (Studio-Bereich) -> RGBA */
static void yuv_rgba(const uint8_t* Y, int sy, const uint8_t* U, const uint8_t* Vp, int sc, int w, int h, uint8_t* o, int bt709) {
    for (int y = 0; y < h; y++) {
        const uint8_t* py = Y + (long)y * sy; const uint8_t* pu = U + (long)(y >> 1) * sc; const uint8_t* pv = Vp + (long)(y >> 1) * sc;
        for (int x = 0; x < w; x++) {
            int c = (py[x] - 16) * 298, d = pu[x >> 1] - 128, e = pv[x >> 1] - 128, r, g, b;
            if (bt709) { r = (c + 459 * e + 128) >> 8; g = (c - 55 * d - 136 * e + 128) >> 8; b = (c + 541 * d + 128) >> 8; }
            else { r = (c + 409 * e + 128) >> 8; g = (c - 100 * d - 208 * e + 128) >> 8; b = (c + 516 * d + 128) >> 8; }
            *o++ = kl(r); *o++ = kl(g); *o++ = kl(b); *o++ = 255;
        }
    }
}
static void put32(uint8_t* p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }

struct mpa_sammler { uint8_t* o; uint32_t max, n; };
static int mpa_sam(void* ctx, const int16_t* pcm, uint32_t werte) {
    struct mpa_sammler* s = ctx; uint32_t b = werte * 2; if (s->n + b > s->max) b = s->max - s->n;
    memcpy(s->o + s->n, pcm, b); s->n += b; return 0;
}

int wcod_aufruf(int op, int a, int b, const uint8_t* in, uint32_t in_len, uint8_t* out, uint32_t out_max) {
    switch (op) {
    case WC_VDEC_NEU: {
        for (int i = 0; i < SLOTS; i++) if (!V[i].belegt) {
            struct vd* d = &V[i]; memset(d, 0, sizeof *d); d->codec = a;
            if (a == 1) { d->h = h264_neu(); if (!d->h) return -1; if (in_len > 0 && !h264_avcc(d->h, in, (int)in_len)) { h264_frei(d->h); d->h = 0; return -1; } }
            else if (a == 2) { d->v = vp9_neu(); if (!d->v) return -1; }
            else if (a == 3) { d->a = av1_neu(); if (!d->a) return -1; if (in_len > 4) av1_konfig(d->a, in + 4, (int)in_len - 4); }
            else return -1;
            d->belegt = 1; return i;
        }
        return -1;
    }
    case WC_VDEC_DATEN: {
        if (a < 0 || a >= SLOTS || !V[a].belegt) return -1; struct vd* d = &V[a];
        if (d->codec == 1) {
            if (b == 1) {   /* Annex B: Einheiten an 00 00 01 / 00 00 00 01 trennen */
                uint32_t i = 0, start = 0; int hat = 0;
                while (i + 3 <= in_len) {
                    if (in[i] == 0 && in[i + 1] == 0 && (in[i + 2] == 1 || (in[i + 2] == 0 && i + 4 <= in_len && in[i + 3] == 1))) {
                        uint32_t sl = in[i + 2] == 1 ? 3 : 4; if (hat && i > start) h264_nal(d->h, in + start, (int)(i - start));
                        start = i + sl; hat = 1; i += sl;
                    } else i++;
                }
                if (hat && in_len > start) h264_nal(d->h, in + start, (int)(in_len - start));
                return 0;
            }
            return h264_sample(d->h, in, (int)in_len) < 0 ? -2 : 0;
        }
        if (d->codec == 2) return vp9_sample(d->v, in, (int)in_len) ? -2 : 0;
        return av1_sample(d->a, in, (int)in_len) ? -2 : 0;
    }
    case WC_VDEC_BILD: {
        if (a < 0 || a >= SLOTS || !V[a].belegt) return 0; struct vd* d = &V[a];
        if (d->codec == 1 || d->codec == 2) {
            const uint8_t *y, *u, *v; int w, h, sy, sc;
            if (d->codec == 1) { struct h264_bild hb; if (!h264_ausgabe(d->h, &hb)) return 0; y = hb.y; u = hb.u; v = hb.v; w = hb.breite; h = hb.hoehe; sy = hb.stride_y; sc = hb.stride_c; }
            else { struct vp9_bild vb; if (!vp9_ausgabe(d->v, &vb)) return 0; y = vb.y; u = vb.u; v = vb.v; w = vb.breite; h = vb.hoehe; sy = vb.stride_y; sc = vb.stride_c; }
            if ((uint32_t)w * (uint32_t)h * 4 + 8 > out_max) return -1;
            put32(out, (uint32_t)w); put32(out + 4, (uint32_t)h); yuv_rgba(y, sy, u, v, sc, w, h, out + 8, h >= 720);
            return w * h * 4 + 8;
        }
        struct av1_bild ab; if (!av1_ausgabe(d->a, &ab)) return 0;
        int w = ab.breite, h = ab.hoehe; if ((uint32_t)w * (uint32_t)h * 4 + 8 > out_max) return -1;
        put32(out, (uint32_t)w); put32(out + 4, (uint32_t)h); uint8_t* o = out + 8; int sh = ab.bits - 8; int bt709 = h >= 720;
        for (int yy = 0; yy < h; yy++) for (int x = 0; x < w; x++) {
            int Y = ab.plane[0][(long)yy * ab.stride[0] + x] >> sh, U = ab.plane[1][(long)(yy >> ab.sub_y) * ab.stride[1] + (x >> ab.sub_x)] >> sh, V2 = ab.plane[2][(long)(yy >> ab.sub_y) * ab.stride[2] + (x >> ab.sub_x)] >> sh;
            int c = (Y - 16) * 298, d2 = U - 128, e = V2 - 128, r, g, bl;
            if (bt709) { r = (c + 459 * e + 128) >> 8; g = (c - 55 * d2 - 136 * e + 128) >> 8; bl = (c + 541 * d2 + 128) >> 8; } else { r = (c + 409 * e + 128) >> 8; g = (c - 100 * d2 - 208 * e + 128) >> 8; bl = (c + 516 * d2 + 128) >> 8; }
            *o++ = kl(r); *o++ = kl(g); *o++ = kl(bl); *o++ = 255;
        }
        return w * h * 4 + 8;
    }
    case WC_IMG_DEKOD: {   /* Bilddatei (PNG/JPEG/GIF/WebP/BMP/AVIF) -> RGBA */
        const char* fe = 0; struct browser_bild* bb = browserbild_dekodieren(in, in_len, 0, 0, 100000, &fe);
        if (!bb) return 0;
        uint32_t w = (uint32_t)bb->w, h = (uint32_t)bb->h;
        if (w * h * 4 + 8 > out_max) { browserbild_freigeben(bb); return -1; }
        put32(out, w); put32(out + 4, h); uint8_t* o = out + 8;
        for (uint32_t i = 0; i < w * h; i++) { uint32_t c = bb->px[i]; *o++ = (c >> 16) & 255; *o++ = (c >> 8) & 255; *o++ = c & 255; *o++ = 255; }
        browserbild_freigeben(bb); return (int)(w * h * 4 + 8);
    }
    case WC_VDEC_LEEREN: { if (a < 0 || a >= SLOTS || !V[a].belegt) return 0; if (V[a].codec == 1) h264_leeren(V[a].h); return 0; }
    case WC_VDEC_ENDE: {
        if (a < 0 || a >= SLOTS || !V[a].belegt) return 0; struct vd* d = &V[a];
        if (d->h) h264_frei(d->h); if (d->v) vp9_frei(d->v); if (d->a) av1_frei(d->a); d->belegt = 0; return 0;
    }
    case WC_ADEC_NEU: {
        for (int i = 0; i < SLOTS; i++) if (!A[i].belegt) {
            struct ad* d = &A[i]; memset(d, 0, sizeof *d); d->codec = a; d->kan = b < 1 ? 1 : b > 2 ? 2 : b;
            if (a == 1) { d->o = opusdec_neu(d->kan); if (!d->o) return -1; }
            else if (a == 2) { d->a = aac_neu(); if (!d->a) return -1; if (aac_konfig(d->a, in, (int)in_len) != 0) { aac_frei(d->a); d->a = 0; return -1; } d->kan = aac_kanaele(d->a); }
            else if (a != 3) return -1;
            d->belegt = 1; return i;
        }
        return -1;
    }
    case WC_ADEC_DATEN: {
        if (a < 0 || a >= SLOTS || !A[a].belegt || out_max < 16) return -1; struct ad* d = &A[a];
        if (d->codec == 1) {
            int n = opusdec_paket(d->o, in, (int)in_len, (short*)(void*)(out + 8), (int)((out_max - 8) / 2 / (uint32_t)d->kan)); if (n < 0) return -2;
            put32(out, (uint32_t)d->kan); put32(out + 4, 48000); return 8 + n * d->kan * 2;
        }
        if (d->codec == 2) {
            int16_t* pcm = (int16_t*)kmalloc(1024 * 2 * 2); if (!pcm) return -1;
            int n = aac_dekodieren(d->a, in, (int)in_len, pcm); if (n < 0) { kfree(pcm); return -2; }
            put32(out, (uint32_t)aac_kanaele(d->a)); put32(out + 4, aac_abtastrate(d->a)); int bytes = n * aac_kanaele(d->a) * 2; if ((uint32_t)bytes + 8 > out_max) bytes = (int)(out_max - 8);
            memcpy(out + 8, pcm, (size_t)bytes); kfree(pcm); return 8 + bytes;
        }
        struct mpa_sammler s = { out + 8, out_max - 8, 0 }; int kan = 0, rate = 0; uint32_t ende = 0; const char* f = 0;
        if (mpa_alles(in, in_len, mpa_sam, &s, &kan, &rate, &ende, &f) != 0 || !s.n) return 0;
        put32(out, (uint32_t)kan); put32(out + 4, (uint32_t)rate); return 8 + (int)s.n;
    }
    case WC_ADEC_ENDE: {
        if (a < 0 || a >= SLOTS || !A[a].belegt) return 0; struct ad* d = &A[a]; if (d->o) opusdec_frei(d->o); if (d->a) aac_frei(d->a); d->belegt = 0; return 0;
    }
    default: return -1;
    }
}
