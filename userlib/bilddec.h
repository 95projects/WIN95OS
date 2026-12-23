/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef BILDDEC_H
#define BILDDEC_H

/*
 * bilddec.h — Bild-Dekoder fuer Win95OS (Header-only, reines C, ohne Systemaufrufe).
 *
 *   BMP   1/4/8/16/24/32 Bit, RLE4/RLE8, Bitfelder, bottom-up und top-down
 *   PNG   alle Farbtypen und Tiefen (1..16 Bit), Adam7-Interlace, tRNS-Transparenz
 *   JPEG  Baseline-/Extended-Sequential (Huffman), 1 oder 3 Komponenten, beliebige
 *         Unterabtastung, Restart-Intervalle. Progressive (SOF2). NICHT: Arithmetic, CMYK.
 *   GIF   erstes Bild (keine Animation), Interlace, Transparenz
 *
 * Aufruf: bd_t c = {0}; c.d/c.n = Dateiinhalt; c.arb/c.arb_n = Arbeitsspeicher;
 *         c.ziel/c.ziel_px = Ausgabe (0xAARRGGBB, zeilenweise); dann bild_dekodieren(&c).
 *   Rueckgabe 0 = ok (c.w, c.h, c.format gesetzt), sonst c.fehler = Text.
 * Arbeitsspeicher-Bedarf (grob): PNG = entpackte Zeilendaten (bis w*h*8 Byte),
 *   JPEG = w*h*Komponenten (+Rand), GIF = w*h, BMP-RLE = w*h.
 * Der Speicher wird nicht initialisiert vorausgesetzt (wird selbst genullt, wo noetig).
 */

#include <stdint.h>

/* Optionaler Haken fuer lange Schleifen: der Kernel setzt hier timer_lebenszeichen() ein
 * (Notbremse). In Anwenderprogrammen leer. */
#ifndef BD_TICK
#define BD_TICK() ((void)0)
#endif

typedef struct {
    const uint8_t* d; uint64_t n;          /* Eingabe */
    uint8_t* arb; uint64_t arb_n;          /* Arbeitsspeicher */
    uint32_t* ziel; uint64_t ziel_px;      /* Ausgabe + Kapazitaet in Pixeln */
    int w, h;
    const char* fehler;
    const char* format;
    uint64_t arb_pos;
    /* animiertes GIF: gif_anim = 1 -> jeder Aufruf setzt EIN weiteres Bild auf die Leinwand ziel (Entsorgung des vorigen Bildes inklusive),
     * gif_vor = Sicherung der Leinwand (w*h) fuer "zum vorigen Bild zurueck"; gif_pos/gif_dauer/gif_fertig sind Zustand bzw. Ergebnis. */
    int gif_anim, gif_dauer, gif_fertig, gif_disp_vor, gif_rx, gif_ry, gif_rw, gif_rh;
    uint64_t gif_pos; uint32_t* gif_vor;
} bd_t;

/* ───────────── Hilfen ───────────── */
static inline uint32_t bd_le16(const uint8_t* p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8); }
static inline uint32_t bd_le32(const uint8_t* p) { return bd_le16(p) | (bd_le16(p + 2) << 16); }
static inline uint32_t bd_be16(const uint8_t* p) { return ((uint32_t)p[0] << 8) | p[1]; }
static inline uint32_t bd_be32(const uint8_t* p) { return (bd_be16(p) << 16) | bd_be16(p + 2); }

static int bd_fail(bd_t* c, const char* t) { if (!c->fehler) c->fehler = t; return -1; }

static void* bd_alloc(bd_t* c, uint64_t bytes) {
    uint64_t p = (c->arb_pos + 15) & ~15ULL;
    if (bytes > c->arb_n || p > c->arb_n - bytes) return 0;
    c->arb_pos = p + bytes;
    return c->arb + p;
}
static void bd_zero(void* p, uint64_t n) { uint8_t* b = (uint8_t*)p; for (uint64_t i = 0; i < n; i++) b[i] = 0; }
static int bd_masse_ok(bd_t* c, int64_t w, int64_t h) {
    if (w <= 0 || h <= 0) return bd_fail(c, "Ungueltige Bildgroesse");
    if (w > 65535 || h > 65535 || (uint64_t)w * (uint64_t)h > c->ziel_px) return bd_fail(c, "Bild zu gross fuer den verfuegbaren Speicher");
    c->w = (int)w; c->h = (int)h;
    return 0;
}
static inline uint32_t bd_argb(int a, int r, int g, int b) { return ((uint32_t)a << 24) | ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b; }

/* ═══════════════════════════════════════════
 * BMP
 * ═══════════════════════════════════════════ */
static int bd_maske(uint32_t m, int* sh, int* bits) {
    if (!m) return 0;
    int s = 0; while (!((m >> s) & 1)) s++;
    int b = 0; while (((m >> (s + b)) & 1) && s + b < 32) b++;
    *sh = s; *bits = b; return 1;
}
static inline int bd_skal8(uint32_t v, int bits) { return bits >= 8 ? (int)(v >> (bits - 8)) : (int)(v * 255u / ((1u << bits) - 1u)); }

static int bd_bmp(bd_t* c) {
    const uint8_t* d = c->d; uint64_t n = c->n;
    if (n < 26) return bd_fail(c, "BMP: Datei zu kurz");
    uint32_t off = bd_le32(d + 10), hsz = bd_le32(d + 14);
    int64_t w, h; int bpp, comp = 0, topdown = 0; uint32_t ncol = 0;
    if (hsz == 12) { w = (int64_t)bd_le16(d + 18); h = (int64_t)bd_le16(d + 20); bpp = (int)bd_le16(d + 24); }
    else if (hsz >= 40 && n >= 14 + 40) {
        w = (int32_t)bd_le32(d + 18); h = (int32_t)bd_le32(d + 22); bpp = (int)bd_le16(d + 28);
        comp = (int)bd_le32(d + 30); ncol = bd_le32(d + 46);
        if (h < 0) { topdown = 1; h = -h; }
    } else return bd_fail(c, "BMP: unbekannter Kopf");
    if (w < 0) return bd_fail(c, "BMP: negative Breite");
    if (bd_masse_ok(c, w, h)) return -1;
    if (comp != 0 && comp != 1 && comp != 2 && comp != 3 && comp != 6) return bd_fail(c, "BMP: Kompression nicht unterstuetzt");
    if (bpp != 1 && bpp != 4 && bpp != 8 && bpp != 16 && bpp != 24 && bpp != 32) return bd_fail(c, "BMP: Farbtiefe nicht unterstuetzt");
    if ((comp == 1 && bpp != 8) || (comp == 2 && bpp != 4)) return bd_fail(c, "BMP: RLE passt nicht zur Farbtiefe");

    uint32_t pal[256]; int npal = 0;
    if (bpp <= 8) {
        int es = hsz == 12 ? 3 : 4;
        npal = ncol ? (int)ncol : (1 << bpp); if (npal > 256) npal = 256;
        uint64_t po = 14ULL + hsz;
        if (po + (uint64_t)npal * es > n) return bd_fail(c, "BMP: Palette abgeschnitten");
        for (int i = 0; i < npal; i++) { const uint8_t* e = d + po + (uint64_t)i * es; pal[i] = bd_argb(255, e[2], e[1], e[0]); }
        for (int i = npal; i < 256; i++) pal[i] = bd_argb(255, 0, 0, 0);
    }
    uint32_t rm = 0, gm = 0, bm = 0, am = 0;
    if (bpp == 16) { rm = 0x7C00; gm = 0x03E0; bm = 0x001F; }
    else if (bpp == 32) { rm = 0x00FF0000; gm = 0x0000FF00; bm = 0x000000FF; }
    if ((comp == 3 || comp == 6) && (bpp == 16 || bpp == 32)) {
        if (n < 14 + 52) return bd_fail(c, "BMP: Masken fehlen");
        rm = bd_le32(d + 54); gm = bd_le32(d + 58); bm = bd_le32(d + 62);
        if (hsz >= 56 && n >= 70) am = bd_le32(d + 66);
    } else if (hsz >= 108 && bpp == 32 && n >= 70) am = bd_le32(d + 66);
    int rs = 0, rb = 8, gs = 0, gb = 8, bs = 0, bb = 8, as_ = 0, ab = 8;
    if (bpp == 16 || bpp == 32) {
        if (!bd_maske(rm, &rs, &rb) || !bd_maske(gm, &gs, &gb) || !bd_maske(bm, &bs, &bb)) return bd_fail(c, "BMP: ungueltige Farbmasken");
        if (!bd_maske(am, &as_, &ab)) am = 0;
    }
    int W = (int)w, H = (int)h;
    if (off >= n) return bd_fail(c, "BMP: Pixeldaten fehlen");

    uint8_t* idx = 0;
    if (comp == 1 || comp == 2) {      /* RLE -> Indexebene */
        idx = (uint8_t*)bd_alloc(c, (uint64_t)W * H);
        if (!idx) return bd_fail(c, "Zu wenig Arbeitsspeicher");
        bd_zero(idx, (uint64_t)W * H);
        uint64_t p = off; int x = 0, y = 0;     /* y von unten (bottom-up) gezaehlt */
        while (p + 1 < n && y < H) {
            uint8_t a = d[p], b = d[p + 1]; p += 2;
            if (a) {
                for (int i = 0; i < a; i++) {
                    uint8_t v = comp == 1 ? b : ((i & 1) ? (b & 15) : (b >> 4));
                    if (x < W) { int row = topdown ? y : H - 1 - y; idx[(uint64_t)row * W + x] = v; }
                    x++;
                }
            } else if (b == 0) { x = 0; y++; }
            else if (b == 1) break;
            else if (b == 2) { if (p + 1 >= n) break; x += d[p]; y += d[p + 1]; p += 2; }
            else {
                int cnt = b; int bytes = comp == 1 ? cnt : (cnt + 1) / 2;
                if (p + (uint64_t)bytes > n) break;
                for (int i = 0; i < cnt; i++) {
                    uint8_t v = comp == 1 ? d[p + i] : ((i & 1) ? (d[p + i / 2] & 15) : (d[p + i / 2] >> 4));
                    if (x < W && y < H) { int row = topdown ? y : H - 1 - y; idx[(uint64_t)row * W + x] = v; }
                    x++;
                }
                p += (uint64_t)bytes; if (bytes & 1) p++;
            }
        }
        for (int yy = 0; yy < H; yy++) for (int xx = 0; xx < W; xx++) c->ziel[(uint64_t)yy * W + xx] = pal[idx[(uint64_t)yy * W + xx]];
        c->format = comp == 1 ? "BMP (RLE8)" : "BMP (RLE4)";
        return 0;
    }
    uint64_t stride = (((uint64_t)W * bpp + 31) / 32) * 4;
    if ((uint64_t)off + stride * (uint64_t)H > n) return bd_fail(c, "BMP: Pixeldaten abgeschnitten");
    int any_alpha = 0;
    for (int y = 0; y < H; y++) {
        BD_TICK();
        const uint8_t* row = d + off + stride * (uint64_t)(topdown ? y : H - 1 - y);
        uint32_t* o = c->ziel + (uint64_t)y * W;
        for (int x = 0; x < W; x++) {
            uint32_t px;
            if (bpp == 1) px = pal[(row[x >> 3] >> (7 - (x & 7))) & 1];
            else if (bpp == 4) px = pal[(x & 1) ? (row[x >> 1] & 15) : (row[x >> 1] >> 4)];
            else if (bpp == 8) px = pal[row[x]];
            else if (bpp == 24) px = bd_argb(255, row[x * 3 + 2], row[x * 3 + 1], row[x * 3]);
            else {
                uint32_t v = bpp == 16 ? bd_le16(row + x * 2) : bd_le32(row + x * 4);
                int a = 255;
                if (am) { a = bd_skal8((v & am) >> as_, ab); if (a) any_alpha = 1; }
                px = bd_argb(a, bd_skal8((v & rm) >> rs, rb), bd_skal8((v & gm) >> gs, gb), bd_skal8((v & bm) >> bs, bb));
            }
            o[x] = px;
        }
    }
    if (am && !any_alpha) for (uint64_t i = 0; i < (uint64_t)W * H; i++) c->ziel[i] |= 0xFF000000u;
    c->format = "BMP";
    return 0;
}

