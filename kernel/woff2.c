/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#pragma GCC optimize("O2")
/*
 * WOFF2-Leser (siehe woff2.h). Format: 48-Byte-Kopf, Tabellenverzeichnis mit UIntBase128-Laengen, ein Brotli-Strom fuer alle Tabellen.
 * glyf wird aus sechs Teilstroemen (nContour, nPoints, flags, Koordinatentripel, composite, bbox, instructions) zu normalen
 * TrueType-Glyphen zusammengesetzt, loca daraus berechnet, hmtx ggf. aus den Umrissbegrenzungen ergaenzt.
 */
#include "woff2.h"
#include "brotli.h"
#include "heap.h"
#include "string.h"

static const char* const bekannt[63] = {
    "cmap", "head", "hhea", "hmtx", "maxp", "name", "OS/2", "post", "cvt ", "fpgm", "glyf", "loca", "prep", "CFF ", "VORG", "EBDT",
    "EBLC", "gasp", "hdmx", "kern", "LTSH", "PCLT", "VDMX", "vhea", "vmtx", "BASE", "GDEF", "GPOS", "GSUB", "EBSC", "JSTF", "MATH",
    "CBDT", "CBLC", "COLR", "CPAL", "SVG ", "sbix", "acnt", "avar", "bdat", "bloc", "bsln", "cvar", "fdsc", "feat", "fmtx", "fvar",
    "gvar", "hsty", "just", "lcar", "mort", "morx", "opbd", "prop", "trak", "Zapf", "Silf", "Glat", "Gloc", "Feat", "Sill" };

