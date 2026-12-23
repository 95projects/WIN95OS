/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* AVIF-Dekoder (Nov 2026): ISOBMFF-Parser (ftyp/meta/pitm/iinf/iloc/iprp/iref, moov/trak fuer Bildfolgen) + av1.c + YUV->RGB.
 * Umfang: Einzelbilder, Raster (grid), Alpha ueber auxl-Hilfsbild (auch als Bildfolge), irot/imir/clap, 8/10/12 Bit, 4:2:0/4:2:2/4:4:4/Mono,
 * Farbmatrix und Wertebereich aus colr/nclx (BT.601/709/2020, Identity). Nicht umgesetzt: ICC-Profile, HDR-Tonemapping, vormultipliziertes Alpha (prem),
 * Ebenen-Auswahl (a1op/lsel), Filmkorn wird vom AV1-Dekoder angewendet. */
#ifdef AVIF_HOST
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdio.h>
#define V_ALLOC(n) calloc(1, (n))
#define V_FREE(p) free(p)
#define V_TICK() ((void)0)
#else
#include "heap.h"
#include "string.h"
#include "browserbild.h"
#include "netdev.h"
static void* v_alloc(unsigned long n) {
    uint64_t s = 0; unsigned char* p;
    if (n >= 65536) { p = (unsigned char*)browserbild_puffer(n + 16, &s); if (!p) return 0; memset(p, 0, n + 16); *(uint64_t*)p = s; *(uint64_t*)(p + 8) = 1; }
    else { p = (unsigned char*)kmalloc(n + 16); if (!p) return 0; memset(p, 0, n + 16); *(uint64_t*)p = 0; *(uint64_t*)(p + 8) = 0; }
    return p + 16;
}
static void v_free(void* q) { if (!q) return; unsigned char* p = (unsigned char*)q - 16; if (*(uint64_t*)(p + 8)) browserbild_puffer_frei(p, *(uint64_t*)p); else kfree(p); }
#define V_ALLOC(n) v_alloc(n)
#define V_FREE(p) v_free(p)
#define V_TICK() netdev_bg_schritt()
#endif
#include "avif.h"
#include "av1.h"

static const char* g_fehler = "";
const char* avif_fehler(void) { return g_fehler; }
static int fail(const char* t) { g_fehler = t; return 0; }

#define FCC(a,b,c,d) (((uint32_t)(a) << 24) | ((uint32_t)(b) << 16) | ((uint32_t)(c) << 8) | (uint32_t)(d))
static inline uint32_t be16(const uint8_t* p) { return (uint32_t)(p[0] << 8) | p[1]; }
static inline uint32_t be32(const uint8_t* p) { return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]; }
static inline uint64_t be64(const uint8_t* p) { return ((uint64_t)be32(p) << 32) | be32(p + 4); }
static uint64_t bez(const uint8_t* p, int n) { uint64_t v = 0; for (int i = 0; i < n; i++) v = (v << 8) | p[i]; return v; }

/* Box: Nutzdaten [p, e) */
struct box { uint32_t typ; const uint8_t *p, *e; };
static int box_next(const uint8_t** cur, const uint8_t* end, struct box* b) {
    const uint8_t* c = *cur;
    if (end - c < 8) return 0;
    uint64_t sz = be32(c); b->typ = be32(c + 4); const uint8_t* q = c + 8;
    if (sz == 1) { if (end - c < 16) return 0; sz = be64(c + 8); q = c + 16; }
    else if (sz == 0) sz = (uint64_t)(end - c);
    if (sz < (uint64_t)(q - c) || sz > (uint64_t)(end - c)) return 0;
    b->p = q; b->e = c + sz; *cur = c + sz; return 1;
}
static int box_find(const uint8_t* p, const uint8_t* e, uint32_t typ, struct box* out) {
    struct box b; const uint8_t* c = p;
    while (box_next(&c, e, &b)) if (b.typ == typ) { *out = b; return 1; }
    return 0;
}

#define MAXIT 256
struct item { uint32_t id, typ; int iloc, nex; uint64_t base; uint64_t eoff[4], elen[4]; int cm; uint8_t prop[16]; int nprop; int alpha; uint32_t dimg[256]; int ndimg; int auxl_von; };
struct prop { uint32_t typ; const uint8_t *p, *e; };
#define MAXP 128
struct spur { uint32_t id, ts, handler; int n; uint32_t* gr; uint64_t* pos; uint32_t* dur; const uint8_t* av1c; int av1c_n; uint32_t auxl; int w, h; };

struct avif {
    const uint8_t* d; uint32_t n; int w, h, anim, nfr, cur;
    /* Standbild */
    struct item it[MAXIT]; int nit; struct prop pr[MAXP]; int npr; uint32_t prim;
    /* Bildfolge */
    struct spur sp[2]; int nsp; int spf, spa;
    struct av1_ctx *ctx, *ctxa; int nxt;
    int matrix, full;
    uint32_t* kachel;
};

static struct item* item_find(struct avif* a, uint32_t id) { for (int i = 0; i < a->nit; i++) if (a->it[i].id == id) return &a->it[i]; return 0; }

