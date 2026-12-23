/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#ifndef PDF_GLYPH_H
#define PDF_GLYPH_H
/*
 * pdf_glyph.h — Glyphenumrisse aus Schriftprogrammen (Header-only, ohne libc).
 *   TrueType (glyf, auch Verbundglyphen), OpenType/CFF (Type 2), CFF/CID, Type 1 (eexec, Subrs, Flex, seac)
 * Alle Umrisse landen als rpath in Schrifteinheiten (y nach oben).
 */
#include <stdint.h>
#include <stddef.h>
#include "pdf_raster.h"
#include "pdf_daten.h"

typedef void* (*pg_alloc_fn)(void* ctx, size_t n);

static inline uint32_t pg_u16(const uint8_t* p) { return ((uint32_t)p[0] << 8) | p[1]; }
static inline int32_t pg_s16(const uint8_t* p) { return (int16_t)pg_u16(p); }
static inline uint32_t pg_u32(const uint8_t* p) { return (pg_u16(p) << 16) | pg_u16(p + 2); }
static inline int pg_streq(const char* a, const char* b) { while (*a && *a == *b) { a++; b++; } return *a == *b; }
static inline int pg_slen(const char* s) { int n = 0; while (s[n]) n++; return n; }

/* Name -> Unicode (AGL, uniXXXX, uXXXX[XX], Suffix nach '.', Ligaturen mit '_' -> erstes Zeichen) */
static int pg_agl_suche(const char* n, int len) {
    int lo = 0, hi = PDF_AGL_N - 1;
    while (lo <= hi) {
        int mid = (lo + hi) >> 1;
        const char* q = pdf_agl_pool + pdf_agl_off[mid];
        int i = 0; while (i < len && q[i] && q[i] == n[i]) i++;
        int c = (i == len) ? (q[i] ? -1 : 0) : ((unsigned char)n[i] - (unsigned char)q[i]);
        if (c == 0) return (int)pdf_agl_uni[mid];
        if (c < 0) hi = mid - 1; else lo = mid + 1;
    }
    return -1;
}
static int pg_hexv(char c) { if (c >= '0' && c <= '9') return c - '0'; if (c >= 'A' && c <= 'F') return c - 'A' + 10; if (c >= 'a' && c <= 'f') return c - 'a' + 10; return -1; }
static int pg_name_unicode(const char* n) {
    if (!n || !n[0]) return -1;
    int len = 0; while (n[len] && n[len] != '.') len++;
    if (len == 0) return -1;
    { int ul = 0; while (ul < len && n[ul] != '_') ul++; len = ul; }
    int r = pg_agl_suche(n, len);
    if (r >= 0) return r;
    if (len >= 7 && n[0] == 'u' && n[1] == 'n' && n[2] == 'i') {
        int v = 0, ok = 1;
        for (int i = 3; i < 7; i++) { int h = pg_hexv(n[i]); if (h < 0) { ok = 0; break; } v = v * 16 + h; }
        if (ok) return v;
    }
    if (len >= 5 && len <= 7 && n[0] == 'u') {
        int v = 0, ok = 1;
        for (int i = 1; i < len; i++) { int h = pg_hexv(n[i]); if (h < 0) { ok = 0; break; } v = v * 16 + h; }
        if (ok) return v;
    }
    return -1;
}

/* ═════════════════════ TrueType / OpenType ═════════════════════ */
typedef struct {
    const uint8_t* d; uint32_t n;
    uint32_t head, maxp, hhea, hmtx, loca, glyf, cmap, post, cff;
    uint32_t glyf_len, loca_len, hmtx_len, post_len, cff_len;
    int upem, locfmt, nglyphs, nhm;
    uint32_t cm_win_uni, cm_win_sym, cm_mac, cm_uni, cm_ucs4;   /* Teiltabellen-Offsets (relativ zum Anfang der Datei) */
    int ok;
} pg_tt;

static int pg_tt_tabelle(const uint8_t* d, uint32_t n, uint32_t base, int nt, const char* tag, uint32_t* off, uint32_t* len) {
    for (int i = 0; i < nt; i++) {
        uint32_t e = base + 12 + (uint32_t)i * 16;
        if (e + 16 > n) return 0;
        if (d[e] == (uint8_t)tag[0] && d[e + 1] == (uint8_t)tag[1] && d[e + 2] == (uint8_t)tag[2] && d[e + 3] == (uint8_t)tag[3]) {
            uint32_t o = pg_u32(d + e + 8), l = pg_u32(d + e + 12);
            if (o > n) return 0;
            if (l > n - o) l = n - o;
            *off = o; *len = l; return 1;
        }
    }
    return 0;
}
static int pg_tt_open(pg_tt* t, const uint8_t* d, uint32_t n) {
    uint8_t* z = (uint8_t*)t; for (size_t i = 0; i < sizeof *t; i++) z[i] = 0;
    t->d = d; t->n = n;
    if (n < 12) return 0;
    uint32_t base = 0;
    if (d[0] == 't' && d[1] == 't' && d[2] == 'c' && d[3] == 'f') { if (n < 16) return 0; base = pg_u32(d + 12); if (base + 12 > n) return 0; }
    uint32_t ver = pg_u32(d + base);
    if (!(ver == 0x00010000 || ver == 0x74727565 || ver == 0x4F54544F || ver == 0x74797031)) return 0;
    int nt = (int)pg_u16(d + base + 4);
    uint32_t l;
    pg_tt_tabelle(d, n, base, nt, "head", &t->head, &l);
    pg_tt_tabelle(d, n, base, nt, "maxp", &t->maxp, &l);
    pg_tt_tabelle(d, n, base, nt, "hhea", &t->hhea, &l);
    pg_tt_tabelle(d, n, base, nt, "hmtx", &t->hmtx, &t->hmtx_len);
    pg_tt_tabelle(d, n, base, nt, "loca", &t->loca, &t->loca_len);
    pg_tt_tabelle(d, n, base, nt, "glyf", &t->glyf, &t->glyf_len);
    pg_tt_tabelle(d, n, base, nt, "cmap", &t->cmap, &l);
    pg_tt_tabelle(d, n, base, nt, "post", &t->post, &t->post_len);
    pg_tt_tabelle(d, n, base, nt, "CFF ", &t->cff, &t->cff_len);
    t->upem = 1000; t->locfmt = 0;
    if (t->head && t->head + 54 <= n) { t->upem = (int)pg_u16(d + t->head + 18); t->locfmt = (int)pg_s16(d + t->head + 50); if (t->upem < 16 || t->upem > 16384) t->upem = 1000; }
    if (t->maxp && t->maxp + 6 <= n) t->nglyphs = (int)pg_u16(d + t->maxp + 4);
    if (t->hhea && t->hhea + 36 <= n) t->nhm = (int)pg_u16(d + t->hhea + 34);
    if (t->nglyphs == 0 && t->loca) t->nglyphs = (int)(t->loca_len / (t->locfmt ? 4 : 2)) - 1;
    if (t->cmap && t->cmap + 4 <= n) {
        int ns = (int)pg_u16(d + t->cmap + 2);
        for (int i = 0; i < ns; i++) {
            uint32_t e = t->cmap + 4 + (uint32_t)i * 8;
            if (e + 8 > n) break;
            uint32_t pl = pg_u16(d + e), en = pg_u16(d + e + 2), so = t->cmap + pg_u32(d + e + 4);
            if (so + 6 > n) continue;
            if (pl == 3 && en == 1) t->cm_win_uni = so;
            else if (pl == 3 && en == 0) t->cm_win_sym = so;
            else if (pl == 3 && en == 10) t->cm_ucs4 = so;
            else if (pl == 1 && en == 0) t->cm_mac = so;
            else if (pl == 0 && !t->cm_uni) t->cm_uni = so;
        }
        if (!t->cm_ucs4 && t->cm_uni) { /* Unicode-Plattform 0 gilt als Unicode */ }
    }
    t->ok = ((t->glyf && t->loca) || t->cff) ? 1 : 0;
    return t->ok;
}
static int pg_tt_cmap_suche(const pg_tt* t, uint32_t so, uint32_t code) {
    const uint8_t* d = t->d; uint32_t n = t->n;
    if (!so || so + 6 > n) return 0;
    uint32_t fmt = pg_u16(d + so);
    if (fmt == 0) { if (code < 256 && so + 6 + code < n) return d[so + 6 + code]; return 0; }
    if (fmt == 4) {
        uint32_t segx2 = pg_u16(d + so + 6);
        if (code > 0xFFFF) return 0;
        uint32_t endp = so + 14, startp = endp + segx2 + 2, deltap = startp + segx2, rangep = deltap + segx2;
        if (rangep + segx2 > n) return 0;
        uint32_t lo = 0, hi = segx2 / 2;
        while (lo < hi) {
            uint32_t mid = (lo + hi) / 2;
            uint32_t e = pg_u16(d + endp + mid * 2);
            if (code > e) lo = mid + 1; else hi = mid;
        }
        if (lo >= segx2 / 2) return 0;
        uint32_t st = pg_u16(d + startp + lo * 2);
        if (code < st) return 0;
        uint32_t delta = pg_u16(d + deltap + lo * 2), ro = pg_u16(d + rangep + lo * 2);
        if (ro == 0) return (int)((code + delta) & 0xFFFF);
        uint32_t gp = rangep + lo * 2 + ro + (code - st) * 2;
        if (gp + 2 > n) return 0;
        uint32_t g = pg_u16(d + gp);
        if (g == 0) return 0;
        return (int)((g + delta) & 0xFFFF);
    }
    if (fmt == 6) {
        uint32_t first = pg_u16(d + so + 6), cnt = pg_u16(d + so + 8);
        if (code < first || code >= first + cnt) return 0;
        uint32_t p = so + 10 + (code - first) * 2; if (p + 2 > n) return 0;
        return (int)pg_u16(d + p);
    }
    if (fmt == 12 || fmt == 13) {
        if (so + 16 > n) return 0;
        uint32_t ng = pg_u32(d + so + 12);
        uint32_t lo = 0, hi = ng;
        while (lo < hi) {
            uint32_t mid = (lo + hi) / 2; uint32_t g = so + 16 + mid * 12;
            if (g + 12 > n) return 0;
            uint32_t s = pg_u32(d + g), e = pg_u32(d + g + 4);
            if (code < s) hi = mid; else if (code > e) lo = mid + 1;
            else return (int)(fmt == 12 ? pg_u32(d + g + 8) + (code - s) : pg_u32(d + g + 8));
        }
        return 0;
    }
    if (fmt == 2) {   /* High-Byte-Zuordnung (CJK): nur Ein-Byte-Codes */
        if (code < 256) { uint32_t k = pg_u16(d + so + 6 + code * 2); if (k == 0) { uint32_t sh = so + 6 + 512; if (sh + 8 > n) return 0; uint32_t first = pg_u16(d + sh), cnt = pg_u16(d + sh + 2), delta = pg_u16(d + sh + 4), ro = pg_u16(d + sh + 6);
            if (code < first || code >= first + cnt) return 0; uint32_t gp = sh + 6 + ro + (code - first) * 2; if (gp + 2 > n) return 0; uint32_t g = pg_u16(d + gp); return g ? (int)((g + delta) & 0xFFFF) : 0; } }
        return 0;
    }
    return 0;
}
static int pg_tt_unicode_gid(const pg_tt* t, uint32_t u) {
    int g = 0;
    if (t->cm_ucs4) g = pg_tt_cmap_suche(t, t->cm_ucs4, u);
    if (!g && t->cm_win_uni) g = pg_tt_cmap_suche(t, t->cm_win_uni, u);
    if (!g && t->cm_uni) g = pg_tt_cmap_suche(t, t->cm_uni, u);
    return g;
}
static int pg_tt_adv(const pg_tt* t, int gid) {
    if (!t->hmtx || t->nhm <= 0) return t->upem;
    int i = gid < t->nhm ? gid : t->nhm - 1;
    uint32_t p = t->hmtx + (uint32_t)i * 4;
    if (p + 2 > t->n) return t->upem;
    return (int)pg_u16(t->d + p);
}
/* Glyphname -> gid ueber post (Format 2) */
static const char* pg_tt_postname(const pg_tt* t, int gid, int* len, int* ok) {
    *ok = 0; *len = 0;
    if (!t->post || t->post_len < 34) return 0;
    const uint8_t* p = t->d + t->post;
    uint32_t fmt = pg_u32(p);
    if (fmt == 0x00010000) { if (gid < 258) { *ok = 1; const char* s = pdf_mac_glyphnamen[gid]; *len = pg_slen(s); return s; } return 0; }
    if (fmt != 0x00020000) return 0;
    uint32_t ng = pg_u16(p + 32);
    if ((uint32_t)gid >= ng || 34 + (uint32_t)gid * 2 + 2 > t->post_len) return 0;
    uint32_t idx = pg_u16(p + 34 + (uint32_t)gid * 2);
    if (idx < 258) { *ok = 1; const char* s = pdf_mac_glyphnamen[idx]; *len = pg_slen(s); return s; }
    idx -= 258;
    uint32_t q = 34 + ng * 2;
    for (uint32_t i = 0; q < t->post_len; i++) {
        uint32_t l = p[q];
        if (i == idx) { if (q + 1 + l > t->post_len) return 0; *ok = 1; *len = (int)l; return (const char*)(p + q + 1); }
        q += 1 + l;
    }
    return 0;
}
static int pg_tt_name_gid(const pg_tt* t, const char* name) {
    int nl = pg_slen(name);
    if (!t->post) return 0;
    int lim = t->nglyphs < 30000 ? t->nglyphs : 30000;
    for (int g = 0; g < lim; g++) {
        int l, ok; const char* s = pg_tt_postname(t, g, &l, &ok);
        if (!ok || l != nl) continue;
        int i = 0; while (i < l && s[i] == name[i]) i++;
        if (i == l) return g;
    }
    return 0;
}

