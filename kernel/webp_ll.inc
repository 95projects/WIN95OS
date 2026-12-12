/* SPDX-License-Identifier: MPL-2.0
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* ───────── VP8L (verlustfrei) ───────── */
typedef struct { const uint8_t* d; uint32_t n, pos; uint64_t val; int nb; int err; } wl_br;
static void wl_fuell(wl_br* b) {
    while (b->nb <= 56) {
        uint64_t v = 0;
        if (b->pos < b->n) v = b->d[b->pos];
        else if (b->pos > b->n + 16) b->err = 1;
        b->pos++;
        b->val |= v << b->nb; b->nb += 8;
    }
}
static inline uint32_t wl_bits(wl_br* b, int n) {
    if (b->nb < n) wl_fuell(b);
    uint32_t r = n ? (uint32_t)(b->val & ((1ull << n) - 1)) : 0;
    b->val >>= n; b->nb -= n; return r;
}

typedef struct { uint16_t fast[256]; uint16_t cnt[16]; uint16_t* sym; int nsym; int einzel; } wl_huff;

static int wl_huff_bauen(wl_huff* h, const uint8_t* len, int n) {
    memset(h, 0, sizeof *h);
    int nz = 0, last = 0;
    for (int i = 0; i < n; i++) if (len[i]) { nz++; last = i; h->cnt[len[i]]++; }
    if (nz == 0) return 0;                                  /* leerer Code: nie gelesen */
    if (nz == 1) { h->einzel = 1; h->nsym = 1; h->sym = (uint16_t*)W_ALLOC(2); if (!h->sym) return 0; h->sym[0] = (uint16_t)last; return 1; }
    int kraft = 0;                                          /* vollstaendig? */
    for (int l = 1; l <= 15; l++) kraft += h->cnt[l] << (15 - l);
    if (kraft != 32768) return 0;
    h->sym = (uint16_t*)W_ALLOC((size_t)nz * 2); if (!h->sym) return 0; h->nsym = nz;
    uint16_t off[17]; off[1] = 0; for (int l = 1; l < 16; l++) off[l + 1] = off[l] + h->cnt[l];
    uint16_t pos[17]; memcpy(pos, off, sizeof pos);
    for (int i = 0; i < n; i++) if (len[i]) h->sym[pos[len[i]]++] = (uint16_t)i;
    /* schneller Pfad fuer Codes bis 8 Bit */
    int code = 0, idx = 0;
    for (int l = 1; l <= 8; l++) {
        for (int k = 0; k < h->cnt[l]; k++, idx++, code++) {
            int rev = 0; for (int b = 0; b < l; b++) if (code & (1 << b)) rev |= 1 << (l - 1 - b);
            for (int f = rev; f < 256; f += 1 << l) h->fast[f] = (uint16_t)((l << 12) | h->sym[idx]);
        }
        code <<= 1;
    }
    return 1;
}
static void wl_huff_frei(wl_huff* h) { if (h->sym) W_FREE(h->sym); h->sym = 0; }
static inline int wl_lies(wl_br* b, const wl_huff* h) {
    if (h->einzel) return h->sym[0];
    if (b->nb < 16) wl_fuell(b);
    uint16_t f = h->fast[b->val & 255];
    if (f) { int l = f >> 12; b->val >>= l; b->nb -= l; return f & 0xFFF; }
    int code = 0, first = 0, idx = 0;
    for (int l = 1; l <= 15; l++) {
        code |= (int)(b->val & 1); b->val >>= 1; b->nb--;
        int c = h->cnt[l];
        if (code - c < first) return h->sym[idx + (code - first)];
        idx += c; first += c; first <<= 1; code <<= 1;
    }
    b->err = 1; return 0;
}