static int parse_meta(struct avif* a, struct box* meta) {
    const uint8_t* e = meta->e; struct box b;
    if (meta->e - meta->p < 4) return 0;
    for (int pass = 0; pass < 2; pass++) {
    const uint8_t* c = meta->p + 4;
    while (box_next(&c, e, &b)) {
        if (pass == 0 && b.typ != FCC('p','i','t','m') && b.typ != FCC('i','i','n','f')) continue;
        if (pass == 1 && (b.typ == FCC('p','i','t','m') || b.typ == FCC('i','i','n','f'))) continue;
        if (b.typ == FCC('p','i','t','m')) { if (b.e - b.p >= 6) a->prim = b.p[0] == 0 ? be16(b.p + 4) : be32(b.p + 4); }
        else if (b.typ == FCC('i','i','n','f')) {
            int v = b.p[0]; const uint8_t* q = b.p + 4 + (v == 0 ? 2 : 4); struct box ib;
            while (box_next(&q, b.e, &ib)) if (ib.typ == FCC('i','n','f','e') && a->nit < MAXIT) {
                const uint8_t* x = ib.p; int ver = x[0]; x += 4; struct item* t = &a->it[a->nit]; memset(t, 0, sizeof *t);
                if (ver >= 2) { if (ver == 2) { t->id = be16(x); x += 2; } else { t->id = be32(x); x += 4; } x += 2; t->typ = be32(x); a->nit++; }
            }
        }
        else if (b.typ == FCC('i','l','o','c')) {
            const uint8_t* x = b.p; int ver = x[0]; x += 4;
            int osz = x[0] >> 4, lsz = x[0] & 15, bsz = x[1] >> 4, isz = (ver == 1 || ver == 2) ? (x[1] & 15) : 0; x += 2;
            uint32_t cnt = ver < 2 ? be16(x) : be32(x); x += ver < 2 ? 2 : 4;
            for (uint32_t i = 0; i < cnt && x < b.e; i++) {
                uint32_t id; if (ver < 2) { id = be16(x); x += 2; } else { id = be32(x); x += 4; }
                int cm = 0; if (ver == 1 || ver == 2) { cm = be16(x) & 15; x += 2; }
                x += 2; uint64_t base = bez(x, bsz); x += bsz; int ne = (int)be16(x); x += 2;
                struct item* t = item_find(a, id); 
                for (int k = 0; k < ne && x < b.e; k++) {
                    if (isz) x += isz;
                    uint64_t off = bez(x, osz); x += osz; uint64_t len = bez(x, lsz); x += lsz;
                    if (t && k < 4) { t->eoff[k] = off; t->elen[k] = len; t->nex = k + 1; }
                }
                if (t) { t->iloc = 1; t->base = base; t->cm = cm; }
            }
            (void)isz;
        }
        else if (b.typ == FCC('i','p','r','p')) {
            const uint8_t* q = b.p; struct box pb;
            while (box_next(&q, b.e, &pb)) {
                if (pb.typ == FCC('i','p','c','o')) { const uint8_t* z = pb.p; struct box cb; while (box_next(&z, pb.e, &cb) && a->npr < MAXP) { a->pr[a->npr].typ = cb.typ; a->pr[a->npr].p = cb.p; a->pr[a->npr].e = cb.e; a->npr++; } }
                else if (pb.typ == FCC('i','p','m','a')) {
                    const uint8_t* x = pb.p; int ver = x[0], fl = x[3]; x += 4; uint32_t cnt = be32(x); x += 4;
                    for (uint32_t i = 0; i < cnt && x < pb.e; i++) {
                        uint32_t id; if (ver < 1) { id = be16(x); x += 2; } else { id = be32(x); x += 4; }
                        int na = *x++; struct item* t = item_find(a, id);
                        for (int k = 0; k < na && x < pb.e; k++) {
                            int idx; if (fl & 1) { idx = (int)(be16(x) & 0x7fff); x += 2; } else { idx = x[0] & 0x7f; x++; }
                            if (t && t->nprop < 16) t->prop[t->nprop++] = (uint8_t)(idx > 255 ? 0 : idx);
                        }
                    }
                }
            }
        }
        else if (b.typ == FCC('i','r','e','f')) {
            int v = b.p[0]; const uint8_t* q = b.p + 4; struct box rb;
            while (box_next(&q, b.e, &rb)) {
                const uint8_t* x = rb.p; uint32_t from; if (v == 0) { from = be16(x); x += 2; } else { from = be32(x); x += 4; }
                int nr = (int)be16(x); x += 2;
                for (int k = 0; k < nr; k++) {
                    uint32_t to; if (v == 0) { to = be16(x); x += 2; } else { to = be32(x); x += 4; }
                    if (rb.typ == FCC('d','i','m','g')) { struct item* t = item_find(a, from); if (t && t->ndimg < 256) t->dimg[t->ndimg++] = to; }
                    else if (rb.typ == FCC('a','u','x','l')) { struct item* t = item_find(a, from); if (t) t->auxl_von = (int)to; }
                }
            }
        }
    }
    }
    return 1;
}
static const struct prop* item_prop(struct avif* a, const struct item* t, uint32_t typ) {
    for (int i = 0; i < t->nprop; i++) { int k = t->prop[i]; if (k >= 1 && k <= a->npr && a->pr[k - 1].typ == typ) return &a->pr[k - 1]; }
    return 0;
}

