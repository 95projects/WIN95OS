/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#pragma GCC optimize("O2")
/*
 * Brotli-Decoder nach RFC 7932 (siehe brotli.h). Ein Strom wird in einem Zug in einen Puffer fester Groesse entpackt.
 * Praefixcodes werden kanonisch (wie bei Deflate) aus Codelaengen gebaut und bitweise gelesen - einfach statt schnell;
 * fuer Schriftdateien (einige 100 KB) reicht das.
 */
#include "brotli.h"
#include "heap.h"
#include "string.h"

struct br { const uint8_t* in; uint32_t n, pos; uint64_t acc; int nb; int pad; int err; };

static void refill(struct br* b) {
    while (b->nb <= 56) {
        uint64_t v = 0;
        if (b->pos < b->n) v = b->in[b->pos++]; else b->pad++;      /* hinter dem Ende: Nullbits, zaehlen als Ueberlauf */
        b->acc |= v << b->nb; b->nb += 8;
    }
}
static uint32_t gb(struct br* b, int k) {
    if (k <= 0) return 0;
    if (b->nb < k) refill(b);
    uint32_t v = (uint32_t)(b->acc & ((1ull << k) - 1));
    b->acc >>= k; b->nb -= k;
    if (b->nb < b->pad * 8) b->err = 1;
    return v;
}
static uint32_t peek(struct br* b, int k) { if (b->nb < k) refill(b); return (uint32_t)(b->acc & ((1u << k) - 1)); }
static void skipb(struct br* b, int k) { b->acc >>= k; b->nb -= k; if (b->nb < b->pad * 8) b->err = 1; }
static void align(struct br* b) { int d = b->nb & 7; if (d) { if (b->acc & ((1u << d) - 1)) b->err = 1; b->acc >>= d; b->nb -= d; } }

/* ─── kanonische Praefixcodes ─── */
struct hc { uint16_t cnt[16]; uint16_t* sym; int single; int one; };

static void hc_frei(struct hc* h) { if (h->sym) { kfree(h->sym); h->sym = 0; } }
static int hc_bauen(struct hc* h, const uint8_t* len, int n) {
    uint16_t offs[17]; int total = 0;
    memset(h, 0, sizeof *h);
    for (int i = 0; i < n; i++) h->cnt[len[i]]++;
    h->cnt[0] = 0;
    offs[1] = 0; for (int l = 1; l < 16; l++) offs[l + 1] = (uint16_t)(offs[l] + h->cnt[l]);
    total = offs[16];
    h->sym = (uint16_t*)kmalloc((total ? total : 1) * 2);
    if (!h->sym) return -1;
    for (int i = 0; i < n; i++) if (len[i]) h->sym[offs[len[i]]++] = (uint16_t)i;
    return 0;
}
static int hc_lesen(struct br* b, const struct hc* h) {
    if (h->single) return h->one;
    int code = 0, first = 0, index = 0;
    for (int l = 1; l <= 15; l++) {
        code |= (int)gb(b, 1);
        int c = h->cnt[l];
        if (code - c < first) return h->sym[index + (code - first)];
        index += c; first += c; first <<= 1; code <<= 1;
    }
    b->err = 1; return 0;
}

static const uint8_t cl_order[18] = { 1, 2, 3, 4, 0, 5, 17, 6, 16, 7, 8, 9, 10, 11, 12, 13, 14, 15 };
static const uint8_t cl_len[16] = { 2, 2, 2, 3, 2, 2, 2, 4, 2, 2, 2, 3, 2, 2, 2, 4 };
static const uint8_t cl_val[16] = { 0, 4, 3, 2, 0, 4, 3, 1, 0, 4, 3, 2, 0, 4, 3, 5 };