static const uint8_t wl_lcl_ord[19] = { 17, 18, 0, 1, 2, 3, 4, 5, 16, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 };
static int wl_code_lesen(wl_br* b, wl_huff* h, int alpha) {
    uint8_t* len = (uint8_t*)W_ALLOC((size_t)alpha); if (!len) return 0;
    int ok = 0;
    if (wl_bits(b, 1)) {                                    /* einfacher Code */
        int ns = (int)wl_bits(b, 1) + 1, erste8 = (int)wl_bits(b, 1);
        int s0 = (int)wl_bits(b, erste8 ? 8 : 1);
        int s1 = ns == 2 ? (int)wl_bits(b, 8) : s0;
        if (s0 >= alpha || s1 >= alpha) goto ende;
        len[s0] = 1; len[s1] = 1;
        ok = wl_huff_bauen(h, len, alpha);
    } else {
        uint8_t cl[19]; memset(cl, 0, sizeof cl);
        int nc = 4 + (int)wl_bits(b, 4);
        if (nc > 19) goto ende;
        for (int i = 0; i < nc; i++) cl[wl_lcl_ord[i]] = (uint8_t)wl_bits(b, 3);
        wl_huff ch;
        if (!wl_huff_bauen(&ch, cl, 19)) { wl_huff_frei(&ch); goto ende; }
        int maxsym = alpha;
        if (wl_bits(b, 1)) { int ln = 2 + 2 * (int)wl_bits(b, 3); maxsym = 2 + (int)wl_bits(b, ln); if (maxsym > alpha) { wl_huff_frei(&ch); goto ende; } }
        int sym = 0, prev = 8;
        while (sym < alpha) {
            if (maxsym-- == 0) break;
            if (b->err) { wl_huff_frei(&ch); goto ende; }
            int c = wl_lies(b, &ch);
            if (c < 16) { len[sym++] = (uint8_t)c; if (c) prev = c; }
            else {
                int rep, v = 0;
                if (c == 16) { rep = 3 + (int)wl_bits(b, 2); v = prev; }
                else if (c == 17) rep = 3 + (int)wl_bits(b, 3);
                else rep = 11 + (int)wl_bits(b, 7);
                if (sym + rep > alpha) { wl_huff_frei(&ch); goto ende; }
                while (rep--) len[sym++] = (uint8_t)v;
            }
        }
        wl_huff_frei(&ch);
        ok = wl_huff_bauen(h, len, alpha);
    }
ende:
    W_FREE(len);
    return ok && !b->err;
}

typedef struct { wl_huff h[5]; } wl_gruppe;
#define WL_MAXGRP 4096

static const int8_t wl_dist_map[120][2] = {
 {0,1},{1,0},{1,1},{-1,1},{0,2},{2,0},{1,2},{-1,2},{2,1},{-2,1},{2,2},{-2,2},{0,3},{3,0},{1,3},{-1,3},{3,1},{-3,1},{2,3},{-2,3},
 {3,2},{-3,2},{0,4},{4,0},{1,4},{-1,4},{4,1},{-4,1},{3,3},{-3,3},{2,4},{-2,4},{4,2},{-4,2},{0,5},{3,4},{-3,4},{4,3},{-4,3},{5,0},
 {1,5},{-1,5},{5,1},{-5,1},{2,5},{-2,5},{5,2},{-5,2},{4,4},{-4,4},{3,5},{-3,5},{5,3},{-5,3},{0,6},{6,0},{1,6},{-1,6},{6,1},{-6,1},
 {2,6},{-2,6},{6,2},{-6,2},{4,5},{-4,5},{5,4},{-5,4},{3,6},{-3,6},{6,3},{-6,3},{0,7},{7,0},{1,7},{-1,7},{5,5},{-5,5},{7,1},{-7,1},
 {4,6},{-4,6},{6,4},{-6,4},{2,7},{-2,7},{7,2},{-7,2},{3,7},{-3,7},{7,3},{-7,3},{5,6},{-5,6},{6,5},{-6,5},{8,0},{4,7},{-4,7},{7,4},
 {-7,4},{8,1},{8,2},{6,6},{-6,6},{8,3},{5,7},{-5,7},{7,5},{-7,5},{8,4},{6,7},{-6,7},{7,6},{-7,6},{8,5},{7,7},{-7,7},{8,6},{8,7} };

static inline int wl_praefix(wl_br* b, int p) {
    if (p < 4) return p + 1;
    int eb = (p - 2) >> 1, off = (2 + (p & 1)) << eb;
    return off + (int)wl_bits(b, eb) + 1;
}
#define WL_TEILEN(a, b) (((a) + (1 << (b)) - 1) >> (b))

static int wl_bild(wl_br* b, uint32_t* out, int w, int h, int ebene0);

