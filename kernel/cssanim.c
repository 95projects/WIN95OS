/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#pragma GCC optimize("O2")
#include "cssanim.h"
#include "render.h"
#include "cssint.h"
#include "css.h"
#include "csstf.h"
#include "heap.h"
#include "string.h"
#include "timer.h"

/* ─── animierbare Eigenschaften ─── */
enum {
    AP_OPACITY, AP_COLOR, AP_BG, AP_BC0, AP_BC1, AP_BC2, AP_BC3,
    AP_TRANSFORM, AP_FILTER, AP_TRANSLATE, AP_ROTATE, AP_SCALE, AP_SHADOW, AP_BDFILTER,
    AP_WIDTH, AP_HEIGHT, AP_MINW, AP_MAXW, AP_MINH, AP_MAXH,
    AP_IN0, AP_IN1, AP_IN2, AP_IN3, AP_M0, AP_M1, AP_M2, AP_M3, AP_P0, AP_P1, AP_P2, AP_P3,
    AP_R0, AP_R1, AP_R2, AP_R3, AP_FONT, AP_LSP, AP_BW0, AP_BW1, AP_BW2, AP_BW3,
    AP_ANZ
};
#define BIT(x) (1ULL << (x))
#define ALLE_AP ((1ULL << AP_ANZ) - 1)
#define LAYOUT_AP (BIT(AP_WIDTH) | BIT(AP_HEIGHT) | BIT(AP_MINW) | BIT(AP_MAXW) | BIT(AP_MINH) | BIT(AP_MAXH) | BIT(AP_IN0) | BIT(AP_IN1) | BIT(AP_IN2) | BIT(AP_IN3) | \
    BIT(AP_M0) | BIT(AP_M1) | BIT(AP_M2) | BIT(AP_M3) | BIT(AP_P0) | BIT(AP_P1) | BIT(AP_P2) | BIT(AP_P3) | BIT(AP_FONT) | BIT(AP_LSP) | BIT(AP_BW0) | BIT(AP_BW1) | BIT(AP_BW2) | BIT(AP_BW3))
enum { AV_INT, AV_LEN, AV_COL, AV_STR };
#define STR_N 7
struct av { uint8_t typ; union { int32_t i; struct len l; uint32_t c; char s[128]; } u; };

static int ap_str_index(int ap) {
    switch (ap) { case AP_TRANSFORM: return 0; case AP_FILTER: return 1; case AP_TRANSLATE: return 2; case AP_ROTATE: return 3; case AP_SCALE: return 4; case AP_SHADOW: return 5; case AP_BDFILTER: return 6; }
    return -1;
}
static int ap_typ(int ap) {
    if (ap == AP_OPACITY || (ap >= AP_R0 && ap <= AP_BW3)) return AV_INT;
    if (ap == AP_COLOR || (ap >= AP_BG && ap <= AP_BC3)) return AV_COL;
    if (ap >= AP_TRANSFORM && ap <= AP_BDFILTER) return AV_STR;
    return AV_LEN;
}
static struct len* ap_len(struct style* st, int ap) {
    switch (ap) {
    case AP_WIDTH: return &st->width; case AP_HEIGHT: return &st->height; case AP_MINW: return &st->min_w; case AP_MAXW: return &st->max_w;
    case AP_MINH: return &st->min_h; case AP_MAXH: return &st->max_h;
    case AP_IN0: case AP_IN1: case AP_IN2: case AP_IN3: return &st->inset[ap - AP_IN0];
    case AP_M0: case AP_M1: case AP_M2: case AP_M3: return &st->margin[ap - AP_M0];
    case AP_P0: case AP_P1: case AP_P2: case AP_P3: return &st->padding[ap - AP_P0];
    }
    return 0;
}
static const char* const* ap_strptr(const struct style* st, int ap) {
    switch (ap) {
    case AP_TRANSFORM: return &st->transform; case AP_FILTER: return &st->filter; case AP_TRANSLATE: return &st->tr_translate; case AP_ROTATE: return &st->tr_rotate;
    case AP_SCALE: return &st->tr_scale; case AP_SHADOW: return &st->box_shadow; case AP_BDFILTER: return &st->backdrop_filter;
    }
    return 0;
}

/* Beim Kaskadieren erzeugte Zeichenketten leben nur bis zur naechsten Kaskade: Ausgangswerte der Textfelder werden darum je Knoten kopiert. */
struct entry;
static void wa_ende(struct dom_node* n, struct entry* e, int zustand);
struct ak {
    struct style basis; int basis_da;
    char bstr[STR_N][128];
    char sb[STR_N][128];             /* Puffer fuer die gerade ueberlagerten Textwerte */
    struct entry* e[12]; int n;
    int in_liste;
};

static void av_lesen_stil(const struct style* st, int ap, const char* bstr_fuer_basis, struct av* o) {
    o->typ = (uint8_t)ap_typ(ap);
    switch (o->typ) {
    case AV_INT:
        if (ap == AP_OPACITY) o->u.i = st->opacity;
        else if (ap >= AP_R0 && ap <= AP_R3) o->u.i = st->radius[ap - AP_R0];
        else if (ap == AP_FONT) o->u.i = st->font_px;
        else if (ap == AP_LSP) o->u.i = st->letter_spacing;
        else o->u.i = st->border_w[ap - AP_BW0];
        break;
    case AV_LEN: o->u.l = *ap_len((struct style*)st, ap); break;
    case AV_COL: {
        uint32_t c = ap == AP_COLOR ? st->color : ap == AP_BG ? st->bg : st->border_color[ap - AP_BC0];
        if (c == COL_CURRENT) c = st->color;
        o->u.c = c; break; }
    default: {
        const char* s = bstr_fuer_basis ? bstr_fuer_basis : *ap_strptr(st, ap);
        if (!s || !s[0]) s = "none";
        int l = (int)strlen(s); if (l > 127) l = 127; memcpy(o->u.s, s, (size_t)l); o->u.s[l] = 0; break; }
    }
}
static void av_lesen(const struct style* st, int ap, struct av* o) { av_lesen_stil(st, ap, 0, o); }
static void basis_lesen(const struct ak* a, int ap, struct av* o) { int si = ap_str_index(ap); av_lesen_stil(&a->basis, ap, si >= 0 ? a->bstr[si] : 0, o); }

static void av_schreiben(struct ak* a, struct style* st, int ap, const struct av* v) {
    switch (v->typ) {
    case AV_INT: {
        int x = v->u.i;
        if (ap == AP_OPACITY) st->opacity = (uint8_t)(x < 0 ? 0 : x > 255 ? 255 : x);
        else if (ap >= AP_R0 && ap <= AP_R3) st->radius[ap - AP_R0] = (int16_t)x;
        else if (ap == AP_FONT) st->font_px = (int16_t)(x < 0 ? 0 : x);
        else if (ap == AP_LSP) st->letter_spacing = (int16_t)x;
        else st->border_w[ap - AP_BW0] = (uint8_t)(x < 0 ? 0 : x > 255 ? 255 : x);
        break; }
    case AV_LEN: *ap_len(st, ap) = v->u.l; break;
    case AV_COL: if (ap == AP_COLOR) st->color = v->u.c; else if (ap == AP_BG) st->bg = v->u.c; else st->border_color[ap - AP_BC0] = v->u.c; break;
    default: {
        int si = ap_str_index(ap); if (si < 0) break;
        const char** p = (const char**)ap_strptr(st, ap);
        if (!strcmp(v->u.s, "none")) *p = 0;
        else { memcpy(a->sb[si], v->u.s, 128); a->sb[si][127] = 0; *p = a->sb[si]; }
        break; }
    }
}

static int len_gleich(const struct len* a, const struct len* b) { return a->k == b->k && a->px == b->px && a->pct == b->pct; }
static int av_gleich(const struct av* a, const struct av* b) {
    if (a->typ != b->typ) return 0;
    switch (a->typ) {
    case AV_INT: return a->u.i == b->u.i;
    case AV_LEN: return len_gleich(&a->u.l, &b->u.l);
    case AV_COL: return a->u.c == b->u.c;
    default: return !strcmp(a->u.s, b->u.s);
    }
}