#define PG_TT_MAXPT 6000
static int32_t pg_tt_px[PG_TT_MAXPT], pg_tt_py[PG_TT_MAXPT];
static uint8_t pg_tt_pf[PG_TT_MAXPT];
static uint16_t pg_tt_pend[512];

static int pg_tt_glyfspan(const pg_tt* t, int gid, uint32_t* off, uint32_t* len) {
    if (gid < 0 || gid >= t->nglyphs) return 0;
    uint32_t a, b;
    if (t->locfmt) {
        if ((uint32_t)gid * 4 + 8 > t->loca_len) return 0;
        a = pg_u32(t->d + t->loca + (uint32_t)gid * 4); b = pg_u32(t->d + t->loca + (uint32_t)gid * 4 + 4);
    } else {
        if ((uint32_t)gid * 2 + 4 > t->loca_len) return 0;
        a = pg_u16(t->d + t->loca + (uint32_t)gid * 2) * 2; b = pg_u16(t->d + t->loca + (uint32_t)gid * 2 + 2) * 2;
    }
    if (b <= a || a >= t->glyf_len) return 0;
    if (b > t->glyf_len) b = t->glyf_len;
    *off = t->glyf + a; *len = b - a; return 1;
}
static void pg_tt_emit(rpath* out, const pm_t* m, int np, int nc) {
    int start = 0;
    for (int c = 0; c < nc; c++) {
        int end = pg_tt_pend[c];
        if (end >= np || end < start) break;
        int cnt = end - start + 1;
        if (cnt >= 2) {
            double X[3], Y[3]; (void)X; (void)Y;
            /* Startpunkt bestimmen */
            int first = start; double sx, sy; int fi = -1;
            for (int i = 0; i < cnt; i++) if (pg_tt_pf[start + i] & 1) { fi = i; break; }
            double px, py; (void)first;
            if (fi >= 0) { pm_pt(m, pg_tt_px[start + fi], pg_tt_py[start + fi], &sx, &sy); fi = fi; }
            else {   /* alle Punkte neben der Kurve: Mitte zwischen erstem und letztem */
                double ax, ay, bx, by;
                pm_pt(m, pg_tt_px[start], pg_tt_py[start], &ax, &ay); pm_pt(m, pg_tt_px[end], pg_tt_py[end], &bx, &by);
                sx = (ax + bx) / 2; sy = (ay + by) / 2; fi = -1;
            }
            rp_move(out, sx, sy);
            px = sx; py = sy; (void)px; (void)py;
            int i0 = (fi >= 0) ? fi + 1 : 0, total = (fi >= 0) ? cnt - 1 : cnt;
            double cx = 0, cy = 0; int hat_off = 0;
            for (int k = 0; k <= total; k++) {
                int idx = start + ((i0 + k) % cnt);
                int endpunkt = (k == total);
                double x, y; uint8_t on;
                if (endpunkt) { x = sx; y = sy; on = 1; }
                else { pm_pt(m, pg_tt_px[idx], pg_tt_py[idx], &x, &y); on = pg_tt_pf[idx] & 1; }
                if (on) {
                    if (hat_off) { rp_quad(out, cx, cy, x, y); hat_off = 0; }
                    else if (!endpunkt) rp_line(out, x, y);
                } else {
                    if (hat_off) { double mx = (cx + x) / 2, my = (cy + y) / 2; rp_quad(out, cx, cy, mx, my); }
                    cx = x; cy = y; hat_off = 1;
                }
            }
            rp_close(out);
        }
        start = end + 1;
    }
}
static int pg_tt_glyph(const pg_tt* t, int gid, const pm_t* xf, rpath* out, int depth) {
    uint32_t off, len;
    if (depth > 6 || !pg_tt_glyfspan(t, gid, &off, &len)) return 0;
    if (len < 10) return 0;
    const uint8_t* g = t->d + off;
    int nc = pg_s16(g);
    if (nc >= 0) {
        if (nc > 512) return 0;
        uint32_t p = 10; int np = 0;
        if (nc == 0) return 1;
        if (p + (uint32_t)nc * 2 + 2 > len) return 0;
        for (int i = 0; i < nc; i++) pg_tt_pend[i] = (uint16_t)pg_u16(g + p + (uint32_t)i * 2);
        np = pg_tt_pend[nc - 1] + 1;
        if (np > PG_TT_MAXPT) return 0;
        p += (uint32_t)nc * 2;
        uint32_t il = pg_u16(g + p); p += 2 + il;
        if (p > len) return 0;
        for (int i = 0; i < np;) {
            if (p >= len) return 0;
            uint8_t f = g[p++]; pg_tt_pf[i++] = f;
            if (f & 8) { if (p >= len) return 0; int r = g[p++]; while (r-- > 0 && i < np) pg_tt_pf[i++] = f; }
        }
        int v = 0;
        for (int i = 0; i < np; i++) {
            uint8_t f = pg_tt_pf[i];
            if (f & 2) { if (p >= len) return 0; int dx = g[p++]; v += (f & 16) ? dx : -dx; }
            else if (!(f & 16)) { if (p + 2 > len) return 0; v += pg_s16(g + p); p += 2; }
            pg_tt_px[i] = v;
        }
        v = 0;
        for (int i = 0; i < np; i++) {
            uint8_t f = pg_tt_pf[i];
            if (f & 4) { if (p >= len) return 0; int dy = g[p++]; v += (f & 32) ? dy : -dy; }
            else if (!(f & 32)) { if (p + 2 > len) return 0; v += pg_s16(g + p); p += 2; }
            pg_tt_py[i] = v;
        }
        pg_tt_emit(out, xf, np, nc);
        return 1;
    }
    /* Verbundglyph */
    uint32_t p = 10; int more = 1, cnt = 0;
    while (more && cnt++ < 64) {
        if (p + 4 > len) return 1;
        uint32_t fl = pg_u16(g + p), ci = pg_u16(g + p + 2); p += 4;
        double dx = 0, dy = 0;
        if (fl & 1) { if (p + 4 > len) return 1; if (fl & 2) { dx = pg_s16(g + p); dy = pg_s16(g + p + 2); } p += 4; }
        else { if (p + 2 > len) return 1; if (fl & 2) { dx = (int8_t)g[p]; dy = (int8_t)g[p + 1]; } p += 2; }
        double a = 1, b = 0, c = 0, d = 1;
        if (fl & 8) { if (p + 2 > len) return 1; a = d = pg_s16(g + p) / 16384.0; p += 2; }
        else if (fl & 0x40) { if (p + 4 > len) return 1; a = pg_s16(g + p) / 16384.0; d = pg_s16(g + p + 2) / 16384.0; p += 4; }
        else if (fl & 0x80) { if (p + 8 > len) return 1; a = pg_s16(g + p) / 16384.0; b = pg_s16(g + p + 2) / 16384.0; c = pg_s16(g + p + 4) / 16384.0; d = pg_s16(g + p + 6) / 16384.0; p += 8; }
        pm_t cm = pm_make(a, b, c, d, dx, dy);
        pm_t tot = pm_mul(cm, *xf);
        pg_tt_glyph(t, (int)ci, &tot, out, depth + 1);
        more = (fl & 0x20) != 0;
    }
    return 1;
}