static int wl_bild(wl_br* b, uint32_t* out, int w, int h, int ebene0) {
    int ok = 0, ccbits = 0, ngrp = 1, mbits = 0, mw = 0;
    uint32_t* cache = 0; uint32_t* meta = 0; wl_gruppe* grp = 0;
    if (wl_bits(b, 1)) { ccbits = (int)wl_bits(b, 4); if (ccbits < 1 || ccbits > 11) return 0; }
    if (ebene0 && wl_bits(b, 1)) {
        mbits = (int)wl_bits(b, 3) + 2; mw = WL_TEILEN(w, mbits); int mh = WL_TEILEN(h, mbits);
        meta = (uint32_t*)W_ALLOC((size_t)mw * mh * 4); if (!meta) return 0;
        if (!wl_bild(b, meta, mw, mh, 0)) goto ende;
        int mx = 0; for (int i = 0; i < mw * mh; i++) { meta[i] = (meta[i] >> 8) & 0xFFFF; if ((int)meta[i] > mx) mx = (int)meta[i]; }
        ngrp = mx + 1; if (ngrp > WL_MAXGRP) goto ende;
    }
    int csz = ccbits ? 1 << ccbits : 0;
    grp = (wl_gruppe*)W_ALLOC((size_t)ngrp * sizeof(wl_gruppe)); if (!grp) goto ende;
    for (int g = 0; g < ngrp; g++) {
        static const int abc[5] = { 256 + 24, 256, 256, 256, 40 };
        for (int k = 0; k < 5; k++) {
            int a = abc[k] + (k == 0 ? csz : 0);
            if (!wl_code_lesen(b, &grp[g].h[k], a)) goto ende;
        }
    }
    if (csz) { cache = (uint32_t*)W_ALLOC((size_t)csz * 4); if (!cache) goto ende; }
    {
        int64_t total = (int64_t)w * h, pos = 0; int x = 0, y = 0;
        wl_gruppe* G = &grp[0];
        if (!meta) G = &grp[0];
        while (pos < total) {
            { static unsigned wz; if ((++wz & 0x3FFF) == 0) W_TICK(); }
            if (meta) G = &grp[meta[(y >> mbits) * mw + (x >> mbits)]];
            int s = wl_lies(b, &G->h[0]);
            if (b->err) goto ende;
            if (s < 256) {
                uint32_t r = (uint32_t)wl_lies(b, &G->h[1]), bl = (uint32_t)wl_lies(b, &G->h[2]), a = (uint32_t)wl_lies(b, &G->h[3]);
                uint32_t px = (a << 24) | (r << 16) | ((uint32_t)s << 8) | bl;
                out[pos++] = px; if (cache) cache[(0x1e35a7bdu * px) >> (32 - ccbits)] = px;
                if (++x >= w) { x = 0; y++; }
            } else if (s < 256 + 24) {
                int len = wl_praefix(b, s - 256);
                int dp = wl_lies(b, &G->h[4]); int dc = wl_praefix(b, dp);
                int dist;
                if (dc > 120) dist = dc - 120;
                else { dist = wl_dist_map[dc - 1][0] + wl_dist_map[dc - 1][1] * w; if (dist < 1) dist = 1; }
                if (dist > pos || pos + len > total) goto ende;
                for (int i = 0; i < len; i++) {
                    uint32_t px = out[pos - dist]; out[pos] = px; pos++;
                    if (cache) cache[(0x1e35a7bdu * px) >> (32 - ccbits)] = px;
                }
                x += len; while (x >= w) { x -= w; y++; }
            } else {
                int ci = s - 280; if (!cache || ci >= csz) goto ende;
                uint32_t px = cache[ci]; out[pos++] = px;
                if (++x >= w) { x = 0; y++; }
            }
        }
    }
    ok = !b->err;
ende:
    if (grp) { for (int g = 0; g < ngrp; g++) for (int k = 0; k < 5; k++) wl_huff_frei(&grp[g].h[k]); W_FREE(grp); }
    if (cache) W_FREE(cache);
    if (meta) W_FREE(meta);
    return ok;
}