/* ═══════════════════════════════════════════
 * Inflate (zlib/deflate) — fuer PNG
 * ═══════════════════════════════════════════ */
typedef struct { uint16_t counts[16]; uint16_t symbols[288]; } bd_tree;

typedef struct {
    const uint8_t *p, *end;          /* aktueller IDAT-Block */
    const uint8_t *nextc, *fend;     /* naechster Chunk / Dateiende */
    uint32_t bitbuf; int bitcnt;
    uint8_t* out; uint64_t outn, outcap;
    int err;
} bd_inf;

static int bd_inf_byte(bd_inf* s) {
    { static unsigned zaehler; if ((++zaehler & 0x3FFF) == 0) BD_TICK(); }
    while (s->p >= s->end) {
        if (s->nextc + 12 > s->fend) { s->err = 1; return 0; }
        uint32_t len = bd_be32(s->nextc);
        const uint8_t* typ = s->nextc + 4; const uint8_t* dat = s->nextc + 8;
        if ((uint64_t)(s->fend - dat) < (uint64_t)len) { s->err = 1; return 0; }
        s->nextc = dat + len + 4 > s->fend ? s->fend : dat + len + 4;
        if (typ[0] == 'I' && typ[1] == 'D' && typ[2] == 'A' && typ[3] == 'T') { s->p = dat; s->end = dat + len; }
        else if (typ[0] == 'I' && typ[1] == 'E' && typ[2] == 'N' && typ[3] == 'D') { s->err = 1; return 0; }
    }
    return *s->p++;
}
static int bd_inf_bit(bd_inf* s) {
    if (s->bitcnt == 0) { s->bitbuf = (uint32_t)bd_inf_byte(s); s->bitcnt = 8; }
    int b = (int)(s->bitbuf & 1); s->bitbuf >>= 1; s->bitcnt--; return b;
}
static uint32_t bd_inf_bits(bd_inf* s, int n) { uint32_t v = 0; for (int i = 0; i < n; i++) v |= (uint32_t)bd_inf_bit(s) << i; return v; }

static void bd_tree_bauen(bd_tree* t, const uint8_t* len, int num) {
    uint16_t offs[16];
    for (int i = 0; i < 16; i++) t->counts[i] = 0;
    for (int i = 0; i < num; i++) t->counts[len[i]]++;
    t->counts[0] = 0;
    offs[0] = 0; offs[1] = 0;
    for (int i = 1; i < 15; i++) offs[i + 1] = (uint16_t)(offs[i] + t->counts[i]);
    for (int i = 0; i < num; i++) if (len[i]) t->symbols[offs[len[i]]++] = (uint16_t)i;
}
static int bd_tree_dekodieren(bd_inf* s, const bd_tree* t) {
    int code = 0, first = 0, index = 0;
    for (int len = 1; len <= 15; len++) {
        code |= bd_inf_bit(s);
        int count = t->counts[len];
        if (code - count < first) return t->symbols[index + (code - first)];
        index += count; first += count; first <<= 1; code <<= 1;
        if (s->err) return -1;
    }
    return -1;
}

static const uint16_t bd_lbase[29] = { 3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258 };
static const uint8_t  bd_lext[29]  = { 0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0 };
static const uint16_t bd_dbase[30] = { 1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577 };
static const uint8_t  bd_dext[30]  = { 0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13 };

static int bd_inf_block(bd_inf* s, const bd_tree* lt, const bd_tree* dt) {
    for (;;) {
        int sym = bd_tree_dekodieren(s, lt);
        if (sym < 0 || s->err) return -1;
        if (sym < 256) { if (s->outn >= s->outcap) return -2; s->out[s->outn++] = (uint8_t)sym; }
        else if (sym == 256) return 0;
        else {
            sym -= 257; if (sym >= 29) return -1;
            uint32_t len = bd_lbase[sym] + bd_inf_bits(s, bd_lext[sym]);
            int ds = bd_tree_dekodieren(s, dt);
            if (ds < 0 || ds >= 30) return -1;
            uint32_t dist = bd_dbase[ds] + bd_inf_bits(s, bd_dext[ds]);
            if (dist > s->outn) return -1;
            if (s->outn + len > s->outcap) return -2;
            for (uint32_t i = 0; i < len; i++) { s->out[s->outn] = s->out[s->outn - dist]; s->outn++; }
        }
    }
}

/* 0 = ok, -1 = Datenfehler, -2 = Ausgabepuffer voll (Rest verworfen) */
static int bd_inflate(bd_inf* s) {
    static const uint8_t ord[19] = { 16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15 };
    int fin;
    bd_inf_byte(s); bd_inf_byte(s);                 /* zlib-Kopf */
    if (s->err) return -1;
    do {
        fin = bd_inf_bit(s);
        int typ = (int)bd_inf_bits(s, 2);
        if (typ == 0) {
            s->bitcnt = 0;
            int l = bd_inf_byte(s); l |= bd_inf_byte(s) << 8;
            bd_inf_byte(s); bd_inf_byte(s);
            if (s->err) return -1;
            for (int i = 0; i < l; i++) { int b = bd_inf_byte(s); if (s->err) return -1; if (s->outn >= s->outcap) return -2; s->out[s->outn++] = (uint8_t)b; }
        } else if (typ == 1 || typ == 2) {
            bd_tree lt, dt; uint8_t lens[320];
            if (typ == 1) {
                for (int i = 0; i < 144; i++) lens[i] = 8;
                for (int i = 144; i < 256; i++) lens[i] = 9;
                for (int i = 256; i < 280; i++) lens[i] = 7;
                for (int i = 280; i < 288; i++) lens[i] = 8;
                bd_tree_bauen(&lt, lens, 288);
                for (int i = 0; i < 30; i++) lens[i] = 5;
                bd_tree_bauen(&dt, lens, 30);
            } else {
                int hlit = (int)bd_inf_bits(s, 5) + 257, hdist = (int)bd_inf_bits(s, 5) + 1, hclen = (int)bd_inf_bits(s, 4) + 4;
                if (hlit > 286 || hdist > 30) return -1;
                uint8_t cl[19]; for (int i = 0; i < 19; i++) cl[i] = 0;
                for (int i = 0; i < hclen; i++) cl[ord[i]] = (uint8_t)bd_inf_bits(s, 3);
                bd_tree ct; bd_tree_bauen(&ct, cl, 19);
                int num = 0;
                while (num < hlit + hdist) {
                    int sym = bd_tree_dekodieren(s, &ct);
                    if (sym < 0 || s->err) return -1;
                    if (sym < 16) lens[num++] = (uint8_t)sym;
                    else {
                        uint8_t prev = 0; int rep;
                        if (sym == 16) { if (num == 0) return -1; prev = lens[num - 1]; rep = 3 + (int)bd_inf_bits(s, 2); }
                        else if (sym == 17) rep = 3 + (int)bd_inf_bits(s, 3);
                        else rep = 11 + (int)bd_inf_bits(s, 7);
                        if (num + rep > hlit + hdist) return -1;
                        while (rep--) lens[num++] = prev;
                    }
                }
                bd_tree_bauen(&lt, lens, hlit);
                bd_tree_bauen(&dt, lens + hlit, hdist);
            }
            int r = bd_inf_block(s, &lt, &dt);
            if (r) return r;
        } else return -1;
    } while (!fin);
    return 0;
}

