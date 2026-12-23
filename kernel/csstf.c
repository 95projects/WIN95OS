/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#pragma GCC optimize("O2")
#include "csstf.h"
#include "cssint.h"
#include "string.h"

static const int32_t g_sin[91] = {
    0, 1144, 2287, 3430, 4572, 5712, 6850, 7987, 9121, 10252,
    11380, 12505, 13626, 14742, 15855, 16962, 18064, 19161, 20252, 21336,
    22415, 23486, 24550, 25607, 26656, 27697, 28729, 29753, 30767, 31772,
    32768, 33754, 34729, 35693, 36647, 37590, 38521, 39441, 40348, 41243,
    42126, 42995, 43852, 44695, 45525, 46341, 47143, 47930, 48703, 49461,
    50203, 50931, 51643, 52339, 53020, 53684, 54332, 54963, 55578, 56175,
    56756, 57319, 57865, 58393, 58903, 59396, 59870, 60326, 60764, 61183,
    61584, 61966, 62328, 62672, 62997, 63303, 63589, 63856, 64104, 64332,
    64540, 64729, 64898, 65048, 65177, 65287, 65376, 65446, 65496, 65526,
    65536
};

int32_t tf_sin16(int32_t mg) {
    mg %= 360000; if (mg < 0) mg += 360000;
    int neg = 0;
    if (mg >= 180000) { mg -= 180000; neg = 1; }
    if (mg > 90000) mg = 180000 - mg;
    int i = mg / 1000, fr = mg % 1000;
    int32_t v = i >= 90 ? g_sin[90] : g_sin[i] + (int32_t)(((int64_t)(g_sin[i + 1] - g_sin[i]) * fr) / 1000);
    return neg ? -v : v;
}
int32_t tf_cos16(int32_t mg) { return tf_sin16(mg + 90000); }
static int32_t tan16(int32_t mg) {
    int32_t c = tf_cos16(mg), s = tf_sin16(mg);
    if (c > -300 && c < 300) return s >= 0 ? 0x3FFFFFFF : -0x3FFFFFFF;
    int64_t v = ((int64_t)s * FP) / c;
    if (v > 0x3FFFFFFF) v = 0x3FFFFFFF; if (v < -0x3FFFFFFF) v = -0x3FFFFFFF;
    return (int32_t)v;
}