static int code_lesen(struct br* b, int asize, struct hc* h) {
    memset(h, 0, sizeof *h);
    uint8_t* lens = (uint8_t*)kmalloc(asize + 1);
    if (!lens) return -1;
    memset(lens, 0, asize + 1);
    int hskip = (int)gb(b, 2), r = 0;
    if (hskip == 1) {
        int nbits = 0; while ((1 << nbits) < asize) nbits++;
        int ns = (int)gb(b, 2) + 1, s[4];
        for (int i = 0; i < ns; i++) { s[i] = (int)gb(b, nbits); if (s[i] >= asize) r = -1; }
        for (int i = 0; i < ns; i++) for (int j = i + 1; j < ns; j++) if (s[i] == s[j]) r = -1;
        if (!r) {
            if (ns == 1) { h->single = 1; h->one = s[0]; }
            else {
                if (ns == 2) { lens[s[0]] = 1; lens[s[1]] = 1; }
                else if (ns == 3) { lens[s[0]] = 1; lens[s[1]] = 2; lens[s[2]] = 2; }
                else if (gb(b, 1) == 0) { for (int i = 0; i < 4; i++) lens[s[i]] = 2; }
                else { lens[s[0]] = 1; lens[s[1]] = 2; lens[s[2]] = 3; lens[s[3]] = 3; }
                r = hc_bauen(h, lens, asize);
            }
        }
    } else {
        uint8_t cll[18]; memset(cll, 0, sizeof cll);
        int space = 32, ncodes = 0;
        for (int i = hskip; i < 18; i++) {
            uint32_t v = peek(b, 4); skipb(b, cl_len[v]);
            int l = cl_val[v]; cll[cl_order[i]] = (uint8_t)l;
            if (l) { space -= 32 >> l; ncodes++; if (space <= 0) break; }
        }
        if (b->err || !(ncodes == 1 || space == 0)) r = -1;
        struct hc ch; memset(&ch, 0, sizeof ch);
        if (!r) {
            if (ncodes == 1) { ch.single = 1; for (int i = 0; i < 18; i++) if (cll[i]) ch.one = i; }
            else if (hc_bauen(&ch, cll, 18)) r = -1;
        }
        if (!r) {
            int sym = 0, prev = 8, rep = 0, replen = 0, sp = 32768;
            while (sym < asize && sp > 0 && !b->err) {
                int cl = hc_lesen(b, &ch);
                if (cl < 16) {
                    rep = 0; lens[sym++] = (uint8_t)cl;
                    if (cl) { prev = cl; sp -= 32768 >> cl; }
                } else {
                    int eb = cl == 16 ? 2 : 3, nl = cl == 16 ? prev : 0;
                    if (replen != nl) { rep = 0; replen = nl; }
                    int old = rep;
                    if (rep > 0) { rep -= 2; rep <<= eb; }
                    rep += (int)gb(b, eb) + 3;
                    int delta = rep - old;
                    if (sym + delta > asize) { r = -1; break; }
                    for (int i = 0; i < delta; i++) lens[sym++] = (uint8_t)replen;
                    if (replen) sp -= delta << (15 - replen);
                }
            }
            if (sp != 0) r = -1;
            if (!r) r = hc_bauen(h, lens, asize);
        }
        hc_frei(&ch);
    }
    kfree(lens);
    if (b->err) r = -1;
    if (r) hc_frei(h);
    return r;
}

static int varlen(struct br* b) {      /* 1..256 */
    if (!gb(b, 1)) return 1;
    int n = (int)gb(b, 3);
    if (n == 0) return 2;
    return (1 << n) + 1 + (int)gb(b, n);
}

/* Kontextkarte (mit optionaler inverser Move-to-front-Transformation) */
static int cmap_lesen(struct br* b, int ntrees, uint8_t* map, int size) {
    memset(map, 0, size);
    if (ntrees < 2) return 0;
    int rlemax = 0;
    if (gb(b, 1)) rlemax = (int)gb(b, 4) + 1;
    struct hc h;
    if (code_lesen(b, ntrees + rlemax, &h)) return -1;
    int i = 0, r = 0;
    while (i < size && !b->err) {
        int s = hc_lesen(b, &h);
        if (s == 0) map[i++] = 0;
        else if (s <= rlemax) {
            int run = (1 << s) + (int)gb(b, s);
            if (i + run > size) { r = -1; break; }
            while (run--) map[i++] = 0;
        } else map[i++] = (uint8_t)(s - rlemax);
    }
    hc_frei(&h);
    if (r || b->err) return -1;
    if (gb(b, 1)) {
        uint8_t mtf[256]; for (int k = 0; k < 256; k++) mtf[k] = (uint8_t)k;
        for (i = 0; i < size; i++) {
            int idx = map[i]; uint8_t v = mtf[idx];
            map[i] = v;
            for (; idx > 0; idx--) mtf[idx] = mtf[idx - 1];
            mtf[0] = v;
        }
    }
    return b->err ? -1 : 0;
}