/* Bytes eines Items (zusammenhaengend, in Datei); 0 bei Fehler. *n Laenge */
static const uint8_t* item_daten(struct avif* a, struct item* t, uint32_t* n, uint8_t** frei) {
    *frei = 0;
    if (!t->iloc || t->nex < 1) return 0;
    if (t->cm == 1) return 0;                             /* idat nicht umgesetzt */
    if (t->nex == 1) {
        uint64_t o = t->base + t->eoff[0], l = t->elen[0];
        if (l == 0) l = a->n - o;
        if (o > a->n || l > a->n - o) return 0;
        *n = (uint32_t)l; return a->d + o;
    }
    uint64_t tot = 0; for (int k = 0; k < t->nex; k++) tot += t->elen[k];
    uint8_t* b = (uint8_t*)V_ALLOC((size_t)tot); if (!b) return 0; uint64_t w = 0;
    for (int k = 0; k < t->nex; k++) { uint64_t o = t->base + t->eoff[k]; if (o > a->n || t->elen[k] > a->n - o) { V_FREE(b); return 0; } memcpy(b + w, a->d + o, (size_t)t->elen[k]); w += t->elen[k]; }
    *frei = b; *n = (uint32_t)tot; return b;
}

/* ───────── YUV -> ARGB ───────── */
struct yuvz { int m, full; };
static void matrix_koeff(int m, int* cr_r, int* cb_b, int* cb_g, int* cr_g) {      /* Festkomma 16 Bit */
    if (m == 1) { *cr_r = 103206; *cb_b = 121608; *cb_g = 12276; *cr_g = 30679; }                   /* BT.709 */
    else if (m == 9 || m == 10) { *cr_r = 96639; *cb_b = 123299; *cb_g = 10783; *cr_g = 37444; }    /* BT.2020 */
    else { *cr_r = 91881; *cb_b = 116130; *cb_g = 22554; *cr_g = 46802; }                           /* BT.601 (5, 6, sonst) */
}
static inline int clamp8(int v) { return v < 0 ? 0 : v > 255 ? 255 : v; }
/* Bild -> ARGB (w*h aus bild->breite/hoehe), Alpha 255 */
static void yuv_nach_argb(const struct av1_bild* b, int matrix, int full, uint32_t* out) {
    int w = b->breite, h = b->hoehe, bits = b->bits, s = bits - 8, mono = 0;
    int mx = (1 << bits) - 1;
    int cr_r, cb_b, cb_g, cr_g; matrix_koeff(matrix, &cr_r, &cb_b, &cb_g, &cr_g);
    int64_t ymul, ysub, cmul;
    if (full) { ymul = 255 * 256 / mx; ysub = 0; cmul = 255 * 256 / mx; }
    (void)mono;
    for (int y = 0; y < h; y++) {
        V_TICK();
        const uint16_t* py = b->plane[0] + (size_t)y * b->stride[0];
        int cy = b->sub_y ? y >> 1 : y;
        int cy2 = b->sub_y ? ((y & 1) ? cy + 1 : cy - 1) : cy;
        int chh = b->sub_y ? (h + 1) >> 1 : h; if (cy2 < 0) cy2 = 0; if (cy2 >= chh) cy2 = chh - 1;
        const uint16_t *pu0 = b->plane[1] + (size_t)cy * b->stride[1], *pv0 = b->plane[2] + (size_t)cy * b->stride[2];
        const uint16_t *pu1 = b->plane[1] + (size_t)cy2 * b->stride[1], *pv1 = b->plane[2] + (size_t)cy2 * b->stride[2];
        int cw = b->sub_x ? (w + 1) >> 1 : w;
        for (int x = 0; x < w; x++) {
            int Y = py[x], U, V;
            if (!b->sub_x && !b->sub_y) { U = pu0[x]; V = pv0[x]; }
            else {
                int cx = b->sub_x ? x >> 1 : x, cx2 = b->sub_x ? ((x & 1) ? cx + 1 : cx - 1) : cx; if (cx2 < 0) cx2 = 0; if (cx2 >= cw) cx2 = cw - 1;
                if (b->sub_y) { U = (9 * pu0[cx] + 3 * pu0[cx2] + 3 * pu1[cx] + pu1[cx2] + 8) >> 4; V = (9 * pv0[cx] + 3 * pv0[cx2] + 3 * pv1[cx] + pv1[cx2] + 8) >> 4; }
                else { U = (3 * pu0[cx] + pu0[cx2] + 2) >> 2; V = (3 * pv0[cx] + pv0[cx2] + 2) >> 2; }
            }
            int R, G, B;
            if (matrix == 0) {          /* Identity: GBR */
                int sc = full ? 0 : 1; (void)sc;
                G = clamp8(Y >> s); B = clamp8(U >> s); R = clamp8(V >> s);
            } else {
                int64_t yf, cb, cr;
                if (full) { yf = (int64_t)Y * 255 * 256 / mx; cb = ((int64_t)U - (128 << s)) * 255 * 256 / mx; cr = ((int64_t)V - (128 << s)) * 255 * 256 / mx; }
                else { yf = ((int64_t)Y - (16 << s)) * 255 * 256 / (219 << s); cb = ((int64_t)U - (128 << s)) * 255 * 256 / (224 << s); cr = ((int64_t)V - (128 << s)) * 255 * 256 / (224 << s); }
                R = clamp8((int)((yf + ((cr * cr_r) >> 16) + 128) >> 8));
                B = clamp8((int)((yf + ((cb * cb_b) >> 16) + 128) >> 8));
                G = clamp8((int)((yf - ((cb * cb_g) >> 16) - ((cr * cr_g) >> 16) + 128) >> 8));
            }
            out[(size_t)y * w + x] = 0xff000000u | ((uint32_t)R << 16) | ((uint32_t)G << 8) | (uint32_t)B;
        }
    }
    (void)ymul; (void)ysub; (void)cmul;
}
static void alpha_setzen(const struct av1_bild* b, int full, uint32_t* out, int w, int h) {
    int s = b->bits - 8, mx = (1 << b->bits) - 1;
    for (int y = 0; y < h && y < b->hoehe; y++) for (int x = 0; x < w && x < b->breite; x++) {
        int v = b->plane[0][(size_t)y * b->stride[0] + x], a;
        if (full) a = (int)((int64_t)v * 255 / mx); else a = clamp8((int)(((int64_t)v - (16 << s)) * 255 / (219 << s)));
        out[(size_t)y * w + x] = (out[(size_t)y * w + x] & 0x00ffffffu) | ((uint32_t)a << 24);
    }
}