typedef __int128 i128;
typedef unsigned __int128 u128;
static int64_t k64(i128 v) { return v > (i128)0x3FFFFFFFFFFFLL ? 0x3FFFFFFFFFFFLL : v < -(i128)0x3FFFFFFFFFFFLL ? -0x3FFFFFFFFFFFLL : (int64_t)v; }
void tf_einheit(struct mat* m) { m->a = FP; m->b = 0; m->c = 0; m->d = FP; m->e = 0; m->f = 0; m->g = 0; m->h = 0; }
static int32_t mulfp(int32_t x, int32_t y) { return (int32_t)(((int64_t)x * y) >> 16); }
static int32_t kl32(i128 v) { return v > 0x7FFFFFFF ? 0x7FFFFFFF : v < -0x7FFFFFFFLL ? -0x7FFFFFFF : (int32_t)v; }
int tf_projektiv(const struct mat* m) { return m->g != 0 || m->h != 0; }
void tf_mul(struct mat* r, const struct mat* l, const struct mat* q) {
    struct mat t;
    if (!tf_projektiv(l) && !tf_projektiv(q)) {
        t.a = mulfp(l->a, q->a) + mulfp(l->c, q->b);
        t.b = mulfp(l->b, q->a) + mulfp(l->d, q->b);
        t.c = mulfp(l->a, q->c) + mulfp(l->c, q->d);
        t.d = mulfp(l->b, q->c) + mulfp(l->d, q->d);
        t.e = mulfp(l->a, q->e) + mulfp(l->c, q->f) + l->e;
        t.f = mulfp(l->b, q->e) + mulfp(l->d, q->f) + l->f;
        t.g = 0; t.h = 0;
        *r = t; return;
    }
    /* 3x3 mit Spaltenvektoren: [a c e; b d f; g h 1]; a..f mit 16, g/h mit 28 Nachkommastellen */
    i128 a = ((i128)l->a * q->a + (i128)l->c * q->b) >> 16, c = ((i128)l->a * q->c + (i128)l->c * q->d) >> 16, e = ((i128)l->a * q->e + (i128)l->c * q->f) >> 16;
    i128 b = ((i128)l->b * q->a + (i128)l->d * q->b) >> 16, d = ((i128)l->b * q->c + (i128)l->d * q->d) >> 16, f = ((i128)l->b * q->e + (i128)l->d * q->f) >> 16;
    a += ((i128)l->e * q->g) >> TF_GS; c += ((i128)l->e * q->h) >> TF_GS; e += l->e;
    b += ((i128)l->f * q->g) >> TF_GS; d += ((i128)l->f * q->h) >> TF_GS; f += l->f;
    i128 g = (((i128)l->g * q->a + (i128)l->h * q->b) >> 16) + q->g;
    i128 h = (((i128)l->g * q->c + (i128)l->h * q->d) >> 16) + q->h;
    i128 i = ((((i128)l->g * q->e + (i128)l->h * q->f) >> 16) >> 12) + FP;       /* 16 Nachkommastellen */
    if (i > 16 || i < -16) {
        if (i != FP) {
            int64_t ii = (int64_t)i;
            a = k64(a) * FP / ii; c = k64(c) * FP / ii; e = k64(e) * FP / ii; b = k64(b) * FP / ii; d = k64(d) * FP / ii; f = k64(f) * FP / ii; g = k64(g) * FP / ii; h = k64(h) * FP / ii;
        }
    }
    t.a = kl32(a); t.b = kl32(b); t.c = kl32(c); t.d = kl32(d); t.e = kl32(e); t.f = kl32(f); t.g = kl32(g); t.h = kl32(h);
    *r = t;
}
/* 128-Bit-Division ohne libgcc (nur fuer die Umkehr einer perspektivischen Abbildung) */
static u128 udiv(u128 n, u128 d) {
    u128 qq = 0, rr = 0;
    for (int i = 127; i >= 0; i--) {
        rr = (rr << 1) | ((n >> i) & 1);
        if (rr >= d) { rr -= d; qq |= (u128)1 << i; }
    }
    return qq;
}
static i128 teile(i128 num, i128 den, int sh) {      /* num * 2^sh / den */
    int neg = (num < 0) != (den < 0);
    u128 n = num < 0 ? (u128)-num : (u128)num, d = den < 0 ? (u128)-den : (u128)den;
    if (!d) return 0;
    i128 r = (i128)udiv(n << sh, d);
    return neg ? -r : r;
}
int tf_invers(const struct mat* m, struct mat* o) {
    if (!tf_projektiv(m)) {
        int64_t det = ((int64_t)m->a * m->d - (int64_t)m->b * m->c) >> 16;    /* 16.16 */
        if (det > -4 && det < 4) return 0;
        struct mat t;
        t.a = (int32_t)(((int64_t)m->d << 16) / det);
        t.b = (int32_t)(((int64_t)-m->b << 16) / det);
        t.c = (int32_t)(((int64_t)-m->c << 16) / det);
        t.d = (int32_t)(((int64_t)m->a << 16) / det);
        t.e = -(mulfp(t.a, m->e) + mulfp(t.c, m->f));
        t.f = -(mulfp(t.b, m->e) + mulfp(t.d, m->f));
        t.g = 0; t.h = 0;
        *o = t; return 1;
    }
    /* Adjungierte der 3x3-Matrix [a c e; b d f; g h 1], alles mit 28 Nachkommastellen; die Umkehr wird auf das Element (3,3) normiert */
    i128 A = (i128)m->a << 12, C = (i128)m->c << 12, E = (i128)m->e << 12, B = (i128)m->b << 12, D = (i128)m->d << 12, F = (i128)m->f << 12;
    i128 G = m->g, H = m->h, I = (i128)1 << TF_GS;
    #define SH(x) ((x) >> 28)     /* Zwischenprodukte (56 Stellen) auf 28 zurueck */
    i128 c00 = SH(D * I - F * H), c01 = -SH(B * I - F * G), c02 = SH(B * H - D * G);
    i128 c10 = -SH(C * I - E * H), c11 = SH(A * I - E * G), c12 = -SH(A * H - C * G);
    i128 c20 = SH(C * F - E * D), c21 = -SH(A * F - E * B), c22 = SH(A * D - C * B);
    #undef SH
    /* inv = adj/det mit adj = Transponierte der Kofaktoren */
    i128 den = c22;
    if (den > -16 && den < 16) return 0;
    o->a = kl32(teile(c00, den, 16)); o->c = kl32(teile(c10, den, 16)); o->e = kl32(teile(c20, den, 16));
    o->b = kl32(teile(c01, den, 16)); o->d = kl32(teile(c11, den, 16)); o->f = kl32(teile(c21, den, 16));
    o->g = kl32(teile(c02, den, TF_GS)); o->h = kl32(teile(c12, den, TF_GS));
    return 1;
}
int tf_punkt_w(const struct mat* m, int64_t x, int64_t y, int64_t* ox, int64_t* oy) {
    int64_t nx = ((int64_t)m->a * x + (int64_t)m->c * y) / FP + m->e;
    int64_t ny = ((int64_t)m->b * x + (int64_t)m->d * y) / FP + m->f;
    if (m->g || m->h) {
        int64_t w = FP + (int64_t)(((i128)m->g * x + (i128)m->h * y) >> TF_GS);
        if (w <= 16) return 0;
        if (nx > 0x3FFFFFFFFFFFLL) nx = 0x3FFFFFFFFFFFLL; if (nx < -0x3FFFFFFFFFFFLL) nx = -0x3FFFFFFFFFFFLL; if (ny > 0x3FFFFFFFFFFFLL) ny = 0x3FFFFFFFFFFFLL; if (ny < -0x3FFFFFFFFFFFLL) ny = -0x3FFFFFFFFFFFLL;
        nx = nx * FP / w; ny = ny * FP / w;
    }
    *ox = nx; *oy = ny; return 1;
}
void tf_punkt(const struct mat* m, int64_t x, int64_t y, int64_t* ox, int64_t* oy) {
    if (!tf_punkt_w(m, x, y, ox, oy)) { *ox = 0x3FFFFFFFFFLL; *oy = 0x3FFFFFFFFFLL; }
}
int tf_ist_einheit(const struct mat* m) { return m->g == 0 && m->h == 0 && m->a == FP && m->b == 0 && m->c == 0 && m->d == FP && m->e == 0 && m->f == 0; }
int tf_ist_verschiebung(const struct mat* m) { return m->g == 0 && m->h == 0 && m->a == FP && m->b == 0 && m->c == 0 && m->d == FP; }

