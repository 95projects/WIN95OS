/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* Win95OS - Vektorgrafik-Kern fuer <canvas> und SVG. Siehe vg.h. */
#include "vg.h"

#ifdef VG_HOST
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#define V_ALLOC(n) malloc(n)
#define V_FREE(p) free(p)
#else
#include "heap.h"
#include "string.h"
#include "browserbild.h"
#define V_ALLOC(n) kmalloc(n)
#define V_FREE(p) kfree(p)
#endif

typedef int64_t i64;
typedef uint64_t u64;

static inline int imin(int a, int b) { return a < b ? a : b; }
static inline int imax(int a, int b) { return a > b ? a : b; }
static inline int iabs(int a) { return a < 0 ? -a : a; }

static void* v_calloc(unsigned long n) { void* p = V_ALLOC(n); if (p) memset(p, 0, n); return p; }

void* vg_gross_neu(uint64_t bytes, uint64_t* seiten) {
    if (seiten) *seiten = 0;
#ifdef VG_HOST
    void* p = malloc(bytes ? bytes : 1);
    if (p) memset(p, 0, bytes);
    return p;
#else
    if (bytes < 65536) return v_calloc((unsigned long)bytes);
    uint64_t s = 0;
    void* p = browserbild_puffer(bytes, &s);
    if (!p) return 0;
    memset(p, 0, bytes);
    if (seiten) *seiten = s;
    return p;
#endif
}
void vg_gross_frei(void* p, uint64_t seiten) {
    if (!p) return;
#ifdef VG_HOST
    (void)seiten; free(p);
#else
    if (seiten) browserbild_puffer_frei(p, seiten); else kfree(p);
#endif
}
void vg_frei(void* p) { V_FREE(p); }

/* ───────── Festkomma ───────── */
vgf vg_mul(vgf a, vgf b) { return (vgf)(((i64)a * b) >> 16); }
vgf vg_div(vgf a, vgf b) { if (!b) return 0; return (vgf)(((i64)a * 65536) / b); }
static u64 isqrt64(u64 v) {
    u64 r = 0, bit = (u64)1 << 62;
    while (bit > v) bit >>= 2;
    while (bit) { if (v >= r + bit) { v -= r + bit; r = (r >> 1) + bit; } else r >>= 1; bit >>= 2; }
    return r;
}
vgf vg_wurzel(vgf v) { if (v <= 0) return 0; return (vgf)isqrt64((u64)v << 16); }

#define TAB_N 4096
static int32_t sin_tab[TAB_N + 1];      /* Q16, ein voller Umlauf in 4096 Schritten */
static int tab_fertig;
static void tab_init(void) {
    if (tab_fertig) return;
    /* Drehung um 2*pi/4096 in Q30, nur das erste Viertel wird gerechnet, der Rest folgt aus der Symmetrie */
    const i64 CD = 1073740561, SD = 1647099;
    i64 s = 0, c = (i64)1 << 30;
    int32_t q[TAB_N / 4 + 1];
    for (int k = 0; k <= TAB_N / 4; k++) {
        q[k] = (int32_t)((s + (1 << 13)) >> 14);
        i64 ns = (s * CD + c * SD) >> 30, nc = (c * CD - s * SD) >> 30;
        s = ns; c = nc;
    }
    q[TAB_N / 4] = 65536;
    for (int k = 0; k <= TAB_N / 4; k++) {
        sin_tab[k] = q[k];
        sin_tab[TAB_N / 2 - k] = q[k];
        sin_tab[TAB_N / 2 + k] = -q[k];
        sin_tab[TAB_N - k] = -q[k];
    }
    tab_fertig = 1;
}
static vgf sin_turn(i64 t16) {      /* t16: Umlaeufe in Q16 */
    tab_init();
    uint32_t t = (uint32_t)(t16 & 0xFFFF);          /* 0..65535 = ein Umlauf */
    uint32_t i = t >> 4, f = t & 15;
    int32_t a = sin_tab[i], b = sin_tab[i + 1];
    return a + (int32_t)(((int64_t)(b - a) * (int32_t)f) >> 4);
}
void vg_sincos(vgf w, vgf* s, vgf* c) {
    /* Winkel (rad, Q16) -> Umlaeufe (Q16): / (2 pi) = * 0.1591549 */
    i64 t = ((i64)w * 1591549) / 10000000; if (w < 0 && ((i64)w * 1591549) % 10000000) t--;
    if (s) *s = sin_turn(t);
    if (c) *c = sin_turn(t + 16384);
}
vgf vg_atan2(vgf y, vgf x) {
    static const int32_t at[18] = { 51472, 30386, 16055, 8150, 4091, 2047, 1024, 512, 256, 128, 64, 32, 16, 8, 4, 2, 1, 0 };
    if (!x && !y) return 0;
    i64 xx = x, yy = y, z = 0;
    int add = 0;
    if (xx < 0) { xx = -xx; yy = -yy; add = 1; }   /* um pi drehen */
    for (int i = 0; i < 17; i++) {
        i64 nx, ny;
        if (yy > 0) { nx = xx + (yy >> i); ny = yy - (xx >> i); z += at[i]; }
        else { nx = xx - (yy >> i); ny = yy + (xx >> i); z -= at[i]; }
        xx = nx; yy = ny;
    }
    if (add) z += (y >= 0) ? 205887 : -205887;
    return (vgf)z;
}

/* ───────── Matrizen ───────── */
void vg_matrix_eins(struct vg_matrix* m) { m->a = VG_EINS; m->b = 0; m->c = 0; m->d = VG_EINS; m->e = 0; m->f = 0; }
void vg_matrix_mul(struct vg_matrix* r, const struct vg_matrix* a, const struct vg_matrix* b) {
    struct vg_matrix t;
    t.a = (vgf)(((i64)a->a * b->a + (i64)a->c * b->b) >> 16);
    t.b = (vgf)(((i64)a->b * b->a + (i64)a->d * b->b) >> 16);
    t.c = (vgf)(((i64)a->a * b->c + (i64)a->c * b->d) >> 16);
    t.d = (vgf)(((i64)a->b * b->c + (i64)a->d * b->d) >> 16);
    t.e = (vgf)((((i64)a->a * b->e + (i64)a->c * b->f) >> 16) + a->e);
    t.f = (vgf)((((i64)a->b * b->e + (i64)a->d * b->f) >> 16) + a->f);
    *r = t;
}
int vg_matrix_inv(struct vg_matrix* r, const struct vg_matrix* m) {
    i64 det = ((i64)m->a * m->d - (i64)m->b * m->c) >> 16;    /* Q16 */
    if (det == 0) return 0;
    struct vg_matrix t;
    t.a = (vgf)(((i64)m->d << 16) / det);
    t.b = (vgf)(-((i64)m->b << 16) / det);
    t.c = (vgf)(-((i64)m->c << 16) / det);
    t.d = (vgf)(((i64)m->a << 16) / det);
    t.e = (vgf)(-(((i64)t.a * m->e + (i64)t.c * m->f) >> 16));
    t.f = (vgf)(-(((i64)t.b * m->e + (i64)t.d * m->f) >> 16));
    *r = t;
    return 1;
}
static inline i64 clampf(i64 v) { return v > 0x7FFFFFFF ? 0x7FFFFFFF : v < -0x7FFFFFFF ? -0x7FFFFFFF : v; }
void vg_punkt(const struct vg_matrix* m, vgf x, vgf y, vgf* ox, vgf* oy) {
    *ox = (vgf)clampf((((i64)m->a * x + (i64)m->c * y) >> 16) + m->e);
    *oy = (vgf)clampf((((i64)m->b * x + (i64)m->d * y) >> 16) + m->f);
}
/* mittlerer Massstab (fuer Toleranzen und Strichbreiten) */
static vgf matrix_massstab(const struct vg_matrix* m) {
    i64 det = ((i64)m->a * m->d - (i64)m->b * m->c) >> 16;
    if (det < 0) det = -det;
    return vg_wurzel((vgf)(det > 0x7FFFFFFF ? 0x7FFFFFFF : det));
}

#ifndef VG_HOST
#include "cssint.h"
#include "wfont.h"
#endif
int vg_farbe_lesen(const char* s, uint32_t* argb) {
#ifdef VG_HOST
    /* Host-Test: nur #rgb, #rrggbb, rgb()/rgba() und ein paar Namen */
    while (*s == ' ') s++;
    if (*s == '#') {
        uint32_t v = 0; int n = 0; const char* p = s + 1;
        for (; (*p >= '0' && *p <= '9') || (*p >= 'a' && *p <= 'f') || (*p >= 'A' && *p <= 'F'); p++, n++)
            v = v * 16 + (*p <= '9' ? *p - '0' : (*p | 32) - 'a' + 10);
        if (n == 3) { uint32_t r = (v >> 8) & 15, g = (v >> 4) & 15, b = v & 15; *argb = 0xFF000000u | (r * 17) << 16 | (g * 17) << 8 | b * 17; return 1; }
        if (n == 6) { *argb = 0xFF000000u | v; return 1; }
        if (n == 8) { *argb = (v << 24) | (v >> 8); return 1; }
        return 0;
    }
    static const struct { const char* n; uint32_t c; } nm[] = { {"red", 0xFFFF0000u}, {"green", 0xFF008000u}, {"blue", 0xFF0000FFu}, {"black", 0xFF000000u}, {"white", 0xFFFFFFFFu},
        {"yellow", 0xFFFFFF00u}, {"orange", 0xFFFFA500u}, {"transparent", 0}, {"gray", 0xFF808080u}, {"purple", 0xFF800080u} };
    for (unsigned i = 0; i < sizeof nm / sizeof nm[0]; i++) if (!strcmp(s, nm[i].n)) { *argb = nm[i].c; return 1; }
    if (!strncmp(s, "rgb", 3)) {
        int v[4] = { 0, 0, 0, 255 }, k = 0; double a = 1; const char* p = strchr(s, '(');
        if (!p) return 0; p++;
        while (*p && k < 4) { while (*p == ' ' || *p == ',' || *p == '/') p++; char* e; double d = strtod(p, &e); if (e == p) break; if (k == 3) a = d; else v[k] = (int)(d + 0.5); k++; p = e; }
        if (k < 3) return 0;
        *argb = ((uint32_t)(a * 255 + 0.5) << 24) | ((uint32_t)v[0] << 16) | ((uint32_t)v[1] << 8) | (uint32_t)v[2];
        return 1;
    }
    return 0;
#else
    uint32_t o = 0;
    int n = css_farbe(s, s + strlen(s), &o);
    if (!n) return 0;
    *argb = o;
    return 1;
#endif
}

/* ───────── Flaeche ───────── */
struct vg_flaeche* vg_flaeche_neu(int w, int h) {
    if (w < 0 || h < 0 || (u64)w * (u64)h > VG_MAX_PIXEL) return 0;
    struct vg_flaeche* f = (struct vg_flaeche*)v_calloc(sizeof *f);
    if (!f) return 0;
    f->w = w; f->h = h;
    if (w && h) {
        f->px = (uint32_t*)vg_gross_neu((u64)w * h * 4, &f->seiten);
        if (!f->px) { V_FREE(f); return 0; }
    }
    return f;
}
int vg_flaeche_groesse(struct vg_flaeche* f, int w, int h) {
    if (w < 0 || h < 0 || (u64)w * (u64)h > VG_MAX_PIXEL) return 0;
    uint32_t* np = 0; u64 ns = 0;
    if (w && h) { np = (uint32_t*)vg_gross_neu((u64)w * h * 4, &ns); if (!np) return 0; }
    if (f->px) vg_gross_frei(f->px, f->seiten);
    f->px = np; f->seiten = ns; f->w = w; f->h = h;
    return 1;
}
void vg_flaeche_frei(struct vg_flaeche* f) {
    if (!f) return;
    if (f->px) vg_gross_frei(f->px, f->seiten);
    V_FREE(f);
}
void vg_flaeche_lesen(const struct vg_flaeche* f, int x, int y, int w, int h, uint8_t* o) {
    for (int j = 0; j < h; j++) for (int i = 0; i < w; i++) {
        int sx = x + i, sy = y + j; uint32_t p = 0;
        if (sx >= 0 && sy >= 0 && sx < f->w && sy < f->h) p = f->px[(long)sy * f->w + sx];
        uint32_t a = p >> 24, r = (p >> 16) & 255, g = (p >> 8) & 255, b = p & 255;
        if (a && a < 255) { r = (r * 255 + a / 2) / a; g = (g * 255 + a / 2) / a; b = (b * 255 + a / 2) / a; if (r > 255) r = 255; if (g > 255) g = 255; if (b > 255) b = 255; }
        else if (!a) r = g = b = 0;
        uint8_t* q = o + ((long)j * w + i) * 4;
        q[0] = (uint8_t)r; q[1] = (uint8_t)g; q[2] = (uint8_t)b; q[3] = (uint8_t)a;
    }
}
void vg_flaeche_schreiben(struct vg_flaeche* f, int x, int y, int w, int h, const uint8_t* rgba, int dx, int dy, int dw, int dh) {
    for (int j = dy; j < dy + dh; j++) for (int i = dx; i < dx + dw; i++) {
        if (i < 0 || j < 0 || i >= w || j >= h) continue;
        int tx = x + i, ty = y + j;
        if (tx < 0 || ty < 0 || tx >= f->w || ty >= f->h) continue;
        const uint8_t* q = rgba + ((long)j * w + i) * 4;
        uint32_t a = q[3], r = q[0], g = q[1], b = q[2];
        if (a < 255) { r = (r * a + 127) / 255; g = (g * a + 127) / 255; b = (b * a + 127) / 255; }
        f->px[(long)ty * f->w + tx] = (a << 24) | (r << 16) | (g << 8) | b;
    }
}

/* ───────── Pfad ───────── */
enum { OP_M = 0, OP_L = 1, OP_C = 2, OP_Z = 3 };
#define PFAD_PT_MAX 400000

struct vg_pfad {
    uint8_t* op; int nop, cop;
    vgf* pt; int npt, cpt;               /* Paare */
    vgf cux, cuy, sux, suy;              /* aktueller und Anfangspunkt im Benutzerraum (fuer arcTo, closePath) */
    int hat;                             /* aktueller Punkt vorhanden */
    int voll;
};

struct vg_pfad* vg_pfad_neu(void) { return (struct vg_pfad*)v_calloc(sizeof(struct vg_pfad)); }
void vg_pfad_frei(struct vg_pfad* p) { if (!p) return; V_FREE(p->op); V_FREE(p->pt); V_FREE(p); }
void vg_pfad_leeren(struct vg_pfad* p) { p->nop = 0; p->npt = 0; p->hat = 0; p->voll = 0; }
int vg_pfad_leer(const struct vg_pfad* p) { return p->nop == 0; }
static int pfad_op(struct vg_pfad* p, int op) {
    if (p->nop >= p->cop) {
        int nc = p->cop ? p->cop * 2 : 64;
        uint8_t* n = (uint8_t*)V_ALLOC(nc);
        if (!n) { p->voll = 1; return 0; }
        if (p->op) { memcpy(n, p->op, p->nop); V_FREE(p->op); }
        p->op = n; p->cop = nc;
    }
    p->op[p->nop++] = (uint8_t)op;
    return 1;
}
static int pfad_pt(struct vg_pfad* p, vgf x, vgf y) {
    if (p->npt >= PFAD_PT_MAX) { p->voll = 1; return 0; }
    if (p->npt >= p->cpt) {
        int nc = p->cpt ? p->cpt * 2 : 128;
        vgf* n = (vgf*)V_ALLOC((unsigned long)nc * 8);
        if (!n) { p->voll = 1; return 0; }
        if (p->pt) { memcpy(n, p->pt, (unsigned long)p->npt * 8); V_FREE(p->pt); }
        p->pt = n; p->cpt = nc;
    }
    p->pt[p->npt * 2] = x; p->pt[p->npt * 2 + 1] = y; p->npt++;
    return 1;
}