static inline unsigned r16(const uint8_t* p) { return ((unsigned)p[0] << 8) | p[1]; }
static inline uint32_t r32(const uint8_t* p) { return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]; }
static inline void w16(uint8_t* p, unsigned v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
static inline void w32(uint8_t* p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }

struct tab { uint8_t tag[4]; int flags; uint32_t orig, tlen, off, ooff, olen; int transformed; uint8_t* buf; };

/* Lesezeiger auf einen Teilstrom */
struct strm { const uint8_t* p; const uint8_t* e; int err; };
static int sb(struct strm* s) { if (s->p >= s->e) { s->err = 1; return 0; } return *s->p++; }
static int s16(struct strm* s) { int a = sb(s); return (a << 8) | sb(s); }
static int u255(struct strm* s) {
    int c = sb(s);
    if (c == 253) return s16(s);
    if (c == 255) return 253 + sb(s);
    if (c == 254) return 506 + sb(s);
    return c;
}
static int base128(const uint8_t** pp, const uint8_t* e, uint32_t* v) {
    uint32_t a = 0;
    for (int i = 0; i < 5; i++) {
        if (*pp >= e) return -1;
        uint8_t c = *(*pp)++;
        if (i == 0 && c == 0x80) return -1;
        if (a & 0xFE000000u) return -1;
        a = (a << 7) | (c & 0x7F);
        if (!(c & 0x80)) { *v = a; return 0; }
    }
    return -1;
}

static int mit_vz(int flag, int v) { return (flag & 1) ? v : -v; }

/* Ausgabepuffer auf mindestens need Bytes (plus Reserve) vergroessern */
static int wachsen(uint8_t** g, uint32_t* cap, uint32_t need) {
    if (need <= *cap) return 0;
    if (need > 48u * 1024u * 1024u) return -1;
    uint32_t nc = *cap * 2; if (nc < need + 4096) nc = need + 4096;
    uint8_t* n = (uint8_t*)kmalloc(nc);
    if (!n) return -1;
    memcpy(n, *g, *cap);
    kfree(*g); *g = n; *cap = nc;
    return 0;
}

/* glyf/loca rueckbauen. t = transformierte glyf-Daten. Liefert glyf (kmalloc, *glen), loca (kmalloc, *llen), xmin je Glyphe. */
static int glyf_bauen(const uint8_t* t, uint32_t tn, uint32_t glyf_max, uint8_t** glyf, uint32_t* glen, uint8_t** loca, uint32_t* llen, int16_t** xmin, int* pnglyph, int* pfmt) {
    if (tn < 36) return -1;
    unsigned optflags = r16(t + 2), ng = r16(t + 4), fmt = r16(t + 6);
    (void)optflags;
    uint32_t sz[7]; uint32_t tot = 36;
    for (int i = 0; i < 7; i++) { sz[i] = r32(t + 8 + i * 4); if (sz[i] > tn) return -1; tot += sz[i]; if (tot > tn) return -1; }
    struct strm nc = { t + 36, t + 36 + sz[0], 0 };
    struct strm np = { nc.e, nc.e + sz[1], 0 };
    struct strm fl = { np.e, np.e + sz[2], 0 };
    struct strm gl = { fl.e, fl.e + sz[3], 0 };
    struct strm cp = { gl.e, gl.e + sz[4], 0 };
    struct strm bb = { cp.e, cp.e + sz[5], 0 };
    struct strm in = { bb.e, bb.e + sz[6], 0 };
    uint32_t bmlen = 4u * ((ng + 31) / 32);
    if ((uint32_t)(bb.e - bb.p) < bmlen) return -1;
    const uint8_t* bmap = bb.p; bb.p += bmlen;
    uint32_t gcap = glyf_max + 4096;
    uint8_t* g = (uint8_t*)kmalloc(gcap);
    uint32_t* offs = (uint32_t*)kmalloc((ng + 1) * 4);
    int16_t* xm = (int16_t*)kmalloc((ng ? ng : 1) * 2);
    int16_t* px = 0; int16_t* py = 0; uint8_t* pf = 0; int pcap = 0;
    int r = -1;
    if (!g || !offs || !xm) goto aus;
    uint32_t o = 0;
    for (unsigned gi = 0; gi < ng; gi++) {
        offs[gi] = o; xm[gi] = 0;
        int nco = (int16_t)s16(&nc);
        if (nc.err) goto aus;
        if (nco == 0) continue;
        int hasbb = (bmap[gi >> 3] >> (7 - (gi & 7))) & 1;
        if (nco == -1) {
            if (!hasbb) goto aus;
            /* Verbundglyphe: Komponenten roh uebernehmen */
            if (wachsen(&g, &gcap, o + 16 + (uint32_t)(cp.e - cp.p) + 8)) goto aus;
            w16(g + o, 0xFFFF);
            for (int i = 0; i < 4; i++) w16(g + o + 2 + i * 2, (unsigned)s16(&bb));
            uint32_t q = o + 10; int more = 1, instr = 0;
            while (more) {
                unsigned flags = (unsigned)s16(&cp);
                unsigned gidx = (unsigned)s16(&cp);
                if (cp.err) goto aus;
                int extra = (flags & 1) ? 4 : 2;
                if (flags & 8) extra += 2; else if (flags & 0x40) extra += 4; else if (flags & 0x80) extra += 8;
                w16(g + q, flags); w16(g + q + 2, gidx); q += 4;
                for (int i = 0; i < extra; i++) g[q++] = (uint8_t)sb(&cp);
                more = (flags & 0x20) != 0; if (flags & 0x100) instr = 1;
                if (cp.err) goto aus;
            }
            if (instr) {
                int il = u255(&gl);
                if (gl.err || in.e - in.p < il || wachsen(&g, &gcap, q + 2 + il + 8)) goto aus;
                w16(g + q, il); q += 2;
                memcpy(g + q, in.p, il); in.p += il; q += il;
            }
            xm[gi] = (int16_t)r16(g + o + 2);
            while (q & 3) g[q++] = 0;
            o = q;
            continue;
        }
        if (nco < 0) goto aus;
        /* einfache Glyphe */
        int total = 0;
        if (wachsen(&g, &gcap, o + 16 + 2 * (uint32_t)nco)) goto aus;
        int endpt = -1;
        for (int c = 0; c < nco; c++) {
            int npnt = u255(&np); if (np.err) goto aus;
            endpt += npnt; total += npnt;
            if (total > 65535) goto aus;
            w16(g + o + 10 + 2 * c, (unsigned)endpt);
        }
        if (total > pcap) {
            if (px) { kfree(px); kfree(py); kfree(pf); }
            pcap = total + 64;
            px = (int16_t*)kmalloc(pcap * 2); py = (int16_t*)kmalloc(pcap * 2); pf = (uint8_t*)kmalloc(pcap);
            if (!px || !py || !pf) { pcap = 0; goto aus; }
        }
        if (fl.e - fl.p < total) goto aus;
        int x = 0, y = 0;
        for (int i = 0; i < total; i++) {
            int f = *fl.p++;
            int oc = !(f >> 7); f &= 0x7F;
            int nbyt = f < 84 ? 1 : f < 120 ? 2 : f < 124 ? 3 : 4;
            if (gl.e - gl.p < nbyt) goto aus;
            const uint8_t* d = gl.p; gl.p += nbyt;
            int dx, dy;
            if (f < 10) { dx = 0; dy = mit_vz(f, ((f & 14) << 7) + d[0]); }
            else if (f < 20) { dx = mit_vz(f, (((f - 10) & 14) << 7) + d[0]); dy = 0; }
            else if (f < 84) { int b0 = f - 20, b1 = d[0]; dx = mit_vz(f, 1 + (b0 & 0x30) + (b1 >> 4)); dy = mit_vz(f >> 1, 1 + ((b0 & 0x0c) << 2) + (b1 & 0x0f)); }
            else if (f < 120) { int b0 = f - 84; dx = mit_vz(f, 1 + ((b0 / 12) << 8) + d[0]); dy = mit_vz(f >> 1, 1 + (((b0 % 12) >> 2) << 8) + d[1]); }
            else if (f < 124) { int b2 = d[1]; dx = mit_vz(f, (d[0] << 4) + (b2 >> 4)); dy = mit_vz(f >> 1, ((b2 & 0x0f) << 8) + d[2]); }
            else { dx = mit_vz(f, (d[0] << 8) + d[1]); dy = mit_vz(f >> 1, (d[2] << 8) + d[3]); }
            x += dx; y += dy;
            px[i] = (int16_t)x; py[i] = (int16_t)y; pf[i] = (uint8_t)oc;
        }
        int il = u255(&gl);
        if (gl.err || in.e - in.p < il) goto aus;
        /* Begrenzung */
        int x0 = 32767, y0 = 32767, x1 = -32768, y1 = -32768;
        for (int i = 0; i < total; i++) {
            if (px[i] < x0) x0 = px[i]; if (px[i] > x1) x1 = px[i];
            if (py[i] < y0) y0 = py[i]; if (py[i] > y1) y1 = py[i];
        }
        w16(g + o, (unsigned)nco);
        if (hasbb) { for (int i = 0; i < 4; i++) w16(g + o + 2 + i * 2, (unsigned)s16(&bb)); if (bb.err) goto aus; }
        else { w16(g + o + 2, (unsigned)x0); w16(g + o + 4, (unsigned)y0); w16(g + o + 6, (unsigned)x1); w16(g + o + 8, (unsigned)y1); }
        xm[gi] = (int16_t)r16(g + o + 2);
        uint32_t q = o + 10 + 2 * (uint32_t)nco;
        if (wachsen(&g, &gcap, q + 2 + il + (uint32_t)total * 5 + 8)) goto aus;
        w16(g + q, il); q += 2;
        memcpy(g + q, in.p, il); in.p += il; q += il;
        /* Flags ohne Wiederholung, danach x und y (absolut -> Differenzen) */
        uint32_t fq = q; q += total;
        int lx = 0, ly = 0;
        uint32_t xq = q, yq;
        for (int i = 0; i < total; i++) {
            int dx = px[i] - lx; lx = px[i];
            int f = pf[i] ? 1 : 0;
            if (dx == 0) f |= 0x10;
            else if (dx > -256 && dx < 256) { f |= 2 | (dx > 0 ? 0x10 : 0); g[q++] = (uint8_t)(dx < 0 ? -dx : dx); }
            else { w16(g + q, (unsigned)dx & 0xFFFF); q += 2; }
            g[fq + i] = (uint8_t)f;
        }
        yq = q; (void)xq; (void)yq;
        for (int i = 0; i < total; i++) {
            int dy = py[i] - ly; ly = py[i];
            if (dy == 0) g[fq + i] |= 0x20;
            else if (dy > -256 && dy < 256) { g[fq + i] |= 4 | (dy > 0 ? 0x20 : 0); g[q++] = (uint8_t)(dy < 0 ? -dy : dy); }
            else { w16(g + q, (unsigned)dy & 0xFFFF); q += 2; }
        }
        while (q & 3) g[q++] = 0;
        o = q;
    }
    offs[ng] = o;
    /* loca */
    {
        uint32_t ll = (ng + 1) * (fmt ? 4u : 2u);
        uint8_t* l = (uint8_t*)kmalloc(ll + 4);
        if (!l) goto aus;
        for (unsigned i = 0; i <= ng; i++) {
            if (fmt) w32(l + i * 4, offs[i]);
            else { if (offs[i] > 0x1FFFE) { kfree(l); goto aus; } w16(l + i * 2, offs[i] >> 1); }
        }
        *loca = l; *llen = ll;
    }
    *glyf = g; *glen = o; *xmin = xm; *pnglyph = (int)ng; *pfmt = (int)fmt;
    g = 0; xm = 0; r = 0;
aus:
    if (g) kfree(g);
    if (offs) kfree(offs);
    if (xm) kfree(xm);
    if (px) { kfree(px); kfree(py); kfree(pf); }
    return r;
}

static uint32_t summe(const uint8_t* p, uint32_t n) {
    uint32_t s = 0, i = 0;
    for (; i + 4 <= n; i += 4) s += r32(p + i);
    if (i < n) { uint32_t v = 0; for (int k = 0; k < 4; k++) v = (v << 8) | (i + k < n ? p[i + k] : 0); s += v; }
    return s;
}

uint8_t* woff2_entpacken(const uint8_t* w, uint32_t n, uint32_t* out_n) {
    if (n < 48 || r32(w) != 0x774F4632u) return 0;
    uint32_t flavor = r32(w + 4);
    if (flavor == 0x74746366u) return 0;                 /* ttcf */
    unsigned nt = r16(w + 12);
    uint32_t csize = r32(w + 20);
    if (nt == 0 || nt > 64 || r32(w + 8) > n) return 0;
    struct tab* T = (struct tab*)kmalloc(sizeof(struct tab) * nt);
    if (!T) return 0;
    memset(T, 0, sizeof(struct tab) * nt);
    const uint8_t* p = w + 48; const uint8_t* e = w + n;
    uint8_t *raw = 0, *res = 0, *glyf = 0, *loca = 0, *hmtx = 0; int16_t* xmin = 0;
    uint32_t rawtot = 0;
    int ig = -1, il = -1, ih = -1, ihead = -1, ihhea = -1, imaxp = -1;
    for (unsigned i = 0; i < nt; i++) {
        if (p >= e) goto aus;
        int fl = *p++;
        struct tab* t = &T[i];
        if ((fl & 63) == 63) { if (e - p < 4) goto aus; memcpy(t->tag, p, 4); p += 4; }
        else memcpy(t->tag, bekannt[fl & 63], 4);
        int ver = fl >> 6;
        if (base128(&p, e, &t->orig)) goto aus;
        int isg = !memcmp(t->tag, "glyf", 4), isl = !memcmp(t->tag, "loca", 4), ish = !memcmp(t->tag, "hmtx", 4);
        t->transformed = (isg || isl) ? (ver == 0) : ish ? (ver == 1) : (ver != 0);
        if (t->transformed && !(isg || isl || ish)) goto aus;
        if (t->transformed) { if (base128(&p, e, &t->tlen)) goto aus; }
        else t->tlen = t->orig;
        if (t->orig > 16u * 1024u * 1024u || t->tlen > 16u * 1024u * 1024u) goto aus;
        t->off = rawtot; rawtot += t->tlen;
        if (rawtot > 32u * 1024u * 1024u) goto aus;
        if (isg) ig = (int)i; if (isl) il = (int)i; if (ish) ih = (int)i;
        if (!memcmp(t->tag, "head", 4)) ihead = (int)i;
        if (!memcmp(t->tag, "hhea", 4)) ihhea = (int)i;
        if (!memcmp(t->tag, "maxp", 4)) imaxp = (int)i;
    }
    if (csize > (uint32_t)(e - p)) goto aus;
    if ((ig >= 0 && il >= 0) && (T[ig].transformed != T[il].transformed)) goto aus;
    if (ig >= 0 && T[ig].transformed && il < 0) goto aus;
    raw = (uint8_t*)kmalloc(rawtot + 16);
    if (!raw) goto aus;
    {
        uint32_t got = 0;
        int br = brotli_entpacken(p, csize, raw, rawtot, &got);
        if (br != 0 || got != rawtot) goto aus;
    }
    uint32_t glen = 0, llen = 0; int nglyph = 0, fmt = 0;
    if (ig >= 0 && T[ig].transformed) {
        if (glyf_bauen(raw + T[ig].off, T[ig].tlen, T[ig].orig, &glyf, &glen, &loca, &llen, &xmin, &nglyph, &fmt)) goto aus;
    }
    uint32_t hlen = 0;
    if (ih >= 0 && T[ih].transformed) {
        if (ihhea < 0 || imaxp < 0 || !xmin || T[ihhea].tlen < 36 || T[imaxp].tlen < 6) goto aus;
        const uint8_t* hh = raw + T[ihhea].off;
        int nhm = (int)r16(hh + 34);
        int ngl = (int)r16(raw + T[imaxp].off + 4);
        const uint8_t* ht = raw + T[ih].off; uint32_t hn = T[ih].tlen;
        if (hn < 1 || nhm > ngl || nhm < 1 || ngl != nglyph) goto aus;
        int fl = ht[0];
        uint32_t need = 1 + 2u * nhm + ((fl & 1) ? 0 : 2u * nhm) + ((fl & 2) ? 0 : 2u * (ngl - nhm));
        if (hn < need) goto aus;
        hlen = 4u * nhm + 2u * (ngl - nhm);
        hmtx = (uint8_t*)kmalloc(hlen + 4);
        if (!hmtx) goto aus;
        const uint8_t* adv = ht + 1;
        const uint8_t* ls = adv + 2 * nhm;
        const uint8_t* rs = ls + ((fl & 1) ? 0 : 2 * nhm);
        for (int i = 0; i < ngl; i++) {
            if (i < nhm) {
                memcpy(hmtx + 4 * i, adv + 2 * i, 2);
                if (fl & 1) w16(hmtx + 4 * i + 2, (unsigned)(uint16_t)xmin[i]); else memcpy(hmtx + 4 * i + 2, ls + 2 * i, 2);
            } else {
                uint8_t* d = hmtx + 4 * nhm + 2 * (i - nhm);
                if (fl & 2) w16(d, (unsigned)(uint16_t)xmin[i]); else memcpy(d, rs + 2 * (i - nhm), 2);
            }
        }
    }
    /* Zieltabellen in Tag-Reihenfolge */
    {
        unsigned ord[64];
        for (unsigned i = 0; i < nt; i++) ord[i] = i;
        for (unsigned i = 1; i < nt; i++) { unsigned v = ord[i]; int j = (int)i - 1; while (j >= 0 && memcmp(T[ord[j]].tag, T[v].tag, 4) > 0) { ord[j + 1] = ord[j]; j--; } ord[j + 1] = v; }
        uint32_t tot = 12 + 16 * nt;
        for (unsigned i = 0; i < nt; i++) {
            struct tab* t = &T[i];
            const uint8_t* src; uint32_t len;
            if ((int)i == ig && glyf) { src = glyf; len = glen; }
            else if ((int)i == il && loca) { src = loca; len = llen; }
            else if ((int)i == ih && hmtx) { src = hmtx; len = hlen; }
            else { src = raw + t->off; len = t->tlen; }
            t->buf = (uint8_t*)src; t->olen = len;
        }
        for (unsigned k = 0; k < nt; k++) { T[ord[k]].ooff = tot; tot += (T[ord[k]].olen + 3) & ~3u; if (tot > 40u * 1024u * 1024u) goto aus; }
        res = (uint8_t*)kmalloc(tot + 4);
        if (!res) goto aus;
        memset(res, 0, tot + 4);
        w32(res, flavor); w16(res + 4, nt);
        unsigned sr = 1, es = 0; while (sr * 2 <= nt) { sr *= 2; es++; }
        w16(res + 6, sr * 16); w16(res + 8, es); w16(res + 10, nt * 16 - sr * 16);
        for (unsigned k = 0; k < nt; k++) {
            struct tab* t = &T[ord[k]];
            uint8_t* d = res + 12 + 16 * k;
            memcpy(d, t->tag, 4);
            memcpy(res + t->ooff, t->buf, t->olen);
            if ((int)ord[k] == ihead && t->olen >= 54 && glyf) w16(res + t->ooff + 50, (unsigned)fmt);       /* indexToLocFormat */
            w32(d + 4, summe(res + t->ooff, t->olen));
            w32(d + 8, t->ooff); w32(d + 12, t->olen);
        }
        *out_n = tot;
    }
aus:
    if (raw) kfree(raw);
    if (glyf) kfree(glyf);
    if (loca) kfree(loca);
    if (hmtx) kfree(hmtx);
    if (xmin) kfree(xmin);
    kfree(T);
    return res;
}