int tf_winkel(const char* s, const char* e, int32_t* mg) {
    int z; const char* p = s; int neg = 0;
    if (p < e && (*p == '-' || *p == '+')) { neg = *p == '-'; p++; }
    int n = css_zahl1000(p, e, &z); if (!n) return 0;
    p += n;
    int64_t v = z;
    if (e - p >= 4 && css_ci_praefix(p, (int)(e - p), "turn")) { v = v * 360; p += 4; }
    else if (e - p >= 4 && css_ci_praefix(p, (int)(e - p), "grad")) { v = v * 360 / 400; p += 4; }
    else if (e - p >= 3 && css_ci_praefix(p, (int)(e - p), "deg")) { p += 3; }
    else if (e - p >= 3 && css_ci_praefix(p, (int)(e - p), "rad")) { v = v * 57296 / 1000; p += 3; }   /* 57.2958 Grad je rad */
    else if (z == 0) { /* 0 ohne Einheit */ }
    else return 0;
    *mg = (int32_t)(neg ? -v : v);
    return (int)(p - s);
}

/* Laenge/Prozent -> 16.16-Pixel; basis = Bezugsgroesse fuer % */
static int laenge16(const char* w, const char* e, const struct vctx* cx, int basis, int32_t* out) {
    struct len l;
    int n = css_laenge(w, e, cx, &l);
    if (!n) { int z; n = css_zahl1000(w, e, &z); if (n && z == 0) { *out = 0; return n; } return 0; }
    if (l.k != LEN_PX) return 0;
    *out = (int32_t)((int64_t)l.px * FP + (int64_t)basis * l.pct * FP / 1000);
    return n;
}
static int zahl16(const char* w, const char* e, int32_t* out) {
    int z; int n = css_zahl1000(w, e, &z); if (!n) return 0;
    *out = (int32_t)(((int64_t)z * FP) / 1000); return n;
}

/* Argumente einer Funktion: Kommaliste zwischen den Klammern */
static int args_holen(const char* p, const char* e, const char** a, const char** ae, int max) {
    int n = 0; int t = 0; const char* s = p;
    for (const char* q = p; q <= e; q++) {
        if (q < e && *q == '(') t++;
        else if (q < e && *q == ')') t--;
        if (q == e || (*q == ',' && t == 0)) {
            const char* x = css_ws(s, q); const char* y = q; while (y > x && (y[-1] == ' ' || y[-1] == '\t' || y[-1] == '\n')) y--;
            if (n < max) { a[n] = x; ae[n] = y; n++; }
            s = q + 1;
        }
    }
    return n;
}

static void m_translate(struct mat* m, int32_t x, int32_t y) { tf_einheit(m); m->e = x; m->f = y; }
static void m_scale(struct mat* m, int32_t x, int32_t y) { tf_einheit(m); m->a = x; m->d = y; }
static void m_rotate(struct mat* m, int32_t mg) { int32_t s = tf_sin16(mg), c = tf_cos16(mg); tf_einheit(m); m->a = c; m->b = s; m->c = -s; m->d = c; }
static void m_skew(struct mat* m, int32_t ax, int32_t ay) { tf_einheit(m); m->c = tan16(ax); m->b = tan16(ay); }