/* ═════════════════════ CFF ═════════════════════ */
typedef struct { uint32_t count, offsize, offs, data; int ok; } pg_idx;
typedef struct {
    pg_idx subrs; double dw, nw; int has_subrs; pm_t fm; int has_fm;
} pg_priv;
typedef struct {
    const uint8_t* d; uint32_t n;
    pg_idx top, strs, gsub, cs;
    uint32_t charset_off, enc_off, fdsel_off; int fdsel_fmt;
    int nglyphs, is_cid;
    uint16_t* sid;          /* gid -> SID/CID */
    uint16_t* cid2gid; int cid_max;
    pg_priv priv[64]; int nfd;
    uint8_t* fdmap;         /* gid -> fd (nur CID) */
    pm_t fm; int has_fm;
    int ok;
} pg_cff;

static pg_idx pg_idx_lies(const uint8_t* d, uint32_t n, uint32_t p, uint32_t* ende) {
    pg_idx x; x.ok = 0; x.count = 0; x.offsize = 0; x.offs = 0; x.data = 0;
    if (p + 2 > n) { *ende = p; return x; }
    x.count = pg_u16(d + p);
    if (x.count == 0) { x.ok = 1; *ende = p + 2; return x; }
    if (p + 3 > n) { *ende = p; return x; }
    x.offsize = d[p + 2];
    if (x.offsize < 1 || x.offsize > 4) { *ende = p; return x; }
    x.offs = p + 3;
    uint64_t dataBase = (uint64_t)x.offs + (uint64_t)(x.count + 1) * x.offsize - 1;
    if (dataBase > n) { *ende = p; return x; }
    x.data = (uint32_t)dataBase;
    uint32_t last = 0; const uint8_t* q = d + x.offs + (size_t)x.count * x.offsize;
    for (uint32_t i = 0; i < x.offsize; i++) last = (last << 8) | q[i];
    uint64_t e = dataBase + last;
    *ende = e > n ? n : (uint32_t)e;
    x.ok = 1; return x;
}
static uint32_t pg_idx_off(const pg_cff* f, const pg_idx* x, uint32_t i) {
    const uint8_t* q = f->d + x->offs + (size_t)i * x->offsize; uint32_t v = 0;
    for (uint32_t k = 0; k < x->offsize; k++) v = (v << 8) | q[k]; return v;
}
static int pg_idx_get(const pg_cff* f, const pg_idx* x, uint32_t i, const uint8_t** p, uint32_t* l) {
    if (!x->ok || i >= x->count) return 0;
    uint32_t a = pg_idx_off(f, x, i), b = pg_idx_off(f, x, i + 1);
    if (b < a) return 0;
    uint64_t pa = (uint64_t)x->data + a, pb = (uint64_t)x->data + b;
    if (pb > f->n || pa > pb) return 0;
    *p = f->d + pa; *l = (uint32_t)(pb - pa); return 1;
}
/* DICT lesen: ruft fn(op, args, nargs) */
typedef void (*pg_dict_fn)(void* ud, int op, const double* a, int na);
static void pg_dict_lies(const uint8_t* p, uint32_t len, pg_dict_fn fn, void* ud) {
    double a[48]; int na = 0; uint32_t i = 0;
    while (i < len) {
        int b = p[i++];
        if (b <= 21) { int op = b; if (b == 12) { if (i >= len) break; op = 0x0C00 | p[i++]; } fn(ud, op, a, na); na = 0; }
        else if (b == 28) { if (i + 2 > len) break; if (na < 48) a[na++] = (int16_t)pg_u16(p + i); i += 2; }
        else if (b == 29) { if (i + 4 > len) break; if (na < 48) a[na++] = (int32_t)pg_u32(p + i); i += 4; }
        else if (b == 30) {
            double v = 0, fr = 0; int neg = 0, exp = 0, expneg = 0, inf = 0, st = 0; double scale = 1; int done = 0;
            while (i < len && !done) {
                int by = p[i++];
                for (int h = 0; h < 2; h++) {
                    int nb = h ? (by & 15) : (by >> 4);
                    if (nb == 15) { done = 1; break; }
                    if (nb <= 9) { if (st == 0) v = v * 10 + nb; else if (st == 1) { scale /= 10; fr += nb * scale; } else exp = exp * 10 + nb; }
                    else if (nb == 10) st = 1;
                    else if (nb == 11) { st = 2; expneg = 0; }
                    else if (nb == 12) { st = 2; expneg = 1; }
                    else if (nb == 14) neg = 1;
                    else if (nb == 13) { }
                }
            }
            (void)inf;
            double r = v + fr; if (exp) { double m = 1; for (int k = 0; k < exp && k < 40; k++) m *= 10; r = expneg ? r / m : r * m; }
            if (na < 48) a[na++] = neg ? -r : r;
        }
        else if (b >= 32 && b <= 246) { if (na < 48) a[na++] = b - 139; }
        else if (b >= 247 && b <= 250) { if (i >= len) break; if (na < 48) a[na++] = (b - 247) * 256 + p[i] + 108; i++; }
        else if (b >= 251 && b <= 254) { if (i >= len) break; if (na < 48) a[na++] = -(b - 251) * 256 - p[i] - 108; i++; }
        else { }
    }
}
typedef struct { uint32_t charset, enc, cs, priv_size, priv_off, fdarray, fdselect; int is_cid; double fm[6]; int has_fm; } pg_top;
static void pg_top_fn(void* ud, int op, const double* a, int na) {
    pg_top* t = (pg_top*)ud;
    switch (op) {
    case 15: if (na) t->charset = (uint32_t)a[0]; break;
    case 16: if (na) t->enc = (uint32_t)a[0]; break;
    case 17: if (na) t->cs = (uint32_t)a[0]; break;
    case 18: if (na >= 2) { t->priv_size = (uint32_t)a[0]; t->priv_off = (uint32_t)a[1]; } break;
    case 0x0C1E: t->is_cid = 1; break;
    case 0x0C24: if (na) t->fdarray = (uint32_t)a[0]; break;
    case 0x0C25: if (na) t->fdselect = (uint32_t)a[0]; break;
    case 0x0C07: if (na >= 6) { for (int i = 0; i < 6; i++) t->fm[i] = a[i]; t->has_fm = 1; } break;
    }
}
typedef struct { uint32_t subrs; double dw, nw; int has_subrs; } pg_privd;
static void pg_priv_fn(void* ud, int op, const double* a, int na) {
    pg_privd* p = (pg_privd*)ud;
    if (op == 19 && na) { p->subrs = (uint32_t)a[0]; p->has_subrs = 1; }
    else if (op == 20 && na) p->dw = a[0];
    else if (op == 21 && na) p->nw = a[0];
}
static void pg_cff_privat(pg_cff* f, uint32_t size, uint32_t off, pg_priv* out) {
    out->has_subrs = 0; out->dw = 0; out->nw = 0; out->subrs.ok = 0; out->subrs.count = 0;
    if (!size || (uint64_t)off + size > f->n) return;
    pg_privd pd; pd.subrs = 0; pd.dw = 0; pd.nw = 0; pd.has_subrs = 0;
    pg_dict_lies(f->d + off, size, pg_priv_fn, &pd);
    out->dw = pd.dw; out->nw = pd.nw;
    if (pd.has_subrs) { uint32_t e; out->subrs = pg_idx_lies(f->d, f->n, off + pd.subrs, &e); out->has_subrs = out->subrs.ok; }
}
static int pg_cff_open(pg_cff* f, const uint8_t* d, uint32_t n, pg_alloc_fn al, void* alc) {
    uint8_t* z = (uint8_t*)f; for (size_t i = 0; i < sizeof *f; i++) z[i] = 0;
    f->d = d; f->n = n;
    if (n < 4 || d[0] != 1) return 0;
    uint32_t p = d[2], e;
    if (p >= n) return 0;
    pg_idx names = pg_idx_lies(d, n, p, &e); if (!names.ok) return 0;
    f->top = pg_idx_lies(d, n, e, &e); if (!f->top.ok || f->top.count < 1) return 0;
    f->strs = pg_idx_lies(d, n, e, &e); if (!f->strs.ok) return 0;
    f->gsub = pg_idx_lies(d, n, e, &e); if (!f->gsub.ok) return 0;
    const uint8_t* td; uint32_t tl;
    if (!pg_idx_get(f, &f->top, 0, &td, &tl)) return 0;
    pg_top t; { uint8_t* q = (uint8_t*)&t; for (size_t i = 0; i < sizeof t; i++) q[i] = 0; }
    pg_dict_lies(td, tl, pg_top_fn, &t);
    if (!t.cs || t.cs >= n) return 0;
    f->cs = pg_idx_lies(d, n, t.cs, &e); if (!f->cs.ok) return 0;
    f->nglyphs = (int)f->cs.count; f->is_cid = t.is_cid;
    f->charset_off = t.charset; f->enc_off = t.enc; f->has_fm = t.has_fm;
    if (t.has_fm) f->fm = pm_make(t.fm[0], t.fm[1], t.fm[2], t.fm[3], t.fm[4], t.fm[5]); else f->fm = pm_make(0.001, 0, 0, 0.001, 0, 0);
    /* Zeichensatz gid -> SID/CID */
    f->sid = (uint16_t*)al(alc, sizeof(uint16_t) * (size_t)(f->nglyphs + 1));
    if (!f->sid) return 0;
    for (int i = 0; i < f->nglyphs; i++) f->sid[i] = (uint16_t)i;
    if (t.charset > 2 && t.charset < n) {
        uint32_t q = t.charset; int fmt = d[q++]; int g = 1; f->sid[0] = 0;
        if (fmt == 0) { for (; g < f->nglyphs && q + 2 <= n; g++, q += 2) f->sid[g] = (uint16_t)pg_u16(d + q); }
        else if (fmt == 1 || fmt == 2) {
            while (g < f->nglyphs && q + (fmt == 1 ? 3 : 4) <= n) {
                uint32_t first = pg_u16(d + q); q += 2;
                uint32_t left = (fmt == 1) ? d[q] : pg_u16(d + q); q += (fmt == 1) ? 1 : 2;
                for (uint32_t k = 0; k <= left && g < f->nglyphs; k++, g++) f->sid[g] = (uint16_t)(first + k);
            }
        }
    }
    if (f->is_cid) {
        int mx = 0; for (int i = 0; i < f->nglyphs; i++) if (f->sid[i] > mx) mx = f->sid[i];
        f->cid_max = mx;
        f->cid2gid = (uint16_t*)al(alc, sizeof(uint16_t) * (size_t)(mx + 1));
        if (f->cid2gid) { for (int i = 0; i <= mx; i++) f->cid2gid[i] = 0; for (int i = f->nglyphs - 1; i >= 0; i--) f->cid2gid[f->sid[i]] = (uint16_t)i; }
        /* FDArray */
        if (t.fdarray && t.fdarray < n) {
            pg_idx fda = pg_idx_lies(d, n, t.fdarray, &e);
            if (fda.ok) {
                f->nfd = (int)(fda.count > 64 ? 64 : fda.count);
                for (int i = 0; i < f->nfd; i++) {
                    const uint8_t* fd; uint32_t fl;
                    pg_top ft; { uint8_t* q = (uint8_t*)&ft; for (size_t k = 0; k < sizeof ft; k++) q[k] = 0; }
                    if (pg_idx_get(f, &fda, (uint32_t)i, &fd, &fl)) pg_dict_lies(fd, fl, pg_top_fn, &ft);
                    pg_cff_privat(f, ft.priv_size, ft.priv_off, &f->priv[i]);
                    f->priv[i].has_fm = ft.has_fm;
                    if (ft.has_fm) f->priv[i].fm = pm_make(ft.fm[0], ft.fm[1], ft.fm[2], ft.fm[3], ft.fm[4], ft.fm[5]);
                }
            }
        }
        if (f->nfd == 0) f->nfd = 1;
        f->fdmap = (uint8_t*)al(alc, (size_t)f->nglyphs + 1);
        if (f->fdmap) {
            for (int i = 0; i < f->nglyphs; i++) f->fdmap[i] = 0;
            uint32_t q = t.fdselect;
            if (q && q < n) {
                int fmt = d[q++];
                if (fmt == 0) { for (int g = 0; g < f->nglyphs && q + 1 <= n; g++) f->fdmap[g] = d[q++]; }
                else if (fmt == 3 && q + 2 <= n) {
                    uint32_t nr = pg_u16(d + q); q += 2;
                    for (uint32_t r = 0; r < nr && q + 5 <= n; r++, q += 3) {
                        uint32_t first = pg_u16(d + q), fd = d[q + 2], nxt = pg_u16(d + q + 3);
                        for (uint32_t g = first; g < nxt && g < (uint32_t)f->nglyphs; g++) f->fdmap[g] = (uint8_t)fd;
                    }
                }
            }
        }
        if (f->has_fm) { for (int i = 0; i < f->nfd; i++) if (f->priv[i].has_fm) { /* beide: Produkt */ } }
        else { /* Hauptmatrix fehlt: FD-Matrix gilt allein (siehe pg_cff_matrix) */ }
    } else {
        f->nfd = 1;
        pg_cff_privat(f, t.priv_size, t.priv_off, &f->priv[0]);
    }
    f->ok = 1;
    return 1;
}
/* Matrix Glyphraum -> 1-Em-Raum */
static pm_t pg_cff_matrix(const pg_cff* f, int gid) {
    if (f->is_cid && f->fdmap && gid >= 0 && gid < f->nglyphs) {
        int fd = f->fdmap[gid]; if (fd >= f->nfd) fd = 0;
        if (f->priv[fd].has_fm) {
            if (f->has_fm) return pm_mul(f->priv[fd].fm, f->fm);
            return f->priv[fd].fm;
        }
    }
    return f->fm;
}
static const char* pg_cff_sidstr(const pg_cff* f, int sid, int* len) {
    if (sid < 391) { *len = pg_slen(pdf_cff_std[sid]); return pdf_cff_std[sid]; }
    const uint8_t* p; uint32_t l;
    if (!pg_idx_get(f, &f->strs, (uint32_t)(sid - 391), &p, &l)) { *len = 0; return 0; }
    *len = (int)l; return (const char*)p;
}
static int pg_cff_name_gid(const pg_cff* f, const char* name) {
    if (f->is_cid) return 0;
    int nl = pg_slen(name);
    for (int g = 0; g < f->nglyphs; g++) {
        int l; const char* s = pg_cff_sidstr(f, f->sid[g], &l);
        if (!s || l != nl) continue;
        int i = 0; while (i < l && s[i] == name[i]) i++;
        if (i == l) return g;
    }
    return -1;
}
/* eingebaute Kodierung code -> gid (nur benutzerdefinierte; Standard/Expert gibt 0 zurueck) */
static int pg_cff_enc_gid(const pg_cff* f, int code) {
    uint32_t q = f->enc_off;
    if (q <= 1 || q >= f->n) return -1;
    int fmt = f->d[q++]; int base = fmt & 0x7F;
    if (base == 0) {
        int nc = f->d[q++];
        for (int i = 0; i < nc && q < f->n; i++) if (f->d[q++] == code) return i + 1;
    } else if (base == 1) {
        int nr = f->d[q++]; int g = 1;
        for (int i = 0; i < nr && q + 2 <= f->n; i++) {
            int first = f->d[q++], left = f->d[q++];
            if (code >= first && code <= first + left) return g + (code - first);
            g += left + 1;
        }
    }
    if (fmt & 0x80) {   /* Ergaenzungen: code -> SID */
        /* (vereinfacht ignoriert) */
    }
    return -1;
}