/* Grenzen des Pfades (Raum der Punkte); Kurven werden abgetastet. 0 = leer */
int vg_pfad_grenzen(const struct vg_pfad* p, vgf* ox0, vgf* oy0, vgf* ox1, vgf* oy1) {
    int k = 0, have = 0; vgf x0 = 0, y0 = 0, x1 = 0, y1 = 0, cx = 0, cy = 0;
#define ERW(X, Y) do { vgf _x = (X), _y = (Y); if (!have) { x0 = x1 = _x; y0 = y1 = _y; have = 1; } else { if (_x < x0) x0 = _x; if (_x > x1) x1 = _x; if (_y < y0) y0 = _y; if (_y > y1) y1 = _y; } } while (0)
    for (int i = 0; i < p->nop; i++) {
        int o = p->op[i];
        if (o == OP_M || o == OP_L) { cx = p->pt[k * 2]; cy = p->pt[k * 2 + 1]; k++; ERW(cx, cy); }
        else if (o == OP_C) {
            i64 ax = cx, ay = cy, bx = p->pt[k * 2], by = p->pt[k * 2 + 1], dx = p->pt[k * 2 + 2], dy = p->pt[k * 2 + 3], ex = p->pt[k * 2 + 4], ey = p->pt[k * 2 + 5];
            for (int t = 1; t <= 16; t++) {
                i64 u = t * 4096, v = 65536 - u;      /* Q16 */
                i64 b0 = (((v * v) >> 16) * v) >> 16, b1 = 3 * (((v * v) >> 16) * u >> 16), b2 = 3 * (((u * u) >> 16) * v >> 16), b3 = (((u * u) >> 16) * u) >> 16;
                ERW((vgf)((ax * b0 + bx * b1 + dx * b2 + ex * b3) >> 16), (vgf)((ay * b0 + by * b1 + dy * b2 + ey * b3) >> 16));
            }
            cx = (vgf)ex; cy = (vgf)ey; k += 3;
        }
    }
#undef ERW
    if (!have) return 0;
    *ox0 = x0; *oy0 = y0; *ox1 = x1; *oy1 = y1; return 1;
}
/* Erster Teilpfad als Linienzug (Kurven in 14 Stuecke zerlegt) -- fuer textPath. Rueckgabe: Punktzahl (Paare x,y in out) */
int vg_pfad_linienzug(const struct vg_pfad* p, vgf* out, int max) {
    int n = 0, k = 0; vgf cx = 0, cy = 0, sx = 0, sy = 0, startx = 0, starty = 0; int ersten = 0;
    for (int i = 0; i < p->nop && n < max; i++) {
        int o = p->op[i];
        if (o == OP_M) { if (ersten) break; ersten = 1; cx = sx = p->pt[k * 2]; cy = sy = p->pt[k * 2 + 1]; k++; out[n * 2] = cx; out[n * 2 + 1] = cy; n++; }
        else if (o == OP_L) { cx = p->pt[k * 2]; cy = p->pt[k * 2 + 1]; k++; out[n * 2] = cx; out[n * 2 + 1] = cy; n++; }
        else if (o == OP_C) {
            i64 ax = cx, ay = cy, bx = p->pt[k * 2], by = p->pt[k * 2 + 1], dx = p->pt[k * 2 + 2], dy = p->pt[k * 2 + 3], ex = p->pt[k * 2 + 4], ey = p->pt[k * 2 + 5];
            for (int t = 1; t <= 14 && n < max; t++) {
                i64 u = t * 65536 / 14, v = 65536 - u;
                i64 b0 = (((v * v) >> 16) * v) >> 16, b1 = 3 * (((v * v) >> 16) * u >> 16), b2 = 3 * (((u * u) >> 16) * v >> 16), b3 = (((u * u) >> 16) * u) >> 16;
                out[n * 2] = (vgf)((ax * b0 + bx * b1 + dx * b2 + ex * b3) >> 16); out[n * 2 + 1] = (vgf)((ay * b0 + by * b1 + dy * b2 + ey * b3) >> 16); n++;
            }
            cx = (vgf)ex; cy = (vgf)ey; k += 3;
        } else if (o == OP_Z) { if (n < max && (cx != sx || cy != sy)) { out[n * 2] = sx; out[n * 2 + 1] = sy; n++; } break; }
    }
    (void)startx; (void)starty;
    return n;
}
/* Alle Teilpfade als Linienzuege (Kurven in 14 Segmente), jeder Teilpfad implizit geschlossen. neu[i] = 1 am ersten Punkt eines Teilpfades. Rueckgabe: Punktzahl */
int vg_pfad_polygone(const struct vg_pfad* p, vgf* out, uint8_t* neu, int max) {
    int n = 0, k = 0; vgf cx = 0, cy = 0;
    for (int i = 0; i < p->nop && n < max; i++) {
        int o = p->op[i];
        if (o == OP_M) { cx = p->pt[k * 2]; cy = p->pt[k * 2 + 1]; k++; out[n * 2] = cx; out[n * 2 + 1] = cy; neu[n] = 1; n++; }
        else if (o == OP_L) { cx = p->pt[k * 2]; cy = p->pt[k * 2 + 1]; k++; if (n < max) { out[n * 2] = cx; out[n * 2 + 1] = cy; neu[n] = 0; n++; } }
        else if (o == OP_C) {
            i64 ax = cx, ay = cy, bx = p->pt[k * 2], by = p->pt[k * 2 + 1], dx = p->pt[k * 2 + 2], dy = p->pt[k * 2 + 3], ex = p->pt[k * 2 + 4], ey = p->pt[k * 2 + 5];
            for (int t = 1; t <= 14 && n < max; t++) {
                i64 u = t * 65536 / 14, v = 65536 - u;
                i64 b0 = (((v * v) >> 16) * v) >> 16, b1 = 3 * (((v * v) >> 16) * u >> 16), b2 = 3 * (((u * u) >> 16) * v >> 16), b3 = (((u * u) >> 16) * u) >> 16;
                out[n * 2] = (vgf)((ax * b0 + bx * b1 + dx * b2 + ex * b3) >> 16); out[n * 2 + 1] = (vgf)((ay * b0 + by * b1 + dy * b2 + ey * b3) >> 16); neu[n] = 0; n++;
            }
            cx = (vgf)ex; cy = (vgf)ey; k += 3;
        }
    }
    return n;
}
/* Ecken des Pfades fuer SVG-Markierungen: Endpunkte aller Segmente mit ein- und ausgehender Richtung. */
static void ecke_richtung(vgf* rx, vgf* ry, vgf ax, vgf ay, vgf bx, vgf by) { *rx = bx - ax; *ry = by - ay; }
int vg_pfad_ecken(const struct vg_pfad* p, struct vg_ecke* e, int max) {
    int n = 0, k = 0, start = -1; vgf cx = 0, cy = 0, sx = 0, sy = 0;
    for (int i = 0; i < p->nop && n < max; i++) {
        int o = p->op[i];
        if (o == OP_M) {
            cx = sx = p->pt[k * 2]; cy = sy = p->pt[k * 2 + 1]; k++;
            struct vg_ecke* c = &e[n]; memset(c, 0, sizeof *c); c->x = cx; c->y = cy; start = n; n++;
        } else if (o == OP_L) {
            vgf x = p->pt[k * 2], y = p->pt[k * 2 + 1]; k++;
            if (n > 0) { e[n - 1].hat_aus = 1; ecke_richtung(&e[n - 1].ox, &e[n - 1].oy, cx, cy, x, y); }
            struct vg_ecke* c = &e[n]; memset(c, 0, sizeof *c); c->x = x; c->y = y; c->hat_ein = 1; ecke_richtung(&c->ix, &c->iy, cx, cy, x, y); n++;
            cx = x; cy = y;
        } else if (o == OP_C) {
            vgf x1 = p->pt[k * 2], y1 = p->pt[k * 2 + 1], x2 = p->pt[k * 2 + 2], y2 = p->pt[k * 2 + 3], x = p->pt[k * 2 + 4], y = p->pt[k * 2 + 5]; k += 3;
            if (n > 0) {
                vgf dx = x1 - cx, dy = y1 - cy; if (!dx && !dy) { dx = x2 - cx; dy = y2 - cy; } if (!dx && !dy) { dx = x - cx; dy = y - cy; }
                e[n - 1].hat_aus = 1; e[n - 1].ox = dx; e[n - 1].oy = dy;
            }
            struct vg_ecke* c = &e[n]; memset(c, 0, sizeof *c); c->x = x; c->y = y; c->hat_ein = 1;
            { vgf dx = x - x2, dy = y - y2; if (!dx && !dy) { dx = x - x1; dy = y - y1; } if (!dx && !dy) { dx = x - cx; dy = y - cy; } c->ix = dx; c->iy = dy; }
            n++; cx = x; cy = y;
        } else if (o == OP_Z) {
            if (cx != sx || cy != sy) {
                if (n > 0) { e[n - 1].hat_aus = 1; ecke_richtung(&e[n - 1].ox, &e[n - 1].oy, cx, cy, sx, sy); }
                if (n < max) { struct vg_ecke* c = &e[n]; memset(c, 0, sizeof *c); c->x = sx; c->y = sy; c->hat_ein = 1; ecke_richtung(&c->ix, &c->iy, cx, cy, sx, sy); n++; }
            }
            if (start >= 0 && n > 0) {      /* geschlossen: Anfang und Ende teilen sich die Richtungen */
                struct vg_ecke* a = &e[start]; struct vg_ecke* z = &e[n - 1];
                if (a != z) { a->hat_ein = 1; a->ix = z->ix; a->iy = z->iy; z->hat_aus = 1; z->ox = a->ox; z->oy = a->oy; }
            }
            cx = sx; cy = sy;
        }
    }
    return n;
}
struct vg_pfad* vg_pfad_kopie(const struct vg_pfad* q) {
    struct vg_pfad* p = vg_pfad_neu();
    if (!p) return 0;
    if (q->nop) {
        p->op = (uint8_t*)V_ALLOC(q->nop); p->pt = (vgf*)V_ALLOC((unsigned long)(q->npt ? q->npt : 1) * 8);
        if (!p->op || !p->pt) { vg_pfad_frei(p); return 0; }
        memcpy(p->op, q->op, q->nop); memcpy(p->pt, q->pt, (unsigned long)q->npt * 8);
        p->nop = p->cop = q->nop; p->npt = q->npt; p->cpt = q->npt ? q->npt : 1;
    }
    p->cux = q->cux; p->cuy = q->cuy; p->sux = q->sux; p->suy = q->suy; p->hat = q->hat;
    return p;
}
static void tp(const struct vg_matrix* m, vgf x, vgf y, vgf* ox, vgf* oy) { if (m) vg_punkt(m, x, y, ox, oy); else { *ox = x; *oy = y; } }

void vg_pfad_move(struct vg_pfad* p, vgf x, vgf y, const struct vg_matrix* m) {
    vgf dx, dy; tp(m, x, y, &dx, &dy);
    /* aufeinanderfolgende moveTo: das letzte gilt */
    if (p->nop && p->op[p->nop - 1] == OP_M) { p->pt[(p->npt - 1) * 2] = dx; p->pt[(p->npt - 1) * 2 + 1] = dy; }
    else { if (!pfad_op(p, OP_M) || !pfad_pt(p, dx, dy)) return; }
    p->cux = p->sux = x; p->cuy = p->suy = y; p->hat = 1;
}
void vg_pfad_line(struct vg_pfad* p, vgf x, vgf y, const struct vg_matrix* m) {
    if (!p->hat) { vg_pfad_move(p, x, y, m); return; }
    vgf dx, dy; tp(m, x, y, &dx, &dy);
    if (p->nop && p->op[p->nop - 1] == OP_Z) {        /* nach closePath beginnt ein neuer Teilpfad am Anfangspunkt */
        vgf sx, sy; tp(m, p->sux, p->suy, &sx, &sy);
        if (!pfad_op(p, OP_M) || !pfad_pt(p, sx, sy)) return;
    }
    if (!pfad_op(p, OP_L) || !pfad_pt(p, dx, dy)) return;
    p->cux = x; p->cuy = y;
}
void vg_pfad_kubik(struct vg_pfad* p, vgf x1, vgf y1, vgf x2, vgf y2, vgf x, vgf y, const struct vg_matrix* m) {
    if (!p->hat) vg_pfad_move(p, x1, y1, m);
    if (p->nop && p->op[p->nop - 1] == OP_Z) {
        vgf sx, sy; tp(m, p->sux, p->suy, &sx, &sy);
        if (!pfad_op(p, OP_M) || !pfad_pt(p, sx, sy)) return;
    }
    vgf a, b, c, d, e, f;
    tp(m, x1, y1, &a, &b); tp(m, x2, y2, &c, &d); tp(m, x, y, &e, &f);
    if (!pfad_op(p, OP_C) || !pfad_pt(p, a, b) || !pfad_pt(p, c, d) || !pfad_pt(p, e, f)) return;
    p->cux = x; p->cuy = y;
}
void vg_pfad_quad(struct vg_pfad* p, vgf x1, vgf y1, vgf x, vgf y, const struct vg_matrix* m) {
    if (!p->hat) vg_pfad_move(p, x1, y1, m);
    vgf cx = p->cux, cy = p->cuy;
    vgf c1x = cx + (vgf)(((i64)(x1 - cx) * 2) / 3), c1y = cy + (vgf)(((i64)(y1 - cy) * 2) / 3);
    vgf c2x = x + (vgf)(((i64)(x1 - x) * 2) / 3), c2y = y + (vgf)(((i64)(y1 - y) * 2) / 3);
    vg_pfad_kubik(p, c1x, c1y, c2x, c2y, x, y, m);
}
void vg_pfad_zu(struct vg_pfad* p) {
    if (!p->hat || !p->nop) return;
    if (p->op[p->nop - 1] == OP_Z) return;
    pfad_op(p, OP_Z);
    p->cux = p->sux; p->cuy = p->suy;
}
void vg_pfad_rect(struct vg_pfad* p, vgf x, vgf y, vgf w, vgf h, const struct vg_matrix* m) {
    vg_pfad_move(p, x, y, m);
    vg_pfad_line(p, x + w, y, m);
    vg_pfad_line(p, x + w, y + h, m);
    vg_pfad_line(p, x, y + h, m);
    vg_pfad_zu(p);
    /* nach closePath: neuer Teilpfad am Anfangspunkt (Spezifikation) */
    p->cux = x; p->cuy = y;
}

/* Viertelkreis-Bezier-Faktor fuer einen Bogen vom Winkel th (<= 90 Grad): 4/3 * tan(th/4) */
static vgf bogen_k(vgf th) {
    vgf s, c; vg_sincos(th / 4, &s, &c);
    if (c <= 0) return 0;
    return (vgf)(((i64)s * 4 / 3 << 16) / c);
}

/* Bogen des Einheitskreises von a0 bis a0+sweep (sweep mit Vorzeichen), abgebildet mit L (Einheitskreis -> Benutzerraum), dann m */
static void bogen_einheit(struct vg_pfad* p, vgf a0, vgf sweep, const struct vg_matrix* L, const struct vg_matrix* m) {
    int n = 1;
    vgf as = sweep < 0 ? -sweep : sweep;
    if (as > 103000) n = 2;                       /* > ~90 Grad */
    if (as > 206000) n = 3;
    if (as > 309000) n = 4;
    if (as > 412000) n = 5;                       /* nicht erreichbar (<= 2 pi), Sicherheit */
    vgf step = sweep / n;
    vgf k = bogen_k(step);
    vgf a = a0;
    for (int i = 0; i < n; i++) {
        vgf b = (i == n - 1) ? a0 + sweep : a + step;
        vgf s0, c0, s1, c1;
        vg_sincos(a, &s0, &c0); vg_sincos(b, &s1, &c1);
        vgf x1 = c0 - vg_mul(k, s0), y1 = s0 + vg_mul(k, c0);
        vgf x2 = c1 + vg_mul(k, s1), y2 = s1 - vg_mul(k, c1);
        vgf ux1, uy1, ux2, uy2, ux, uy;
        vg_punkt(L, x1, y1, &ux1, &uy1); vg_punkt(L, x2, y2, &ux2, &uy2); vg_punkt(L, c1, s1, &ux, &uy);
        vg_pfad_kubik(p, ux1, uy1, ux2, uy2, ux, uy, m);
        a = b;
    }
}
int vg_pfad_ellipse(struct vg_pfad* p, vgf x, vgf y, vgf rx, vgf ry, vgf rot, vgf a0, vgf a1, int ccw, const struct vg_matrix* m) {
    if (rx < 0 || ry < 0) return -1;
    /* Winkelbereich nach Spezifikation */
    const vgf ZWEIPI = 411775;
    vgf sweep;
    if (!ccw) {
        if (a1 - a0 >= ZWEIPI) sweep = ZWEIPI;
        else { sweep = a1 - a0; sweep %= ZWEIPI; if (sweep < 0) sweep += ZWEIPI; if (sweep == 0 && a1 != a0) sweep = 0; }
    } else {
        if (a0 - a1 >= ZWEIPI) sweep = -ZWEIPI;
        else { sweep = a1 - a0; sweep %= ZWEIPI; if (sweep > 0) sweep -= ZWEIPI; }
    }
    vgf sr, cr; vg_sincos(rot, &sr, &cr);
    struct vg_matrix L;
    L.a = vg_mul(cr, rx); L.b = vg_mul(sr, rx); L.c = -vg_mul(sr, ry); L.d = vg_mul(cr, ry); L.e = x; L.f = y;
    vgf s0, c0, ux, uy;
    vg_sincos(a0, &s0, &c0); vg_punkt(&L, c0, s0, &ux, &uy);
    if (p->hat) vg_pfad_line(p, ux, uy, m); else vg_pfad_move(p, ux, uy, m);
    if (sweep != 0) bogen_einheit(p, a0, sweep, &L, m);
    return 0;
}
int vg_pfad_arc(struct vg_pfad* p, vgf x, vgf y, vgf r, vgf a0, vgf a1, int ccw, const struct vg_matrix* m) {
    return vg_pfad_ellipse(p, x, y, r, r, 0, a0, a1, ccw, m);
}

/* arcTo nach der Canvas-Spezifikation (Berechnung im Benutzerraum) */
int vg_pfad_arcto(struct vg_pfad* p, vgf x1, vgf y1, vgf x2, vgf y2, vgf r, const struct vg_matrix* m) {
    if (r < 0) return -1;
    if (!p->hat) { vg_pfad_move(p, x1, y1, m); return 0; }
    vgf x0 = p->cux, y0 = p->cuy;
    i64 ax = x0 - x1, ay = y0 - y1, bx = x2 - x1, by = y2 - y1;       /* Q16 */
    i64 cross = (ax * by - ay * bx) >> 16;                              /* Q16, ~2*Flaeche */
    vgf la = vg_wurzel((vgf)(((ax * ax + ay * ay) >> 16) > 0x7FFFFFFF ? 0x7FFFFFFF : ((ax * ax + ay * ay) >> 16)));
    vgf lb = vg_wurzel((vgf)(((bx * bx + by * by) >> 16) > 0x7FFFFFFF ? 0x7FFFFFFF : ((bx * bx + by * by) >> 16)));
    if ((x0 == x1 && y0 == y1) || (x1 == x2 && y1 == y2) || r == 0 || cross == 0 || la == 0 || lb == 0) {
        vg_pfad_line(p, x1, y1, m);
        return 0;
    }
    /* Einheitsvektoren von P1 nach P0 und P2 */
    vgf ux = vg_div((vgf)ax, la), uy = vg_div((vgf)ay, la), vx = vg_div((vgf)bx, lb), vy = vg_div((vgf)by, lb);
    vgf cosf_ = (vgf)(((i64)ux * vx + (i64)uy * vy) >> 16);              /* cos des Winkels zwischen den Schenkeln */
    /* halber Winkel: tan(phi/2) = sqrt((1-cos)/(1+cos)) */
    i64 num = VG_EINS - cosf_, den = VG_EINS + cosf_;
    if (den <= 16) { vg_pfad_line(p, x1, y1, m); return 0; }
    vgf tanh_ = vg_wurzel((vgf)((num << 16) / den));
    if (tanh_ <= 0) { vg_pfad_line(p, x1, y1, m); return 0; }
    vgf t = vg_div(r, tanh_);                                            /* Abstand der Beruehrpunkte von P1 */
    vgf t1x = x1 + vg_mul(ux, t), t1y = y1 + vg_mul(uy, t);
    vgf t2x = x1 + vg_mul(vx, t), t2y = y1 + vg_mul(vy, t);
    /* Mittelpunkt: P1 + Winkelhalbierende * r / sin(phi/2) */
    vgf bxn = ux + vx, byn = uy + vy;
    vgf bl = vg_wurzel((vgf)(((i64)bxn * bxn + (i64)byn * byn) >> 16));
    if (bl == 0) { vg_pfad_line(p, x1, y1, m); return 0; }
    bxn = vg_div(bxn, bl); byn = vg_div(byn, bl);
    vgf sinh_ = vg_wurzel((vgf)(((i64)(VG_EINS - cosf_) << 16) / 131072));    /* sin(phi/2) = sqrt((1-cos)/2) */
    if (sinh_ <= 0) { vg_pfad_line(p, x1, y1, m); return 0; }
    vgf dm = vg_div(r, sinh_);
    vgf cx = x1 + vg_mul(bxn, dm), cy = y1 + vg_mul(byn, dm);
    vg_pfad_line(p, t1x, t1y, m);
    /* Bogen von T1 nach T2 um den Mittelpunkt, Drehsinn aus dem Vorzeichen von cross */
    vgf a0 = vg_atan2(t1y - cy, t1x - cx), a1 = vg_atan2(t2y - cy, t2x - cx);
    struct vg_matrix L; L.a = r; L.b = 0; L.c = 0; L.d = r; L.e = cx; L.f = cy;
    vgf sweep = a1 - a0;
    const vgf ZWEIPI = 411775, PI_ = 205887;
    if (cross > 0) { /* P0 -> P1 -> P2 dreht in Bildschirmrichtung (y unten) im Uhrzeigersinn? Der Bogen laeuft entgegengesetzt */
        while (sweep > 0) sweep -= ZWEIPI;
        while (sweep < -PI_ - 10) sweep += ZWEIPI;
        if (sweep > 0) sweep = -sweep;
    } else {
        while (sweep < 0) sweep += ZWEIPI;
        while (sweep > PI_ + 10) sweep -= ZWEIPI;
    }
    bogen_einheit(p, a0, sweep, &L, m);
    return 0;
}

