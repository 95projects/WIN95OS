/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#pragma GCC optimize("O2")
/*
 * Webschriften: sfnt/WOFF1-Leser, Umrisse -> Alpha-Maske (Flaechenabdeckung), Maskenpuffer. Siehe wfont.h.
 *
 * Rasterung: die Umrisse (Quadratkurven werden in Strecken zerlegt) werden mit dem "Vorzeichenflaeche"-Verfahren
 * in ein Feld aus Abdeckungsanteilen (16.16) geschrieben und zeilenweise aufsummiert. Das ist je Pixel exakte
 * Flaechenabdeckung fuer sich nicht ueberlappende Umrisse (bei Ueberlappung wird gedeckelt). Alles in Festkomma.
 */
#include "wfont.h"
#include "cff.h"
#include "../userlib/bilddec.h"
#include "heap.h"
#include "string.h"
#include "inflate.h"
#include "woff2.h"

struct kpaar { uint32_t key; int16_t v; uint16_t stempel; };     /* key = (links << 16) | rechts, 0 = frei */
struct wfont {
    uint8_t* d; uint32_t n;
    uint32_t glyf, glyf_n, loca, loca_n, hmtx, hmtx_n;
    int upem, locfmt, nglyph, nhm;
    int fett, kursiv;
    int asc, desc, gap;      /* Zeilenmasse in Schrifteinheiten (hhea bzw. OS/2 bei USE_TYPO_METRICS), desc positiv */
    struct kpaar* kt; int kcap, kn;      /* Kerning: Hashtabelle (Glyphenpaar -> Schrifteinheiten) */
    uint16_t g256[256];      /* Glyphe je Zeichen 0..255 (0 = fehlt) */
    uint16_t adv256[256];    /* Vorschub in Schrifteinheiten */
    uint32_t cmap, cmapl;    /* Nov 2026: cmap fuer Zeichen ab U+0100 */
    struct cff* cff;         /* OpenType mit CFF-Umrissen (statt glyf/loca) */
    int naxes; struct { uint32_t tag; int32_t mn, df, mx; } ax[4]; int16_t crd[4];   /* variable Schrift: Achsen, gewaehlte Koordinaten (F2Dot14) */
    uint32_t gvar, gvarl, hvar, hvarl, avar, avarl;
    uint32_t cblc, cblcl, cbdt, cbdtl;   /* Farb-Bitmap-Schrift (Noto Color Emoji): PNG-Bilder statt Umrisse */
    uint64_t* gz;            /* Zwischenspeicher Zeichen -> Glyphe (GZ_N Eintraege): (cp + 1) | gid << 32, 0 = frei */
};
#define GZ_N 2048

struct wfam {
    char name[48];
    struct wfont* f[4];      /* Schnitt = fett | kursiv << 1 */
};

static void var_init(struct wfont* f, const uint8_t* d, uint32_t n);
static void var_setzen(struct wfont* f, int fett);
static int32_t hvar_adv(const struct wfont* f, int g);
static struct wfam g_fam[WF_FAMILIEN];
static volatile int g_nfam;
static uint32_t g_bytes;

static uint32_t g_bytes_sys;
uint32_t wf_bytes(void) { return g_bytes - g_bytes_sys; }      /* nur Webschriften */
void wf_systemschriften_fertig(void) { g_bytes_sys = g_bytes; }

static inline unsigned be16(const uint8_t* p) { return ((unsigned)p[0] << 8) | p[1]; }
static inline int      bi16(const uint8_t* p) { return (int16_t)be16(p); }
static inline uint32_t be32(const uint8_t* p) { return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]; }

static inline int32_t mulf(int32_t a, int32_t b) { return (int32_t)(((int64_t)a * b) >> 16); }

/* ─── WOFF1 -> sfnt ─── */
static uint8_t* woff_entpacken(uint8_t* w, uint32_t n, uint32_t* out_n) {
    if (n < 44 || be32(w) != 0x774F4646u) return 0;
    uint32_t flavor = be32(w + 4), total = be32(w + 16);
    unsigned nt = be16(w + 12);
    if (nt == 0 || nt > 64 || total > 16u * 1024u * 1024u || 44 + nt * 20u > n) return 0;
    uint32_t cap = 12 + nt * 16u;
    for (unsigned i = 0; i < nt; i++) { uint32_t ol = be32(w + 44 + i * 20 + 12); if (ol > 16u * 1024u * 1024u) return 0; cap += (ol + 3) & ~3u; if (cap > 24u * 1024u * 1024u) return 0; }
    uint8_t* o = (uint8_t*)kmalloc(cap + 4);
    if (!o) return 0;
    memset(o, 0, cap + 4);
    o[0] = (uint8_t)(flavor >> 24); o[1] = (uint8_t)(flavor >> 16); o[2] = (uint8_t)(flavor >> 8); o[3] = (uint8_t)flavor;
    o[4] = (uint8_t)(nt >> 8); o[5] = (uint8_t)nt;
    uint32_t pos = 12 + nt * 16u;
    for (unsigned i = 0; i < nt; i++) {
        const uint8_t* e = w + 44 + i * 20;
        uint32_t off = be32(e + 4), cl = be32(e + 8), ol = be32(e + 12);
        if (off > n || cl > n - off) { kfree(o); return 0; }
        uint8_t* de = o + 12 + i * 16;
        memcpy(de, e, 4); memcpy(de + 4, e + 16, 4);
        de[8] = (uint8_t)(pos >> 24); de[9] = (uint8_t)(pos >> 16); de[10] = (uint8_t)(pos >> 8); de[11] = (uint8_t)pos;
        de[12] = (uint8_t)(ol >> 24); de[13] = (uint8_t)(ol >> 16); de[14] = (uint8_t)(ol >> 8); de[15] = (uint8_t)ol;
        if (cl == ol) memcpy(o + pos, w + off, ol);
        else if (cl > ol) { kfree(o); return 0; }
        else {
            uint32_t got = 0;
            int r = inflate_entpacken(w + off, cl, o + pos, ol, &got, 1);
            if (r != 0 || got != ol) { kfree(o); return 0; }
        }
        pos += (ol + 3) & ~3u;
    }
    *out_n = pos;
    return o;
}

/* ─── sfnt lesen ─── */
static int tabelle(const uint8_t* d, uint32_t n, const char* tag, uint32_t* off, uint32_t* len) {
    unsigned nt = be16(d + 4);
    if (12 + nt * 16u > n) return 0;
    for (unsigned i = 0; i < nt; i++) {
        const uint8_t* e = d + 12 + i * 16;
        if (e[0] == (uint8_t)tag[0] && e[1] == (uint8_t)tag[1] && e[2] == (uint8_t)tag[2] && e[3] == (uint8_t)tag[3]) {
            uint32_t o = be32(e + 8), l = be32(e + 12);
            if (o > n || l > n - o) return 0;
            *off = o; *len = l; return 1;
        }
    }
    return 0;
}

static int cmap_suchen(const uint8_t* d, uint32_t cm, uint32_t cml, uint32_t c) {
    /* Teiltabelle waehlen: (3,10) Format 12 > (3,1)/(0,*) Format 4 > Format 0/6 */
    if (cml < 4) return 0;
    unsigned nt = be16(d + cm + 2);
    uint32_t best = 0; int bestp = -1;
    for (unsigned i = 0; i < nt && 4 + (i + 1) * 8 <= cml; i++) {
        const uint8_t* r = d + cm + 4 + i * 8;
        unsigned pl = be16(r), en = be16(r + 2); uint32_t o = be32(r + 4);
        if (o + 4 > cml) continue;
        unsigned fm = be16(d + cm + o);
        int p = -1;
        if (pl == 3 && en == 10 && fm == 12) p = 5;
        else if (pl == 3 && en == 1 && fm == 4) p = 4;
        else if (pl == 0 && (fm == 4 || fm == 12)) p = 3;
        else if (pl == 3 && en == 0 && fm == 4) p = 2;
        else if (fm == 0 || fm == 6) p = 1;
        if (p > bestp) { bestp = p; best = o; }
    }
    if (bestp < 0) return 0;
    const uint8_t* t = d + cm + best; uint32_t tl = cml - best;
    unsigned fm = be16(t);
    if (fm == 0) { if (tl < 262 || c > 255) return 0; return t[6 + c]; }
    if (fm == 6) { if (tl < 10) return 0; unsigned first = be16(t + 6), cnt = be16(t + 8); if (c < first || c >= first + cnt || 10 + (c - first) * 2 + 2 > tl) return 0; return (int)be16(t + 10 + (c - first) * 2); }
    if (fm == 12) {
        if (tl < 16) return 0;
        uint32_t ng = be32(t + 12);
        for (uint32_t i = 0; i < ng && 16 + (i + 1) * 12 <= tl; i++) {
            const uint8_t* g = t + 16 + i * 12;
            uint32_t s = be32(g), e = be32(g + 4);
            if (c >= s && c <= e) return (int)(be32(g + 8) + (c - s));
        }
        return 0;
    }
    if (fm == 4) {
        if (tl < 16) return 0;
        unsigned sc = be16(t + 6) / 2;
        if (16u + sc * 8u > tl) return 0;
        const uint8_t* endc = t + 14; const uint8_t* startc = t + 16 + sc * 2; const uint8_t* delta = t + 16 + sc * 4; const uint8_t* ro = t + 16 + sc * 6;
        for (unsigned i = 0; i < sc; i++) {
            if (c > be16(endc + i * 2)) continue;
            unsigned s = be16(startc + i * 2);
            if (c < s) return 0;
            unsigned r = be16(ro + i * 2); int dl = bi16(delta + i * 2);
            if (r == 0) return (int)((c + (unsigned)dl) & 0xFFFF);
            uint32_t po = (uint32_t)(ro + i * 2 - t) + r + (c - s) * 2;
            if (po + 2 > tl) return 0;
            unsigned g = be16(t + po);
            return g ? (int)((g + (unsigned)dl) & 0xFFFF) : 0;
        }
    }
    return 0;
}