/* ─── Zeichenketten-Werte: gleich aufgebaute Listen Zahl fuer Zahl mischen ─── */
static int ist_zstart(const char* p, const char* vor) {
    char c = *p;
    if (c >= '0' && c <= '9') return 1;
    if (c == '.' && p[1] >= '0' && p[1] <= '9') return 1;
    if ((c == '-' || c == '+') && ((p[1] >= '0' && p[1] <= '9') || (p[1] == '.' && p[2] >= '0' && p[2] <= '9'))) {
        char v = vor < p ? p[-1] : ' ';
        return !((v >= 'a' && v <= 'z') || (v >= 'A' && v <= 'Z') || v == '_' || (v >= '0' && v <= '9'));
    }
    return 0;
}
static int zahl_lesen(const char* p, int64_t* v1000, const char** unit, int* ulen) {
    int neg = 0; const char* q = p;
    if (*q == '-' || *q == '+') { neg = *q == '-'; q++; }
    int64_t ip = 0, fp = 0, scale = 1000; int ziffern = 0;
    while (*q >= '0' && *q <= '9') { ip = ip * 10 + (*q - '0'); q++; ziffern++; if (ip > 100000000) ip = 100000000; }
    if (*q == '.') { q++; int k = 0; while (*q >= '0' && *q <= '9') { if (k < 3) { fp = fp * 10 + (*q - '0'); scale /= 10; k++; } q++; ziffern++; } while (k++ < 3) fp *= 10; (void)scale; }
    if (!ziffern) return 0;
    *v1000 = (ip * 1000 + fp) * (neg ? -1 : 1);
    *unit = q; int ul = 0;
    if (*q == '%') ul = 1; else while ((q[ul] >= 'a' && q[ul] <= 'z') || (q[ul] >= 'A' && q[ul] <= 'Z')) ul++;
    *ulen = ul;
    return (int)(q - p) + ul;
}
static int hexw(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }
static int hexfarbe(const char* p, uint32_t* argb) {
    int n = 0; while (hexw(p[1 + n]) >= 0) n++;
    if (n != 3 && n != 4 && n != 6 && n != 8) return 0;
    uint32_t c[4] = {0, 0, 0, 255};
    if (n <= 4) { for (int i = 0; i < n; i++) c[i] = (uint32_t)hexw(p[1 + i]) * 17; }
    else for (int i = 0; i < n / 2; i++) c[i] = (uint32_t)(hexw(p[1 + 2 * i]) * 16 + hexw(p[2 + 2 * i]));
    *argb = (c[3] << 24) | (c[0] << 16) | (c[1] << 8) | c[2];
    return 1 + n;
}
static int ausgabe_zahl(char* o, int max, int64_t v) {
    int n = 0; if (v < 0) { if (n < max) o[n++] = '-'; v = -v; }
    int64_t ip = v / 1000, fp = v % 1000; char t[16]; int tn = 0;
    if (!ip) t[tn++] = '0'; while (ip) { t[tn++] = (char)('0' + ip % 10); ip /= 10; }
    while (tn && n < max) o[n++] = t[--tn];
    if (fp) { if (n < max) o[n++] = '.'; char f[3] = { (char)('0' + fp / 100), (char)('0' + fp / 10 % 10), (char)('0' + fp % 10) }; int fl = 3; while (fl && f[fl - 1] == '0') fl--; for (int i = 0; i < fl && n < max; i++) o[n++] = f[i]; }
    return n;
}
static int str_misch(const char* a, const char* b, int64_t t, char* out, int max) {
    int n = 0; const char* pa = a; const char* pb = b;
    while (*pa || *pb) {
        if (!*pa || !*pb) return 0;
        if (ist_zstart(pa, a) && ist_zstart(pb, b)) {
            int64_t va, vb; const char *ua, *ub; int la, lb;
            int ga = zahl_lesen(pa, &va, &ua, &la), gb = zahl_lesen(pb, &vb, &ub, &lb);
            if (!ga || !gb) return 0;
            const char* un = ua; int ul = la;
            int ugl = la == lb; for (int i = 0; ugl && i < la; i++) if ((ua[i] | 32) != (ub[i] | 32)) ugl = 0;
            if (!ugl) {
                if (la == 0 && va == 0) { un = ub; ul = lb; } else if (lb == 0 && vb == 0) { un = ua; ul = la; } else return 0;
            }
            int64_t v = va + (vb - va) * t / FP;
            n += ausgabe_zahl(out + n, max - n - 8, v);
            for (int i = 0; i < ul && n < max - 1; i++) out[n++] = un[i];
            pa += ga; pb += gb; continue;
        }
        if (*pa == '#' && *pb == '#') {
            uint32_t ca, cb; int ga = hexfarbe(pa, &ca), gb = hexfarbe(pb, &cb);
            if (!ga || !gb) return 0;
            int64_t ch[4];
            for (int i = 0; i < 4; i++) { int sh = i == 0 ? 16 : i == 1 ? 8 : i == 2 ? 0 : 24; int64_t x = (ca >> sh) & 255, y = (cb >> sh) & 255; ch[i] = x + (y - x) * t / FP; if (ch[i] < 0) ch[i] = 0; if (ch[i] > 255) ch[i] = 255; }
            const char* h = "rgba(";
            for (int i = 0; h[i] && n < max - 1; i++) out[n++] = h[i];
            for (int i = 0; i < 3; i++) { n += ausgabe_zahl(out + n, max - n - 8, ch[i] * 1000); if (n < max - 1) out[n++] = ','; }
            n += ausgabe_zahl(out + n, max - n - 8, ch[3] * 1000 / 255); if (n < max - 1) out[n++] = ')';
            pa += ga; pb += gb; continue;
        }
        if (*pa != *pb) return 0;
        if (n < max - 1) out[n++] = *pa;
        pa++; pb++;
    }
    out[n] = 0; return 1;
}

/* "none" -> neutrale Fassung der anderen Seite (transform / filter) */
static int neutral(int ap, const char* o, char* out, int max) {
    int n = 0; const char* p = o;
    int tf = ap == AP_TRANSFORM || ap == AP_TRANSLATE || ap == AP_ROTATE || ap == AP_SCALE;
    if (ap != AP_TRANSFORM && ap != AP_FILTER) {
        if (ap == AP_TRANSLATE) { const char* z = "0px"; strcpy(out, z); return 1; }
        if (ap == AP_ROTATE) { strcpy(out, "0deg"); return 1; }
        if (ap == AP_SCALE) { strcpy(out, "1"); return 1; }
        return 0;
    }
    int eins = 0;
    while (*p) {
        if (ist_zstart(p, o)) {
            int64_t v; const char* u; int ul; int g = zahl_lesen(p, &v, &u, &ul); if (!g) return 0;
            if (eins) out[n++] = '1'; else out[n++] = '0';
            for (int i = 0; i < ul && n < max - 2; i++) out[n++] = u[i];
            if (eins == 2) { /* matrix: Rest ignoriert */ }
            p += g; continue;
        }
        /* Funktionsname lesen, um die Einheit der Zahlen zu bestimmen */
        if ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z')) {
            const char* s = p; while ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || *p == '-' || (*p >= '0' && *p <= '9' && p > s)) p++;
            int nl = (int)(p - s);
            eins = tf ? (css_ci_praefix(s, nl, "scale") ? 1 : 0) : ((css_ci_praefix(s, nl, "brightness") || css_ci_praefix(s, nl, "contrast") || css_ci_praefix(s, nl, "saturate") || css_ci_praefix(s, nl, "opacity")) ? 1 : 0);
            if (!tf && css_ci_praefix(s, nl, "drop-shadow")) return 0;
            if (tf && css_ci_praefix(s, nl, "matrix")) return 0;
            for (int i = 0; i < nl && n < max - 2; i++) out[n++] = s[i];
            continue;
        }
        if (n < max - 2) out[n++] = *p;
        p++;
    }
    out[n] = 0; return 1;
}