int tf_liste(const char* s, int w, int h, int font_px, struct mat* res) {
    struct vctx cx; memset(&cx, 0, sizeof cx);
    cx.font_px = font_px > 0 ? font_px : 16; cx.root_px = 16; cx.vw = 1024; cx.vh = 768;
    extern int lay_vw, lay_vh; cx.vw = lay_vw; cx.vh = lay_vh;
    struct mat acc; tf_einheit(&acc);
    const char* e = s + strlen(s); const char* p = s;
    while (p < e) {
        p = css_ws(p, e); if (p >= e) break;
        const char* ns = p; while (p < e && *p != '(' && *p != ' ') p++;
        int nl = (int)(p - ns);
        if (p >= e || *p != '(') { tf_einheit(res); return 0; }
        const char* as = p + 1; int t = 1; const char* q = as;
        while (q < e && t > 0) { if (*q == '(') t++; else if (*q == ')') t--; q++; }
        if (t) { tf_einheit(res); return 0; }
        const char* ae = q - 1;
        const char* a[16]; const char* ax[16]; int na = args_holen(as, ae, a, ax, 16);
        struct mat f; tf_einheit(&f);
        int32_t v[3] = {0, 0, 0}; int32_t mg = 0;
        #define NAME(x) css_ci_gleich(ns, nl, x)
        if (NAME("matrix") && na >= 6) { int32_t z[6]; int ok = 1; for (int i = 0; i < 6; i++) ok &= (i < 4 ? zahl16(a[i], ax[i], &z[i]) : laenge16(a[i], ax[i], &cx, 0, &z[i])) > 0; if (ok) { f.a = z[0]; f.b = z[1]; f.c = z[2]; f.d = z[3]; f.e = z[4]; f.f = z[5]; } }
        else if (NAME("matrix3d") && na >= 16) { int32_t z[16]; int ok = 1; for (int i = 0; i < 16; i++) { int idx = i; ok &= (idx == 12 || idx == 13 ? laenge16(a[i], ax[i], &cx, 0, &z[i]) : zahl16(a[i], ax[i], &z[i])) > 0; } if (ok) { f.a = z[0]; f.b = z[1]; f.c = z[4]; f.d = z[5]; f.e = z[12]; f.f = z[13]; } }
        else if ((NAME("translate") || NAME("translate3d")) && na >= 1) { laenge16(a[0], ax[0], &cx, w, &v[0]); if (na >= 2) laenge16(a[1], ax[1], &cx, h, &v[1]); m_translate(&f, v[0], v[1]); }
        else if (NAME("translatex") && na >= 1) { laenge16(a[0], ax[0], &cx, w, &v[0]); m_translate(&f, v[0], 0); }
        else if (NAME("translatey") && na >= 1) { laenge16(a[0], ax[0], &cx, h, &v[1]); m_translate(&f, 0, v[1]); }
        else if (NAME("translatez") || NAME("perspective")) { }
        else if ((NAME("scale") || NAME("scale3d")) && na >= 1) { v[0] = FP; zahl16(a[0], ax[0], &v[0]); v[1] = na >= 2 ? FP : v[0]; if (na >= 2) zahl16(a[1], ax[1], &v[1]); m_scale(&f, v[0], v[1]); }
        else if (NAME("scalex") && na >= 1) { v[0] = FP; zahl16(a[0], ax[0], &v[0]); m_scale(&f, v[0], FP); }
        else if (NAME("scaley") && na >= 1) { v[1] = FP; zahl16(a[0], ax[0], &v[1]); m_scale(&f, FP, v[1]); }
        else if (NAME("scalez")) { }
        else if ((NAME("rotate") || NAME("rotatez")) && na >= 1) { if (tf_winkel(a[0], ax[0], &mg)) m_rotate(&f, mg); }
        else if (NAME("rotatex") && na >= 1) { if (tf_winkel(a[0], ax[0], &mg)) m_scale(&f, FP, tf_cos16(mg)); }
        else if (NAME("rotatey") && na >= 1) { if (tf_winkel(a[0], ax[0], &mg)) m_scale(&f, tf_cos16(mg), FP); }
        else if (NAME("rotate3d") && na >= 4) { int32_t zx, zy, zz; if (zahl16(a[0], ax[0], &zx) && zahl16(a[1], ax[1], &zy) && zahl16(a[2], ax[2], &zz) && tf_winkel(a[3], ax[3], &mg)) {
            if (zx == 0 && zy == 0) m_rotate(&f, zz >= 0 ? mg : -mg); else if (zy == 0 && zz == 0) m_scale(&f, FP, tf_cos16(mg)); else if (zx == 0 && zz == 0) m_scale(&f, tf_cos16(mg), FP); } }
        else if (NAME("skew") && na >= 1) { int32_t g1 = 0, g2 = 0; tf_winkel(a[0], ax[0], &g1); if (na >= 2) tf_winkel(a[1], ax[1], &g2); m_skew(&f, g1, g2); }
        else if (NAME("skewx") && na >= 1) { int32_t g1 = 0; tf_winkel(a[0], ax[0], &g1); m_skew(&f, g1, 0); }
        else if (NAME("skewy") && na >= 1) { int32_t g1 = 0; tf_winkel(a[0], ax[0], &g1); m_skew(&f, 0, g1); }
        #undef NAME
        tf_mul(&acc, &acc, &f);
        p = q;
    }
    *res = acc; return 1;
}

static int wort_n(const char** pp, const char* e, const char** w) {
    const char* p = css_ws(*pp, e); if (p >= e) return 0;
    const char* t = css_token_ende(p, e); if (t <= p) t = p + 1;
    *w = p; *pp = t; return (int)(t - p);
}

/* eine Achsenangabe des Ursprungs: Stichwort oder Laenge; basis = Boxmass der Achse */
static int achse_wert(const char* w, int n, const struct vctx* cx, int basis, int32_t* out) {
    if (css_ci_gleich(w, n, "left") || css_ci_gleich(w, n, "top")) { *out = 0; return 1; }
    if (css_ci_gleich(w, n, "right") || css_ci_gleich(w, n, "bottom")) { *out = (int32_t)((int64_t)basis * FP); return 1; }
    if (css_ci_gleich(w, n, "center")) { *out = (int32_t)((int64_t)basis * FP / 2); return 1; }
    return laenge16(w, w + n, cx, basis, out);
}
/* transform-origin in 16.16-Pixel relativ zur Box */
static void ursprung3(const char* s, int w, int h, int font_px, int32_t* ox, int32_t* oy, int32_t* oz);
static void ursprung(const char* s, int w, int h, int font_px, int32_t* ox, int32_t* oy) { int32_t z; ursprung3(s, w, h, font_px, ox, oy, &z); }
static void ursprung3(const char* s, int w, int h, int font_px, int32_t* ox, int32_t* oy, int32_t* oz) {
    struct vctx cx; memset(&cx, 0, sizeof cx); cx.font_px = font_px > 0 ? font_px : 16; cx.root_px = 16;
    extern int lay_vw, lay_vh; cx.vw = lay_vw; cx.vh = lay_vh;
    *ox = (int32_t)((int64_t)w * FP / 2); *oy = (int32_t)((int64_t)h * FP / 2); *oz = 0;
    if (!s) return;
    const char* e = s + strlen(s); const char* p = s; const char* wd[2]; int wn[2]; int cnt = 0, n; const char* t;
    while (cnt < 2 && (n = wort_n(&p, e, &t)) > 0) { wd[cnt] = t; wn[cnt] = n; cnt++; }
    if (cnt == 2 && (n = wort_n(&p, e, &t)) > 0) laenge16(t, t + n, &cx, 0, oz);
    if (cnt == 0) return;
    int ist_y0 = css_ci_gleich(wd[0], wn[0], "top") || css_ci_gleich(wd[0], wn[0], "bottom");
    if (cnt == 1) { if (ist_y0) achse_wert(wd[0], wn[0], &cx, h, oy); else achse_wert(wd[0], wn[0], &cx, w, ox); return; }
    int swap = ist_y0 || css_ci_gleich(wd[1], wn[1], "left") || css_ci_gleich(wd[1], wn[1], "right");
    int xi = swap ? 1 : 0, yi = swap ? 0 : 1;
    achse_wert(wd[xi], wn[xi], &cx, w, ox); achse_wert(wd[yi], wn[yi], &cx, h, oy);
}

