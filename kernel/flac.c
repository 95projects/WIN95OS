/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* FLAC-Dekoder (Nov 2026): Rahmen mit Konstant-, Verbatim-, Fixed- und LPC-Teilrahmen, Rice-Reste (beide Arten), verschwendete Bits,
 * Stereo-Entkopplung (links/seite, seite/rechts, mitte/seite). Die Pruefsummen (CRC-8/16) werden nicht ausgewertet; ein defekter Rahmen
 * wird, soweit er sich lesen laesst, trotzdem ausgegeben. Mehr als 2 Kanaele werden abgelehnt (Ausgabe ist Stereo). */
#include "flac.h"
#ifdef FLAC_HOST
#include <stdlib.h>
#include <string.h>
#define FL_ALLOC(n) malloc(n)
#define FL_FREI(p) free(p)
#else
#include "heap.h"
#include <string.h>
#define FL_ALLOC(n) kmalloc(n)
#define FL_FREI(p) kfree(p)
#endif

struct fb { const uint8_t* d; size_t n, pos; int fehler; };   /* pos in Bits */
static uint32_t fb_bits(struct fb* b, int k) {
    uint32_t v = 0;
    while (k > 0) {
        size_t by = b->pos >> 3; if (by >= b->n) { b->fehler = 1; return v << k; }
        int frei = 8 - (int)(b->pos & 7), nimm = k < frei ? k : frei;
        v = (v << nimm) | ((b->d[by] >> (frei - nimm)) & ((1u << nimm) - 1u));
        b->pos += (size_t)nimm; k -= nimm;
    }
    return v;
}
static int32_t fb_vz(struct fb* b, int k) { if (k == 0) return 0; uint32_t v = fb_bits(b, k); if (k < 32 && (v & (1u << (k - 1)))) return (int32_t)(v | ~((1u << k) - 1u)); return (int32_t)v; }
static int32_t fb_vz_gross(struct fb* b, int k) { /* k bis 33 */
    if (k <= 32) return fb_vz(b, k);
    uint32_t hi = fb_bits(b, k - 32); uint32_t lo = fb_bits(b, 32); (void)hi; return (int32_t)lo;
}
static uint32_t fb_unaer(struct fb* b) { uint32_t q = 0; while (!b->fehler && fb_bits(b, 1) == 0) { if (++q > (1u << 24)) { b->fehler = 1; break; } } return q; }