void vg_pfad_rrect(struct vg_pfad* p, vgf x, vgf y, vgf w, vgf h, const vgf* rad, const struct vg_matrix* m) {
    /* Orientierung bei negativer Breite/Hoehe: Ecken spiegeln */
    if (w < 0) { x += w; w = -w; }
    if (h < 0) { y += h; h = -h; }
    vgf r[8]; for (int i = 0; i < 8; i++) r[i] = rad[i] < 0 ? 0 : rad[i];
    /* Radien verkleinern, wenn sie nicht passen */
    i64 sc = VG_EINS;
    i64 top = (i64)r[0] + r[2], bot = (i64)r[6] + r[4], lef = (i64)r[1] + r[7], rig = (i64)r[3] + r[5];
    if (top > w && top > 0) sc = sc < (i64)w * VG_EINS / top ? sc : (i64)w * VG_EINS / top;
    if (bot > w && bot > 0) sc = sc < (i64)w * VG_EINS / bot ? sc : (i64)w * VG_EINS / bot;
    if (lef > h && lef > 0) sc = sc < (i64)h * VG_EINS / lef ? sc : (i64)h * VG_EINS / lef;
    if (rig > h && rig > 0) sc = sc < (i64)h * VG_EINS / rig ? sc : (i64)h * VG_EINS / rig;
    if (sc < VG_EINS) for (int i = 0; i < 8; i++) r[i] = (vgf)(((i64)r[i] * sc) >> 16);
    const vgf PI2 = 102944, PI_ = 205887;
    /* Ecken: tl (r0,r1), tr (r2,r3), br (r4,r5), bl (r6,r7) */
    struct vg_matrix L;
    vg_pfad_move(p, x + r[0], y, m);
    vg_pfad_line(p, x + w - r[2], y, m);
    L.a = r[2]; L.b = 0; L.c = 0; L.d = r[3]; L.e = x + w - r[2]; L.f = y + r[3];
    if (r[2] || r[3]) bogen_einheit(p, -PI2, PI2, &L, m);
    vg_pfad_line(p, x + w, y + h - r[5], m);
    L.a = r[4]; L.d = r[5]; L.e = x + w - r[4]; L.f = y + h - r[5];
    if (r[4] || r[5]) bogen_einheit(p, 0, PI2, &L, m);
    vg_pfad_line(p, x + r[6], y + h, m);
    L.a = r[6]; L.d = r[7]; L.e = x + r[6]; L.f = y + h - r[7];
    if (r[6] || r[7]) bogen_einheit(p, PI2, PI2, &L, m);
    vg_pfad_line(p, x, y + r[1], m);
    L.a = r[0]; L.d = r[1]; L.e = x + r[0]; L.f = y + r[1];
    if (r[0] || r[1]) bogen_einheit(p, PI_, PI2, &L, m);
    vg_pfad_zu(p);
    p->cux = x; p->cuy = y;
}

void vg_pfad_anhaengen(struct vg_pfad* p, const struct vg_pfad* q, const struct vg_matrix* m) {
    /* q-Punkte sind im Raum von q (Benutzerraum); m bildet in den Raum von p ab */
    int ip = 0;
    for (int i = 0; i < q->nop; i++) {
        int o = q->op[i];
        if (o == OP_M) { vg_pfad_move(p, q->pt[ip * 2], q->pt[ip * 2 + 1], m); ip++; }
        else if (o == OP_L) { vg_pfad_line(p, q->pt[ip * 2], q->pt[ip * 2 + 1], m); ip++; }
        else if (o == OP_C) { vg_pfad_kubik(p, q->pt[ip * 2], q->pt[ip * 2 + 1], q->pt[ip * 2 + 2], q->pt[ip * 2 + 3], q->pt[ip * 2 + 4], q->pt[ip * 2 + 5], m); ip += 3; }
        else vg_pfad_zu(p);
    }
}

/* ───────── Kanten und Rasterung ───────── */
#define SUB 16
#define KANTEN_MAX 600000

struct kante { int32_t x0, y0, y1; int64_t sl; int8_t dir; };
struct kanten { struct kante* e; int n, cap; int32_t ymin, ymax; int voll; };

static void kanten_init(struct kanten* K) { memset(K, 0, sizeof *K); K->ymin = 0x7FFFFFFF; K->ymax = -0x7FFFFFFF; }
static void kanten_frei(struct kanten* K) { if (K->e) V_FREE(K->e); K->e = 0; }
static void kante_add(struct kanten* K, int32_t x0, int32_t y0, int32_t x1, int32_t y1) {
    if (y0 == y1) return;
    int8_t dir = 1;
    if (y0 > y1) { int32_t t = x0; x0 = x1; x1 = t; t = y0; y0 = y1; y1 = t; dir = -1; }
    if (K->n >= K->cap) {
        if (K->n >= KANTEN_MAX) { K->voll = 1; return; }
        int nc = K->cap ? K->cap * 2 : 256;
        struct kante* n = (struct kante*)V_ALLOC((unsigned long)nc * sizeof *n);
        if (!n) { K->voll = 1; return; }
        if (K->e) { memcpy(n, K->e, (unsigned long)K->n * sizeof *n); V_FREE(K->e); }
        K->e = n; K->cap = nc;
    }
    struct kante* e = &K->e[K->n++];
    e->x0 = x0; e->y0 = y0; e->y1 = y1; e->dir = dir;
    e->sl = (((i64)(x1 - x0)) << 16) / (y1 - y0);
    if (y0 < K->ymin) K->ymin = y0;
    if (y1 > K->ymax) K->ymax = y1;
}
/* 16.16 -> 24.8 (gerundet) */
static inline int32_t f2r(vgf v) { return (int32_t)(((i64)v + 128) >> 8); }

typedef void (*zeile_fn)(void* u, int y, int x0, int x1, const uint8_t* cov);

/* Kreuzungen nach x sortieren: kleine Mengen durch Einfuegen, grosse durch Heapsort (O(n log n)) */
static void kreuz_sort(u64* a, int n) {
    if (n <= 24) {
        for (int i = 1; i < n; i++) { u64 v = a[i]; int j = i; while (j > 0 && a[j - 1] > v) { a[j] = a[j - 1]; j--; } a[j] = v; }
        return;
    }
    for (int st = n / 2 - 1; st >= 0; st--) {
        int r = st; u64 v = a[r];
        for (;;) { int c = 2 * r + 1; if (c >= n) break; if (c + 1 < n && a[c + 1] > a[c]) c++; if (a[c] <= v) break; a[r] = a[c]; r = c; }
        a[r] = v;
    }
    for (int e = n - 1; e > 0; e--) {
        u64 v = a[e]; a[e] = a[0];
        int r = 0;
        for (;;) { int c = 2 * r + 1; if (c >= e) break; if (c + 1 < e && a[c + 1] > a[c]) c++; if (a[c] <= v) break; a[r] = a[c]; r = c; }
        a[r] = v;
    }
}

/* Fuellt die Kantenliste in eine Flaeche w*h; ruft fn je Pixelzeile mit Abdeckung 0..255. alle=1: auch Zeilen ohne Abdeckung (Abdeckung 0). */
static void rastern(const struct kanten* K, int W, int H, int regel, int alle, zeile_fn fn, void* u) {
    if (W <= 0 || H <= 0) return;
    if (K->n == 0 && !alle) return;
    int ry0 = 0, ry1 = H - 1;
    if (!alle) {
        ry0 = K->ymin >> 8; if (ry0 < 0) ry0 = 0;
        ry1 = (K->ymax - 1) >> 8; if (ry1 > H - 1) ry1 = H - 1;
    }
    if (ry0 > ry1) return;
    int nrows = ry1 - ry0 + 1;
    int* head = (int*)V_ALLOC((unsigned long)nrows * 4);
    int* nxt = (int*)V_ALLOC((unsigned long)(K->n + 1) * 4);
    int* act = (int*)V_ALLOC((unsigned long)(K->n + 1) * 4);
    int32_t* acc = (int32_t*)V_ALLOC((unsigned long)(W + 3) * 4);
    int32_t* dlt = (int32_t*)V_ALLOC((unsigned long)(W + 3) * 4);
    uint8_t* cov = (uint8_t*)V_ALLOC((unsigned long)(W + 3));
    u64* cx = (u64*)V_ALLOC((unsigned long)(K->n + 4) * 8);                  /* Kreuzungen: (x << 2) | (dir + 1) */
    if (!head || !nxt || !act || !acc || !dlt || !cov || !cx) goto ende;
    for (int i = 0; i < nrows; i++) head[i] = -1;
    for (int i = 0; i < K->n; i++) {
        const struct kante* e = &K->e[i];
        int r = e->y0 >> 8; if (r < ry0) r = ry0;
        if (r > ry1 || e->y1 <= ry0 * 256) { nxt[i] = -1; continue; }
        nxt[i] = head[r - ry0]; head[r - ry0] = i;
    }
    memset(acc, 0, (unsigned long)(W + 3) * 4); memset(dlt, 0, (unsigned long)(W + 3) * 4);
    int nact = 0;
    const int32_t XMAX = W * 256;
    for (int y = ry0; y <= ry1; y++) {
        for (int i = head[y - ry0]; i >= 0; i = nxt[i]) act[nact++] = i;
        int lo = W + 1, hi = -1;
        if (nact) {
            for (int s = 0; s < SUB; s++) {
                int32_t ys = y * 256 + 8 + 16 * s;
                int nc = 0;
                for (int k = 0; k < nact; ) {
                    const struct kante* e = &K->e[act[k]];
                    if (ys >= e->y1) { act[k] = act[--nact]; continue; }
                    if (ys >= e->y0) {
                        i64 xx = e->x0 + (((i64)(ys - e->y0) * e->sl) >> 16);
                        if (xx < 0) xx = 0; else if (xx > XMAX) xx = XMAX;
                        cx[nc++] = ((u64)(uint32_t)xx << 2) | (u64)(e->dir + 1);
                    }
                    k++;
                }
                kreuz_sort(cx, nc);
                int wind = 0, cnt = 0; int32_t xa = 0;
                for (int j = 0; j < nc; j++) {
                    int in0, in1; int32_t xj = (int32_t)(cx[j] >> 2); int dj = (int)(cx[j] & 3) - 1;
                    if (regel == VG_EVENODD) { in0 = cnt & 1; cnt++; in1 = cnt & 1; }
                    else { in0 = wind != 0; wind += dj; in1 = wind != 0; }
                    if (!in0 && in1) xa = xj;
                    else if (in0 && !in1) {
                        int32_t xb = xj;
                        if (xb > xa) {
                            int ia = xa >> 8, ib = xb >> 8;
                            if (ia < lo) lo = ia;
                            if (ib > hi) hi = ib;
                            if (ia == ib) acc[ia] += xb - xa;
                            else { acc[ia] += 256 - (xa & 255); acc[ib] += xb & 255; dlt[ia + 1] += 256; dlt[ib] -= 256; }
                        }
                    }
                }
            }
        }
        if (hi >= 0) {
            if (hi > W - 1) hi = W - 1;
            if (lo < 0) lo = 0;
            int run = 0;
            for (int x = lo; x <= hi; x++) {
                run += dlt[x];
                int c = acc[x] + run;
                int a = (c * 255 + 2048) >> 12;
                cov[x] = (uint8_t)(a > 255 ? 255 : a);
            }
            /* Reste der Ueberlauf-Eintraege hinter hi bereinigen */
            for (int x = lo; x <= hi + 1 && x <= W + 1; x++) { acc[x] = 0; dlt[x] = 0; }
            acc[W] = 0; acc[W + 1] = 0; dlt[W] = 0; dlt[W + 1] = 0;
            fn(u, y, lo, hi, cov);
        } else if (alle) {
            memset(cov, 0, (unsigned long)W);
            fn(u, y, 0, W - 1, cov);
        }
    }
ende:
    V_FREE(head); V_FREE(nxt); V_FREE(act); V_FREE(acc); V_FREE(dlt); V_FREE(cov); V_FREE(cx);
}

/* ───────── Flachrechnen (Kurven -> Linienzuege) ───────── */
struct polys {
    vgf* p; int np, cp;           /* Punktpaare */
    int* start; uint8_t* zu; int ns, cs;   /* je Teilpfad: Anfangsindex, geschlossen? */
    int voll;
};
static void polys_init(struct polys* P) { memset(P, 0, sizeof *P); }
static void polys_frei(struct polys* P) { V_FREE(P->p); V_FREE(P->start); V_FREE(P->zu); memset(P, 0, sizeof *P); }
static int polys_pt(struct polys* P, vgf x, vgf y) {
    if (P->np >= 1500000) { P->voll = 1; return 0; }
    if (P->np >= P->cp) {
        int nc = P->cp ? P->cp * 2 : 256;
        vgf* n = (vgf*)V_ALLOC((unsigned long)nc * 8);
        if (!n) { P->voll = 1; return 0; }
        if (P->p) { memcpy(n, P->p, (unsigned long)P->np * 8); V_FREE(P->p); }
        P->p = n; P->cp = nc;
    }
    P->p[P->np * 2] = x; P->p[P->np * 2 + 1] = y; P->np++;
    return 1;
}
static int polys_neu(struct polys* P) {
    if (P->ns >= P->cs) {
        int nc = P->cs ? P->cs * 2 : 16;
        int* ns = (int*)V_ALLOC((unsigned long)nc * 4);
        uint8_t* nz = (uint8_t*)V_ALLOC((unsigned long)nc);
        if (!ns || !nz) { V_FREE(ns); V_FREE(nz); P->voll = 1; return 0; }
        if (P->start) { memcpy(ns, P->start, (unsigned long)P->ns * 4); memcpy(nz, P->zu, (unsigned long)P->ns); V_FREE(P->start); V_FREE(P->zu); }
        P->start = ns; P->zu = nz; P->cs = nc;
    }
    P->start[P->ns] = P->np; P->zu[P->ns] = 0; P->ns++;
    return 1;
}
static int polys_ende(const struct polys* P, int i) { return i + 1 < P->ns ? P->start[i + 1] : P->np; }

/* Pfad (Raum A) mit T nach Raum B abbilden und flachrechnen. mass: Pixel je Einheit von Raum B (16.16) */
static void flachrechnen(const struct vg_pfad* p, const struct vg_matrix* T, vgf mass, struct polys* P) {
    int ip = 0; vgf cx = 0, cy = 0, sx = 0, sy = 0; int offen = 0;
    for (int i = 0; i < p->nop; i++) {
        int o = p->op[i];
        if (o == OP_M) {
            if (!polys_neu(P)) return;
            vgf x, y; if (T) vg_punkt(T, p->pt[ip * 2], p->pt[ip * 2 + 1], &x, &y); else { x = p->pt[ip * 2]; y = p->pt[ip * 2 + 1]; }
            ip++; polys_pt(P, x, y); cx = sx = x; cy = sy = y; offen = 1;
        } else if (o == OP_L) {
            vgf x, y; if (T) vg_punkt(T, p->pt[ip * 2], p->pt[ip * 2 + 1], &x, &y); else { x = p->pt[ip * 2]; y = p->pt[ip * 2 + 1]; }
            ip++;
            if (!offen) { if (!polys_neu(P)) return; polys_pt(P, cx, cy); offen = 1; }
            polys_pt(P, x, y); cx = x; cy = y;
        } else if (o == OP_C) {
            vgf x1, y1, x2, y2, x, y;
            if (T) { vg_punkt(T, p->pt[ip * 2], p->pt[ip * 2 + 1], &x1, &y1); vg_punkt(T, p->pt[ip * 2 + 2], p->pt[ip * 2 + 3], &x2, &y2); vg_punkt(T, p->pt[ip * 2 + 4], p->pt[ip * 2 + 5], &x, &y); }
            else { x1 = p->pt[ip * 2]; y1 = p->pt[ip * 2 + 1]; x2 = p->pt[ip * 2 + 2]; y2 = p->pt[ip * 2 + 3]; x = p->pt[ip * 2 + 4]; y = p->pt[ip * 2 + 5]; }
            ip += 3;
            if (!offen) { if (!polys_neu(P)) return; polys_pt(P, cx, cy); offen = 1; }
            /* Laenge des Kontrollpolygons in Pixeln */
            i64 l = 0;
            { i64 dx = x1 - cx, dy = y1 - cy; l += (i64)isqrt64((u64)(dx * dx + dy * dy)); }
            { i64 dx = x2 - x1, dy = y2 - y1; l += (i64)isqrt64((u64)(dx * dx + dy * dy)); }
            { i64 dx = x - x2, dy = y - y2; l += (i64)isqrt64((u64)(dx * dx + dy * dy)); }
            i64 lpx = (l * mass) >> 32;              /* Pixel */
            int n = (int)isqrt64((u64)lpx) + 2;
            if (n > 120) n = 120;
            for (int k = 1; k < n; k++) {
                i64 t = ((i64)k << 16) / n, u = 65536 - t;
                i64 b0 = (u * u >> 16) * u >> 16, b1 = 3 * ((u * u >> 16) * t >> 16), b2 = 3 * ((t * t >> 16) * u >> 16), b3 = (t * t >> 16) * t >> 16;
                i64 px = (b0 * cx + b1 * x1 + b2 * x2 + b3 * x) >> 16;
                i64 py = (b0 * cy + b1 * y1 + b2 * y2 + b3 * y) >> 16;
                polys_pt(P, (vgf)px, (vgf)py);
            }
            polys_pt(P, x, y); cx = x; cy = y;
        } else {   /* Z */
            if (P->ns) { P->zu[P->ns - 1] = 1; }
            cx = sx; cy = sy; offen = 0;
        }
    }
}