/* ─── Kerning: GPOS-Merkmal "kern" (PairPos Format 1 und 2, auch ueber Extension) oder alte "kern"-Tabelle (Format 0) ─── */
static int kt_einfuegen(struct wfont* f, uint32_t key, int v, uint16_t stempel);
static int kt_wachsen(struct wfont* f) {
    int nc = f->kcap ? f->kcap * 2 : 1024; if (nc > 131072) return 0;
    struct kpaar* nt = (struct kpaar*)kmalloc(sizeof(struct kpaar) * (size_t)nc); if (!nt) return 0;
    memset(nt, 0, sizeof(struct kpaar) * (size_t)nc);
    struct kpaar* alt = f->kt; int ac = f->kcap; f->kt = nt; f->kcap = nc; f->kn = 0;
    for (int i = 0; i < ac; i++) if (alt[i].key) kt_einfuegen(f, alt[i].key, alt[i].v, alt[i].stempel);
    if (alt) kfree(alt);
    return 1;
}
static struct kpaar* kt_suchen(const struct wfont* f, uint32_t key) {
    if (!f->kcap) return 0;
    uint32_t h = (key * 2654435761u) >> 7; int m = f->kcap - 1;
    for (int i = 0; i < f->kcap; i++) { struct kpaar* e = &f->kt[(h + (uint32_t)i) & (uint32_t)m]; if (e->key == key) return e; if (!e->key) return 0; }
    return 0;
}
/* stempel: Nummer der Nachschlagetabelle; innerhalb einer gewinnt der erste Treffer, verschiedene summieren sich */
static int kt_einfuegen(struct wfont* f, uint32_t key, int v, uint16_t stempel) {
    if (v == 0) return 1;
    if (f->kn * 2 >= f->kcap && !kt_wachsen(f)) return 0;
    uint32_t h = (key * 2654435761u) >> 7; int m = f->kcap - 1;
    for (int i = 0; i < f->kcap; i++) {
        struct kpaar* e = &f->kt[(h + (uint32_t)i) & (uint32_t)m];
        if (e->key == key) { if (e->stempel == stempel) return 1; int s = e->v + v; if (s > 32767) s = 32767; if (s < -32768) s = -32768; e->v = (int16_t)s; e->stempel = stempel; return 1; }
        if (!e->key) { e->key = key; e->v = (int16_t)v; e->stempel = stempel; f->kn++; return 1; }
    }
    return 0;
}
static int wert_groesse(unsigned vf) { int n = 0; for (int b = 0; b < 8; b++) if (vf & (1u << b)) n++; return n * 2; }
static int wert_xadv(const uint8_t* p, unsigned vf) {       /* XAdvance (0x0004) des Wertes */
    if (!(vf & 4)) return 0;
    int idx = 0; if (vf & 1) idx++; if (vf & 2) idx++;
    return bi16(p + idx * 2);
}
/* Abdeckung: Index von g oder -1 */
static int cov_index(const uint8_t* d, uint32_t n, uint32_t o, int g) {
    if (o + 4 > n) return -1;
    unsigned fmt = be16(d + o), cnt = be16(d + o + 2);
    if (fmt == 1) {
        if (o + 4 + cnt * 2u > n) return -1;
        int lo = 0, hi = (int)cnt - 1;
        while (lo <= hi) { int mid = (lo + hi) / 2; int v = (int)be16(d + o + 4 + mid * 2); if (v == g) return mid; if (v < g) lo = mid + 1; else hi = mid - 1; }
        return -1;
    }
    if (fmt == 2) {
        if (o + 4 + cnt * 6u > n) return -1;
        for (unsigned i = 0; i < cnt; i++) { const uint8_t* r = d + o + 4 + i * 6; int s = (int)be16(r), e = (int)be16(r + 2); if (g >= s && g <= e) return (int)be16(r + 4) + (g - s); }
    }
    return -1;
}
static int klasse_von(const uint8_t* d, uint32_t n, uint32_t o, int g) {
    if (o + 4 > n) return 0;
    unsigned fmt = be16(d + o);
    if (fmt == 1) { int s = (int)be16(d + o + 2); unsigned cnt = be16(d + o + 4); if (g >= s && g < s + (int)cnt && o + 6 + (g - s) * 2u + 2 <= n) return (int)be16(d + o + 6 + (g - s) * 2); return 0; }
    if (fmt == 2) { unsigned cnt = be16(d + o + 2); if (o + 4 + cnt * 6u > n) return 0; for (unsigned i = 0; i < cnt; i++) { const uint8_t* r = d + o + 4 + i * 6; if (g >= (int)be16(r) && g <= (int)be16(r + 2)) return (int)be16(r + 4); } }
    return 0;
}
static void paarpos_lesen(struct wfont* f, const uint8_t* d, uint32_t n, uint32_t o, uint16_t stempel, const uint16_t* gl, const uint8_t* gz, int ng) {
    if (o + 10 > n) return;
    unsigned fmt = be16(d + o), vf1 = be16(d + o + 4), vf2 = be16(d + o + 6);
    uint32_t cov = o + be16(d + o + 2);
    int s1 = wert_groesse(vf1), s2 = wert_groesse(vf2);
    if (fmt == 1) {
        unsigned np = be16(d + o + 8);
        for (int a = 0; a < ng; a++) {
            int ci = cov_index(d, n, cov, gl[a]); if (ci < 0 || (unsigned)ci >= np) continue;
            uint32_t ps = o + be16(d + o + 10 + ci * 2); if (ps + 2 > n) continue;
            unsigned cnt = be16(d + ps); uint32_t rec = ps + 2; int rs = 2 + s1 + s2;
            if (rec + (uint32_t)cnt * rs > n) continue;
            for (unsigned i = 0; i < cnt; i++) {
                const uint8_t* r = d + rec + i * rs; int g2 = (int)be16(r);
                for (int b = 0; b < ng; b++) if (gl[b] == g2) { kt_einfuegen(f, ((uint32_t)gl[a] << 16) | (uint32_t)g2, wert_xadv(r + 2, vf1), stempel); break; }
            }
        }
    } else if (fmt == 2) {
        if (o + 16 > n) return;
        uint32_t cd1 = o + be16(d + o + 8), cd2 = o + be16(d + o + 10); unsigned c1n = be16(d + o + 12), c2n = be16(d + o + 14);
        int rs = s1 + s2; uint32_t base = o + 16;
        if (rs == 0 || base + (uint32_t)c1n * c2n * rs > n) return;
        for (int a = 0; a < ng; a++) {
            if (cov_index(d, n, cov, gl[a]) < 0) continue;
            unsigned k1 = (unsigned)klasse_von(d, n, cd1, gl[a]); if (k1 >= c1n) continue;
            for (int b = 0; b < ng; b++) {
                unsigned k2 = (unsigned)klasse_von(d, n, cd2, gl[b]); if (k2 >= c2n) continue;
                int v = wert_xadv(d + base + ((uint32_t)k1 * c2n + k2) * rs, vf1);
                if (v) kt_einfuegen(f, ((uint32_t)gl[a] << 16) | (uint32_t)gl[b], v, stempel);
            }
        }
    }
}
static int kerning_gpos(struct wfont* f, const uint8_t* d, uint32_t n, uint32_t gpos, uint32_t gposl) {
    if (gposl < 10 || gpos + gposl > n) return 0;
    const uint8_t* g = d + gpos; uint32_t gl_ = gposl;
    uint32_t fl = be16(g + 6), ll = be16(g + 8);
    if (fl + 2 > gl_ || ll + 2 > gl_) return 0;
    /* eindeutige Glyphen der Zeichen 0..255 */
    uint16_t gl[256]; uint8_t gz[256]; int ng = 0;
    for (int c = 1; c < 256; c++) { int gid = f->g256[c]; if (!gid) continue; int dup = 0; for (int i = 0; i < ng; i++) if (gl[i] == gid) { dup = 1; break; } if (!dup) { gl[ng] = (uint16_t)gid; gz[ng] = (uint8_t)c; ng++; } }
    unsigned nf = be16(g + fl); unsigned nl = be16(g + ll);
    if (fl + 2 + nf * 6u > gl_) return 0;
    uint8_t benutzt[64]; memset(benutzt, 0, sizeof benutzt);       /* Nachschlagetabellen (bis 512) */
    int treffer = 0;
    for (unsigned i = 0; i < nf; i++) {
        const uint8_t* r = g + fl + 2 + i * 6;
        if (!(r[0] == 'k' && r[1] == 'e' && r[2] == 'r' && r[3] == 'n')) continue;
        uint32_t fo = fl + be16(r + 4); if (fo + 4 > gl_) continue;
        unsigned nli = be16(g + fo + 2); if (fo + 4 + nli * 2u > gl_) continue;
        for (unsigned k = 0; k < nli; k++) { unsigned li = be16(g + fo + 4 + k * 2); if (li < 512 && li < nl) benutzt[li >> 3] |= (uint8_t)(1u << (li & 7)); }
    }
    for (unsigned li = 0; li < nl && li < 512; li++) {
        if (!(benutzt[li >> 3] & (1u << (li & 7)))) continue;
        uint32_t lo = ll + be16(g + ll + 2 + li * 2); if (lo + 6 > gl_) continue;
        unsigned typ = be16(g + lo), nst = be16(g + lo + 4); if (lo + 6 + nst * 2u > gl_) continue;
        for (unsigned s = 0; s < nst; s++) {
            uint32_t so = lo + be16(g + lo + 6 + s * 2);
            if (typ == 9) { if (so + 8 > gl_ || be16(g + so) != 1 || be16(g + so + 2) != 2) continue; so = so + be32(g + so + 4); }
            else if (typ != 2) continue;
            paarpos_lesen(f, g, gl_, so, (uint16_t)(li + 1), gl, gz, ng);
            treffer = 1;
        }
    }
    return treffer;
}
static void kerning_alt(struct wfont* f, const uint8_t* d, uint32_t n, uint32_t kt, uint32_t ktl) {
    if (ktl < 4 || kt + ktl > n) return;
    unsigned nt = be16(d + kt + 2); uint32_t p = kt + 4;
    for (unsigned t = 0; t < nt && p + 14 <= kt + ktl; t++) {
        unsigned len = be16(d + p + 2), cov = be16(d + p + 4);
        if ((cov >> 8) == 0 && (cov & 1) && !(cov & 4) && p + 14 <= n) {
            unsigned np = be16(d + p + 6);
            if (p + 14 + np * 6u <= kt + ktl + 0u) {
                for (unsigned i = 0; i < np; i++) { const uint8_t* r = d + p + 14 + i * 6; int a = (int)be16(r), b = (int)be16(r + 2); int ia = 0, ib = 0;
                    for (int c = 1; c < 256 && !(ia && ib); c++) { if (f->g256[c] == a) ia = 1; if (f->g256[c] == b) ib = 1; }
                    if (ia && ib) kt_einfuegen(f, ((uint32_t)a << 16) | (uint32_t)b, bi16(r + 4), 1); }
            }
        }
        if (len < 6) break; p += len;
    }
}