/* Rest codieren: partition_order, Rice-Parameter */
static int fl_rest(struct fb* b, int32_t* out, int blk, int ord, int art) {
    int pbits = art ? 5 : 4, esc = art ? 31 : 15;
    int po = (int)fb_bits(b, 4); int parts = 1 << po;
    if ((blk >> po) < ord && po > 0) return -1;
    if (blk % parts) return -1;
    int pn = blk >> po, pos = ord;
    for (int p = 0; p < parts; p++) {
        int k = (int)fb_bits(b, pbits); int n = p == 0 ? pn - ord : pn;
        if (n < 0) return -1;
        if (k == esc) { int bits = (int)fb_bits(b, 5); for (int i = 0; i < n; i++) out[pos++] = fb_vz(b, bits); }
        else for (int i = 0; i < n; i++) {
            uint32_t q = fb_unaer(b); uint32_t r = k ? fb_bits(b, k) : 0; uint32_t u = (q << k) | r;
            out[pos++] = (int32_t)(u >> 1) ^ -(int32_t)(u & 1);
        }
        if (b->fehler) return -1;
    }
    return 0;
}
static int fl_teilrahmen(struct fb* b, int32_t* out, int blk, int bps) {
    if (fb_bits(b, 1)) return -1;
    int typ = (int)fb_bits(b, 6); int wasted = 0;
    if (fb_bits(b, 1)) { wasted = 1; while (!b->fehler && fb_bits(b, 1) == 0) wasted++; }
    int bits = bps - wasted; if (bits < 1 || bits > 33) return -1;
    if (typ == 0) { int32_t v = fb_vz_gross(b, bits); for (int i = 0; i < blk; i++) out[i] = v; }
    else if (typ == 1) { for (int i = 0; i < blk; i++) out[i] = fb_vz_gross(b, bits); }
    else if (typ >= 8 && typ <= 12) {
        int ord = typ - 8; if (ord > blk) return -1;
        for (int i = 0; i < ord; i++) out[i] = fb_vz_gross(b, bits);
        int art = (int)fb_bits(b, 2); if (art > 1) return -1;
        if (fl_rest(b, out, blk, ord, art)) return -1;
        /* Vorhersage addieren (64 Bit gegen Ueberlauf bei hoher Tiefe) */
        for (int i = ord; i < blk; i++) {
            int64_t p = 0;
            switch (ord) {
                case 1: p = out[i - 1]; break;
                case 2: p = 2 * (int64_t)out[i - 1] - out[i - 2]; break;
                case 3: p = 3 * (int64_t)out[i - 1] - 3 * (int64_t)out[i - 2] + out[i - 3]; break;
                case 4: p = 4 * (int64_t)out[i - 1] - 6 * (int64_t)out[i - 2] + 4 * (int64_t)out[i - 3] - out[i - 4]; break;
            }
            out[i] = (int32_t)(out[i] + p);
        }
    }
    else if (typ >= 32) {
        int ord = typ - 31; if (ord > blk) return -1;
        for (int i = 0; i < ord; i++) out[i] = fb_vz_gross(b, bits);
        int prec = (int)fb_bits(b, 4) + 1; if (prec == 16) return -1;
        int shift = fb_vz(b, 5); if (shift < 0) return -1;
        int32_t co[32]; for (int i = 0; i < ord; i++) co[i] = fb_vz(b, prec);
        int art = (int)fb_bits(b, 2); if (art > 1) return -1;
        if (fl_rest(b, out, blk, ord, art)) return -1;
        for (int i = ord; i < blk; i++) {
            int64_t s = 0; for (int j = 0; j < ord; j++) s += (int64_t)co[j] * out[i - 1 - j];
            out[i] = (int32_t)(out[i] + (s >> shift));
        }
    }
    else return -1;
    if (wasted) for (int i = 0; i < blk; i++) out[i] = (int32_t)((uint32_t)out[i] << wasted);
    return b->fehler ? -1 : 0;
}
static const int fl_raten[16] = { 0, 88200, 176400, 192000, 8000, 16000, 22050, 24000, 32000, 44100, 48000, 96000, 0, 0, 0, 0 };
static const int fl_tiefen[8] = { 0, 8, 12, 0, 16, 20, 24, 32 };