/* ─── Mischen zweier Werte ─── */
static int len_mischbar(const struct len* a, const struct len* b) { return (a->k == LEN_PX && b->k == LEN_PX); }
static int av_misch(int ap, const struct av* a, const struct av* b, int64_t t, struct av* o) {
    o->typ = a->typ;
    switch (a->typ) {
    case AV_INT:
        if ((ap >= AP_R0 && ap <= AP_R3) && ((a->u.i < 0) != (b->u.i < 0)) && a->u.i != 0 && b->u.i != 0) return 0;
        o->u.i = (int32_t)(a->u.i + (int64_t)(b->u.i - a->u.i) * t / FP); return 1;
    case AV_LEN:
        if (!len_mischbar(&a->u.l, &b->u.l)) return 0;
        o->u.l = a->u.l;
        {   /* in 1/64 Pixel mischen (Subpixel-Layout) */
            int64_t pa = (int64_t)a->u.l.px * 64 + a->u.l.pad, pb = (int64_t)b->u.l.px * 64 + b->u.l.pad;
            int64_t v = pa + (pb - pa) * t / FP;
            int64_t r = (v + (v >= 0 ? 32 : -32)) / 64;
            o->u.l.px = (int32_t)r; o->u.l.pad = (int8_t)(v - r * 64);
            int64_t qa = (int64_t)a->u.l.pct * 64 + a->u.l.pfr, qb = (int64_t)b->u.l.pct * 64 + b->u.l.pfr;
            int64_t q = qa + (qb - qa) * t / FP, qp = q / 64;
            o->u.l.pct = (int16_t)qp; o->u.l.pfr = (int8_t)(q - qp * 64);
        }
        return 1;
    case AV_COL: {
        uint32_t x = a->u.c, y = b->u.c;
        int64_t xa = x >> 24, ya = y >> 24;
        int64_t na = xa + (ya - xa) * t / FP; if (na < 0) na = 0; if (na > 255) na = 255;
        int64_t ch[3];
        for (int i = 0; i < 3; i++) {
            int sh = 16 - 8 * i; int64_t cx = (x >> sh) & 255, cy = (y >> sh) & 255;
            int64_t px = cx * xa, py = cy * ya;                       /* vormultipliziert mischen */
            int64_t pm = px + (py - px) * t / FP;
            ch[i] = na > 0 ? pm / na : (cx + (cy - cx) * t / FP);
            if (ch[i] < 0) ch[i] = 0; if (ch[i] > 255) ch[i] = 255;
        }
        o->u.c = ((uint32_t)na << 24) | ((uint32_t)ch[0] << 16) | ((uint32_t)ch[1] << 8) | (uint32_t)ch[2];
        return 1; }
    default: {
        char tmp[128];
        const char* sa = a->u.s; const char* sb = b->u.s;
        char na[128], nb[128];
        if (!strcmp(sa, "none") && strcmp(sb, "none")) { if (!neutral(ap, sb, na, sizeof na)) return 0; sa = na; }
        else if (!strcmp(sb, "none") && strcmp(sa, "none")) { if (!neutral(ap, sa, nb, sizeof nb)) return 0; sb = nb; }
        if (!str_misch(sa, sb, t, tmp, sizeof tmp)) return 0;
        memcpy(o->u.s, tmp, sizeof tmp); o->u.s[127] = 0; return 1; }
    }
}
static void av_misch_oder_sprung(int ap, const struct av* a, const struct av* b, int64_t t, struct av* o) {
    if (!av_misch(ap, a, b, t, o)) *o = t < FP / 2 ? *a : *b;
}

/* ─── Zeitfunktionen ─── */
struct tfn { uint8_t art; uint8_t jump; int16_t steps; int32_t p[4]; };   /* art 0 linear, 1 Bezier, 2 Stufen */
static void tfn_lesen(const char* s, int l, struct tfn* t) {
    memset(t, 0, sizeof *t); t->art = 1; t->p[0] = 16384; t->p[1] = 6554; t->p[2] = 16384; t->p[3] = 65536;   /* ease */
    if (l <= 0) return;
    if (css_ci_gleich(s, l, "linear")) { t->art = 0; return; }
    if (css_ci_gleich(s, l, "ease")) return;
    if (css_ci_gleich(s, l, "ease-in")) { t->p[0] = 27525; t->p[1] = 0; t->p[2] = 65536; t->p[3] = 65536; return; }
    if (css_ci_gleich(s, l, "ease-out")) { t->p[0] = 0; t->p[1] = 0; t->p[2] = 38011; t->p[3] = 65536; return; }
    if (css_ci_gleich(s, l, "ease-in-out")) { t->p[0] = 27525; t->p[1] = 0; t->p[2] = 38011; t->p[3] = 65536; return; }
    if (css_ci_gleich(s, l, "step-start")) { t->art = 2; t->steps = 1; t->jump = 1; return; }
    if (css_ci_gleich(s, l, "step-end")) { t->art = 2; t->steps = 1; t->jump = 0; return; }
    if (css_ci_praefix(s, l, "cubic-bezier(")) {
        const char* p = s + 13; const char* e = s + l; int k = 0;
        while (p < e && k < 4) { int z; p = css_ws(p, e); int g = css_zahl1000(p, e, &z); if (!g) break; t->p[k++] = (int32_t)((int64_t)z * FP / 1000); p += g; p = css_ws(p, e); if (p < e && *p == ',') p++; }
        if (k == 4) t->art = 1; else { t->p[0] = 16384; t->p[1] = 6554; t->p[2] = 16384; t->p[3] = 65536; }
        return;
    }
    if (css_ci_praefix(s, l, "steps(")) {
        const char* p = s + 6; const char* e = s + l; int z; p = css_ws(p, e); int g = css_zahl1000(p, e, &z);
        t->art = 2; t->steps = g ? (int16_t)(z / 1000) : 1; if (t->steps < 1) t->steps = 1; t->jump = 0;
        p += g; while (p < e && (*p == ',' || *p == ' ')) p++;
        if (css_ci_praefix(p, (int)(e - p), "start") || css_ci_praefix(p, (int)(e - p), "jump-start")) t->jump = 1;
        else if (css_ci_praefix(p, (int)(e - p), "jump-none")) t->jump = 2;
        else if (css_ci_praefix(p, (int)(e - p), "jump-both")) t->jump = 3;
        return;
    }
}
static int64_t bez(int64_t a, int64_t b, int64_t t) {   /* 3(1-t)^2 t a + 3 (1-t) t^2 b + t^3, 16.16 */
    int64_t u = FP - t;
    int64_t t2 = t * t / FP, u2 = u * u / FP;
    return 3 * (u2 * t / FP * a / FP) + 3 * (u * t2 / FP * b / FP) + t2 * t / FP;
}
static int64_t tfn_wert(const struct tfn* t, int64_t x) {
    if (x <= 0) x = x < 0 && t->art == 1 ? x : 0;
    if (t->art == 0) return x;
    if (t->art == 2) {
        if (x < 0) x = 0; if (x > FP) x = FP;
        int64_t n = t->steps; int64_t k;
        if (t->jump == 1) { k = (x * n + FP - 1) / FP; if (x == 0) k = 0; return k * FP / n; }
        if (t->jump == 2) { if (n < 2) return x >= FP ? FP : 0; k = x * n / FP; if (k > n - 1) k = n - 1; return k * FP / (n - 1); }
        if (t->jump == 3) { k = x * n / FP; return (k + 1) * FP / (n + 1); }
        k = x * n / FP; if (x >= FP) k = n; return k * FP / n;
    }
    if (x < 0) return 0;
    if (x > FP) return FP;
    int64_t lo = 0, hi = FP;
    for (int i = 0; i < 18; i++) { int64_t m = (lo + hi) / 2; if (bez(t->p[0], t->p[2], m) < x) lo = m; else hi = m; }
    return bez(t->p[1], t->p[3], (lo + hi) / 2);
}

