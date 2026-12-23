/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* WebP-Dekoder, eigene Umsetzung nach RFC 6386 (VP8) und der WebP-Lossless-Spezifikation (VP8L) (Nov 2026).
 * Standbilder und Animationen (ANMF mit Blend/Dispose), Alpha (ALPH, auch VP8L-komprimiert und gefiltert), VP8X-Container.
 * Das Hochrechnen der Farbebenen entspricht libwebp (fancy upsampling). Nicht umgesetzt: ICC/EXIF/XMP werden ignoriert. */
#include "webp.h"
#include "webp_head.inc"
#include "webp_tab.inc"
#include "webp_ll.inc"
#include "webp_vp8.inc"

#define FOURCC(a,b,c,d) ((uint32_t)(a) | ((uint32_t)(b) << 8) | ((uint32_t)(c) << 16) | ((uint32_t)(d) << 24))
static inline uint32_t le32(const uint8_t* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }
static inline uint32_t le24(const uint8_t* p) { return p[0] | (p[1] << 8) | (p[2] << 16); }

typedef struct { uint32_t x, y, w, h, dauer; int blend, dispose; const uint8_t *alph, *bild; uint32_t alph_n, bild_n; int ll; } wp_fr;
struct webp {
    const uint8_t* d; uint32_t n; int w, h, anim, nfr, cur; uint32_t loop, bg;
    wp_fr* fr; int cap;
    uint32_t* cv; int have;
    int px0, py0, pw0, ph0, pdisp;   /* vorheriger Rahmen fuer Dispose */
};

static int fr_add(webp_t* W, wp_fr* f) {
    if (W->nfr >= 4096) return 0;
    if (W->nfr == W->cap) {
        int nc = W->cap ? W->cap * 2 : 8; wp_fr* nf = (wp_fr*)W_ALLOC((size_t)nc * sizeof(wp_fr)); if (!nf) return 0;
        if (W->fr) { memcpy(nf, W->fr, (size_t)W->nfr * sizeof(wp_fr)); W_FREE(W->fr); }
        W->fr = nf; W->cap = nc;
    }
    W->fr[W->nfr++] = *f; return 1;
}

/* Unterchunks eines Rahmens (ALPH, VP8/VP8L) in f eintragen */
static int sub_chunks(const uint8_t* p, uint32_t n, wp_fr* f) {
    uint32_t o = 0;
    while (o + 8 <= n) {
        uint32_t t = le32(p + o), s = le32(p + o + 4); o += 8;
        if (s > n - o) s = n - o;
        if (t == FOURCC('A','L','P','H')) { f->alph = p + o; f->alph_n = s; }
        else if (t == FOURCC('V','P','8',' ')) { f->bild = p + o; f->bild_n = s; f->ll = 0; return 1; }
        else if (t == FOURCC('V','P','8','L')) { f->bild = p + o; f->bild_n = s; f->ll = 1; return 1; }
        o += s + (s & 1);
    }
    return 0;
}
static int kopf_masse(const wp_fr* f, int* w, int* h) {
    const uint8_t* d = f->bild; uint32_t n = f->bild_n;
    if (f->ll) { if (n < 5 || d[0] != 0x2f) return 0; uint32_t v = le32(d + 1); *w = (int)(v & 0x3fff) + 1; *h = (int)((v >> 14) & 0x3fff) + 1; return 1; }
    if (n < 10 || d[3] != 0x9d || d[4] != 0x01 || d[5] != 0x2a) return 0;
    *w = (d[6] | (d[7] << 8)) & 0x3fff; *h = (d[8] | (d[9] << 8)) & 0x3fff; return *w && *h;
}

static int alpha_dekodieren(const wp_fr* f, int w, int h, uint8_t* a) {
    if (f->alph_n < 1) return 0;
    int comp = f->alph[0] & 3, filt = (f->alph[0] >> 2) & 3;
    const uint8_t* d = f->alph + 1; uint32_t n = f->alph_n - 1; size_t tot = (size_t)w * h;
    if (comp == 0) { if (n < tot) return 0; memcpy(a, d, tot); }
    else if (comp == 1) {
        int ww = w, hh = h; uint32_t* px = 0;
        if (!wl_dekodieren(d, n, 1, &ww, &hh, &px)) return 0;
        for (size_t i = 0; i < tot; i++) a[i] = (uint8_t)(px[i] >> 8);
        W_FREE(px);
    } else return 0;
    if (filt) {
        for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
            uint8_t* c = a + (size_t)y * w + x; int pr;
            if (y == 0) pr = x ? c[-1] : 0;
            else if (x == 0) pr = c[-w];
            else if (filt == 1) pr = c[-1];
            else if (filt == 2) pr = c[-w];
            else { pr = c[-1] + c[-w] - c[-w - 1]; pr = pr < 0 ? 0 : pr > 255 ? 255 : pr; }
            *c = (uint8_t)(*c + pr);
        }
    }
    return 1;
}