/* Ein AV1-Item dekodieren -> neuer ARGB-Puffer (Alpha 255), Dekoder in *ctx_out */
static int av1_item(struct avif* a, struct item* t, struct av1_bild* outb, struct av1_ctx** ctx_out) {
    const struct prop* c = item_prop(a, t, FCC('a','v','1','C'));
    uint8_t* frei = 0; uint32_t n = 0; const uint8_t* d = item_daten(a, t, &n, &frei);
    if (!d) return fail("AVIF: Bilddaten fehlen");
    struct av1_ctx* x = av1_neu(); if (!x) { if (frei) V_FREE(frei); return fail("AVIF: zu wenig Speicher"); }
    if (c && c->e - c->p > 4) av1_konfig(x, c->p + 4, (int)(c->e - c->p - 4));
    int r = av1_sample(x, d, (int)n);
    if (frei) V_FREE(frei);
    if (r != 0 || !av1_ausgabe(x, outb)) { av1_frei(x); return fail("AVIF: AV1-Dekodierfehler"); }
    *ctx_out = x; return 1;
}
static void nclx_lesen(struct avif* a, const struct item* t) {
    const struct prop* p = item_prop(a, t, FCC('c','o','l','r'));
    a->matrix = 6; a->full = 0;
    if (p && p->e - p->p >= 11 && be32(p->p) == FCC('n','c','l','x')) { a->matrix = (int)be16(p->p + 8); a->full = (p->p[10] >> 7) & 1; }
    else if (p && p->e - p->p >= 4 && be32(p->p) == FCC('n','c','l','x')) { a->matrix = 6; }
}

/* Drehen/Spiegeln/Zuschneiden nach der Liste der Eigenschaften; ersetzt den Puffer */
static uint32_t* transformieren(struct avif* a, const struct item* t, uint32_t* px, int* pw, int* ph) {
    for (int i = 0; i < t->nprop; i++) {
        int k = t->prop[i]; if (k < 1 || k > a->npr) continue; const struct prop* p = &a->pr[k - 1]; int w = *pw, h = *ph;
        if (p->typ == FCC('i','r','o','t') && p->e - p->p >= 1) {
            int an = p->p[0] & 3; if (!an) continue;
            int nw = (an & 1) ? h : w, nh = (an & 1) ? w : h;
            uint32_t* o = (uint32_t*)V_ALLOC((size_t)nw * nh * 4); if (!o) continue;
            for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
                int ox, oy;
                if (an == 1) { ox = y; oy = w - 1 - x; }          /* 90 Grad gegen den Uhrzeigersinn */
                else if (an == 2) { ox = w - 1 - x; oy = h - 1 - y; }
                else { ox = h - 1 - y; oy = x; }
                o[(size_t)oy * nw + ox] = px[(size_t)y * w + x];
            }
            V_FREE(px); px = o; *pw = nw; *ph = nh;
        } else if (p->typ == FCC('i','m','i','r') && p->e - p->p >= 1) {
            int ax = p->p[0] & 1;
            for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
                if (ax == 0) { if (x < w / 2) { uint32_t tmp = px[(size_t)y * w + x]; px[(size_t)y * w + x] = px[(size_t)y * w + w - 1 - x]; px[(size_t)y * w + w - 1 - x] = tmp; } }
                else if (y < h / 2) { uint32_t tmp = px[(size_t)y * w + x]; px[(size_t)y * w + x] = px[(size_t)(h - 1 - y) * w + x]; px[(size_t)(h - 1 - y) * w + x] = tmp; }
            }
        } else if (p->typ == FCC('c','l','a','p') && p->e - p->p >= 32) {
            const uint8_t* q = p->p;
            int64_t wn = be32(q), wd = be32(q + 4), hn = be32(q + 8), hd = be32(q + 12), xn = (int32_t)be32(q + 16), xd = be32(q + 20), yn = (int32_t)be32(q + 24), yd = be32(q + 28);
            if (!wd || !hd || !xd || !yd) continue;
            int cw = (int)(wn / wd), ch = (int)(hn / hd);
            int cx = (int)((int64_t)(w - 1) * 2 / 2 * 0) ; (void)cx;
            /* Mitte = (w-1)/2 + horizOff; linke Kante = Mitte - (cw-1)/2 */
            int x0 = (int)(((int64_t)(w - 1) * xd + 2 * xn) / (2 * xd)) - (cw - 1) / 2, y0 = (int)(((int64_t)(h - 1) * yd + 2 * yn) / (2 * yd)) - (ch - 1) / 2;
            if (cw < 1 || ch < 1 || x0 < 0 || y0 < 0 || x0 + cw > w || y0 + ch > h) continue;
            uint32_t* o = (uint32_t*)V_ALLOC((size_t)cw * ch * 4); if (!o) continue;
            for (int y = 0; y < ch; y++) memcpy(o + (size_t)y * cw, px + (size_t)(y0 + y) * w + x0, (size_t)cw * 4);
            V_FREE(px); px = o; *pw = cw; *ph = ch;
        }
    }
    return px;
}