/* ─── Eintraege ─── */
enum { E_UEBERGANG = 1, E_ANIMATION = 2, E_WA = 3 };
struct track { uint8_t ap; uint8_t n; int16_t off[6]; struct av v[6]; };
struct entry {
    uint8_t art, ap, zustand, pausiert, richtung, fuellung, gemeldet, entfernen;
    int32_t dur, delay, count1000, letzte_iter;
    uint64_t t0, t_pause;
    struct tfn tf;
    struct av von, nach;
    char name[40]; int wa_id;
    int ntr; struct track* tr;
    uint64_t apmask;
};

static int g_wa_flags;
#define AKT_MAX 1024
static struct dom_node* g_akt[AKT_MAX]; static int g_nakt;
static uint64_t jetzt(void) { return (uint64_t)timer_get_ticks() * 10ULL; }

/* Ereignisse */
struct evq { struct dom_node* n; uint8_t typ; char name[40]; int elapsed; };
#define EV_MAX 96
static struct evq g_ev[EV_MAX]; static int g_ev_k, g_ev_n;
static const char* const EV_NAME[] = { "transitionrun", "transitionstart", "transitionend", "transitioncancel", "animationstart", "animationiteration", "animationend", "animationcancel", "waend", "wacancel" };
static void ev_push(struct dom_node* n, int typ, const char* name, int elapsed) {
    if (g_ev_n >= EV_MAX) return;
    struct evq* e = &g_ev[(g_ev_k + g_ev_n) % EV_MAX]; g_ev_n++;
    e->n = n; e->typ = (uint8_t)typ; e->elapsed = elapsed;
    int i = 0; while (name && name[i] && i < 39) { e->name[i] = name[i]; i++; } e->name[i] = 0;
}
int anim_ereignis_holen(struct dom_node** n, char* typ, int tmax, char* name, int nmax, int* elapsed) {
    if (!g_ev_n) return 0;
    struct evq* e = &g_ev[g_ev_k]; g_ev_k = (g_ev_k + 1) % EV_MAX; g_ev_n--;
    *n = e->n; *elapsed = e->elapsed;
    const char* t = EV_NAME[e->typ]; int i = 0; while (t[i] && i < tmax - 1) { typ[i] = t[i]; i++; } typ[i] = 0;
    i = 0; while (e->name[i] && i < nmax - 1) { name[i] = e->name[i]; i++; } name[i] = 0;
    return 1;
}

static void akt_hinzu(struct dom_node* n) {
    struct ak* a = (struct ak*)n->anim; if (a->in_liste) return;
    if (g_nakt < AKT_MAX) { g_akt[g_nakt++] = n; a->in_liste = 1; }
}
static void akt_weg(struct dom_node* n) {
    struct ak* a = (struct ak*)n->anim; if (!a || !a->in_liste) return;
    for (int i = 0; i < g_nakt; i++) if (g_akt[i] == n) { g_akt[i] = g_akt[--g_nakt]; break; }
    a->in_liste = 0;
}
static void eintrag_frei(struct entry* e) { if (e->tr) kfree(e->tr); kfree(e); }

void anim_knoten_frei(struct dom_node* n) {
    struct ak* a = (struct ak*)n->anim; if (!a) return;
    akt_weg(n);
    for (int i = 0; i < a->n; i++) eintrag_frei(a->e[i]);
    kfree(a); n->anim = 0;
    /* Ereignisse dieses Knotens verwerfen */
    for (int i = 0; i < g_ev_n; i++) { struct evq* e = &g_ev[(g_ev_k + i) % EV_MAX]; if (e->n == n) e->n = 0; }
}
void anim_alle_frei(void) { g_nakt = 0; g_ev_n = 0; }
int anim_laeuft(void) { return g_nakt > 0 || g_wa_flags; }
int anim_hat_ereignis(void) { return g_ev_n > 0; }

/* ─── Listen aus transition-* / animation-* ─── */
static const char* liste_eintrag(const char* l, int i, int* len) {
    *len = 0; if (!l || !*l) return 0;
    int n = 0; const char* p = l; const char* e = l + strlen(l);
    /* Eintraege zaehlen */
    int cnt = 1; int t = 0; for (const char* q = l; q < e; q++) { if (*q == '(') t++; else if (*q == ')') t--; else if (*q == ',' && t == 0) cnt++; }
    int want = i % cnt; (void)n;
    t = 0; int k = 0; const char* s = p;
    for (const char* q = l; q <= e; q++) {
        if (q < e) { if (*q == '(') t++; else if (*q == ')') t--; }
        if (q == e || (*q == ',' && t == 0)) {
            if (k == want) { const char* a = s; while (a < q && (*a == ' ' || *a == '\t')) a++; const char* b = q; while (b > a && (b[-1] == ' ' || b[-1] == '\t')) b--; *len = (int)(b - a); return a; }
            k++; s = q + 1;
        }
    }
    return 0;
}
static int zeit_ms(const char* s, int l) {
    if (!s || l <= 0) return 0;
    int z; int g = css_zahl1000(s, s + l, &z); if (!g) return 0;
    if (l - g >= 2 && (s[g] | 32) == 'm' && (s[g + 1] | 32) == 's') return z / 1000;
    return (int)((int64_t)z);        /* Sekunden: z ist Tausendstel => Millisekunden */
}