int tf_stil(const struct style* st, int w, int h, struct mat* m) {
    if (tf_hat_3d(st)) return tf_stil_eltern(st, 0, w, h, 0, 0, 0, 0, m);
    if (!st->transform && !st->tr_translate && !st->tr_rotate && !st->tr_scale) return 0;
    struct mat acc; tf_einheit(&acc);
    struct mat f;
    if (st->tr_translate) { struct vctx cx; memset(&cx, 0, sizeof cx); cx.font_px = st->font_px; cx.root_px = 16; extern int lay_vw, lay_vh; cx.vw = lay_vw; cx.vh = lay_vh;
        const char* e = st->tr_translate + strlen(st->tr_translate); const char* p = st->tr_translate; const char* wd; int n; int32_t x = 0, y = 0, k = 0;
        while ((n = wort_n(&p, e, &wd)) > 0 && k < 2) { int32_t vv = 0; laenge16(wd, wd + n, &cx, k ? h : w, &vv); if (k == 0) x = vv; else y = vv; k++; }
        m_translate(&f, x, y); tf_mul(&acc, &acc, &f); }
    if (st->tr_rotate) { const char* r = st->tr_rotate; const char* e = r + strlen(r); int32_t mg; const char* p = r; const char* wd; int n;
        while ((n = wort_n(&p, e, &wd)) > 0) if (tf_winkel(wd, wd + n, &mg)) { m_rotate(&f, mg); tf_mul(&acc, &acc, &f); break; } }
    if (st->tr_scale) { const char* e = st->tr_scale + strlen(st->tr_scale); const char* p = st->tr_scale; const char* wd; int n; int32_t x = FP, y = 0; int k = 0;
        while ((n = wort_n(&p, e, &wd)) > 0 && k < 2) { int32_t vv; if (zahl16(wd, wd + n, &vv)) { if (k == 0) x = vv; else y = vv; k++; } }
        if (k < 2) y = x; m_scale(&f, x, y); tf_mul(&acc, &acc, &f); }
    if (st->transform) { struct mat t; if (tf_liste(st->transform, w, h, st->font_px, &t)) tf_mul(&acc, &acc, &t); }
    if (tf_ist_einheit(&acc)) return 0;
    int32_t ox, oy; ursprung(st->transform_origin, w, h, st->font_px, &ox, &oy);
    struct mat zu, weg; m_translate(&zu, ox, oy); m_translate(&weg, -ox, -oy);
    tf_mul(&acc, &zu, &acc); tf_mul(&acc, &acc, &weg);
    *m = acc; return 1;
}