static struct wfont* font_bauen(uint8_t* d, uint32_t n) {
    if (n < 12) return 0;
    uint32_t ver = be32(d);
    int otto = (ver == 0x4F54544Fu);                              /* "OTTO": CFF-Umrisse */
    if (ver != 0x00010000u && ver != 0x74727565u && !otto) return 0;      /* "ttcf" nicht */
    uint32_t head, headl, maxp, maxpl, hhea, hheal, hmtx, hmtxl, loca = 0, local = 0, glyf = 0, glyfl = 0, cmap, cmapl, cffo = 0, cffl = 0, cbdto = 0, cbdtl = 0, cblco = 0, cblcl = 0;
    int farb = 0;
    if (!tabelle(d, n, "head", &head, &headl) || headl < 54 || !tabelle(d, n, "maxp", &maxp, &maxpl) || maxpl < 6 ||
        !tabelle(d, n, "hhea", &hhea, &hheal) || hheal < 36 || !tabelle(d, n, "hmtx", &hmtx, &hmtxl) ||
        !tabelle(d, n, "cmap", &cmap, &cmapl)) return 0;
    if (otto) { if (!tabelle(d, n, "CFF ", &cffo, &cffl)) return 0; }
    else if (!tabelle(d, n, "loca", &loca, &local) || !tabelle(d, n, "glyf", &glyf, &glyfl)) {
        if (!tabelle(d, n, "CBDT", &cbdto, &cbdtl) || !tabelle(d, n, "CBLC", &cblco, &cblcl)) return 0;
        farb = 1; loca = glyf = local = glyfl = 0;
    }
    struct wfont* f = (struct wfont*)kmalloc(sizeof *f);
    if (!f) return 0;
    memset(f, 0, sizeof *f);
    f->cbdt = cbdto; f->cbdtl = cbdtl; f->cblc = cblco; f->cblcl = cblcl;
    if (otto) {
        f->cff = (struct cff*)kmalloc(sizeof(struct cff));
        if (!f->cff || !cff_init(f->cff, d + cffo, cffl)) { if (f->cff) kfree(f->cff); kfree(f); return 0; }
    }
    f->d = d; f->n = n;
    f->upem = (int)be16(d + head + 18);
    f->locfmt = bi16(d + head + 50);
    f->nglyph = (int)be16(d + maxp + 4);
    f->nhm = (int)be16(d + hhea + 34);
    f->asc = bi16(d + hhea + 4); f->desc = -bi16(d + hhea + 6); f->gap = bi16(d + hhea + 8);
    {   /* wie Chromium/Skia: OS/2-Typo-Werte, wenn USE_TYPO_METRICS gesetzt ist oder hhea leer ist; sonst hhea */
        uint32_t os2, os2l;
        if (tabelle(d, n, "OS/2", &os2, &os2l) && os2l >= 78) {
            int ta = bi16(d + os2 + 68), td = -bi16(d + os2 + 70), tg = bi16(d + os2 + 72);
            int wa = (int)be16(d + os2 + 74), wd = (int)be16(d + os2 + 76);
            if ((be16(d + os2 + 62) & 0x80) || (f->asc == 0 && f->desc == 0)) { if (ta || td) { f->asc = ta; f->desc = td; f->gap = tg; } }
            if (f->asc == 0 && f->desc == 0) { f->asc = wa; f->desc = wd; f->gap = 0; }
        }
    }
    if (f->gap < 0) f->gap = 0;
    var_init(f, d, n);
    f->glyf = glyf; f->glyf_n = glyfl; f->loca = loca; f->loca_n = local; f->hmtx = hmtx; f->hmtx_n = hmtxl;
    if (f->upem < 16 || f->upem > 16384 || f->nglyph < 1 || f->nhm < 1 || (!otto && !farb && f->locfmt != 0 && f->locfmt != 1)) { if (f->cff) kfree(f->cff); kfree(f); return 0; }
    if (otto) { if (f->nglyph > f->cff->ncs) f->nglyph = f->cff->ncs; }
    else if (!farb && (uint32_t)(f->locfmt ? 4 : 2) * (uint32_t)(f->nglyph + 1) > local) { kfree(f); return 0; }
    if ((uint32_t)f->nhm * 4u > hmtxl) f->nhm = (int)(hmtxl / 4);
    if (f->nhm < 1) { kfree(f); return 0; }
    int any = 0;
    for (unsigned c = 0; c < 256; c++) {
        int g = cmap_suchen(d, cmap, cmapl, c);
        if (c == 0xA0 && g == 0) g = cmap_suchen(d, cmap, cmapl, 32);
        if (g < 0 || g >= f->nglyph) g = 0;
        f->g256[c] = (uint16_t)g;
        int hi = g < f->nhm ? g : f->nhm - 1;
        f->adv256[c] = (uint16_t)be16(d + hmtx + (uint32_t)hi * 4);
        if (g && c > 32) any = 1;
    }
    f->cmap = cmap; f->cmapl = cmapl;
    if (!any) {   /* Schriften ohne lateinische Zeichen (z. B. nur CJK oder Symbole): gilt, wenn die cmap irgendetwas liefert */
        static const uint32_t probe[] = { 0x4E00, 0x3042, 0xAC00, 0x0627, 0x05D0, 0x0410, 0x0391, 0x2190, 0xE000, 0xF000, 0x1F600 };
        for (unsigned k = 0; k < sizeof probe / sizeof probe[0] && !any; k++) { int g = cmap_suchen(d, cmap, cmapl, probe[k]); if (g > 0 && g < f->nglyph) any = 1; }
    }
    if (!any) { kfree(f); return 0; }
    {
        uint32_t gp, gpl, kn_, knl;
        int ok = 0;
        if (tabelle(d, n, "GPOS", &gp, &gpl)) ok = kerning_gpos(f, d, n, gp, gpl);
        if (!ok && f->kn == 0 && tabelle(d, n, "kern", &kn_, &knl)) kerning_alt(f, d, n, kn_, knl);
    }
    return f;
}

/* ─── Registrierung ─── */
static void klein_kopie(char* o, int cap, const char* s, int len) {
    int n = 0;
    while (len > 0 && (*s == ' ' || *s == '"' || *s == '\'')) { s++; len--; }
    while (len > 0 && (s[len - 1] == ' ' || s[len - 1] == '"' || s[len - 1] == '\'')) len--;
    for (int i = 0; i < len && n < cap - 1; i++) { char c = s[i]; if (c >= 'A' && c <= 'Z') c = (char)(c + 32); o[n++] = c; }
    o[n] = 0;
}

int wf_familie_suchen(const char* name, int len) {
    char k[48]; klein_kopie(k, sizeof k, name, len);
    if (!k[0]) return 0;
    int n = g_nfam;
    for (int i = 0; i < n; i++) if (g_fam[i].f[0] || g_fam[i].f[1]) { if (!strcmp(g_fam[i].name, k)) return WF_ID_BASIS + i; }
    return 0;
}

const char* wf_familie_name(int id) { int i = id - WF_ID_BASIS; return (i >= 0 && i < g_nfam) ? g_fam[i].name : 0; }

int wf_hat_schnitt(const char* name, int len, int stil) {
    int id = wf_familie_suchen(name, len);
    return id && g_fam[id - WF_ID_BASIS].f[stil & 3] != 0;
}