/* ─── Eigenschaftsnamen ─── */
struct apn { const char* n; uint64_t m; };
static const struct apn g_apn[] = {
    {"opacity", BIT(AP_OPACITY)}, {"color", BIT(AP_COLOR)}, {"background-color", BIT(AP_BG)}, {"background", BIT(AP_BG)},
    {"border-color", BIT(AP_BC0) | BIT(AP_BC1) | BIT(AP_BC2) | BIT(AP_BC3)}, {"border-top-color", BIT(AP_BC0)}, {"border-right-color", BIT(AP_BC1)}, {"border-bottom-color", BIT(AP_BC2)}, {"border-left-color", BIT(AP_BC3)},
    {"transform", BIT(AP_TRANSFORM)}, {"filter", BIT(AP_FILTER)}, {"translate", BIT(AP_TRANSLATE)}, {"rotate", BIT(AP_ROTATE)}, {"scale", BIT(AP_SCALE)}, {"box-shadow", BIT(AP_SHADOW)}, {"backdrop-filter", BIT(AP_BDFILTER)},
    {"width", BIT(AP_WIDTH)}, {"height", BIT(AP_HEIGHT)}, {"min-width", BIT(AP_MINW)}, {"max-width", BIT(AP_MAXW)}, {"min-height", BIT(AP_MINH)}, {"max-height", BIT(AP_MAXH)},
    {"top", BIT(AP_IN0)}, {"right", BIT(AP_IN1)}, {"bottom", BIT(AP_IN2)}, {"left", BIT(AP_IN3)}, {"inset", BIT(AP_IN0) | BIT(AP_IN1) | BIT(AP_IN2) | BIT(AP_IN3)},
    {"margin", BIT(AP_M0) | BIT(AP_M1) | BIT(AP_M2) | BIT(AP_M3)}, {"margin-top", BIT(AP_M0)}, {"margin-right", BIT(AP_M1)}, {"margin-bottom", BIT(AP_M2)}, {"margin-left", BIT(AP_M3)},
    {"padding", BIT(AP_P0) | BIT(AP_P1) | BIT(AP_P2) | BIT(AP_P3)}, {"padding-top", BIT(AP_P0)}, {"padding-right", BIT(AP_P1)}, {"padding-bottom", BIT(AP_P2)}, {"padding-left", BIT(AP_P3)},
    {"border-radius", BIT(AP_R0) | BIT(AP_R1) | BIT(AP_R2) | BIT(AP_R3)}, {"border-top-left-radius", BIT(AP_R0)}, {"border-top-right-radius", BIT(AP_R1)}, {"border-bottom-right-radius", BIT(AP_R2)}, {"border-bottom-left-radius", BIT(AP_R3)},
    {"font-size", BIT(AP_FONT)}, {"letter-spacing", BIT(AP_LSP)},
    {"border-width", BIT(AP_BW0) | BIT(AP_BW1) | BIT(AP_BW2) | BIT(AP_BW3)}, {"border-top-width", BIT(AP_BW0)}, {"border-right-width", BIT(AP_BW1)}, {"border-bottom-width", BIT(AP_BW2)}, {"border-left-width", BIT(AP_BW3)},
    {0, 0}
};
static uint64_t name_maske(const char* s, int l) {
    if (l > 8 && s[0] == '-' && css_ci_praefix(s, l, "-webkit-")) { s += 8; l -= 8; }
    if (css_ci_gleich(s, l, "all")) return ALLE_AP;
    for (int i = 0; g_apn[i].n; i++) if (css_ci_gleich(s, l, g_apn[i].n)) return g_apn[i].m;
    return 0;
}
/* CSS-Eigenschaftsnummer (Schluesselbild-Anweisung) -> Menge animierbarer Werte */
static uint64_t prop_maske(int p) {
    switch (p) {
    case P_OPACITY: return BIT(AP_OPACITY); case P_COLOR: return BIT(AP_COLOR); case P_BG_COLOR: case P_BACKGROUND: return BIT(AP_BG);
    case P_BORDER_COLOR: return BIT(AP_BC0) | BIT(AP_BC1) | BIT(AP_BC2) | BIT(AP_BC3);
    case P_BORDER_T_COLOR: return BIT(AP_BC0); case P_BORDER_R_COLOR: return BIT(AP_BC1); case P_BORDER_B_COLOR: return BIT(AP_BC2); case P_BORDER_L_COLOR: return BIT(AP_BC3);
    case P_BORDER: return BIT(AP_BC0) | BIT(AP_BC1) | BIT(AP_BC2) | BIT(AP_BC3) | BIT(AP_BW0) | BIT(AP_BW1) | BIT(AP_BW2) | BIT(AP_BW3);
    case P_BORDER_WIDTH: return BIT(AP_BW0) | BIT(AP_BW1) | BIT(AP_BW2) | BIT(AP_BW3);
    case P_BORDER_T_WIDTH: return BIT(AP_BW0); case P_BORDER_R_WIDTH: return BIT(AP_BW1); case P_BORDER_B_WIDTH: return BIT(AP_BW2); case P_BORDER_L_WIDTH: return BIT(AP_BW3);
    case P_TRANSFORM: return BIT(AP_TRANSFORM); case P_FILTER: return BIT(AP_FILTER); case P_TRANSLATE: return BIT(AP_TRANSLATE); case P_ROTATE: return BIT(AP_ROTATE); case P_SCALE: return BIT(AP_SCALE);
    case P_BOX_SHADOW: return BIT(AP_SHADOW); case P_BACKDROP_FILTER: return BIT(AP_BDFILTER);
    case P_WIDTH: return BIT(AP_WIDTH); case P_HEIGHT: return BIT(AP_HEIGHT); case P_MIN_WIDTH: return BIT(AP_MINW); case P_MAX_WIDTH: return BIT(AP_MAXW); case P_MIN_HEIGHT: return BIT(AP_MINH); case P_MAX_HEIGHT: return BIT(AP_MAXH);
    case P_TOP: return BIT(AP_IN0); case P_RIGHT: return BIT(AP_IN1); case P_BOTTOM: return BIT(AP_IN2); case P_LEFT: return BIT(AP_IN3); case P_INSET: return BIT(AP_IN0) | BIT(AP_IN1) | BIT(AP_IN2) | BIT(AP_IN3);
    case P_MARGIN: return BIT(AP_M0) | BIT(AP_M1) | BIT(AP_M2) | BIT(AP_M3); case P_MARGIN_T: return BIT(AP_M0); case P_MARGIN_R: return BIT(AP_M1); case P_MARGIN_B: return BIT(AP_M2); case P_MARGIN_L: return BIT(AP_M3);
    case P_PADDING: return BIT(AP_P0) | BIT(AP_P1) | BIT(AP_P2) | BIT(AP_P3); case P_PADDING_T: return BIT(AP_P0); case P_PADDING_R: return BIT(AP_P1); case P_PADDING_B: return BIT(AP_P2); case P_PADDING_L: return BIT(AP_P3);
    case P_BORDER_RADIUS: return BIT(AP_R0) | BIT(AP_R1) | BIT(AP_R2) | BIT(AP_R3);
    case P_BORDER_TL_RADIUS: return BIT(AP_R0); case P_BORDER_TR_RADIUS: return BIT(AP_R1); case P_BORDER_BR_RADIUS: return BIT(AP_R2); case P_BORDER_BL_RADIUS: return BIT(AP_R3);
    case P_FONT_SIZE: return BIT(AP_FONT); case P_LETTER_SPACING: return BIT(AP_LSP);
    default: return 0;
    }
}

/* ─── Auswertung eines Eintrags zur Zeit now (ms) ─── */
static void spur_wert(const struct ak* a, const struct track* tr, int64_t p, const struct tfn* tf, struct av* o) {
    /* Stuetzstellen inklusive stillschweigender Anfangs-/Endwerte aus dem Ausgangsstil */
    struct av base; basis_lesen(a, tr->ap, &base);
    int n = tr->n;
    int64_t p1000 = p * 1000 / FP;
    const struct av* va = 0; const struct av* vb = 0; int64_t oa = 0, ob = 1000;
    if (n == 0) { *o = base; return; }
    if (p1000 <= tr->off[0] && tr->off[0] > 0) { va = &base; oa = 0; vb = &tr->v[0]; ob = tr->off[0]; }
    else if (p1000 >= tr->off[n - 1] && tr->off[n - 1] < 1000) { va = &tr->v[n - 1]; oa = tr->off[n - 1]; vb = &base; ob = 1000; }
    else {
        int k = 0; while (k + 1 < n && tr->off[k + 1] <= p1000) k++;
        if (k + 1 >= n) { *o = tr->v[n - 1]; return; }
        va = &tr->v[k]; oa = tr->off[k]; vb = &tr->v[k + 1]; ob = tr->off[k + 1];
    }
    int64_t span = ob - oa; if (span <= 0) { *o = *vb; return; }
    int64_t local = (p1000 - oa) * FP / span;
    local = tfn_wert(tf, local);
    av_misch_oder_sprung(tr->ap, va, vb, local, o);
}

static void entry_wert_uebergang(const struct entry* e, int64_t p, struct av* o) {
    int64_t t = tfn_wert(&e->tf, p);
    av_misch_oder_sprung(e->ap, &e->von, &e->nach, t, o);
}