/* ═══════════════════════════════════════════
 * PNG
 * ═══════════════════════════════════════════ */
static inline int bd_paeth(int a, int b, int c) {
    int p = a + b - c, pa = p > a ? p - a : a - p, pb = p > b ? p - b : b - p, pc = p > c ? p - c : c - p;
    return (pa <= pb && pa <= pc) ? a : (pb <= pc ? b : c);
}

static int bd_png(bd_t* c) {
    const uint8_t* d = c->d; uint64_t n = c->n;
    if (n < 33) return bd_fail(c, "PNG: Datei zu kurz");
    uint64_t pos = 8;
    int w = 0, h = 0, depth = 0, ct = 0, il = 0, have_hdr = 0;
    uint32_t pal[256]; int npal = 0; uint8_t trns_a[256]; int trns_n = 0;
    uint32_t key_r = 0, key_g = 0, key_b = 0; int have_key = 0;
    for (int i = 0; i < 256; i++) trns_a[i] = 255;
    const uint8_t* idat_chunk = 0;
    while (pos + 12 <= n) {
        uint32_t len = bd_be32(d + pos); const uint8_t* t = d + pos + 4; const uint8_t* cd = d + pos + 8;
        if (!(t[0] == 'I' && t[1] == 'D' && t[2] == 'A' && t[3] == 'T') && pos + 12 + (uint64_t)len > n) return bd_fail(c, "PNG: Chunk abgeschnitten");
        if (t[0] == 'I' && t[1] == 'H' && t[2] == 'D' && t[3] == 'R' && len >= 13) {
            w = (int)bd_be32(cd); h = (int)bd_be32(cd + 4); depth = cd[8]; ct = cd[9]; il = cd[12]; have_hdr = 1;
            if (cd[10] != 0 || cd[11] != 0) return bd_fail(c, "PNG: unbekannte Kompression/Filter");
        } else if (t[0] == 'P' && t[1] == 'L' && t[2] == 'T' && t[3] == 'E') {
            npal = (int)(len / 3); if (npal > 256) npal = 256;
            for (int i = 0; i < npal; i++) pal[i] = bd_argb(255, cd[i * 3], cd[i * 3 + 1], cd[i * 3 + 2]);
        } else if (t[0] == 't' && t[1] == 'R' && t[2] == 'N' && t[3] == 'S') {
            if (ct == 3) { trns_n = (int)len > 256 ? 256 : (int)len; for (int i = 0; i < trns_n; i++) trns_a[i] = cd[i]; }
            else if (ct == 0 && len >= 2) { key_g = bd_be16(cd); have_key = 1; }
            else if (ct == 2 && len >= 6) { key_r = bd_be16(cd); key_g = bd_be16(cd + 2); key_b = bd_be16(cd + 4); have_key = 1; }
        } else if (t[0] == 'I' && t[1] == 'D' && t[2] == 'A' && t[3] == 'T') { idat_chunk = d + pos; break; }
        pos += 12 + (uint64_t)len;
    }
    if (!have_hdr) return bd_fail(c, "PNG: IHDR fehlt");
    if (!idat_chunk) return bd_fail(c, "PNG: keine Bilddaten");
    if (bd_masse_ok(c, w, h)) return -1;
    int ch;
    switch (ct) { case 0: ch = 1; break; case 2: ch = 3; break; case 3: ch = 1; break; case 4: ch = 2; break; case 6: ch = 4; break; default: return bd_fail(c, "PNG: unbekannter Farbtyp"); }
    if (!(depth == 1 || depth == 2 || depth == 4 || depth == 8 || depth == 16)) return bd_fail(c, "PNG: ungueltige Bittiefe");
    if ((ct == 2 || ct == 4 || ct == 6) && depth < 8) return bd_fail(c, "PNG: ungueltige Bittiefe");
    if (ct == 3 && depth == 16) return bd_fail(c, "PNG: ungueltige Bittiefe");
    int bpp_bits = ch * depth, bpp = bpp_bits >= 8 ? bpp_bits / 8 : 1;
    /* Durchgaenge: Nicht-Interlace = 1 Durchgang */
    static const int sx[7] = { 0, 4, 0, 2, 0, 1, 0 }, sy[7] = { 0, 0, 4, 0, 2, 0, 1 }, dx[7] = { 8, 8, 4, 4, 2, 2, 1 }, dy[7] = { 8, 8, 8, 4, 4, 2, 2 };
    int np = il ? 7 : 1;
    uint64_t raw = 0; int pw[7], ph[7]; uint64_t pst[7];
    for (int p = 0; p < np; p++) {
        if (il) { pw[p] = (w - sx[p] + dx[p] - 1) / dx[p]; ph[p] = (h - sy[p] + dy[p] - 1) / dy[p]; if (w <= sx[p] || h <= sy[p]) { pw[p] = 0; ph[p] = 0; } }
        else { pw[p] = w; ph[p] = h; }
        pst[p] = ((uint64_t)pw[p] * bpp_bits + 7) / 8;
        if (pw[p] > 0 && ph[p] > 0) raw += (pst[p] + 1) * (uint64_t)ph[p];
    }
    uint8_t* buf = (uint8_t*)bd_alloc(c, raw ? raw : 1);
    if (!buf) return bd_fail(c, "Zu wenig Arbeitsspeicher (Bild zu gross)");
    bd_inf s; s.p = s.end = idat_chunk; s.nextc = idat_chunk; s.fend = d + n; s.bitbuf = 0; s.bitcnt = 0;
    s.out = buf; s.outn = 0; s.outcap = raw; s.err = 0;
    int r = bd_inflate(&s);
    if (r == -1) return bd_fail(c, "PNG: Datenstrom beschaedigt");
    if (s.outn < raw) { /* fehlende Daten: Rest mit 0 fuellen, trotzdem anzeigen */ bd_zero(buf + s.outn, raw - s.outn); }

    uint64_t off = 0;
    for (int p = 0; p < np; p++) {
        if (pw[p] <= 0 || ph[p] <= 0) continue;
        uint64_t st = pst[p];
        for (int y = 0; y < ph[p]; y++) {
            BD_TICK();
            uint8_t* row = buf + off + (uint64_t)y * (st + 1);
            int ft = row[0]; uint8_t* cur = row + 1;
            const uint8_t* up = y ? row - (st + 1) + 1 : 0;
            for (uint64_t i = 0; i < st; i++) {
                int a = i >= (uint64_t)bpp ? cur[i - bpp] : 0, b = up ? up[i] : 0, cc = (up && i >= (uint64_t)bpp) ? up[i - bpp] : 0;
                int x = cur[i];
                switch (ft) {
                    case 1: x += a; break;
                    case 2: x += b; break;
                    case 3: x += (a + b) >> 1; break;
                    case 4: x += bd_paeth(a, b, cc); break;
                    default: break;
                }
                cur[i] = (uint8_t)x;
            }
            /* in Pixel wandeln */
            int oy = il ? sy[p] + y * dy[p] : y;
            for (int x = 0; x < pw[p]; x++) {
                int ox = il ? sx[p] + x * dx[p] : x;
                uint32_t px;
                if (ct == 3) {
                    int idx;
                    if (depth == 8) idx = cur[x];
                    else { int bit = x * depth; idx = (cur[bit >> 3] >> (8 - depth - (bit & 7))) & ((1 << depth) - 1); }
                    px = idx < npal ? pal[idx] : bd_argb(255, 0, 0, 0);
                    if (idx < 256) px = (px & 0x00FFFFFFu) | ((uint32_t)trns_a[idx] << 24);
                } else if (ct == 0) {
                    uint32_t v; int g;
                    if (depth == 16) { v = bd_be16(cur + x * 2); g = (int)(v >> 8); }
                    else if (depth == 8) { v = cur[x]; g = (int)v; }
                    else { int bit = x * depth; v = (uint32_t)((cur[bit >> 3] >> (8 - depth - (bit & 7))) & ((1 << depth) - 1)); g = (int)(v * 255u / ((1u << depth) - 1u)); }
                    px = bd_argb((have_key && v == key_g) ? 0 : 255, g, g, g);
                } else if (ct == 4) {
                    int g = depth == 16 ? cur[x * 4] : cur[x * 2], a = depth == 16 ? cur[x * 4 + 2] : cur[x * 2 + 1];
                    px = bd_argb(a, g, g, g);
                } else if (ct == 2) {
                    int cs = depth == 16 ? 2 : 1; const uint8_t* q = cur + x * 3 * cs;
                    uint32_t vr = depth == 16 ? bd_be16(q) : q[0], vg = depth == 16 ? bd_be16(q + 2) : q[1], vb = depth == 16 ? bd_be16(q + 4) : q[2];
                    px = bd_argb((have_key && vr == key_r && vg == key_g && vb == key_b) ? 0 : 255,
                                 depth == 16 ? (int)(vr >> 8) : (int)vr, depth == 16 ? (int)(vg >> 8) : (int)vg, depth == 16 ? (int)(vb >> 8) : (int)vb);
                } else {
                    const uint8_t* q = cur + x * 4 * (depth == 16 ? 2 : 1); int cs = depth == 16 ? 2 : 1;
                    px = bd_argb(q[3 * cs], q[0], q[cs], q[2 * cs]);
                }
                c->ziel[(uint64_t)oy * w + ox] = px;
            }
        }
        off += (st + 1) * (uint64_t)ph[p];
    }
    c->format = il ? "PNG (Interlace)" : "PNG";
    return 0;
}

