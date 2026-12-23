/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#pragma GCC optimize("O2")
#include "cssint.h"
int g_cq_benutzt;
#include "string.h"

/* ─── Textwerkzeuge ─── */
static inline char lc(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }

int css_ci_gleich(const char* a, int alen, const char* b) {
    int i = 0;
    for (; i < alen && b[i]; i++) if (lc(a[i]) != lc(b[i])) return 0;
    return i == alen && !b[i];
}
int css_ci_praefix(const char* a, int alen, const char* b) {
    for (int i = 0; b[i]; i++) { if (i >= alen) return 0; if (lc(a[i]) != lc(b[i])) return 0; }
    return 1;
}
const char* css_ws(const char* s, const char* e) {
    while (s < e && (*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r' || *s == '\f')) s++;
    return s;
}
const char* css_token_ende(const char* s, const char* e) {
    int tiefe = 0;
    char q = 0;
    while (s < e) {
        char c = *s;
        if (q) { if (c == '\\' && s + 1 < e) s++; else if (c == q) q = 0; s++; continue; }
        if (c == '"' || c == '\'') { q = c; s++; continue; }
        if (c == '(') tiefe++;
        else if (c == ')') { if (tiefe > 0) tiefe--; }
        else if (tiefe == 0 && (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == ',' || c == '/')) break;
        s++;
    }
    return s;
}

/* ─── Zahlen ─── */
int css_zahl1000(const char* s, const char* e, int* out) {
    const char* p = s;
    int neg = 0;
    if (p < e && (*p == '+' || *p == '-')) { neg = *p == '-'; p++; }
    long ip = 0, fp = 0, fd = 1; int digits = 0;
    while (p < e && *p >= '0' && *p <= '9') { if (ip < 100000000) ip = ip * 10 + (*p - '0'); p++; digits++; }
    if (p < e && *p == '.' && p + 1 < e && p[1] >= '0' && p[1] <= '9') {
        p++;
        while (p < e && *p >= '0' && *p <= '9') { if (fd < 1000) { fp = fp * 10 + (*p - '0'); fd *= 10; } p++; digits++; }
    }
    if (!digits) return 0;
    long v = ip * 1000 + (fp * 1000) / fd;
    /* Exponent (1e3) */
    if (p < e && (*p == 'e' || *p == 'E') && p + 1 < e) {
        const char* q = p + 1; int en = 0;
        if (*q == '+' || *q == '-') { en = *q == '-'; q++; }
        if (q < e && *q >= '0' && *q <= '9') {
            int ex = 0; while (q < e && *q >= '0' && *q <= '9') { ex = ex * 10 + (*q - '0'); q++; if (ex > 9) break; }
            if (en) { while (ex-- > 0) v /= 10; } else { while (ex-- > 0 && v < 100000000L) v *= 10; }
            p = q;
        }
    }
    if (v > 2000000000L) v = 2000000000L;
    *out = neg ? -(int)v : (int)v;
    return (int)(p - s);
}

/* ─── Farben ─── */
struct fn { const char* n; uint32_t v; };
static const struct fn FARBEN[] = {
    {"aliceblue",0xF0F8FF},{"antiquewhite",0xFAEBD7},{"aqua",0x00FFFF},{"aquamarine",0x7FFFD4},{"azure",0xF0FFFF},{"beige",0xF5F5DC},
    {"bisque",0xFFE4C4},{"black",0x000000},{"blanchedalmond",0xFFEBCD},{"blue",0x0000FF},{"blueviolet",0x8A2BE2},{"brown",0xA52A2A},
    {"burlywood",0xDEB887},{"cadetblue",0x5F9EA0},{"chartreuse",0x7FFF00},{"chocolate",0xD2691E},{"coral",0xFF7F50},
    {"cornflowerblue",0x6495ED},{"cornsilk",0xFFF8DC},{"crimson",0xDC143C},{"cyan",0x00FFFF},{"darkblue",0x00008B},{"darkcyan",0x008B8B},
    {"darkgoldenrod",0xB8860B},{"darkgray",0xA9A9A9},{"darkgreen",0x006400},{"darkgrey",0xA9A9A9},{"darkkhaki",0xBDB76B},
    {"darkmagenta",0x8B008B},{"darkolivegreen",0x556B2F},{"darkorange",0xFF8C00},{"darkorchid",0x9932CC},{"darkred",0x8B0000},
    {"darksalmon",0xE9967A},{"darkseagreen",0x8FBC8F},{"darkslateblue",0x483D8B},{"darkslategray",0x2F4F4F},{"darkslategrey",0x2F4F4F},
    {"darkturquoise",0x00CED1},{"darkviolet",0x9400D3},{"deeppink",0xFF1493},{"deepskyblue",0x00BFFF},{"dimgray",0x696969},
    {"dimgrey",0x696969},{"dodgerblue",0x1E90FF},{"firebrick",0xB22222},{"floralwhite",0xFFFAF0},{"forestgreen",0x228B22},
    {"fuchsia",0xFF00FF},{"gainsboro",0xDCDCDC},{"ghostwhite",0xF8F8FF},{"gold",0xFFD700},{"goldenrod",0xDAA520},{"gray",0x808080},
    {"green",0x008000},{"greenyellow",0xADFF2F},{"grey",0x808080},{"honeydew",0xF0FFF0},{"hotpink",0xFF69B4},{"indianred",0xCD5C5C},
    {"indigo",0x4B0082},{"ivory",0xFFFFF0},{"khaki",0xF0E68C},{"lavender",0xE6E6FA},{"lavenderblush",0xFFF0F5},{"lawngreen",0x7CFC00},
    {"lemonchiffon",0xFFFACD},{"lightblue",0xADD8E6},{"lightcoral",0xF08080},{"lightcyan",0xE0FFFF},{"lightgoldenrodyellow",0xFAFAD2},
    {"lightgray",0xD3D3D3},{"lightgreen",0x90EE90},{"lightgrey",0xD3D3D3},{"lightpink",0xFFB6C1},{"lightsalmon",0xFFA07A},
    {"lightseagreen",0x20B2AA},{"lightskyblue",0x87CEFA},{"lightslategray",0x778899},{"lightslategrey",0x778899},
    {"lightsteelblue",0xB0C4DE},{"lightyellow",0xFFFFE0},{"lime",0x00FF00},{"limegreen",0x32CD32},{"linen",0xFAF0E6},{"magenta",0xFF00FF},
    {"maroon",0x800000},{"mediumaquamarine",0x66CDAA},{"mediumblue",0x0000CD},{"mediumorchid",0xBA55D3},{"mediumpurple",0x9370DB},
    {"mediumseagreen",0x3CB371},{"mediumslateblue",0x7B68EE},{"mediumspringgreen",0x00FA9A},{"mediumturquoise",0x48D1CC},
    {"mediumvioletred",0xC71585},{"midnightblue",0x191970},{"mintcream",0xF5FFFA},{"mistyrose",0xFFE4E1},{"moccasin",0xFFE4B5},
    {"navajowhite",0xFFDEAD},{"navy",0x000080},{"oldlace",0xFDF5E6},{"olive",0x808000},{"olivedrab",0x6B8E23},{"orange",0xFFA500},
    {"orangered",0xFF4500},{"orchid",0xDA70D6},{"palegoldenrod",0xEEE8AA},{"palegreen",0x98FB98},{"paleturquoise",0xAFEEEE},
    {"palevioletred",0xDB7093},{"papayawhip",0xFFEFD5},{"peachpuff",0xFFDAB9},{"peru",0xCD853F},{"pink",0xFFC0CB},{"plum",0xDDA0DD},
    {"powderblue",0xB0E0E6},{"purple",0x800080},{"rebeccapurple",0x663399},{"red",0xFF0000},{"rosybrown",0xBC8F8F},{"royalblue",0x4169E1},
    {"saddlebrown",0x8B4513},{"salmon",0xFA8072},{"sandybrown",0xF4A460},{"seagreen",0x2E8B57},{"seashell",0xFFF5EE},{"sienna",0xA0522D},
    {"silver",0xC0C0C0},{"skyblue",0x87CEEB},{"slateblue",0x6A5ACD},{"slategray",0x708090},{"slategrey",0x708090},{"snow",0xFFFAFA},
    {"springgreen",0x00FF7F},{"steelblue",0x4682B4},{"tan",0xD2B48C},{"teal",0x008080},{"thistle",0xD8BFD8},{"tomato",0xFF6347},
    {"turquoise",0x40E0D0},{"violet",0xEE82EE},{"wheat",0xF5DEB3},{"white",0xFFFFFF},{"whitesmoke",0xF5F5F5},{"yellow",0xFFFF00},
    {"yellowgreen",0x9ACD32},
};
#define FARBEN_N ((int)(sizeof FARBEN / sizeof FARBEN[0]))

static int cmp_name(const char* a, int alen, const char* b) {
    int i = 0;
    for (; i < alen && b[i]; i++) { char x = lc(a[i]), y = b[i]; if (x != y) return x < y ? -1 : 1; }
    if (i < alen) return 1;
    if (b[i]) return -1;
    return 0;
}

static int hexv(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + c - 'a';
    if (c >= 'A' && c <= 'F') return 10 + c - 'A';
    return -1;
}

static int klemme(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

static uint32_t hsl_rgb(int h, int s1000, int l1000, int a) {
    h %= 360; if (h < 0) h += 360;
    int t = 2 * l1000 - 1000; if (t < 0) t = -t;
    int c = (1000 - t) * s1000 / 1000;
    int hh = h * 1000 / 60;                       /* 0..6000 */
    int m2 = hh % 2000 - 1000; if (m2 < 0) m2 = -m2;
    int x = c * (1000 - m2) / 1000;
    int r = 0, g = 0, b = 0;
    switch (hh / 1000) { case 0: r = c; g = x; break; case 1: r = x; g = c; break; case 2: g = c; b = x; break;
                          case 3: g = x; b = c; break; case 4: r = x; b = c; break; default: r = c; b = x; break; }
    int m = l1000 - c / 2;
    r = klemme((r + m) * 255 / 1000, 0, 255); g = klemme((g + m) * 255 / 1000, 0, 255); b = klemme((b + m) * 255 / 1000, 0, 255);
    return ((uint32_t)a << 24) | ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
}

/* Zahl oder Prozent: out in 1/1000 (Zahl) bzw. in 1/1000 von 100% fuer Prozent (pct=1) */
static int farbarg(const char** pp, const char* e, int* out, int* pct) {
    const char* p = css_ws(*pp, e);
    int n = css_zahl1000(p, e, out);
    if (!n) return 0;
    p += n; *pct = 0;
    if (p < e && *p == '%') { *pct = 1; p++; }
    else if (css_ci_praefix(p, (int)(e - p), "deg")) { p += 3; }
    else if (css_ci_praefix(p, (int)(e - p), "turn")) { *out = *out * 360; p += 4; }
    else if (css_ci_praefix(p, (int)(e - p), "rad")) { *out = *out * 57; p += 3; }
    *pp = p;
    return 1;
}

static int farbe_fn(const char* s, const char* e, uint32_t* out, int hsl) {
    const char* p = s;
    while (p < e && *p != '(') p++;
    if (p >= e) return 0;
    p++;
    int v[4], pc[4], n = 0;
    for (;;) {
        p = css_ws(p, e);
        if (p < e && (*p == ')')) { p++; break; }
        if (p >= e) return 0;
        if (n < 4) { if (!farbarg(&p, e, &v[n], &pc[n])) { if (css_ci_praefix(p, (int)(e - p), "none")) { v[n] = 0; pc[n] = 0; p += 4; } else return 0; } n++; }
        else { if (!farbarg(&p, e, &v[3], &pc[3])) return 0; }
        p = css_ws(p, e);
        if (p < e && (*p == ',' || *p == '/')) p++;
    }
    if (n < 3) return 0;
    int a = 255;
    if (n >= 4) a = pc[3] ? (int)(((long)v[3] * 255 + 50000) / 100000) : (int)(((long)v[3] * 255 + 500) / 1000);
    a = klemme(a, 0, 255);
    if (hsl) {
        int h = v[0] / 1000;
        int sat = klemme(v[1] / 100, 0, 1000), lig = klemme(v[2] / 100, 0, 1000);   /* 1/1000 von 100% */
        *out = hsl_rgb(h, sat, lig, a);
        return (int)(p - s);
    }
    int c3[3];
    for (int i = 0; i < 3; i++) c3[i] = klemme(pc[i] ? (int)((long)v[i] * 255 / 100000) : v[i] / 1000, 0, 255);
    *out = ((uint32_t)a << 24) | ((uint32_t)c3[0] << 16) | ((uint32_t)c3[1] << 8) | (uint32_t)c3[2];
    return (int)(p - s);
}

int css_farbe(const char* s, const char* e, uint32_t* out) {
    s = css_ws(s, e);
    if (s >= e) return 0;
    if (*s == '#') {
        int d[8], n = 0;
        while (n < 8 && s + 1 + n < e) { int h = hexv(s[1 + n]); if (h < 0) break; d[n++] = h; }
        if (n == 6 || n == 8) {
            uint32_t v = 0; for (int i = 0; i < 6; i++) v = (v << 4) | (uint32_t)d[i];
            uint32_t a = 255; if (n == 8) a = (uint32_t)(d[6] * 16 + d[7]);
            *out = (a << 24) | v; return 1 + n;
        }
        if (n == 3 || n == 4) {
            uint32_t v = 0; for (int i = 0; i < 3; i++) v = (v << 8) | (uint32_t)(d[i] * 17);
            uint32_t a = 255; if (n == 4) a = (uint32_t)(d[3] * 17);
            *out = (a << 24) | v; return 1 + n;
        }
        return 0;
    }
    int len = 0;
    while (s + len < e && ((s[len] >= 'a' && s[len] <= 'z') || (s[len] >= 'A' && s[len] <= 'Z') || s[len] == '-' || (s[len] >= '0' && s[len] <= '9'))) len++;
    if (len == 0) return 0;
    if (s + len < e && s[len] == '(') {
        /* Funktion: bis zur passenden Klammer */
        int tiefe = 0; const char* q = s + len;
        for (; q < e; q++) { if (*q == '(') tiefe++; else if (*q == ')') { tiefe--; if (tiefe == 0) { q++; break; } } }
        if (css_ci_gleich(s, len, "rgb") || css_ci_gleich(s, len, "rgba")) { uint32_t c; if (farbe_fn(s, q, &c, 0)) { *out = c; return (int)(q - s); } return 0; }
        if (css_ci_gleich(s, len, "hsl") || css_ci_gleich(s, len, "hsla")) { uint32_t c; if (farbe_fn(s, q, &c, 1)) { *out = c; return (int)(q - s); } return 0; }
        if (css_ci_gleich(s, len, "light-dark")) { const char* a = s + len + 1; int n = css_farbe(a, q, out); return n ? (int)(q - s) : 0; }
        return 0;
    }
    if (css_ci_gleich(s, len, "transparent")) { *out = 0; return len; }
    if (css_ci_gleich(s, len, "currentcolor")) { *out = COL_CURRENT; return len; }
    int lo = 0, hi = FARBEN_N - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        int c = cmp_name(s, len, FARBEN[mid].n);
        if (c == 0) { *out = 0xFF000000u | FARBEN[mid].v; return len; }
        if (c < 0) hi = mid - 1; else lo = mid + 1;
    }
    /* Systemfarben (grob) */
    if (css_ci_gleich(s, len, "canvas") || css_ci_gleich(s, len, "field") || css_ci_gleich(s, len, "window")) { *out = 0xFFFFFFFFu; return len; }
    if (css_ci_gleich(s, len, "canvastext") || css_ci_gleich(s, len, "fieldtext") || css_ci_gleich(s, len, "windowtext")) { *out = 0xFF000000u; return len; }
    if (css_ci_gleich(s, len, "linktext")) { *out = 0xFF0000EEu; return len; }
    if (css_ci_gleich(s, len, "buttonface")) { *out = 0xFFEFEFEFu; return len; }
    if (css_ci_gleich(s, len, "buttontext")) { *out = 0xFF000000u; return len; }
    return 0;
}

/* ─── Laengen / calc() ─── */
struct cval { long px; long pct; int plain; int err; };    /* px in 1/64 Pixel, pct in Zehntelprozent*64 */

struct ce { const char* p; const char* e; const struct vctx* cx; int err; int tiefe; };

static struct cval cv_sum(struct ce* c);

int g_css_zoom_pm = 1000;
void css_zoom_setzen(int prozent) { if (prozent < 25) prozent = 25; if (prozent > 500) prozent = 500; g_css_zoom_pm = prozent * 10; }
int css_zoom_prozent(void) { return g_css_zoom_pm / 10; }
/* absolute Laenge (1/64 px, ungezoomt) -> gezoomt; ein Wert ab 1 px bleibt mindestens 1 Geraetepixel (Rahmen verschwinden nicht) */
static long zoom64(long v) {
    if (g_css_zoom_pm == 1000) return v;
    long r = v * g_css_zoom_pm / 1000;
    if (v >= 64 && r < 64) r = 64; else if (v <= -64 && r > -64) r = -64;
    return r;
}
static long einheit64_roh(const char* u, int ulen, int num1000, const struct vctx* cx, int* pct, int* ok);
static long einheit64(const char* u, int ulen, int num1000, const struct vctx* cx, int* pct, int* ok) {
    long r = einheit64_roh(u, ulen, num1000, cx, pct, ok);
    if (*ok && !*pct && ulen > 0 && (css_ci_gleich(u, ulen, "px") || css_ci_gleich(u, ulen, "pt") || css_ci_gleich(u, ulen, "pc") || css_ci_gleich(u, ulen, "in") ||
                                     css_ci_gleich(u, ulen, "cm") || css_ci_gleich(u, ulen, "mm") || css_ci_gleich(u, ulen, "q"))) r = zoom64(r);
    return r;
}
static long einheit64_roh(const char* u, int ulen, int num1000, const struct vctx* cx, int* pct, int* ok) {
    /* num1000 = Zahl*1000. Ergebnis in 1/64 Pixel; pct=1 -> Ergebnis ist Zehntelprozent*64 */
    *pct = 0; *ok = 1;
    long n = num1000;
    if (ulen == 0) return -1;                       /* ohne Einheit: Aufrufer entscheidet */
    if (css_ci_gleich(u, ulen, "px")) return n * 64 / 1000;
    if (css_ci_gleich(u, ulen, "%")) { *pct = 1; return n * 10 * 64 / 1000; }
    if (css_ci_gleich(u, ulen, "em")) return n * cx->font_px * 64 / 1000;
    if (css_ci_gleich(u, ulen, "rem")) return n * cx->root_px * 64 / 1000;
    if (css_ci_gleich(u, ulen, "ch")) {   /* ch = Vorschub der Ziffer "0" in der aktuellen Schrift (CSS Values 4) */
        extern int txt_adv16_fett(uint32_t c, int px, int mono, int fett);
        int px = cx->font_px > 0 ? cx->font_px : 16;
        return n * (long)txt_adv16_fett('0', px, cx->mono, 0) * 4 / 1000;
    }
    if (css_ci_gleich(u, ulen, "ex")) return n * cx->font_px * 32 / 1000;
    if (css_ci_gleich(u, ulen, "cqw") || css_ci_gleich(u, ulen, "cqi")) { g_cq_benutzt = 1; return n * (cx->cqw > 0 ? cx->cqw : cx->vw) * 64 / 100000; }
    if (css_ci_gleich(u, ulen, "cqh") || css_ci_gleich(u, ulen, "cqb")) { g_cq_benutzt = 1; return n * (cx->cqh > 0 ? cx->cqh : cx->vh) * 64 / 100000; }
    if (css_ci_gleich(u, ulen, "cqmin") || css_ci_gleich(u, ulen, "cqmax")) {
        g_cq_benutzt = 1; int a = cx->cqw > 0 ? cx->cqw : cx->vw, b = cx->cqh > 0 ? cx->cqh : cx->vh;
        int mn = a < b ? a : b, mx = a > b ? a : b; return n * (ulen == 5 ? mn : mx) * 64 / 100000;
    }
    if (css_ci_gleich(u, ulen, "vw") || css_ci_gleich(u, ulen, "dvw") || css_ci_gleich(u, ulen, "svw") || css_ci_gleich(u, ulen, "lvw")) return n * cx->vw * 64 / 100000;
    if (css_ci_gleich(u, ulen, "vh") || css_ci_gleich(u, ulen, "dvh") || css_ci_gleich(u, ulen, "svh") || css_ci_gleich(u, ulen, "lvh")) return n * cx->vh * 64 / 100000;
    if (css_ci_gleich(u, ulen, "vmin")) return n * (cx->vw < cx->vh ? cx->vw : cx->vh) * 64 / 100000;
    if (css_ci_gleich(u, ulen, "vmax")) return n * (cx->vw > cx->vh ? cx->vw : cx->vh) * 64 / 100000;
    if (css_ci_gleich(u, ulen, "pt")) return n * 64 * 4 / 3 / 1000;
    if (css_ci_gleich(u, ulen, "pc")) return n * 64 * 16 / 1000;
    if (css_ci_gleich(u, ulen, "in")) return n * 64 * 96 / 1000;
    if (css_ci_gleich(u, ulen, "cm")) return n * 64 * 3780 / 100 / 1000;
    if (css_ci_gleich(u, ulen, "mm")) return n * 64 * 378 / 100 / 1000;
    if (css_ci_gleich(u, ulen, "q")) return n * 64 * 945 / 1000 / 1000;
    *ok = 0;
    return 0;
}

static struct cval cv_atom(struct ce* c) {
    struct cval v = {0, 0, 0, 0};
    c->p = css_ws(c->p, c->e);
    if (c->p >= c->e) { c->err = 1; return v; }
    if (*c->p == '(') {
        c->p++;
        v = cv_sum(c);
        c->p = css_ws(c->p, c->e);
        if (c->p < c->e && *c->p == ')') c->p++; else c->err = 1;
        return v;
    }
    /* Funktion? */
    const char* q = c->p; int fl = 0;
    while (q < c->e && ((*q >= 'a' && *q <= 'z') || (*q >= 'A' && *q <= 'Z') || *q == '-')) { q++; fl++; }
    if (fl && q < c->e && *q == '(') {
        const char* name = c->p; c->p = q + 1;
        if (++c->tiefe > 8) { c->err = 1; return v; }
        int ismin = css_ci_gleich(name, fl, "min"), ismax = css_ci_gleich(name, fl, "max"), isclamp = css_ci_gleich(name, fl, "clamp");
        if (ismin || ismax || isclamp) {
            struct cval a[4]; int n = 0;
            for (;;) {
                if (n < 4) a[n++] = cv_sum(c); else { (void)cv_sum(c); }
                c->p = css_ws(c->p, c->e);
                if (c->p < c->e && *c->p == ',') { c->p++; continue; }
                break;
            }
            if (c->p < c->e && *c->p == ')') c->p++; else c->err = 1;
            c->tiefe--;
            int hat_pct = 0; for (int i = 0; i < n; i++) if (a[i].pct) hat_pct = 1;
            if (n == 0) { c->err = 1; return v; }
            if (hat_pct) return (isclamp && n >= 2) ? a[1] : a[0];   /* Annaeherung: Prozent kann hier nicht verglichen werden */
            if (isclamp && n >= 3) { long x = a[1].px; if (x < a[0].px) x = a[0].px; if (x > a[2].px) x = a[2].px; v.px = x; return v; }
            v = a[0];
            for (int i = 1; i < n; i++) { if (ismin && a[i].px < v.px) v = a[i]; if (ismax && a[i].px > v.px) v = a[i]; }
            return v;
        }
        /* calc(), -webkit-calc(), ... und unbekannte Funktionen: Inhalt */
        v = cv_sum(c);
        c->p = css_ws(c->p, c->e);
        if (c->p < c->e && *c->p == ')') c->p++; else c->err = 1;
        c->tiefe--;
        return v;
    }
    int n1000;
    int n = css_zahl1000(c->p, c->e, &n1000);
    if (!n) { c->err = 1; return v; }
    c->p += n;
    const char* u = c->p; int ul = 0;
    while (c->p < c->e && ((*c->p >= 'a' && *c->p <= 'z') || (*c->p >= 'A' && *c->p <= 'Z') || *c->p == '%')) { c->p++; ul++; if (*(c->p - 1) == '%') break; }
    if (ul == 0) { v.px = n1000; v.plain = 1; return v; }      /* reine Zahl: Zahl*1000 */
    int pct, ok;
    long r = einheit64(u, ul, n1000, c->cx, &pct, &ok);
    if (!ok) { c->err = 1; return v; }
    if (pct) v.pct = r; else v.px = r;
    return v;
}

/* reine Zahl wird als px=Zahl*1000, plain=1 gefuehrt; Multiplikation/Division skaliert korrekt */
static struct cval cv_term(struct ce* c) {
    struct cval a = cv_atom(c);
    for (;;) {
        c->p = css_ws(c->p, c->e);
        if (c->p >= c->e || (*c->p != '*' && *c->p != '/')) break;
        char op = *c->p++;
        struct cval b = cv_atom(c);
        if (op == '*') {
            if (b.plain) { a.px = a.px * b.px / 1000; a.pct = a.pct * b.px / 1000; a.plain = a.plain && 1; }
            else if (a.plain) { long n = a.px; a = b; a.px = a.px * n / 1000; a.pct = a.pct * n / 1000; a.plain = 0; }
            else c->err = 1;
        } else {
            if (b.plain && b.px != 0) { a.px = a.px * 1000 / b.px; a.pct = a.pct * 1000 / b.px; }
            else c->err = 1;
        }
    }
    return a;
}

static struct cval cv_sum(struct ce* c) {
    struct cval a = cv_term(c);
    for (;;) {
        const char* save = c->p;
        c->p = css_ws(c->p, c->e);
        if (c->p >= c->e) break;
        char op = *c->p;
        if (op != '+' && op != '-') { c->p = save; break; }
        c->p++;
        struct cval b = cv_term(c);
        if (a.plain && !b.plain) { a.px = a.px * 64 / 1000; a.plain = 0; }
        if (b.plain && !a.plain) { b.px = b.px * 64 / 1000; }
        if (op == '+') { a.px += b.px; a.pct += b.pct; } else { a.px -= b.px; a.pct -= b.pct; }
    }
    return a;
}

static void len_setzen(struct len* out, struct cval v) {
    out->k = LEN_PX;
    if (v.plain) { out->px = (int)(v.px / 1000); out->pct = 0; return; }   /* Zahl ohne Einheit: Pixel (0) */
    out->px = (int)((v.px + (v.px >= 0 ? 32 : -32)) / 64);
    out->pad = (int8_t)(v.px - (long)out->px * 64);
    long p = v.pct / 64;
    if (p > 32000) p = 32000;
    if (p < -32000) p = -32000;
    out->pct = (int16_t)p; out->pfr = (int8_t)(v.pct - p * 64);
    if (v.pct - p * 64 > 63 || v.pct - p * 64 < -63) out->pfr = 0;
}

int css_laenge(const char* s, const char* e, const struct vctx* cx, struct len* out) {
    const char* p = css_ws(s, e);
    if (p >= e) return 0;
    out->px = 0; out->pct = 0; out->pad = 0; out->pfr = 0; out->k = LEN_AUTO;
    /* Stichwoerter */
    int kl = 0;
    if ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p == '-' && p + 1 < e && ((p[1] >= 'a' && p[1] <= 'z') || (p[1] >= 'A' && p[1] <= 'Z'))))
        while (p + kl < e && ((p[kl] >= 'a' && p[kl] <= 'z') || (p[kl] >= 'A' && p[kl] <= 'Z') || p[kl] == '-')) kl++;
    if (kl > 0 && (p + kl >= e || p[kl] != '(')) {
        if (css_ci_gleich(p, kl, "auto")) { out->k = LEN_AUTO; return (int)(p + kl - s); }
        if (css_ci_gleich(p, kl, "none")) { out->k = LEN_NONE; return (int)(p + kl - s); }
        if (css_ci_gleich(p, kl, "min-content")) { out->k = LEN_MINC; return (int)(p + kl - s); }
        if (css_ci_gleich(p, kl, "max-content")) { out->k = LEN_MAXC; return (int)(p + kl - s); }
        if (css_ci_gleich(p, kl, "fit-content") || css_ci_gleich(p, kl, "-webkit-fit-content") || css_ci_gleich(p, kl, "-moz-fit-content")) { out->k = LEN_FIT; return (int)(p + kl - s); }
        if (css_ci_gleich(p, kl, "stretch") || css_ci_gleich(p, kl, "-webkit-fill-available") || css_ci_gleich(p, kl, "fill-available") || css_ci_gleich(p, kl, "fill") || css_ci_gleich(p, kl, "normal")) { out->k = LEN_AUTO; return (int)(p + kl - s); }
        /* Groessenwoerter fuer Rahmen */
        if (css_ci_gleich(p, kl, "thin")) { out->k = LEN_PX; out->px = CSS_Z(1); return (int)(p + kl - s); }
        if (css_ci_gleich(p, kl, "medium")) { out->k = LEN_PX; out->px = CSS_Z(3); return (int)(p + kl - s); }
        if (css_ci_gleich(p, kl, "thick")) { out->k = LEN_PX; out->px = CSS_Z(5); return (int)(p + kl - s); }
        return 0;
    }
    if (kl > 0 && p[kl] == '(' && css_ci_gleich(p, kl, "fit-content")) {
        int t = 0; const char* q = p + kl;
        for (; q < e; q++) { if (*q == '(') t++; else if (*q == ')') { t--; if (t == 0) { q++; break; } } }
        out->k = LEN_FIT; return (int)(q - s);
    }
    /* min()/max() mit genau zwei Argumenten (ein Pixel-, ein Prozentwert) auf oberster Ebene */
    if (kl > 0 && p[kl] == '(' && (css_ci_gleich(p, kl, "min") || css_ci_gleich(p, kl, "max"))) {
        int t = 0; const char* q = p + kl;
        const char* komma = 0;
        for (; q < e; q++) { if (*q == '(') t++; else if (*q == ')') { t--; if (t == 0) { q++; break; } } else if (*q == ',' && t == 1 && !komma) komma = q; }
        if (komma) {
            struct ce c1 = { p + kl + 1, komma, cx, 0, 0 }, c2 = { komma + 1, q - 1, cx, 0, 0 };
            struct cval a = cv_sum(&c1), b = cv_sum(&c2);
            if (!c1.err && !c2.err && ((a.pct != 0) != (b.pct != 0))) {
                struct cval pv = a.pct ? a : b, xv = a.pct ? b : a;
                out->k = css_ci_gleich(p, kl, "min") ? LEN_MIN : LEN_MAX;
                out->px = xv.plain ? (int)(xv.px / 1000) : (int)((xv.px + 32) / 64);
                if (!xv.plain) out->pad = (int8_t)(xv.px - (long)out->px * 64);
                long pp = pv.pct / 64; out->pct = (int16_t)(pp > 32000 ? 32000 : pp < -32000 ? -32000 : pp);
                return (int)(q - s);
            }
        }
    }
    struct ce c = { p, e, cx, 0, 0 };
    /* Nur einen einzelnen Wert/Ausdruck lesen: bei Funktion bis zur schliessenden Klammer, sonst eine Zahl+Einheit */
    const char* ende;
    if (kl > 0 && p[kl] == '(') {
        int t = 0; const char* q = p + kl;
        for (; q < e; q++) { if (*q == '(') t++; else if (*q == ')') { t--; if (t == 0) { q++; break; } } }
        ende = q;
        c.e = ende;
        struct cval v = cv_sum(&c);
        if (c.err) return 0;
        len_setzen(out, v);
        return (int)(ende - s);
    }
    int n1000;
    int n = css_zahl1000(p, e, &n1000);
    if (!n) return 0;
    const char* u = p + n; int ul = 0;
    if (u < e && *u == '%') ul = 1;
    else while (u + ul < e && ((u[ul] >= 'a' && u[ul] <= 'z') || (u[ul] >= 'A' && u[ul] <= 'Z'))) ul++;
    out->k = LEN_PX;
    if (ul == 0) {
        /* Zahl ohne Einheit: nur 0 ist eine gueltige Laenge; sonst als Pixel hinnehmen (alte Seiten: width="100") */
        out->px = n1000 / 1000;
        return n;
    }
    int pct, ok;
    long r = einheit64(u, ul, n1000, cx, &pct, &ok);
    if (!ok) return 0;
    if (pct) { long pp = r / 64; out->pct = (int16_t)(pp > 32000 ? 32000 : pp < -32000 ? -32000 : pp); if (pp == out->pct) out->pfr = (int8_t)(r - pp * 64); }
    else { out->px = (int)((r + (r >= 0 ? 32 : -32)) / 64); out->pad = (int8_t)(r - (long)out->px * 64); }
    return n + ul;
}