/* Wert eines Eintrags anwenden; Rueckgabe: Maske der beruehrten Werte. Setzt e->entfernen bei Ende ohne Halten. */
static uint64_t eintrag_anwenden(struct dom_node* n, struct ak* a, struct entry* e, uint64_t now, int ereignisse) {
    struct style* st = &n->stil;
    uint64_t te = e->pausiert ? e->t_pause : now;
    int64_t el = (int64_t)te - (int64_t)e->t0 - e->delay;
    const char* nm = e->name;
    if (e->art == E_UEBERGANG) {
        char pn[40]; pn[0] = 0;
        if (el < 0) {
            if (ereignisse && !e->gemeldet) { e->gemeldet = 1; }
            struct av v = e->von; av_schreiben(a, st, e->ap, &v); return BIT(e->ap);
        }
        if (ereignisse && e->gemeldet < 2) { e->gemeldet = 2; ev_push(n, 1, e->name, 0); }
        if (e->dur <= 0 || el >= e->dur) {
            if (ereignisse) ev_push(n, 2, e->name, e->dur);
            e->entfernen = 1;
            struct av b; basis_lesen(a, e->ap, &b); av_schreiben(a, st, e->ap, &b);
            return BIT(e->ap);
        }
        struct av v; entry_wert_uebergang(e, el * FP / e->dur, &v);
        av_schreiben(a, st, e->ap, &v); return BIT(e->ap);
    }
    /* Animation */
    uint64_t m = 0; int ist_wa = e->art == E_WA;
    if (el < 0) {
        if (e->fuellung == 1 || e->fuellung == 3) {    /* backwards / both */
            int rev = e->richtung == 1 || e->richtung == 3;
            for (int i = 0; i < e->ntr; i++) { struct av v; spur_wert(a, &e->tr[i], rev ? FP : 0, &e->tf, &v); av_schreiben(a, st, e->tr[i].ap, &v); m |= BIT(e->tr[i].ap); }
        }
        return m;
    }
    if (ereignisse && e->gemeldet < 1) { e->gemeldet = 1; if (!ist_wa) ev_push(n, 4, nm, 0); }
    int64_t total = e->count1000 < 0 ? -1 : (int64_t)e->dur * e->count1000 / 1000;
    int64_t it; int64_t frac; int fertig = 0;
    if (e->dur <= 0) { it = e->count1000 < 0 ? 0 : (e->count1000 > 0 ? (e->count1000 + 999) / 1000 - 1 : 0); frac = FP; fertig = e->count1000 >= 0; }
    else if (total >= 0 && el >= total) {
        fertig = 1;
        int64_t c = e->count1000; it = (c + 999) / 1000 - 1; if (it < 0) it = 0;
        frac = (c % 1000) ? (c % 1000) * FP / 1000 : FP;
    } else { it = el / e->dur; frac = (el % e->dur) * FP / e->dur; }
    if (ereignisse && !ist_wa && it > e->letzte_iter) { for (int k = e->letzte_iter + 1; k <= it && k <= e->letzte_iter + 3; k++) if (!(fertig && k == it && 0)) ev_push(n, 5, nm, (int)(e->dur * k)); e->letzte_iter = (int)it; }
    int rev = e->richtung == 1 || (e->richtung == 2 && (it & 1)) || (e->richtung == 3 && !(it & 1));
    int64_t p = rev ? FP - frac : frac;
    if (fertig) {
        if (ereignisse && e->gemeldet < 3) { e->gemeldet = 3; if (ist_wa) wa_ende(n, e, 2); else ev_push(n, 6, nm, (int)(total > 0 ? total : 0)); }
        if (!(e->fuellung == 2 || e->fuellung == 3)) {   /* kein Halten: Ausgangswerte zurueck */
            e->entfernen = 1;
            for (int i = 0; i < e->ntr; i++) { struct av b; basis_lesen(a, e->tr[i].ap, &b); av_schreiben(a, st, e->tr[i].ap, &b); m |= BIT(e->tr[i].ap); }
            return m;
        }
        e->zustand = 2;
    }
    for (int i = 0; i < e->ntr; i++) { struct av v; spur_wert(a, &e->tr[i], p, &e->tf, &v); av_schreiben(a, st, e->tr[i].ap, &v); m |= BIT(e->tr[i].ap); }
    return m;
}

static void eintrag_entfernen_unmittelbar(struct dom_node* n, struct ak* a, int i, int mit_ereignis) {
    struct entry* e = a->e[i];
    if (mit_ereignis) {
        if (e->art == E_UEBERGANG) ev_push(n, 3, e->name, 0);
        else if (e->art == E_ANIMATION && e->gemeldet >= 1 && e->gemeldet < 3) ev_push(n, 7, e->name, 0);
    }
    eintrag_frei(e);
    a->e[i] = a->e[--a->n];
}

/* ─── Uebergaenge starten ─── */
static struct entry* eintrag_neu(struct ak* a) {
    if (a->n >= 12) return 0;
    struct entry* e = (struct entry*)kmalloc(sizeof *e); if (!e) return 0;
    memset(e, 0, sizeof *e); a->e[a->n++] = e; return e;
}
static void propname_kopie(char* o, const char* s, int l) { if (l > 39) l = 39; memcpy(o, s, (size_t)l); o[l] = 0; }

static void uebergaenge_pruefen(struct dom_node* n, struct ak* a, const struct style* neu, uint64_t now) {
    const struct stil_anim* d = neu->anim_d;
    if (!d || !d->tr_prop) return;
    if (neu->display == STYLE_DISPLAY_NONE) return;
    int pl; const char* ps = d->tr_prop;
    int nitems = 1; { int t = 0; for (const char* q = ps; *q; q++) { if (*q == '(') t++; else if (*q == ')') t--; else if (*q == ',' && t == 0) nitems++; } }
    uint64_t fertig = 0;
    for (int idx = 0; idx < nitems; idx++) {
        const char* tok = liste_eintrag(ps, idx, &pl); if (!tok) continue;
        if (css_ci_gleich(tok, pl, "none")) continue;
        uint64_t mask = name_maske(tok, pl) & ~fertig; fertig |= mask;
        if (!mask) continue;
        int dl, tl, ll; const char* dt = liste_eintrag(d->tr_dur, idx, &dl); const char* tt = liste_eintrag(d->tr_timing, idx, &tl); const char* lt = liste_eintrag(d->tr_delay, idx, &ll);
        int dur = zeit_ms(dt, dl), del = zeit_ms(lt, ll);
        for (int ap = 0; ap < AP_ANZ; ap++) {
            if (!(mask & BIT(ap))) continue;
            struct av vo, vn; basis_lesen(a, ap, &vo); av_lesen(neu, ap, &vn);
            int ex = -1; for (int i = 0; i < a->n; i++) if (a->e[i]->art == E_UEBERGANG && a->e[i]->ap == ap) ex = i;
            if (av_gleich(&vo, &vn)) continue;
            if (ex >= 0 && av_gleich(&a->e[ex]->nach, &vn)) continue;
            if (dur + (del > 0 ? del : 0) <= 0) { if (ex >= 0) eintrag_entfernen_unmittelbar(n, a, ex, 1); continue; }
            struct av von = vo;
            if (ex >= 0) {   /* laufender Uebergang: von seinem aktuellen Wert aus */
                struct entry* o = a->e[ex]; int64_t el = (int64_t)(o->pausiert ? o->t_pause : now) - (int64_t)o->t0 - o->delay;
                if (el > 0 && o->dur > 0 && el < o->dur) entry_wert_uebergang(o, el * FP / o->dur, &von); else if (el >= o->dur) von = o->nach; else von = o->von;
                eintrag_entfernen_unmittelbar(n, a, ex, 1);
            }
            if (av_gleich(&von, &vn)) continue;
            struct entry* e = eintrag_neu(a); if (!e) return;
            e->art = E_UEBERGANG; e->ap = (uint8_t)ap; e->dur = dur; e->delay = del; e->t0 = now; e->von = von; e->nach = vn;
            tfn_lesen(tt, tl, &e->tf);
            const char* an = 0; for (int q = 0; g_apn[q].n; q++) if (g_apn[q].m == BIT(ap)) { an = g_apn[q].n; break; }
            propname_kopie(e->name, an ? an : "all", an ? (int)strlen(an) : 3);
            ev_push(n, 0, e->name, 0);
        }
    }
}

/* ─── Animationen abgleichen ─── */
static void spuren_bauen(struct dom_node* n, struct ak* a, struct entry* e, const struct css_kf* kf) {
    int ns = css_kf_anzahl(kf);
    struct style* tmp = (struct style*)kmalloc(sizeof *tmp); if (!tmp) return;
    struct track* tr = (struct track*)kmalloc(sizeof(struct track) * AP_ANZ); if (!tr) { kfree(tmp); return; }
    memset(tr, 0, sizeof(struct track) * AP_ANZ);
    int nt = 0; int idx[AP_ANZ]; for (int i = 0; i < AP_ANZ; i++) idx[i] = -1;
    const struct style* par = n->eltern && n->eltern->typ == DOM_ELEMENT ? &n->eltern->stil : 0;
    for (int s = 0; s < ns; s++) {
        memcpy(tmp, &n->stil, sizeof *tmp);
        int props[40]; int np = css_kf_stufe_anwenden(kf, s, tmp, par, props, 40);
        uint64_t m = 0; for (int i = 0; i < np; i++) m |= prop_maske(props[i]);
        for (int ap = 0; ap < AP_ANZ; ap++) {
            if (!(m & BIT(ap))) continue;
            if (idx[ap] < 0) { idx[ap] = nt; tr[nt].ap = (uint8_t)ap; nt++; }
            struct track* t = &tr[idx[ap]]; if (t->n >= 6) continue;
            t->off[t->n] = (int16_t)css_kf_offset(kf, s); av_lesen(tmp, ap, &t->v[t->n]); t->n++;
            e->apmask |= BIT(ap);
        }
    }
    kfree(tmp);
    if (!nt) { kfree(tr); return; }
    e->tr = (struct track*)kmalloc(sizeof(struct track) * (size_t)nt);
    if (e->tr) { memcpy(e->tr, tr, sizeof(struct track) * (size_t)nt); e->ntr = nt; }
    kfree(tr);
}