/* Linienzuege als geschlossene Vielecke in die Kantenliste (Abbildung T: Raum der Punkte -> Geraet) */
static void polys_zu_kanten(const struct polys* P, struct kanten* K, const struct vg_matrix* T) {
    for (int s = 0; s < P->ns; s++) {
        int a = P->start[s], b = polys_ende(P, s);
        if (b - a < 2) continue;
        int32_t fx = 0, fy = 0, px = 0, py = 0;
        for (int i = a; i < b; i++) {
            vgf x, y;
            if (T) vg_punkt(T, P->p[i * 2], P->p[i * 2 + 1], &x, &y); else { x = P->p[i * 2]; y = P->p[i * 2 + 1]; }
            int32_t rx = f2r(x), ry = f2r(y);
            if (i == a) { fx = rx; fy = ry; } else kante_add(K, px, py, rx, ry);
            px = rx; py = ry;
        }
        kante_add(K, px, py, fx, fy);
    }
}

/* ───────── Strich ───────── */
#define POLY_MAX 160

struct strichpar { vgf hw; int cap, join; vgf mlimit; vgf mass; const struct vg_matrix* T; };

/* Vieleck (Benutzerraum) mit positiver Umlaufrichtung in die Kantenliste (Geraeteraum) */
static void poly_senden(struct kanten* K, const struct vg_matrix* T, const vgf* q, int n) {
    if (n < 3) return;
    i64 a = 0;
    for (int i = 0; i < n; i++) {
        int j = (i + 1) % n;
        a += ((i64)q[i * 2] * q[j * 2 + 1] - (i64)q[j * 2] * q[i * 2 + 1]) >> 8;
    }
    int rev = a < 0;
    int32_t px = 0, py = 0, fx = 0, fy = 0;
    for (int k = 0; k < n; k++) {
        int i = rev ? n - 1 - k : k;
        vgf x, y; vg_punkt(T, q[i * 2], q[i * 2 + 1], &x, &y);
        int32_t rx = f2r(x), ry = f2r(y);
        if (k == 0) { fx = rx; fy = ry; } else kante_add(K, px, py, rx, ry);
        px = rx; py = ry;
    }
    kante_add(K, px, py, fx, fy);
}
static int bogen_schritte(vgf sweep, const struct strichpar* S) {
    if (sweep < 0) sweep = -sweep;
    vgf rpx = vg_mul(S->hw, S->mass);
    vgf sq = vg_wurzel(rpx);                        /* sqrt(r) in Q16 */
    /* Schritte = Winkel * sqrt(r_px) / 0.894 (Pfeilhoehe <= 0,1 Pixel) */
    i64 n = ((i64)sweep * sq) / 58600 / 65536 + 1;
    if (n < 1) n = 1;
    if (n > 60) n = 60;
    return (int)n;
}
static vgf winkel_norm(vgf a) {
    const vgf ZWEIPI = 411775, PI_ = 205887;
    while (a > PI_) a -= ZWEIPI;
    while (a <= -PI_) a += ZWEIPI;
    return a;
}

static void stroke_poly(struct kanten* K, const struct strichpar* S, const vgf* P, int n, int closed) {
    if (n < 1) return;
    vgf* Q = (vgf*)V_ALLOC((unsigned long)n * 8);
    vgf* U = (vgf*)V_ALLOC((unsigned long)n * 8);
    if (!Q || !U) { V_FREE(Q); V_FREE(U); return; }
    int m = 0;
    for (int i = 0; i < n; i++) {
        if (m && Q[(m - 1) * 2] == P[i * 2] && Q[(m - 1) * 2 + 1] == P[i * 2 + 1]) continue;
        Q[m * 2] = P[i * 2]; Q[m * 2 + 1] = P[i * 2 + 1]; m++;
    }
    if (closed && m > 1 && Q[0] == Q[(m - 1) * 2] && Q[1] == Q[(m - 1) * 2 + 1]) m--;
    if (m == 2 && closed) closed = 0;
    const vgf hw = S->hw;
    vgf q[POLY_MAX * 2];
    if (m == 1) {
        if (S->cap == VG_CAP_ROUND) {
            int st = bogen_schritte(411775, S) * 2; if (st > POLY_MAX - 2) st = POLY_MAX - 2;
            for (int k = 0; k < st; k++) { vgf s, c; vg_sincos((vgf)((i64)411775 * k / st), &s, &c); q[k * 2] = Q[0] + vg_mul(hw, c); q[k * 2 + 1] = Q[1] + vg_mul(hw, s); }
            poly_senden(K, S->T, q, st);
        } else if (S->cap == VG_CAP_SQUARE) {
            q[0] = Q[0] - hw; q[1] = Q[1] - hw; q[2] = Q[0] + hw; q[3] = Q[1] - hw; q[4] = Q[0] + hw; q[5] = Q[1] + hw; q[6] = Q[0] - hw; q[7] = Q[1] + hw;
            poly_senden(K, S->T, q, 4);
        }
        goto ende;
    }
    int sc = closed ? m : m - 1;
    for (int i = 0; i < sc; i++) {
        int j = (i + 1) % m;
        i64 dx = Q[j * 2] - Q[i * 2], dy = Q[j * 2 + 1] - Q[i * 2 + 1];
        i64 len = (i64)isqrt64((u64)(dx * dx + dy * dy));
        if (len < 1) len = 1;
        U[i * 2] = (vgf)((dx << 16) / len); U[i * 2 + 1] = (vgf)((dy << 16) / len);
    }
    for (int i = 0; i < sc; i++) {
        int j = (i + 1) % m;
        vgf ux = U[i * 2], uy = U[i * 2 + 1];
        vgf nx = vg_mul(-uy, hw), ny = vg_mul(ux, hw);
        vgf ax = Q[i * 2], ay = Q[i * 2 + 1], bx = Q[j * 2], by = Q[j * 2 + 1];
        if (!closed && S->cap == VG_CAP_SQUARE) {
            if (i == 0) { ax -= vg_mul(ux, hw); ay -= vg_mul(uy, hw); }
            if (i == sc - 1) { bx += vg_mul(ux, hw); by += vg_mul(uy, hw); }
        }
        q[0] = ax + nx; q[1] = ay + ny; q[2] = bx + nx; q[3] = by + ny; q[4] = bx - nx; q[5] = by - ny; q[6] = ax - nx; q[7] = ay - ny;
        poly_senden(K, S->T, q, 4);
    }
    /* Verbindungen */
    {
        int k0 = closed ? 0 : 1, k1 = closed ? m : m - 1;
        i64 need = 0;
        if (S->join == VG_JOIN_MITER) {
            i64 ml2 = ((i64)S->mlimit * S->mlimit) >> 16;
            if (ml2 < 1) ml2 = 1;
            need = (2LL * 65536 * 65536) / ml2;      /* 1 + dot muss mindestens so gross sein (Q16) */
        }
        for (int k = k0; k < k1; k++) {
            int a = closed ? (k - 1 + sc) % sc : k - 1, b = closed ? k % sc : k;
            vgf uax = U[a * 2], uay = U[a * 2 + 1], ubx = U[b * 2], uby = U[b * 2 + 1];
            vgf cross = (vgf)(((i64)uax * uby - (i64)uay * ubx) >> 16);
            vgf dot = (vgf)(((i64)uax * ubx + (i64)uay * uby) >> 16);
            vgf vx = Q[k * 2], vy = Q[k * 2 + 1];
            if (iabs(cross) < 40 && dot > 0) continue;
            if (iabs(cross) < 40) {    /* Umkehr um 180 Grad */
                if (S->join == VG_JOIN_ROUND) {
                    int st = bogen_schritte(205887, S); if (st > POLY_MAX - 3) st = POLY_MAX - 3;
                    vgf th = vg_atan2(uay, uax);
                    for (int t = 0; t <= st; t++) { vgf s, c; vg_sincos(th - 102944 + (vgf)((i64)205887 * t / st), &s, &c); q[t * 2] = vx + vg_mul(hw, c); q[t * 2 + 1] = vy + vg_mul(hw, s); }
                    poly_senden(K, S->T, q, st + 1);
                }
                continue;
            }
            int sg = cross > 0 ? -1 : 1;
            vgf nax = vg_mul(-uay, hw) * sg, nay = vg_mul(uax, hw) * sg, nbx = vg_mul(-uby, hw) * sg, nby = vg_mul(ubx, hw) * sg;
            q[0] = vx; q[1] = vy; q[2] = vx + nax; q[3] = vy + nay;
            int np;
            if (S->join == VG_JOIN_ROUND) {
                vgf aa = vg_atan2(nay, nax), ab = vg_atan2(nby, nbx);
                vgf sweep = winkel_norm(ab - aa);
                int st = bogen_schritte(sweep, S); if (st > POLY_MAX - 5) st = POLY_MAX - 5;
                np = 2;
                for (int t = 1; t < st; t++) { vgf s, c; vg_sincos(aa + (vgf)((i64)sweep * t / st), &s, &c); q[np * 2] = vx + vg_mul(hw, c); q[np * 2 + 1] = vy + vg_mul(hw, s); np++; }
                q[np * 2] = vx + nbx; q[np * 2 + 1] = vy + nby; np++;
            } else if (S->join == VG_JOIN_MITER && (i64)(65536 + dot) >= need) {
                i64 den = 65536 + (i64)dot;
                vgf tx = (vgf)((((i64)nax + nbx) << 16) / den), ty = (vgf)((((i64)nay + nby) << 16) / den);
                q[4] = vx + tx; q[5] = vy + ty; q[6] = vx + nbx; q[7] = vy + nby; np = 4;
            } else { q[4] = vx + nbx; q[5] = vy + nby; np = 3; }
            poly_senden(K, S->T, q, np);
        }
    }
    /* Enden */
    if (!closed && S->cap == VG_CAP_ROUND) {
        for (int e = 0; e < 2; e++) {
            vgf cx = e ? Q[(m - 1) * 2] : Q[0], cy = e ? Q[(m - 1) * 2 + 1] : Q[1];
            vgf ux = e ? U[(sc - 1) * 2] : U[0], uy = e ? U[(sc - 1) * 2 + 1] : U[1];
            vgf th = vg_atan2(uy, ux);
            if (!e) th += 205887;
            int st = bogen_schritte(205887, S); if (st > POLY_MAX - 3) st = POLY_MAX - 3;
            for (int t = 0; t <= st; t++) { vgf s, c; vg_sincos(th - 102944 + (vgf)((i64)205887 * t / st), &s, &c); q[t * 2] = cx + vg_mul(hw, c); q[t * 2 + 1] = cy + vg_mul(hw, s); }
            poly_senden(K, S->T, q, st + 1);
        }
    }
ende:
    V_FREE(Q); V_FREE(U);
}

/* Strichelung: Linienzuege -> offene Linienzuege der "an"-Stuecke */
static void polys_strichel(const struct polys* in, struct polys* out, const vgf* d, int nd, vgf versatz) {
    i64 summe = 0; for (int i = 0; i < nd; i++) summe += d[i];
    if (summe <= 0) return;
    for (int s = 0; s < in->ns; s++) {
        int a = in->start[s], b = polys_ende(in, s);
        int cnt = b - a; if (cnt < 1) continue;
        /* Phase */
        i64 off = versatz % summe; if (off < 0) off += summe;
        int idx = 0; i64 rest = d[0]; int on = 1;
        while (off > 0) {
            if (off >= rest) { off -= rest; idx = (idx + 1) % nd; rest = d[idx]; on = !on; if (rest == 0 && off == 0) break; }
            else { rest -= off; off = 0; }
        }
        int offen = 0; int zaehler = 0;
        int segs = in->zu[s] ? cnt : cnt - 1;
        for (int i = 0; i < segs && out->np < 1400000; i++) {
            int j = a + (i + 1) % cnt, ii = a + i;
            i64 x0 = in->p[ii * 2], y0 = in->p[ii * 2 + 1], x1 = in->p[j * 2], y1 = in->p[j * 2 + 1];
            i64 dx = x1 - x0, dy = y1 - y0;
            i64 len = (i64)isqrt64((u64)(dx * dx + dy * dy));
            if (len == 0) continue;
            i64 t = 0;
            while (t < len && zaehler < 200000) {
                i64 step = rest < len - t ? rest : len - t;
                if (on) {
                    if (!offen) { polys_neu(out); polys_pt(out, (vgf)(x0 + dx * t / len), (vgf)(y0 + dy * t / len)); offen = 1; }
                    if (step == 0) polys_pt(out, (vgf)(x0 + dx * t / len + (dx > 0 ? 1 : dx < 0 ? -1 : 0)), (vgf)(y0 + dy * t / len + (dy > 0 ? 1 : dy < 0 ? -1 : 0)));
                    else polys_pt(out, (vgf)(x0 + dx * (t + step) / len), (vgf)(y0 + dy * (t + step) / len));
                }
                t += step; rest -= step;
                if (rest <= 0) {
                    idx = (idx + 1) % nd; rest = d[idx];
                    if (on) offen = 0;
                    on = !on; zaehler++;
                    if (rest == 0 && step == 0 && !on) { /* nichts */ }
                }
            }
        }
    }
}

/* ───────── Farbquellen ───────── */
#define LUT_N 1024
#define STOPP_MAX 48
struct vg_quelle {
    int ref, art;                       /* 0 linear, 1 radial, 2 kegel, 3 muster */
    vgf x0, y0, x1, y1, r0, r1, w0;
    int nst; vgf soff[STOPP_MAX]; uint32_t scol[STOPP_MAX];
    int lut_ok; uint32_t* lut;
    uint32_t* px; int w, h; int rep; uint64_t seiten;
    int spread;                         /* 0 pad, 1 reflect, 2 repeat (SVG spreadMethod) */
    struct vg_matrix qm; int hat_qm;    /* Quellraum -> Benutzerraum (SVG gradientTransform/objectBoundingBox, Muster-Transformation) */
};
static uint32_t prem(uint32_t c) {
    uint32_t a = c >> 24;
    if (a == 255) return c;
    if (a == 0) return 0;
    uint32_t r = (((c >> 16) & 255) * a + 127) / 255, g = (((c >> 8) & 255) * a + 127) / 255, b = ((c & 255) * a + 127) / 255;
    return (a << 24) | (r << 16) | (g << 8) | b;
}
static struct vg_quelle* quelle_neu(int art) {
    struct vg_quelle* q = (struct vg_quelle*)v_calloc(sizeof *q);
    if (q) { q->ref = 1; q->art = art; }
    return q;
}
struct vg_quelle* vg_verlauf_linear(vgf x0, vgf y0, vgf x1, vgf y1) { struct vg_quelle* q = quelle_neu(0); if (q) { q->x0 = x0; q->y0 = y0; q->x1 = x1; q->y1 = y1; } return q; }
struct vg_quelle* vg_verlauf_radial(vgf x0, vgf y0, vgf r0, vgf x1, vgf y1, vgf r1) { struct vg_quelle* q = quelle_neu(1); if (q) { q->x0 = x0; q->y0 = y0; q->r0 = r0; q->x1 = x1; q->y1 = y1; q->r1 = r1; } return q; }
struct vg_quelle* vg_verlauf_kegel(vgf w, vgf x, vgf y) { struct vg_quelle* q = quelle_neu(2); if (q) { q->w0 = w; q->x0 = x; q->y0 = y; } return q; }
void vg_quelle_matrix(struct vg_quelle* q, const struct vg_matrix* m) { if (!q) return; if (m) { q->qm = *m; q->hat_qm = 1; } else q->hat_qm = 0; }
void vg_quelle_spread(struct vg_quelle* q, int s) { if (q) q->spread = s; }
void vg_verlauf_stopp(struct vg_quelle* q, vgf off, uint32_t argb) {
    if (q->nst >= STOPP_MAX) return;
    if (off < 0) off = 0; if (off > VG_EINS) off = VG_EINS;
    int i = q->nst++;
    while (i > 0 && q->soff[i - 1] > off) { q->soff[i] = q->soff[i - 1]; q->scol[i] = q->scol[i - 1]; i--; }
    q->soff[i] = off; q->scol[i] = argb; q->lut_ok = 0;
}
struct vg_quelle* vg_muster_neu(const uint32_t* px, int w, int h, int argb, int rep) {
    if (w <= 0 || h <= 0) return 0;
    struct vg_quelle* q = quelle_neu(3);
    if (!q) return 0;
    q->px = (uint32_t*)vg_gross_neu((u64)w * h * 4, &q->seiten);
    if (!q->px) { V_FREE(q); return 0; }
    for (long i = 0; i < (long)w * h; i++) q->px[i] = argb ? px[i] : (px[i] | 0xFF000000u);
    q->w = w; q->h = h; q->rep = rep;
    return q;
}
void vg_quelle_halten(struct vg_quelle* q) { if (q) q->ref++; }
void vg_quelle_frei(struct vg_quelle* q) {
    if (!q || --q->ref > 0) return;
    if (q->lut) V_FREE(q->lut);
    if (q->px) vg_gross_frei(q->px, q->seiten);
    V_FREE(q);
}
static void lut_bauen(struct vg_quelle* q) {
    if (!q->lut) q->lut = (uint32_t*)V_ALLOC(LUT_N * 4);
    if (!q->lut) return;
    for (int i = 0; i < LUT_N; i++) {
        if (q->nst == 0) { q->lut[i] = 0; continue; }
        i64 t = (i64)i * 65536 / (LUT_N - 1);
        uint32_t c;
        if (t <= q->soff[0]) c = q->scol[0];
        else if (t >= q->soff[q->nst - 1]) c = q->scol[q->nst - 1];
        else {
            int k = 1; while (k < q->nst && q->soff[k] < t) k++;
            vgf a = q->soff[k - 1], b = q->soff[k];
            i64 f = b > a ? ((t - a) * 256) / (b - a) : 256;
            uint32_t c0 = q->scol[k - 1], c1 = q->scol[k], o = 0;
            for (int sh = 24; sh >= 0; sh -= 8) {
                int v0 = (c0 >> sh) & 255, v1 = (c1 >> sh) & 255;
                o |= (uint32_t)((v0 * (256 - f) + v1 * f + 128) >> 8) << sh;
            }
            c = o;
        }
        q->lut[i] = prem(c);
    }
    q->lut_ok = 1;
}
static inline uint32_t lut_farbe(const struct vg_quelle* q, i64 t) {
    if (q->spread == 2) { t %= 65536; if (t < 0) t += 65536; }
    else if (q->spread == 1) { t %= 131072; if (t < 0) t += 131072; if (t > 65536) t = 131072 - t; }
    if (t < 0) t = 0; if (t > 65536) t = 65536;
    return q->lut[(t * (LUT_N - 1) + 32768) >> 16];
}