int wf_registrieren(const char* name, int len, int stil, uint8_t* data, uint32_t n) {
    if (!data) return 0;
    if (n >= 4 && be32(data) == 0x774F4646u) {
        uint32_t sn = 0; uint8_t* s = woff_entpacken(data, n, &sn);
        kfree(data);
        if (!s) return 0;
        data = s; n = sn;
    } else if (n >= 4 && be32(data) == 0x774F4632u) {
        uint32_t sn = 0; uint8_t* s = woff2_entpacken(data, n, &sn);
        kfree(data);
        if (!s) return 0;
        data = s; n = sn;
    }
    struct wfont* f = font_bauen(data, n);
    if (!f) { kfree(data); return 0; }
    f->fett = stil & 1; f->kursiv = (stil >> 1) & 1;
    if (f->naxes) {      /* variable Schrift: Achsenwerte fuer diesen Schnitt, Vorschuebe 0..255 neu */
        var_setzen(f, f->fett);
        for (unsigned c = 0; c < 256; c++) {
            int g = f->g256[c]; int hi = g < f->nhm ? g : f->nhm - 1;
            int a = (int)be16(f->d + f->hmtx + (uint32_t)hi * 4) + (int)((hvar_adv(f, g) + 32768) >> 16);
            f->adv256[c] = (uint16_t)(a < 0 ? 0 : a);
        }
    }
    char k[48]; klein_kopie(k, sizeof k, name, len);
    if (!k[0]) { kfree(data); if (f->kt) kfree(f->kt); kfree(f); return 0; }
    int fi = -1;
    for (int i = 0; i < g_nfam; i++) if (!strcmp(g_fam[i].name, k)) { fi = i; break; }
    if (fi < 0) {
        if (g_nfam >= WF_FAMILIEN) { kfree(data); if (f->kt) kfree(f->kt); kfree(f); return 0; }
        fi = g_nfam;
        memcpy(g_fam[fi].name, k, strlen(k) + 1);
    }
    if (g_fam[fi].f[stil & 3]) { kfree(data); if (f->kt) kfree(f->kt); kfree(f); return 1; }       /* gibt es schon */
    g_fam[fi].f[stil & 3] = f;
    g_bytes += n;
    if (fi == g_nfam) g_nfam = fi + 1;        /* erst veroeffentlichen, wenn alles gesetzt ist */
    return 1;
}

static struct wfont* wahl(int id, int stil) {
    int i = id - WF_ID_BASIS;
    if (i < 0 || i >= g_nfam) return 0;
    struct wfam* fa = &g_fam[i];
    stil &= 3;
    struct wfont* f = fa->f[stil];
    if (f) return f;
    if ((f = fa->f[stil & 1])) return f;         /* kein Kursivschnitt: aufrecht gleichen Gewichts (Schraegstellung baut der Aufrufer) */
    if ((f = fa->f[stil & 2])) return f;
    if ((f = fa->f[0])) return f;
    for (int k = 1; k < 4; k++) if (fa->f[k]) return fa->f[k];
    return 0;
}

/* Glyphe fuer ein beliebiges Zeichen; 0 = fehlt. Ab U+0100 ueber die cmap, gemerkt in einer kleinen Hashtabelle (64-Bit-Eintraege,
 * ein Schreibvorgang -- Layout im Hintergrund und Zeichnen im Vordergrund duerfen gleichzeitig nachschlagen). */
static int glyph_von(struct wfont* f, uint32_t c) {
    if (c < 256) return f->g256[c];
    if (c > 0x10FFFF) return 0;
    if (!f->gz) {
        uint64_t* z = (uint64_t*)kmalloc(sizeof(uint64_t) * GZ_N);
        if (!z) { int g = cmap_suchen(f->d, f->cmap, f->cmapl, c); return g > 0 && g < f->nglyph ? g : 0; }
        memset(z, 0, sizeof(uint64_t) * GZ_N);
        f->gz = z;
    }
    uint32_t h = (c * 2654435761u) >> 21;          /* 11 Bit */
    for (int k = 0; k < 8; k++) {
        uint64_t e = f->gz[(h + (uint32_t)k) & (GZ_N - 1)];
        if (!e) break;
        if ((uint32_t)e == c + 1) return (int)(e >> 32);
    }
    int g = cmap_suchen(f->d, f->cmap, f->cmapl, c);
    if (g < 0 || g >= f->nglyph) g = 0;
    for (int k = 0; k < 8; k++) {
        uint64_t* p = &f->gz[(h + (uint32_t)k) & (GZ_N - 1)];
        if (!*p) { *p = (uint64_t)(c + 1) | ((uint64_t)(uint32_t)g << 32); return g; }
    }
    f->gz[h & (GZ_N - 1)] = (uint64_t)(c + 1) | ((uint64_t)(uint32_t)g << 32);   /* voll: ersten Platz ueberschreiben */
    return g;
}
static int adv_von(const struct wfont* f, int g) { int hi = g < f->nhm ? g : f->nhm - 1; int a = (int)be16(f->d + f->hmtx + (uint32_t)hi * 4); if (f->naxes) { a += (int)((hvar_adv(f, g) + 32768) >> 16); if (a < 0) a = 0; } return a; }

int wf_schnitt_fett(int id, int stil) { struct wfont* f = wahl(id, stil); return f && f->fett; }
int wf_schnitt_kursiv(int id, int stil) { struct wfont* f = wahl(id, stil); return f && f->kursiv; }
/* Kerning zwischen zwei Zeichen in 1/16 Pixel (meist negativ) */
int wf_kern16(int id, int stil, unsigned c1, unsigned c2, int px) {
    struct wfont* f = wahl(id, stil);
    if (!f || !f->kn) return 0;
    int g1 = glyph_von(f, c1), g2 = glyph_von(f, c2); if (!g1 || !g2) return 0;
    struct kpaar* e = kt_suchen(f, ((uint32_t)g1 << 16) | (uint32_t)g2); if (!e) return 0;
    int64_t v = (int64_t)e->v * px * 16; return (int)((v >= 0 ? v + f->upem / 2 : v - f->upem / 2) / f->upem);
}
int wf_hat_zeichen(int id, int stil, unsigned c) { struct wfont* f = wahl(id, stil); return f && glyph_von(f, c) != 0; }

int wf_adv16(int id, int stil, unsigned c, int px) {
    struct wfont* f = wahl(id, stil);
    if (!f) return 0;
    int adv;
    if (c < 256) { if (!f->g256[c]) return 0; adv = f->adv256[c]; }
    else { int g = glyph_von(f, c); if (!g) return 0; adv = adv_von(f, g); }
    return (int)(((int64_t)adv * px * 16 + f->upem / 2) / f->upem);
}