/* ═══════════════════════════════════════════
 * GIF (erstes Bild)
 * ═══════════════════════════════════════════ */
typedef struct { const uint8_t* d; uint64_t n, pos; int blk_left; int bits, nbits; int ende; } bd_gifbits;

static int bd_gif_byte(bd_gifbits* g) {
    { static unsigned zaehler; if ((++zaehler & 0x3FFF) == 0) BD_TICK(); }
    if (g->blk_left == 0) {
        if (g->pos >= g->n) { g->ende = 1; return 0; }
        g->blk_left = g->d[g->pos++];
        if (g->blk_left == 0) { g->ende = 1; return 0; }
    }
    if (g->pos >= g->n) { g->ende = 1; return 0; }
    g->blk_left--; return g->d[g->pos++];
}

static int bd_gif(bd_t* c) {
    const uint8_t* d = c->d; uint64_t n = c->n;
    if (n < 13) return bd_fail(c, "GIF: Datei zu kurz");
    int W = (int)bd_le16(d + 6), H = (int)bd_le16(d + 8), flags = d[10];
    uint64_t pos = 13;
    uint32_t gpal[256]; int gn = 0;
    if (flags & 0x80) {
        gn = 2 << (flags & 7);
        if (pos + (uint64_t)gn * 3 > n) return bd_fail(c, "GIF: Palette abgeschnitten");
        for (int i = 0; i < gn; i++) gpal[i] = bd_argb(255, d[pos + i * 3], d[pos + i * 3 + 1], d[pos + i * 3 + 2]);
        pos += (uint64_t)gn * 3;
    }
    int transp = -1, disp = 0, delay = 0;
    if (c->gif_anim && c->gif_pos) pos = c->gif_pos;
    while (pos < n) {
        int b = d[pos++];
        if (b == 0x21) {
            if (pos >= n) break;
            int lab = d[pos++];
            if (lab == 0xF9 && pos + 5 < n && d[pos] >= 4) { transp = (d[pos + 1] & 1) ? d[pos + 4] : -1; disp = (d[pos + 1] >> 2) & 7; delay = (int)bd_le16(d + pos + 2); }
            while (pos < n) { int l = d[pos++]; if (l == 0) break; pos += (uint64_t)l; }
        } else if (b == 0x2C) {
            if (pos + 9 > n) break;
            int fx = (int)bd_le16(d + pos), fy = (int)bd_le16(d + pos + 2), fw = (int)bd_le16(d + pos + 4), fh = (int)bd_le16(d + pos + 6), pk = d[pos + 8];
            pos += 9;
            if (W == 0 || H == 0) { W = fx + fw; H = fy + fh; }
            if (bd_masse_ok(c, W, H)) return -1;
            uint32_t lpal[256]; uint32_t* pal = gpal; int pn = gn;
            if (pk & 0x80) {
                pn = 2 << (pk & 7);
                if (pos + (uint64_t)pn * 3 > n) return bd_fail(c, "GIF: Palette abgeschnitten");
                for (int i = 0; i < pn; i++) lpal[i] = bd_argb(255, d[pos + i * 3], d[pos + i * 3 + 1], d[pos + i * 3 + 2]);
                pos += (uint64_t)pn * 3; pal = lpal;
            }
            if (pn == 0) return bd_fail(c, "GIF: keine Palette");
            if (pos >= n) break;
            int mincode = d[pos++];
            if (mincode < 2 || mincode > 11) return bd_fail(c, "GIF: ungueltige LZW-Groesse");
            if (fw <= 0 || fh <= 0 || (uint64_t)fw * fh > c->ziel_px) return bd_fail(c, "GIF: ungueltige Bildgroesse");
            uint8_t* idx = (uint8_t*)bd_alloc(c, (uint64_t)fw * fh);
            uint16_t* prefix = (uint16_t*)bd_alloc(c, 4096 * 2);
            uint8_t* suffix = (uint8_t*)bd_alloc(c, 4096);
            uint8_t* stack = (uint8_t*)bd_alloc(c, 4097);
            if (!idx || !prefix || !suffix || !stack) return bd_fail(c, "Zu wenig Arbeitsspeicher");
            bd_zero(idx, (uint64_t)fw * fh);
            bd_gifbits g = { d, n, pos, 0, 0, 0, 0 };
            int clear = 1 << mincode, eoi = clear + 1, next = clear + 2, csize = mincode + 1, old = -1, first = 0;
            uint64_t outp = 0, total = (uint64_t)fw * fh;
            for (int i = 0; i < clear; i++) { prefix[i] = 0; suffix[i] = (uint8_t)i; }
            while (outp < total) {
                while (g.nbits < csize && !g.ende) { g.bits |= bd_gif_byte(&g) << g.nbits; g.nbits += 8; }
                if (g.nbits < csize) break;
                int code = g.bits & ((1 << csize) - 1); g.bits >>= csize; g.nbits -= csize;
                if (code == clear) { next = clear + 2; csize = mincode + 1; old = -1; continue; }
                if (code == eoi) break;
                int cur = code, sp = 0;
                if (old < 0) { if (code >= clear) break; idx[outp++] = (uint8_t)code; old = code; first = code; continue; }
                if (code >= next) { if (code > next) break; stack[sp++] = (uint8_t)first; cur = old; }
                while (cur >= clear) { if (sp >= 4096) break; stack[sp++] = suffix[cur]; cur = prefix[cur]; }
                first = (uint8_t)cur; stack[sp++] = (uint8_t)cur;
                while (sp > 0 && outp < total) idx[outp++] = stack[--sp];
                if (next < 4096) { prefix[next] = (uint16_t)old; suffix[next] = (uint8_t)first; next++; if (next == (1 << csize) && csize < 12) csize++; }
                old = code;
            }
            /* zusammensetzen: transparent vorbelegen (Animation: vorige Leinwand behalten, Entsorgung des vorigen Bildes anwenden) */
            if (!c->gif_anim) { for (uint64_t i = 0; i < (uint64_t)W * H; i++) c->ziel[i] = 0; }
            else {
                if (c->gif_disp_vor == 2) {
                    for (int yy2 = c->gif_ry; yy2 < c->gif_ry + c->gif_rh && yy2 < H; yy2++) for (int xx2 = c->gif_rx; xx2 < c->gif_rx + c->gif_rw && xx2 < W; xx2++) if (yy2 >= 0 && xx2 >= 0) c->ziel[(uint64_t)yy2 * W + xx2] = 0;
                } else if (c->gif_disp_vor == 3 && c->gif_vor) { for (uint64_t i = 0; i < (uint64_t)W * H; i++) c->ziel[i] = c->gif_vor[i]; }
                if (disp == 3 && c->gif_vor) { for (uint64_t i = 0; i < (uint64_t)W * H; i++) c->gif_vor[i] = c->ziel[i]; }
                c->gif_disp_vor = disp; c->gif_rx = fx; c->gif_ry = fy; c->gif_rw = fw; c->gif_rh = fh;
            }
            int interlace = (pk & 0x40) != 0;
            static const int start[4] = { 0, 4, 2, 1 }, step[4] = { 8, 8, 4, 2 };
            int row = 0, pass = 0, yy = 0;
            for (int srcy = 0; srcy < fh; srcy++) {
                if (interlace) { yy = start[pass] + row * step[pass]; row++; if (start[pass] + row * step[pass] >= fh) { pass++; row = 0; } }
                else yy = srcy;
                int dy_ = fy + yy;
                if (dy_ < 0 || dy_ >= H || yy >= fh) continue;
                for (int x = 0; x < fw; x++) {
                    int dx_ = fx + x; if (dx_ < 0 || dx_ >= W) continue;
                    int v = idx[(uint64_t)srcy * fw + x];
                    if (v == transp) continue;
                    c->ziel[(uint64_t)dy_ * W + dx_] = v < pn ? pal[v] : bd_argb(255, 0, 0, 0);
                }
            }
            c->format = "GIF";
            if (c->gif_anim) {
                uint64_t q = g.ende ? g.pos : g.pos + (uint64_t)g.blk_left;
                if (!g.ende) { while (q < n) { int l = d[q++]; if (l == 0) break; q += (uint64_t)l; } }
                c->gif_pos = q; c->gif_dauer = delay * 10;
            }
            return 0;
        } else if (b == 0x3B) break;
        else break;
    }
    c->gif_fertig = 1;
    return bd_fail(c, "GIF: kein Bild gefunden");
}