/* ═══════════════ 3D: 4x4-Matrizen (28 Nachkommastellen, Spaltenvektoren) ═══════════════ */
#define ONE ((int64_t)1 << TF_GS)
static int64_t mul28(int64_t a, int64_t b) { return (int64_t)(((i128)a * b) >> TF_GS); }
void tf4_einheit(struct mat4* m) { for (int i = 0; i < 16; i++) m->m[i] = (i % 5) == 0 ? ONE : 0; }
void tf4_mul(struct mat4* r, const struct mat4* l, const struct mat4* q) {
    struct mat4 t;
    for (int i = 0; i < 4; i++) for (int j = 0; j < 4; j++) {
        i128 acc = 0;
        for (int k = 0; k < 4; k++) acc += (i128)l->m[i * 4 + k] * q->m[k * 4 + j];
        t.m[i * 4 + j] = (int64_t)(acc >> TF_GS);
    }
    *r = t;
}
void tf4_verschiebung(struct mat4* m, int32_t x, int32_t y, int32_t z) { tf4_einheit(m); m->m[3] = (int64_t)x << 12; m->m[7] = (int64_t)y << 12; m->m[11] = (int64_t)z << 12; }
static void t4_skala(struct mat4* m, int32_t x, int32_t y, int32_t z) { tf4_einheit(m); m->m[0] = (int64_t)x << 12; m->m[5] = (int64_t)y << 12; m->m[10] = (int64_t)z << 12; }
static uint64_t isqrt64(uint64_t v) { uint64_t r = 0, b = (uint64_t)1 << 62; while (b > v) b >>= 2; while (b) { if (v >= r + b) { v -= r + b; r = (r >> 1) + b; } else r >>= 1; b >>= 2; } return r; }
/* Drehung um die Achse (x,y,z) (beliebige Laenge) um mg Tausendstel Grad */
static void t4_drehung(struct mat4* m, int32_t x, int32_t y, int32_t z, int32_t mg) {
    tf4_einheit(m);
    uint64_t l2 = (uint64_t)((int64_t)x * x) + (uint64_t)((int64_t)y * y) + (uint64_t)((int64_t)z * z);
    int64_t len = (int64_t)isqrt64(l2);
    if (len == 0) return;
    int64_t ux = ((int64_t)x << 16) / len, uy = ((int64_t)y << 16) / len, uz = ((int64_t)z << 16) / len;        /* 16.16 */
    int64_t sn = tf_sin16(mg), cs = tf_cos16(mg);
    int64_t sc = mul28(sn << 12, (int64_t)1 << (TF_GS - 1)) ;                      /* sin(a)/2 = sin(a/2)cos(a/2) */
    int64_t sq = ((int64_t)FP - cs) << 11;                                            /* (1-cos a)/2 = sin^2(a/2), 28 Stellen */
    #define P16(a, b) (((a) * (b)) >> 16)          /* 16.16 * 16.16 -> 16.16 */
    int64_t xx = P16(ux, ux), yy = P16(uy, uy), zz = P16(uz, uz), xy = P16(ux, uy), xz = P16(ux, uz), yz = P16(uy, uz);
    #undef P16
    /* Terme in 28 Stellen: (16.16 * 28) >> 16 */
    #define T(a, b) (((a) * (b)) >> 16)
    int64_t* r = m->m;
    r[0]  = ONE - 2 * T(yy + zz, sq);
    r[1]  = 2 * (T(xy, sq) - T(uz, sc));
    r[2]  = 2 * (T(xz, sq) + T(uy, sc));
    r[4]  = 2 * (T(xy, sq) + T(uz, sc));
    r[5]  = ONE - 2 * T(xx + zz, sq);
    r[6]  = 2 * (T(yz, sq) - T(ux, sc));
    r[8]  = 2 * (T(xz, sq) - T(uy, sc));
    r[9]  = 2 * (T(yz, sq) + T(ux, sc));
    r[10] = ONE - 2 * T(xx + yy, sq);
    #undef T
}
static void t4_perspektive(struct mat4* m, int32_t d16) {
    tf4_einheit(m);
    if (d16 > 0) m->m[14] = -(((int64_t)1 << (TF_GS + 16)) / d16);
}
static void t4_aus_2d(struct mat4* m, const struct mat* a) {
    tf4_einheit(m);
    m->m[0] = (int64_t)a->a << 12; m->m[1] = (int64_t)a->c << 12; m->m[3] = (int64_t)a->e << 12;
    m->m[4] = (int64_t)a->b << 12; m->m[5] = (int64_t)a->d << 12; m->m[7] = (int64_t)a->f << 12;
}

static int enthaelt_ci(const char* s, const char* nadel) {
    int nl = (int)strlen(nadel);
    for (; *s; s++) if (css_ci_praefix(s, (int)strlen(s), nadel)) return 1;
    (void)nl; return 0;
}
static int worte_zaehlen(const char* s) { int n = 0, in = 0; for (; *s; s++) { int w = !(*s == ' ' || *s == '\t' || *s == '\n'); if (w && !in) n++; in = w; } return n; }
int tf_hat_3d(const struct style* st) {
    if (st->transform && (enthaelt_ci(st->transform, "3d") || enthaelt_ci(st->transform, "rotatex") || enthaelt_ci(st->transform, "rotatey") ||
        enthaelt_ci(st->transform, "translatez") || enthaelt_ci(st->transform, "scalez") || enthaelt_ci(st->transform, "perspective"))) return 1;
    if (st->tr_translate && worte_zaehlen(st->tr_translate) >= 3) return 1;
    if (st->tr_scale && worte_zaehlen(st->tr_scale) >= 3) return 1;
    if (st->tr_rotate) { char c = st->tr_rotate[0]; if (c == 'x' || c == 'y' || c == 'z' || c == 'X' || c == 'Y' || c == 'Z' || worte_zaehlen(st->tr_rotate) >= 2) return 1; }
    if (st->transform_origin) { /* dritter Wert = z */ if (worte_zaehlen(st->transform_origin) >= 3) return 1; }
    return 0;
}