/* ─── Variable Schriften (fvar/avar/gvar/HVAR), glyf-Umrisse ─── */
static void var_init(struct wfont* f, const uint8_t* d, uint32_t n) {
    uint32_t fv, fvl, gv, gvl;
    f->naxes = 0;
    if (f->cff || !tabelle(d, n, "fvar", &fv, &fvl) || !tabelle(d, n, "gvar", &gv, &gvl) || fvl < 16 || gvl < 20) return;
    unsigned ao = be16(d + fv + 4), na = be16(d + fv + 8), as = be16(d + fv + 10);
    if (as < 20 || na < 1 || ao + na * as > fvl) return;
    if (na > 4) na = 4;
    for (unsigned i = 0; i < na; i++) {
        const uint8_t* p = d + fv + ao + i * as;
        f->ax[i].tag = be32(p); f->ax[i].mn = (int32_t)be32(p + 4); f->ax[i].df = (int32_t)be32(p + 8); f->ax[i].mx = (int32_t)be32(p + 12);
    }
    f->naxes = (int)na;
    f->gvar = gv; f->gvarl = gvl;
    if (tabelle(d, n, "HVAR", &fv, &fvl)) { f->hvar = fv; f->hvarl = fvl; }
    if (tabelle(d, n, "avar", &fv, &fvl)) { f->avar = fv; f->avarl = fvl; }
}
/* Nutzerwert (16.16) -> normalisiert F2Dot14, mit avar-Abbildung */
static int var_norm(const struct wfont* f, int ax, int32_t v) {
    int32_t mn = f->ax[ax].mn, df = f->ax[ax].df, mx = f->ax[ax].mx;
    if (v < mn) v = mn; if (v > mx) v = mx;
    int32_t nv = 0;
    if (v < df) nv = df == mn ? 0 : (int32_t)(((int64_t)(v - df) * 16384) / (df - mn));
    else if (v > df) nv = mx == df ? 0 : (int32_t)(((int64_t)(v - df) * 16384) / (mx - df));
    if (f->avar && f->avarl >= 8) {
        const uint8_t* p = f->d + f->avar + 8; uint32_t rest = f->avarl - 8;
        for (int a = 0; a < f->naxes && rest >= 2; a++) {
            unsigned pc = be16(p); if (2 + pc * 4 > rest) break;
            if (a == ax) {
                for (unsigned k = 1; k < pc; k++) {
                    int f0 = bi16(p + 2 + (k - 1) * 4), t0 = bi16(p + 4 + (k - 1) * 4), f1 = bi16(p + 2 + k * 4), t1 = bi16(p + 4 + k * 4);
                    if (nv <= f1 || k == pc - 1) { if (f1 == f0) { nv = t1; } else nv = t0 + (int32_t)(((int64_t)(nv - f0) * (t1 - t0)) / (f1 - f0)); break; }
                }
                break;
            }
            p += 2 + pc * 4; rest -= 2 + pc * 4;
        }
    }
    if (nv < -16384) nv = -16384; if (nv > 16384) nv = 16384;
    return nv;
}
/* Schnitt waehlen: wght 700 fuer fett (sonst Standard), wdth/andere Achsen Standard */
static void var_setzen(struct wfont* f, int fett) {
    for (int i = 0; i < f->naxes; i++) {
        int32_t v = f->ax[i].df;
        if (f->ax[i].tag == 0x77676874u) v = fett ? (700 << 16) : (400 << 16);      /* "wght" */
        f->crd[i] = (int16_t)var_norm(f, i, v);
    }
}
static int tuple_skalar(const struct wfont* f, const int16_t* peak, const int16_t* ist, const int16_t* ie) {
    int64_t sk = 65536;
    for (int a = 0; a < f->naxes; a++) {
        int pk = peak[a]; if (!pk) continue;
        int c = f->crd[a], st, en;
        if (ist) { st = ist[a]; en = ie[a]; } else { st = pk < 0 ? pk : 0; en = pk < 0 ? 0 : pk; }
        if (c == pk) continue;
        if (c <= st || c >= en) { if (!ist && c == 0) return 0; return 0; }
        int64_t v = c < pk ? ((int64_t)(c - st) << 16) / (pk - st) : ((int64_t)(en - c) << 16) / (en - pk);
        sk = sk * v >> 16;
    }
    return (int)sk;
}
/* gepackte Punktnummern; Rueckgabe neue Lesestelle, *np = Anzahl (0 = alle), pts[] = Nummern */
static uint32_t var_punkte(const uint8_t* p, uint32_t o, uint32_t l, int* np, uint16_t* pts, int cap) {
    if (o >= l) return l + 1;
    int cnt = p[o++]; if (cnt & 0x80) { if (o >= l) return l + 1; cnt = ((cnt & 0x7F) << 8) | p[o++]; }
    *np = cnt;
    int i = 0, last = 0;
    while (i < cnt) {
        if (o >= l) return l + 1;
        int ctl = p[o++], run = (ctl & 0x7F) + 1;
        for (int k = 0; k < run && i < cnt; k++) {
            int v;
            if (ctl & 0x80) { if (o + 2 > l) return l + 1; v = (int)be16(p + o); o += 2; } else { if (o >= l) return l + 1; v = p[o++]; }
            last += v; if (i < cap) pts[i] = (uint16_t)last; i++;
        }
    }
    return o;
}
static uint32_t var_deltas(const uint8_t* p, uint32_t o, uint32_t l, int n, int32_t* out) {
    int i = 0;
    while (i < n) {
        if (o >= l) return l + 1;
        int ctl = p[o++], run = (ctl & 0x3F) + 1;
        for (int k = 0; k < run && i < n; k++) {
            int32_t v = 0;
            if (ctl & 0x80) v = 0;
            else if (ctl & 0x40) { if (o + 2 > l) return l + 1; v = bi16(p + o); o += 2; }
            else { if (o >= l) return l + 1; v = (int8_t)p[o++]; }
            out[i++] = v;
        }
    }
    return o;
}
static void iup(const int32_t* orig, int32_t* del, const uint8_t* tch, int a, int e) {   /* Kontur a..e */
    int n = e - a + 1, nt = 0, first = -1;
    for (int i = a; i <= e; i++) if (tch[i]) { nt++; if (first < 0) first = i; }
    if (nt == 0) return;
    if (nt == 1) { for (int i = a; i <= e; i++) if (!tch[i]) del[i] = del[first]; return; }
    int p1 = first;
    for (int k = 0; k < nt; k++) {
        int p2 = p1 + 1; if (p2 > e) p2 = a;
        while (!tch[p2]) { p2++; if (p2 > e) p2 = a; }
        int lo = p1, hi = p2; if (orig[lo] > orig[hi]) { lo = p2; hi = p1; }
        for (int i = (p1 + 1 > e ? a : p1 + 1); i != p2; i = (i + 1 > e ? a : i + 1)) {
            int32_t d;
            if (orig[i] <= orig[lo]) d = del[lo]; else if (orig[i] >= orig[hi]) d = del[hi];
            else if (orig[hi] == orig[lo]) d = del[lo];
            else d = del[lo] + (int32_t)((int64_t)(del[hi] - del[lo]) * (orig[i] - orig[lo]) / (orig[hi] - orig[lo]));
            del[i] = d;
        }
        p1 = p2;
        (void)n;
    }
}
/* gvar-Verschiebungen auf die Punkte einer einfachen Glyphe (x,y: Schrifteinheiten, vor der Matrix) */
static void gvar_anwenden(const struct wfont* f, int g, int32_t* x, int32_t* y, int npts, const int* ends, int nco) {
    if (!f->gvar || npts < 1) return;
    const uint8_t* G = f->d + f->gvar; uint32_t gl = f->gvarl;
    unsigned na = be16(G + 4), nst = be16(G + 6), ngl = be16(G + 12), fl = be16(G + 14);
    if ((int)na != f->naxes || (unsigned)g >= ngl) return;
    uint32_t sto = be32(G + 8), dato = be32(G + 16), a, b;
    if (fl & 1) { if (20 + (uint32_t)(g + 2) * 4 > gl) return; a = be32(G + 20 + g * 4); b = be32(G + 24 + g * 4); }
    else { if (20 + (uint32_t)(g + 2) * 2 > gl) return; a = be16(G + 20 + g * 2) * 2u; b = be16(G + 22 + g * 2) * 2u; }
    if (b <= a || dato + b > gl) return;
    const uint8_t* p = G + dato + a; uint32_t l = b - a;
    if (l < 4) return;
    unsigned tc = be16(p), so = be16(p + 2); int shared = (tc & 0x8000) != 0; tc &= 0x0FFF;
    uint32_t th = 4;
    int N = npts + 4;
    size_t isz = sizeof(int32_t) * 7 * (size_t)N, bsz = (size_t)N + 4 * (size_t)N;
    uint8_t* mem = (uint8_t*)kmalloc(isz + bsz);
    if (!mem) return;
    int32_t *ax = (int32_t*)mem, *ay = ax + N, *tx = ay + N, *ty = tx + N, *ox = ty + N, *oy = ox + N, *dl = oy + N;   /* dl: 2 * N Werte */
    (void)dl;
    uint8_t* tch = mem + sizeof(int32_t) * 6 * (size_t)N;
    uint16_t* spts = (uint16_t*)(tch + N); uint16_t* pts = spts + N;
    int32_t* dd = (int32_t*)kmalloc(sizeof(int32_t) * 2 * (size_t)N);
    if (!dd) { kfree(mem); return; }
    for (int i = 0; i < N; i++) ax[i] = ay[i] = 0;
    for (int i = 0; i < npts; i++) { ox[i] = x[i]; oy[i] = y[i]; }
    uint32_t dpos = so; int sn = 0;
    if (shared) { uint32_t r = var_punkte(p, dpos, l, &sn, spts, N); if (r > l) goto fertig; dpos = r; }
    for (unsigned t = 0; t < tc; t++) {
        if (th + 4 > l) break;
        unsigned vs = be16(p + th), ti = be16(p + th + 2); th += 4;
        int16_t peak[4] = {0,0,0,0}, ist[4] = {0,0,0,0}, ie[4] = {0,0,0,0};
        if (ti & 0x8000) { if (th + 2u * na > l) break; for (unsigned k = 0; k < na && k < 4; k++) peak[k] = (int16_t)be16(p + th + k * 2); th += 2 * na; }
        else { unsigned si = ti & 0x0FFF; if (si >= nst || sto + (si + 1) * na * 2 > gl) { dpos += vs; continue; } for (unsigned k = 0; k < na && k < 4; k++) peak[k] = (int16_t)be16(G + sto + (si * na + k) * 2); }
        int inter = (ti & 0x4000) != 0;
        if (inter) { if (th + 4u * na > l) break; for (unsigned k = 0; k < na && k < 4; k++) { ist[k] = (int16_t)be16(p + th + k * 2); ie[k] = (int16_t)be16(p + th + na * 2 + k * 2); } th += 4 * na; }
        uint32_t pos = dpos, endp = dpos + vs; dpos = endp;
        int skl = tuple_skalar(f, peak, inter ? ist : 0, inter ? ie : 0);
        if (!skl || endp > l) continue;
        int np; const uint16_t* pp; uint32_t r;
        if (ti & 0x2000) { r = var_punkte(p, pos, endp, &np, pts, N); if (r > endp) continue; pos = r; pp = pts; }
        else { np = shared ? sn : 0; pp = spts; }
        int cnt = np ? np : N;
        if (cnt > N) continue;
        r = var_deltas(p, pos, endp, cnt, dd); if (r > endp) continue;
        r = var_deltas(p, r, endp, cnt, dd + cnt); if (r > endp) continue;
        for (int i = 0; i < N; i++) { tch[i] = 0; tx[i] = ty[i] = 0; }
        if (np == 0) { for (int i = 0; i < N; i++) { tx[i] = dd[i]; ty[i] = dd[cnt + i]; tch[i] = 1; } }
        else {
            for (int k = 0; k < np; k++) { int pi = pp[k]; if (pi < N) { tx[pi] = dd[k]; ty[pi] = dd[cnt + k]; tch[pi] = 1; } }
            int st = 0;
            for (int c = 0; c < nco; c++) { iup(ox, tx, tch, st, ends[c]); iup(oy, ty, tch, st, ends[c]); st = ends[c] + 1; }
        }
        for (int i = 0; i < npts; i++) { ax[i] += (int32_t)(((int64_t)tx[i] * skl)); ay[i] += (int32_t)(((int64_t)ty[i] * skl)); }
    }
    for (int i = 0; i < npts; i++) { x[i] += (ax[i] + 32768) >> 16; y[i] += (ay[i] + 32768) >> 16; }
fertig:
    kfree(dd); kfree(mem);
}