/* ═══════════════════════════════════════════
 * JPEG (Baseline / Extended Sequential, Huffman)
 * ═══════════════════════════════════════════ */
typedef struct {
    uint8_t bits[17]; uint8_t val[256];
    int mincode[17], maxcode[18], valptr[17];
    int ok;
} bd_jh;

typedef struct {
    const uint8_t* d; uint64_t n, pos;
    uint32_t bitbuf; int bitcnt; int marker;     /* marker != 0: Eingabe steht an einem Marker */
} bd_jbits;

typedef struct { int id, h, v, tq, td, ta, pw, ph, bw, bh; uint8_t* plane; int pred; int16_t* coef; } bd_jcomp;

static const uint8_t bd_zz[64] = {
     0, 1, 8,16, 9, 2, 3,10,17,24,32,25,18,11, 4, 5,12,19,26,33,40,48,41,34,27,20,13, 6, 7,14,21,28,
    35,42,49,56,57,50,43,36,29,22,15,23,30,37,44,51,58,59,52,45,38,31,39,46,53,60,61,54,47,55,62,63 };

static void bd_jh_bauen(bd_jh* t) {
    int code = 0, k = 0;
    for (int l = 1; l <= 16; l++) {
        t->valptr[l] = k; t->mincode[l] = code;
        code += t->bits[l]; k += t->bits[l];
        t->maxcode[l] = t->bits[l] ? code - 1 : -1;
        code <<= 1;
    }
    t->maxcode[17] = 0x7FFFFFFF; t->ok = 1;
}

static int bd_jbit(bd_jbits* b) {
    if (b->bitcnt == 0) {
        int by = 0;
        if (!b->marker && b->pos < b->n) {
            by = b->d[b->pos++];
            if (by == 0xFF) {
                int nx = b->pos < b->n ? b->d[b->pos] : 0xD9;
                if (nx == 0) b->pos++;
                else { b->marker = nx; b->pos--; by = 0; }
            }
        }
        b->bitbuf = (uint32_t)by; b->bitcnt = 8;
    }
    b->bitcnt--; return (int)((b->bitbuf >> b->bitcnt) & 1);
}
static int bd_jbits_n(bd_jbits* b, int n) { int v = 0; while (n--) v = (v << 1) | bd_jbit(b); return v; }
static int bd_jdec(bd_jbits* b, const bd_jh* t) {
    int code = 0;
    for (int l = 1; l <= 16; l++) {
        code = (code << 1) | bd_jbit(b);
        if (t->maxcode[l] >= 0 && code <= t->maxcode[l] && code >= t->mincode[l]) return t->val[t->valptr[l] + code - t->mincode[l]];
    }
    return -1;
}
static inline int bd_jext(int v, int s) { return (s && v < (1 << (s - 1))) ? v - (1 << s) + 1 : v; }

#ifdef BD_OHNE_FLOAT
/* Kernel-Variante: der Kernel ist ohne SSE/FPU gebaut, daher Festkomma (Q12) statt float. */
typedef int bd_f;
static void bd_jidct(const bd_f* in, uint8_t* out, int stride) {
    static const int T[8][8] = {
        { 1448, 2009, 1892, 1703, 1448, 1138,  784,  400},
        { 1448, 1703,  784, -400,-1448,-2009,-1892,-1138},
        { 1448, 1138, -784,-2009,-1448,  400, 1892, 1703},
        { 1448,  400,-1892,-1138, 1448, 1703, -784,-2009},
        { 1448, -400,-1892, 1138, 1448,-1703, -784, 2009},
        { 1448,-1138, -784, 2009,-1448, -400, 1892,-1703},
        { 1448,-1703,  784,  400,-1448, 2009,-1892, 1138},
        { 1448,-2009, 1892,-1703, 1448,-1138,  784, -400} };
    int tmp[64];
    for (int y = 0; y < 8; y++)
        for (int x = 0; x < 8; x++) {
            int64_t s = 0; for (int u = 0; u < 8; u++) s += (int64_t)T[x][u] * in[y * 8 + u];
            tmp[y * 8 + x] = (int)((s + 2048) >> 12);
        }
    for (int x = 0; x < 8; x++)
        for (int y = 0; y < 8; y++) {
            int64_t s = 0; for (int v = 0; v < 8; v++) s += (int64_t)T[y][v] * tmp[v * 8 + x];
            int iv = (int)((s + 2048) >> 12) + 128;
            if (iv < 0) iv = 0; if (iv > 255) iv = 255;
            out[y * stride + x] = (uint8_t)iv;
        }
}
#else
typedef float bd_f;
static void bd_jidct(const bd_f* in, uint8_t* out, int stride) {
    static float T[8][8]; static int init = 0;
    if (!init) {
        /* T[x][u] = c(u)/2 * cos((2x+1) u pi / 16) — cos per Taylor/Rekursion, ohne libm */
        static const float cs[8][8] = {
            { 0.35355339f, 0.49039264f, 0.46193977f, 0.41573481f, 0.35355339f, 0.27778512f, 0.19134172f, 0.09754516f },
            { 0.35355339f, 0.41573481f, 0.19134172f,-0.09754516f,-0.35355339f,-0.49039264f,-0.46193977f,-0.27778512f },
            { 0.35355339f, 0.27778512f,-0.19134172f,-0.49039264f,-0.35355339f, 0.09754516f, 0.46193977f, 0.41573481f },
            { 0.35355339f, 0.09754516f,-0.46193977f,-0.27778512f, 0.35355339f, 0.41573481f,-0.19134172f,-0.49039264f },
            { 0.35355339f,-0.09754516f,-0.46193977f, 0.27778512f, 0.35355339f,-0.41573481f,-0.19134172f, 0.49039264f },
            { 0.35355339f,-0.27778512f,-0.19134172f, 0.49039264f,-0.35355339f,-0.09754516f, 0.46193977f,-0.41573481f },
            { 0.35355339f,-0.41573481f, 0.19134172f, 0.09754516f,-0.35355339f, 0.49039264f,-0.46193977f, 0.27778512f },
            { 0.35355339f,-0.49039264f, 0.46193977f,-0.41573481f, 0.35355339f,-0.27778512f, 0.19134172f,-0.09754516f } };
        for (int x = 0; x < 8; x++) for (int u = 0; u < 8; u++) T[x][u] = cs[x][u];
        init = 1;
    }
    float tmp[64];
    for (int y = 0; y < 8; y++)            /* Zeilen: tmp[y][x] = sum_u T[x][u] * in[y][u] */
        for (int x = 0; x < 8; x++) {
            float s = 0; for (int u = 0; u < 8; u++) s += T[x][u] * in[y * 8 + u];
            tmp[y * 8 + x] = s;
        }
    for (int x = 0; x < 8; x++)            /* Spalten */
        for (int y = 0; y < 8; y++) {
            float s = 0; for (int v = 0; v < 8; v++) s += T[y][v] * tmp[v * 8 + x];
            int iv = (int)(s + 128.5f) ; if (s + 128.5f < 0) iv = 0;
            if (iv < 0) iv = 0; if (iv > 255) iv = 255;
            out[y * stride + x] = (uint8_t)iv;
        }
}
#endif /* BD_OHNE_FLOAT */


/* Restart-Marker: bis hinter den naechsten RSTn lesen, Bitpuffer leeren. */
static void bd_jrestart(bd_jbits* b) {
    const uint8_t* d = b->d; uint64_t n = b->n;
    b->bitcnt = 0;
    while (b->pos + 1 < n && !(d[b->pos] == 0xFF && d[b->pos + 1] >= 0xD0 && d[b->pos + 1] <= 0xD7)) {
        if (d[b->pos] == 0xFF && d[b->pos + 1] != 0 && d[b->pos + 1] != 0xFF) break;   /* anderer Marker: aufhoeren */
        b->pos++;
    }
    if (b->pos + 1 < n && d[b->pos] == 0xFF && d[b->pos + 1] >= 0xD0 && d[b->pos + 1] <= 0xD7) b->pos += 2;
    b->marker = 0;
}

/* Ein Scan eines progressiven JPEGs (SOF2): Spectral Selection ss..se, Successive Approximation ah/al.
 * Die Koeffizienten werden unquantisiert (nur um al verschoben) in comp[].coef gesammelt; erst nach
 * dem letzten Scan folgt Dequantisierung + IDCT. Rueckgabe: Position hinter den Scan-Daten. */
