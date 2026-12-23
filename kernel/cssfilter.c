/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#pragma GCC optimize("O2")
#include "cssfilter.h"
#include "par.h"
#include "csstf.h"
#include "cssint.h"
#include "string.h"

static int kwn(const char* a, int n, const char* b) { return css_ci_gleich(a, n, b); }

/* Unschaerfe: drei Kastenfilter (naehert Gauss mit sigma = radius) je Kanal, waagerecht und senkrecht */
static void kasten_h_zeilen(const uint32_t* src, uint32_t* dst, int w, int h, int r, int y0, int y1) {
    int breite = 2 * r + 1; (void)h;
    for (int y = y0; y < y1; y++) {
        const uint32_t* s = src + (long)y * w; uint32_t* d = dst + (long)y * w;
        uint32_t sa = 0, sr = 0, sg = 0, sb = 0;
        for (int i = -r; i <= r; i++) { uint32_t p = i < 0 ? 0 : (i >= w ? 0 : s[i]); sa += p >> 24; sr += (p >> 16) & 255; sg += (p >> 8) & 255; sb += p & 255; }
        for (int x = 0; x < w; x++) {
            d[x] = ((sa / breite) << 24) | ((sr / breite) << 16) | ((sg / breite) << 8) | (sb / breite);
            int ein = x + r + 1, aus = x - r;
            uint32_t pe = ein < w ? s[ein] : 0, pa = aus >= 0 ? s[aus] : 0;
            sa += (pe >> 24) - (pa >> 24); sr += ((pe >> 16) & 255) - ((pa >> 16) & 255); sg += ((pe >> 8) & 255) - ((pa >> 8) & 255); sb += (pe & 255) - (pa & 255);
        }
    }
}
static void kasten_v_spalten(const uint32_t* src, uint32_t* dst, int w, int h, int r, int x0, int x1) {
    int breite = 2 * r + 1;
    for (int x = x0; x < x1; x++) {
        uint32_t sa = 0, sr = 0, sg = 0, sb = 0;
        for (int i = -r; i <= r; i++) { uint32_t p = (i < 0 || i >= h) ? 0 : src[(long)i * w + x]; sa += p >> 24; sr += (p >> 16) & 255; sg += (p >> 8) & 255; sb += p & 255; }
        for (int y = 0; y < h; y++) {
            dst[(long)y * w + x] = ((sa / breite) << 24) | ((sr / breite) << 16) | ((sg / breite) << 8) | (sb / breite);
            int ein = y + r + 1, aus = y - r;
            uint32_t pe = ein < h ? src[(long)ein * w + x] : 0, pa = aus >= 0 ? src[(long)aus * w + x] : 0;
            sa += (pe >> 24) - (pa >> 24); sr += ((pe >> 16) & 255) - ((pa >> 16) & 255); sg += ((pe >> 8) & 255) - ((pa >> 8) & 255); sb += (pe & 255) - (pa & 255);
        }
    }
}
struct kasten_ctx { const uint32_t* src; uint32_t* dst; int w, h, r; };
static void kasten_h_par(void* c, int von, int bis) { struct kasten_ctx* k = (struct kasten_ctx*)c; kasten_h_zeilen(k->src, k->dst, k->w, k->h, k->r, von, bis); }
static void kasten_v_par(void* c, int von, int bis) { struct kasten_ctx* k = (struct kasten_ctx*)c; kasten_v_spalten(k->src, k->dst, k->w, k->h, k->r, von, bis); }
static void kasten_h(const uint32_t* src, uint32_t* dst, int w, int h, int r) { struct kasten_ctx k = { src, dst, w, h, r }; par_fuer(h, 16, (long)w * h * 6, kasten_h_par, &k); }
static void kasten_v(const uint32_t* src, uint32_t* dst, int w, int h, int r) { struct kasten_ctx k = { src, dst, w, h, r }; par_fuer(w, 16, (long)w * h * 6, kasten_v_par, &k); }
void filter_unschaerfe(uint32_t* px, int w, int h, int radius, uint32_t* tmp) {
    if (radius <= 0 || w <= 0 || h <= 0) return;
    int r = (radius * 15 + 8) / 16; if (r < 1) r = 1;     /* Kastenbreite ~ 1,88 sigma */
    if (r > 120) r = 120;
    for (int i = 0; i < 3; i++) { kasten_h(px, tmp, w, h, r); kasten_v(tmp, px, w, h, r); }
}