/* ───────── Zustand ───────── */
struct clipmaske { int ref; uint8_t* m; uint64_t seiten; };
struct zustand {
    struct vg_matrix m;
    uint32_t fill_argb, stroke_argb; struct vg_quelle *fill_q, *stroke_q;
    vgf lw; int cap, join; vgf miter; vgf dash[16]; int ndash; vgf dash_off;
    vgf alpha; int op, glatt;
    uint32_t sh_argb; vgf sh_blur, sh_ox, sh_oy; char filt[96];
    struct clipmaske* cm;
    int fpx, fbold, fitalic, fmono, align, base;
};
#define STACK_MAX 128
struct vg_ctx {
    struct vg_flaeche* f;
    struct zustand z;
    struct zustand* stack[STACK_MAX]; int nstack;
    struct vg_pfad* pfad;
    int in_fx;
};

static void cm_halten(struct clipmaske* c) { if (c) c->ref++; }
static void cm_frei(struct clipmaske* c) { if (!c || --c->ref > 0) return; vg_gross_frei(c->m, c->seiten); V_FREE(c); }
static void z_halten(struct zustand* z) { vg_quelle_halten(z->fill_q); vg_quelle_halten(z->stroke_q); cm_halten(z->cm); }
static void z_frei(struct zustand* z) { vg_quelle_frei(z->fill_q); vg_quelle_frei(z->stroke_q); cm_frei(z->cm); z->fill_q = z->stroke_q = 0; z->cm = 0; }
static void z_init(struct zustand* z) {
    memset(z, 0, sizeof *z);
    vg_matrix_eins(&z->m);
    z->fill_argb = z->stroke_argb = 0xFF000000u;
    z->lw = VG_EINS; z->miter = 10 * VG_EINS; z->alpha = VG_EINS; z->glatt = 1;
    z->fpx = 10; z->fbold = 0; z->fitalic = 0; z->fmono = 0; z->align = VG_ALIGN_START; z->base = VG_BASE_ALPHABETIC;
}

struct vg_ctx* vg_ctx_neu(struct vg_flaeche* f) {
    struct vg_ctx* c = (struct vg_ctx*)v_calloc(sizeof *c);
    if (!c) return 0;
    c->f = f; z_init(&c->z);
    c->pfad = vg_pfad_neu();
    if (!c->pfad) { V_FREE(c); return 0; }
    return c;
}
void vg_ctx_frei(struct vg_ctx* c) {
    if (!c) return;
    for (int i = 0; i < c->nstack; i++) { z_frei(c->stack[i]); V_FREE(c->stack[i]); }
    z_frei(&c->z); vg_pfad_frei(c->pfad); V_FREE(c);
}
void vg_ctx_zuruecksetzen(struct vg_ctx* c) {
    for (int i = 0; i < c->nstack; i++) { z_frei(c->stack[i]); V_FREE(c->stack[i]); }
    c->nstack = 0; z_frei(&c->z); z_init(&c->z); vg_pfad_leeren(c->pfad);
}
void vg_ctx_flaeche_neu(struct vg_ctx* c) { vg_ctx_zuruecksetzen(c); }
struct vg_pfad* vg_ctx_pfad(struct vg_ctx* c) { return c->pfad; }
void vg_ctx_pfad_neu(struct vg_ctx* c) { vg_pfad_leeren(c->pfad); }
const struct vg_matrix* vg_ctx_matrix(const struct vg_ctx* c) { return &c->z.m; }
void vg_ctx_matrix_setzen(struct vg_ctx* c, const struct vg_matrix* m) { c->z.m = *m; }
void vg_ctx_transform(struct vg_ctx* c, const struct vg_matrix* m) { vg_matrix_mul(&c->z.m, &c->z.m, m); }
int vg_ctx_save(struct vg_ctx* c) {
    if (c->nstack >= STACK_MAX) return 0;
    struct zustand* z = (struct zustand*)V_ALLOC(sizeof *z);
    if (!z) return 0;
    *z = c->z; z_halten(z);
    c->stack[c->nstack++] = z;
    return 1;
}
void vg_ctx_restore(struct vg_ctx* c) {
    if (!c->nstack) return;
    struct zustand* z = c->stack[--c->nstack];
    z_frei(&c->z);
    c->z = *z;               /* Besitz geht zurueck */
    V_FREE(z);
}
void vg_ctx_fill_farbe(struct vg_ctx* c, uint32_t a) { vg_quelle_frei(c->z.fill_q); c->z.fill_q = 0; c->z.fill_argb = a; }
void vg_ctx_fill_quelle(struct vg_ctx* c, struct vg_quelle* q) { vg_quelle_halten(q); vg_quelle_frei(c->z.fill_q); c->z.fill_q = q; }
void vg_ctx_stroke_farbe(struct vg_ctx* c, uint32_t a) { vg_quelle_frei(c->z.stroke_q); c->z.stroke_q = 0; c->z.stroke_argb = a; }
void vg_ctx_stroke_quelle(struct vg_ctx* c, struct vg_quelle* q) { vg_quelle_halten(q); vg_quelle_frei(c->z.stroke_q); c->z.stroke_q = q; }
void vg_ctx_linie(struct vg_ctx* c, vgf w, int cap, int join, vgf miter) { c->z.lw = w; c->z.cap = cap; c->z.join = join; c->z.miter = miter; }
void vg_ctx_strichel(struct vg_ctx* c, const vgf* l, int n, vgf off) {
    c->z.dash_off = off;
    if (n <= 0) { c->z.ndash = 0; return; }
    if (n > 8) n = 8;
    for (int i = 0; i < n; i++) c->z.dash[i] = l[i];
    if (n & 1) { for (int i = 0; i < n; i++) c->z.dash[n + i] = l[i]; n *= 2; }
    c->z.ndash = n;
}
void vg_ctx_alpha(struct vg_ctx* c, vgf a) { c->z.alpha = a < 0 ? 0 : a > VG_EINS ? VG_EINS : a; }
void vg_ctx_op(struct vg_ctx* c, int op) { if (op >= 0 && op < VG_OP_ANZ) c->z.op = op; }
void vg_ctx_glaetten(struct vg_ctx* c, int an) { c->z.glatt = an; }
void vg_ctx_lese_linie(const struct vg_ctx* c, vgf* w, int* cap, int* join, vgf* miter, vgf* off) { *w = c->z.lw; *cap = c->z.cap; *join = c->z.join; *miter = c->z.miter; *off = c->z.dash_off; }
int vg_ctx_lese_strichel(const struct vg_ctx* c, vgf* l, int max) { int n = c->z.ndash < max ? c->z.ndash : max; for (int i = 0; i < n; i++) l[i] = c->z.dash[i]; return c->z.ndash; }
vgf vg_ctx_lese_alpha(const struct vg_ctx* c) { return c->z.alpha; }
int vg_ctx_lese_op(const struct vg_ctx* c) { return c->z.op; }
uint32_t vg_ctx_lese_farbe(const struct vg_ctx* c, int stroke, int* q) { if (q) *q = (stroke ? c->z.stroke_q : c->z.fill_q) != 0; return stroke ? c->z.stroke_argb : c->z.fill_argb; }

/* ───────── Mischen ───────── */
static inline uint32_t mul255(uint32_t a, uint32_t b) { uint32_t t = a * b + 128; return (t + (t >> 8)) >> 8; }
static inline uint32_t skal(uint32_t px, uint32_t f) {      /* alle Kanaele * f/255 */
    if (f >= 255) return px;
    if (!f) return 0;
    uint32_t ag = ((px >> 8) & 0x00FF00FFu) * f + 0x00800080u, rb = (px & 0x00FF00FFu) * f + 0x00800080u;
    ag = ((ag + ((ag >> 8) & 0x00FF00FFu)) >> 8) & 0x00FF00FFu; rb = ((rb + ((rb >> 8) & 0x00FF00FFu)) >> 8) & 0x00FF00FFu;
    return (ag << 8) | rb;
}
static inline uint32_t addsat(uint32_t a, uint32_t b) {
    uint32_t o = 0;
    for (int sh = 0; sh < 32; sh += 8) { uint32_t v = ((a >> sh) & 255) + ((b >> sh) & 255); if (v > 255) v = 255; o |= v << sh; }
    return o;
}
static inline uint32_t over(uint32_t s, uint32_t d) { return s + skal(d, 255 - (s >> 24)); }

static int sep_blend(int op, int cb, int cs) {         /* B(cb, cs), 0..255 */
    switch (op) {
    case VG_OP_MULTIPLY: return (int)mul255((uint32_t)cb, (uint32_t)cs);
    case VG_OP_SCREEN: return cb + cs - (int)mul255((uint32_t)cb, (uint32_t)cs);
    case VG_OP_OVERLAY: return cb <= 127 ? (int)mul255((uint32_t)cs, (uint32_t)(2 * cb)) : 255 - (int)mul255((uint32_t)(255 - cs), (uint32_t)(255 - (2 * cb - 255)));
    case VG_OP_DARKEN: return cb < cs ? cb : cs;
    case VG_OP_LIGHTEN: return cb > cs ? cb : cs;
    case VG_OP_COLOR_DODGE: if (cb == 0) return 0; if (cs >= 255) return 255; { int v = cb * 255 / (255 - cs); return v > 255 ? 255 : v; }
    case VG_OP_COLOR_BURN: if (cb >= 255) return 255; if (cs == 0) return 0; { int v = (255 - cb) * 255 / cs; return 255 - (v > 255 ? 255 : v); }
    case VG_OP_HARD_LIGHT: return cs <= 127 ? (int)mul255((uint32_t)cb, (uint32_t)(2 * cs)) : 255 - (int)mul255((uint32_t)(255 - cb), (uint32_t)(255 - (2 * cs - 255)));
    case VG_OP_SOFT_LIGHT: {
        /* W3C compositing 1: in Q8 */
        int B = cb, S = cs;
        if (S <= 127) return B - (int)(((i64)(255 - 2 * S) * B * (255 - B)) / (255 * 255));
        int D;
        if (B <= 63) D = (int)((((i64)(16 * B - 12 * 255) * B / 255 + 4 * 255) * B) / 255);
        else D = (int)isqrt64((u64)B * 255);
        return B + (int)(((i64)(2 * S - 255) * (D - B)) / 255);
    }
    case VG_OP_DIFFERENCE: return cb > cs ? cb - cs : cs - cb;
    case VG_OP_EXCLUSION: return cb + cs - 2 * (int)mul255((uint32_t)cb, (uint32_t)cs);
    }
    return cs;
}
/* Porter-Duff und Mischmodi: s, d vormultipliziert */
static uint32_t verknuepfen(int op, uint32_t s, uint32_t d) {
    uint32_t sa = s >> 24, da = d >> 24;
    switch (op) {
    case VG_OP_SOURCE_OVER: return over(s, d);
    case VG_OP_SOURCE_IN: return skal(s, da);
    case VG_OP_SOURCE_OUT: return skal(s, 255 - da);
    case VG_OP_SOURCE_ATOP: return addsat(skal(s, da), skal(d, 255 - sa));
    case VG_OP_DEST_OVER: return over(d, s);
    case VG_OP_DEST_IN: return skal(d, sa);
    case VG_OP_DEST_OUT: return skal(d, 255 - sa);
    case VG_OP_DEST_ATOP: return addsat(skal(d, sa), skal(s, 255 - da));
    case VG_OP_LIGHTER: return addsat(s, d);
    case VG_OP_COPY: return s;
    case VG_OP_XOR: return addsat(skal(s, 255 - da), skal(d, 255 - sa));
    default: break;
    }
    if (!sa) return d;
    if (!da) return s;
    uint32_t o = 0;
    for (int sh = 16; sh >= 0; sh -= 8) {
        int ps = (s >> sh) & 255, pd = (d >> sh) & 255;
        int cs = ps >= (int)sa ? 255 : ps * 255 / (int)sa, cb = pd >= (int)da ? 255 : pd * 255 / (int)da;
        int B = sep_blend(op, cb, cs); if (B < 0) B = 0; if (B > 255) B = 255;
        int v = (int)mul255((uint32_t)ps, 255 - da) + (int)mul255((uint32_t)pd, 255 - sa) + (int)mul255(mul255(sa, da), (uint32_t)B);
        if (v > 255) v = 255;
        o |= (uint32_t)v << sh;
    }
    uint32_t ao = sa + da - mul255(sa, da); if (ao > 255) ao = 255;
    return o | (ao << 24);
}
static int op_wischt(int op) { return op == VG_OP_SOURCE_IN || op == VG_OP_SOURCE_OUT || op == VG_OP_DEST_IN || op == VG_OP_DEST_ATOP || op == VG_OP_COPY; }

/* ───────── Zeichenauftrag ───────── */
struct maske { const uint8_t* m; int w, h; struct vg_matrix inv; };       /* Abdeckung (Text), inv: Geraet -> Maskenpixel */
struct auftrag {
    struct vg_ctx* c; struct vg_flaeche* f;
    int loeschen;
    int op; uint32_t alpha;               /* 0..255 */
    const uint8_t* clip;
    int art;                               /* 0 einfarbig, 1 Verlauf, 2 Bildquelle */
    uint32_t pm;                           /* einfarbig, vormultipliziert (ohne alpha) */
    struct vg_quelle* q; struct vg_matrix inv;      /* Verlauf/Muster: Geraet -> Quellraum */
    /* Bildquelle (drawImage) */
    const uint32_t* tpx; int tw, th, targb; int tx0, ty0, tx1, ty1; int tglatt; int trep;
    const struct maske* mask;
    uint32_t* buf;                         /* Zeilenpuffer */
};

static inline uint32_t texel(const struct auftrag* A, int x, int y) {
    int w = A->tw, h = A->th;
    if (A->trep & 1) { x %= w; if (x < 0) x += w; } else { if (x < A->tx0) x = A->tx0; if (x >= A->tx1) x = A->tx1 - 1; if (x < 0) x = 0; if (x >= w) x = w - 1; }
    if (A->trep & 2) { y %= h; if (y < 0) y += h; } else { if (y < A->ty0) y = A->ty0; if (y >= A->ty1) y = A->ty1 - 1; if (y < 0) y = 0; if (y >= h) y = h - 1; }
    uint32_t p = A->tpx[(long)y * w + x];
    return A->targb ? p : (p | 0xFF000000u);
}
static uint32_t bilin(uint32_t p00, uint32_t p10, uint32_t p01, uint32_t p11, int fx, int fy) {     /* fx, fy 0..256 */
    uint32_t o = 0;
    for (int sh = 24; sh >= 0; sh -= 8) {
        int a = (p00 >> sh) & 255, b = (p10 >> sh) & 255, c = (p01 >> sh) & 255, d = (p11 >> sh) & 255;
        int top = a * (256 - fx) + b * fx, bot = c * (256 - fx) + d * fx;
        o |= (uint32_t)((top * (256 - fy) + bot * fy + 32768) >> 16) << sh;
    }
    return o;
}
/* Farben fuer Pixel x0..x1 der Zeile y (Geraet) */
static void quelle_zeile(const struct auftrag* A, int y, int x0, int x1, uint32_t* out) {
    int n = x1 - x0 + 1;
    if (A->art == 0) { for (int i = 0; i < n; i++) out[i] = A->pm; return; }
    const struct vg_matrix* M = &A->inv;
    i64 xs = ((i64)x0 << 16) + 32768, ys = ((i64)y << 16) + 32768;
    i64 u = ((M->a * xs + M->c * ys) >> 16) + M->e, v = ((M->b * xs + M->d * ys) >> 16) + M->f;   /* Quellraum, Q16 */
    i64 du = M->a, dv = M->b;
    if (A->art == 2) {            /* Bild / Muster-Pixel */
        for (int i = 0; i < n; i++, u += du, v += dv) {
            if (!A->tglatt) {
                int ix = (int)(u >> 16), iy = (int)(v >> 16);
                out[i] = texel(A, ix, iy);
            } else {
                i64 uu = u - 32768, vv = v - 32768;
                int ix = (int)(uu >> 16), iy = (int)(vv >> 16), fx = (int)((uu >> 8) & 255), fy = (int)((vv >> 8) & 255);
                if (fx > 128) fx++; if (fy > 128) fy++;     /* 0..256 */
                out[i] = bilin(texel(A, ix, iy), texel(A, ix + 1, iy), texel(A, ix, iy + 1), texel(A, ix + 1, iy + 1), fx, fy);
            }
        }
        return;
    }
    const struct vg_quelle* q = A->q;
    if (!q->lut_ok) { for (int i = 0; i < n; i++) out[i] = 0; return; }
    if (q->art == 0) {
        i64 dx = q->x1 - q->x0, dy = q->y1 - q->y0;
        i64 len = (i64)isqrt64((u64)(dx * dx + dy * dy));
        if (len < 2) { uint32_t c = lut_farbe(q, 65536); for (int i = 0; i < n; i++) out[i] = c; return; }
        i64 ux = (dx << 16) / len, uy = (dy << 16) / len;
        i64 dot = (((u - q->x0) * ux + (v - q->y0) * uy) >> 16);
        i64 ddot = (du * ux + dv * uy) >> 16;
        for (int i = 0; i < n; i++, dot += ddot) out[i] = lut_farbe(q, (dot << 16) / len);
    } else if (q->art == 1) {
        /* Zwei-Kreise-Verlauf: Rechnung in Q8 */
        i64 cdx = (q->x1 - q->x0) >> 8, cdy = (q->y1 - q->y0) >> 8, r0 = q->r0 >> 8, dr = (q->r1 - q->r0) >> 8;
        i64 a = cdx * cdx + cdy * cdy - dr * dr;          /* Q16 */
        for (int i = 0; i < n; i++, u += du, v += dv) {
            i64 px = (u - q->x0) >> 8, py = (v - q->y0) >> 8;
            i64 b = px * cdx + py * cdy + r0 * dr;
            i64 c = px * px + py * py - r0 * r0;
            i64 s; int ok = 0;
            if (a == 0) {
                if (b != 0) { s = (c << 15) / b; ok = 1; /* s = c / (2b), Q16 */ if (r0 + ((s * dr) >> 16) < 0) ok = 0; } else ok = 0;
            } else {
                __int128 D = (__int128)b * b - (__int128)a * c;
                if (D >= 0) {
                    /* Wurzel aus D (Q32 -> Q16) */
                    unsigned __int128 vv = (unsigned __int128)D, r = 0, bit = (unsigned __int128)1 << 100;
                    while (bit > vv) bit >>= 2;
                    while (bit) { if (vv >= r + bit) { vv -= r + bit; r = (r >> 1) + bit; } else r >>= 1; bit >>= 2; }
                    i64 sq = (i64)r;
                    i64 s1 = ((b + sq) << 16) / a, s2 = ((b - sq) << 16) / a;
                    i64 hi = s1 > s2 ? s1 : s2, lo = s1 > s2 ? s2 : s1;
                    if (r0 + ((hi * dr) >> 16) >= 0) { s = hi; ok = 1; }
                    else if (r0 + ((lo * dr) >> 16) >= 0) { s = lo; ok = 1; }
                }
            }
            out[i] = ok ? lut_farbe(q, s) : 0;
        }
    } else {
        for (int i = 0; i < n; i++, u += du, v += dv) {
            vgf ang = vg_atan2((vgf)((v - q->y0) > 0x7FFFFFFF ? 0x7FFFFFFF : (v - q->y0)), (vgf)((u - q->x0) > 0x7FFFFFFF ? 0x7FFFFFFF : (u - q->x0))) - q->w0;
            i64 t = ((i64)ang * 1591549) / 10000000; t &= 0xFFFF;
            out[i] = lut_farbe(q, t);
        }
    }
}