/* Blocktypen */
struct bt { int nt, cur, prev; uint32_t left; struct hc tc, cc; };
static const uint16_t bl_base[26] = { 1, 5, 9, 13, 17, 25, 33, 41, 49, 65, 81, 97, 113, 145, 177, 209, 241, 305, 369, 497, 753, 1265, 2289, 4337, 8433, 16625 };
static const uint8_t bl_bits[26] = { 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 6, 6, 7, 8, 9, 10, 11, 12, 13, 24 };
static uint32_t bl_lesen(struct br* b, struct bt* t) { int s = hc_lesen(b, &t->cc); return bl_base[s] + gb(b, bl_bits[s]); }
static int bt_kopf(struct br* b, struct bt* t) {
    t->nt = varlen(b); t->cur = 0; t->prev = 1; t->left = 0x40000000u;
    if (t->nt >= 2) {
        if (code_lesen(b, t->nt + 2, &t->tc)) return -1;
        if (code_lesen(b, 26, &t->cc)) return -1;
        t->left = bl_lesen(b, t);
    }
    return b->err ? -1 : 0;
}
static void bt_wechsel(struct br* b, struct bt* t) {
    int s = hc_lesen(b, &t->tc), nt;
    if (s == 0) nt = t->prev; else if (s == 1) nt = t->cur + 1; else nt = s - 2;
    if (nt >= t->nt) nt -= t->nt;
    t->prev = t->cur; t->cur = nt;
    t->left = bl_lesen(b, t);
}

static const uint8_t ins_bits[24] = { 0, 0, 0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 7, 8, 9, 10, 12, 14, 24 };
static const uint32_t ins_base[24] = { 0, 1, 2, 3, 4, 5, 6, 8, 10, 14, 18, 26, 34, 50, 66, 98, 130, 194, 322, 578, 1090, 2114, 6210, 22594 };
static const uint8_t cp_bits[24] = { 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 7, 8, 9, 10, 24 };
static const uint32_t cp_base[24] = { 2, 3, 4, 5, 6, 7, 8, 9, 10, 12, 14, 18, 22, 30, 38, 54, 70, 102, 134, 198, 326, 582, 1094, 2118 };
static const uint8_t cell_ins[11] = { 0, 0, 0, 0, 8, 8, 0, 16, 8, 16, 16 };
static const uint8_t cell_cp[11] = { 0, 8, 0, 8, 0, 8, 16, 0, 16, 8, 16 };

/* Wort aus dem statischen Woerterbuch mit Transformation; Rueckgabe: Laenge oder -1 */
static void gross(uint8_t* p, int len) {
    if (p[0] < 0xC0) { if (p[0] >= 'a' && p[0] <= 'z') p[0] ^= 32; }
    else if (p[0] < 0xE0) { if (len > 1) p[1] ^= 32; }
    else if (len > 2) p[2] ^= 5;
}
static int gross_schritt(uint8_t p0) { return p0 < 0xC0 ? 1 : p0 < 0xE0 ? 2 : 3; }
static int woerterbuch(uint8_t* o, uint32_t cap, int len, uint32_t wid) {
    if (len < 4 || len > 24) return -1;
    int sb = br_size_bits[len];
    uint32_t idx = wid & ((1u << sb) - 1), ti = wid >> sb;
    if (ti >= (uint32_t)br_ntrans) return -1;
    const uint8_t* w = br_dict + br_offsets[len] + idx * (uint32_t)len;
    const uint8_t* t = br_trans + ti * 3;
    const uint8_t* pre = br_prefsuf + br_prefsuf_map[t[0]];
    const uint8_t* suf = br_prefsuf + br_prefsuf_map[t[2]];
    int type = t[1], wl = len;
    if (type >= 1 && type <= 9) { wl = len > type ? len - type : 0; }
    else if (type >= 12 && type <= 20) { int sk = type - 11; if (len > sk) { w += sk; wl = len - sk; } else { w += len; wl = 0; } }
    uint32_t total = (uint32_t)pre[0] + wl + suf[0];
    if (total > cap) return -1;
    uint8_t* d = o;
    for (int i = 0; i < pre[0]; i++) *d++ = pre[1 + i];
    uint8_t* wp = d;
    for (int i = 0; i < wl; i++) *d++ = w[i];
    if (type == 10) { if (wl > 0) gross(wp, wl); }
    else if (type == 11) { int l = wl; uint8_t* q = wp; while (l > 0) { int st = gross_schritt(q[0]); gross(q, l); q += st; l -= st; } }
    for (int i = 0; i < suf[0]; i++) *d++ = suf[1 + i];
    return (int)total;
}