/* ─── var() ─── */
/* ─── Registrierte benutzerdefinierte Eigenschaften (@property, CSS.registerProperty) ─── */
struct preg { char name[48]; int nl; char syn[96]; int sl; int inh; char init[128]; int il; };
#define PREG_MAX 64
static struct preg g_preg[PREG_MAX]; static int g_preg_n, g_preg_nein;
void css_prop_leeren(void) { g_preg_n = 0; g_preg_nein = 0; }
static const struct preg* preg_suchen(const char* name, int nl) {
    for (int i = 0; i < g_preg_n; i++) if (g_preg[i].nl == nl && memcmp(g_preg[i].name, name, (size_t)nl) == 0) return &g_preg[i];
    return 0;
}
int css_prop_registrieren(const char* name, int nl, const char* syn, int sl, int inh, const char* init, int il) {
    if (nl <= 2 || nl >= (int)sizeof g_preg[0].name || sl < 0 || sl >= (int)sizeof g_preg[0].syn || il < 0 || il >= (int)sizeof g_preg[0].init) return 0;
    struct preg* p = (struct preg*)preg_suchen(name, nl);
    if (!p) { if (g_preg_n >= PREG_MAX) return 0; p = &g_preg[g_preg_n++]; }
    memcpy(p->name, name, (size_t)nl); p->nl = nl; memcpy(p->syn, syn, (size_t)sl); p->sl = sl; p->inh = inh; if (il) memcpy(p->init, init, (size_t)il); p->il = il;
    g_preg_nein = 0; for (int i = 0; i < g_preg_n; i++) if (!g_preg[i].inh) g_preg_nein++;
    return 1;
}
int css_prop_nicht_erbend(int i, const char** name, int* nl, const char** init, int* il) {   /* i-te nicht erbende Eigenschaft (0..) */
    if (!g_preg_nein) return 0;
    for (int k = 0, z = 0; k < g_preg_n; k++) if (!g_preg[k].inh) { if (z++ == i) { *name = g_preg[k].name; *nl = g_preg[k].nl; *init = g_preg[k].il ? g_preg[k].init : 0; *il = g_preg[k].il; return 1; } }
    return 0;
}
int css_prop_nein_anzahl(void) { return g_preg_nein; }