static uint64_t bd_jprog_scan(bd_jcomp* comp, int nc, const int* sc, int ns, int ss, int se, int ah, int al,
                              const uint8_t* d, uint64_t n, uint64_t pos, int ri,
                              const bd_jh* dc, const bd_jh* ac,
                              int W, int H, int hmax, int vmax, int mcux, int mcuy) {
    bd_jbits b = { d, n, pos, 0, 0, 0 };
    int mcus_x, mcus_y;
    if (ns == 1) {
        bd_jcomp* cp = &comp[sc[0]];
        int cw = (W * cp->h + hmax - 1) / hmax, chh = (H * cp->v + vmax - 1) / vmax;
        mcus_x = (cw + 7) / 8; mcus_y = (chh + 7) / 8;
    } else { mcus_x = mcux; mcus_y = mcuy; }
    int eobrun = 0, cnt = 0;
    int p1 = 1 << al, m1 = -(1 << al);
    for (int i = 0; i < nc; i++) comp[i].pred = 0;
    for (int my = 0; my < mcus_y; my++) for (int mx = 0; mx < mcus_x; mx++) {
        if (mx == 0) BD_TICK();
        if (ri && cnt && cnt % ri == 0) { bd_jrestart(&b); eobrun = 0; for (int i = 0; i < nc; i++) comp[i].pred = 0; }
        cnt++;
        for (int si = 0; si < ns; si++) {
            bd_jcomp* cp = &comp[sc[si]];
            int bh = ns == 1 ? 1 : cp->h, bv = ns == 1 ? 1 : cp->v;
            for (int by = 0; by < bv; by++) for (int bx = 0; bx < bh; bx++) {
                int xx = ns == 1 ? mx : mx * cp->h + bx, yy = ns == 1 ? my : my * cp->v + by;
                if (xx >= cp->bw || yy >= cp->bh) continue;
                int16_t* blk = cp->coef + ((uint64_t)yy * cp->bw + xx) * 64;
                if (ss == 0) {                                   /* DC */
                    if (ah == 0) {
                        int t = bd_jdec(&b, &dc[cp->td]);
                        if (t < 0 || t > 16) t = 0;
                        int diff = t ? bd_jext(bd_jbits_n(&b, t), t) : 0;
                        cp->pred += diff;
                        blk[0] = (int16_t)(cp->pred * (1 << al));
                    } else if (bd_jbit(&b)) blk[0] |= (int16_t)p1;
                } else if (ah == 0) {                            /* AC, erster Durchgang */
                    if (eobrun > 0) { eobrun--; continue; }
                    for (int k = ss; k <= se; ) {
                        int rs = bd_jdec(&b, &ac[cp->ta]);
                        if (rs < 0) break;
                        int r = rs >> 4, sz = rs & 15;
                        if (sz == 0) {
                            if (r < 15) { eobrun = (1 << r) - 1; if (r) eobrun += bd_jbits_n(&b, r); break; }
                            k += 16; continue;
                        }
                        k += r; if (k > se) break;
                        int v = bd_jext(bd_jbits_n(&b, sz), sz);
                        blk[bd_zz[k]] = (int16_t)(v * (1 << al));
                        k++;
                    }
                } else {                                         /* AC, Verfeinerung */
                    int k = ss;
                    if (eobrun <= 0) {
                        for (; k <= se; k++) {
                            int rs = bd_jdec(&b, &ac[cp->ta]);
                            if (rs < 0) { k = se + 1; break; }
                            int r = rs >> 4, sz = rs & 15, val = 0;
                            if (sz == 0) {
                                if (r < 15) { eobrun = 1 << r; if (r) eobrun += bd_jbits_n(&b, r); break; }
                            } else val = bd_jbit(&b) ? p1 : m1;
                            while (k <= se) {
                                int16_t* cf = &blk[bd_zz[k]];
                                if (*cf) {
                                    if (bd_jbit(&b) && (*cf & p1) == 0) *cf = (int16_t)(*cf + (*cf >= 0 ? p1 : m1));
                                } else if (--r < 0) break;
                                k++;
                            }
                            if (val && k <= se) blk[bd_zz[k]] = (int16_t)val;
                        }
                    }
                    if (eobrun > 0) {
                        for (; k <= se; k++) {
                            int16_t* cf = &blk[bd_zz[k]];
                            if (*cf && bd_jbit(&b) && (*cf & p1) == 0) *cf = (int16_t)(*cf + (*cf >= 0 ? p1 : m1));
                        }
                        eobrun--;
                    }
                }
            }
        }
    }
    return b.pos;
}

/* Standard-Huffman-Tabellen (ITU T.81 Anhang K.3). Kamera-MJPEG (UVC) laesst die DHT-Segmente meist weg. */
static const uint8_t bd_std_dc_l_b[17] = {0, 0,1,5,1,1,1,1,1,1,0,0,0,0,0,0,0};
static const uint8_t bd_std_dc_c_b[17] = {0, 0,3,1,1,1,1,1,1,1,1,1,0,0,0,0,0};
static const uint8_t bd_std_dc_v[12] = {0,1,2,3,4,5,6,7,8,9,10,11};
static const uint8_t bd_std_ac_l_b[17] = {0, 0,2,1,3,3,2,4,3,5,5,4,4,0,0,1,0x7d};
static const uint8_t bd_std_ac_l_v[162] = {
0x01,0x02,0x03,0x00,0x04,0x11,0x05,0x12,0x21,0x31,0x41,0x06,0x13,0x51,0x61,0x07,0x22,0x71,0x14,0x32,0x81,0x91,0xA1,0x08,
0x23,0x42,0xB1,0xC1,0x15,0x52,0xD1,0xF0,0x24,0x33,0x62,0x72,0x82,0x09,0x0A,0x16,0x17,0x18,0x19,0x1A,0x25,0x26,0x27,0x28,
0x29,0x2A,0x34,0x35,0x36,0x37,0x38,0x39,0x3A,0x43,0x44,0x45,0x46,0x47,0x48,0x49,0x4A,0x53,0x54,0x55,0x56,0x57,0x58,0x59,
0x5A,0x63,0x64,0x65,0x66,0x67,0x68,0x69,0x6A,0x73,0x74,0x75,0x76,0x77,0x78,0x79,0x7A,0x83,0x84,0x85,0x86,0x87,0x88,0x89,
0x8A,0x92,0x93,0x94,0x95,0x96,0x97,0x98,0x99,0x9A,0xA2,0xA3,0xA4,0xA5,0xA6,0xA7,0xA8,0xA9,0xAA,0xB2,0xB3,0xB4,0xB5,0xB6,
0xB7,0xB8,0xB9,0xBA,0xC2,0xC3,0xC4,0xC5,0xC6,0xC7,0xC8,0xC9,0xCA,0xD2,0xD3,0xD4,0xD5,0xD6,0xD7,0xD8,0xD9,0xDA,0xE1,0xE2,
0xE3,0xE4,0xE5,0xE6,0xE7,0xE8,0xE9,0xEA,0xF1,0xF2,0xF3,0xF4,0xF5,0xF6,0xF7,0xF8,0xF9,0xFA };
static const uint8_t bd_std_ac_c_b[17] = {0, 0,2,1,2,4,4,3,4,7,5,4,4,0,1,2,0x77};
static const uint8_t bd_std_ac_c_v[162] = {
0x00,0x01,0x02,0x03,0x11,0x04,0x05,0x21,0x31,0x06,0x12,0x41,0x51,0x07,0x61,0x71,0x13,0x22,0x32,0x81,0x08,0x14,0x42,0x91,
0xA1,0xB1,0xC1,0x09,0x23,0x33,0x52,0xF0,0x15,0x62,0x72,0xD1,0x0A,0x16,0x24,0x34,0xE1,0x25,0xF1,0x17,0x18,0x19,0x1A,0x26,
0x27,0x28,0x29,0x2A,0x35,0x36,0x37,0x38,0x39,0x3A,0x43,0x44,0x45,0x46,0x47,0x48,0x49,0x4A,0x53,0x54,0x55,0x56,0x57,0x58,
0x59,0x5A,0x63,0x64,0x65,0x66,0x67,0x68,0x69,0x6A,0x73,0x74,0x75,0x76,0x77,0x78,0x79,0x7A,0x82,0x83,0x84,0x85,0x86,0x87,
0x88,0x89,0x8A,0x92,0x93,0x94,0x95,0x96,0x97,0x98,0x99,0x9A,0xA2,0xA3,0xA4,0xA5,0xA6,0xA7,0xA8,0xA9,0xAA,0xB2,0xB3,0xB4,
0xB5,0xB6,0xB7,0xB8,0xB9,0xBA,0xC2,0xC3,0xC4,0xC5,0xC6,0xC7,0xC8,0xC9,0xCA,0xD2,0xD3,0xD4,0xD5,0xD6,0xD7,0xD8,0xD9,0xDA,
0xE2,0xE3,0xE4,0xE5,0xE6,0xE7,0xE8,0xE9,0xEA,0xF2,0xF3,0xF4,0xF5,0xF6,0xF7,0xF8,0xF9,0xFA };
static void bd_jstd_tab(bd_jh* t, const uint8_t* bits, const uint8_t* val) {
    int tot = 0; t->bits[0] = 0;
    for (int l = 1; l <= 16; l++) { t->bits[l] = bits[l]; tot += bits[l]; }
    for (int k = 0; k < tot; k++) t->val[k] = val[k];
    bd_jh_bauen(t);
}
static void bd_jstd_fuellen(bd_jh* dc, bd_jh* ac) {
    if (!dc[0].ok) bd_jstd_tab(&dc[0], bd_std_dc_l_b, bd_std_dc_v);
    if (!dc[1].ok) bd_jstd_tab(&dc[1], bd_std_dc_c_b, bd_std_dc_v);
    if (!ac[0].ok) bd_jstd_tab(&ac[0], bd_std_ac_l_b, bd_std_ac_l_v);
    if (!ac[1].ok) bd_jstd_tab(&ac[1], bd_std_ac_c_b, bd_std_ac_c_v);
}