/* ─── Funktionsliste ─── */
struct fn { int art; int32_t v[4]; uint32_t farbe; };   /* v: 16.16 bzw. Pixel */
enum { F_BLUR = 1, F_BRIGHT, F_CONTRAST, F_GRAY, F_SEPIA, F_SATURATE, F_HUE, F_INVERT, F_OPACITY, F_SHADOW };

static int zahl_oder_prozent(const char* a, const char* e, int32_t* out16) {   /* 1.5 oder 150% -> 16.16 */
    int z; int n = css_zahl1000(a, e, &z); if (!n) return 0;
    if (a + n < e && a[n] == '%') z /= 100;
    *out16 = (int32_t)(((int64_t)z * FP) / 1000); return 1;
}

static int liste_lesen(const char* s, int font_px, struct fn* out, int max) {
    struct vctx cx; memset(&cx, 0, sizeof cx); cx.font_px = font_px > 0 ? font_px : 16; cx.root_px = 16; cx.vw = 1024; cx.vh = 768;
    int n = 0; const char* e = s + strlen(s); const char* p = s;
    while (p < e && n < max) {
        p = css_ws(p, e); if (p >= e) break;
        const char* ns = p; while (p < e && *p != '(' && *p != ' ') p++;
        int nl = (int)(p - ns);
        if (p >= e || *p != '(') break;
        const char* as = p + 1; int t = 1; const char* q = as;
        while (q < e && t > 0) { if (*q == '(') t++; else if (*q == ')') t--; q++; }
        const char* ae = t ? e : q - 1; p = q;
        as = css_ws(as, ae);
        struct fn* f = &out[n]; memset(f, 0, sizeof *f);
        int32_t a = FP;
        int hat_arg = as < ae;
        if (kwn(ns, nl, "blur")) { f->art = F_BLUR; struct len l; if (hat_arg && css_laenge(as, ae, &cx, &l) && l.k == LEN_PX) f->v[0] = l.px; }
        else if (kwn(ns, nl, "brightness")) { f->art = F_BRIGHT; if (hat_arg) zahl_oder_prozent(as, ae, &a); f->v[0] = a; }
        else if (kwn(ns, nl, "contrast")) { f->art = F_CONTRAST; if (hat_arg) zahl_oder_prozent(as, ae, &a); f->v[0] = a; }
        else if (kwn(ns, nl, "grayscale") || kwn(ns, nl, "greyscale")) { f->art = F_GRAY; if (hat_arg) zahl_oder_prozent(as, ae, &a); f->v[0] = a > FP ? FP : a; }
        else if (kwn(ns, nl, "sepia")) { f->art = F_SEPIA; if (hat_arg) zahl_oder_prozent(as, ae, &a); f->v[0] = a > FP ? FP : a; }
        else if (kwn(ns, nl, "saturate")) { f->art = F_SATURATE; if (hat_arg) zahl_oder_prozent(as, ae, &a); f->v[0] = a; }
        else if (kwn(ns, nl, "hue-rotate")) { f->art = F_HUE; int32_t mg = 0; if (hat_arg) tf_winkel(as, ae, &mg); f->v[0] = mg; }
        else if (kwn(ns, nl, "invert")) { f->art = F_INVERT; if (hat_arg) zahl_oder_prozent(as, ae, &a); f->v[0] = a > FP ? FP : a; }
        else if (kwn(ns, nl, "opacity")) { f->art = F_OPACITY; if (hat_arg) zahl_oder_prozent(as, ae, &a); f->v[0] = a > FP ? FP : a; }
        else if (kwn(ns, nl, "drop-shadow")) {
            f->art = F_SHADOW; f->farbe = 0xFF000000u; int k = 0; const char* r = as;
            while (r < ae) {
                r = css_ws(r, ae); if (r >= ae) break;
                const char* te = css_token_ende(r, ae); if (te <= r) te = r + 1;
                struct len l; uint32_t c;
                if (css_farbe(r, te, &c)) f->farbe = c == COL_CURRENT ? 0xFF000000u : c;
                else if (css_laenge(r, te, &cx, &l) && l.k == LEN_PX && k < 3) f->v[k++] = l.px;
                r = te;
            }
        } else continue;
        n++;
    }
    return n;
}