static int enthaelt(const uint8_t* p, int n, const char* z) {
    int l = 0; while (z[l]) l++;
    for (int i = 0; i + l <= n; i++) { int k = 0; while (k < l && p[i + k] == (uint8_t)z[k]) k++; if (k == l) return 1; }
    return 0;
}
static uint32_t* item_argb(struct avif* a, struct item* t, int* w, int* h, int alpha_modus);
/* Hauptbild (kein Raster) in px (ARGB) setzen; w/h = Masse */
static uint32_t* bild_einfach(struct avif* a, struct item* t, int* w, int* h, int mit_nclx) {
    struct av1_bild b; struct av1_ctx* x;
    if (!av1_item(a, t, &b, &x)) return 0;
    if (b.breite < 1 || b.hoehe < 1 || (int64_t)b.breite * b.hoehe > 64 * 1024 * 1024) { av1_frei(x); fail("AVIF: ungueltige Groesse"); return 0; }
    uint32_t* px = (uint32_t*)V_ALLOC((size_t)b.breite * b.hoehe * 4);
    if (!px) { av1_frei(x); fail("AVIF: zu wenig Speicher"); return 0; }
    if (mit_nclx) nclx_lesen(a, t);
    yuv_nach_argb(&b, a->matrix, a->full, px);
    *w = b.breite; *h = b.hoehe; av1_frei(x); return px;
}
/* Alpha-Hilfsbild des Items prim: Y-Ebene als Alpha in px (Masse w*h) */
static void alpha_item_anwenden(struct avif* a, struct item* prim, uint32_t* px, int w, int h) {
    for (int i = 0; i < a->nit; i++) {
        struct item* t = &a->it[i];
        if (t->auxl_von != (int)prim->id || t->typ != FCC('a','v','0','1')) continue;
        const struct prop* ac = item_prop(a, t, FCC('a','u','x','C'));
        if (!ac || ac->e - ac->p < 5) continue;
        if (!enthaelt(ac->p + 4, (int)(ac->e - ac->p - 4), "alpha")) continue;
        int aw = 0, ah = 0; uint32_t* ap = item_argb(a, t, &aw, &ah, 1);
        if (!ap) return;
        for (int y = 0; y < h && y < ah; y++) for (int x = 0; x < w && x < aw; x++) px[(size_t)y * w + x] = (px[(size_t)y * w + x] & 0x00ffffffu) | (ap[(size_t)y * aw + x] & 0xff000000u);
        V_FREE(ap); return;
    }
}

/* Item -> ARGB (av01 direkt, grid aus Kacheln). alpha_modus: die Y-Ebene wird als Alpha geliefert (Farbe = schwarz) */
static uint32_t* item_argb(struct avif* a, struct item* t, int* w, int* h, int alpha_modus) {
    if (t->typ == FCC('a','v','0','1')) {
        if (!alpha_modus) return bild_einfach(a, t, w, h, 1);
        struct av1_bild b; struct av1_ctx* x; if (!av1_item(a, t, &b, &x)) return 0;
        uint32_t* px = (uint32_t*)V_ALLOC((size_t)b.breite * b.hoehe * 4); if (!px) { av1_frei(x); fail("AVIF: zu wenig Speicher"); return 0; }
        alpha_setzen(&b, 1, px, b.breite, b.hoehe); *w = b.breite; *h = b.hoehe; av1_frei(x); return px;
    }
    if (t->typ == FCC('g','r','i','d')) {
        uint8_t* frei = 0; uint32_t n = 0; const uint8_t* d = item_daten(a, t, &n, &frei);
        if (!d || n < 8) { if (frei) V_FREE(frei); fail("AVIF: Raster beschaedigt"); return 0; }
        int fl = d[1], rows = d[2] + 1, cols = d[3] + 1, ow, oh;
        if (fl & 1) { if (n < 12) { if (frei) V_FREE(frei); fail("AVIF: Raster beschaedigt"); return 0; } ow = (int)be32(d + 4); oh = (int)be32(d + 8); } else { ow = (int)be16(d + 4); oh = (int)be16(d + 6); }
        if (frei) V_FREE(frei);
        if (ow < 1 || oh < 1 || (int64_t)ow * oh > 64 * 1024 * 1024 || t->ndimg < rows * cols) { fail("AVIF: Rastergroesse ungueltig"); return 0; }
        uint32_t* out = (uint32_t*)V_ALLOC((size_t)ow * oh * 4); if (!out) { fail("AVIF: zu wenig Speicher"); return 0; }
        int ty = 0;
        for (int r = 0; r < rows; r++) {
            int tx = 0, zh = 0;
            for (int c = 0; c < cols; c++) {
                struct item* k = item_find(a, t->dimg[r * cols + c]); int kw = 0, kh = 0;
                uint32_t* kp = k ? item_argb(a, k, &kw, &kh, alpha_modus) : 0;
                if (!kp) { V_FREE(out); return 0; }
                for (int y = 0; y < kh && ty + y < oh; y++) for (int x = 0; x < kw && tx + x < ow; x++) out[(size_t)(ty + y) * ow + tx + x] = kp[(size_t)y * kw + x];
                V_FREE(kp); tx += kw; if (kh > zh) zh = kh;
            }
            ty += zh;
        }
        *w = ow; *h = oh; return out;
    }
    fail("AVIF: Bildart nicht unterstuetzt"); return 0;
}