static void zeile_malen(void* u, int y, int x0, int x1, const uint8_t* cov) {
    struct auftrag* A = (struct auftrag*)u;
    struct vg_flaeche* f = A->f;
    uint32_t* d = f->px + (long)y * f->w;
    const uint8_t* cl = A->clip ? A->clip + (long)y * f->w : 0;
    if (A->loeschen) {
        for (int x = x0; x <= x1; x++) {
            uint32_t c = cov[x]; if (cl) c = mul255(c, cl[x]);
            if (c) d[x] = skal(d[x], 255 - c);
        }
        return;
    }
    int wischt = op_wischt(A->op);
    int einfach = A->art == 0 && A->op == VG_OP_SOURCE_OVER && !A->mask;
    if (einfach) {
        uint32_t sa = A->alpha;
        uint32_t spm = sa == 255 ? A->pm : skal(A->pm, sa);
        if (!spm) return;
        for (int x = x0; x <= x1; x++) {
            uint32_t c = cov[x]; if (!c) continue;
            if (cl) { c = mul255(c, cl[x]); if (!c) continue; }
            uint32_t s = c == 255 ? spm : skal(spm, c);
            d[x] = (s >> 24) == 255 ? s : over(s, d[x]);
        }
        return;
    }
    int n = x1 - x0 + 1;
    quelle_zeile(A, y, x0, x1, A->buf);
    for (int x = x0; x <= x1; x++) {
        uint32_t c = cov[x];
        if (A->mask) {
            const struct maske* M = A->mask;
            i64 xs = ((i64)x << 16) + 32768, ys = ((i64)y << 16) + 32768;
            i64 mu = (((i64)M->inv.a * xs + (i64)M->inv.c * ys) >> 16) + M->inv.e - 32768, mv = (((i64)M->inv.b * xs + (i64)M->inv.d * ys) >> 16) + M->inv.f - 32768;
            int ix = (int)(mu >> 16), iy = (int)(mv >> 16), fx = (int)((mu >> 8) & 255), fy = (int)((mv >> 8) & 255);
            int v[4];
            for (int k = 0; k < 4; k++) {
                int tx = ix + (k & 1), ty = iy + (k >> 1);
                v[k] = (tx < 0 || ty < 0 || tx >= M->w || ty >= M->h) ? 0 : M->m[(long)ty * M->w + tx];
            }
            int top = v[0] * (256 - fx) + v[1] * fx, bot = v[2] * (256 - fx) + v[3] * fx;
            int mv2 = (top * (256 - fy) + bot * fy) >> 16;
            c = mul255(c, (uint32_t)(mv2 > 255 ? 255 : mv2));
        }
        if (!c && !wischt) continue;
        uint32_t s = A->buf[x - x0];
        if (A->alpha < 255) s = skal(s, A->alpha);
        if (c < 255) s = skal(s, c);
        uint32_t r = verknuepfen(A->op, s, d[x]);
        if (cl) { uint32_t k = cl[x]; if (k < 255) r = skal(r, k) + skal(d[x], 255 - k); }
        d[x] = r;
    }
    (void)n;
}

/* Zeichenauftrag fuer die aktuelle Fuell-/Strichquelle bauen. 1 = ok */
static int auftrag_bauen(struct vg_ctx* c, struct auftrag* A, int stroke) {
    memset(A, 0, sizeof *A);
    A->c = c; A->f = c->f; A->op = c->z.op;
    A->alpha = (uint32_t)(((i64)c->z.alpha * 255 + 32768) >> 16);
    A->clip = c->z.cm ? c->z.cm->m : 0;
    struct vg_quelle* q = stroke ? c->z.stroke_q : c->z.fill_q;
    uint32_t argb = stroke ? c->z.stroke_argb : c->z.fill_argb;
    if (!q) { A->art = 0; A->pm = prem(argb); }
    else {
        if (q->art == 3) {
            A->art = 2; A->tpx = q->px; A->tw = q->w; A->th = q->h; A->targb = 1; A->tx0 = 0; A->ty0 = 0; A->tx1 = q->w; A->ty1 = q->h; A->tglatt = c->z.glatt;
            A->trep = (q->rep == VG_REP_BEIDE ? 3 : q->rep == VG_REP_X ? 1 : q->rep == VG_REP_Y ? 2 : 0);
            /* Muster kachelt im Benutzerraum der aktuellen Matrix */
            { struct vg_matrix mm = c->z.m; if (q->hat_qm) vg_matrix_mul(&mm, &c->z.m, &q->qm); if (!vg_matrix_inv(&A->inv, &mm)) return 0; }
        } else {
            if (!q->lut_ok) lut_bauen(q);
            if (!q->lut_ok) return 0;
            A->art = 1; A->q = q;
            { struct vg_matrix mm = c->z.m; if (q->hat_qm) vg_matrix_mul(&mm, &c->z.m, &q->qm); if (!vg_matrix_inv(&A->inv, &mm)) return 0; }
        }
    }
    return 1;
}
static void auftrag_fuehren(struct auftrag* A, struct kanten* K, int regel) {
    if (K->n == 0 && !(op_wischt(A->op) && !A->loeschen)) return;
    int alle = !A->loeschen && op_wischt(A->op);
    A->buf = (uint32_t*)V_ALLOC((unsigned long)(A->f->w + 2) * 4);
    if (!A->buf) return;
    rastern(K, A->f->w, A->f->h, regel, alle, zeile_malen, A);
    V_FREE(A->buf);
}

/* ───────── Schatten (shadowBlur/-Color/-Offset) und filter ─────────
 * Jeder Zeichenbefehl (fuellen, Strich, Bild, Text) wird bei aktivem Schatten/Filter zuerst in eine transparente Zwischenflaeche gezeichnet (ohne Clip,
 * Deckkraft 1, source-over). Deren belegter Ausschnitt (plus Rand fuer Weichzeichner) wird gefiltert, dann als Schatten (Alpha in Schattenfarbe, Weichzeichner
 * sigma = shadowBlur/2, Versatz in Geraetepixeln) und danach selbst mit Clip, globalAlpha und globalCompositeOperation auf die Zeichenflaeche gesetzt.
 * Filterfunktionen: blur, brightness, contrast, grayscale, sepia, saturate, hue-rotate, invert, opacity, drop-shadow (nur sRGB, wie CSS). url() wird nicht unterstuetzt. */
#include "svgfx.h"
enum { FK_BLUR, FK_MATRIX, FK_SCHATTEN };
struct fop { int art; vgf m[20]; vgf r, ox, oy; uint32_t col; };
#define FOP_MAX 8
static inline vgf mq(vgf a, vgf b) { return (vgf)(((i64)a * b) >> 16); }
static int fz_zahl(const char** pp, vgf* out) {
    const char* p = *pp; int neg = 0; if (*p == '-') { neg = 1; p++; } else if (*p == '+') p++;
    if (!((*p >= '0' && *p <= '9') || *p == '.')) return 0;
    i64 ip = 0, fr = 0, sc = 1;
    while (*p >= '0' && *p <= '9') { if (ip < 30000) ip = ip * 10 + (*p - '0'); p++; }
    if (*p == '.') { p++; while (*p >= '0' && *p <= '9') { if (sc < 1000000) { fr = fr * 10 + (*p - '0'); sc *= 10; } p++; } }
    i64 v = (ip << 16) + (fr << 16) / sc; *out = (vgf)(neg ? -v : v); *pp = p; return 1;
}
static int fz_gleich(const char* p, const char* w) { while (*w) { char c = *p; if (c >= 'A' && c <= 'Z') c = (char)(c + 32); if (c != *w) return 0; p++; w++; } return 1; }
static const char* fz_ws(const char* p) { while (*p == ' ' || *p == '\t' || *p == '\n' || *p == ',') p++; return p; }
/* Zahl mit optionaler Einheit: kind 0 = Faktor (Zahl oder %), 1 = Laenge (px), 2 = Winkel (-> Bogenmass) */
static int fz_wert(const char** pp, int kind, vgf* out) {
    const char* p = fz_ws(*pp); vgf v; if (!fz_zahl(&p, &v)) return 0;
    if (kind == 0) { if (*p == '%') { p++; v = (vgf)((i64)v / 100); } }
    else if (kind == 1) { if (fz_gleich(p, "px")) p += 2; else if (v != 0) return 0; }
    else {
        if (fz_gleich(p, "deg")) { p += 3; v = (vgf)(((i64)v * 1144) >> 16); }
        else if (fz_gleich(p, "grad")) { p += 4; v = (vgf)(((i64)v * 1029) >> 16); }
        else if (fz_gleich(p, "rad")) p += 3;
        else if (fz_gleich(p, "turn")) { p += 4; v = (vgf)(((i64)v * 411775) >> 16); }
        else if (v != 0) return 0;
    }
    *out = v; *pp = p; return 1;
}
static void fm_eins(vgf* m) { memset(m, 0, 20 * sizeof(vgf)); m[0] = m[6] = m[12] = m[18] = VG_EINS; }
/* gueltig: Anzahl Operationen (0 = none), -1 = ungueltig */
static int filter_lesen(const char* s, struct fop* ops) {
    int n = 0; s = fz_ws(s);
    if (fz_gleich(s, "none") && !s[4]) return 0;
    while (*s) {
        if (n >= FOP_MAX) return -1;
        struct fop* o = &ops[n]; memset(o, 0, sizeof *o);
        const char* a = s; while (*s && *s != '(') s++;
        if (*s != '(') return -1;
        int nl = (int)(s - a); s++;
        s = fz_ws(s);
        vgf v = VG_EINS;
        if (nl == 4 && fz_gleich(a, "blur")) {
            v = 0; if (*s != ')') { if (!fz_wert(&s, 1, &v) || v < 0) return -1; }
            o->art = FK_BLUR; o->r = v;
        } else if (nl == 11 && fz_gleich(a, "drop-shadow")) {
            vgf l[3] = { 0, 0, 0 }; int nlz = 0; uint32_t col = 0xFF000000u; int hat = 0;
            for (int g = 0; g < 4 && *s && *s != ')'; g++) {
                const char* t = s;
                if ((*t >= '0' && *t <= '9') || *t == '.' || *t == '-' || *t == '+') { if (nlz >= 3 || !fz_wert(&s, 1, &l[nlz])) return -1; nlz++; }
                else {
                    char b[64]; int bl = 0, dep = 0;
                    while (*t && (dep > 0 || (*t != ' ' && *t != ')')) && bl < 62) { if (*t == '(') dep++; if (*t == ')') dep--; b[bl++] = *t++; }
                    b[bl] = 0; if (hat || !vg_farbe_lesen(b, &col)) return -1; hat = 1; s = t;
                }
                s = fz_ws(s);
            }
            if (nlz < 2 || (nlz == 3 && l[2] < 0)) return -1;
            o->art = FK_SCHATTEN; o->ox = l[0]; o->oy = l[1]; o->r = l[2]; o->col = col;
        } else {
            int hue = nl == 10 && fz_gleich(a, "hue-rotate");
            if (hue) { v = 0; if (*s != ')' && !fz_wert(&s, 2, &v)) return -1; }
            else { if (*s != ')') { if (!fz_wert(&s, 0, &v) || v < 0) return -1; } }
            vgf* m = o->m; fm_eins(m); o->art = FK_MATRIX;
            vgf u = v > VG_EINS ? VG_EINS : v, w = VG_EINS - u;   /* u: Anteil 0..1 */
            if (nl == 10 && fz_gleich(a, "brightness")) { m[0] = m[6] = m[12] = v; }
            else if (nl == 8 && fz_gleich(a, "contrast")) { m[0] = m[6] = m[12] = v; vgf ic = (VG_EINS - v) / 2; m[4] = m[9] = m[14] = ic; }
            else if (nl == 9 && fz_gleich(a, "grayscale")) {
                static const vgf g[3] = { 13933, 46871, 4732 };
                for (int r = 0; r < 3; r++) for (int c = 0; c < 3; c++) m[r * 5 + c] = mq(g[c], u) + (r == c ? w : 0);
            } else if (nl == 5 && fz_gleich(a, "sepia")) {
                static const vgf se[9] = { 25756, 50397, 12386, 22872, 44958, 11010, 17826, 34996, 8585 };
                for (int r = 0; r < 3; r++) for (int c = 0; c < 3; c++) m[r * 5 + c] = mq(se[r * 3 + c], u) + (r == c ? w : 0);
            } else if (nl == 8 && fz_gleich(a, "saturate")) {
                static const vgf lu[3] = { 13959, 46858, 4719 };
                for (int r = 0; r < 3; r++) for (int c = 0; c < 3; c++) m[r * 5 + c] = mq(lu[c], VG_EINS - v) + (r == c ? v : 0);
            } else if (hue) {
                vgf sn, cs; vg_sincos(v, &sn, &cs);
                static const vgf A[9] = { 13959, 46858, 4719, 13959, 46858, 4719, 13959, 46858, 4719 };
                static const vgf C[9] = { 51577, -46858, -4719, -13959, 18678, -4719, -13959, -46858, 60817 };
                static const vgf S[9] = { -13959, -46858, 60817, 9372, 9175, -18547, -51577, 46858, 4719 };
                for (int r = 0; r < 3; r++) for (int c = 0; c < 3; c++) m[r * 5 + c] = A[r * 3 + c] + mq(C[r * 3 + c], cs) + mq(S[r * 3 + c], sn);
            } else if (nl == 6 && fz_gleich(a, "invert")) { m[0] = m[6] = m[12] = VG_EINS - 2 * u; m[4] = m[9] = m[14] = u; }
            else if (nl == 7 && fz_gleich(a, "opacity")) { m[18] = u; }
            else return -1;
        }
        s = fz_ws(s); if (*s != ')') return -1; s++; s = fz_ws(s); n++;
    }
    return n;
}
static uint32_t schatten_farbe(uint32_t col, uint32_t a) {       /* col: gerade ARGB, a: Abdeckung 0..255 -> vormultipliziert */
    uint32_t A = mul255(a, col >> 24);
    return (A << 24) | (mul255((col >> 16) & 255, A) << 16) | (mul255((col >> 8) & 255, A) << 8) | mul255(col & 255, A);
}
static struct fx* schatten_bauen(const struct fx* q, uint32_t col, vgf blur, int ox, int oy) {
    struct fx* s = fx_neu(q->w, q->h); if (!s) return 0;
    for (long i = 0; i < (long)q->w * q->h; i++) { uint32_t a = q->p[i] >> 24; s->p[i] = a ? schatten_farbe(col, a) : 0; }
    if (blur > 0) fx_weich(s, blur, blur);
    if (ox || oy) { struct fx* v = fx_versatz(s, ox, oy); fx_frei(s); return v; }
    return s;
}
static int rund(vgf v) { return (int)((v + 32768) >> 16); }
/* Filterkette auf den Ausschnitt anwenden (ersetzt *pf) */
static void filter_anwenden(struct fx** pf, const struct fop* ops, int n) {
    for (int i = 0; i < n; i++) {
        const struct fop* o = &ops[i]; struct fx* f = *pf;
        if (o->art == FK_BLUR) { if (o->r > 0) fx_weich(f, o->r, o->r); }
        else if (o->art == FK_MATRIX) fx_farbmatrix(f, o->m);
        else {
            struct fx* s = schatten_bauen(f, o->col, o->r / 2, rund(o->ox), rund(o->oy)); if (!s) continue;
            struct fx* r = fx_komposit(f, s, FXC_OVER, 0, 0, 0, 0); fx_frei(s);
            if (r) { fx_frei(f); *pf = r; }
        }
    }
}
struct fxs { struct vg_flaeche* alt_f; struct clipmaske* alt_cm; vgf alt_alpha; int alt_op; struct fx* t; struct vg_flaeche fl; };
static int fx_noetig(const struct vg_ctx* c) {
    if (c->in_fx) return 0;
    if (c->z.filt[0]) return 1;
    return (c->z.sh_argb >> 24) && (c->z.sh_blur > 0 || c->z.sh_ox || c->z.sh_oy);
}
static int fx_beginn(struct vg_ctx* c, struct fxs* s) {
    if (!c->f || !c->f->px || !fx_noetig(c)) return 0;
    s->t = fx_neu(c->f->w, c->f->h); if (!s->t) return 0;
    s->fl.w = c->f->w; s->fl.h = c->f->h; s->fl.px = s->t->p; s->fl.seiten = s->t->seiten;
    s->alt_f = c->f; s->alt_cm = c->z.cm; s->alt_alpha = c->z.alpha; s->alt_op = c->z.op;
    c->f = &s->fl; c->z.cm = 0; c->z.alpha = VG_EINS; c->z.op = VG_OP_SOURCE_OVER; c->in_fx = 1;
    return 1;
}
static void fx_auf_flaeche(struct vg_ctx* c, const struct fx* q, int px, int py, int kopfop) {
    struct vg_flaeche* f = c->f; const uint8_t* cl = c->z.cm ? c->z.cm->m : 0;
    uint32_t al = (uint32_t)(((i64)c->z.alpha * 255 + 32768) >> 16); int op = c->z.op; int wischt = op_wischt(op); (void)kopfop;
    for (int y = 0; y < q->h; y++) {
        int fy = y + py; if (fy < 0 || fy >= f->h) continue;
        for (int x = 0; x < q->w; x++) {
            int fx = x + px; if (fx < 0 || fx >= f->w) continue;
            uint32_t s = q->p[(long)y * q->w + x]; if (!s && !wischt) continue;
            if (al < 255) s = skal(s, al);
            uint32_t* d = &f->px[(long)fy * f->w + fx];
            uint32_t r = verknuepfen(op, s, *d);
            if (cl) { uint32_t k = cl[(long)fy * f->w + fx]; if (k < 255) r = skal(r, k) + skal(*d, 255 - k); }
            *d = r;
        }
    }
}
static void fx_ende(struct vg_ctx* c, struct fxs* s) {
    c->f = s->alt_f; c->z.cm = s->alt_cm; c->z.alpha = s->alt_alpha; c->z.op = s->alt_op; c->in_fx = 0;
    struct fx* t = s->t; int W = t->w, H = t->h;
    int x0 = W, y0 = H, x1 = -1, y1 = -1;
    for (int y = 0; y < H; y++) {
        const uint32_t* r = t->p + (long)y * W; int a = -1, b = -1;
        for (int x = 0; x < W; x++) if (r[x]) { if (a < 0) a = x; b = x; }
        if (a >= 0) { if (a < x0) x0 = a; if (b > x1) x1 = b; if (y < y0) y0 = y; y1 = y; }
    }
    if (x1 < 0) { fx_frei(t); return; }
    struct fop ops[FOP_MAX]; int nop = filter_lesen(c->z.filt, ops); if (nop < 0) nop = 0;
    int shadow = (c->z.sh_argb >> 24) && (c->z.sh_blur > 0 || c->z.sh_ox || c->z.sh_oy);
    /* Rand fuer Weichzeichner und Versatz */
    long pad = 0;
    for (int i = 0; i < nop; i++) {
        if (ops[i].art == FK_BLUR) pad += 3 * rund(ops[i].r) + 2;
        else if (ops[i].art == FK_SCHATTEN) { int ox = rund(ops[i].ox), oy = rund(ops[i].oy); pad += 3 * rund(ops[i].r / 2) + 2 + (ox < 0 ? -ox : ox) + (oy < 0 ? -oy : oy); }
    }
    if (shadow) { int ox = rund(c->z.sh_ox), oy = rund(c->z.sh_oy); pad += 3 * rund(c->z.sh_blur / 2) + 2 + (ox < 0 ? -ox : ox) + (oy < 0 ? -oy : oy); }
    if (pad > 4000) pad = 4000;
    x0 -= (int)pad; y0 -= (int)pad; x1 += (int)pad; y1 += (int)pad;
    if (x0 < 0) x0 = 0; if (y0 < 0) y0 = 0; if (x1 >= W) x1 = W - 1; if (y1 >= H) y1 = H - 1;
    struct fx* cr = fx_neu(x1 - x0 + 1, y1 - y0 + 1);
    if (!cr) { fx_frei(t); return; }
    for (int y = y0; y <= y1; y++) memcpy(cr->p + (long)(y - y0) * cr->w, t->p + (long)y * W + x0, (size_t)cr->w * 4);
    fx_frei(t);
    filter_anwenden(&cr, ops, nop);
    if (shadow) {
        struct fx* sh = schatten_bauen(cr, c->z.sh_argb, c->z.sh_blur / 2, rund(c->z.sh_ox), rund(c->z.sh_oy));
        if (sh) { fx_auf_flaeche(c, sh, x0, y0, 0); fx_frei(sh); }
    }
    fx_auf_flaeche(c, cr, x0, y0, 0);
    fx_frei(cr);
}
void vg_ctx_schatten(struct vg_ctx* c, uint32_t argb, vgf blur, vgf ox, vgf oy) { c->z.sh_argb = argb; c->z.sh_blur = blur < 0 ? 0 : blur; c->z.sh_ox = ox; c->z.sh_oy = oy; }
void vg_ctx_lese_schatten(const struct vg_ctx* c, uint32_t* argb, vgf* blur, vgf* ox, vgf* oy) { *argb = c->z.sh_argb; *blur = c->z.sh_blur; *ox = c->z.sh_ox; *oy = c->z.sh_oy; }
int vg_ctx_filter(struct vg_ctx* c, const char* s) {
    struct fop ops[FOP_MAX]; int n = filter_lesen(s, ops);
    if (n < 0) return 0;
    if (n == 0) { c->z.filt[0] = 0; return 1; }
    size_t l = strlen(s); if (l >= sizeof c->z.filt) return 0;
    memcpy(c->z.filt, s, l + 1); return 1;
}