typedef struct {
    const pg_cff* f; rpath* out; const pg_priv* pv;
    double st[96]; int nst;
    double x, y; int offen; int nstems; int have_w; double w;
    double tr[32];
    int tiefe; int fertig; int ops; int wset;
} pg_t2;
static int pg_bias(uint32_t n) { return n < 1240 ? 107 : n < 33900 ? 1131 : 32768; }
static void pg_t2_move(pg_t2* s, double dx, double dy) {
    if (s->offen) rp_close(s->out);
    s->x += dx; s->y += dy; rp_move(s->out, s->x, s->y); s->offen = 1;
}
static void pg_t2_line(pg_t2* s, double dx, double dy) {
    if (!s->offen) { rp_move(s->out, s->x, s->y); s->offen = 1; }
    s->x += dx; s->y += dy; rp_line(s->out, s->x, s->y);
}
static void pg_t2_curve(pg_t2* s, double a, double b, double c, double d, double e, double g) {
    if (!s->offen) { rp_move(s->out, s->x, s->y); s->offen = 1; }
    double x1 = s->x + a, y1 = s->y + b, x2 = x1 + c, y2 = y1 + d, x3 = x2 + e, y3 = y2 + g;
    rp_curve(s->out, x1, y1, x2, y2, x3, y3); s->x = x3; s->y = y3;
}
static int pg_t2_run(pg_t2* s, const uint8_t* p, uint32_t len);
static int pg_cff_std_gid(const pg_cff* f, int code) {
    if (code < 0 || code > 255) return -1;
    const char* nm = pdf_enc_standard[code];
    if (!nm[0]) return -1;
    return pg_cff_name_gid(f, nm);
}
static int pg_t2_run(pg_t2* s, const uint8_t* p, uint32_t len) {
    if (s->tiefe > 10 || PDF_STACK_KNAPP()) return 0;
    uint32_t i = 0;
    while (i < len && !s->fertig) {
        if (++s->ops > 200000) { s->fertig = 1; return 0; }
        int b = p[i++];
        if (b >= 32 || b == 28) {
            double v;
            if (b == 28) { if (i + 2 > len) return 0; v = (int16_t)pg_u16(p + i); i += 2; }
            else if (b <= 246) v = b - 139;
            else if (b <= 250) { if (i >= len) return 0; v = (b - 247) * 256 + p[i++] + 108; }
            else if (b <= 254) { if (i >= len) return 0; v = -(b - 251) * 256 - p[i++] - 108; }
            else { if (i + 4 > len) return 0; v = (int32_t)pg_u32(p + i) / 65536.0; i += 4; }
            if (s->nst < 96) s->st[s->nst++] = v;
            continue;
        }
        double* a = s->st; int n = s->nst;
        switch (b) {
        case 1: case 3: case 18: case 23:
            if (!s->have_w && (n & 1)) { s->w = a[0]; s->wset = 1; s->have_w = 1; }
            s->have_w = 1; s->nstems += n / 2; s->nst = 0; break;
        case 19: case 20:
            if (!s->have_w && (n & 1)) { s->w = a[0]; s->wset = 1; }
            s->have_w = 1; s->nstems += n / 2; s->nst = 0;
            i += (uint32_t)((s->nstems + 7) / 8); break;
        case 21:
            if (!s->have_w && n > 2) { s->w = a[0]; s->wset = 1; }
            s->have_w = 1;
            if (n >= 2) pg_t2_move(s, a[n - 2], a[n - 1]);
            s->nst = 0; break;
        case 22:
            if (!s->have_w && n > 1) { s->w = a[0]; s->wset = 1; }
            s->have_w = 1;
            if (n >= 1) pg_t2_move(s, a[n - 1], 0);
            s->nst = 0; break;
        case 4:
            if (!s->have_w && n > 1) { s->w = a[0]; s->wset = 1; }
            s->have_w = 1;
            if (n >= 1) pg_t2_move(s, 0, a[n - 1]);
            s->nst = 0; break;
        case 5: for (int k = 0; k + 1 < n; k += 2) pg_t2_line(s, a[k], a[k + 1]); s->nst = 0; break;
        case 6: case 7: {
            int h = (b == 6);
            for (int k = 0; k < n; k++) { if (h) pg_t2_line(s, a[k], 0); else pg_t2_line(s, 0, a[k]); h = !h; }
            s->nst = 0; break; }
        case 8: for (int k = 0; k + 5 < n; k += 6) pg_t2_curve(s, a[k], a[k + 1], a[k + 2], a[k + 3], a[k + 4], a[k + 5]); s->nst = 0; break;
        case 24: {
            int k = 0;
            for (; k + 7 < n; k += 6) pg_t2_curve(s, a[k], a[k + 1], a[k + 2], a[k + 3], a[k + 4], a[k + 5]);
            if (k + 1 < n) pg_t2_line(s, a[k], a[k + 1]);
            s->nst = 0; break; }
        case 25: {
            int k = 0;
            for (; k + 7 < n; k += 2) pg_t2_line(s, a[k], a[k + 1]);
            if (k + 5 < n) pg_t2_curve(s, a[k], a[k + 1], a[k + 2], a[k + 3], a[k + 4], a[k + 5]);
            s->nst = 0; break; }
        case 26: {
            int k = 0; double dx1 = 0;
            if (n & 1) { dx1 = a[0]; k = 1; }
            for (; k + 3 < n; k += 4) { pg_t2_curve(s, dx1, a[k], a[k + 1], a[k + 2], 0, a[k + 3]); dx1 = 0; }
            s->nst = 0; break; }
        case 27: {
            int k = 0; double dy1 = 0;
            if (n & 1) { dy1 = a[0]; k = 1; }
            for (; k + 3 < n; k += 4) { pg_t2_curve(s, a[k], dy1, a[k + 1], a[k + 2], a[k + 3], 0); dy1 = 0; }
            s->nst = 0; break; }
        case 30: case 31: {
            int k = 0, h = (b == 31);
            while (k + 3 < n) {
                int last = (n - k == 5);
                double ex = last ? a[k + 4] : 0;
                if (h) pg_t2_curve(s, a[k], 0, a[k + 1], a[k + 2], ex, a[k + 3]);
                else pg_t2_curve(s, 0, a[k], a[k + 1], a[k + 2], a[k + 3], ex);
                h = !h; k += 4;
            }
            s->nst = 0; break; }
        case 10: case 29: {
            if (n < 1) return 0;
            const pg_idx* ix = (b == 10) ? (s->pv && s->pv->has_subrs ? &s->pv->subrs : 0) : &s->f->gsub;
            int idx = (int)s->st[--s->nst];
            if (!ix) return 0;
            idx += pg_bias(ix->count);
            const uint8_t* q; uint32_t ql;
            if (idx < 0 || !pg_idx_get(s->f, ix, (uint32_t)idx, &q, &ql)) return 0;
            s->tiefe++; int r = pg_t2_run(s, q, ql); s->tiefe--;
            if (!r) return 0;
            break; }
        case 11: return 1;
        case 14: {
            if (!s->have_w && (n == 1 || n == 5)) { s->w = a[0]; s->wset = 1; s->have_w = 1; }
            if (s->offen) { rp_close(s->out); s->offen = 0; }
            if (n >= 4) {   /* seac: adx ady bchar achar */
                double adx = a[n - 4], ady = a[n - 3]; int bc = (int)a[n - 2], ac = (int)a[n - 1];
                int bg = pg_cff_std_gid(s->f, bc), ag = pg_cff_std_gid(s->f, ac);
                const uint8_t* q; uint32_t ql;
                pg_t2 t = *s; t.nst = 0; t.x = 0; t.y = 0; t.offen = 0; t.nstems = 0; t.have_w = 0; t.fertig = 0; t.tiefe = s->tiefe + 1;
                if (bg >= 0 && pg_idx_get(s->f, &s->f->cs, (uint32_t)bg, &q, &ql)) { pg_t2_run(&t, q, ql); if (t.offen) rp_close(t.out); }
                pg_t2 u = *s; u.nst = 0; u.x = adx; u.y = ady; u.offen = 0; u.nstems = 0; u.have_w = 0; u.fertig = 0; u.tiefe = s->tiefe + 1;
                if (ag >= 0 && pg_idx_get(s->f, &s->f->cs, (uint32_t)ag, &q, &ql)) { pg_t2_run(&u, q, ql); if (u.offen) rp_close(u.out); }
                s->ops = t.ops + u.ops;
            }
            s->nst = 0; s->fertig = 1; return 1; }
        case 12: {
            if (i >= len) return 0;
            int b2 = p[i++];
            switch (b2) {
            case 34: if (n >= 7) { /* hflex */
                pg_t2_curve(s, a[0], 0, a[1], a[2], a[3], 0); pg_t2_curve(s, a[4], 0, a[5], -a[2], a[6], 0); } s->nst = 0; break;
            case 35: if (n >= 12) { pg_t2_curve(s, a[0], a[1], a[2], a[3], a[4], a[5]); pg_t2_curve(s, a[6], a[7], a[8], a[9], a[10], a[11]); } s->nst = 0; break;
            case 36: if (n >= 9) { /* hflex1 */
                pg_t2_curve(s, a[0], a[1], a[2], a[3], a[4], 0); pg_t2_curve(s, a[5], 0, a[6], a[7], a[8], -(a[1] + a[3] + a[7])); } s->nst = 0; break;
            case 37: if (n >= 11) {
                double dx = a[0] + a[2] + a[4] + a[6] + a[8], dy = a[1] + a[3] + a[5] + a[7] + a[9];
                pg_t2_curve(s, a[0], a[1], a[2], a[3], a[4], a[5]);
                if (pm_abs(dx) > pm_abs(dy)) pg_t2_curve(s, a[6], a[7], a[8], a[9], a[10], -dy);
                else pg_t2_curve(s, a[6], a[7], a[8], a[9], -dx, a[10]); } s->nst = 0; break;
            case 3: if (n >= 2) { s->st[n - 2] = (s->st[n - 2] != 0 && s->st[n - 1] != 0); s->nst--; } break;
            case 4: if (n >= 2) { s->st[n - 2] = (s->st[n - 2] != 0 || s->st[n - 1] != 0); s->nst--; } break;
            case 5: if (n >= 1) s->st[n - 1] = (s->st[n - 1] == 0); break;
            case 9: if (n >= 1) s->st[n - 1] = pm_abs(s->st[n - 1]); break;
            case 10: if (n >= 2) { s->st[n - 2] += s->st[n - 1]; s->nst--; } break;
            case 11: if (n >= 2) { s->st[n - 2] -= s->st[n - 1]; s->nst--; } break;
            case 12: if (n >= 2) { s->st[n - 2] = s->st[n - 1] != 0 ? s->st[n - 2] / s->st[n - 1] : 0; s->nst--; } break;
            case 14: if (n >= 1) s->st[n - 1] = -s->st[n - 1]; break;
            case 15: if (n >= 2) { s->st[n - 2] = (s->st[n - 2] == s->st[n - 1]); s->nst--; } break;
            case 18: if (n >= 1) s->nst--; break;
            case 20: if (n >= 2) { int k = (int)s->st[n - 1]; if (k >= 0 && k < 32) s->tr[k] = s->st[n - 2]; s->nst -= 2; } break;
            case 21: if (n >= 1) { int k = (int)s->st[n - 1]; s->st[n - 1] = (k >= 0 && k < 32) ? s->tr[k] : 0; } break;
            case 22: if (n >= 4) { double r = s->st[n - 2] <= s->st[n - 1] ? s->st[n - 4] : s->st[n - 3]; s->nst -= 3; s->st[n - 4] = r; } break;
            case 23: if (n < 96) s->st[s->nst++] = 0.5; break;
            case 24: if (n >= 2) { s->st[n - 2] *= s->st[n - 1]; s->nst--; } break;
            case 26: if (n >= 1) s->st[n - 1] = pm_sqrt(s->st[n - 1]); break;
            case 27: if (n >= 1 && n < 96) { s->st[s->nst++] = s->st[n - 1]; } break;
            case 28: if (n >= 2) { double t = s->st[n - 1]; s->st[n - 1] = s->st[n - 2]; s->st[n - 2] = t; } break;
            case 29: if (n >= 1) { int k = (int)s->st[n - 1]; if (k < 0) k = 0; if (n - 2 - k >= 0) s->st[n - 1] = s->st[n - 2 - k]; } break;
            case 30: if (n >= 2) { int j = (int)s->st[n - 1], N = (int)s->st[n - 2]; s->nst -= 2; n -= 2;
                if (N > 0 && N <= n) { double tmp[96]; j = ((j % N) + N) % N; for (int k = 0; k < N; k++) tmp[(k + j) % N] = s->st[n - N + k]; for (int k = 0; k < N; k++) s->st[n - N + k] = tmp[k]; } } break;
            default: s->nst = 0; break;
            }
            break; }
        default: s->nst = 0; break;
        }
    }
    return 1;
}
/* Glyph (gid) als Umriss; liefert Breite in w (Schrifteinheiten) */
static int pg_cff_glyph(const pg_cff* f, int gid, rpath* out, double* w) {
    const uint8_t* q; uint32_t ql;
    if (gid < 0 || gid >= f->nglyphs || !pg_idx_get(f, &f->cs, (uint32_t)gid, &q, &ql)) return 0;
    int fd = 0; if (f->is_cid && f->fdmap) { fd = f->fdmap[gid]; if (fd >= f->nfd) fd = 0; }
    pg_t2 s; { uint8_t* z = (uint8_t*)&s; for (size_t i = 0; i < sizeof s; i++) z[i] = 0; }
    s.f = f; s.out = out; s.pv = &f->priv[fd];
    pg_t2_run(&s, q, ql);
    if (s.offen) rp_close(out);
    if (w) *w = s.wset ? f->priv[fd].nw + s.w : f->priv[fd].dw;
    return 1;
}