/* ───────── Bildfolge (avis) ───────── */
static int spur_lesen(struct avif* a, struct box* trak, struct spur* s) {
    struct box mdia, minf, stbl, b;
    memset(s, 0, sizeof *s);
    if (box_find(trak->p, trak->e, FCC('t','k','h','d'), &b) && b.e - b.p >= 24) s->id = b.p[0] == 1 ? be32(b.p + 20) : be32(b.p + 12);
    if (box_find(trak->p, trak->e, FCC('t','r','e','f'), &b)) { const uint8_t* q = b.p; struct box r; while (box_next(&q, b.e, &r)) if (r.typ == FCC('a','u','x','l') && r.e - r.p >= 4) s->auxl = be32(r.p); }
    if (!box_find(trak->p, trak->e, FCC('m','d','i','a'), &mdia)) return 0;
    if (box_find(mdia.p, mdia.e, FCC('m','d','h','d'), &b) && b.e - b.p >= 20) s->ts = b.p[0] == 1 ? be32(b.p + 20) : be32(b.p + 12);
    if (box_find(mdia.p, mdia.e, FCC('h','d','l','r'), &b) && b.e - b.p >= 12) s->handler = be32(b.p + 8);
    if (!s->ts || !box_find(mdia.p, mdia.e, FCC('m','i','n','f'), &minf) || !box_find(minf.p, minf.e, FCC('s','t','b','l'), &stbl)) return 0;
    struct box stsd, stts, stsz, stsc, stco;
    if (!box_find(stbl.p, stbl.e, FCC('s','t','s','d'), &stsd) || stsd.e - stsd.p < 16) return 0;
    { const uint8_t* q = stsd.p + 8; struct box en; if (box_next(&q, stsd.e, &en) && en.typ == FCC('a','v','0','1') && en.e - en.p > 78) {
        s->w = (int)be16(en.p + 24); s->h = (int)be16(en.p + 26);
        const uint8_t* z = en.p + 78; struct box cb;
        while (box_next(&z, en.e, &cb)) {
            if (cb.typ == FCC('a','v','1','C')) { s->av1c = cb.p; s->av1c_n = (int)(cb.e - cb.p); }
            else if (cb.typ == FCC('c','o','l','r') && cb.e - cb.p >= 11 && be32(cb.p) == FCC('n','c','l','x')) { if (a->nsp == 0 || !s->auxl) { a->matrix = (int)be16(cb.p + 8); a->full = (cb.p[10] >> 7) & 1; } }
        } } else return 0; }
    if (!box_find(stbl.p, stbl.e, FCC('s','t','t','s'), &stts) || !box_find(stbl.p, stbl.e, FCC('s','t','s','z'), &stsz) || !box_find(stbl.p, stbl.e, FCC('s','t','s','c'), &stsc)) return 0;
    int co64 = 0; if (!box_find(stbl.p, stbl.e, FCC('s','t','c','o'), &stco)) { if (!box_find(stbl.p, stbl.e, FCC('c','o','6','4'), &stco)) return 0; co64 = 1; }
    uint32_t ns = be32(stsz.p + 8), defsz = be32(stsz.p + 4);
    if (ns < 1 || ns > 4096) return 0;
    s->n = (int)ns; s->gr = (uint32_t*)V_ALLOC(ns * 4); s->pos = (uint64_t*)V_ALLOC(ns * 8); s->dur = (uint32_t*)V_ALLOC(ns * 4);
    if (!s->gr || !s->pos || !s->dur) return 0;
    for (uint32_t i = 0; i < ns; i++) { s->gr[i] = defsz ? defsz : (12 + i * 4 + 4 <= (uint32_t)(stsz.e - stsz.p) ? be32(stsz.p + 12 + i * 4) : 0); }
    { uint32_t ne = be32(stts.p + 4), k = 0; const uint8_t* q = stts.p + 8;
      for (uint32_t e = 0; e < ne && q + 8 <= stts.e; e++, q += 8) { uint32_t c = be32(q), dl = be32(q + 4); for (uint32_t j = 0; j < c && k < ns; j++) s->dur[k++] = (uint32_t)((uint64_t)dl * 1000 / s->ts); } }
    { uint32_t nc = be32(stco.p + 4), nsc = be32(stsc.p + 4), k = 0;
      for (uint32_t e = 0; e < nsc && k < ns; e++) {
          const uint8_t* q = stsc.p + 8 + e * 12; if (q + 12 > stsc.e) break;
          uint32_t first = be32(q), per = be32(q + 4), last = (e + 1 < nsc) ? be32(q + 12) : nc + 1;
          for (uint32_t c = first; c < last && c <= nc && k < ns; c++) {
              uint64_t off = co64 ? be64(stco.p + 8 + (c - 1) * 8) : be32(stco.p + 8 + (c - 1) * 4);
              for (uint32_t j = 0; j < per && k < ns; j++) { s->pos[k] = off; off += s->gr[k]; k++; }
          } } if (k < ns) return 0; }
    return 1;
}
static void spur_frei(struct spur* s) { if (s->gr) V_FREE(s->gr); if (s->pos) V_FREE(s->pos); if (s->dur) V_FREE(s->dur); s->gr = 0; s->pos = 0; s->dur = 0; }