/* ───────── Zeichnen ───────── */
static const struct vg_matrix* mat_oder_eins(const struct vg_ctx* c, int user) { return user ? &c->z.m : 0; }

static void fuellen_roh(struct vg_ctx* c, const struct vg_pfad* p, int user, int regel) {
    if (!c->f || !c->f->px || p->nop == 0) return;
    struct auftrag A; if (!auftrag_bauen(c, &A, 0)) return;
    struct polys P; polys_init(&P);
    flachrechnen(p, mat_oder_eins(c, user), VG_EINS, &P);
    struct kanten K; kanten_init(&K);
    polys_zu_kanten(&P, &K, 0);
    auftrag_fuehren(&A, &K, regel);
    kanten_frei(&K); polys_frei(&P);
}

static void strich_roh(struct vg_ctx* c, const struct vg_pfad* p, int user) {
    if (!c->f || !c->f->px || p->nop == 0) return;
    if (c->z.lw <= 0) return;
    struct auftrag A; if (!auftrag_bauen(c, &A, 1)) return;
    struct vg_matrix pre, *prep = 0;
    if (!user) { if (!vg_matrix_inv(&pre, &c->z.m)) return; prep = &pre; }
    vgf mass = matrix_massstab(&c->z.m);
    if (mass <= 0) return;
    struct polys P; polys_init(&P);
    flachrechnen(p, prep, mass, &P);
    struct polys D; polys_init(&D);
    struct polys* use = &P;
    if (c->z.ndash) {
        polys_strichel(&P, &D, c->z.dash, c->z.ndash, c->z.dash_off);
        use = &D;
    }
    struct kanten K; kanten_init(&K);
    struct strichpar S; S.hw = c->z.lw / 2; S.cap = c->z.cap; S.join = c->z.join; S.mlimit = c->z.miter; S.mass = mass; S.T = &c->z.m;
    for (int s = 0; s < use->ns; s++) {
        int a = use->start[s], b = polys_ende(use, s);
        stroke_poly(&K, &S, use->p + a * 2, b - a, use->zu[s]);
    }
    auftrag_fuehren(&A, &K, VG_NONZERO);
    kanten_frei(&K); polys_frei(&P); polys_frei(&D);
}

struct clipauftrag { uint8_t* neu; const uint8_t* alt; int w; };
static void zeile_clip2(void* u, int y, int x0, int x1, const uint8_t* cov) {
    struct clipauftrag* C = (struct clipauftrag*)u;
    uint8_t* d = C->neu + (long)y * C->w;
    const uint8_t* o = C->alt ? C->alt + (long)y * C->w : 0;
    for (int x = x0; x <= x1; x++) d[x] = o ? (uint8_t)mul255(cov[x], o[x]) : cov[x];
}
void vg_ctx_clip(struct vg_ctx* c, const struct vg_pfad* p, int user, int regel) {
    if (!c->f || !c->f->px) return;
    struct clipmaske* cm = (struct clipmaske*)v_calloc(sizeof *cm);
    if (!cm) return;
    cm->m = (uint8_t*)vg_gross_neu((u64)c->f->w * c->f->h, &cm->seiten);
    if (!cm->m) { V_FREE(cm); return; }
    cm->ref = 1;
    struct polys P; polys_init(&P);
    flachrechnen(p, mat_oder_eins(c, user), VG_EINS, &P);
    struct kanten K; kanten_init(&K);
    polys_zu_kanten(&P, &K, 0);
    struct clipauftrag C; C.neu = cm->m; C.alt = c->z.cm ? c->z.cm->m : 0; C.w = c->f->w;
    rastern(&K, c->f->w, c->f->h, regel, 0, zeile_clip2, &C);
    kanten_frei(&K); polys_frei(&P);
    cm_frei(c->z.cm);
    c->z.cm = cm;
}

static void rect_pfad(struct vg_pfad* p, vgf x, vgf y, vgf w, vgf h, const struct vg_matrix* m) {
    vg_pfad_move(p, x, y, m); vg_pfad_line(p, x + w, y, m); vg_pfad_line(p, x + w, y + h, m); vg_pfad_line(p, x, y + h, m); vg_pfad_zu(p);
}
void vg_ctx_rect_fuellen(struct vg_ctx* c, vgf x, vgf y, vgf w, vgf h) {
    if (w == 0 || h == 0) return;
    struct vg_pfad* p = vg_pfad_neu(); if (!p) return;
    rect_pfad(p, x, y, w, h, 0);
    vg_ctx_fuellen(c, p, 1, VG_NONZERO);
    vg_pfad_frei(p);
}
void vg_ctx_rect_strich(struct vg_ctx* c, vgf x, vgf y, vgf w, vgf h) {
    if (w == 0 && h == 0) return;
    struct vg_pfad* p = vg_pfad_neu(); if (!p) return;
    rect_pfad(p, x, y, w, h, 0);
    vg_ctx_strich(c, p, 1);
    vg_pfad_frei(p);
}
void vg_ctx_rect_loeschen(struct vg_ctx* c, vgf x, vgf y, vgf w, vgf h) {
    if (!c->f || !c->f->px || w == 0 || h == 0) return;
    struct vg_pfad* p = vg_pfad_neu(); if (!p) return;
    rect_pfad(p, x, y, w, h, 0);
    struct auftrag A; memset(&A, 0, sizeof A);
    A.c = c; A.f = c->f; A.loeschen = 1; A.clip = c->z.cm ? c->z.cm->m : 0;
    struct polys P; polys_init(&P);
    flachrechnen(p, &c->z.m, VG_EINS, &P);
    struct kanten K; kanten_init(&K);
    polys_zu_kanten(&P, &K, 0);
    rastern(&K, c->f->w, c->f->h, VG_NONZERO, 0, zeile_malen, &A);
    kanten_frei(&K); polys_frei(&P); vg_pfad_frei(p);
}

static void bild_roh(struct vg_ctx* c, const uint32_t* px, int w, int h, int argb,
                 vgf sx, vgf sy, vgf sw, vgf sh, vgf dx, vgf dy, vgf dw, vgf dh) {
    if (!c->f || !c->f->px || w <= 0 || h <= 0 || sw == 0 || sh == 0 || dw == 0 || dh == 0) return;
    /* Quellausschnitt normalisieren (negative Breiten) */
    if (sw < 0) { sx += sw; sw = -sw; } if (sh < 0) { sy += sh; sh = -sh; }
    if (dw < 0) { dx += dw; dw = -dw; } if (dh < 0) { dy += dh; dh = -dh; }
    struct auftrag A; memset(&A, 0, sizeof A);
    A.c = c; A.f = c->f; A.op = c->z.op; A.alpha = (uint32_t)(((i64)c->z.alpha * 255 + 32768) >> 16);
    A.clip = c->z.cm ? c->z.cm->m : 0;
    A.art = 2; A.tpx = px; A.tw = w; A.th = h; A.targb = argb; A.tglatt = c->z.glatt; A.trep = 0;
    A.tx0 = (int)(sx >> 16); A.ty0 = (int)(sy >> 16); A.tx1 = (int)((sx + sw + 65535) >> 16); A.ty1 = (int)((sy + sh + 65535) >> 16);
    if (A.tx0 < 0) A.tx0 = 0; if (A.ty0 < 0) A.ty0 = 0; if (A.tx1 > w) A.tx1 = w; if (A.ty1 > h) A.ty1 = h;
    if (A.tx1 <= A.tx0 || A.ty1 <= A.ty0) return;
    /* Geraet -> Quellpixel: Q = S + (X - D) * s/d ; X = CTM^-1 * Geraet */
    struct vg_matrix inv, map;
    if (!vg_matrix_inv(&inv, &c->z.m)) return;
    map.a = vg_div(sw, dw); map.d = vg_div(sh, dh); map.b = map.c = 0;
    map.e = sx - vg_mul(dx, map.a); map.f = sy - vg_mul(dy, map.d);
    vg_matrix_mul(&A.inv, &map, &inv);
    struct vg_pfad* p = vg_pfad_neu(); if (!p) return;
    rect_pfad(p, dx, dy, dw, dh, &c->z.m);
    struct polys P; polys_init(&P);
    flachrechnen(p, 0, VG_EINS, &P);
    struct kanten K; kanten_init(&K);
    polys_zu_kanten(&P, &K, 0);
    auftrag_fuehren(&A, &K, VG_NONZERO);
    kanten_frei(&K); polys_frei(&P); vg_pfad_frei(p);
}

int vg_pfad_enthaelt(const struct vg_pfad* p, const struct vg_matrix* T, vgf x, vgf y, int regel) {
    struct polys P; polys_init(&P);
    flachrechnen(p, T, VG_EINS, &P);
    int wind = 0, cnt = 0;
    for (int s = 0; s < P.ns; s++) {
        int a = P.start[s], b = polys_ende(&P, s);
        for (int i = a; i < b; i++) {
            int j = (i + 1 < b) ? i + 1 : a;
            i64 x0 = P.p[i * 2], y0 = P.p[i * 2 + 1], x1 = P.p[j * 2], y1 = P.p[j * 2 + 1];
            if ((y0 <= y) == (y1 <= y)) continue;
            /* Kreuzung rechts vom Punkt? */
            i64 xs = x0 + (x1 - x0) * ((i64)y - y0) / (y1 - y0);
            if (xs > x) { if (y1 > y0) wind++; else wind--; cnt++; }
        }
    }
    polys_frei(&P);
    return regel == VG_EVENODD ? (cnt & 1) : (wind != 0);
}
int vg_ctx_punkt_im_pfad(struct vg_ctx* c, const struct vg_pfad* p, int user, vgf x, vgf y, int regel) {
    return vg_pfad_enthaelt(p, user ? &c->z.m : 0, x, y, regel);
}