/* Funktionsliste -> 4x4. Gleiche Syntax wie tf_liste, aber mit allen 3D-Funktionen */
static int liste4(const char* s, int w, int h, int font_px, struct mat4* res) {
    struct vctx cx; memset(&cx, 0, sizeof cx);
    cx.font_px = font_px > 0 ? font_px : 16; cx.root_px = 16;
    extern int lay_vw, lay_vh; cx.vw = lay_vw; cx.vh = lay_vh;
    struct mat4 acc; tf4_einheit(&acc);
    const char* e = s + strlen(s); const char* p = s;
    while (p < e) {
        p = css_ws(p, e); if (p >= e) break;
        const char* ns = p; while (p < e && *p != '(' && *p != ' ') p++;
        int nl = (int)(p - ns);
        if (p >= e || *p != '(') { tf4_einheit(res); return 0; }
        const char* as = p + 1; int t = 1; const char* q = as;
        while (q < e && t > 0) { if (*q == '(') t++; else if (*q == ')') t--; q++; }
        if (t) { tf4_einheit(res); return 0; }
        const char* ae = q - 1;
        const char* a[16]; const char* ax[16]; int na = args_holen(as, ae, a, ax, 16);
        struct mat4 f; tf4_einheit(&f);
        int32_t v[3] = {0, 0, 0}; int32_t mg = 0;
        #define NAME(x) css_ci_gleich(ns, nl, x)
        if (NAME("matrix3d") && na >= 16) {
            int ok = 1; int32_t z[16];
            for (int i = 0; i < 16; i++) ok &= (i == 12 || i == 13 || i == 14 ? laenge16(a[i], ax[i], &cx, 0, &z[i]) : zahl16(a[i], ax[i], &z[i])) > 0;
            if (ok) for (int i = 0; i < 16; i++) { int row = i % 4, col = i / 4; f.m[row * 4 + col] = (int64_t)z[i] << 12; }
        }
        else if (NAME("matrix") && na >= 6) { struct mat m2; tf_einheit(&m2); int32_t z[6]; int ok = 1; for (int i = 0; i < 6; i++) ok &= (i < 4 ? zahl16(a[i], ax[i], &z[i]) : laenge16(a[i], ax[i], &cx, 0, &z[i])) > 0; if (ok) { m2.a = z[0]; m2.b = z[1]; m2.c = z[2]; m2.d = z[3]; m2.e = z[4]; m2.f = z[5]; t4_aus_2d(&f, &m2); } }
        else if ((NAME("translate") || NAME("translate3d")) && na >= 1) { laenge16(a[0], ax[0], &cx, w, &v[0]); if (na >= 2) laenge16(a[1], ax[1], &cx, h, &v[1]); if (na >= 3) laenge16(a[2], ax[2], &cx, 0, &v[2]); tf4_verschiebung(&f, v[0], v[1], v[2]); }
        else if (NAME("translatex") && na >= 1) { laenge16(a[0], ax[0], &cx, w, &v[0]); tf4_verschiebung(&f, v[0], 0, 0); }
        else if (NAME("translatey") && na >= 1) { laenge16(a[0], ax[0], &cx, h, &v[1]); tf4_verschiebung(&f, 0, v[1], 0); }
        else if (NAME("translatez") && na >= 1) { laenge16(a[0], ax[0], &cx, 0, &v[2]); tf4_verschiebung(&f, 0, 0, v[2]); }
        else if (NAME("perspective") && na >= 1) { int32_t d = 0; if (laenge16(a[0], ax[0], &cx, 0, &d) && d > 0) t4_perspektive(&f, d); }
        else if ((NAME("scale") || NAME("scale3d")) && na >= 1) { int32_t sx = FP, sy, sz = FP; zahl16(a[0], ax[0], &sx); sy = (na >= 2 || NAME("scale3d")) ? FP : sx; if (na >= 2) zahl16(a[1], ax[1], &sy); if (na >= 3) zahl16(a[2], ax[2], &sz); t4_skala(&f, sx, sy, sz); }
        else if (NAME("scalex") && na >= 1) { int32_t sx = FP; zahl16(a[0], ax[0], &sx); t4_skala(&f, sx, FP, FP); }
        else if (NAME("scaley") && na >= 1) { int32_t sy = FP; zahl16(a[0], ax[0], &sy); t4_skala(&f, FP, sy, FP); }
        else if (NAME("scalez") && na >= 1) { int32_t sz = FP; zahl16(a[0], ax[0], &sz); t4_skala(&f, FP, FP, sz); }
        else if ((NAME("rotate") || NAME("rotatez")) && na >= 1) { if (tf_winkel(a[0], ax[0], &mg)) t4_drehung(&f, 0, 0, FP, mg); }
        else if (NAME("rotatex") && na >= 1) { if (tf_winkel(a[0], ax[0], &mg)) t4_drehung(&f, FP, 0, 0, mg); }
        else if (NAME("rotatey") && na >= 1) { if (tf_winkel(a[0], ax[0], &mg)) t4_drehung(&f, 0, FP, 0, mg); }
        else if (NAME("rotate3d") && na >= 4) { int32_t zx, zy, zz; if (zahl16(a[0], ax[0], &zx) && zahl16(a[1], ax[1], &zy) && zahl16(a[2], ax[2], &zz) && tf_winkel(a[3], ax[3], &mg)) t4_drehung(&f, zx, zy, zz, mg); }
        else if (NAME("skew") || NAME("skewx") || NAME("skewy")) {
            int32_t g1 = 0, g2 = 0;
            if (na >= 1) tf_winkel(a[0], ax[0], &g1);
            if (na >= 2) tf_winkel(a[1], ax[1], &g2);
            struct mat m2; tf_einheit(&m2);
            if (NAME("skewy")) m2.b = tan16(g1); else { m2.c = tan16(g1); m2.b = tan16(g2); }
            t4_aus_2d(&f, &m2);
        }
        #undef NAME
        tf4_mul(&acc, &acc, &f);
        p = q;
    }
    *res = acc; return 1;
}