static const char* zahl_ende(const char* p, const char* e) {
    const char* q = p; if (q < e && (*q == '+' || *q == '-')) q++;
    const char* s = q; while (q < e && *q >= '0' && *q <= '9') q++;
    if (q < e && *q == '.') { q++; while (q < e && *q >= '0' && *q <= '9') q++; }
    if (q == s || (q == s + 1 && *s == '.')) return 0;
    if (q < e && (*q == 'e' || *q == 'E') && q + 1 < e && ((q[1] >= '0' && q[1] <= '9') || ((q[1] == '+' || q[1] == '-') && q + 2 < e && q[2] >= '0' && q[2] <= '9'))) { q += 2; while (q < e && *q >= '0' && *q <= '9') q++; }
    return q;
}
static int einheit_in(const char* u, int ul, const char* liste) {   /* liste: Einheiten mit Leerzeichen getrennt */
    const char* p = liste;
    while (*p) { const char* q = p; while (*q && *q != ' ') q++; if ((int)(q - p) == ul && css_ci_praefix(u, ul, p)) return 1; p = *q ? q + 1 : q; }
    return 0;
}
static int token_passt(const char* t, int tl, const char* typ, int typl) {   /* ein Wert gegen eine Syntaxkomponente (ohne Multiplikator) */
    if (tl <= 0) return 0;
    const char* e = t + tl;
    if (typl >= 2 && typ[0] == '<') {
        const char* n = typ + 1; int nl = typl - 2;
        if (css_ci_gleich(n, nl, "color")) { uint32_t c; return css_farbe(t, e, &c) == tl; }
        if (css_ci_gleich(n, nl, "number")) { const char* q = zahl_ende(t, e); return q == e; }
        if (css_ci_gleich(n, nl, "integer")) { const char* q = zahl_ende(t, e); if (q != e) return 0; for (const char* c = t; c < e; c++) if (*c == '.' || *c == 'e' || *c == 'E') return 0; return 1; }
        const char* q = zahl_ende(t, e);
        if (css_ci_gleich(n, nl, "percentage")) return q && q + 1 == e && *q == '%';
        if (css_ci_gleich(n, nl, "length") || css_ci_gleich(n, nl, "length-percentage")) {
            if (!q) return 0;
            if (q == e) { for (const char* c = t; c < e; c++) if (*c != '0' && *c != '.' && *c != '+' && *c != '-') return 0; return 1; }   /* nackte 0 */
            if (*q == '%') return q + 1 == e && css_ci_gleich(n, nl, "length-percentage");
            return einheit_in(q, (int)(e - q), "px em rem ex ch vw vh vmin vmax pt pc cm mm in q lh svh svw dvh dvw lvh lvw cqw cqh");
        }
        if (css_ci_gleich(n, nl, "angle")) return q && q != e && einheit_in(q, (int)(e - q), "deg rad grad turn");
        if (css_ci_gleich(n, nl, "time")) return q && q != e && einheit_in(q, (int)(e - q), "s ms");
        if (css_ci_gleich(n, nl, "resolution")) return q && q != e && einheit_in(q, (int)(e - q), "dpi dpcm dppx x");
        if (css_ci_gleich(n, nl, "url")) return tl > 5 && css_ci_praefix(t, tl, "url(");
        if (css_ci_gleich(n, nl, "image")) return (tl > 5 && css_ci_praefix(t, tl, "url(")) || (tl > 10 && (css_ci_praefix(t, tl, "linear-gradient(") || css_ci_praefix(t, tl, "radial-gradient(") || css_ci_praefix(t, tl, "conic-gradient(") || css_ci_praefix(t, tl, "repeating-")));
        if (css_ci_gleich(n, nl, "transform-function") || css_ci_gleich(n, nl, "transform-list")) return t[tl - 1] == ')';
        if (css_ci_gleich(n, nl, "custom-ident")) { for (const char* c = t; c < e; c++) { char ch = *c; if (!((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '-' || ch == '_' || (unsigned char)ch >= 0x80)) return 0; } return !(*t >= '0' && *t <= '9'); }
        return 1;      /* unbekannter Typ: nicht pruefen */
    }
    return tl == typl && css_ci_praefix(t, tl, typ);       /* Schluesselwort */
}
int css_syntax_passt(const char* syn, int sl, const char* v, int vl) {
    while (sl > 0 && *syn == ' ') { syn++; sl--; } while (sl > 0 && syn[sl - 1] == ' ') sl--;
    if (sl == 0 || (sl == 1 && syn[0] == '*')) return 1;
    while (vl > 0 && (*v == ' ' || *v == '\n' || *v == '\t')) { v++; vl--; } while (vl > 0 && (v[vl - 1] == ' ' || v[vl - 1] == '\n' || v[vl - 1] == '\t')) vl--;
    if (vl == 0) return 0;
    if (css_ci_gleich(v, vl, "initial") || css_ci_gleich(v, vl, "inherit") || css_ci_gleich(v, vl, "unset") || css_ci_gleich(v, vl, "revert")) return 1;
    for (int i = 0; i + 4 <= vl; i++) if ((v[i] | 32) == 'v' && css_ci_praefix(v + i, vl - i, "var(")) return 1;       /* wird erst nach dem Einsetzen geprueft */
    const char* p = syn; const char* pe = syn + sl;
    while (p < pe) {                                   /* Komponenten durch | getrennt */
        const char* q = p; while (q < pe && *q != '|') q++;
        const char* a = p; const char* b = q; while (a < b && *a == ' ') a++; while (b > a && b[-1] == ' ') b--;
        int mult = 0; if (b > a && (b[-1] == '+' || b[-1] == '#')) { mult = b[-1]; b--; }
        int tl = (int)(b - a);
        if (!mult) { if (token_passt(v, vl, a, tl)) return 1; }
        else {   /* Liste: Elemente durch Leerzeichen (+) oder Komma (#) */
            int ok = 1, n = 0; const char* c = v; const char* ce = v + vl;
            while (c < ce && ok) {
                while (c < ce && (*c == ' ' || *c == ',')) c++;
                if (c >= ce) break;
                const char* d = c; int kl = 0; while (d < ce && ((mult == '+' ? *d != ' ' : *d != ',') || kl > 0)) { if (*d == '(') kl++; if (*d == ')') kl--; d++; }
                const char* de = d; while (de > c && de[-1] == ' ') de--;
                if (!token_passt(c, (int)(de - c), a, tl)) ok = 0; n++; c = d;
            }
            if (ok && n) return 1;
        }
        p = q < pe ? q + 1 : q;
    }
    return 0;
}
int css_prop_pruefen(const char* name, int nl, const char* v, int vl) {   /* 1 = Wert gueltig (oder Eigenschaft nicht registriert) */
    const struct preg* p = preg_suchen(name, nl);
    return !p || css_syntax_passt(p->syn, p->sl, v, vl);
}

static const struct css_var* var_suchen(const struct css_var* v, const char* name, int nlen) {
    for (; v; v = v->next)
        if (v->name_len == nlen && memcmp(v->name, name, (size_t)nlen) == 0) return v->val_len < 0 ? 0 : v;   /* val_len < 0: zurueckgesetzt (nicht erbend, kein Vorgabewert) */
    return 0;
}

static int expand_rek(const char* in, int len, char* out, int cap, int* o, const struct css_var* vars, int tiefe) {
    if (tiefe > 8) return -1;
    for (int i = 0; i < len; ) {
        if ((in[i] == 'v' || in[i] == 'V') && i + 4 <= len && css_ci_praefix(in + i, len - i, "var(")) {
            int j = i + 4, t = 1;
            const char* ns = in + j;
            while (ns < in + len && (*ns == ' ')) ns++;
            const char* ne = ns;
            while (ne < in + len && *ne != ',' && *ne != ')' && *ne != ' ') ne++;
            int nl = (int)(ne - ns);
            /* Ende der Klammer */
            int k = j; t = 1;
            while (k < len && t > 0) { if (in[k] == '(') t++; else if (in[k] == ')') t--; k++; }
            int inner_end = k - 1;                      /* Position der schliessenden Klammer */
            const char* fb = 0; int fl = 0;
            const char* q = ne;
            while (q < in + inner_end && *q != ',') q++;
            if (q < in + inner_end) { fb = q + 1; fl = (int)(in + inner_end - fb); while (fl > 0 && *fb == ' ') { fb++; fl--; } }
            const struct css_var* v = var_suchen(vars, ns, nl);
            if (v) { if (expand_rek(v->val, v->val_len, out, cap, o, vars, tiefe + 1) < 0) return -1; }
            else if (fb) { if (expand_rek(fb, fl, out, cap, o, vars, tiefe + 1) < 0) return -1; }
            else { const struct preg* pr = preg_suchen(ns, nl); if (pr && pr->il) { if (expand_rek(pr->init, pr->il, out, cap, o, vars, tiefe + 1) < 0) return -1; } else return -1; }
            i = k;
            continue;
        }
        if ((in[i] == 'e' || in[i] == 'E') && i + 4 <= len && css_ci_praefix(in + i, len - i, "env(")) {
            int k = i + 4, t = 1;
            while (k < len && t > 0) { if (in[k] == '(') t++; else if (in[k] == ')') t--; k++; }
            const char* q = in + i + 4; const char* qe = in + k - 1;
            while (q < qe && *q != ',') q++;
            if (q < qe) { q++; while (q < qe && *q == ' ') q++; if (expand_rek(q, (int)(qe - q), out, cap, o, vars, tiefe + 1) < 0) return -1; }
            else { if (*o + 3 >= cap) return -1; out[(*o)++] = '0'; out[(*o)++] = 'p'; out[(*o)++] = 'x'; }
            i = k;
            continue;
        }
        if (*o + 1 >= cap) return -1;
        out[(*o)++] = in[i++];
    }
    return 0;
}

int css_var_expandieren(const char* in, int len, char* out, int cap, const struct css_var* vars) {
    int o = 0;
    if (expand_rek(in, len, out, cap, &o, vars, 0) < 0) return -1;
    out[o] = 0;
    return o;
}