/* Vorschubaenderung (Schrifteinheiten, 16.16) aus HVAR; 0 ohne HVAR */
static int32_t hvar_adv(const struct wfont* f, int g) {
    if (!f->hvar || f->hvarl < 20) return 0;
    const uint8_t* H = f->d + f->hvar; uint32_t hl = f->hvarl;
    uint32_t ivs = be32(H + 4), am = be32(H + 8);
    unsigned outer = 0, inner = (unsigned)g;
    if (am && am + 4 <= hl) {
        unsigned fmt = H[am], ef = H[am + 1]; uint32_t cnt, o = am + 2;
        if (fmt == 0) { cnt = be16(H + o); o += 2; } else { cnt = be32(H + o); o += 4; }
        unsigned esz = ((ef & 0x30) >> 4) + 1, ib = (ef & 0x0F) + 1;
        unsigned gi = (unsigned)g < cnt ? (unsigned)g : cnt - 1;
        if (o + (gi + 1) * esz > hl) return 0;
        unsigned v = 0; for (unsigned k = 0; k < esz; k++) v = (v << 8) | H[o + gi * esz + k];
        outer = v >> ib; inner = v & ((1u << ib) - 1);
    }
    if (ivs + 8 > hl) return 0;
    const uint8_t* S = H + ivs; uint32_t sl = hl - ivs;
    uint32_t rlo = be32(S + 2); unsigned nd = be16(S + 6);
    if (outer >= nd || 8 + outer * 4 + 4 > sl) return 0;
    uint32_t dso = be32(S + 8 + outer * 4);
    if (dso + 6 > sl) return 0;
    unsigned ic = be16(S + dso), wdc = be16(S + dso + 2), ric = be16(S + dso + 4);
    int lang = (wdc & 0x8000) != 0; wdc &= 0x7FFF;
    if (inner >= ic) return 0;
    uint32_t rowsz = (lang ? 4u : 2u) * wdc + (lang ? 2u : 1u) * (ric - wdc);
    uint32_t ro = dso + 6 + ric * 2 + inner * rowsz;
    if (ro + rowsz > sl || rlo + 4 > sl) return 0;
    unsigned na = be16(S + rlo);
    int64_t sum = 0;
    for (unsigned k = 0; k < ric; k++) {
        unsigned reg = be16(S + dso + 6 + k * 2);
        int32_t dv;
        if (k < wdc) { if (lang) { dv = (int32_t)be32(S + ro + k * 4); } else dv = bi16(S + ro + k * 2); }
        else { uint32_t off = lang ? wdc * 4 + (k - wdc) * 2 : wdc * 2 + (k - wdc); dv = lang ? bi16(S + ro + off) : (int8_t)S[ro + off]; }
        const uint8_t* R = S + rlo + 4 + (uint32_t)reg * na * 6;
        if (rlo + 4 + ((uint32_t)reg + 1) * na * 6 > sl) continue;
        int16_t pk[4] = {0,0,0,0}, st[4] = {0,0,0,0}, en[4] = {0,0,0,0};
        for (unsigned a = 0; a < na && a < 4; a++) { st[a] = (int16_t)be16(R + a * 6); pk[a] = (int16_t)be16(R + a * 6 + 2); en[a] = (int16_t)be16(R + a * 6 + 4); }
        int sk = tuple_skalar(f, pk, st, en);
        sum += (int64_t)dv * sk;
    }
    return (int32_t)sum;
}

/* ─── Umrisse laden ─── */
#define MAXPT 2400
#define MAXCT 160
struct szene {
    int32_t x[MAXPT], y[MAXPT]; uint8_t an[MAXPT];
    int np;
    int ende[MAXCT]; int nc;
};

static int glyph_daten(const struct wfont* f, int g, const uint8_t** p, uint32_t* l) {
    if (g < 0 || g >= f->nglyph || !f->glyf_n) return 0;
    uint32_t a, b;
    const uint8_t* lo = f->d + f->loca;
    if (f->locfmt) { a = be32(lo + (uint32_t)g * 4); b = be32(lo + (uint32_t)g * 4 + 4); }
    else { a = be16(lo + (uint32_t)g * 2) * 2u; b = be16(lo + (uint32_t)g * 2 + 2) * 2u; }
    if (b <= a || b > f->glyf_n) return 0;
    *p = f->d + f->glyf + a; *l = b - a;
    return 1;
}

static int glyph_laden(const struct wfont* f, int g, struct szene* s, int tiefe, const int32_t m[4], int32_t dx, int32_t dy) {
    const uint8_t* p; uint32_t l;
    if (f->cff) {
        struct cff_out o = { s->x, s->y, s->an, s->np, MAXPT, s->ende, s->nc, MAXCT };
        int base = s->np;
        if (!cff_umriss(f->cff, g, &o)) return 0;
        for (int i = base; i < o.np; i++) { int32_t x = s->x[i], y = s->y[i]; s->x[i] = mulf(x, m[0]) + mulf(y, m[2]) + dx; s->y[i] = mulf(x, m[1]) + mulf(y, m[3]) + dy; }
        s->np = o.np; s->nc = o.nc;
        return 1;
    }
    if (!glyph_daten(f, g, &p, &l)) return 1;        /* leer (z.B. Leerzeichen) */
    if (l < 10) return 0;
    int nco = bi16(p);
    if (nco >= 0) {
        if (nco == 0) return 1;
        if (s->nc + nco > MAXCT) return 0;
        uint32_t o = 10;
        if (o + (uint32_t)nco * 2 + 2 > l) return 0;
        int npts = 0;
        int base = s->np;
        int ends[MAXCT];
        for (int i = 0; i < nco; i++) { ends[i] = (int)be16(p + o + (uint32_t)i * 2); if (i && ends[i] < ends[i - 1]) return 0; }
        npts = ends[nco - 1] + 1;
        if (base + npts > MAXPT) return 0;
        o += (uint32_t)nco * 2;
        uint32_t il = be16(p + o); o += 2 + il;
        if (o > l) return 0;
        uint8_t* fl = s->an + base;
        for (int i = 0; i < npts;) {
            if (o >= l) return 0;
            uint8_t v = p[o++];
            fl[i++] = v;
            if (v & 8) { if (o >= l) return 0; int r = p[o++]; while (r-- > 0 && i < npts) fl[i++] = v; }
        }
        int32_t cur = 0;
        for (int i = 0; i < npts; i++) {
            uint8_t v = fl[i];
            if (v & 2) { if (o >= l) return 0; int d = p[o++]; cur += (v & 16) ? d : -d; }
            else if (!(v & 16)) { if (o + 2 > l) return 0; cur += bi16(p + o); o += 2; }
            s->x[base + i] = cur;
        }
        cur = 0;
        for (int i = 0; i < npts; i++) {
            uint8_t v = fl[i];
            if (v & 4) { if (o >= l) return 0; int d = p[o++]; cur += (v & 32) ? d : -d; }
            else if (!(v & 32)) { if (o + 2 > l) return 0; cur += bi16(p + o); o += 2; }
            s->y[base + i] = cur;
        }
        if (f->naxes) gvar_anwenden(f, g, s->x + base, s->y + base, npts, ends, nco);
        for (int i = 0; i < npts; i++) {
            int32_t x = s->x[base + i], y = s->y[base + i];
            s->x[base + i] = mulf(x, m[0]) + mulf(y, m[2]) + dx;
            s->y[base + i] = mulf(x, m[1]) + mulf(y, m[3]) + dy;
            s->an[base + i] = fl[i] & 1;
        }
        for (int i = 0; i < nco; i++) s->ende[s->nc++] = base + ends[i];
        s->np = base + npts;
        return 1;
    }
    /* zusammengesetzt */
    if (tiefe >= 4) return 0;
    uint32_t o = 10;
    for (int guard = 0; guard < 64; guard++) {
        if (o + 4 > l) return 0;
        unsigned fl = be16(p + o), gi = be16(p + o + 2); o += 4;
        int32_t ax, ay;
        if (fl & 1) { if (o + 4 > l) return 0; if (fl & 2) { ax = bi16(p + o); ay = bi16(p + o + 2); } else ax = ay = 0; o += 4; }
        else { if (o + 2 > l) return 0; if (fl & 2) { ax = (int8_t)p[o]; ay = (int8_t)p[o + 1]; } else ax = ay = 0; o += 2; }
        int32_t a = 65536, b = 0, c = 0, d = 65536;
        if (fl & 8) { if (o + 2 > l) return 0; a = d = bi16(p + o) * 4; o += 2; }
        else if (fl & 0x40) { if (o + 4 > l) return 0; a = bi16(p + o) * 4; d = bi16(p + o + 2) * 4; o += 4; }
        else if (fl & 0x80) { if (o + 8 > l) return 0; a = bi16(p + o) * 4; b = bi16(p + o + 2) * 4; c = bi16(p + o + 4) * 4; d = bi16(p + o + 6) * 4; o += 8; }
        /* Komponente: Matrix = (a,b,c,d) dann m */
        int32_t nm[4];
        nm[0] = mulf(a, m[0]) + mulf(b, m[2]); nm[1] = mulf(a, m[1]) + mulf(b, m[3]);
        nm[2] = mulf(c, m[0]) + mulf(d, m[2]); nm[3] = mulf(c, m[1]) + mulf(d, m[3]);
        int32_t ndx = mulf(ax, m[0]) + mulf(ay, m[2]) + dx, ndy = mulf(ax, m[1]) + mulf(ay, m[3]) + dy;
        if (!glyph_laden(f, (int)gi, s, tiefe + 1, nm, ndx, ndy)) return 0;
        if (!(fl & 0x20)) break;
    }
    return 1;
}