struct mb {
    struct bt bl[3];
    struct hc *lt, *it, *dt;
    int nlt, nit, ndt;
    uint8_t *cmode, *lmap, *dmap;
};
static void mb_frei(struct mb* m) {
    for (int i = 0; i < 3; i++) { hc_frei(&m->bl[i].tc); hc_frei(&m->bl[i].cc); }
    for (int i = 0; i < m->nlt; i++) hc_frei(&m->lt[i]);
    for (int i = 0; i < m->nit; i++) hc_frei(&m->it[i]);
    for (int i = 0; i < m->ndt; i++) hc_frei(&m->dt[i]);
    if (m->lt) kfree(m->lt); if (m->it) kfree(m->it); if (m->dt) kfree(m->dt);
    if (m->cmode) kfree(m->cmode); if (m->lmap) kfree(m->lmap); if (m->dmap) kfree(m->dmap);
    memset(m, 0, sizeof *m);
}
static void* kz(uint32_t n) { void* p = kmalloc(n ? n : 1); if (p) memset(p, 0, n ? n : 1); return p; }

/* Eine komprimierte Metablock-Folge ab dem Kopf; Rueckgabe 0 ok, -1 Fehler, 1 Ausgabe zu klein */
static int metablock(struct br* b, uint8_t* out, uint32_t cap, uint32_t* ppos, uint32_t mlen, uint32_t wsize, int* dr) {
    struct mb m; memset(&m, 0, sizeof m);
    int res = -1;
    uint32_t pos = *ppos, end = pos + mlen;
    if (end > cap || end < pos) return 1;
    if (bt_kopf(b, &m.bl[0]) || bt_kopf(b, &m.bl[1]) || bt_kopf(b, &m.bl[2])) goto fertig;
    int npost = (int)gb(b, 2), ndirect = (int)gb(b, 4) << npost;
    m.cmode = (uint8_t*)kz(m.bl[0].nt);
    if (!m.cmode) goto fertig;
    for (int i = 0; i < m.bl[0].nt; i++) m.cmode[i] = (uint8_t)gb(b, 2);
    m.nlt = varlen(b);
    m.lmap = (uint8_t*)kz(64 * m.bl[0].nt);
    if (!m.lmap || cmap_lesen(b, m.nlt, m.lmap, 64 * m.bl[0].nt)) goto fertig;
    m.ndt = varlen(b);
    m.dmap = (uint8_t*)kz(4 * m.bl[2].nt);
    if (!m.dmap || cmap_lesen(b, m.ndt, m.dmap, 4 * m.bl[2].nt)) goto fertig;
    m.nit = m.bl[1].nt;
    m.lt = (struct hc*)kz(sizeof(struct hc) * m.nlt);
    m.it = (struct hc*)kz(sizeof(struct hc) * m.nit);
    m.dt = (struct hc*)kz(sizeof(struct hc) * m.ndt);
    if (!m.lt || !m.it || !m.dt) { m.nlt = m.nit = m.ndt = 0; goto fertig; }
    int dsize = 16 + ndirect + (48 << npost);
    for (int i = 0; i < m.nlt; i++) if (code_lesen(b, 256, &m.lt[i])) { m.nlt = i; goto fertig; }
    for (int i = 0; i < m.nit; i++) if (code_lesen(b, 704, &m.it[i])) { m.nit = i; goto fertig; }
    for (int i = 0; i < m.ndt; i++) if (code_lesen(b, dsize, &m.dt[i])) { m.ndt = i; goto fertig; }

    while (pos < end) {
        if (b->err) goto fertig;
        if (m.bl[1].left == 0) bt_wechsel(b, &m.bl[1]);
        m.bl[1].left--;
        int sym = hc_lesen(b, &m.it[m.bl[1].cur]);
        int cell = sym >> 6;
        int ic = cell_ins[cell] + ((sym >> 3) & 7), cc = cell_cp[cell] + (sym & 7);
        uint32_t ilen = ins_base[ic] + gb(b, ins_bits[ic]);
        uint32_t clen = cp_base[cc] + gb(b, cp_bits[cc]);
        if (b->err || ilen > end - pos) goto fertig;
        for (uint32_t i = 0; i < ilen; i++) {
            if (m.bl[0].left == 0) bt_wechsel(b, &m.bl[0]);
            m.bl[0].left--;
            int p1 = pos > 0 ? out[pos - 1] : 0, p2 = pos > 1 ? out[pos - 2] : 0;
            const uint8_t* lut = br_ctx + ((unsigned)m.cmode[m.bl[0].cur] << 9);
            int tr = m.lmap[m.bl[0].cur * 64 + (lut[p1] | lut[256 + p2])];
            out[pos++] = (uint8_t)hc_lesen(b, &m.lt[tr]);
        }
        if (b->err) goto fertig;
        if (pos >= end) break;
        int dcode;
        if (cell < 2) dcode = 0;
        else {
            if (m.bl[2].left == 0) bt_wechsel(b, &m.bl[2]);
            m.bl[2].left--;
            int dctx = clen > 4 ? 3 : (int)clen - 2;
            dcode = hc_lesen(b, &m.dt[m.dmap[m.bl[2].cur * 4 + dctx]]);
        }
        int64_t dist;
        if (dcode < 16) {
            static const int8_t adj[16] = { 0, 0, 0, 0, -1, 1, -2, 2, -3, 3, -1, 1, -2, 2, -3, 3 };
            if (dcode < 4) dist = dr[dcode];
            else dist = (int64_t)dr[dcode < 10 ? 0 : 1] + adj[dcode];
        } else if (dcode < 16 + ndirect) dist = dcode - 15;
        else {
            int d = dcode - ndirect - 16;
            int nb = 1 + (d >> (npost + 1));
            int hc2 = d >> npost, lc = d & ((1 << npost) - 1);
            int64_t off = (int64_t)((2 + (hc2 & 1)) << nb) - 4;
            int64_t ex = gb(b, nb);
            dist = ((off + ex) << npost) + lc + ndirect + 1;
        }
        if (b->err || dist <= 0) goto fertig;
        uint32_t maxd = pos < wsize ? pos : wsize;
        if ((uint64_t)dist <= maxd) {
            if (clen > end - pos) goto fertig;
            if (dcode != 0) { dr[3] = dr[2]; dr[2] = dr[1]; dr[1] = dr[0]; dr[0] = (int)dist; }
            const uint8_t* s = out + pos - dist;
            for (uint32_t i = 0; i < clen; i++) out[pos + i] = s[i];
            pos += clen;
        } else {
            int w = woerterbuch(out + pos, end - pos, (int)clen, (uint32_t)(dist - maxd - 1));
            if (w < 0) goto fertig;
            pos += (uint32_t)w;
        }
    }
    res = (pos == end && !b->err) ? 0 : -1;
fertig:
    mb_frei(&m);
    *ppos = pos;
    return res;
}