int filter_rand(const char* filter, int font_px) {
    if (!filter) return 0;
    struct fn f[8]; int n = liste_lesen(filter, font_px, f, 8); int rand = 0;
    for (int i = 0; i < n; i++) {
        if (f[i].art == F_BLUR) { int b = f[i].v[0] * 3; if (b > rand) rand = b; }
        else if (f[i].art == F_SHADOW) { int dx = f[i].v[0] < 0 ? -f[i].v[0] : f[i].v[0], dy = f[i].v[1] < 0 ? -f[i].v[1] : f[i].v[1]; int b = (dx > dy ? dx : dy) + f[i].v[2] * 3; if (b > rand) rand = b; }
    }
    return rand > 200 ? 200 : rand;
}

/* 3x3-Farbmatrix (16.16) + Verschiebung (16.16, Anteil von 255) auf entpremultiplizierte Pixel */
static void farbmatrix(uint32_t* px, int w, int h, const int32_t m[9], const int32_t off[3]) {
    long n = (long)w * h;
    for (long i = 0; i < n; i++) {
        uint32_t p = px[i]; uint32_t a = p >> 24;
        if (!a) continue;
        int64_t r = (p >> 16) & 255, g = (p >> 8) & 255, b = p & 255;
        if (a < 255) { r = (r * 255 + a / 2) / a; g = (g * 255 + a / 2) / a; b = (b * 255 + a / 2) / a; if (r > 255) r = 255; if (g > 255) g = 255; if (b > 255) b = 255; }
        int64_t nr = (m[0] * r + m[1] * g + m[2] * b) / FP + (int64_t)off[0] * 255 / FP;
        int64_t ng = (m[3] * r + m[4] * g + m[5] * b) / FP + (int64_t)off[1] * 255 / FP;
        int64_t nb = (m[6] * r + m[7] * g + m[8] * b) / FP + (int64_t)off[2] * 255 / FP;
        if (nr < 0) nr = 0; if (nr > 255) nr = 255; if (ng < 0) ng = 0; if (ng > 255) ng = 255; if (nb < 0) nb = 0; if (nb > 255) nb = 255;
        nr = (nr * a + 127) / 255; ng = (ng * a + 127) / 255; nb = (nb * a + 127) / 255;
        px[i] = (a << 24) | ((uint32_t)nr << 16) | ((uint32_t)ng << 8) | (uint32_t)nb;
    }
}
static void alpha_mal(uint32_t* px, int w, int h, int32_t a16) {
    long n = (long)w * h;
    for (long i = 0; i < n; i++) {
        uint32_t p = px[i]; if (!p) continue;
        uint32_t a = ((p >> 24) * (uint32_t)a16 + FP / 2) >> 16, r = (((p >> 16) & 255) * (uint32_t)a16 + FP / 2) >> 16, g = (((p >> 8) & 255) * (uint32_t)a16 + FP / 2) >> 16, b = ((p & 255) * (uint32_t)a16 + FP / 2) >> 16;
        px[i] = (a << 24) | (r << 16) | (g << 8) | b;
    }
}
/* Schlagschatten: Alpha-Maske verschieben, einfaerben, unscharf machen, unter das Bild legen. tmp = 2 Puffer (w*h Pixel je). */
static void schatten(uint32_t* px, int w, int h, int dx, int dy, int blur, uint32_t farbe, uint32_t* tmp) {
    long n = (long)w * h;
    uint32_t* mask = tmp; uint32_t* zw = tmp + n;
    uint32_t fa = farbe >> 24, fr = (farbe >> 16) & 255, fg = (farbe >> 8) & 255, fb = farbe & 255;
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
        int sx = x - dx, sy = y - dy; uint32_t a = 0;
        if (sx >= 0 && sx < w && sy >= 0 && sy < h) a = (px[(long)sy * w + sx] >> 24) * fa / 255;
        mask[(long)y * w + x] = (a << 24) | ((fr * a / 255) << 16) | ((fg * a / 255) << 8) | (fb * a / 255);
    }
    if (blur > 0) filter_unschaerfe(mask, w, h, blur, zw);
    for (long i = 0; i < n; i++) {
        uint32_t o = px[i], sh = mask[i]; uint32_t oa = o >> 24;
        if (oa == 255) continue;
        uint32_t inv = 255 - oa;
        uint32_t a = oa + ((sh >> 24) * inv + 127) / 255, r = ((o >> 16) & 255) + (((sh >> 16) & 255) * inv + 127) / 255, g = ((o >> 8) & 255) + (((sh >> 8) & 255) * inv + 127) / 255, b = (o & 255) + ((sh & 255) * inv + 127) / 255;
        if (r > 255) r = 255; if (g > 255) g = 255; if (b > 255) b = 255; if (a > 255) a = 255;
        px[i] = (a << 24) | (r << 16) | (g << 8) | b;
    }
}