/* ─── Rasterisierung ─── */
struct ras { int32_t* a; int w, h, stride; };

static void linie(struct ras* r, int32_t x0, int32_t y0, int32_t x1, int32_t y1) {
    if (y0 == y1) return;
    int dir = 1;
    if (y0 > y1) { int32_t t = x0; x0 = x1; x1 = t; t = y0; y0 = y1; y1 = t; dir = -1; }
    if (y1 <= 0 || y0 >= (r->h << 16)) return;
    int64_t dxdy = ((int64_t)(x1 - x0) * 65536) / (y1 - y0);
    int32_t x = x0;
    if (y0 < 0) { x += (int32_t)(((int64_t)(-y0) * dxdy) >> 16); y0 = 0; }
    int ys = y0 >> 16;
    int ye = (y1 + 0xFFFF) >> 16; if (ye > r->h) ye = r->h;
    int32_t xmax = r->w << 16;
    for (int y = ys; y < ye; y++) {
        int32_t ya = y << 16;
        int32_t top = y0 > ya ? y0 : ya, bot = y1 < ya + 65536 ? y1 : ya + 65536;
        int32_t dy = bot - top;
        if (dy <= 0) continue;
        int32_t xn = x + (int32_t)((dxdy * dy) >> 16);
        int32_t d = dir > 0 ? dy : -dy;
        int32_t xs = x < 0 ? 0 : x > xmax ? xmax : x, xe = xn < 0 ? 0 : xn > xmax ? xmax : xn;
        int32_t xa = xs < xe ? xs : xe, xb = xs < xe ? xe : xs;
        int32_t* row = r->a + (long)y * r->stride;
        int x0i = xa >> 16, x1i = (xb + 0xFFFF) >> 16;
        if (x1i <= x0i + 1) {
            int32_t xmf = ((xs + xe) >> 1) - (x0i << 16);
            row[x0i] += d - mulf(d, xmf);
            row[x0i + 1] += mulf(d, xmf);
        } else {
            int32_t s = (int32_t)((1LL << 32) / (xb - xa));
            int32_t x0f = xa - (x0i << 16);
            int32_t a0 = mulf(s, mulf(65536 - x0f, 65536 - x0f)) >> 1;
            int32_t x1f = xb - (x1i << 16) + 65536;
            int32_t am = mulf(s, mulf(x1f, x1f)) >> 1;
            row[x0i] += mulf(d, a0);
            if (x1i == x0i + 2) row[x0i + 1] += mulf(d, 65536 - a0 - am);
            else {
                int32_t a1 = mulf(s, 98304 - x0f);
                row[x0i + 1] += mulf(d, a1 - a0);
                for (int xi = x0i + 2; xi < x1i - 1; xi++) row[xi] += mulf(d, s);
                int32_t a2 = a1 + (x1i - x0i - 3) * s;
                row[x1i - 1] += mulf(d, 65536 - a2 - am);
            }
            row[x1i] += mulf(d, am);
        }
        x = xn;
    }
}

static void quad(struct ras* r, int32_t x0, int32_t y0, int32_t cx, int32_t cy, int32_t x1, int32_t y1) {
    /* Teilung nach Groesse der Kontrollstrecke (in 16.16 Pixel) */
    int32_t dx = (x0 - 2 * cx + x1), dy = (y0 - 2 * cy + y1);
    if (dx < 0) dx = -dx;
    if (dy < 0) dy = -dy;
    int32_t m = (dx > dy ? dx : dy) >> 16;          /* Abweichung in Pixeln */
    int n = 2 + m * 2; if (n > 20) n = 20;
    int32_t px = x0, py = y0;
    for (int i = 1; i <= n; i++) {
        int32_t t = (int32_t)(((int64_t)i << 16) / n), u = 65536 - t;
        int32_t a = mulf(u, u), b = 2 * mulf(u, t), c = mulf(t, t);
        int32_t x = mulf(a, x0) + mulf(b, cx) + mulf(c, x1), y = mulf(a, y0) + mulf(b, cy) + mulf(c, y1);
        linie(r, px, py, x, y);
        px = x; py = y;
    }
}

struct pt { int32_t x, y; };

static void umriss(struct ras* r, const struct szene* s, const int32_t* X, const int32_t* Y) {
    int start = 0;
    for (int ci = 0; ci < s->nc; ci++) {
        int e = s->ende[ci], n = e - start + 1;
        if (n < 2) { start = e + 1; continue; }
        /* Startpunkt */
        int first = -1;
        for (int i = 0; i < n; i++) if (s->an[start + i]) { first = i; break; }
        int32_t sx, sy; int idx0;
        if (first >= 0) { sx = X[start + first]; sy = Y[start + first]; idx0 = first + 1; }
        else { sx = (X[start] + X[e]) / 2; sy = (Y[start] + Y[e]) / 2; idx0 = 0; first = -1; }
        int32_t cx = sx, cy = sy;          /* aktueller Punkt auf der Kurve */
        int have_off = 0; int32_t ox = 0, oy = 0;
        int cnt = first >= 0 ? n - 1 : n;
        for (int k = 0; k < cnt; k++) {
            int i = start + ((idx0 + k) % n);
            int32_t px = X[i], py = Y[i];
            if (s->an[i]) {
                if (have_off) { quad(r, cx, cy, ox, oy, px, py); have_off = 0; }
                else linie(r, cx, cy, px, py);
                cx = px; cy = py;
            } else {
                if (have_off) {
                    int32_t mx = (ox + px) / 2, my = (oy + py) / 2;
                    quad(r, cx, cy, ox, oy, mx, my);
                    cx = mx; cy = my;
                }
                ox = px; oy = py; have_off = 1;
            }
        }
        if (have_off) quad(r, cx, cy, ox, oy, sx, sy);
        else linie(r, cx, cy, sx, sy);
        start = e + 1;
    }
}


/* ─── Farb-Bitmaps (CBDT/CBLC, Format 17-19: PNG) ─── */
struct fbc { const struct wfont* f; int g, px; struct wf_bild b; uint32_t* mem; };
#define FB_N 96
static struct fbc g_fb[FB_N];
static int g_fb_next;

int wf_hat_farbe(int id, int stil) { struct wfont* f = wahl(id, stil); return f && f->cbdt; }

/* Bild der Glyphe g in Originalgroesse suchen: Zeiger auf PNG-Daten, Masse, Bearing; Rueckgabe 0 = keines */
static int farb_suchen(const struct wfont* f, int g, const uint8_t** png, uint32_t* pl, int* bw, int* bh, int* bx, int* by, int* ppem) {
    const uint8_t* L = f->d + f->cblc; uint32_t ll = f->cblcl;
    if (ll < 8) return 0;
    unsigned ns = (unsigned)be32(L + 4);
    if (ns < 1 || 8 + ns * 48 > ll) return 0;
    unsigned best = 0, bp = 0;
    for (unsigned k = 0; k < ns; k++) { unsigned pp = L[8 + k * 48 + 44]; if (pp > bp) { bp = pp; best = k; } }
    const uint8_t* B = L + 8 + best * 48;
    uint32_t arr = be32(B), cnt = be32(B + 8);
    *ppem = (int)bp ? (int)bp : 109;
    for (uint32_t i = 0; i < cnt; i++) {
        if (arr + (i + 1) * 8 > ll) return 0;
        const uint8_t* e = L + arr + i * 8;
        unsigned first = be16(e), last = be16(e + 2); uint32_t sub = arr + be32(e + 4);
        if (g < (int)first || g > (int)last) continue;
        if (sub + 8 > ll) return 0;
        unsigned ifmt = be16(L + sub), imgf = be16(L + sub + 2); uint32_t ido = be32(L + sub + 4);
        uint32_t o = 0, nx = 0; unsigned idx = (unsigned)g - first;
        if (ifmt == 1) { if (sub + 8 + (idx + 2) * 4 > ll) return 0; o = be32(L + sub + 8 + idx * 4); nx = be32(L + sub + 12 + idx * 4); }
        else if (ifmt == 3) { if (sub + 8 + (idx + 2) * 2 > ll) return 0; o = be16(L + sub + 8 + idx * 2); nx = be16(L + sub + 10 + idx * 2); }
        else return 0;
        if (nx <= o) return 0;
        uint32_t p = ido + o; if (p + nx - o > f->cbdtl) return 0;
        const uint8_t* R = f->d + f->cbdt + p; uint32_t rl = nx - o;
        if (imgf == 17) { if (rl < 9) return 0; *bh = R[0]; *bw = R[1]; *bx = (int8_t)R[2]; *by = (int8_t)R[3]; uint32_t dl = be32(R + 5); if (9 + dl > rl) return 0; *png = R + 9; *pl = dl; return 1; }
        if (imgf == 18) { if (rl < 12) return 0; *bh = R[0]; *bw = R[1]; *bx = (int8_t)R[2]; *by = (int8_t)R[3]; uint32_t dl = be32(R + 8); if (12 + dl > rl) return 0; *png = R + 12; *pl = dl; return 1; }
        return 0;
    }
    return 0;
}