static int bd_jpeg(bd_t* c) {
    const uint8_t* d = c->d; uint64_t n = c->n, pos = 2;
    uint16_t qt[4][64]; int have_q[4] = { 0, 0, 0, 0 };
    bd_jh* dc = (bd_jh*)bd_alloc(c, sizeof(bd_jh) * 4); bd_jh* ac = (bd_jh*)bd_alloc(c, sizeof(bd_jh) * 4);
    if (!dc || !ac) return bd_fail(c, "Zu wenig Arbeitsspeicher");
    for (int i = 0; i < 4; i++) { dc[i].ok = 0; ac[i].ok = 0; }
    bd_jcomp comp[4]; int nc = 0, W = 0, H = 0, hmax = 1, vmax = 1, mcux = 0, mcuy = 0, ri = 0, adobe = -1, got_sof = 0, scans = 0, prog = 0;
    while (pos + 4 <= n) {
        if (d[pos] != 0xFF) { pos++; continue; }
        int m = d[pos + 1];
        if (m == 0xFF) { pos++; continue; }
        if (m == 0x00 || (m >= 0xD0 && m <= 0xD7) || m == 0x01) { pos += 2; continue; }
        if (m == 0xD9) break;
        if (m == 0xD8) { pos += 2; continue; }
        uint32_t len = bd_be16(d + pos + 2);
        if (len < 2 || pos + 2 + len > n) return bd_fail(c, "JPEG: Segment abgeschnitten");
        const uint8_t* s = d + pos + 4; uint32_t sl = len - 2;
        if (m == 0xDB) {
            uint32_t i = 0;
            while (i < sl) {
                int pq = s[i] >> 4, tq = s[i] & 15; i++;
                if (tq > 3) return bd_fail(c, "JPEG: ungueltige Quantisierung");
                for (int k = 0; k < 64; k++) {
                    if (pq) { if (i + 2 > sl) return bd_fail(c, "JPEG: DQT abgeschnitten"); qt[tq][bd_zz[k]] = (uint16_t)bd_be16(s + i); i += 2; }
                    else { if (i + 1 > sl) return bd_fail(c, "JPEG: DQT abgeschnitten"); qt[tq][bd_zz[k]] = s[i]; i++; }
                }
                have_q[tq] = 1;
            }
        } else if (m == 0xC0 || m == 0xC1 || m == 0xC2) {
            prog = (m == 0xC2);
            if (sl < 6 || s[0] != 8) return bd_fail(c, "JPEG: nur 8 Bit unterstuetzt");
            H = (int)bd_be16(s + 1); W = (int)bd_be16(s + 3); nc = s[5];
            if (nc != 1 && nc != 3) return bd_fail(c, "JPEG: nur Graustufen oder YCbCr/RGB unterstuetzt (kein CMYK)");
            if (sl < 6 + (uint32_t)nc * 3) return bd_fail(c, "JPEG: SOF abgeschnitten");
            for (int i = 0; i < nc; i++) {
                comp[i].id = s[6 + i * 3]; comp[i].h = s[7 + i * 3] >> 4; comp[i].v = s[7 + i * 3] & 15; comp[i].tq = s[8 + i * 3] & 3;
                if (comp[i].h < 1 || comp[i].h > 4 || comp[i].v < 1 || comp[i].v > 4) return bd_fail(c, "JPEG: ungueltige Unterabtastung");
                if (comp[i].h > hmax) hmax = comp[i].h;
                if (comp[i].v > vmax) vmax = comp[i].v;
            }
            if (bd_masse_ok(c, W, H)) return -1;
            mcux = (W + 8 * hmax - 1) / (8 * hmax); mcuy = (H + 8 * vmax - 1) / (8 * vmax);
            for (int i = 0; i < nc; i++) {
                comp[i].pw = mcux * comp[i].h * 8; comp[i].ph = mcuy * comp[i].v * 8;
                comp[i].plane = (uint8_t*)bd_alloc(c, (uint64_t)comp[i].pw * comp[i].ph);
                if (!comp[i].plane) return bd_fail(c, "Zu wenig Arbeitsspeicher (Bild zu gross)");
                bd_zero(comp[i].plane, (uint64_t)comp[i].pw * comp[i].ph);
                comp[i].bw = comp[i].pw / 8; comp[i].bh = comp[i].ph / 8; comp[i].coef = 0;
                if (prog) {
                    uint64_t cb = (uint64_t)comp[i].bw * comp[i].bh * 64 * 2;
                    comp[i].coef = (int16_t*)bd_alloc(c, cb);
                    if (!comp[i].coef) return bd_fail(c, "Zu wenig Arbeitsspeicher (Bild zu gross)");
                    bd_zero(comp[i].coef, cb);
                }
            }
            got_sof = 1;
        } else if (m >= 0xC3 && m <= 0xCF && m != 0xC4 && m != 0xC8 && m != 0xCC) {
            return bd_fail(c, "JPEG: Kodierungsart nicht unterstuetzt");
        } else if (m == 0xC4) {
            uint32_t i = 0;
            while (i + 17 <= sl) {
                int tc = s[i] >> 4, th = s[i] & 15; i++;
                if (th > 3 || tc > 1) return bd_fail(c, "JPEG: ungueltige Huffman-Tabelle");
                bd_jh* t = tc ? &ac[th] : &dc[th];
                int tot = 0; t->bits[0] = 0;
                for (int l = 1; l <= 16; l++) { t->bits[l] = s[i++]; tot += t->bits[l]; }
                if (tot > 256 || i + (uint32_t)tot > sl) return bd_fail(c, "JPEG: Huffman-Tabelle abgeschnitten");
                for (int k = 0; k < tot; k++) t->val[k] = s[i++];
                bd_jh_bauen(t);
            }
        } else if (m == 0xDD) {
            if (sl >= 2) ri = (int)bd_be16(s);
        } else if (m == 0xEE && sl >= 12 && s[0] == 'A' && s[1] == 'd' && s[2] == 'o' && s[3] == 'b' && s[4] == 'e') {
            adobe = s[11];
        } else if (m == 0xDA) {
            if (!got_sof) return bd_fail(c, "JPEG: SOS vor SOF");
            if (!prog) bd_jstd_fuellen(dc, ac);   /* fehlende DHT -> Standardtabellen (Kamera-MJPEG) */
            int ns = s[0];
            if (ns < 1 || ns > nc || sl < 1 + (uint32_t)ns * 2 + 3) return bd_fail(c, "JPEG: ungueltiger Scan");
            int sc[4];
            for (int i = 0; i < ns; i++) {
                int cid = s[1 + i * 2], tt = s[2 + i * 2]; sc[i] = -1;
                for (int k = 0; k < nc; k++) if (comp[k].id == cid) sc[i] = k;
                if (sc[i] < 0) return bd_fail(c, "JPEG: unbekannte Komponente im Scan");
                comp[sc[i]].td = tt >> 4; comp[sc[i]].ta = tt & 15;
                if (comp[sc[i]].td > 3 || comp[sc[i]].ta > 3) return bd_fail(c, "JPEG: Tabelle fehlt");
                if (!prog && (!dc[comp[sc[i]].td].ok || !ac[comp[sc[i]].ta].ok || !have_q[comp[sc[i]].tq])) return bd_fail(c, "JPEG: Tabelle fehlt");
            }
            if (prog) {
                int ss = s[1 + ns * 2], se = s[2 + ns * 2], ah = s[3 + ns * 2] >> 4, al = s[3 + ns * 2] & 15;
                if (se > 63 || ss > se || al > 13 || (ss > 0 && ns != 1)) return bd_fail(c, "JPEG: ungueltiger progressiver Scan");
                for (int i = 0; i < ns; i++) {
                    bd_jcomp* q = &comp[sc[i]];
                    if (ss == 0 && ah == 0 && !dc[q->td].ok) return bd_fail(c, "JPEG: Tabelle fehlt");
                    if (ss > 0 && !ac[q->ta].ok) return bd_fail(c, "JPEG: Tabelle fehlt");
                }
                pos = bd_jprog_scan(comp, nc, sc, ns, ss, se, ah, al, d, n, pos + 2 + len, ri, dc, ac, W, H, hmax, vmax, mcux, mcuy);
                scans++;
                continue;
            }
            bd_jbits b = { d, n, pos + 2 + len - 2, 0, 0, 0 };
            b.pos = pos + 2 + len;
            int mcus_x, mcus_y;
            if (ns == 1) {
                bd_jcomp* cp = &comp[sc[0]];
                int cw = (W * cp->h + hmax - 1) / hmax, chh = (H * cp->v + vmax - 1) / vmax;
                mcus_x = (cw + 7) / 8; mcus_y = (chh + 7) / 8;
            } else { mcus_x = mcux; mcus_y = mcuy; }
            for (int i = 0; i < nc; i++) comp[i].pred = 0;
            int total = mcus_x * mcus_y, cnt = 0;
            bd_f blk[64];
            for (int my = 0; my < mcus_y; my++) for (int mx = 0; mx < mcus_x; mx++) {
                if (mx == 0) BD_TICK();
                if (ri && cnt && cnt % ri == 0) {      /* Restart: bis zum RSTn-Marker lesen */
                    b.bitcnt = 0;
                    while (b.pos + 1 < n && !(d[b.pos] == 0xFF && d[b.pos + 1] >= 0xD0 && d[b.pos + 1] <= 0xD7)) {
                        if (d[b.pos] == 0xFF && d[b.pos + 1] != 0 && d[b.pos + 1] != 0xFF) break;   /* anderer Marker: aufhoeren */
                        b.pos++;
                    }
                    if (b.pos + 1 < n && d[b.pos] == 0xFF && d[b.pos + 1] >= 0xD0 && d[b.pos + 1] <= 0xD7) b.pos += 2;
                    b.marker = 0;
                    for (int i = 0; i < nc; i++) comp[i].pred = 0;
                }
                cnt++;
                int blocks_h = ns == 1 ? 1 : 0;
                for (int si = 0; si < ns; si++) {
                    bd_jcomp* cp = &comp[sc[si]];
                    int bh = ns == 1 ? 1 : cp->h, bv = ns == 1 ? 1 : cp->v;
                    (void)blocks_h;
                    for (int by = 0; by < bv; by++) for (int bx = 0; bx < bh; bx++) {
                        for (int k = 0; k < 64; k++) blk[k] = 0;
                        int t = bd_jdec(&b, &dc[cp->td]);
                        if (t < 0 || t > 16) t = 0;
                        int diff = t ? bd_jext(bd_jbits_n(&b, t), t) : 0;
                        cp->pred += diff;
                        blk[0] = (bd_f)(cp->pred * (int)qt[cp->tq][0]);
                        for (int k = 1; k < 64; ) {
                            int rs = bd_jdec(&b, &ac[cp->ta]);
                            if (rs < 0) { k = 64; break; }
                            int r = rs >> 4, sz = rs & 15;
                            if (sz == 0) { if (r == 15) { k += 16; continue; } break; }
                            k += r; if (k > 63) break;
                            int v = bd_jext(bd_jbits_n(&b, sz), sz);
                            blk[bd_zz[k]] = (bd_f)(v * (int)qt[cp->tq][bd_zz[k]]);
                            k++;
                        }
                        int px0, py0;
                        if (ns == 1) { px0 = mx * 8; py0 = my * 8; }
                        else { px0 = (mx * cp->h + bx) * 8; py0 = (my * cp->v + by) * 8; }
                        if (px0 + 8 <= cp->pw && py0 + 8 <= cp->ph) bd_jidct(blk, cp->plane + (uint64_t)py0 * cp->pw + px0, cp->pw);
                    }
                }
                if (b.marker && b.pos >= n) { }
            }
            (void)total;
            scans++;
            pos = b.pos;
            /* weiter am naechsten Marker suchen */
            continue;
        }
        pos += 2 + len;
    }
    if (!got_sof) return bd_fail(c, "JPEG: kein Bild");
    if (!scans) return bd_fail(c, "JPEG: keine Bilddaten");
    if (prog) {                                /* Dequantisieren + IDCT ueber alle gesammelten Koeffizienten */
        bd_f blk[64];
        for (int k = 0; k < nc; k++) {
            bd_jcomp* cp = &comp[k];
            if (!have_q[cp->tq]) return bd_fail(c, "JPEG: Tabelle fehlt");
            for (int by = 0; by < cp->bh; by++) {
                BD_TICK();
                for (int bx = 0; bx < cp->bw; bx++) {
                    const int16_t* cf = cp->coef + ((uint64_t)by * cp->bw + bx) * 64;
                    for (int i = 0; i < 64; i++) blk[i] = (bd_f)((int)cf[i] * (int)qt[cp->tq][i]);
                    bd_jidct(blk, cp->plane + (uint64_t)by * 8 * cp->pw + bx * 8, cp->pw);
                }
            }
        }
    }
    int rgb = (nc == 3) && (adobe == 0);
    /* Chroma-Hochskalierung: bilinear (entspricht dem "fancy upsampling" der libjpeg) */
    uint16_t* xi0 = (uint16_t*)bd_alloc(c, (uint64_t)W * 3 * 2 * 3);   /* je Komponente: x0, x1, Gewicht */
    if (!xi0) return bd_fail(c, "Zu wenig Arbeitsspeicher");
    int cw_[3], ch_[3];
    for (int k = 0; k < nc; k++) {
        cw_[k] = (W * comp[k].h + hmax - 1) / hmax; ch_[k] = (H * comp[k].v + vmax - 1) / vmax;
        uint16_t* xs = xi0 + (uint64_t)k * W * 3;
        for (int x = 0; x < W; x++) {
            int num = (2 * x + 1) * comp[k].h - hmax;            /* (x+0.5)*h/hmax - 0.5, mal 2*hmax */
            int den = 2 * hmax;
            int x0, wgt;
            if (num < 0) { x0 = 0; wgt = 0; }
            else { x0 = num / den; wgt = ((num % den) * 16 + den / 2) / den; if (wgt >= 16) { x0++; wgt = 0; } }
            int x1 = x0 + 1; if (x0 >= cw_[k]) x0 = cw_[k] - 1; if (x1 >= cw_[k]) x1 = cw_[k] - 1;
            xs[x * 3] = (uint16_t)x0; xs[x * 3 + 1] = (uint16_t)x1; xs[x * 3 + 2] = (uint16_t)wgt;
        }
    }
    for (int y = 0; y < H; y++) {
        BD_TICK();
        uint32_t* o = c->ziel + (uint64_t)y * W;
        int ya[3], yb[3], yw[3];
        for (int k = 0; k < nc; k++) {
            int num = (2 * y + 1) * comp[k].v - vmax, den = 2 * vmax, y0, wgt;
            if (num < 0) { y0 = 0; wgt = 0; }
            else { y0 = num / den; wgt = ((num % den) * 16 + den / 2) / den; if (wgt >= 16) { y0++; wgt = 0; } }
            int y1 = y0 + 1; if (y0 >= ch_[k]) y0 = ch_[k] - 1; if (y1 >= ch_[k]) y1 = ch_[k] - 1;
            ya[k] = y0; yb[k] = y1; yw[k] = wgt;
        }
        for (int x = 0; x < W; x++) {
            int v[3];
            for (int k = 0; k < nc; k++) {
                const uint16_t* xs = xi0 + (uint64_t)k * W * 3 + x * 3;
                const uint8_t* r0 = comp[k].plane + (uint64_t)ya[k] * comp[k].pw;
                const uint8_t* r1 = comp[k].plane + (uint64_t)yb[k] * comp[k].pw;
                int wx = xs[2], wy = yw[k];
                if (!wx && !wy) v[k] = r0[xs[0]];
                else {
                    int top = r0[xs[0]] * (16 - wx) + r0[xs[1]] * wx, bot = r1[xs[0]] * (16 - wx) + r1[xs[1]] * wx;
                    v[k] = (top * (16 - wy) + bot * wy + 128) >> 8;
                }
            }
            if (nc == 1) { o[x] = bd_argb(255, v[0], v[0], v[0]); continue; }
            int r, g, bl;
            if (rgb) { r = v[0]; g = v[1]; bl = v[2]; }
            else {
                int cb = v[1] - 128, cr = v[2] - 128;
                r = v[0] + ((91881 * cr + 32768) >> 16);
                g = v[0] - ((22554 * cb + 46802 * cr + 32768) >> 16);
                bl = v[0] + ((116130 * cb + 32768) >> 16);
                if (r < 0) r = 0;
                if (r > 255) r = 255;
                if (g < 0) g = 0;
                if (g > 255) g = 255;
                if (bl < 0) bl = 0;
                if (bl > 255) bl = 255;
            }
            o[x] = bd_argb(255, r, g, bl);
        }
    }
    c->format = "JPEG";
    return 0;
}

/* ═══════════════════════════════════════════
 * Einstieg
 * ═══════════════════════════════════════════ */
static int bild_dekodieren(bd_t* c) {
    c->fehler = 0; c->format = 0; c->arb_pos = 0; c->w = c->h = 0;
    const uint8_t* d = c->d;
    if (c->n >= 2 && d[0] == 'B' && d[1] == 'M') return bd_bmp(c);
    if (c->n >= 8 && d[0] == 0x89 && d[1] == 'P' && d[2] == 'N' && d[3] == 'G') return bd_png(c);
    if (c->n >= 3 && d[0] == 0xFF && d[1] == 0xD8) return bd_jpeg(c);
    if (c->n >= 6 && d[0] == 'G' && d[1] == 'I' && d[2] == 'F') return bd_gif(c);
    return bd_fail(c, "Unbekanntes Bildformat");
}

#endif /* BILDDEC_H */