static int richtung_von(const char* s, int l) { return css_ci_gleich(s, l, "reverse") ? 1 : css_ci_gleich(s, l, "alternate") ? 2 : css_ci_gleich(s, l, "alternate-reverse") ? 3 : 0; }
static int fuellung_von(const char* s, int l) { return css_ci_gleich(s, l, "backwards") ? 1 : css_ci_gleich(s, l, "forwards") ? 2 : css_ci_gleich(s, l, "both") ? 3 : 0; }

static void animationen_abgleichen(struct dom_node* n, struct ak* a, const struct style* st, uint64_t now) {
    const struct stil_anim* d = st->anim_d;
    int gesehen[12]; memset(gesehen, 0, sizeof gesehen);
    if (d && d->an_name && st->display != STYLE_DISPLAY_NONE) {
        int nitems = 1; { int t = 0; for (const char* q = d->an_name; *q; q++) { if (*q == '(') t++; else if (*q == ')') t--; else if (*q == ',' && t == 0) nitems++; } }
        for (int idx = 0; idx < nitems; idx++) {
            int nl; const char* nm = liste_eintrag(d->an_name, idx, &nl); if (!nm || css_ci_gleich(nm, nl, "none")) continue;
            int ex = -1; for (int i = 0; i < a->n; i++) if (a->e[i]->art == E_ANIMATION && !strncmp(a->e[i]->name, nm, (size_t)nl) && a->e[i]->name[nl] == 0) ex = i;
            int sl; const char* sa = liste_eintrag(d->an_state, idx, &sl);
            int pausiert = sa && css_ci_gleich(sa, sl, "paused");
            if (ex >= 0) {
                struct entry* e = a->e[ex]; gesehen[ex] = 1;
                if (pausiert && !e->pausiert) { e->pausiert = 1; e->t_pause = now; }
                else if (!pausiert && e->pausiert) { e->pausiert = 0; e->t0 += now - e->t_pause; }
                continue;
            }
            const struct css_kf* kf = css_kf_finden(nm, nl); if (!kf) continue;
            struct entry* e = eintrag_neu(a); if (!e) break;
            e->art = E_ANIMATION; propname_kopie(e->name, nm, nl);
            int dl, tl, ll, cl, rl, fl; const char* dt = liste_eintrag(d->an_dur, idx, &dl); const char* tt = liste_eintrag(d->an_timing, idx, &tl); const char* lt = liste_eintrag(d->an_delay, idx, &ll);
            const char* ct = liste_eintrag(d->an_count, idx, &cl); const char* rt = liste_eintrag(d->an_dir, idx, &rl); const char* ft = liste_eintrag(d->an_fill, idx, &fl);
            e->dur = zeit_ms(dt, dl); e->delay = zeit_ms(lt, ll); e->t0 = now;
            tfn_lesen(tt, tl, &e->tf);
            e->count1000 = 1000; if (ct) { if (css_ci_gleich(ct, cl, "infinite")) e->count1000 = -1; else { int z; if (css_zahl1000(ct, ct + cl, &z)) e->count1000 = z < 0 ? 0 : z; } }
            e->richtung = (uint8_t)(rt ? richtung_von(rt, rl) : 0); e->fuellung = (uint8_t)(ft ? fuellung_von(ft, fl) : 0);
            e->letzte_iter = 0; e->pausiert = (uint8_t)pausiert; e->t_pause = now;
            spuren_bauen(n, a, e, kf);
            if (!e->ntr) { eintrag_frei(e); a->n--; continue; }
            gesehen[a->n - 1] = 1;
        }
    }
    for (int i = a->n - 1; i >= 0; i--) {
        if (a->e[i]->art != E_ANIMATION) continue;
        if (!gesehen[i]) eintrag_entfernen_unmittelbar(n, a, i, 1);
    }
}


static void basis_merken(struct ak* a, const struct style* st);
/* ─── Web Animations (element.animate) ─── */
#define WA_MAX 128
struct wa { int id; struct dom_node* n; uint8_t zustand; };   /* zustand: 0 laeuft, 1 pausiert, 2 fertig, 3 abgebrochen */
static struct wa g_wa[WA_MAX]; static int g_wa_n, g_wa_id = 1;
static struct wa* wa_finden(int id) { for (int i = 0; i < g_wa_n; i++) if (g_wa[i].id == id) return &g_wa[i]; return 0; }
static struct entry* wa_eintrag(int id, struct dom_node** pn, int* pi) {
    struct wa* w = wa_finden(id); if (!w || !w->n || !w->n->anim) return 0;
    struct ak* a = (struct ak*)w->n->anim;
    for (int i = 0; i < a->n; i++) if (a->e[i]->art == E_WA && a->e[i]->wa_id == id) { *pn = w->n; *pi = i; return a->e[i]; }
    return 0;
}
static void wa_ende(struct dom_node* n, struct entry* e, int zustand) {
    struct wa* w = wa_finden(e->wa_id); if (w) w->zustand = (uint8_t)zustand;
    ev_push(n, zustand == 2 ? 8 : 9, e->name, 0);
}

int anim_wa_starten(struct dom_node* n, const char* stufen, int dauer_ms, int verz_ms, int iter1000, int richtung, int fuellung, const char* timing, int* id_out) {
    if (!n || n->typ != DOM_ELEMENT) return 0;
    struct ak* a = (struct ak*)n->anim;
    if (!a) { a = (struct ak*)kmalloc(sizeof *a); if (!a) return 0; memset(a, 0, sizeof *a); n->anim = a; }
    if (!a->basis_da) basis_merken(a, &n->stil);
    struct entry* e = eintrag_neu(a); if (!e) return 0;
    e->art = E_WA; e->dur = dauer_ms; e->delay = verz_ms; e->count1000 = iter1000; e->richtung = (uint8_t)richtung; e->fuellung = (uint8_t)fuellung;
    e->t0 = jetzt(); tfn_lesen(timing, timing ? (int)strlen(timing) : 0, &e->tf);
    if (g_wa_n >= WA_MAX) { for (int i = 0; i < WA_MAX - 1; i++) g_wa[i] = g_wa[i + 1]; g_wa_n = WA_MAX - 1; }
    int id = g_wa_id++; e->wa_id = id;
    g_wa[g_wa_n].id = id; g_wa[g_wa_n].n = n; g_wa[g_wa_n].zustand = 0; g_wa_n++;
    { char t[40]; t[0] = 'w'; t[1] = 'a'; int v = id, k = 2; char b[12]; int bn = 0; while (v) { b[bn++] = (char)('0' + v % 10); v /= 10; } while (bn) t[k++] = b[--bn]; t[k] = 0; propname_kopie(e->name, t, k); }
    /* Stufen lesen: Zeile "offset|name:wert;name:wert" */
    struct style* tmp = (struct style*)kmalloc(sizeof *tmp);
    struct track* tr = (struct track*)kmalloc(sizeof(struct track) * AP_ANZ);
    if (!tmp || !tr) { if (tmp) kfree(tmp); if (tr) kfree(tr); eintrag_frei(e); a->n--; return 0; }
    memset(tr, 0, sizeof(struct track) * AP_ANZ);
    int nt = 0; int idx[AP_ANZ]; for (int i = 0; i < AP_ANZ; i++) idx[i] = -1;
    const struct style* par = n->eltern && n->eltern->typ == DOM_ELEMENT ? &n->eltern->stil : 0;
    const char* p = stufen;
    while (*p) {
        int off = 0; while (*p >= '0' && *p <= '9') { off = off * 10 + (*p - '0'); p++; }
        if (*p == '|') p++;
        memcpy(tmp, &n->stil, sizeof *tmp);
        uint64_t m = 0;
        while (*p && *p != '\n') {
            const char* ns = p; while (*p && *p != ':' && *p != '\n') p++;
            int nl = (int)(p - ns); if (*p != ':') break; p++;
            const char* vs = p; int dt = 0; while (*p && *p != '\n' && !(*p == ';' && dt == 0)) { if (*p == '(') dt++; else if (*p == ')') dt--; p++; }
            int vl = (int)(p - vs); if (*p == ';') p++;
            int prop = css_wert_anwenden(tmp, par, ns, nl, vs, vl);
            if (prop) m |= prop_maske(prop);
        }
        if (*p == '\n') p++;
        for (int ap = 0; ap < AP_ANZ; ap++) {
            if (!(m & BIT(ap))) continue;
            if (idx[ap] < 0) { idx[ap] = nt; tr[nt].ap = (uint8_t)ap; nt++; }
            struct track* t = &tr[idx[ap]]; if (t->n >= 6) continue;
            t->off[t->n] = (int16_t)off; av_lesen(tmp, ap, &t->v[t->n]); t->n++; e->apmask |= BIT(ap);
        }
    }
    kfree(tmp);
    if (nt) { e->tr = (struct track*)kmalloc(sizeof(struct track) * (size_t)nt); if (e->tr) { memcpy(e->tr, tr, sizeof(struct track) * (size_t)nt); e->ntr = nt; } }
    kfree(tr);
    if (!e->ntr) { struct wa* w = wa_finden(id); if (w) w->zustand = 3; eintrag_frei(e); a->n--; *id_out = id; return 1; }
    akt_hinzu(n); g_wa_flags |= 1;
    *id_out = id; return 1;
}