int tf4_stil(const struct style* st, int w, int h, struct mat4* m) {
    if (!st->transform && !st->tr_translate && !st->tr_rotate && !st->tr_scale) return 0;
    struct mat4 acc, f; tf4_einheit(&acc);
    struct vctx cx; memset(&cx, 0, sizeof cx); cx.font_px = st->font_px; cx.root_px = 16; extern int lay_vw, lay_vh; cx.vw = lay_vw; cx.vh = lay_vh;
    if (st->tr_translate) {
        const char* e = st->tr_translate + strlen(st->tr_translate); const char* p = st->tr_translate; const char* wd; int n; int32_t v[3] = {0, 0, 0}; int k = 0;
        while ((n = wort_n(&p, e, &wd)) > 0 && k < 3) { laenge16(wd, wd + n, &cx, k == 0 ? w : k == 1 ? h : 0, &v[k]); k++; }
        tf4_verschiebung(&f, v[0], v[1], v[2]); tf4_mul(&acc, &acc, &f);
    }
    if (st->tr_rotate) {
        const char* e = st->tr_rotate + strlen(st->tr_rotate); const char* p = st->tr_rotate; const char* wd; int n; int32_t ax3[3] = {0, 0, FP}; int32_t mg = 0; int nz = 0, gef = 0;
        while ((n = wort_n(&p, e, &wd)) > 0) {
            if (n == 1 && (wd[0] | 32) == 'x') { ax3[0] = FP; ax3[1] = 0; ax3[2] = 0; }
            else if (n == 1 && (wd[0] | 32) == 'y') { ax3[0] = 0; ax3[1] = FP; ax3[2] = 0; }
            else if (n == 1 && (wd[0] | 32) == 'z') { ax3[0] = 0; ax3[1] = 0; ax3[2] = FP; }
            else if (tf_winkel(wd, wd + n, &mg)) { gef = 1; break; }
            else { int32_t zz; if (zahl16(wd, wd + n, &zz) && nz < 3) { if (nz == 0) { ax3[0] = ax3[1] = ax3[2] = 0; } ax3[nz++] = zz; } }
        }
        if (gef) { t4_drehung(&f, ax3[0], ax3[1], ax3[2], mg); tf4_mul(&acc, &acc, &f); }
    }
    if (st->tr_scale) {
        const char* e = st->tr_scale + strlen(st->tr_scale); const char* p = st->tr_scale; const char* wd; int n; int32_t v[3] = {FP, 0, FP}; int k = 0;
        while ((n = wort_n(&p, e, &wd)) > 0 && k < 3) { int32_t vv; if (zahl16(wd, wd + n, &vv)) v[k++] = vv; }
        if (k == 1) v[1] = v[0]; else if (k == 0) v[1] = FP;
        t4_skala(&f, v[0], v[1], v[2]); tf4_mul(&acc, &acc, &f);
    }
    if (st->transform) { struct mat4 t; if (liste4(st->transform, w, h, st->font_px, &t)) tf4_mul(&acc, &acc, &t); }
    int32_t ox, oy, oz; ursprung3(st->transform_origin, w, h, st->font_px, &ox, &oy, &oz);
    struct mat4 zu, weg; tf4_verschiebung(&zu, ox, oy, oz); tf4_verschiebung(&weg, -ox, -oy, -oz);
    tf4_mul(&acc, &zu, &acc); tf4_mul(&acc, &acc, &weg);
    *m = acc; return 1;
}

int tf4_perspektive(const struct style* pst, int pw, int ph, int dx, int dy, struct mat4* m) {
    if (!pst || !pst->perspective) return 0;
    struct vctx cx; memset(&cx, 0, sizeof cx); cx.font_px = pst->font_px; cx.root_px = 16; extern int lay_vw, lay_vh; cx.vw = lay_vw; cx.vh = lay_vh;
    const char* s = pst->perspective; const char* e = s + strlen(s); int32_t d = 0;
    const char* x = css_ws(s, e);
    if (!laenge16(x, e, &cx, 0, &d) || d <= 0) return 0;
    int32_t ox, oy; ursprung(pst->perspective_origin, pw, ph, pst->font_px, &ox, &oy);
    struct mat4 zu, weg, pp;
    tf4_verschiebung(&zu, ox + dx * FP, oy + dy * FP, 0); tf4_verschiebung(&weg, -(ox + dx * FP), -(oy + dy * FP), 0);
    t4_perspektive(&pp, d);
    tf4_mul(m, &zu, &pp); tf4_mul(m, m, &weg);
    return 1;
}

int tf4_zu_mat(const struct mat4* M, struct mat* o) {
    int64_t i = M->m[15];
    if (i < ONE / 4096) return 0;
    #define Q16(v) kl32(k64((v)) * FP / i)
    o->a = Q16(M->m[0]); o->c = Q16(M->m[1]); o->e = Q16(M->m[3]);
    o->b = Q16(M->m[4]); o->d = Q16(M->m[5]); o->f = Q16(M->m[7]);
    #undef Q16
    int64_t g = M->m[12], h = M->m[13], lim = (int64_t)1 << 34;
    if (g > lim) g = lim; if (g < -lim) g = -lim; if (h > lim) h = lim; if (h < -lim) h = -lim;
    o->g = kl32((g << TF_GS) / i); o->h = kl32((h << TF_GS) / i);
    return 1;
}
int64_t tf4_tiefe(const struct mat4* M, int64_t x, int64_t y) {
    return (int64_t)((((i128)M->m[8] * x + (i128)M->m[9] * y) >> TF_GS) + (M->m[11] >> 12));
}

int tf_stil_eltern(const struct style* st, const struct style* pst, int w, int h, int pw, int ph, int pdx, int pdy, struct mat* m) {
    if (!tf_hat_3d(st)) return tf_stil(st, w, h, m);
    struct mat4 L, P;
    if (!tf4_stil(st, w, h, &L)) return 0;
    if (tf4_perspektive(pst, pw, ph, pdx, pdy, &P)) tf4_mul(&L, &P, &L);
    return tf4_zu_mat(&L, m);
}