/* ═════════════════════ Type 1 ═════════════════════ */
typedef struct { uint32_t off, len; } pg_t1s;
typedef struct {
    const uint8_t* d;                   /* entschluesselter privater Teil */
    uint32_t n;
    pg_t1s* subr; int nsubr;
    pg_t1s* cs; pg_t1s* csname; int ncs;
    int leniv;
    pm_t fm; int has_fm;
    const char* enc_names[256];         /* eingebaute Kodierung (Zeiger auf Namen im Puffer, nicht terminiert - siehe enc_len) */
    uint8_t enc_len[256]; int enc_std; int enc_custom;
    int ok;
} pg_t1;

static int pg_t1_isws(int c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == 0 || c == 12; }
static int pg_t1_isdelim(int c) { return c == '(' || c == ')' || c == '<' || c == '>' || c == '[' || c == ']' || c == '{' || c == '}' || c == '/' || c == '%'; }
static int pg_t1_find(const uint8_t* d, uint32_t n, const char* w, uint32_t from) {
    int l = pg_slen(w);
    for (uint32_t i = from; i + (uint32_t)l <= n; i++) {
        if (d[i] != (uint8_t)w[0]) continue;
        int k = 1; while (k < l && d[i + k] == (uint8_t)w[k]) k++;
        if (k == l) return (int)i;
    }
    return -1;
}
static void pg_t1_decrypt(const uint8_t* in, uint32_t n, uint8_t* out, uint16_t r) {
    for (uint32_t i = 0; i < n; i++) { uint8_t c = in[i]; out[i] = (uint8_t)(c ^ (r >> 8)); r = (uint16_t)((c + r) * 52845u + 22719u); }
}
/* Zahl ab Position lesen; liefert Position hinter der Zahl, -1 wenn keine */
static int pg_t1_zahl(const uint8_t* d, uint32_t n, uint32_t* p, int* v) {
    uint32_t i = *p; while (i < n && pg_t1_isws(d[i])) i++;
    int neg = 0, got = 0, r = 0;
    if (i < n && (d[i] == '-' || d[i] == '+')) { neg = d[i] == '-'; i++; }
    while (i < n && d[i] >= '0' && d[i] <= '9') { r = r * 10 + (d[i] - '0'); i++; got = 1; }
    if (!got) return 0;
    *v = neg ? -r : r; *p = i; return 1;
}
static int pg_t1_open(pg_t1* t, const uint8_t* in, uint32_t n, uint32_t len1, pg_alloc_fn al, void* alc) {
    uint8_t* z = (uint8_t*)t; for (size_t i = 0; i < sizeof *t; i++) z[i] = 0;
    t->fm = pm_make(0.001, 0, 0, 0.001, 0, 0); t->leniv = 4;
    /* PFB-Segmente entfernen */
    const uint8_t* d = in; uint32_t dn = n;
    if (n > 6 && in[0] == 0x80) {
        uint8_t* buf = (uint8_t*)al(alc, n); if (!buf) return 0;
        uint32_t o = 0, p = 0;
        while (p + 6 <= n && in[p] == 0x80 && in[p + 1] != 3) {
            uint32_t sl = (uint32_t)in[p + 2] | ((uint32_t)in[p + 3] << 8) | ((uint32_t)in[p + 4] << 16) | ((uint32_t)in[p + 5] << 24);
            p += 6; if (sl > n - p) sl = n - p;
            for (uint32_t k = 0; k < sl; k++) buf[o++] = in[p + k];
            p += sl;
        }
        d = buf; dn = o; len1 = 0;
    }
    (void)len1;
    int ee = pg_t1_find(d, dn, "eexec", 0);
    uint32_t clear_end = ee >= 0 ? (uint32_t)ee : dn;
    /* FontMatrix / Encoding im Klartext */
    {
        int fm = pg_t1_find(d, clear_end, "/FontMatrix", 0);
        if (fm >= 0) {
            uint32_t p = (uint32_t)fm + 11; while (p < clear_end && d[p] != '[' && d[p] != '{') p++;
            if (p < clear_end) {
                p++; double v[6]; int k = 0;
                while (k < 6 && p < clear_end) {
                    while (p < clear_end && pg_t1_isws(d[p])) p++;
                    int neg = 0; if (p < clear_end && (d[p] == '-' || d[p] == '+')) { neg = d[p] == '-'; p++; }
                    double x = 0, fr = 0, sc = 1; int got = 0;
                    while (p < clear_end && d[p] >= '0' && d[p] <= '9') { x = x * 10 + (d[p] - '0'); p++; got = 1; }
                    if (p < clear_end && d[p] == '.') { p++; while (p < clear_end && d[p] >= '0' && d[p] <= '9') { sc /= 10; fr += (d[p] - '0') * sc; p++; got = 1; } }
                    if (p < clear_end && (d[p] == 'e' || d[p] == 'E')) { p++; int en = 0, eneg = 0; if (p < clear_end && (d[p] == '-' || d[p] == '+')) { eneg = d[p] == '-'; p++; } while (p < clear_end && d[p] >= '0' && d[p] <= '9') { en = en * 10 + (d[p] - '0'); p++; } double m = 1; for (int q = 0; q < en && q < 30; q++) m *= 10; x = eneg ? (x + fr) / m : (x + fr) * m; fr = 0; got = got ? 1 : 0; }
                    if (!got) break;
                    v[k++] = neg ? -(x + fr) : (x + fr);
                }
                if (k == 6 && v[0] != 0) { t->fm = pm_make(v[0], v[1], v[2], v[3], v[4], v[5]); t->has_fm = 1; }
            }
        }
        int en = pg_t1_find(d, clear_end, "/Encoding", 0);
        t->enc_std = 1;
        if (en >= 0) {
            uint32_t p = (uint32_t)en + 9;
            while (p < clear_end && pg_t1_isws(d[p])) p++;
            if (p + 16 <= clear_end && d[p] == 'S' && d[p + 1] == 't') { t->enc_std = 1; }
            else {
                t->enc_std = 0; t->enc_custom = 1;
                /* dup <code> /name put */
                uint32_t q = p;
                while (q < clear_end) {
                    int dp = pg_t1_find(d, clear_end, "dup", q);
                    int rd = pg_t1_find(d, clear_end, "readonly def", q), df = pg_t1_find(d, clear_end, " def", q);
                    (void)rd;
                    if (dp < 0) break;
                    if (df >= 0 && df < dp && q > p + 5) { /* Ende des Arrays */ }
                    uint32_t r = (uint32_t)dp + 3; int code;
                    /* Ende erkennen: "def" kommt vor naechstem dup */
                    if (df >= 0 && (uint32_t)df < (uint32_t)dp) {
                        /* pruefen, ob dazwischen schon ein 'put' lag; wenn "readonly def"/" def" vor dup => Ende */
                        int ok2 = 1; for (int k = df; k < dp; k++) if (d[k] == '/') ok2 = 0;
                        if (ok2 && q > p) break;
                    }
                    if (pg_t1_zahl(d, clear_end, &r, &code)) {
                        while (r < clear_end && pg_t1_isws(d[r])) r++;
                        if (r < clear_end && d[r] == '/' && code >= 0 && code < 256) {
                            r++; uint32_t s = r; while (r < clear_end && !pg_t1_isws(d[r]) && !pg_t1_isdelim(d[r])) r++;
                            t->enc_names[code] = (const char*)(d + s); t->enc_len[code] = (uint8_t)(r - s > 255 ? 255 : r - s);
                        }
                    }
                    q = (uint32_t)dp + 3;
                }
            }
        }
    }
    /* eexec-Teil entschluesseln */
    uint8_t* priv; uint32_t pn;
    if (ee >= 0) {
        uint32_t p = (uint32_t)ee + 5;
        while (p < dn && (d[p] == ' ' || d[p] == '\t' || d[p] == '\r' || d[p] == '\n')) p++;
        const uint8_t* src = d + p; uint32_t sn = dn - p;
        int ishex = 1; for (uint32_t i = 0; i < 4 && i < sn; i++) if (pg_hexv((char)src[i]) < 0) ishex = 0;
        priv = (uint8_t*)al(alc, sn + 16); if (!priv) return 0;
        uint8_t* tmp = priv;
        if (ishex) {
            uint32_t o = 0; int hi = -1;
            for (uint32_t i = 0; i < sn; i++) { int h = pg_hexv((char)src[i]); if (h < 0) continue; if (hi < 0) hi = h; else { tmp[o++] = (uint8_t)(hi * 16 + h); hi = -1; } }
            pn = o;
        } else { for (uint32_t i = 0; i < sn; i++) tmp[i] = src[i]; pn = sn; }
        pg_t1_decrypt(tmp, pn, tmp, 55665);
        if (pn < 4) return 0;
        priv = tmp + 4; pn -= 4;
    } else { priv = (uint8_t*)d; pn = dn; }
    t->d = priv; t->n = pn;
    int li = pg_t1_find(priv, pn, "/lenIV", 0);
    if (li >= 0) { uint32_t p = (uint32_t)li + 6; int v; if (pg_t1_zahl(priv, pn, &p, &v)) t->leniv = v; }
    /* Subrs */
    int sb = pg_t1_find(priv, pn, "/Subrs", 0);
    int csp = pg_t1_find(priv, pn, "/CharStrings", 0);
    if (sb >= 0) {
        uint32_t p = (uint32_t)sb + 6; int cnt;
        if (pg_t1_zahl(priv, pn, &p, &cnt) && cnt > 0 && cnt < 65536) {
            t->subr = (pg_t1s*)al(alc, sizeof(pg_t1s) * (size_t)cnt); if (!t->subr) return 0;
            for (int i = 0; i < cnt; i++) { t->subr[i].off = 0; t->subr[i].len = 0; }
            t->nsubr = cnt;
            uint32_t lim = csp >= 0 && csp > sb ? (uint32_t)csp : pn;
            while (p < lim) {
                int dp = pg_t1_find(priv, lim, "dup", p); if (dp < 0) break;
                uint32_t r = (uint32_t)dp + 3; int idx, l;
                if (!pg_t1_zahl(priv, lim, &r, &idx) || !pg_t1_zahl(priv, lim, &r, &l)) { p = (uint32_t)dp + 3; continue; }
                while (r < lim && pg_t1_isws(priv[r])) r++;
                while (r < lim && !pg_t1_isws(priv[r])) r++;     /* RD oder -| */
                r++;                                            /* genau ein Leerzeichen */
                if (l < 0 || (uint64_t)r + (uint64_t)l > pn) break;
                if (idx >= 0 && idx < cnt) { t->subr[idx].off = r; t->subr[idx].len = (uint32_t)l; }
                p = r + (uint32_t)l;
            }
        }
    }
    if (csp < 0) return 0;
    {
        uint32_t p = (uint32_t)csp + 12; int cnt;
        if (!pg_t1_zahl(priv, pn, &p, &cnt) || cnt <= 0 || cnt > 65535) return 0;
        t->cs = (pg_t1s*)al(alc, sizeof(pg_t1s) * (size_t)cnt); t->csname = (pg_t1s*)al(alc, sizeof(pg_t1s) * (size_t)cnt);
        if (!t->cs || !t->csname) return 0;
        int k = 0;
        /* nach "begin" suchen */
        int bg = pg_t1_find(priv, pn, "begin", p); if (bg >= 0) p = (uint32_t)bg + 5;
        while (p < pn && k < cnt) {
            while (p < pn && priv[p] != '/') {
                if (priv[p] == 'e' && p + 3 <= pn && priv[p + 1] == 'n' && priv[p + 2] == 'd') { p = pn; break; }
                p++;
            }
            if (p >= pn) break;
            p++; uint32_t s = p; while (p < pn && !pg_t1_isws(priv[p]) && !pg_t1_isdelim(priv[p])) p++;
            uint32_t nl = p - s; int l;
            if (!pg_t1_zahl(priv, pn, &p, &l)) continue;
            while (p < pn && pg_t1_isws(priv[p])) p++;
            while (p < pn && !pg_t1_isws(priv[p])) p++;
            p++;
            if (l < 0 || (uint64_t)p + (uint64_t)l > pn) break;
            t->csname[k].off = s; t->csname[k].len = nl; t->cs[k].off = p; t->cs[k].len = (uint32_t)l; k++;
            p += (uint32_t)l;
        }
        t->ncs = k;
    }
    t->ok = t->ncs > 0;
    return t->ok;
}
static int pg_t1_name_gid(const pg_t1* t, const char* name) {
    int nl = pg_slen(name);
    for (int i = 0; i < t->ncs; i++) {
        if ((int)t->csname[i].len != nl) continue;
        const uint8_t* q = t->d + t->csname[i].off; int k = 0;
        while (k < nl && q[k] == (uint8_t)name[k]) k++;
        if (k == nl) return i;
    }
    return -1;
}
typedef struct {
    const pg_t1* t; rpath* out;
    double st[48]; int nst; double ps[24]; int nps;
    double x, y; double sbx, sby; double wx; int offen; int flex; double fx[8], fy[8]; int nf;
    double ox, oy; int tiefe; int fertig; int ops; int seac_ok;
} pg_t1s_t;
static int pg_t1_gid_name_run(pg_t1s_t* s, int gid);
static int pg_t1_run(pg_t1s_t* s, const uint8_t* p, uint32_t len) {
    if (s->tiefe > 12) return 0;
    uint32_t i = 0;
    while (i < len && !s->fertig) {
        if (++s->ops > 100000) { s->fertig = 1; return 0; }
        int b = p[i++];
        if (b >= 32) {
            double v;
            if (b <= 246) v = b - 139;
            else if (b <= 250) { if (i >= len) return 0; v = (b - 247) * 256 + p[i++] + 108; }
            else if (b <= 254) { if (i >= len) return 0; v = -(b - 251) * 256 - p[i++] - 108; }
            else { if (i + 4 > len) return 0; v = (int32_t)pg_u32(p + i); i += 4; }
            if (s->nst < 48) s->st[s->nst++] = v;
            continue;
        }
        double* a = s->st; int n = s->nst;
        switch (b) {
        case 1: case 3: s->nst = 0; break;
        case 13: if (n >= 2) { s->sbx = a[0]; s->wx = a[1]; s->x = s->ox + a[0]; s->y = s->oy; } s->nst = 0; break;
        case 9: if (s->offen) { rp_close(s->out); s->offen = 0; } s->nst = 0; break;
        case 21: case 22: case 4: {
            double dx = 0, dy = 0;
            if (b == 21 && n >= 2) { dx = a[n - 2]; dy = a[n - 1]; } else if (b == 22 && n >= 1) dx = a[n - 1]; else if (b == 4 && n >= 1) dy = a[n - 1];
            s->x += dx; s->y += dy;
            if (s->flex) { if (s->nf < 8) { s->fx[s->nf] = s->x; s->fy[s->nf] = s->y; s->nf++; } }
            else { if (s->offen) rp_close(s->out); rp_move(s->out, s->x, s->y); s->offen = 1; }
            s->nst = 0; break; }
        case 5: case 6: case 7: {
            double dx = 0, dy = 0;
            if (b == 5 && n >= 2) { dx = a[n - 2]; dy = a[n - 1]; } else if (b == 6 && n >= 1) dx = a[n - 1]; else if (b == 7 && n >= 1) dy = a[n - 1];
            if (!s->offen) { rp_move(s->out, s->x, s->y); s->offen = 1; }
            s->x += dx; s->y += dy; rp_line(s->out, s->x, s->y); s->nst = 0; break; }
        case 8: case 30: case 31: {
            double d1x = 0, d1y = 0, d2x = 0, d2y = 0, d3x = 0, d3y = 0;
            if (b == 8 && n >= 6) { d1x = a[0]; d1y = a[1]; d2x = a[2]; d2y = a[3]; d3x = a[4]; d3y = a[5]; }
            else if (b == 30 && n >= 4) { d1y = a[0]; d2x = a[1]; d2y = a[2]; d3x = a[3]; }
            else if (b == 31 && n >= 4) { d1x = a[0]; d2x = a[1]; d2y = a[2]; d3y = a[3]; }
            else { s->nst = 0; break; }
            if (!s->offen) { rp_move(s->out, s->x, s->y); s->offen = 1; }
            double x1 = s->x + d1x, y1 = s->y + d1y, x2 = x1 + d2x, y2 = y1 + d2y, x3 = x2 + d3x, y3 = y2 + d3y;
            rp_curve(s->out, x1, y1, x2, y2, x3, y3); s->x = x3; s->y = y3; s->nst = 0; break; }
        case 10: {
            if (n < 1) return 0;
            int idx = (int)s->st[--s->nst];
            if (idx < 0 || idx >= s->t->nsubr || !s->t->subr[idx].len) return 0;
            static uint8_t tmpbuf[4][16384];
            if (s->tiefe >= 4) return 0;
            uint32_t l = s->t->subr[idx].len; const uint8_t* q = s->t->d + s->t->subr[idx].off;
            uint8_t* tb = tmpbuf[s->tiefe];
            if (s->t->leniv >= 0) { if (l > 16384) l = 16384; pg_t1_decrypt(q, l, tb, 4330); if (l < (uint32_t)s->t->leniv) return 0; q = tb + s->t->leniv; l -= (uint32_t)s->t->leniv; }
            s->tiefe++; int r = pg_t1_run(s, q, l); s->tiefe--;
            if (!r) return 0;
            break; }
        case 11: return 1;
        case 14: if (s->offen) { rp_close(s->out); s->offen = 0; } s->fertig = 1; return 1;
        case 12: {
            if (i >= len) return 0;
            int b2 = p[i++];
            switch (b2) {
            case 0: case 1: case 2: s->nst = 0; break;
            case 7: if (n >= 4) { s->sbx = a[0]; s->sby = a[1]; s->wx = a[2]; s->x = s->ox + a[0]; s->y = s->oy + a[1]; } s->nst = 0; break;
            case 12: if (n >= 2) { s->st[n - 2] = s->st[n - 1] != 0 ? s->st[n - 2] / s->st[n - 1] : 0; s->nst--; } break;
            case 16: {
                if (n < 2) { s->nst = 0; break; }
                int os = (int)s->st[n - 1], na = (int)s->st[n - 2]; s->nst -= 2;
                if (na < 0 || na > s->nst) na = s->nst < 0 ? 0 : s->nst;
                if (os == 1) { s->flex = 1; s->nf = 0; s->nst -= na; }
                else if (os == 2) { s->nst -= na; }
                else if (os == 0) {
                    /* Flex beenden: 3 Argumente (Flexhoehe, x, y) */
                    s->flex = 0;
                    if (s->nf >= 7) {
                        if (!s->offen) { rp_move(s->out, s->fx[0], s->fy[0]); s->offen = 1; }
                        rp_curve(s->out, s->fx[1], s->fy[1], s->fx[2], s->fy[2], s->fx[3], s->fy[3]);
                        rp_curve(s->out, s->fx[4], s->fy[4], s->fx[5], s->fy[5], s->fx[6], s->fy[6]);
                        s->x = s->fx[6]; s->y = s->fy[6];
                    }
                    s->nps = 0;
                    if (na >= 3) { s->ps[s->nps++] = s->st[s->nst - 1]; s->ps[s->nps++] = s->st[s->nst - 2]; }
                    s->nst -= na; if (s->nst < 0) s->nst = 0;
                }
                else {
                    s->nps = 0;
                    for (int k = 0; k < na && s->nps < 24; k++) s->ps[s->nps++] = s->st[s->nst - 1 - k];
                    s->nst -= na; if (s->nst < 0) s->nst = 0;
                }
                break; }
            case 17: if (s->nst < 48) s->st[s->nst++] = s->nps > 0 ? s->ps[--s->nps] : 0; break;
            case 33: if (n >= 2) { s->x = a[0]; s->y = a[1]; } s->nst = 0; break;
            case 6: {   /* seac */
                if (n < 5) { s->nst = 0; break; }
                double asb = a[0], adx = a[1], ady = a[2]; int bc = (int)a[3], ac = (int)a[4]; s->nst = 0;
                const char* bn = (bc >= 0 && bc < 256) ? pdf_enc_standard[bc] : ""; const char* an = (ac >= 0 && ac < 256) ? pdf_enc_standard[ac] : "";
                int bg = pg_t1_name_gid(s->t, bn), ag = pg_t1_name_gid(s->t, an);
                double sbx = s->sbx;
                if (s->offen) { rp_close(s->out); s->offen = 0; }
                if (bg >= 0) { pg_t1s_t u = *s; u.nst = 0; u.nps = 0; u.fertig = 0; u.offen = 0; u.tiefe = s->tiefe + 1; u.ox = s->ox; u.oy = s->oy; pg_t1_gid_name_run(&u, bg); s->ops = u.ops; }
                if (ag >= 0) { pg_t1s_t u = *s; u.nst = 0; u.nps = 0; u.fertig = 0; u.offen = 0; u.tiefe = s->tiefe + 1; u.ox = s->ox + sbx - asb + adx; u.oy = s->oy + ady; pg_t1_gid_name_run(&u, ag); s->ops = u.ops; }
                s->fertig = 1; return 1; }
            default: s->nst = 0; break;
            }
            break; }
        default: s->nst = 0; break;
        }
    }
    return 1;
}
static uint8_t pg_t1_gbuf[4][32768];
static int pg_t1_gid_name_run(pg_t1s_t* s, int gid) {
    const pg_t1* t = s->t;
    if (gid < 0 || gid >= t->ncs || s->tiefe > 4) return 0;
    uint32_t l = t->cs[gid].len; const uint8_t* q = t->d + t->cs[gid].off;
    uint8_t* tb = pg_t1_gbuf[s->tiefe];
    if (t->leniv >= 0) { if (l > 32768) l = 32768; pg_t1_decrypt(q, l, tb, 4330); if (l < (uint32_t)t->leniv) return 0; q = tb + t->leniv; l -= (uint32_t)t->leniv; }
    int r = pg_t1_run(s, q, l);
    if (s->offen) { rp_close(s->out); s->offen = 0; }
    return r;
}
static int pg_t1_glyph(const pg_t1* t, int gid, rpath* out, double* w) {
    pg_t1s_t s; { uint8_t* z = (uint8_t*)&s; for (size_t i = 0; i < sizeof s; i++) z[i] = 0; }
    s.t = t; s.out = out;
    int r = pg_t1_gid_name_run(&s, gid);
    if (w) *w = s.wx;
    return r;
}

#endif