void avif_frei(avif_t* a) {
    if (!a) return;
    if (a->ctx) av1_frei(a->ctx);
    if (a->ctxa) av1_frei(a->ctxa);
    for (int i = 0; i < 2; i++) spur_frei(&a->sp[i]);
    if (a->kachel) V_FREE(a->kachel);
    V_FREE(a);
}
void avif_masse(const avif_t* a, int* w, int* h, int* an, int* fr) { *w = a->w; *h = a->h; *an = a->anim; *fr = a->nfr; }

int avif_erkennen(const uint8_t* d, uint32_t n) {
    if (n < 16 || be32(d + 4) != FCC('f','t','y','p')) return 0;
    uint32_t sz = be32(d); if (sz > n) sz = n;
    for (uint32_t o = 8; o + 4 <= sz; o += (o == 8 ? 8 : 4)) { uint32_t t = be32(d + o); if (t == FCC('a','v','i','f') || t == FCC('a','v','i','s')) return 1; }
    return 0;
}

avif_t* avif_neu(const uint8_t* d, uint32_t n) {
    g_fehler = "";
    if (!avif_erkennen(d, n)) { fail("AVIF: kein AVIF"); return 0; }
    avif_t* a = (avif_t*)V_ALLOC(sizeof *a); if (!a) { fail("AVIF: zu wenig Speicher"); return 0; }
    a->d = d; a->n = n; a->matrix = 6;
    const uint8_t* c = d; struct box b, meta = { 0, 0, 0 }, moov = { 0, 0, 0 }; int hat_meta = 0, hat_moov = 0;
    int avis = be32(d + 8) == FCC('a','v','i','s');
    while (box_next(&c, d + n, &b)) { if (b.typ == FCC('m','e','t','a')) { meta = b; hat_meta = 1; } else if (b.typ == FCC('m','o','o','v')) { moov = b; hat_moov = 1; } }
    if (hat_moov && avis) {
        const uint8_t* q = moov.p; struct box tb;
        while (box_next(&q, moov.e, &tb)) if (tb.typ == FCC('t','r','a','k') && a->nsp < 2) { if (spur_lesen(a, &tb, &a->sp[a->nsp])) a->nsp++; else spur_frei(&a->sp[a->nsp]); }
        a->spf = -1; a->spa = -1;
        for (int i = 0; i < a->nsp; i++) { if (a->sp[i].auxl) a->spa = i; else if (a->spf < 0) a->spf = i; }
        if (a->spf >= 0) {
            struct spur* f = &a->sp[a->spf];
            a->anim = f->n > 1; a->nfr = f->n; a->w = f->w; a->h = f->h;
            if (a->spa >= 0 && a->sp[a->spa].n != f->n) a->spa = -1;
            if (a->w > 0 && a->h > 0 && (int64_t)a->w * a->h <= 64 * 1024 * 1024) { a->ctx = av1_neu(); if (a->spa >= 0) a->ctxa = av1_neu(); if (a->ctx) { return a; } }
        }
        for (int i = 0; i < 2; i++) spur_frei(&a->sp[i]);
        memset(a->sp, 0, sizeof a->sp); a->nsp = 0; a->anim = 0;
    }
    if (!hat_meta) { avif_frei(a); fail("AVIF: keine Bilddaten"); return 0; }
    parse_meta(a, &meta);
    struct item* prim = item_find(a, a->prim);
    if (!prim) { avif_frei(a); fail("AVIF: kein Hauptbild"); return 0; }
    struct item* ref = prim;
    if (prim->typ == FCC('g','r','i','d') && prim->ndimg > 0) { struct item* k = item_find(a, prim->dimg[0]); if (k) { ref = k; } }
    /* Masse aus ispe des Hauptbildes (nach Transformationen entscheidet die Dekodierung) */
    const struct prop* ispe = item_prop(a, prim, FCC('i','s','p','e'));
    if (!ispe || ispe->e - ispe->p < 12) { avif_frei(a); fail("AVIF: ispe fehlt"); return 0; }
    int w = (int)be32(ispe->p + 4), h = (int)be32(ispe->p + 8);
    for (int i = 0; i < prim->nprop; i++) { int k = prim->prop[i]; if (k >= 1 && k <= a->npr) {
        const struct prop* p = &a->pr[k - 1];
        if (p->typ == FCC('i','r','o','t') && p->e - p->p >= 1 && (p->p[0] & 1)) { int t = w; w = h; h = t; }
        else if (p->typ == FCC('c','l','a','p') && p->e - p->p >= 32 && be32(p->p + 4) && be32(p->p + 12)) { w = (int)(be32(p->p) / be32(p->p + 4)); h = (int)(be32(p->p + 8) / be32(p->p + 12)); }
    } }
    (void)ref;
    if (w < 1 || h < 1 || (int64_t)w * h > 64 * 1024 * 1024) { avif_frei(a); fail("AVIF: Bildgroesse ungueltig"); return 0; }
    a->w = w; a->h = h; a->nfr = 1; a->anim = 0;
    return a;
}