const struct wf_bild* wf_farbbild(int id, int stil, unsigned c, int px) {
    struct wfont* f = wahl(id, stil);
    if (!f || !f->cbdt || px < 4 || px > 400) return 0;
    int g = glyph_von(f, c); if (g <= 0) return 0;
    for (int i = 0; i < FB_N; i++) if (g_fb[i].f == f && g_fb[i].g == g && g_fb[i].px == px) return g_fb[i].b.a ? &g_fb[i].b : 0;
    const uint8_t* png; uint32_t pl; int bw, bh, bx, by, ppem;
    struct fbc* e = &g_fb[g_fb_next]; g_fb_next = (g_fb_next + 1) % FB_N;
    if (e->mem) { kfree(e->mem); e->mem = 0; }
    e->f = f; e->g = g; e->px = px; e->b.a = 0;
    if (!farb_suchen(f, g, &png, &pl, &bw, &bh, &bx, &by, &ppem)) return 0;
    /* PNG entpacken (ARGB) */
    uint32_t iw = 0, ih = 0;
    if (pl < 33 || be32(png + 12) != 0x49484452u) return 0;
    iw = be32(png + 16); ih = be32(png + 20);
    if (iw < 1 || ih < 1 || iw > 512 || ih > 512) return 0;
    uint64_t npx = (uint64_t)iw * ih;
    uint8_t* arb = (uint8_t*)kmalloc(npx * 9 + 65536 + 4096);
    uint32_t* voll = (uint32_t*)kmalloc(npx * 4);
    if (!arb || !voll) { if (arb) kfree(arb); if (voll) kfree(voll); return 0; }
    bd_t bd; memset(&bd, 0, sizeof bd);
    bd.d = png; bd.n = pl; bd.arb = arb; bd.arb_n = npx * 9 + 65536; bd.ziel = voll; bd.ziel_px = npx;
    int r = bild_dekodieren(&bd);
    kfree(arb);
    if (r || bd.w < 1 || bd.h < 1) { kfree(voll); return 0; }
    /* auf px/ppem verkleinern (Flaechenmittel, vormultipliziert) */
    int W = (int)((int64_t)bd.w * px / ppem), H = (int)((int64_t)bd.h * px / ppem);
    if (W < 1) W = 1; if (H < 1) H = 1;
    uint32_t* out = (uint32_t*)kmalloc((size_t)W * (size_t)H * 4);
    if (!out) { kfree(voll); return 0; }
    for (int y = 0; y < H; y++) {
        int y0 = (int)((int64_t)y * bd.h / H), y1 = (int)((int64_t)(y + 1) * bd.h / H); if (y1 <= y0) y1 = y0 + 1; if (y1 > bd.h) y1 = bd.h;
        for (int x = 0; x < W; x++) {
            int x0 = (int)((int64_t)x * bd.w / W), x1 = (int)((int64_t)(x + 1) * bd.w / W); if (x1 <= x0) x1 = x0 + 1; if (x1 > bd.w) x1 = bd.w;
            uint32_t sa = 0, sr = 0, sg = 0, sb = 0, n = 0;
            for (int yy = y0; yy < y1; yy++) for (int xx = x0; xx < x1; xx++) {
                uint32_t p = voll[(size_t)yy * bd.w + xx], a = p >> 24;
                sa += a; sr += ((p >> 16) & 255) * a; sg += ((p >> 8) & 255) * a; sb += (p & 255) * a; n++;
            }
            uint32_t a = sa / n, cr = sa ? sr / sa : 0, cg = sa ? sg / sa : 0, cb = sa ? sb / sa : 0;
            out[(size_t)y * W + x] = (a << 24) | (cr << 16) | (cg << 8) | cb;
        }
    }
    kfree(voll);
    e->mem = out; e->b.a = out; e->b.w = W; e->b.h = H;
    e->b.links = (int)((int64_t)bx * px / ppem); e->b.oben = (int)((int64_t)by * px / ppem);
    return &e->b;
}

/* ─── Maskenpuffer ─── */
#define MP_N 2048                  /* Nov 2026: 384 -> 2048 (Seiten mit vielen verschiedenen Zeichen, z. B. CJK) */
struct mp { uint64_t key; struct wf_maske m; uint8_t* mem; };
static struct mp g_mp[MP_N];
static uint32_t g_mp_bytes;

static void maske_rechnen(struct wfont* f, unsigned c, int px, struct mp* e) {
    e->m.w = e->m.h = e->m.links = e->m.oben = 0; e->m.a = 0;
    int g = glyph_von(f, c);
    if (!g || px < 1 || px > 200) return;
    struct szene* s = (struct szene*)kmalloc(sizeof *s);
    if (!s) return;
    s->np = 0; s->nc = 0;
    static const int32_t E[4] = { 65536, 0, 0, 65536 };
    if (!glyph_laden(f, g, s, 0, E, 0, 0) || s->np == 0) { kfree(s); return; }
    /* Schrifteinheiten -> 16.16-Pixel exakt (frueher Faktor gerundet: 800 Einheiten bei 20 px ergaben 15,99 statt 16 px -> Kanten halb gedeckt) */
    #define SKAL(v) ((int64_t)(v) * ((int64_t)px << 16) / f->upem)
    #define FLOOR16(v) ((int)((v) >> 16))
    #define CEIL16(v) ((int)(((v) + 0xFFFF) >> 16))
    int32_t xmin = 0x7FFFFFFF, xmax = -0x7FFFFFFF, ymin = 0x7FFFFFFF, ymax = -0x7FFFFFFF;
    for (int i = 0; i < s->np; i++) {
        if (s->x[i] < xmin) { xmin = s->x[i]; }
        if (s->x[i] > xmax) { xmax = s->x[i]; }
        if (s->y[i] < ymin) { ymin = s->y[i]; }
        if (s->y[i] > ymax) { ymax = s->y[i]; }
    }
    int left = FLOOR16(SKAL(xmin)) - 1;
    int right = CEIL16(SKAL(xmax)) + 1;
    int top = CEIL16(SKAL(ymax)) + 1;
    int bottom = FLOOR16(SKAL(ymin)) - 1;
    int w = right - left, h = top - bottom;
    if (w < 1 || h < 1 || w > 400 || h > 400) { kfree(s); return; }
    int32_t* X = (int32_t*)kmalloc(sizeof(int32_t) * 2 * (size_t)s->np);
    int32_t* acc = (int32_t*)kmalloc(sizeof(int32_t) * (size_t)(w + 2) * (size_t)h);
    uint8_t* out = (uint8_t*)kmalloc((size_t)w * (size_t)h);
    if (!X || !acc || !out) { kfree(s); kfree(X); kfree(acc); kfree(out); return; }
    memset(acc, 0, sizeof(int32_t) * (size_t)(w + 2) * (size_t)h);
    int32_t* Y = X + s->np;
    for (int i = 0; i < s->np; i++) {
        X[i] = (int32_t)(SKAL(s->x[i]) - ((int64_t)left << 16));
        Y[i] = (int32_t)(((int64_t)top << 16) - SKAL(s->y[i]));
    }
    struct ras r = { acc, w, h, w + 2 };
    umriss(&r, s, X, Y);
    for (int y = 0; y < h; y++) {
        int32_t sum = 0; const int32_t* row = acc + (long)y * (w + 2);
        for (int x = 0; x < w; x++) {
            sum += row[x];
            int32_t v = sum < 0 ? -sum : sum;
            if (v > 65536) v = 65536;
            out[y * w + x] = (uint8_t)((v * 255 + 32768) >> 16);
        }
    }
    kfree(s); kfree(X); kfree(acc);
    e->mem = out; e->m.a = out; e->m.w = w; e->m.h = h; e->m.links = left; e->m.oben = top;
    g_mp_bytes += (uint32_t)(w * h);
}

int wf_metrik(int id, int stil, int px, int* asc, int* desc, int* gap) {
    struct wfont* f = wahl(id, stil);
    if (!f || f->asc + f->desc <= 0) return 0;
    /* wie Skia: jeden Wert fuer sich auf ganze Pixel runden */
    *asc = (int)(((int64_t)f->asc * px * 2 + f->upem) / (2 * f->upem));
    *desc = (int)(((int64_t)f->desc * px * 2 + f->upem) / (2 * f->upem));
    *gap = (int)(((int64_t)f->gap * px * 2 + f->upem) / (2 * f->upem));
    return 1;
}

const struct wf_maske* wf_maske(int id, int stil, unsigned c, int px) {
    struct wfont* f = wahl(id, stil);
    if (!f || c > 0x10FFFF) return 0;
    uint64_t key = ((uint64_t)(id - WF_ID_BASIS + 1) << 40) | ((uint64_t)(f->fett ? 1 : 0) << 39) | ((uint64_t)(f->kursiv ? 1 : 0) << 38) | ((uint64_t)((uint32_t)px & 0x7FFu) << 24) | c;
    struct mp* e = &g_mp[(uint32_t)((key * 0x9E3779B97F4A7C15ull) >> 40) % MP_N];
    if (e->key != key) {
        if (e->mem) { g_mp_bytes -= (uint32_t)(e->m.w * e->m.h); kfree(e->mem); e->mem = 0; }
        e->key = key;
        maske_rechnen(f, c, px, e);
    }
    return e->m.a ? &e->m : 0;
}