/* Rahmen -> ARGB (w*h, eigener Puffer) */
static uint32_t* fr_dekodieren(const wp_fr* f, int* pw, int* ph) {
    int w, h; if (!kopf_masse(f, &w, &h)) return 0;
    uint32_t* out = 0;
    if (f->ll) {
        if (!wl_dekodieren(f->bild, f->bild_n, 0, &w, &h, &out)) return 0;
    } else {
        v8_t* V = v8_dekodieren(f->bild, f->bild_n); if (!V) return 0;
        out = (uint32_t*)W_ALLOC((size_t)w * h * 4);
        if (!out) { v8_frei(V); return 0; }
        v8_nach_argb(V, out); v8_frei(V);
        if (f->alph) {
            uint8_t* a = (uint8_t*)W_ALLOC((size_t)w * h);
            if (a) { if (alpha_dekodieren(f, w, h, a)) for (size_t i = 0; i < (size_t)w * h; i++) out[i] = (out[i] & 0x00ffffffu) | ((uint32_t)a[i] << 24); W_FREE(a); }
        }
    }
    *pw = w; *ph = h; return out;
}

webp_t* webp_neu(const uint8_t* d, uint32_t n) {
    if (n < 20 || le32(d) != FOURCC('R','I','F','F') || le32(d + 8) != FOURCC('W','E','B','P')) return 0;
    uint32_t rs = le32(d + 4); if (rs + 8 < n) n = rs + 8;
    webp_t* W = (webp_t*)W_ALLOC(sizeof *W); if (!W) return 0;
    W->d = d; W->n = n;
    uint32_t o = 12; int vp8x = 0, cw = 0, ch = 0; wp_fr single; memset(&single, 0, sizeof single); int have_single = 0;
    while (o + 8 <= n) {
        uint32_t t = le32(d + o), s = le32(d + o + 4); o += 8;
        if (s > n - o) s = n - o;
        if (t == FOURCC('V','P','8','X') && s >= 10) { vp8x = 1; W->anim = (d[o] >> 1) & 1; cw = (int)le24(d + o + 4) + 1; ch = (int)le24(d + o + 7) + 1; }
        else if (t == FOURCC('A','N','I','M') && s >= 6) { W->bg = le32(d + o); W->loop = d[o + 4] | (d[o + 5] << 8); }
        else if (t == FOURCC('A','N','M','F') && s >= 16) {
            wp_fr f; memset(&f, 0, sizeof f);
            f.x = le24(d + o) * 2; f.y = le24(d + o + 3) * 2; f.w = le24(d + o + 6) + 1; f.h = le24(d + o + 9) + 1; f.dauer = le24(d + o + 12);
            f.blend = !((d[o + 15] >> 1) & 1); f.dispose = d[o + 15] & 1;
            if (sub_chunks(d + o + 16, s - 16, &f)) fr_add(W, &f);
        }
        else if (t == FOURCC('A','L','P','H') && !have_single) { single.alph = d + o; single.alph_n = s; }
        else if ((t == FOURCC('V','P','8',' ') || t == FOURCC('V','P','8','L')) && !have_single) {
            single.bild = d + o; single.bild_n = s; single.ll = t == FOURCC('V','P','8','L'); have_single = 1;
        }
        o += s + (s & 1);
    }
    if (W->anim && W->nfr) { if (!vp8x) { webp_frei(W); return 0; } W->w = cw; W->h = ch; }
    else if (have_single) {
        W->anim = 0; int w, h; if (!kopf_masse(&single, &w, &h)) { webp_frei(W); return 0; }
        single.w = (uint32_t)w; single.h = (uint32_t)h; W->w = w; W->h = h;
        if (!fr_add(W, &single)) { webp_frei(W); return 0; }
    } else { webp_frei(W); return 0; }
    if ((int64_t)W->w * W->h > 64 * 1024 * 1024) { webp_frei(W); return 0; }
    return W;
}
void webp_masse(const webp_t* w, int* b, int* h, int* an, int* fr) { *b = w->w; *h = w->h; *an = w->anim; *fr = w->nfr; }
void webp_zurueck(webp_t* w) { w->cur = 0; w->have = 0; }
void webp_frei(webp_t* w) { if (!w) return; if (w->fr) W_FREE(w->fr); if (w->cv) W_FREE(w->cv); W_FREE(w); }