int avif_kopf(const uint8_t* d, uint32_t n, int* w, int* h, int* an) {
    if (!avif_erkennen(d, n)) return 0;
    avif_t* a = avif_neu(d, n); if (!a) return 0;
    *w = a->w; *h = a->h; *an = a->anim; avif_frei(a); return 1;
}

int avif_naechstes(avif_t* a, uint32_t* out, int* dauer) {
    size_t tot = (size_t)a->w * a->h;
    if (dauer) *dauer = 0;
    if (!a->anim) {
        struct item* prim = item_find(a, a->prim); int w = 0, h = 0;
        uint32_t* px = item_argb(a, prim, &w, &h, 0); if (!px) return 0;
        alpha_item_anwenden(a, prim, px, w, h);
        px = transformieren(a, prim, px, &w, &h);
        if (w != a->w || h != a->h) { V_FREE(px); return fail("AVIF: Groesse weicht ab"); }
        memcpy(out, px, tot * 4); V_FREE(px); return 1;
    }
    struct spur* f = &a->sp[a->spf]; int i = a->nxt;
    if (i == 0 && a->cur > 0) { av1_zuruecksetzen(a->ctx); if (a->ctxa) av1_zuruecksetzen(a->ctxa); }
    if (i == 0 && a->cur == 0) {
        if (f->av1c && f->av1c_n > 4) av1_konfig(a->ctx, f->av1c + 4, f->av1c_n - 4);
        if (a->ctxa && a->sp[a->spa].av1c && a->sp[a->spa].av1c_n > 4) av1_konfig(a->ctxa, a->sp[a->spa].av1c + 4, a->sp[a->spa].av1c_n - 4);
    }
    if (f->pos[i] > a->n || f->gr[i] > a->n - f->pos[i]) return fail("AVIF: Bilddaten fehlen");
    int r = av1_sample(a->ctx, a->d + f->pos[i], (int)f->gr[i]);
    struct av1_bild b;
    if (r != 0 || !av1_ausgabe(a->ctx, &b)) { if (!a->kachel) return fail("AVIF: AV1-Dekodierfehler"); memcpy(out, a->kachel, tot * 4); }
    else {
        if (b.breite != a->w || b.hoehe != a->h) return fail("AVIF: Groesse weicht ab");
        yuv_nach_argb(&b, a->matrix, a->full, out);
        if (a->ctxa) {
            struct spur* sa = &a->sp[a->spa];
            if (sa->pos[i] <= a->n && sa->gr[i] <= a->n - sa->pos[i] && av1_sample(a->ctxa, a->d + sa->pos[i], (int)sa->gr[i]) == 0) { struct av1_bild ab; if (av1_ausgabe(a->ctxa, &ab)) alpha_setzen(&ab, 1, out, a->w, a->h); }
        }
        if (!a->kachel) a->kachel = (uint32_t*)V_ALLOC(tot * 4);
        if (a->kachel) memcpy(a->kachel, out, tot * 4);
    }
    if (dauer) *dauer = (int)f->dur[i];
    a->nxt++; if (a->nxt >= f->n) { a->nxt = 0; a->cur++; }
    return 1;
}

#ifdef AVIF_HOST
int main(int argc, char** argv) {
    FILE* fp = fopen(argv[1], "rb"); if (!fp) return 2; fseek(fp, 0, SEEK_END); long n = ftell(fp); fseek(fp, 0, SEEK_SET);
    uint8_t* d = malloc(n); if (fread(d, 1, n, fp) != (size_t)n) return 2; fclose(fp);
    avif_t* a = avif_neu(d, (uint32_t)n); if (!a) { fprintf(stderr, "avif_neu: %s\n", avif_fehler()); return 1; }
    int bw, bh, an, nf; avif_masse(a, &bw, &bh, &an, &nf);
    uint32_t* cv = malloc((size_t)bw * bh * 4);
    FILE* o = fopen(argv[2], "wb"); fprintf(o, "%d %d %d\n", bw, bh, nf);
    for (int i = 0; i < nf; i++) { int dau = 0; if (!avif_naechstes(a, cv, &dau)) { fprintf(stderr, "Bild %d: %s\n", i, avif_fehler()); return 1; } fwrite(&dau, 4, 1, o); fwrite(cv, 4, (size_t)bw * bh, o); }
    fclose(o); return 0;
}
#endif