int flac_alles(const uint8_t* d, size_t n, flac_aus_fn aus, void* ctx, int* kan, int* rate, const char** fe) {
    size_t p = 4; int rc = -1; int32_t* ch[2] = { 0, 0 }; int16_t* pcm = 0; int kapa = 0;
    int sr = 0, nch = 0, bps = 0; int maxblk = 4096;
    if (n < 8 || memcmp(d, "fLaC", 4)) { *fe = "kein FLAC"; return -1; }
    for (;;) {   /* Metadaten */
        if (p + 4 > n) { *fe = "FLAC-Kopf unvollstaendig"; return -1; }
        int last = d[p] >> 7, typ = d[p] & 127; size_t len = ((size_t)d[p + 1] << 16) | ((size_t)d[p + 2] << 8) | d[p + 3]; p += 4;
        if (p + len > n) { *fe = "FLAC-Kopf unvollstaendig"; return -1; }
        if (typ == 0 && len >= 34) {
            maxblk = (d[p + 2] << 8) | d[p + 3];
            sr = (d[p + 10] << 12) | (d[p + 11] << 4) | (d[p + 12] >> 4);
            nch = ((d[p + 12] >> 1) & 7) + 1; bps = (((d[p + 12] & 1) << 4) | (d[p + 13] >> 4)) + 1;
        }
        p += len; if (last) break;
    }
    if (!sr || !nch) { *fe = "FLAC ohne STREAMINFO"; return -1; }
    if (nch > 2) { *fe = "FLAC mit mehr als 2 Kanaelen wird nicht unterstuetzt"; return -1; }
    if (maxblk < 16) maxblk = 16;
    *kan = nch; *rate = sr;
    kapa = 65535; /* Blockgroesse hoechstens 65535 */
    for (int c = 0; c < nch; c++) { ch[c] = (int32_t*)FL_ALLOC((size_t)kapa * 4u); if (!ch[c]) goto ende_mem; }
    pcm = (int16_t*)FL_ALLOC((size_t)kapa * 2u * 2u); if (!pcm) goto ende_mem;
    while (p + 6 < n) {
        if (!(d[p] == 0xFF && (d[p + 1] & 0xFE) == 0xF8)) { p++; continue; }   /* Synchronisation */
        struct fb b = { d, n, p * 8, 0 };
        fb_bits(&b, 14); fb_bits(&b, 1); fb_bits(&b, 1);
        int bc = (int)fb_bits(&b, 4), rcod = (int)fb_bits(&b, 4), ca = (int)fb_bits(&b, 4), sb = (int)fb_bits(&b, 3); fb_bits(&b, 1);
        /* UTF-8-artige Rahmen-/Samplenummer */
        { uint32_t f = fb_bits(&b, 8); int extra = f < 0x80 ? 0 : f < 0xC0 ? -1 : f < 0xE0 ? 1 : f < 0xF0 ? 2 : f < 0xF8 ? 3 : f < 0xFC ? 4 : f < 0xFE ? 5 : 6; if (extra < 0) { p++; continue; } for (int i = 0; i < extra; i++) fb_bits(&b, 8); }
        int blk;
        if (bc == 0) { p++; continue; }
        else if (bc == 1) blk = 192; else if (bc >= 2 && bc <= 5) blk = 576 << (bc - 2);
        else if (bc == 6) blk = (int)fb_bits(&b, 8) + 1; else if (bc == 7) blk = (int)fb_bits(&b, 16) + 1;
        else blk = 256 << (bc - 8);
        if (rcod == 12) fb_bits(&b, 8); else if (rcod == 13 || rcod == 14) fb_bits(&b, 16);
        fb_bits(&b, 8);   /* CRC-8 */
        int fbps = sb ? fl_tiefen[sb] : bps; if (!fbps || b.fehler) { p++; continue; }
        int fch = ca < 8 ? ca + 1 : 2; if (ca > 10) { p++; continue; }
        if (fch != nch || blk > kapa) { p++; continue; }
        int ok = 1;
        for (int c = 0; c < fch && ok; c++) {
            int sbits = fbps + ((ca == 8 && c == 1) || (ca == 9 && c == 0) || (ca == 10 && c == 1) ? 1 : 0);
            if (fl_teilrahmen(&b, ch[c], blk, sbits)) ok = 0;
        }
        if (!ok) { p++; continue; }
        if (ca == 8) for (int i = 0; i < blk; i++) ch[1][i] = ch[0][i] - ch[1][i];
        else if (ca == 9) for (int i = 0; i < blk; i++) ch[0][i] = ch[0][i] + ch[1][i];
        else if (ca == 10) for (int i = 0; i < blk; i++) { int32_t m = ch[0][i], s = ch[1][i]; m = (int32_t)(((uint32_t)m << 1) | ((uint32_t)s & 1)); ch[0][i] = (m + s) >> 1; ch[1][i] = (m - s) >> 1; }
        for (int c = 0; c < fch; c++) for (int i = 0; i < blk; i++) {
            int32_t v = ch[c][i];
            if (fbps > 16) v >>= (fbps - 16); else if (fbps < 16) v = (int32_t)((uint32_t)v << (16 - fbps));
            if (v > 32767) v = 32767; if (v < -32768) v = -32768;
            pcm[i * fch + c] = (int16_t)v;
        }
        { int r = aus(ctx, pcm, (uint32_t)blk * (uint32_t)fch); if (r) { rc = r; goto ende; } }
        b.pos = (b.pos + 7) & ~(size_t)7; b.pos += 16;   /* Ausrichtung + CRC-16 */
        p = b.pos >> 3;
    }
    rc = 0; goto ende;
ende_mem: *fe = "zu wenig Arbeitsspeicher"; rc = -1;
ende:
    for (int c = 0; c < 2; c++) if (ch[c]) FL_FREI(ch[c]);
    if (pcm) FL_FREI(pcm);
    (void)maxblk;
    return rc;
}