static inline uint32_t wl_avg2(uint32_t a, uint32_t b) { return (((a ^ b) & 0xfefefefeu) >> 1) + (a & b); }
static inline int wl_clamp8(int v) { return v < 0 ? 0 : v > 255 ? 255 : v; }
static inline int wl_abs(int v) { return v < 0 ? -v : v; }
static uint32_t wl_pred(int m, uint32_t L, uint32_t T, uint32_t TR, uint32_t TL) {
    switch (m) {
    case 0: return 0xff000000u;
    case 1: return L;
    case 2: return T;
    case 3: return TR;
    case 4: return TL;
    case 5: return wl_avg2(wl_avg2(L, TR), T);
    case 6: return wl_avg2(L, TL);
    case 7: return wl_avg2(L, T);
    case 8: return wl_avg2(TL, T);
    case 9: return wl_avg2(T, TR);
    case 10: return wl_avg2(wl_avg2(L, TL), wl_avg2(T, TR));
    case 11: {
        int pl = 0, pt = 0;
        for (int s = 0; s < 32; s += 8) {
            int l = (L >> s) & 255, t = (T >> s) & 255, tl = (TL >> s) & 255;
            pl += wl_abs(t - tl); pt += wl_abs(l - tl);
        }
        return pl < pt ? L : T;
    }
    case 12: { uint32_t r = 0; for (int s = 0; s < 32; s += 8) r |= (uint32_t)wl_clamp8((int)((L >> s) & 255) + (int)((T >> s) & 255) - (int)((TL >> s) & 255)) << s; return r; }
    case 13: { uint32_t a = wl_avg2(L, T), r = 0; for (int s = 0; s < 32; s += 8) { int x = (a >> s) & 255, t = (TL >> s) & 255; r |= (uint32_t)wl_clamp8(x + (x - t) / 2) << s; } return r; }
    }
    return 0xff000000u;
}
static inline uint32_t wl_add(uint32_t a, uint32_t b) { return (((a & 0xff00ff00u) + (b & 0xff00ff00u)) & 0xff00ff00u) | (((a & 0x00ff00ffu) + (b & 0x00ff00ffu)) & 0x00ff00ffu); }

typedef struct { int typ, bits, w, wv; uint32_t* data; } wl_tr;

/* Rueckwaerts-Transformationen auf den Pixeln (in place); w = Breite der Daten nach der Transformation (vorher), h Hoehe */
static int wl_umkehr(wl_tr* t, uint32_t* px, int w, int h, uint32_t** neu_px, int* neu_w) {
    *neu_px = 0;
    if (t->typ == 2) { for (int i = 0; i < w * h; i++) { uint32_t p = px[i]; uint32_t g = (p >> 8) & 255; uint32_t r = (((p >> 16) & 255) + g) & 255, bl = ((p & 255) + g) & 255; px[i] = (p & 0xff00ff00u) | (r << 16) | bl; } return 1; }
    if (t->typ == 0) {
        int bits = t->bits, bw = WL_TEILEN(w, bits);
        px[0] = wl_add(px[0], 0xff000000u);
        for (int x = 1; x < w; x++) px[x] = wl_add(px[x], px[x - 1]);
        for (int y = 1; y < h; y++) {
            W_TICK();
            uint32_t* r = px + (size_t)y * w; uint32_t* up = r - w;
            r[0] = wl_add(r[0], up[0]);
            for (int x = 1; x < w; x++) {
                int m = (t->data[(y >> bits) * bw + (x >> bits)] >> 8) & 15;
                uint32_t TR = (x + 1 < w) ? up[x + 1] : r[0];      /* rechter Rand: erstes Pixel der aktuellen Zeile */
                r[x] = wl_add(r[x], wl_pred(m, r[x - 1], up[x], TR, up[x - 1]));
            }
        }
        return 1;
    }
    if (t->typ == 1) {
        int bits = t->bits, bw = WL_TEILEN(w, bits);
        for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
            uint32_t e = t->data[(y >> bits) * bw + (x >> bits)];
            int8_t g2r = (int8_t)(e & 255), g2b = (int8_t)((e >> 8) & 255), r2b = (int8_t)((e >> 16) & 255);
            uint32_t p = px[(size_t)y * w + x];
            int g = (int8_t)((p >> 8) & 255), r = (p >> 16) & 255, bl = p & 255;
            r = (r + ((g2r * g) >> 5)) & 255;
            bl = (bl + ((g2b * g) >> 5) + ((r2b * (int8_t)r) >> 5)) & 255;
            px[(size_t)y * w + x] = (p & 0xff00ff00u) | ((uint32_t)r << 16) | (uint32_t)bl;
        }
        return 1;
    }
    /* Farbindex: Pixel entpacken */
    int bitsz = t->bits;            /* 0..3 = Breite-Bits */
    int ow = t->wv;                 /* Ausgabebreite */
    uint32_t* o = (uint32_t*)W_ALLOC((size_t)ow * h * 4); if (!o) return 0;
    int ncol = t->w;
    for (int y = 0; y < h; y++) {
        W_TICK();
        for (int x = 0; x < ow; x++) {
            uint32_t idx;
            if (bitsz == 0) idx = (px[(size_t)y * w + x] >> 8) & 255;
            else {
                int per = 1 << bitsz, bpp = 8 >> bitsz;
                uint32_t g = (px[(size_t)y * w + (x >> bitsz)] >> 8) & 255;
                idx = (g >> ((x & (per - 1)) * bpp)) & ((1u << bpp) - 1);
            }
            o[(size_t)y * ow + x] = idx < (uint32_t)ncol ? t->data[idx] : 0;
        }
    }
    *neu_px = o; return 1;
}