static const int32_t M_EINS[9] = { FP, 0, 0, 0, FP, 0, 0, 0, FP };
static const int32_t M_GRAU[9] = { 13933, 46871, 4732, 13933, 46871, 4732, 13933, 46871, 4732 };          /* 0,2126 0,7152 0,0722 */
static const int32_t M_GRAU_S[9] = { 13959, 46858, 4719, 13959, 46858, 4719, 13959, 46858, 4719 };        /* 0,213 0,715 0,072 (saturate) */
static const int32_t M_SEPIA[9] = { 25756, 50397, 12386, 22872, 44958, 11010, 17826, 34996, 8585 };      /* 0,393 0,769 0,189 / 0,349 0,686 0,168 / 0,272 0,534 0,131 */
/* m = a + t*(b-a) */
static void mischen(int32_t m[9], const int32_t a[9], const int32_t b[9], int64_t t) {
    for (int i = 0; i < 9; i++) m[i] = (int32_t)(a[i] + (int64_t)(b[i] - a[i]) * t / FP);
}

int filter_anwenden(uint32_t* px, int w, int h, const char* filter, int font_px, uint32_t* tmp) {
    if (!filter || !px || !tmp) return 0;
    struct fn f[8]; int n = liste_lesen(filter, font_px, f, 8);
    for (int i = 0; i < n; i++) {
        int32_t m[9]; int32_t off[3] = {0, 0, 0};
        int32_t v = f[i].v[0];
        switch (f[i].art) {
        case F_BLUR: filter_unschaerfe(px, w, h, v, tmp); continue;
        case F_OPACITY: alpha_mal(px, w, h, v); continue;
        case F_SHADOW: schatten(px, w, h, f[i].v[0], f[i].v[1], f[i].v[2], f[i].farbe, tmp); continue;
        case F_BRIGHT: memset(m, 0, sizeof m); m[0] = m[4] = m[8] = v; break;
        case F_CONTRAST: memset(m, 0, sizeof m); m[0] = m[4] = m[8] = v; off[0] = off[1] = off[2] = (FP - v) / 2; break;
        case F_INVERT: memset(m, 0, sizeof m); m[0] = m[4] = m[8] = FP - 2 * v; off[0] = off[1] = off[2] = v; break;
        case F_SATURATE: mischen(m, M_GRAU_S, M_EINS, v); break;
        case F_GRAY: mischen(m, M_EINS, M_GRAU, v); break;
        case F_SEPIA: mischen(m, M_EINS, M_SEPIA, v); break;
        case F_HUE: {
            int64_t c = tf_cos16(v), s = tf_sin16(v);
            m[0] = (int32_t)(13959 + c * 51577 / FP - s * 13959 / FP);
            m[1] = (int32_t)(46858 - c * 46858 / FP - s * 46858 / FP);
            m[2] = (int32_t)(4719 - c * 4719 / FP + s * 60817 / FP);
            m[3] = (int32_t)(13959 - c * 13959 / FP + s * 9372 / FP);
            m[4] = (int32_t)(46858 + c * 18678 / FP + s * 9175 / FP);
            m[5] = (int32_t)(4719 - c * 4719 / FP - s * 18547 / FP);
            m[6] = (int32_t)(13959 - c * 13959 / FP - s * 51577 / FP);
            m[7] = (int32_t)(46858 - c * 46858 / FP + s * 46858 / FP);
            m[8] = (int32_t)(4719 + c * 60817 / FP + s * 4719 / FP);
            break; }
        default: continue;
        }
        farbmatrix(px, w, h, m, off);
    }
    return n > 0;
}