int webp_kopf(const uint8_t* d, uint32_t n, int* bw, int* bh, int* an) {
    if (n < 20 || le32(d) != FOURCC('R','I','F','F') || le32(d + 8) != FOURCC('W','E','B','P')) return 0;
    uint32_t t = le32(d + 12);
    if (t == FOURCC('V','P','8','X') && n >= 30) { *an = (d[20] >> 1) & 1; *bw = (int)le24(d + 24) + 1; *bh = (int)le24(d + 27) + 1; return 1; }
    wp_fr f; memset(&f, 0, sizeof f); *an = 0;
    if (t == FOURCC('V','P','8',' ') || t == FOURCC('V','P','8','L')) {
        f.bild = d + 20; f.bild_n = n - 20; f.ll = t == FOURCC('V','P','8','L'); return kopf_masse(&f, bw, bh);
    }
    return 0;
}

static void mische(uint32_t* dst, uint32_t s) {
    uint32_t sa = s >> 24; if (sa == 255) { *dst = s; return; } if (sa == 0) return;
    uint32_t d = *dst, da = d >> 24; if (da == 0) { *dst = s; return; }
    uint32_t dd = da * (255 - sa) / 255, oa = sa + dd;
    uint32_t r = (((s >> 16) & 255) * sa + ((d >> 16) & 255) * dd) / oa, g = (((s >> 8) & 255) * sa + ((d >> 8) & 255) * dd) / oa, b = ((s & 255) * sa + (d & 255) * dd) / oa;
    *dst = (oa << 24) | (r << 16) | (g << 8) | b;
}

int webp_naechstes(webp_t* W, uint32_t* out, int* dauer) {
    size_t tot = (size_t)W->w * W->h;
    if (!W->anim) {
        int w, h; uint32_t* p = fr_dekodieren(&W->fr[0], &w, &h); if (!p) return 0;
        memcpy(out, p, tot * 4); W_FREE(p); if (dauer) *dauer = 0; return 1;
    }
    if (!W->cv) { W->cv = (uint32_t*)W_ALLOC(tot * 4); if (!W->cv) return 0; }
    if (W->cur >= W->nfr) W->cur = 0;
    if (W->cur == 0) { memset(W->cv, 0, tot * 4); W->pdisp = 0; }
    else if (W->pdisp) {
        for (int y = W->py0; y < W->py0 + W->ph0 && y < W->h; y++) for (int x = W->px0; x < W->px0 + W->pw0 && x < W->w; x++) W->cv[(size_t)y * W->w + x] = 0;
    }
    wp_fr* f = &W->fr[W->cur];
    int fw, fh; uint32_t* p = fr_dekodieren(f, &fw, &fh);
    if (p) {
        for (int y = 0; y < fh; y++) { int cy = (int)f->y + y; if (cy >= W->h) break;
            for (int x = 0; x < fw; x++) { int cx = (int)f->x + x; if (cx >= W->w) break;
                uint32_t* dp = &W->cv[(size_t)cy * W->w + cx]; if (f->blend) mische(dp, p[(size_t)y * fw + x]); else *dp = p[(size_t)y * fw + x]; } }
        W_FREE(p);
    }
    W->px0 = (int)f->x; W->py0 = (int)f->y; W->pw0 = fw; W->ph0 = fh; W->pdisp = f->dispose;
    memcpy(out, W->cv, tot * 4);
    if (dauer) *dauer = (int)f->dauer;
    W->cur++;
    return 1;
}

#ifdef WEBP_HOST
int main(int argc, char** argv) {
    FILE* fp = fopen(argv[1], "rb"); if (!fp) return 2; fseek(fp, 0, SEEK_END); long n = ftell(fp); fseek(fp, 0, SEEK_SET);
    uint8_t* d = malloc(n); if (fread(d, 1, n, fp) != (size_t)n) return 2; fclose(fp);
    webp_t* w = webp_neu(d, (uint32_t)n); if (!w) { fprintf(stderr, "webp_neu fehlgeschlagen\n"); return 1; }
    int bw, bh, an, nf; webp_masse(w, &bw, &bh, &an, &nf);
    uint32_t* cv = malloc((size_t)bw * bh * 4);
    FILE* o = fopen(argv[2], "wb"); fprintf(o, "%d %d %d\n", bw, bh, nf);
    for (int i = 0; i < nf; i++) { int dau = 0; if (!webp_naechstes(w, cv, &dau)) { fprintf(stderr, "Rahmen %d fehlgeschlagen\n", i); return 1; } fwrite(&dau, 4, 1, o); fwrite(cv, 4, (size_t)bw * bh, o); }
    fclose(o); return 0;
}
#endif