/* Kompletter VP8L-Strom (ab Signaturbyte) -> out (w*h gerades ARGB). ohne_kopf: Alpha-Strom ohne 5 Kopfbytes (Breite/Hoehe bekannt). */
static int wl_dekodieren(const uint8_t* d, uint32_t n, int ohne_kopf, int* pw, int* ph, uint32_t** out_px) {
    wl_br b; memset(&b, 0, sizeof b); b.d = d; b.n = n;
    int w, h;
    if (!ohne_kopf) {
        if (n < 5 || d[0] != 0x2f) return 0;
        wl_bits(&b, 8);
        w = (int)wl_bits(&b, 14) + 1; h = (int)wl_bits(&b, 14) + 1; wl_bits(&b, 1); if (wl_bits(&b, 3) != 0) return 0;
        *pw = w; *ph = h;
    } else { w = *pw; h = *ph; }
    if ((int64_t)w * h > 64 * 1024 * 1024) return 0;
    wl_tr tr[4]; int nt = 0, cw = w, used = 0, ok = 0;
    uint32_t* px = 0; memset(tr, 0, sizeof tr);
    while (wl_bits(&b, 1)) {
        int t = (int)wl_bits(&b, 2);
        if (used & (1 << t) || nt >= 4) goto ende;
        used |= 1 << t; tr[nt].typ = t; tr[nt].wv = cw;
        if (t == 0 || t == 1) {
            tr[nt].bits = (int)wl_bits(&b, 3) + 2; int tw = WL_TEILEN(cw, tr[nt].bits), th = WL_TEILEN(h, tr[nt].bits);
            tr[nt].data = (uint32_t*)W_ALLOC((size_t)tw * th * 4); if (!tr[nt].data) goto ende;
            if (!wl_bild(&b, tr[nt].data, tw, th, 0)) { nt++; goto ende; }
        } else if (t == 3) {
            int nc = (int)wl_bits(&b, 8) + 1; tr[nt].w = nc;
            tr[nt].data = (uint32_t*)W_ALLOC(256 * 4); if (!tr[nt].data) goto ende;
            if (!wl_bild(&b, tr[nt].data, nc, 1, 0)) { nt++; goto ende; }
            for (int i = 1; i < nc; i++) tr[nt].data[i] = wl_add(tr[nt].data[i], tr[nt].data[i - 1]);
            tr[nt].bits = nc <= 2 ? 3 : nc <= 4 ? 2 : nc <= 16 ? 1 : 0;
            cw = WL_TEILEN(cw, tr[nt].bits);
        }
        nt++;
    }
    px = (uint32_t*)W_ALLOC((size_t)cw * h * 4); if (!px) goto ende;
    if (!wl_bild(&b, px, cw, h, 1)) goto ende;
    {
        int curw = cw;
        for (int i = nt - 1; i >= 0; i--) {
            uint32_t* np = 0; int nw = tr[i].wv;
            if (!wl_umkehr(&tr[i], px, curw, h, &np, &nw)) goto ende;
            if (np) { W_FREE(px); px = np; }
            curw = nw;
        }
    }
    ok = 1;
ende:
    for (int i = 0; i < nt; i++) if (tr[i].data) W_FREE(tr[i].data);
    if (!ok) { if (px) W_FREE(px); return 0; }
    *out_px = px; return 1;
}