/* ───────── SVG-Pfaddaten ───────── */
static const char* zahl_lesen(const char* s, vgf* out, int* ok) {
    while (*s == ' ' || *s == ',' || *s == '\t' || *s == '\n' || *s == '\r') s++;
    const char* st = s;
    int neg = 0; i64 ip = 0; i64 frac = 0; int fd = 0; int any = 0;
    if (*s == '-') { neg = 1; s++; } else if (*s == '+') s++;
    while (*s >= '0' && *s <= '9') { ip = ip * 10 + (*s - '0'); if (ip > 100000000) ip = 100000000; s++; any = 1; }
    i64 fnum = 0, fden = 1;
    if (*s == '.') { s++; while (*s >= '0' && *s <= '9') { if (fden < 100000000) { fnum = fnum * 10 + (*s - '0'); fden *= 10; } s++; any = 1; } }
    (void)frac; (void)fd;
    if (!any) { *ok = 0; return st; }
    i64 v = (ip << 16) + (fnum << 16) / fden;
    if ((*s == 'e' || *s == 'E') && (s[1] == '-' || s[1] == '+' || (s[1] >= '0' && s[1] <= '9'))) {
        const char* t = s + 1; int en = 0; if (*t == '-') { en = 1; t++; } else if (*t == '+') t++;
        int e = 0; while (*t >= '0' && *t <= '9') { e = e * 10 + (*t - '0'); if (e > 30) e = 30; t++; }
        for (int i = 0; i < e; i++) { if (en) v /= 10; else { v *= 10; if (v > ((i64)1 << 40)) v = (i64)1 << 40; } }
        s = t;
    }
    if (v > 0x7FFFFFFF) v = 0x7FFFFFFF;
    *out = (vgf)(neg ? -v : v);
    *ok = 1;
    return s;
}
static const char* flag_lesen(const char* s, int* out, int* ok) {
    while (*s == ' ' || *s == ',' || *s == '\t' || *s == '\n' || *s == '\r') s++;
    if (*s == '0' || *s == '1') { *out = *s - '0'; *ok = 1; return s + 1; }
    *ok = 0; return s;
}
/* SVG-Bogen (Endpunkt-Form) */
static void svg_bogen(struct vg_pfad* p, vgf x1, vgf y1, vgf rx, vgf ry, vgf phi_deg, int fa, int fs, vgf x2, vgf y2, const struct vg_matrix* m) {
    if (rx < 0) rx = -rx;
    if (ry < 0) ry = -ry;
    if ((x1 == x2 && y1 == y2)) return;
    if (rx == 0 || ry == 0) { vg_pfad_line(p, x2, y2, m); return; }
    vgf phi = (vgf)((i64)phi_deg * 1144 / 65536 * 1);     /* Grad -> Bogenmass: * pi/180 = *0.0174533 (Q16: 1144) */
    phi = (vgf)(((i64)phi_deg * 1144) >> 16);
    vgf sp, cp; vg_sincos(phi, &sp, &cp);
    i64 dx2 = ((i64)x1 - x2) / 2, dy2 = ((i64)y1 - y2) / 2;
    i64 x1p = (cp * dx2 + sp * dy2) >> 16, y1p = (-sp * dx2 + cp * dy2) >> 16;
    /* Radien ggf. vergroessern */
    i64 ax = (x1p << 16) / rx, by = (y1p << 16) / ry;
    i64 lam = ((ax * ax) >> 16) + ((by * by) >> 16);
    if (lam > 65536) {
        vgf sq = vg_wurzel((vgf)(lam > 0x7FFFFFFF ? 0x7FFFFFFF : lam));
        rx = vg_mul(rx, sq); ry = vg_mul(ry, sq);
        ax = (x1p << 16) / rx; by = (y1p << 16) / ry;
        lam = ((ax * ax) >> 16) + ((by * by) >> 16);
    }
    i64 co2 = lam > 0 ? (((65536 - lam) << 16) / lam) : 0;
    if (co2 < 0) co2 = 0;
    i64 coef = vg_wurzel((vgf)(co2 > 0x7FFFFFFF ? 0x7FFFFFFF : co2));
    if (fa == fs) coef = -coef;
    i64 cxp = (coef * ((rx * by) >> 16)) >> 16;
    i64 cyp = -((coef * ((ry * ax) >> 16)) >> 16);
    i64 cx = ((cp * cxp - sp * cyp) >> 16) + ((i64)x1 + x2) / 2;
    i64 cy = ((sp * cxp + cp * cyp) >> 16) + ((i64)y1 + y2) / 2;
    /* Winkel */
    vgf ux = (vgf)((x1p - cxp) * 65536 / rx), uy = (vgf)((y1p - cyp) * 65536 / ry);
    vgf vx = (vgf)((-x1p - cxp) * 65536 / rx), vy = (vgf)((-y1p - cyp) * 65536 / ry);
    vgf th1 = vg_atan2(uy, ux);
    vgf dth = vg_atan2(vy, vx) - th1;
    const vgf ZWEIPI = 411775;
    if (!fs && dth > 0) dth -= ZWEIPI;
    else if (fs && dth < 0) dth += ZWEIPI;
    struct vg_matrix L; L.a = vg_mul(cp, rx); L.b = vg_mul(sp, rx); L.c = -vg_mul(sp, ry); L.d = vg_mul(cp, ry); L.e = (vgf)cx; L.f = (vgf)cy;
    bogen_einheit(p, th1, dth, &L, m);
}
int vg_pfad_svg(struct vg_pfad* p, const char* d, const struct vg_matrix* m) {
    vgf cx = 0, cy = 0, sx = 0, sy = 0, lcx = 0, lcy = 0;     /* aktueller Punkt, Anfang, letzter Kontrollpunkt */
    char cmd = 0, prev = 0; int ok = 1;
    const char* s = d;
    while (*s) {
        while (*s == ' ' || *s == ',' || *s == '\t' || *s == '\n' || *s == '\r') s++;
        if (!*s) break;
        if ((*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z')) { cmd = *s++; if (cmd == 'z' || cmd == 'Z') { vg_pfad_zu(p); cx = sx; cy = sy; prev = 'Z'; continue; } }
        else if (!cmd) return 0;
        else if (cmd == 'z' || cmd == 'Z') return 0;
        int rel = cmd >= 'a';
        char C = (char)(cmd & ~32);
        vgf a[7]; int n = 0;
        int need = C == 'M' || C == 'L' || C == 'T' ? 2 : C == 'H' || C == 'V' ? 1 : C == 'C' ? 6 : C == 'S' || C == 'Q' ? 4 : C == 'A' ? 7 : 0;
        if (!need) return 0;
        for (; n < need; n++) {
            int o;
            if (C == 'A' && (n == 3 || n == 4)) { int f; s = flag_lesen(s, &f, &o); a[n] = f; }
            else s = zahl_lesen(s, &a[n], &o);
            if (!o) return 0;
        }
        vgf ox = rel ? cx : 0, oy = rel ? cy : 0;
        switch (C) {
        case 'M': cx = a[0] + ox; cy = a[1] + oy; vg_pfad_move(p, cx, cy, m); sx = cx; sy = cy; cmd = rel ? 'l' : 'L'; prev = 'M'; break;
        case 'L': cx = a[0] + ox; cy = a[1] + oy; vg_pfad_line(p, cx, cy, m); prev = 'L'; break;
        case 'H': cx = a[0] + (rel ? cx : 0); vg_pfad_line(p, cx, cy, m); prev = 'L'; break;
        case 'V': cy = a[0] + (rel ? cy : 0); vg_pfad_line(p, cx, cy, m); prev = 'L'; break;
        case 'C': {
            vgf x1 = a[0] + ox, y1 = a[1] + oy, x2 = a[2] + ox, y2 = a[3] + oy, x = a[4] + ox, y = a[5] + oy;
            vg_pfad_kubik(p, x1, y1, x2, y2, x, y, m); lcx = x2; lcy = y2; cx = x; cy = y; prev = 'C'; break; }
        case 'S': {
            vgf x1 = cx, y1 = cy;
            if (prev == 'C') { x1 = 2 * cx - lcx; y1 = 2 * cy - lcy; }
            vgf x2 = a[0] + ox, y2 = a[1] + oy, x = a[2] + ox, y = a[3] + oy;
            vg_pfad_kubik(p, x1, y1, x2, y2, x, y, m); lcx = x2; lcy = y2; cx = x; cy = y; prev = 'C'; break; }
        case 'Q': {
            vgf x1 = a[0] + ox, y1 = a[1] + oy, x = a[2] + ox, y = a[3] + oy;
            vg_pfad_quad(p, x1, y1, x, y, m); lcx = x1; lcy = y1; cx = x; cy = y; prev = 'Q'; break; }
        case 'T': {
            vgf x1 = cx, y1 = cy;
            if (prev == 'Q') { x1 = 2 * cx - lcx; y1 = 2 * cy - lcy; }
            vgf x = a[0] + ox, y = a[1] + oy;
            vg_pfad_quad(p, x1, y1, x, y, m); lcx = x1; lcy = y1; cx = x; cy = y; prev = 'Q'; break; }
        case 'A': {
            vgf x = a[5] + ox, y = a[6] + oy;
            svg_bogen(p, cx, cy, a[0], a[1], a[2], (int)a[3], (int)a[4], x, y, m);
            cx = x; cy = y; prev = 'A'; break; }
        }
    }
    (void)ok;
    return 1;
}

/* ───────── Text ───────── */
#ifdef VG_HOST
#include "text.h"
#else
#include "text.h"
#endif

static int hat_praefix(const char* s, const char* p) { while (*p) { if (*s++ != *p++) return 0; } return 1; }

static const char* font_wort(const char* s, char* w, int max) {
    while (*s == ' ') s++;
    int n = 0;
    while (*s && *s != ' ' && n < max - 1) w[n++] = *s++;
    w[n] = 0;
    return s;
}
int vg_ctx_font(struct vg_ctx* c, const char* css) {
    int italic = 0, bold = 0, px = 0, mono = 0;
    const char* s = css; char w[64];
    for (;;) {
        const char* t = font_wort(s, w, sizeof w);
        if (!w[0]) return 0;
        char l[64]; int i = 0; for (; w[i]; i++) l[i] = (w[i] >= 'A' && w[i] <= 'Z') ? (char)(w[i] + 32) : w[i]; l[i] = 0;
        if (!strcmp(l, "italic") || !strcmp(l, "oblique")) { italic = 1; s = t; continue; }
        if (!strcmp(l, "normal") || !strcmp(l, "small-caps")) { s = t; continue; }
        if (!strcmp(l, "bold") || !strcmp(l, "bolder")) { bold = 1; s = t; continue; }
        if (!strcmp(l, "lighter")) { s = t; continue; }
        if (strlen(l) == 3 && l[0] >= '1' && l[0] <= '9' && l[1] == '0' && l[2] == '0') { bold = l[0] >= '6'; s = t; continue; }
        /* Groesse */
        int val = 0; int frac = 0, fd = 1; int k = 0;
        while (l[k] >= '0' && l[k] <= '9') { val = val * 10 + (l[k] - '0'); k++; }
        int any = k > 0;
        if (l[k] == '.') { k++; while (l[k] >= '0' && l[k] <= '9') { if (fd < 1000) { frac = frac * 10 + (l[k] - '0'); fd *= 10; } k++; any = 1; } }
        if (any) {
            i64 v = (i64)val * 1000 + (i64)frac * 1000 / fd;      /* Tausendstel */
            if (hat_praefix(l + k, "px")) px = (int)((v + 500) / 1000);
            else if (hat_praefix(l + k, "pt")) px = (int)((v * 4 / 3 + 500) / 1000);
            else if (hat_praefix(l + k, "em") || hat_praefix(l + k, "rem")) px = (int)((v * 16 + 500) / 1000);
            else if (l[k] == '%') px = (int)((v * 16 / 100 + 500) / 1000);
            else if (l[k] == 0 || l[k] == '/') return 0;
            else return 0;
        } else {
            static const struct { const char* n; int px; } kw[] = { {"xx-small", 9}, {"x-small", 10}, {"small", 13}, {"medium", 16}, {"large", 18}, {"x-large", 24}, {"xx-large", 32}, {"smaller", 13}, {"larger", 19} };
            int f = 0; for (unsigned q = 0; q < sizeof kw / sizeof kw[0]; q++) if (!strcmp(l, kw[q].n)) { px = kw[q].px; f = 1; }
            if (!f) return 0;
        }
        s = t; break;
    }
    /* Schriftfamilie: muss folgen */
    while (*s == ' ') s++;
    if (*s == '/') { while (*s && *s != ' ') s++; while (*s == ' ') s++; }       /* Zeilenhoehe */
    if (!*s) return 0;
    char fam[128]; int n = 0;
    for (; *s && n < 127; s++) fam[n++] = (*s >= 'A' && *s <= 'Z') ? (char)(*s + 32) : *s;
    fam[n] = 0;
    if (strstr(fam, "mono") || strstr(fam, "courier") || strstr(fam, "consolas")) mono = 1;
    for (const char* p = fam; *p; ) {            /* Webschriften (@font-face), dann Systemschriften: erste bekannte Familie der Liste */
        while (*p == ' ' || *p == ',') p++;
        char q = (*p == '\'' || *p == '"') ? *p++ : 0;
        const char* a = p; while (*p && (q ? *p != q : *p != ',')) p++;
        int l = (int)(p - a); while (l > 0 && a[l - 1] == ' ') l--;
        if (l > 0) {
            int id = wf_familie_suchen(a, l); if (id) { mono = id; break; }
            int sid = txt_system_familie(a, l); if (sid >= 1) { mono = sid; break; } if (sid == -1) { mono = 0; break; }
        }
        if (*p) p++;
    }
    if (px < 1) px = 1; if (px > 512) px = 512;
    c->z.fpx = px; c->z.fbold = bold; c->z.fitalic = italic; c->z.fmono = mono;
    return 1;
}
void vg_ctx_text_ausrichtung(struct vg_ctx* c, int align, int base) { if (align >= 0) c->z.align = align; if (base >= 0) c->z.base = base; }

static int text_laenge(const char* t) { int n = 0; while (t[n] && n < 4000) n++; return n; }
vgf vg_ctx_text_breite(struct vg_ctx* c, const char* text) {
    txt_init();
    int len = text_laenge(text);
    /* Breite in 1/16 Pixel -> Q16 */
    int px = c->z.fpx;
    int w = txt_breite(text, 0, len, px, c->z.fmono, c->z.fbold | (c->z.fitalic ? 2 : 0), 0, 0);
    return (vgf)w * 65536;
}
static void text_roh(struct vg_ctx* c, const char* text, vgf x, vgf y, vgf maxw, int stroke) {
    if (!c->f || !c->f->px) return;
    txt_init();
    int len = text_laenge(text);
    if (!len) return;
    int px = c->z.fpx;
    vgf sc = matrix_massstab(&c->z.m);
    if (sc <= 0) return;
    /* Zeichengroesse am Geraet */
    i64 pxr = ((i64)px * sc + 32768) >> 16;
    if (pxr < 1) pxr = 1; if (pxr > 400) pxr = 400;
    int rp = (int)pxr;
    int wr = txt_breite(text, 0, len, rp, c->z.fmono, c->z.fbold | (c->z.fitalic ? 2 : 0), 0, 0);
    int pad = rp / 4 + 2;
    int mw = wr + 2 * pad + (c->z.fitalic ? rp / 3 : 0), mh = rp + 2 * pad;
    if ((u64)mw * mh > 4000000u) return;
    uint32_t* tmp = (uint32_t*)vg_gross_neu((u64)mw * mh * 4, 0);
    uint8_t* mk = (uint8_t*)V_ALLOC((unsigned long)mw * mh);
    if (!tmp || !mk) { if (tmp) vg_gross_frei(tmp, 0); V_FREE(mk); return; }
    struct canvas cv; cv.px = tmp; cv.w = mw; cv.h = mh; cv.cx0 = 0; cv.cy0 = 0; cv.cx1 = mw; cv.cy1 = mh;
    txt_zeichnen(&cv, pad, pad, text, 0, len, rp, c->z.fmono, c->z.fbold, c->z.fitalic, 0, 0, 1, 0xFFFFFFFFu);
    for (long i = 0; i < (long)mw * mh; i++) mk[i] = (uint8_t)(tmp[i] & 255);
    vg_gross_frei(tmp, 0);
    /* Lage im Benutzerraum: Breite in Benutzereinheiten */
    vgf wu = vg_div((vgf)((i64)wr << 16), sc);        /* Textbreite in Benutzereinheiten */
    vgf k = vg_div((vgf)((i64)px << 16), (vgf)((i64)rp << 16));       /* px/rp: Maskenpixel -> Benutzereinheiten */
    vgf xl = x;
    i64 sxs = VG_EINS;
    if (maxw > 0 && wu > maxw) sxs = ((i64)maxw << 16) / wu;
    vgf wdraw = (vgf)(((i64)wu * sxs) >> 16);
    switch (c->z.align) {
    case VG_ALIGN_CENTER: xl = x - wdraw / 2; break;
    case VG_ALIGN_RIGHT: case VG_ALIGN_END: xl = x - wdraw; break;
    default: break;
    }
    vgf off;
    int asc = txt_aufstieg(px);
    switch (c->z.base) {
    case VG_BASE_TOP: off = 0; break;
    case VG_BASE_HANGING: off = (vgf)(((i64)px << 16) / 5); break;
    case VG_BASE_MIDDLE: off = (vgf)((i64)px << 15); break;
    case VG_BASE_BOTTOM: case VG_BASE_IDEOGRAPHIC: off = (vgf)((i64)px << 16); break;
    default: off = (vgf)((i64)asc << 16); break;
    }
    vgf yt = y - off;
    struct vg_matrix mm;       /* Maske -> Benutzerraum */
    mm.a = (vgf)(((i64)k * sxs) >> 16); mm.b = 0; mm.c = 0; mm.d = k;
    mm.e = xl - (vgf)(((i64)pad * mm.a)); mm.f = yt - (vgf)((i64)pad * k);
    struct vg_matrix md; vg_matrix_mul(&md, &c->z.m, &mm);          /* Maske -> Geraet */
    struct maske M; M.m = mk; M.w = mw; M.h = mh;
    if (!vg_matrix_inv(&M.inv, &md)) { V_FREE(mk); return; }
    struct auftrag A; if (!auftrag_bauen(c, &A, stroke)) { V_FREE(mk); return; }
    A.mask = &M;
    if (A.art == 2 || A.art == 1) {
        /* Verlauf/Muster liegen im Benutzerraum der Matrix: auftrag_bauen hat bereits inv gesetzt */
    }
    struct vg_pfad* p = vg_pfad_neu();
    if (!p) { V_FREE(mk); return; }
    struct vg_matrix idm; vg_matrix_eins(&idm);
    vg_pfad_move(p, 0, 0, &md); vg_pfad_line(p, (vgf)((i64)mw << 16), 0, &md); vg_pfad_line(p, (vgf)((i64)mw << 16), (vgf)((i64)mh << 16), &md); vg_pfad_line(p, 0, (vgf)((i64)mh << 16), &md); vg_pfad_zu(p);
    struct polys P; polys_init(&P);
    flachrechnen(p, 0, VG_EINS, &P);
    struct kanten K; kanten_init(&K);
    polys_zu_kanten(&P, &K, 0);
    auftrag_fuehren(&A, &K, VG_NONZERO);
    kanten_frei(&K); polys_frei(&P); vg_pfad_frei(p); V_FREE(mk);
}

/* ───────── PNG ───────── */
static uint32_t crc_tab[256]; static int crc_ok;
static uint32_t crc_upd(uint32_t crc, const uint8_t* d, long n) {
    if (!crc_ok) { for (uint32_t i = 0; i < 256; i++) { uint32_t c = i; for (int k = 0; k < 8; k++) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1; crc_tab[i] = c; } crc_ok = 1; }
    for (long i = 0; i < n; i++) crc = crc_tab[(crc ^ d[i]) & 255] ^ (crc >> 8);
    return crc;
}
static void be32(uint8_t* p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }
uint8_t* vg_png(const struct vg_flaeche* f, uint32_t* nout) {
    int w = f->w, h = f->h;
    if (w <= 0 || h <= 0) return 0;
    u64 raw = (u64)h * (1 + (u64)w * 4);
    u64 blocks = (raw + 65534) / 65535;
    u64 idat = 2 + raw + blocks * 5 + 4;
    u64 total = 8 + 25 + 12 + idat + 12;
    if (total > (u64)64 * 1024 * 1024) return 0;
    uint8_t* o = (uint8_t*)V_ALLOC((unsigned long)total);
    uint8_t* line = (uint8_t*)V_ALLOC((unsigned long)w * 4);
    if (!o || !line) { V_FREE(o); V_FREE(line); return 0; }
    uint8_t* q = o;
    static const uint8_t sig[8] = { 0x89, 'P', 'N', 'G', 13, 10, 26, 10 };
    memcpy(q, sig, 8); q += 8;
    be32(q, 13); memcpy(q + 4, "IHDR", 4); be32(q + 8, (uint32_t)w); be32(q + 12, (uint32_t)h); q[16] = 8; q[17] = 6; q[18] = 0; q[19] = 0; q[20] = 0;
    be32(q + 21, crc_upd(0xFFFFFFFFu, q + 4, 17) ^ 0xFFFFFFFFu); q += 25;
    be32(q, (uint32_t)idat); memcpy(q + 4, "IDAT", 4);
    uint8_t* z = q + 8; uint8_t* zs = z;
    *z++ = 0x78; *z++ = 0x01;
    uint32_t ad_a = 1, ad_b = 0;
    u64 left = raw; u64 inblk = 0; int zeile = 0; int pos = 0;       /* pos: Byte in der Zeile (0 = Filterbyte) */
    while (left) {
        u64 n = left < 65535 ? left : 65535;
        *z++ = (left == n) ? 1 : 0; *z++ = (uint8_t)n; *z++ = (uint8_t)(n >> 8); *z++ = (uint8_t)~n; *z++ = (uint8_t)(~n >> 8);
        for (u64 i = 0; i < n; i++) {
            uint8_t b;
            if (pos == 0) { b = 0; vg_flaeche_lesen(f, 0, zeile, w, 1, line); }
            else b = line[pos - 1];
            *z++ = b; ad_a = (ad_a + b) % 65521; ad_b = (ad_b + ad_a) % 65521;
            if (++pos == 1 + w * 4) { pos = 0; zeile++; }
        }
        left -= n; inblk++;
    }
    be32(z, (ad_b << 16) | ad_a); z += 4;
    be32(q + 8 + (uint32_t)(z - zs), crc_upd(0xFFFFFFFFu, q + 4, 4 + (long)(z - zs)) ^ 0xFFFFFFFFu);
    q = z + 4;
    be32(q, 0); memcpy(q + 4, "IEND", 4); be32(q + 8, 0xAE426082u); q += 12;
    V_FREE(line);
    *nout = (uint32_t)(q - o);
    return o;
}

/* Offentliche Zeichenbefehle: bei aktivem Schatten/Filter ueber die Zwischenflaeche */
void vg_ctx_fuellen(struct vg_ctx* c, const struct vg_pfad* p, int user, int regel) { struct fxs s; int e = fx_beginn(c, &s); fuellen_roh(c, p, user, regel); if (e) fx_ende(c, &s); }
void vg_ctx_strich(struct vg_ctx* c, const struct vg_pfad* p, int user) { struct fxs s; int e = fx_beginn(c, &s); strich_roh(c, p, user); if (e) fx_ende(c, &s); }
void vg_ctx_bild(struct vg_ctx* c, const uint32_t* px, int w, int h, int argb, vgf sx, vgf sy, vgf sw, vgf sh, vgf dx, vgf dy, vgf dw, vgf dh) {
    struct fxs s; int e = fx_beginn(c, &s); bild_roh(c, px, w, h, argb, sx, sy, sw, sh, dx, dy, dw, dh); if (e) fx_ende(c, &s);
}
void vg_ctx_text(struct vg_ctx* c, const char* text, vgf x, vgf y, vgf maxw, int stroke) { struct fxs s; int e = fx_beginn(c, &s); text_roh(c, text, x, y, maxw, stroke); if (e) fx_ende(c, &s); }