static uint64_t wa_basis_zurueck(struct dom_node* n, struct entry* e) {
    struct ak* a = (struct ak*)n->anim; uint64_t m = 0;
    for (int i = 0; i < e->ntr; i++) { struct av b; basis_lesen(a, e->tr[i].ap, &b); av_schreiben(a, &n->stil, e->tr[i].ap, &b); m |= BIT(e->tr[i].ap); }
    return m;
}

void anim_wa_steuern(int id, int op, int wert) {
    struct dom_node* n; int i; struct entry* e = wa_eintrag(id, &n, &i);
    struct wa* w = wa_finden(id);
    uint64_t now = jetzt();
    if (!e) { if (op == 2 && w && w->zustand < 2) w->zustand = 3; return; }
    struct ak* a = (struct ak*)n->anim;
    switch (op) {
    case 0: if (!e->pausiert) { e->pausiert = 1; e->t_pause = now; if (w && w->zustand == 0) w->zustand = 1; } break;
    case 1: if (e->pausiert) { e->pausiert = 0; e->t0 += now - e->t_pause; if (w && w->zustand == 1) w->zustand = 0; } break;
    case 2: { uint64_t m = wa_basis_zurueck(n, e); wa_ende(n, e, 3); eintrag_entfernen_unmittelbar(n, a, i, 0); g_wa_flags |= 1 | ((m & LAYOUT_AP) ? 2 : 0); break; }
    case 3: {   /* ans Ende springen */
        int64_t total = e->count1000 < 0 ? 0 : (int64_t)e->dur * e->count1000 / 1000;
        e->t0 = now - (uint64_t)e->delay - (uint64_t)total - 1; if (e->pausiert) e->t_pause = now; g_wa_flags |= 1; break; }
    case 4: e->t0 = now - (uint64_t)(wert > 0 ? wert : 0); if (e->pausiert) e->t_pause = now; g_wa_flags |= 1; break;
    }
}
int anim_wa_zustand(int id, int* zeit_ms) {
    struct wa* w = wa_finden(id); if (!w) { *zeit_ms = 0; return 3; }
    struct dom_node* n; int i; struct entry* e = wa_eintrag(id, &n, &i);
    if (e) { uint64_t te = e->pausiert ? e->t_pause : jetzt(); *zeit_ms = (int)(te - e->t0); } else *zeit_ms = 0;
    return w->zustand;
}

/* ─── Stil-Hook ─── */
static void basis_merken(struct ak* a, const struct style* st) {
    memcpy(&a->basis, st, sizeof a->basis);
    for (int ap = 0; ap < AP_ANZ; ap++) {
        int si = ap_str_index(ap); if (si < 0) continue;
        const char* s = *ap_strptr(st, ap);
        if (!s) s = "none";
        int l = (int)strlen(s); if (l > 127) l = 127; memcpy(a->bstr[si], s, (size_t)l); a->bstr[si][l] = 0;
    }
    a->basis_da = 1;
}

void anim_nach_stil(struct dom_node* n) {
    struct style* st = &n->stil;
    struct ak* a = (struct ak*)n->anim;
    if (!a && !st->anim_d) return;
    if (!a) {
        if (!st->anim_d->tr_prop && !st->anim_d->an_name) return;
        a = (struct ak*)kmalloc(sizeof *a); if (!a) return;
        memset(a, 0, sizeof *a); n->anim = a;
    }
    uint64_t now = jetzt();
    if (st->display == STYLE_DISPLAY_NONE) {
        for (int i = a->n - 1; i >= 0; i--) eintrag_entfernen_unmittelbar(n, a, i, 0);
        akt_weg(n); basis_merken(a, st); return;
    }
    if (a->basis_da) uebergaenge_pruefen(n, a, st, now);
    animationen_abgleichen(n, a, st, now);
    basis_merken(a, st);
    uint64_t geaendert = 0;
    for (int i = a->n - 1; i >= 0; i--) {
        struct entry* e = a->e[i];
        geaendert |= eintrag_anwenden(n, a, e, now, 0);
        if (e->entfernen) eintrag_entfernen_unmittelbar(n, a, i, 0);
    }
    (void)geaendert;
    if (a->n) akt_hinzu(n); else akt_weg(n);
    if (!a->n && !st->anim_d) { kfree(a); n->anim = 0; }
}

int anim_tick(unsigned long long ms) {
    (void)ms; uint64_t now = jetzt();
    int flags = 0;
    for (int k = 0; k < g_nakt; k++) {
        struct dom_node* n = g_akt[k]; struct ak* a = (struct ak*)n->anim;
        if (!a) { g_akt[k] = g_akt[--g_nakt]; k--; continue; }
        uint64_t m = 0;
        int ox0 = 0, oy0 = 0, ox1 = 0, oy1 = 0, alt_ok = 0;
        if (!(flags & 18)) alt_ok = render_knoten_bereich(n, &ox0, &oy0, &ox1, &oy1);      /* Bereich vor der Aenderung (teilweises Neuzeichnen) */
        for (int i = a->n - 1; i >= 0; i--) {
            struct entry* e = a->e[i];
            if (e->art != E_UEBERGANG && e->zustand == 2) continue;      /* gehaltene Endwerte */
            m |= eintrag_anwenden(n, a, e, now, 1);
            if (e->entfernen) eintrag_entfernen_unmittelbar(n, a, i, 0);
        }
        if (m) {
            flags |= 1; if (m & LAYOUT_AP) flags |= 2;
            else if (!(flags & 16)) {
                int nx0, ny0, nx1, ny1;
                if (alt_ok && render_knoten_bereich(n, &nx0, &ny0, &nx1, &ny1)) { render_ungueltig_bereich(ox0, oy0, ox1, oy1); render_ungueltig_bereich(nx0, ny0, nx1, ny1); }
                else flags |= 16;       /* Bereich nicht bestimmbar: ganz neu zeichnen */
            }
        }
        int aktiv = 0; for (int i = 0; i < a->n; i++) if (a->e[i]->zustand != 2 || a->e[i]->art == E_UEBERGANG) aktiv = 1;
        if (!aktiv) { akt_weg(n); k--; }
    }
    if (g_ev_n) flags |= 4;
    if (g_wa_flags) flags |= g_wa_flags | 16;
    g_wa_flags = 0;
    return flags;
}