int brotli_entpacken(const uint8_t* ein, uint32_t ein_len, uint8_t* aus, uint32_t aus_cap, uint32_t* aus_len) {
    struct br b; memset(&b, 0, sizeof b); b.in = ein; b.n = ein_len;
    uint32_t pos = 0; int dr[4] = { 4, 11, 15, 16 }, res = -1;
    *aus_len = 0;
    int wbits;
    if (!gb(&b, 1)) wbits = 16;
    else {
        int n = (int)gb(&b, 3);
        if (n) wbits = 17 + n;
        else { int m = (int)gb(&b, 3); if (m == 0) wbits = 17; else if (m == 1) return -1; else wbits = 8 + m; }
    }
    uint32_t wsize = (1u << wbits) - 16;
    for (;;) {
        int last = (int)gb(&b, 1);
        if (last && gb(&b, 1)) { res = 0; break; }
        int nn = (int)gb(&b, 2);
        if (nn == 3) {                                  /* Metadaten ueberspringen */
            if (gb(&b, 1)) break;
            int nbytes = (int)gb(&b, 2);
            uint32_t sk = 0;
            for (int i = 0; i < nbytes; i++) sk |= gb(&b, 8) << (8 * i);
            if (nbytes) sk++;
            align(&b);
            for (uint32_t i = 0; i < sk && !b.err; i++) gb(&b, 8);
            if (b.err) break;
            if (last) { res = 0; break; }
            continue;
        }
        int nib = 4 + nn;
        uint32_t mlen = 0;
        for (int i = 0; i < nib; i++) mlen |= gb(&b, 4) << (4 * i);
        if (nib > 4 && (mlen >> (4 * (nib - 1))) == 0) break;      /* hoechstes Halbbyte darf nicht 0 sein */
        mlen++;
        if (b.err) break;
        if (!last && gb(&b, 1)) {                       /* unkomprimiert */
            align(&b);
            if (b.err) break;
            if (mlen > aus_cap - pos) { res = 1; break; }
            for (uint32_t i = 0; i < mlen && !b.err; i++) aus[pos + i] = (uint8_t)gb(&b, 8);
            if (b.err) break;
            pos += mlen;
        } else {
            int r = metablock(&b, aus, aus_cap, &pos, mlen, wsize, dr);
            if (r) { res = r; break; }
        }
        if (last) { res = 0; break; }
    }
    *aus_len = pos;
    return res;
}
