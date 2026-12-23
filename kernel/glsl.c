/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* GLSL ES 1.00 und 3.00: Mathe, Vorverarbeitung, Lexer, Parser/Typpruefung, Interpreter (siehe glsl.h). Alles selbst geschrieben. */
#include "glsl.h"
#include <stdlib.h>
#include <string.h>

/* ═══════════════ Mathe (Rechnung in double, Ergebnis float) ═══════════════ */
#define PI_D 3.14159265358979323846
union dbits { double d; uint64_t u; };
float gm_sqrt(float x) { return x <= 0 ? 0.0f : __builtin_sqrtf(x); }
static double dfloor(double d) { if (d > 4.0e15 || d < -4.0e15) return d; long long t = (long long)d; double r = (double)t; return r > d ? r - 1 : r; }
float gm_floor(float x) { return (float)dfloor((double)x); }
float gm_ceil(float x) { return -gm_floor(-x); }
float gm_fract(float x) { return x - gm_floor(x); }
static double dsin(double d) {
    if (d != d || d > 1e9 || d < -1e9) return 0;
    d -= 2 * PI_D * dfloor(d / (2 * PI_D));           /* 0..2pi */
    if (d > PI_D) d -= 2 * PI_D;                      /* -pi..pi */
    if (d > PI_D / 2) d = PI_D - d; else if (d < -PI_D / 2) d = -PI_D - d;
    double x2 = d * d;
    return d * (1 + x2 * (-1.0 / 6 + x2 * (1.0 / 120 + x2 * (-1.0 / 5040 + x2 * (1.0 / 362880 + x2 * (-1.0 / 39916800 + x2 * (1.0 / 6227020800.0)))))));
}
float gm_sin(float x) { return (float)dsin((double)x); }
float gm_cos(float x) { return (float)dsin((double)x + PI_D / 2); }
float gm_tan(float x) { double c = dsin((double)x + PI_D / 2); if (c > -1e-30 && c < 1e-30) c = 1e-30; return (float)(dsin((double)x) / c); }
static double datan_k(double x) {                     /* |x| <= 1 */
    int inv = 0; double r;
    if (x > 0.41421356 || x < -0.41421356) { r = (x - (x > 0 ? 1 : -1)) / (x + (x > 0 ? 1 : -1)); inv = x > 0 ? 1 : -1; } else r = x;
    double r2 = r * r, s = r * (1 + r2 * (-1.0 / 3 + r2 * (1.0 / 5 + r2 * (-1.0 / 7 + r2 * (1.0 / 9 + r2 * (-1.0 / 11 + r2 * (1.0 / 13 + r2 * (-1.0 / 15 + r2 * (1.0 / 17 + r2 * (-1.0 / 19 + r2 * (1.0 / 21)))))))))));
    return inv ? inv * PI_D / 4 + s : s;
}
static double datan(double x) { if (x > 1 || x < -1) { double a = datan_k(1 / x); return (x > 0 ? PI_D / 2 : -PI_D / 2) - a; } return datan_k(x); }
float gm_atan(float x) { return (float)datan((double)x); }
float gm_atan2(float y, float x) {
    if (x == 0) return y > 0 ? (float)(PI_D / 2) : y < 0 ? (float)(-PI_D / 2) : 0;
    double a = datan((double)y / (double)x);
    if (x < 0) a += y >= 0 ? PI_D : -PI_D;
    return (float)a;
}
float gm_asin(float x) { if (x >= 1) return (float)(PI_D / 2); if (x <= -1) return (float)(-PI_D / 2); return gm_atan2(x, gm_sqrt(1 - x * x)); }
float gm_acos(float x) { return (float)(PI_D / 2) - gm_asin(x); }
static double dexp(double x) {
    if (x > 88) return 3.4e38;
    if (x < -87) return 0;
    double kd = dfloor(x / 0.6931471805599453 + 0.5); int k = (int)kd; double r = x - kd * 0.6931471805599453;
    double e = 1 + r * (1 + r * (1.0 / 2 + r * (1.0 / 6 + r * (1.0 / 24 + r * (1.0 / 120 + r * (1.0 / 720 + r * (1.0 / 5040 + r * (1.0 / 40320 + r * (1.0 / 362880 + r * (1.0 / 3628800))))))))));
    union dbits b; b.u = (uint64_t)(k + 1023) << 52;
    return e * b.d;
}
static double dlog(double x) {
    if (x <= 0) return -88;
    union dbits b; b.d = x; int e = (int)((b.u >> 52) & 0x7FF) - 1023; b.u = (b.u & 0x000FFFFFFFFFFFFFULL) | (1023ULL << 52); double m = b.d;
    if (m > 1.4142135623730951) { m *= 0.5; e++; }
    double s = (m - 1) / (m + 1), s2 = s * s;
    double l = 2 * s * (1 + s2 * (1.0 / 3 + s2 * (1.0 / 5 + s2 * (1.0 / 7 + s2 * (1.0 / 9 + s2 * (1.0 / 11 + s2 * (1.0 / 13 + s2 * (1.0 / 15))))))));
    return l + e * 0.6931471805599453;
}
float gm_exp(float x) { return (float)dexp((double)x); }
float gm_log(float x) { return (float)dlog((double)x); }
float gm_exp2(float x) { return (float)dexp((double)x * 0.6931471805599453); }
float gm_log2(float x) { return (float)(dlog((double)x) * 1.4426950408889634); }
float gm_pow(float x, float y) {
    if (y == 0) return 1;
    if (x == 0) return y > 0 ? 0 : 3.4e38f;
    int neg = 0;
    if (x < 0) { double yi = dfloor((double)y); if (yi == (double)y) neg = ((long long)yi) & 1; x = -x; }
    double r = dexp((double)y * dlog((double)x));
    return (float)(neg ? -r : r);
}

/* Halbgenaue Zahlen (IEEE 754 binary16) */
uint16_t gm_f2h(float f) {
    union { float f; uint32_t u; } b; b.f = f; uint32_t u = b.u; uint32_t s = (u >> 16) & 0x8000; int e = (int)((u >> 23) & 0xFF); uint32_t m = u & 0x7FFFFF;
    if (e == 255) return (uint16_t)(s | 0x7C00 | (m ? 0x200 : 0));
    e = e - 127 + 15;
    if (e >= 31) return (uint16_t)(s | 0x7C00);
    if (e <= 0) {
        if (e < -10) return (uint16_t)s;
        m |= 0x800000; int sh = 14 - e; uint32_t r = m >> sh; uint32_t rem = m & ((1u << sh) - 1), half = 1u << (sh - 1);
        if (rem > half || (rem == half && (r & 1))) r++;
        return (uint16_t)(s | r);
    }
    uint32_t r = ((uint32_t)e << 10) | (m >> 13); uint32_t rem = m & 0x1FFF;
    if (rem > 0x1000 || (rem == 0x1000 && (r & 1))) r++;
    return (uint16_t)(s | r);
}
float gm_h2f(uint16_t h) {
    uint32_t s = (uint32_t)(h & 0x8000) << 16; int e = (h >> 10) & 31; uint32_t m = h & 0x3FF; union { float f; uint32_t u; } b;
    if (e == 0) { if (m == 0) b.u = s; else { float v = (float)m * (1.0f / 16777216.0f); b.f = v; b.u |= s; } }
    else if (e == 31) b.u = s | 0x7F800000 | (m << 13);
    else b.u = s | ((uint32_t)(e - 15 + 127) << 23) | (m << 13);
    return b.f;
}
float gm_sinh(float x) { double e = dexp((double)x); return (float)((e - 1.0 / e) * 0.5); }
float gm_cosh(float x) { double e = dexp((double)x); return (float)((e + 1.0 / e) * 0.5); }
float gm_tanh(float x) { if (x > 20) return 1; if (x < -20) return -1; double e = dexp(2.0 * (double)x); return (float)((e - 1) / (e + 1)); }
float gm_asinh(float x) { double v = (double)x, a = v < 0 ? -v : v; double r = dlog(a + __builtin_sqrt(a * a + 1)); return (float)(v < 0 ? -r : r); }
float gm_acosh(float x) { double v = (double)x; if (v < 1) return 0; return (float)dlog(v + __builtin_sqrt(v * v - 1)); }
float gm_atanh(float x) { double v = (double)x; if (v >= 1 || v <= -1) return 0; return (float)(0.5 * dlog((1 + v) / (1 - v))); }

/* ═══════════════ Hilfen ═══════════════ */
struct sb { char* p; int n, cap; };
static void sb_c(struct sb* b, char c) { if (b->n + 2 > b->cap) { b->cap = b->cap ? b->cap * 2 : 256; b->p = (char*)realloc(b->p, (size_t)b->cap); } b->p[b->n++] = c; b->p[b->n] = 0; }
static void sb_s(struct sb* b, const char* s, int n) { for (int i = 0; i < n; i++) sb_c(b, s[i]); }
static int ist_id0(int c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; }
static int ist_ziff(int c) { return c >= '0' && c <= '9'; }
static int ist_id(int c) { return ist_id0(c) || ist_ziff(c); }

struct fehler { char* log; int len; int n; int zeile; };
static void fehl(struct fehler* f, const char* msg, const char* zusatz) {
    if (!f->log || f->len <= 1) return;
    int k = f->n;
    const char* pre = "ERROR: 0:";
    char zl[16]; int zn = 0; int z = f->zeile; char t[16]; int tn = 0; if (z <= 0) z = 1; while (z) { t[tn++] = (char)('0' + z % 10); z /= 10; } while (tn) zl[zn++] = t[--tn];
    for (const char* s = pre; *s && k < f->len - 1; s++) f->log[k++] = *s;
    for (int i = 0; i < zn && k < f->len - 1; i++) f->log[k++] = zl[i];
    if (k < f->len - 1) f->log[k++] = ':'; if (k < f->len - 1) f->log[k++] = ' ';
    for (const char* s = msg; *s && k < f->len - 1; s++) f->log[k++] = *s;
    if (zusatz) { if (k < f->len - 1) f->log[k++] = ' '; if (k < f->len - 1) f->log[k++] = '\''; for (const char* s = zusatz; *s && k < f->len - 1; s++) f->log[k++] = *s; if (k < f->len - 1) f->log[k++] = '\''; }
    if (k < f->len - 1) f->log[k++] = '\n';
    f->log[k] = 0; f->n = k;
}

/* ═══════════════ Vorverarbeitung ═══════════════ */
struct makro { char name[48]; int np; char par[8][32]; char* body; };
struct pp { struct makro m[128]; int nm; struct fehler* f; };

static struct makro* mk_find(struct pp* p, const char* n, int l) { for (int i = 0; i < p->nm; i++) if ((int)strlen(p->m[i].name) == l && !memcmp(p->m[i].name, n, (size_t)l)) return &p->m[i]; return 0; }
static void mk_add(struct pp* p, const char* n, int l, int np, char par[8][32], const char* body, int bl) {
    struct makro* m = mk_find(p, n, l);
    if (!m) { if (p->nm >= 128) return; m = &p->m[p->nm++]; } else free(m->body);
    if (l > 47) l = 47; memcpy(m->name, n, (size_t)l); m->name[l] = 0; m->np = np;
    for (int i = 0; i < np && i < 8; i++) { { int q2 = 0; while (q2 < 31 && par[i][q2]) { m->par[i][q2] = par[i][q2]; q2++; } m->par[i][q2] = 0; } }
    m->body = (char*)malloc((size_t)bl + 1); memcpy(m->body, body, (size_t)bl); m->body[bl] = 0;
}
static void mk_del(struct pp* p, const char* n, int l) { struct makro* m = mk_find(p, n, l); if (!m) return; free(m->body); *m = p->m[--p->nm]; }

static void expandiere(struct pp* p, const char* s, int sl, struct sb* o, int tiefe, const char** hide, int nh);
static void expandiere(struct pp* p, const char* s, int sl, struct sb* o, int tiefe, const char** hide, int nh) {
    int i = 0;
    while (i < sl) {
        if (ist_id0(s[i])) {
            int j = i; while (j < sl && ist_id(s[j])) j++;
            struct makro* m = mk_find(p, s + i, j - i);
            int versteckt = 0; for (int h = 0; h < nh; h++) if (hide[h] == m->name && 0) versteckt = 1;
            if (m) for (int h = 0; h < nh; h++) if (hide[h] == m->name) versteckt = 1;
            if (m && !versteckt && tiefe < 20 && nh < 20) {
                const char* nh_list[24]; for (int h = 0; h < nh; h++) nh_list[h] = hide[h]; nh_list[nh] = m->name;
                if (m->np < 0) { expandiere(p, m->body, (int)strlen(m->body), o, tiefe + 1, nh_list, nh + 1); i = j; continue; }
                int k = j; while (k < sl && (s[k] == ' ' || s[k] == '\t')) k++;
                if (k < sl && s[k] == '(') {
                    char* arg[8]; int alen[8]; int na = 0, d = 0; int a0 = k + 1; int q = k;
                    for (q = k; q < sl; q++) {
                        if (s[q] == '(') d++;
                        else if (s[q] == ')') { d--; if (d == 0) { if (na < 8) { arg[na] = (char*)s + a0; alen[na] = q - a0; na++; } break; } }
                        else if (s[q] == ',' && d == 1) { if (na < 8) { arg[na] = (char*)s + a0; alen[na] = q - a0; na++; } a0 = q + 1; }
                    }
                    struct sb ers = {0, 0, 0};
                    const char* b = m->body; int bl = (int)strlen(b), x = 0;
                    while (x < bl) {
                        if (ist_id0(b[x])) {
                            int y = x; while (y < bl && ist_id(b[y])) y++;
                            int pi = -1; for (int pp2 = 0; pp2 < m->np; pp2++) if ((int)strlen(m->par[pp2]) == y - x && !memcmp(m->par[pp2], b + x, (size_t)(y - x))) pi = pp2;
                            if (pi >= 0 && pi < na) sb_s(&ers, arg[pi], alen[pi]); else sb_s(&ers, b + x, y - x);
                            x = y;
                        } else sb_c(&ers, b[x++]);
                    }
                    if (ers.p) expandiere(p, ers.p, ers.n, o, tiefe + 1, nh_list, nh + 1);
                    free(ers.p);
                    i = q < sl ? q + 1 : sl; continue;
                }
            }
            sb_s(o, s + i, j - i); i = j; continue;
        }
        if (ist_ziff(s[i])) { int j = i; while (j < sl && (ist_id(s[j]) || s[j] == '.')) j++; sb_s(o, s + i, j - i); i = j; continue; }
        sb_c(o, s[i++]);
    }
}

/* Ausdruck fuer #if */
struct pe { const char* s; };
static void pe_ws(struct pe* e) { while (*e->s == ' ' || *e->s == '\t') e->s++; }
static long pe_or(struct pe* e);
static long pe_prim(struct pe* e) {
    pe_ws(e);
    if (*e->s == '(') { e->s++; long v = pe_or(e); pe_ws(e); if (*e->s == ')') e->s++; return v; }
    if (*e->s == '!') { e->s++; return !pe_prim(e); }
    if (*e->s == '-') { e->s++; return -pe_prim(e); }
    if (*e->s == '+') { e->s++; return pe_prim(e); }
    if (ist_ziff(*e->s)) { long v = 0; if (e->s[0] == '0' && (e->s[1] == 'x' || e->s[1] == 'X')) { e->s += 2; while (ist_ziff(*e->s) || (*e->s >= 'a' && *e->s <= 'f') || (*e->s >= 'A' && *e->s <= 'F')) { int c = *e->s++; v = v * 16 + (ist_ziff(c) ? c - '0' : (c | 32) - 'a' + 10); } } else while (ist_ziff(*e->s)) v = v * 10 + (*e->s++ - '0'); return v; }
    while (ist_id(*e->s)) e->s++;
    return 0;
}
static long pe_mul(struct pe* e) { long v = pe_prim(e); for (;;) { pe_ws(e); if (*e->s == '*') { e->s++; v *= pe_prim(e); } else if (*e->s == '/') { e->s++; long d = pe_prim(e); v = d ? v / d : 0; } else if (*e->s == '%') { e->s++; long d = pe_prim(e); v = d ? v % d : 0; } else return v; } }
static long pe_add(struct pe* e) { long v = pe_mul(e); for (;;) { pe_ws(e); if (*e->s == '+') { e->s++; v += pe_mul(e); } else if (*e->s == '-') { e->s++; v -= pe_mul(e); } else return v; } }
static long pe_rel(struct pe* e) { long v = pe_add(e); for (;;) { pe_ws(e); if (e->s[0] == '<' && e->s[1] == '=') { e->s += 2; v = v <= pe_add(e); } else if (e->s[0] == '>' && e->s[1] == '=') { e->s += 2; v = v >= pe_add(e); } else if (e->s[0] == '<' && e->s[1] != '<') { e->s++; v = v < pe_add(e); } else if (e->s[0] == '>' && e->s[1] != '>') { e->s++; v = v > pe_add(e); } else return v; } }
static long pe_eq(struct pe* e) { long v = pe_rel(e); for (;;) { pe_ws(e); if (e->s[0] == '=' && e->s[1] == '=') { e->s += 2; v = v == pe_rel(e); } else if (e->s[0] == '!' && e->s[1] == '=') { e->s += 2; v = v != pe_rel(e); } else return v; } }
static long pe_and(struct pe* e) { long v = pe_eq(e); for (;;) { pe_ws(e); if (e->s[0] == '&' && e->s[1] == '&') { e->s += 2; long w = pe_eq(e); v = v && w; } else return v; } }
static long pe_or(struct pe* e) { long v = pe_and(e); for (;;) { pe_ws(e); if (e->s[0] == '|' && e->s[1] == '|') { e->s += 2; long w = pe_and(e); v = v || w; } else return v; } }

static long if_ausdruck(struct pp* p, const char* s, int sl) {
    struct sb a = {0, 0, 0};
    int i = 0;
    while (i < sl) {                         /* defined X / defined(X) */
        if (ist_id0(s[i])) {
            int j = i; while (j < sl && ist_id(s[j])) j++;
            if (j - i == 7 && !memcmp(s + i, "defined", 7)) {
                int k = j; while (k < sl && s[k] == ' ') k++;
                int kl = 0; if (k < sl && s[k] == '(') { kl = 1; k++; while (k < sl && s[k] == ' ') k++; }
                int n0 = k; while (k < sl && ist_id(s[k])) k++;
                int def = mk_find(p, s + n0, k - n0) != 0;
                if (kl) { while (k < sl && s[k] == ' ') k++; if (k < sl && s[k] == ')') k++; }
                sb_c(&a, def ? '1' : '0'); i = k; continue;
            }
            sb_s(&a, s + i, j - i); i = j; continue;
        }
        sb_c(&a, s[i++]);
    }
    struct sb b = {0, 0, 0};
    expandiere(p, a.p ? a.p : "", a.n, &b, 0, 0, 0);
    struct pe e = { b.p ? b.p : "" }; long v = pe_or(&e);
    free(a.p); free(b.p);
    return v;
}

/* Rueckgabe: neuer Text (free) oder 0 bei Fehler */
static char* vorverarbeiten(const char* src, struct fehler* f, int* version) {
    *version = 100;
    struct pp* p = (struct pp*)calloc(1, sizeof *p); p->f = f;
    mk_add(p, "GL_ES", 5, -1, 0, "1", 1); mk_add(p, "__VERSION__", 11, -1, 0, "100", 3); mk_add(p, "GL_FRAGMENT_PRECISION_HIGH", 26, -1, 0, "1", 1);
    struct sb clean = {0, 0, 0};
    int n = (int)strlen(src);
    for (int i = 0; i < n; ) {                    /* Kommentare raus, Zeilenfortsetzung */
        if (src[i] == '/' && i + 1 < n && src[i + 1] == '/') { while (i < n && src[i] != '\n') i++; continue; }
        if (src[i] == '/' && i + 1 < n && src[i + 1] == '*') { i += 2; while (i + 1 < n && !(src[i] == '*' && src[i + 1] == '/')) { if (src[i] == '\n') sb_c(&clean, '\n'); i++; } i += 2; sb_c(&clean, ' '); continue; }
        if (src[i] == '\\' && i + 1 < n && src[i + 1] == '\n') { i += 2; continue; }
        if (src[i] == '\r') { i++; continue; }
        sb_c(&clean, src[i++]);
    }
    struct sb out = {0, 0, 0};
    int stack_aktiv[32], stack_war[32], sp = 0;        /* aktiv: Zweig wird ausgegeben; war: ein Zweig lief schon */
    int aktiv = 1;
    const char* t = clean.p ? clean.p : "";
    int zeile = 0;
    while (*t) {
        const char* le = t; while (*le && *le != '\n') le++;
        zeile++; f->zeile = zeile;
        const char* q = t; while (q < le && (*q == ' ' || *q == '\t')) q++;
        if (q < le && *q == '#') {
            q++; while (q < le && (*q == ' ' || *q == '\t')) q++;
            const char* d0 = q; while (q < le && ist_id(*q)) q++;
            int dl = (int)(q - d0); while (q < le && (*q == ' ' || *q == '\t')) q++;
            const char* r = q; int rl = (int)(le - q); while (rl > 0 && (r[rl - 1] == ' ' || r[rl - 1] == '\t')) rl--;
            #define D(s) (dl == (int)sizeof(s) - 1 && !memcmp(d0, s, (size_t)dl))
            if (D("if") || D("ifdef") || D("ifndef")) {
                int c;
                if (D("if")) c = aktiv ? if_ausdruck(p, r, rl) != 0 : 0;
                else { int k = 0; while (k < rl && ist_id(r[k])) k++; int def = mk_find(p, r, k) != 0; c = D("ifdef") ? def : !def; if (!aktiv) c = 0; }
                if (sp < 32) { stack_aktiv[sp] = aktiv; stack_war[sp] = c; sp++; }
                aktiv = aktiv && c;
            } else if (D("elif")) {
                if (sp > 0) { int c = stack_aktiv[sp - 1] && !stack_war[sp - 1] && if_ausdruck(p, r, rl) != 0; aktiv = c; if (c) stack_war[sp - 1] = 1; }
            } else if (D("else")) {
                if (sp > 0) { aktiv = stack_aktiv[sp - 1] && !stack_war[sp - 1]; if (aktiv) stack_war[sp - 1] = 1; }
            } else if (D("endif")) {
                if (sp > 0) { sp--; aktiv = stack_aktiv[sp]; }
            } else if (aktiv) {
                if (D("define")) {
                    const char* nm = r; int k = 0; while (k < rl && ist_id(nm[k])) k++;
                    int nl = k; char par[8][32]; int np = -1;
                    if (k < rl && nm[k] == '(') {
                        np = 0; k++;
                        while (k < rl && nm[k] != ')') { while (k < rl && (nm[k] == ' ' || nm[k] == ',')) k++; int s0 = k; while (k < rl && ist_id(nm[k])) k++; if (k > s0 && np < 8) { int L = k - s0; if (L > 31) L = 31; memcpy(par[np], nm + s0, (size_t)L); par[np][L] = 0; np++; } else if (k == s0) break; }
                        if (k < rl && nm[k] == ')') k++;
                    }
                    while (k < rl && (nm[k] == ' ' || nm[k] == '\t')) k++;
                    mk_add(p, nm, nl, np, par, nm + k, rl - k);
                } else if (D("undef")) { int k = 0; while (k < rl && ist_id(r[k])) k++; mk_del(p, r, k); }
                else if (D("error")) { fehl(f, "#error", 0); }
                else if (D("version")) { int v = 0; const char* q2 = r; while (q2 < r + rl && *q2 == ' ') q2++; while (q2 < r + rl && ist_ziff(*q2)) v = v * 10 + (*q2++ - '0'); if (v == 300) { *version = 300; mk_add(p, "__VERSION__", 11, -1, 0, "300", 3); } else if (v != 100) fehl(f, "nicht unterstuetzte #version", 0); }
                /* extension, pragma, line: ignoriert */
            }
            #undef D
            sb_c(&out, '\n');
        } else {
            if (aktiv) expandiere(p, t, (int)(le - t), &out, 0, 0, 0);
            sb_c(&out, '\n');
        }
        t = *le ? le + 1 : le;
    }
    for (int i = 0; i < p->nm; i++) free(p->m[i].body);
    free(p); free(clean.p);
    return out.p ? out.p : (char*)calloc(1, 1);
}


/* ═══════════════ Typen, Baum ═══════════════ */
enum { TK_VOID, TK_BOOL, TK_INT, TK_UINT, TK_FLOAT, TK_VEC, TK_IVEC, TK_UVEC, TK_BVEC, TK_MAT, TK_SAMP, TK_STRUCT };
/* TK_MAT: n = Spalten, sid = Zeilen. TK_SAMP: n = Art (GLSL_SD_*), sid = Klasse (GLSL_CLS_*). TK_STRUCT: sid = Strukturnummer. */
struct ty { uint8_t k, n; uint16_t sid; int16_t arr; };

#define F2I(f) glsl_f2i(f)
#define I2F(i) glsl_i2f(i)
#define F2U(f) ((uint32_t)glsl_f2i(f))
#define U2F(u) glsl_i2f((int32_t)(u))

#define MAXFELD 32
#define MAXSTRUCT 64
struct sfeld { char name[32]; struct ty t; int off; };
struct sdef { char name[32]; int nf; struct sfeld f[MAXFELD]; int size; };

enum { E_CONST, E_VAR, E_NEG, E_NOT, E_BIN, E_ASSIGN, E_COND, E_CALL, E_BUILTIN, E_CTOR, E_SWIZ, E_INDEX, E_FIELD, E_INC, E_SEQ, E_BNOT };
enum { B_ADD, B_SUB, B_MUL, B_DIV, B_MOD, B_SHL, B_SHR, B_BAND, B_BXOR, B_BOR, B_LT, B_GT, B_LE, B_GE, B_EQ, B_NE, B_AND, B_OR, B_XOR };
enum { S_EXPR, S_DECL, S_IF, S_FOR, S_WHILE, S_DO, S_RET, S_BREAK, S_CONT, S_DISC, S_BLOCK, S_SWITCH, S_CASE, S_DEFAULT };

struct node {
    uint8_t op; struct ty t;
    struct node *a, *b, *c;
    struct node** args; int nargs;
    float* cv;                  /* E_CONST */
    int i0, i1; int sz; int q;
};
struct stmt {
    uint8_t op; struct ty t;
    struct node *e, *e2, *e3;
    struct stmt *s1, *s2, *s3, *next;
    int space, off;
};
struct fparam { struct ty t; uint8_t q; int off; };     /* q: 0 in, 1 out, 2 inout */
struct fn { char name[40]; struct ty ret; int np; struct fparam p[16]; struct stmt* body; int frame; int definiert; };
struct sym { char name[40]; struct ty t; uint8_t space, q, alias; int off; int foff; float* cv; };   /* q: 0 lokal/global, 1 attribute, 2 uniform, 3 varying, 4 const, 5 Fragmentausgabe */
struct gvar { char name[40]; struct ty t; int off; int q; int flat; int loc; int blk; };
struct blkdef { char name[40]; int uni; int size; };

struct glsl_shader {
    int stage, version;
    struct sdef sd[MAXSTRUCT]; int nsd;
    struct fn* fn; int nfn, fcap;
    struct stmt* ginit, *ginit_end;
    int gsize;                                      /* Globalbereich (Plaetze) */
    struct gvar uni[GLSL_MAX_UNI]; int nuni;        /* Uniforms (Namen/Typen) */
    struct gvar att[GLSL_MAX_ATTR]; int natt;
    struct gvar var[GLSL_MAX_VARY]; int nvar;       /* varying / out der Vertex-Stufe / in der Fragment-Stufe */
    struct gvar fo[GLSL_MAX_OUT]; int nfo;          /* Fragmentausgaben */
    struct blkdef blk[GLSL_MAX_BLOCKS]; int nblk;
    int main;                                       /* Index der Funktion main */
    int uses_discard, uses_deriv, writes_depth, uses_itex;
    void* arena[2048]; int narena;                  /* zu befreien */
    float* cvbuf;
};

static void* ar_alloc(struct glsl_shader* s, size_t n) {
    void* p = calloc(1, n ? n : 1);
    if (p && s->narena < 2048) s->arena[s->narena++] = p; else if (p) { /* Arena voll: nicht freigegeben (selten) */ }
    return p;
}

static struct ty mkt(int k, int n) { struct ty t; t.k = (uint8_t)k; t.n = (uint8_t)n; t.sid = k == TK_MAT ? (uint16_t)n : 0; t.arr = 0; return t; }
static struct ty mkmat(int c, int r) { struct ty t; t.k = TK_MAT; t.n = (uint8_t)c; t.sid = (uint16_t)r; t.arr = 0; return t; }
static struct ty mksamp(int dim, int cls) { struct ty t; t.k = TK_SAMP; t.n = (uint8_t)dim; t.sid = (uint16_t)cls; t.arr = 0; return t; }
static int elsize(struct glsl_shader* s, struct ty t) {
    switch (t.k) {
    case TK_VOID: return 0;
    case TK_BOOL: case TK_INT: case TK_UINT: case TK_FLOAT: case TK_SAMP: return 1;
    case TK_VEC: case TK_IVEC: case TK_UVEC: case TK_BVEC: return t.n;
    case TK_MAT: return t.n * t.sid;
    case TK_STRUCT: return s->sd[t.sid].size;
    }
    return 0;
}
static int tsize(struct glsl_shader* s, struct ty t) { return elsize(s, t) * (t.arr ? t.arr : 1); }
static int teq(struct ty a, struct ty b) { return a.k == b.k && a.n == b.n && a.arr == b.arr && ((a.k != TK_STRUCT && a.k != TK_MAT && a.k != TK_SAMP) || a.sid == b.sid); }
static int tbasis(struct ty t) { switch (t.k) { case TK_BOOL: case TK_BVEC: return TK_BOOL; case TK_INT: case TK_IVEC: return TK_INT; case TK_UINT: case TK_UVEC: return TK_UINT; default: return TK_FLOAT; } }
static int ist_skalar(struct ty t) { return !t.arr && (t.k == TK_BOOL || t.k == TK_INT || t.k == TK_UINT || t.k == TK_FLOAT); }
static int ist_vek(struct ty t) { return !t.arr && (t.k == TK_VEC || t.k == TK_IVEC || t.k == TK_UVEC || t.k == TK_BVEC); }
static int ist_mat(struct ty t) { return !t.arr && t.k == TK_MAT; }
static int ist_samp(struct ty t) { return t.k == TK_SAMP; }
static int ncomp(struct ty t) { return ist_skalar(t) ? 1 : ist_vek(t) ? t.n : ist_mat(t) ? t.n * t.sid : 0; }
static struct ty vek_von(int basis, int n) {
    if (n == 1) return mkt(basis, 0);
    return mkt(basis == TK_BOOL ? TK_BVEC : basis == TK_INT ? TK_IVEC : basis == TK_UINT ? TK_UVEC : TK_VEC, n);
}
static int ist_ganz(struct ty t) { int b = tbasis(t); return (b == TK_INT || b == TK_UINT) && (ist_skalar(t) || ist_vek(t)); }

/* ═══════════════ Lexer ═══════════════ */
enum { T_EOF, T_ID, T_INT, T_FLT, T_OP };
struct tok { uint8_t k, isu; char s[24]; float f; uint32_t iv; int line; };

static struct tok* lexen(const char* src, int* nt, struct fehler* fe) {
    int cap = 256, n = 0; struct tok* t = (struct tok*)malloc(sizeof(struct tok) * (size_t)cap);
    int line = 1;
    for (int i = 0; src[i]; ) {
        char c = src[i];
        if (c == '\n') { line++; i++; continue; }
        if (c == ' ' || c == '\t' || c == '\r') { i++; continue; }
        if (n + 2 > cap) { cap *= 2; t = (struct tok*)realloc(t, sizeof(struct tok) * (size_t)cap); }
        struct tok* k = &t[n]; memset(k, 0, sizeof *k); k->line = line;
        if (ist_id0(c)) { int j = i; while (ist_id(src[j])) j++; int L = j - i; if (L > 23) L = 23; memcpy(k->s, src + i, (size_t)L); k->k = T_ID; i = j; n++; continue; }
        if (ist_ziff(c) || (c == '.' && ist_ziff(src[i + 1]))) {
            int j = i; int flt = 0;
            if (c == '0' && (src[i + 1] == 'x' || src[i + 1] == 'X')) {
                j += 2; uint64_t v = 0;
                while (ist_ziff(src[j]) || ((src[j] | 32) >= 'a' && (src[j] | 32) <= 'f')) { int d = ist_ziff(src[j]) ? src[j] - '0' : (src[j] | 32) - 'a' + 10; v = v * 16 + (uint64_t)d; j++; }
                if (src[j] == 'u' || src[j] == 'U') { k->isu = 1; j++; }
                k->k = T_INT; k->iv = (uint32_t)v; k->f = (float)v; i = j; n++; continue;
            }
            int s0 = j;
            double v = 0; uint64_t iv = 0; while (ist_ziff(src[j])) { v = v * 10 + (src[j] - '0'); iv = iv * 10 + (uint64_t)(src[j] - '0'); j++; }
            int digits_end = j;
            if (src[j] == '.') { flt = 1; j++; double sc = 0.1; while (ist_ziff(src[j])) { v += (src[j++] - '0') * sc; sc *= 0.1; } }
            if ((src[j] == 'e' || src[j] == 'E') && (ist_ziff(src[j + 1]) || ((src[j + 1] == '-' || src[j + 1] == '+') && ist_ziff(src[j + 2])))) {
                flt = 1; j++; int neg = 0; if (src[j] == '-') { neg = 1; j++; } else if (src[j] == '+') j++;
                int e = 0; while (ist_ziff(src[j])) e = e * 10 + (src[j++] - '0');
                double sc = 1; for (int q = 0; q < e && q < 80; q++) sc *= 10; v = neg ? v / sc : v * sc;
            }
            if (flt && (src[j] == 'f' || src[j] == 'F')) j++;
            if (!flt) {
                if (src[s0] == '0' && digits_end - s0 > 1) { iv = 0; for (int q = s0; q < digits_end; q++) iv = iv * 8 + (uint64_t)(src[q] - '0'); }   /* Oktal */
                if (src[j] == 'u' || src[j] == 'U') { k->isu = 1; j++; }
                k->iv = (uint32_t)iv;
            }
            k->k = flt ? T_FLT : T_INT; k->f = (float)v; i = j; n++; continue;
        }
        static const char* const ops3[] = { "<<=", ">>=", 0 };
        static const char* const ops2[] = { "++", "--", "+=", "-=", "*=", "/=", "%=", "==", "!=", "<=", ">=", "&&", "||", "^^", "<<", ">>", "&=", "|=", "^=", 0 };
        int L = 1;
        for (int q = 0; ops3[q]; q++) if (!memcmp(src + i, ops3[q], 3)) L = 3;
        if (L == 1) for (int q = 0; ops2[q]; q++) if (!memcmp(src + i, ops2[q], 2)) L = 2;
        memcpy(k->s, src + i, (size_t)L); k->k = T_OP; i += L; n++;
    }
    t[n].k = T_EOF; t[n].line = line; t[n].s[0] = 0;
    *nt = n; (void)fe;
    return t;
}

/* ═══════════════ Eingebaute Funktionen ═══════════════ */
#define BI_LISTE(X) \
    X(RADIANS, "radians") X(DEGREES, "degrees") X(SIN, "sin") X(COS, "cos") X(TAN, "tan") X(ASIN, "asin") X(ACOS, "acos") X(ATAN, "atan") \
    X(SINH, "sinh") X(COSH, "cosh") X(TANH, "tanh") X(ASINH, "asinh") X(ACOSH, "acosh") X(ATANH, "atanh") \
    X(POW, "pow") X(EXP, "exp") X(LOG, "log") X(EXP2, "exp2") X(LOG2, "log2") X(SQRT, "sqrt") X(INVSQRT, "inversesqrt") \
    X(ABS, "abs") X(SIGN, "sign") X(FLOOR, "floor") X(TRUNC, "trunc") X(ROUND, "round") X(ROUNDEVEN, "roundEven") X(CEIL, "ceil") X(FRACT, "fract") \
    X(MOD, "mod") X(MIN, "min") X(MAX, "max") X(CLAMP, "clamp") X(MIX, "mix") X(STEP, "step") X(SMOOTHSTEP, "smoothstep") X(ISNAN, "isnan") X(ISINF, "isinf") \
    X(F2BI, "floatBitsToInt") X(F2BU, "floatBitsToUint") X(I2BF, "intBitsToFloat") X(U2BF, "uintBitsToFloat") \
    X(PKSN, "packSnorm2x16") X(UPKSN, "unpackSnorm2x16") X(PKUN, "packUnorm2x16") X(UPKUN, "unpackUnorm2x16") X(PKH, "packHalf2x16") X(UPKH, "unpackHalf2x16") \
    X(LENGTH, "length") X(DISTANCE, "distance") X(DOT, "dot") X(CROSS, "cross") X(NORMALIZE, "normalize") X(FACEFORWARD, "faceforward") X(REFLECT, "reflect") X(REFRACT, "refract") \
    X(MATCOMP, "matrixCompMult") X(OUTERPRODUCT, "outerProduct") X(TRANSPOSE, "transpose") X(DETERMINANT, "determinant") X(INVERSE, "inverse") \
    X(LT, "lessThan") X(LE, "lessThanEqual") X(GT, "greaterThan") X(GE, "greaterThanEqual") X(EQ, "equal") X(NE, "notEqual") X(ANY, "any") X(ALL, "all") X(NOT, "not") \
    X(TEXTURE, "texture") X(TEXTUREPROJ, "textureProj") X(TEXTURELOD, "textureLod") X(TEXTUREOFFSET, "textureOffset") X(TEXTUREPROJOFFSET, "textureProjOffset") \
    X(TEXTURELODOFFSET, "textureLodOffset") X(TEXTUREPROJLOD, "textureProjLod") X(TEXTUREPROJLODOFFSET, "textureProjLodOffset") \
    X(TEXELFETCH, "texelFetch") X(TEXELFETCHOFFSET, "texelFetchOffset") X(TEXTUREGRAD, "textureGrad") X(TEXTUREGRADOFFSET, "textureGradOffset") \
    X(TEXTUREPROJGRAD, "textureProjGrad") X(TEXTUREPROJGRADOFFSET, "textureProjGradOffset") X(TEXTURESIZE, "textureSize") \
    X(DFDX, "dFdx") X(DFDY, "dFdy") X(FWIDTH, "fwidth")
enum {
#define X(id, nm) BI_##id,
    BI_LISTE(X)
#undef X
    BI_ANZ
};
static const char* const bi_name[BI_ANZ] = {
#define X(id, nm) nm,
    BI_LISTE(X)
#undef X
};
/* ES-1.00-Namen */
static const struct { const char* n; int id; } bi_alias[] = {
    {"texture2D", BI_TEXTURE}, {"texture2DProj", BI_TEXTUREPROJ}, {"texture2DLod", BI_TEXTURELOD}, {"texture2DProjLod", BI_TEXTUREPROJLOD},
    {"textureCube", BI_TEXTURE}, {"textureCubeLod", BI_TEXTURELOD}, {0, 0}
};
static int bi_suche(const char* name) {
    for (int id = 0; id < BI_ANZ; id++) if (!strcmp(bi_name[id], name)) return id;
    for (int i = 0; bi_alias[i].n; i++) if (!strcmp(bi_alias[i].n, name)) return bi_alias[i].id;
    return -1;
}
static int bi_ist_tex(int id) { return id >= BI_TEXTURE && id <= BI_TEXTURESIZE; }
static int bi_nofold(int id) { return id >= BI_TEXTURE; }

static int gen_f(struct ty t) { return ist_skalar(t) ? t.k == TK_FLOAT : (ist_vek(t) && t.k == TK_VEC); }
static int gen_b(struct ty t) { return ist_skalar(t) ? t.k == TK_BOOL : (ist_vek(t) && t.k == TK_BVEC); }
static int gen_i(struct ty t) { return ist_skalar(t) ? t.k == TK_INT : (ist_vek(t) && t.k == TK_IVEC); }
static int gen_u(struct ty t) { return ist_skalar(t) ? t.k == TK_UINT : (ist_vek(t) && t.k == TK_UVEC); }
static int gen_iu(struct ty t) { return gen_i(t) || gen_u(t); }
static int skal_von(struct ty t, int k) { return ist_skalar(t) && t.k == k; }
static int dim_koord(int dim) { return dim == GLSL_SD_2D ? 2 : dim == GLSL_SD_2DSH ? 3 : dim == GLSL_SD_CUBESH || dim == GLSL_SD_2DARRSH ? 4 : 3; }
static int dim_roh(int dim) { return dim == GLSL_SD_2D || dim == GLSL_SD_2DSH ? 2 : dim == GLSL_SD_2DARR || dim == GLSL_SD_2DARRSH ? 3 : 3; }   /* Texelkoordinaten ohne Vergleichswert */
static int dim_shadow(int dim) { return dim == GLSL_SD_2DSH || dim == GLSL_SD_CUBESH || dim == GLSL_SD_2DARRSH; }
static int dim_off(int dim) { return dim == GLSL_SD_3D ? 3 : (dim == GLSL_SD_CUBE || dim == GLSL_SD_CUBESH) ? 0 : 2; }
static int dim_grad(int dim) { return dim == GLSL_SD_CUBE || dim == GLSL_SD_3D || dim == GLSL_SD_CUBESH ? 3 : 2; }

/* Eigenschaften der Texturfunktionen */
static int tex_hat_lod(int id) { return id == BI_TEXTURELOD || id == BI_TEXTURELODOFFSET || id == BI_TEXTUREPROJLOD || id == BI_TEXTUREPROJLODOFFSET || id == BI_TEXELFETCH || id == BI_TEXELFETCHOFFSET; }
static int tex_hat_off(int id) { return id == BI_TEXTUREOFFSET || id == BI_TEXTUREPROJOFFSET || id == BI_TEXTURELODOFFSET || id == BI_TEXTUREPROJLODOFFSET || id == BI_TEXELFETCHOFFSET || id == BI_TEXTUREGRADOFFSET || id == BI_TEXTUREPROJGRADOFFSET; }
static int tex_hat_grad(int id) { return id == BI_TEXTUREGRAD || id == BI_TEXTUREGRADOFFSET || id == BI_TEXTUREPROJGRAD || id == BI_TEXTUREPROJGRADOFFSET; }
static int tex_ist_proj(int id) { return id == BI_TEXTUREPROJ || id == BI_TEXTUREPROJOFFSET || id == BI_TEXTUREPROJLOD || id == BI_TEXTUREPROJLODOFFSET || id == BI_TEXTUREPROJGRAD || id == BI_TEXTUREPROJGRADOFFSET; }

static int tex_typ(int id, const struct ty* a, int na, struct ty* r) {
    if (na < 1 || a[0].k != TK_SAMP || a[0].arr) return 0;
    int dim = a[0].n, cls = a[0].sid;
    int sh = dim_shadow(dim);
    struct ty res = sh ? mkt(TK_FLOAT, 0) : cls == GLSL_CLS_INT ? mkt(TK_IVEC, 4) : cls == GLSL_CLS_UINT ? mkt(TK_UVEC, 4) : mkt(TK_VEC, 4);
    if (id == BI_TEXTURESIZE) {
        if (na != 2 || !skal_von(a[1], TK_INT)) return 0;
        *r = mkt(TK_IVEC, (dim == GLSL_SD_3D || dim == GLSL_SD_2DARR || dim == GLSL_SD_2DARRSH) ? 3 : 2); return 1;
    }
    if (na < 2) return 0;
    if (id == BI_TEXELFETCH || id == BI_TEXELFETCHOFFSET) {
        if (dim == GLSL_SD_CUBE || dim_shadow(dim)) return 0;
        int cn = dim == GLSL_SD_2D ? 2 : 3;
        if (!(a[1].k == TK_IVEC && a[1].n == cn && !a[1].arr)) return 0;
        if (na < 3 || !skal_von(a[2], TK_INT)) return 0;
        if (id == BI_TEXELFETCH) { if (na != 3) return 0; }
        else { int oc = dim_off(dim); if (na != 4 || !(a[3].k == TK_IVEC && a[3].n == oc && !a[3].arr)) return 0; }
        *r = res; return 1;
    }
    int proj = tex_ist_proj(id);
    if (proj) {
        if (dim == GLSL_SD_2D) { if (!(a[1].k == TK_VEC && !a[1].arr && (a[1].n == 3 || a[1].n == 4))) return 0; }
        else if (dim == GLSL_SD_3D || dim == GLSL_SD_2DSH) { if (!(a[1].k == TK_VEC && a[1].n == 4 && !a[1].arr)) return 0; }
        else return 0;
    } else {
        int cn = dim_koord(dim);
        if (!(a[1].k == TK_VEC && a[1].n == cn && !a[1].arr)) return 0;
    }
    int i = 2;
    if (tex_hat_lod(id)) { if (na <= i || !skal_von(a[i], TK_FLOAT)) return 0; i++; }
    if (tex_hat_grad(id)) { int gn = dim_grad(dim); if (na < i + 2 || !(a[i].k == TK_VEC && a[i].n == gn && !a[i].arr) || !teq(a[i], a[i + 1])) return 0; i += 2; }
    if (tex_hat_off(id)) { int oc = dim_off(dim); if (oc == 0 || na <= i || !(a[i].k == TK_IVEC && a[i].n == oc && !a[i].arr)) return 0; i++; }
    if (id == BI_TEXTURE || id == BI_TEXTUREPROJ || id == BI_TEXTUREOFFSET || id == BI_TEXTUREPROJOFFSET) { if (na == i + 1) { if (!skal_von(a[i], TK_FLOAT)) return 0; i++; } }
    if (na != i) return 0;
    if (dim == GLSL_SD_CUBE || dim == GLSL_SD_CUBESH) { if (tex_hat_off(id)) return 0; }
    *r = res; return 1;
}

static int bi_typ(int id, const struct ty* a, int na, struct ty* r) {
    #define G1(i) (na > i && gen_f(a[i]))
    #define F1() (na == 1 && G1(0))
    if (bi_ist_tex(id)) return tex_typ(id, a, na, r);
    switch (id) {
    case BI_RADIANS: case BI_DEGREES: case BI_SIN: case BI_COS: case BI_TAN: case BI_ASIN: case BI_ACOS:
    case BI_SINH: case BI_COSH: case BI_TANH: case BI_ASINH: case BI_ACOSH: case BI_ATANH:
    case BI_EXP: case BI_LOG: case BI_EXP2: case BI_LOG2: case BI_SQRT: case BI_INVSQRT:
    case BI_FLOOR: case BI_TRUNC: case BI_ROUND: case BI_ROUNDEVEN: case BI_CEIL: case BI_FRACT: case BI_NORMALIZE:
        if (F1()) { *r = a[0]; return 1; } return 0;
    case BI_DFDX: case BI_DFDY: case BI_FWIDTH: if (F1()) { *r = a[0]; return 1; } return 0;
    case BI_ATAN: if (F1()) { *r = a[0]; return 1; } if (na == 2 && G1(0) && teq(a[0], a[1])) { *r = a[0]; return 1; } return 0;
    case BI_POW: if (na == 2 && G1(0) && teq(a[0], a[1])) { *r = a[0]; return 1; } return 0;
    case BI_ABS: case BI_SIGN: if (na == 1 && (gen_f(a[0]) || gen_i(a[0]))) { *r = a[0]; return 1; } return 0;
    case BI_MOD: if (na == 2 && G1(0) && (teq(a[0], a[1]) || skal_von(a[1], TK_FLOAT))) { *r = a[0]; return 1; } return 0;
    case BI_MIN: case BI_MAX:
        if (na == 2 && (gen_f(a[0]) || gen_iu(a[0])) && (teq(a[0], a[1]) || (ist_skalar(a[1]) && a[1].k == tbasis(a[0]) && tbasis(a[0]) == (a[1].k)))) { *r = a[0]; return 1; } return 0;
    case BI_CLAMP:
        if (na == 3 && (gen_f(a[0]) || gen_iu(a[0])) && ((teq(a[0], a[1]) && teq(a[0], a[2])) || (ist_skalar(a[1]) && a[1].k == tbasis(a[0]) && ist_skalar(a[2]) && a[2].k == tbasis(a[0])))) { *r = a[0]; return 1; } return 0;
    case BI_MIX:
        if (na == 3 && G1(0) && teq(a[0], a[1]) && (teq(a[0], a[2]) || skal_von(a[2], TK_FLOAT))) { *r = a[0]; return 1; }
        if (na == 3 && G1(0) && teq(a[0], a[1]) && gen_b(a[2]) && ncomp(a[2]) == ncomp(a[0])) { *r = a[0]; return 1; }
        return 0;
    case BI_STEP: if (na == 2 && G1(1) && (teq(a[0], a[1]) || skal_von(a[0], TK_FLOAT))) { *r = a[1]; return 1; } return 0;
    case BI_SMOOTHSTEP: if (na == 3 && G1(2) && teq(a[0], a[1]) && (teq(a[0], a[2]) || skal_von(a[0], TK_FLOAT))) { *r = a[2]; return 1; } return 0;
    case BI_ISNAN: case BI_ISINF: if (F1()) { *r = vek_von(TK_BOOL, ncomp(a[0])); return 1; } return 0;
    case BI_F2BI: if (F1()) { *r = vek_von(TK_INT, ncomp(a[0])); return 1; } return 0;
    case BI_F2BU: if (F1()) { *r = vek_von(TK_UINT, ncomp(a[0])); return 1; } return 0;
    case BI_I2BF: if (na == 1 && gen_i(a[0])) { *r = vek_von(TK_FLOAT, ncomp(a[0])); return 1; } return 0;
    case BI_U2BF: if (na == 1 && gen_u(a[0])) { *r = vek_von(TK_FLOAT, ncomp(a[0])); return 1; } return 0;
    case BI_PKSN: case BI_PKUN: case BI_PKH: if (na == 1 && a[0].k == TK_VEC && a[0].n == 2 && !a[0].arr) { *r = mkt(TK_UINT, 0); return 1; } return 0;
    case BI_UPKSN: case BI_UPKUN: case BI_UPKH: if (na == 1 && skal_von(a[0], TK_UINT)) { *r = mkt(TK_VEC, 2); return 1; } return 0;
    case BI_LENGTH: if (F1()) { *r = mkt(TK_FLOAT, 0); return 1; } return 0;
    case BI_DISTANCE: case BI_DOT: if (na == 2 && G1(0) && teq(a[0], a[1])) { *r = mkt(TK_FLOAT, 0); return 1; } return 0;
    case BI_CROSS: if (na == 2 && a[0].k == TK_VEC && a[0].n == 3 && teq(a[0], a[1])) { *r = a[0]; return 1; } return 0;
    case BI_FACEFORWARD: if (na == 3 && G1(0) && teq(a[0], a[1]) && teq(a[0], a[2])) { *r = a[0]; return 1; } return 0;
    case BI_REFLECT: if (na == 2 && G1(0) && teq(a[0], a[1])) { *r = a[0]; return 1; } return 0;
    case BI_REFRACT: if (na == 3 && G1(0) && teq(a[0], a[1]) && skal_von(a[2], TK_FLOAT)) { *r = a[0]; return 1; } return 0;
    case BI_MATCOMP: if (na == 2 && ist_mat(a[0]) && teq(a[0], a[1])) { *r = a[0]; return 1; } return 0;
    case BI_OUTERPRODUCT: if (na == 2 && a[0].k == TK_VEC && a[1].k == TK_VEC && !a[0].arr && !a[1].arr) { *r = mkmat(a[1].n, a[0].n); return 1; } return 0;
    case BI_TRANSPOSE: if (na == 1 && ist_mat(a[0])) { *r = mkmat(a[0].sid, a[0].n); return 1; } return 0;
    case BI_DETERMINANT: if (na == 1 && ist_mat(a[0]) && a[0].n == a[0].sid) { *r = mkt(TK_FLOAT, 0); return 1; } return 0;
    case BI_INVERSE: if (na == 1 && ist_mat(a[0]) && a[0].n == a[0].sid) { *r = a[0]; return 1; } return 0;
    case BI_LT: case BI_LE: case BI_GT: case BI_GE: if (na == 2 && ist_vek(a[0]) && a[0].k != TK_BVEC && teq(a[0], a[1])) { *r = mkt(TK_BVEC, a[0].n); return 1; } return 0;
    case BI_EQ: case BI_NE: if (na == 2 && ist_vek(a[0]) && teq(a[0], a[1])) { *r = mkt(TK_BVEC, a[0].n); return 1; } return 0;
    case BI_ANY: case BI_ALL: if (na == 1 && ist_vek(a[0]) && a[0].k == TK_BVEC) { *r = mkt(TK_BOOL, 0); return 1; } return 0;
    case BI_NOT: if (na == 1 && ist_vek(a[0]) && a[0].k == TK_BVEC) { *r = a[0]; return 1; } return 0;
    }
    return 0;
    #undef G1
    #undef F1
}

/* ═══════════════ Interpreter ═══════════════ */
struct ex {
    struct glsl_shader* sh; float* U; float* G; float* L; float* sp; float* splimit; const int* uoff; const struct glsl_tex* tx;
    int discard; int abbruch; long schritte; float rv[1024];
    struct glsl_deriv* dv; int dmode; int dk;
};
#define SCHRITTE_MAX 6000000L
static float g_stapel[1 << 17];
static void ev(struct ex* x, struct node* n, float* out);
static int exec(struct ex* x, struct stmt* s);

#define TMPN(var, cnt, ausweg) float* var = x->sp; if (x->sp + (cnt) + 8 > x->splimit) { x->abbruch = 1; ausweg; } x->sp += (cnt)

static float* vaddr(struct ex* x, struct node* n) { return n->i0 == 0 ? x->U + x->uoff[n->i1] : n->i0 == 1 ? x->G + n->i1 : x->L + n->i1; }
static int ist_lv(const struct node* n) { return n->op == E_VAR || ((n->op == E_INDEX || n->op == E_FIELD || n->op == E_SWIZ) && ist_lv(n->a)); }

static int lval(struct ex* x, struct node* n, float** base, uint8_t* map, int* nm) {
    switch (n->op) {
    case E_VAR: *base = vaddr(x, n); *nm = -1; return 1;
    case E_FIELD: if (!lval(x, n->a, base, map, nm)) return 0; *base += n->i0; *nm = -1; return 1;
    case E_INDEX: {
        if (!lval(x, n->a, base, map, nm)) return 0;
        float iv; ev(x, n->b, &iv); int i = F2I(iv);
        struct ty ta = n->a->t;
        if (ta.arr) { if (i < 0) i = 0; if (i >= ta.arr) i = ta.arr - 1; *base += i * elsize(x->sh, ta); *nm = -1; }
        else if (ta.k == TK_MAT) { if (i < 0) i = 0; if (i >= ta.n) i = ta.n - 1; *base += i * ta.sid; *nm = -1; }
        else { if (i < 0) i = 0; if (i >= ta.n) i = ta.n - 1; map[0] = (uint8_t)(*nm == -1 ? i : map[i]); *nm = 1; }
        return 1;
    }
    case E_SWIZ: {
        if (!lval(x, n->a, base, map, nm)) return 0;
        uint8_t m2[4];
        for (int j = 0; j < n->i0; j++) { int ix = (n->i1 >> (2 * j)) & 3; m2[j] = (uint8_t)(*nm == -1 ? ix : map[ix]); }
        for (int j = 0; j < n->i0; j++) map[j] = m2[j];
        *nm = n->i0; return 1;
    }
    }
    return 0;
}
static void lv_lesen(const float* base, const uint8_t* map, int nm, int size, float* out) { if (nm < 0) memcpy(out, base, (size_t)size * 4); else for (int k = 0; k < nm; k++) out[k] = base[map[k]]; }
static void lv_schreiben(float* base, const uint8_t* map, int nm, int size, const float* v) { if (nm < 0) memcpy(base, v, (size_t)size * 4); else for (int k = 0; k < nm; k++) base[map[k]] = v[k]; }

/* Umwandlung zwischen Grundtypen (bool liegt als 0.0/1.0 vor, int/uint als Bitmuster) */
static int32_t f2i_sat(float v) { if (v != v) return 0; if (v >= 2147483648.0f) return 2147483647; if (v <= -2147483648.0f) return (int32_t)0x80000000; return (int32_t)v; }
static uint32_t f2u_sat(float v) { if (v != v || v <= 0) return 0; if (v >= 4294967296.0f) return 0xFFFFFFFFu; return (uint32_t)v; }
static float konvert(int von, int nach, float v) {
    if (von == nach) return v;
    switch (nach) {
    case TK_FLOAT: return von == TK_INT ? (float)F2I(v) : von == TK_UINT ? (float)F2U(v) : (v != 0 ? 1.0f : 0.0f);
    case TK_INT: return von == TK_FLOAT ? I2F(f2i_sat(v)) : von == TK_UINT ? v : I2F(v != 0 ? 1 : 0);
    case TK_UINT: return von == TK_FLOAT ? U2F(f2u_sat(v)) : von == TK_INT ? v : I2F(v != 0 ? 1 : 0);
    case TK_BOOL: return (von == TK_FLOAT ? v != 0 : F2I(v) != 0) ? 1.0f : 0.0f;
    }
    return v;
}

static void binaer(struct ex* x, int op, struct ty ta, struct ty tb, struct ty tr, const float* A, const float* B, float* O) {
    int na = tsize(x->sh, ta), nb = tsize(x->sh, tb);
    if (op >= B_LT) {
        if (op == B_EQ || op == B_NE) {
            int fl = ta.k != TK_STRUCT && ta.k != TK_SAMP && tbasis(ta) == TK_FLOAT; int gl = 1;
            for (int i = 0; i < na; i++) if (fl ? A[i] != B[i] : F2I(A[i]) != F2I(B[i])) { gl = 0; break; }
            O[0] = (op == B_EQ) == gl ? 1.0f : 0.0f; return;
        }
        if (op <= B_GE) {
            int r;
            if (ta.k == TK_INT) { int32_t p = F2I(A[0]), q = F2I(B[0]); r = op == B_LT ? p < q : op == B_GT ? p > q : op == B_LE ? p <= q : p >= q; }
            else if (ta.k == TK_UINT) { uint32_t p = F2U(A[0]), q = F2U(B[0]); r = op == B_LT ? p < q : op == B_GT ? p > q : op == B_LE ? p <= q : p >= q; }
            else r = op == B_LT ? A[0] < B[0] : op == B_GT ? A[0] > B[0] : op == B_LE ? A[0] <= B[0] : A[0] >= B[0];
            O[0] = r ? 1.0f : 0.0f; return;
        }
        if (op == B_AND) O[0] = (A[0] != 0) && (B[0] != 0); else if (op == B_OR) O[0] = (A[0] != 0) || (B[0] != 0); else O[0] = (A[0] != 0) != (B[0] != 0);
        return;
    }
    int ba = tbasis(tr);
    if (op == B_MUL && ist_mat(ta) && ist_mat(tb)) {
        int ca = ta.n, ra = ta.sid, cb = tb.n; float T[16];
        for (int c = 0; c < cb; c++) for (int r = 0; r < ra; r++) { float s = 0; for (int k = 0; k < ca; k++) s += A[k * ra + r] * B[c * ca + k]; T[c * ra + r] = s; }
        memcpy(O, T, (size_t)cb * ra * 4); return;
    }
    if (op == B_MUL && ist_mat(ta) && ist_vek(tb)) {
        int ca = ta.n, ra = ta.sid; float T[4];
        for (int r = 0; r < ra; r++) { float s = 0; for (int c = 0; c < ca; c++) s += A[c * ra + r] * B[c]; T[r] = s; }
        memcpy(O, T, (size_t)ra * 4); return;
    }
    if (op == B_MUL && ist_vek(ta) && ist_mat(tb)) {
        int cb = tb.n, rb = tb.sid; float T[4];
        for (int c = 0; c < cb; c++) { float s = 0; for (int r = 0; r < rb; r++) s += A[r] * B[c * rb + r]; T[c] = s; }
        memcpy(O, T, (size_t)cb * 4); return;
    }
    int n = na > nb ? na : nb;
    if (ba == TK_INT || ba == TK_UINT) {
        int sg = ba == TK_INT;
        for (int i = 0; i < n; i++) {
            uint32_t a = F2U(A[na == 1 ? 0 : i]), b = F2U(B[nb == 1 ? 0 : i]), r = 0; int32_t sa = (int32_t)a, sb = (int32_t)b;
            switch (op) {
            case B_ADD: r = a + b; break; case B_SUB: r = a - b; break; case B_MUL: r = a * b; break;
            case B_DIV: if (b == 0) r = 0xFFFFFFFFu; else if (sg) r = sb == -1 ? 0u - a : (uint32_t)(sa / sb); else r = a / b; break;
            case B_MOD: if (b == 0) r = 0; else if (sg) r = sb == -1 ? 0 : (uint32_t)(sa % sb); else r = a % b; break;
            case B_SHL: r = a << (b & 31); break;
            case B_SHR: r = sg ? (uint32_t)(sa >> (b & 31)) : a >> (b & 31); break;
            case B_BAND: r = a & b; break; case B_BOR: r = a | b; break; case B_BXOR: r = a ^ b; break;
            }
            O[i] = U2F(r);
        }
        return;
    }
    for (int i = 0; i < n; i++) {
        float a = A[na == 1 ? 0 : i], b = B[nb == 1 ? 0 : i], r = 0;
        switch (op) { case B_ADD: r = a + b; break; case B_SUB: r = a - b; break; case B_MUL: r = a * b; break; default: r = a / b; break; }
        O[i] = r;
    }
}

static float f_sign(float v) { return v > 0 ? 1.0f : v < 0 ? -1.0f : 0.0f; }
static float rund(float v) { return v < 0 ? -gm_floor(-v + 0.5f) : gm_floor(v + 0.5f); }
static float rund_gerade(float v) {
    float f = gm_floor(v), d = v - f;
    if (d < 0.5f) return f; if (d > 0.5f) return f + 1;
    return ((long long)f & 1) ? f + 1 : f;
}
static float trunc_f(float v) { if (v > 8388608.0f || v < -8388608.0f) return v; return (float)(int)v; }

/* Gauss-Jordan in double: det und Inverse (n <= 4); M spaltenweise */
static double mat_det_inv(int n, const float* M, float* inv) {
    double a[4][8]; double det = 1;
    for (int r = 0; r < n; r++) for (int c = 0; c < n; c++) { a[r][c] = M[c * n + r]; a[r][n + c] = r == c; }
    for (int c = 0; c < n; c++) {
        int p = c; for (int r = c + 1; r < n; r++) if ((a[r][c] < 0 ? -a[r][c] : a[r][c]) > (a[p][c] < 0 ? -a[p][c] : a[p][c])) p = r;
        if (a[p][c] == 0) { det = 0; break; }
        if (p != c) { for (int k = 0; k < 2 * n; k++) { double t = a[p][k]; a[p][k] = a[c][k]; a[c][k] = t; } det = -det; }
        det *= a[c][c]; double iv = 1.0 / a[c][c];
        for (int k = 0; k < 2 * n; k++) a[c][k] *= iv;
        for (int r = 0; r < n; r++) if (r != c) { double f = a[r][c]; if (f != 0) for (int k = 0; k < 2 * n; k++) a[r][k] -= f * a[c][k]; }
    }
    if (inv) for (int r = 0; r < n; r++) for (int c = 0; c < n; c++) inv[c * n + r] = det == 0 ? 0.0f : (float)a[r][n + c];
    return det;
}

static int vgl(int basis, float a, float b, int op) {      /* 0 lt, 1 le, 2 gt, 3 ge, 4 eq, 5 ne */
    if (basis == TK_INT) { int32_t p = F2I(a), q = F2I(b); return op == 0 ? p < q : op == 1 ? p <= q : op == 2 ? p > q : op == 3 ? p >= q : op == 4 ? p == q : p != q; }
    if (basis == TK_UINT) { uint32_t p = F2U(a), q = F2U(b); return op == 0 ? p < q : op == 1 ? p <= q : op == 2 ? p > q : op == 3 ? p >= q : op == 4 ? p == q : p != q; }
    if (basis == TK_BOOL) return op == 4 ? a == b : op == 5 ? a != b : 0;
    return op == 0 ? a < b : op == 1 ? a <= b : op == 2 ? a > b : op == 3 ? a >= b : op == 4 ? a == b : a != b;
}

static void tex_auswerten(struct ex* x, struct node* n, float** A, int* N, float* out) {
    int id = n->i0; struct ty st = n->args[0]->t;
    struct glsl_texreq q; memset(&q, 0, sizeof q);
    q.skind = st.n; q.cls = st.sid; q.unit = F2I(A[0][0]);
    float rgba[4] = { 0, 0, 0, 1 };
    if (q.cls != GLSL_CLS_FLOAT) { rgba[0] = rgba[1] = rgba[2] = 0; rgba[3] = I2F(1); }
    int sh = dim_shadow(q.skind);
    if (id == BI_TEXTURESIZE) {
        int sz[3] = { 0, 0, 0 };
        if (x->tx && x->tx->size) x->tx->size(x->tx->ud, q.skind, q.unit, F2I(A[1][0]), sz);
        int cnt = n->t.n; for (int i = 0; i < cnt; i++) out[i] = I2F(sz[i]);
        return;
    }
    int ai = 2;
    if (id == BI_TEXELFETCH || id == BI_TEXELFETCHOFFSET) {
        q.fetch = 1; int cn = N[1]; for (int i = 0; i < cn && i < 3; i++) q.ic[i] = F2I(A[1][i]);
        q.ilod = F2I(A[2][0]);
        if (id == BI_TEXELFETCHOFFSET) { int oc = N[3]; for (int i = 0; i < oc && i < 3; i++) q.off[i] = F2I(A[3][i]); }
    } else {
        const float* P = A[1]; int pn = N[1];
        if (tex_ist_proj(id)) {
            float w = P[pn - 1]; float iw = w != 0 ? 1.0f / w : 0.0f;
            if (q.skind == GLSL_SD_3D) { q.c[0] = P[0] * iw; q.c[1] = P[1] * iw; q.c[2] = P[2] * iw; }
            else { q.c[0] = P[0] * iw; q.c[1] = P[1] * iw; if (sh) q.dref = P[2] * iw; }
        } else if (sh) {
            if (q.skind == GLSL_SD_2DSH) { q.c[0] = P[0]; q.c[1] = P[1]; q.dref = P[2]; }
            else { q.c[0] = P[0]; q.c[1] = P[1]; q.c[2] = P[2]; q.dref = P[3]; }
        } else { for (int i = 0; i < pn && i < 4; i++) q.c[i] = P[i]; }
        if (tex_hat_lod(id)) { q.lod = A[ai][0]; q.has_lod = 1; ai++; }
        if (tex_hat_grad(id)) { int gn = N[ai]; for (int i = 0; i < gn && i < 3; i++) { q.dx[i] = A[ai][i]; q.dy[i] = A[ai + 1][i]; } q.has_grad = 1; ai += 2; }
        if (tex_hat_off(id)) { int oc = N[ai]; for (int i = 0; i < oc && i < 3; i++) q.off[i] = F2I(A[ai][i]); ai++; }
        if (ai < n->nargs) q.bias = A[ai][0];
    }
    if (id != BI_TEXELFETCH && id != BI_TEXELFETCHOFFSET && !q.has_lod && !q.has_grad && x->dv) {
        /* implizite Ableitung der Koordinate: gleiche Aufzeichnung/Wiedergabe wie dFdx */
        int k = x->dk++;
        if (k < GLSL_DERIV_MAX && x->dmode != 0) {
            if (x->dmode == 1 || x->dmode == 2) { float* d = x->dmode == 1 ? x->dv->x[k] : x->dv->y[k]; for (int i = 0; i < 4; i++) d[i] = q.c[i]; if (k + 1 > x->dv->n) x->dv->n = k + 1; }
            else { for (int i = 0; i < 3; i++) { q.dx[i] = x->dv->x[k][i] - q.c[i]; q.dy[i] = x->dv->y[k][i] - q.c[i]; } q.has_grad = 1; q.implicit = 1; }
        }
    }
    if (x->tx && x->tx->sample) x->tx->sample(x->tx->ud, &q, rgba);
    if (sh) out[0] = rgba[0]; else { out[0] = rgba[0]; out[1] = rgba[1]; out[2] = rgba[2]; out[3] = rgba[3]; }
}

static void ev_builtin(struct ex* x, struct node* n, float* out) {
    float* A[6]; int N[6] = { 0, 0, 0, 0, 0, 0 }; int na = n->nargs > 6 ? 6 : n->nargs;
    for (int i = 0; i < na; i++) {
        N[i] = n->args[i]->sz;
        if (x->sp + N[i] + 8 > x->splimit) { x->abbruch = 1; for (int k = 0; k < n->sz; k++) out[k] = 0; return; }
        A[i] = x->sp; x->sp += N[i]; ev(x, n->args[i], A[i]);
    }
    int id = n->i0, sz = n->sz;
    int nn = N[0];
    int b0 = na > 0 ? tbasis(n->args[0]->t) : TK_FLOAT;
    if (bi_ist_tex(id)) { tex_auswerten(x, n, A, N, out); return; }
    #define M1(expr) do { for (int i = 0; i < nn; i++) { float v = A[0][i]; out[i] = (expr); } return; } while (0)
    switch (id) {
    case BI_RADIANS: M1(v * 0.017453292519943295f);
    case BI_DEGREES: M1(v * 57.29577951308232f);
    case BI_SIN: M1(gm_sin(v)); case BI_COS: M1(gm_cos(v)); case BI_TAN: M1(gm_tan(v));
    case BI_ASIN: M1(gm_asin(v)); case BI_ACOS: M1(gm_acos(v));
    case BI_SINH: M1(gm_sinh(v)); case BI_COSH: M1(gm_cosh(v)); case BI_TANH: M1(gm_tanh(v));
    case BI_ASINH: M1(gm_asinh(v)); case BI_ACOSH: M1(gm_acosh(v)); case BI_ATANH: M1(gm_atanh(v));
    case BI_ATAN: if (n->nargs == 1) M1(gm_atan(v)); else { for (int i = 0; i < nn; i++) out[i] = gm_atan2(A[0][i], A[1][i]); return; }
    case BI_POW: for (int i = 0; i < nn; i++) out[i] = gm_pow(A[0][i], A[1][i]); return;
    case BI_EXP: M1(gm_exp(v)); case BI_LOG: M1(gm_log(v)); case BI_EXP2: M1(gm_exp2(v)); case BI_LOG2: M1(gm_log2(v)); case BI_SQRT: M1(gm_sqrt(v));
    case BI_INVSQRT: M1(({ float s = gm_sqrt(v); s > 0 ? 1.0f / s : 3.4e38f; }));
    case BI_ABS: if (b0 == TK_INT) { for (int i = 0; i < nn; i++) { int32_t v = F2I(A[0][i]); out[i] = I2F(v < 0 ? (int32_t)(0u - (uint32_t)v) : v); } return; } M1(v < 0 ? -v : v);
    case BI_SIGN: if (b0 == TK_INT) { for (int i = 0; i < nn; i++) { int32_t v = F2I(A[0][i]); out[i] = I2F(v > 0 ? 1 : v < 0 ? -1 : 0); } return; } M1(f_sign(v));
    case BI_FLOOR: M1(gm_floor(v)); case BI_CEIL: M1(gm_ceil(v)); case BI_FRACT: M1(gm_fract(v));
    case BI_TRUNC: M1(trunc_f(v)); case BI_ROUND: M1(rund(v)); case BI_ROUNDEVEN: M1(rund_gerade(v));
    case BI_MOD: for (int i = 0; i < nn; i++) { float y = A[1][N[1] == 1 ? 0 : i]; out[i] = A[0][i] - y * gm_floor(A[0][i] / y); } return;
    case BI_MIN: case BI_MAX: {
        int mx = id == BI_MAX;
        for (int i = 0; i < nn; i++) {
            float y = A[1][N[1] == 1 ? 0 : i], v = A[0][i], r;
            if (b0 == TK_INT) { int32_t p = F2I(v), q2 = F2I(y); r = I2F(mx ? (p > q2 ? p : q2) : (p < q2 ? p : q2)); }
            else if (b0 == TK_UINT) { uint32_t p = F2U(v), q2 = F2U(y); r = U2F(mx ? (p > q2 ? p : q2) : (p < q2 ? p : q2)); }
            else r = mx ? (v > y ? v : y) : (v < y ? v : y);
            out[i] = r;
        }
        return;
    }
    case BI_CLAMP:
        for (int i = 0; i < nn; i++) {
            float lo = A[1][N[1] == 1 ? 0 : i], hi = A[2][N[2] == 1 ? 0 : i], v = A[0][i], r;
            if (b0 == TK_INT) { int32_t p = F2I(v), l = F2I(lo), h = F2I(hi); p = p < l ? l : p; r = I2F(p > h ? h : p); }
            else if (b0 == TK_UINT) { uint32_t p = F2U(v), l = F2U(lo), h = F2U(hi); p = p < l ? l : p; r = U2F(p > h ? h : p); }
            else { v = v < lo ? lo : v; r = v > hi ? hi : v; }
            out[i] = r;
        }
        return;
    case BI_MIX:
        if (tbasis(n->args[2]->t) == TK_BOOL) { for (int i = 0; i < nn; i++) out[i] = A[2][i] != 0 ? A[1][i] : A[0][i]; return; }
        for (int i = 0; i < nn; i++) { float t = A[2][N[2] == 1 ? 0 : i]; out[i] = A[0][i] * (1 - t) + A[1][i] * t; } return;
    case BI_STEP: for (int i = 0; i < N[1]; i++) out[i] = A[1][i] < A[0][N[0] == 1 ? 0 : i] ? 0.0f : 1.0f; return;
    case BI_SMOOTHSTEP: for (int i = 0; i < N[2]; i++) { float e0 = A[0][N[0] == 1 ? 0 : i], e1 = A[1][N[0] == 1 ? 0 : i]; float d = e1 - e0; float t = d != 0 ? (A[2][i] - e0) / d : (A[2][i] < e0 ? 0.0f : 1.0f); t = t < 0 ? 0 : t > 1 ? 1 : t; out[i] = t * t * (3 - 2 * t); } return;
    case BI_ISNAN: M1(v != v ? 1.0f : 0.0f);
    case BI_ISINF: M1((v > 3.4028235e38f || v < -3.4028235e38f) ? 1.0f : 0.0f);
    case BI_F2BI: case BI_F2BU: case BI_I2BF: case BI_U2BF: for (int i = 0; i < nn; i++) out[i] = A[0][i]; return;
    case BI_PKSN: case BI_PKUN: {
        uint32_t r = 0;
        for (int i = 0; i < 2; i++) {
            float v = A[0][i]; uint32_t h;
            if (id == BI_PKSN) { v = v < -1 ? -1 : v > 1 ? 1 : v; h = (uint32_t)(int32_t)rund(v * 32767.0f) & 0xFFFF; }
            else { v = v < 0 ? 0 : v > 1 ? 1 : v; h = (uint32_t)rund(v * 65535.0f) & 0xFFFF; }
            r |= h << (16 * i);
        }
        out[0] = U2F(r); return;
    }
    case BI_PKH: { uint32_t r = (uint32_t)gm_f2h(A[0][0]) | ((uint32_t)gm_f2h(A[0][1]) << 16); out[0] = U2F(r); return; }
    case BI_UPKSN: { uint32_t u = F2U(A[0][0]); for (int i = 0; i < 2; i++) { int16_t h = (int16_t)((u >> (16 * i)) & 0xFFFF); float v = (float)h / 32767.0f; out[i] = v < -1 ? -1 : v > 1 ? 1 : v; } return; }
    case BI_UPKUN: { uint32_t u = F2U(A[0][0]); for (int i = 0; i < 2; i++) out[i] = (float)((u >> (16 * i)) & 0xFFFF) / 65535.0f; return; }
    case BI_UPKH: { uint32_t u = F2U(A[0][0]); out[0] = gm_h2f((uint16_t)(u & 0xFFFF)); out[1] = gm_h2f((uint16_t)(u >> 16)); return; }
    case BI_LENGTH: { float s = 0; for (int i = 0; i < nn; i++) s += A[0][i] * A[0][i]; out[0] = gm_sqrt(s); return; }
    case BI_DISTANCE: { float s = 0; for (int i = 0; i < nn; i++) { float d = A[0][i] - A[1][i]; s += d * d; } out[0] = gm_sqrt(s); return; }
    case BI_DOT: { float s = 0; for (int i = 0; i < nn; i++) s += A[0][i] * A[1][i]; out[0] = s; return; }
    case BI_CROSS: { float c0 = A[0][1] * A[1][2] - A[0][2] * A[1][1], c1 = A[0][2] * A[1][0] - A[0][0] * A[1][2], c2 = A[0][0] * A[1][1] - A[0][1] * A[1][0]; out[0] = c0; out[1] = c1; out[2] = c2; return; }
    case BI_NORMALIZE: { float s = 0; for (int i = 0; i < nn; i++) s += A[0][i] * A[0][i]; s = gm_sqrt(s); float inv = s > 0 ? 1.0f / s : 0; for (int i = 0; i < nn; i++) out[i] = A[0][i] * inv; return; }
    case BI_FACEFORWARD: { float d = 0; for (int i = 0; i < nn; i++) d += A[2][i] * A[1][i]; for (int i = 0; i < nn; i++) out[i] = d < 0 ? A[0][i] : -A[0][i]; return; }
    case BI_REFLECT: { float d = 0; for (int i = 0; i < nn; i++) d += A[1][i] * A[0][i]; for (int i = 0; i < nn; i++) out[i] = A[0][i] - 2 * d * A[1][i]; return; }
    case BI_REFRACT: { float d = 0; for (int i = 0; i < nn; i++) d += A[1][i] * A[0][i]; float eta = A[2][0]; float k = 1 - eta * eta * (1 - d * d);
        if (k < 0) for (int i = 0; i < nn; i++) out[i] = 0; else { float s = eta * d + gm_sqrt(k); for (int i = 0; i < nn; i++) out[i] = eta * A[0][i] - s * A[1][i]; } return; }
    case BI_MATCOMP: for (int i = 0; i < nn; i++) out[i] = A[0][i] * A[1][i]; return;
    case BI_OUTERPRODUCT: { int m = N[0], k = N[1]; for (int j = 0; j < k; j++) for (int i = 0; i < m; i++) out[j * m + i] = A[0][i] * A[1][j]; return; }
    case BI_TRANSPOSE: { struct ty t = n->args[0]->t; int c = t.n, r = t.sid; for (int i = 0; i < c; i++) for (int j = 0; j < r; j++) out[j * c + i] = A[0][i * r + j]; return; }
    case BI_DETERMINANT: { struct ty t = n->args[0]->t; out[0] = (float)mat_det_inv(t.n, A[0], 0); return; }
    case BI_INVERSE: { struct ty t = n->args[0]->t; float tmp[16]; mat_det_inv(t.n, A[0], tmp); memcpy(out, tmp, (size_t)t.n * t.n * 4); return; }
    case BI_LT: case BI_LE: case BI_GT: case BI_GE: case BI_EQ: case BI_NE: {
        int op = id == BI_LT ? 0 : id == BI_LE ? 1 : id == BI_GT ? 2 : id == BI_GE ? 3 : id == BI_EQ ? 4 : 5;
        for (int i = 0; i < nn; i++) out[i] = vgl(b0, A[0][i], A[1][i], op) ? 1.0f : 0.0f; return;
    }
    case BI_ANY: { float r = 0; for (int i = 0; i < nn; i++) if (A[0][i] != 0) r = 1; out[0] = r; return; }
    case BI_ALL: { float r = 1; for (int i = 0; i < nn; i++) if (A[0][i] == 0) r = 0; out[0] = r; return; }
    case BI_NOT: for (int i = 0; i < nn; i++) out[i] = A[0][i] == 0; return;
    case BI_DFDX: case BI_DFDY: case BI_FWIDTH: {
        int k = x->dk++;
        for (int i = 0; i < sz; i++) out[i] = 0;
        if (!x->dv || k >= GLSL_DERIV_MAX || x->dmode == 0) return;
        if (x->dmode == 1 || x->dmode == 2) { float* d = x->dmode == 1 ? x->dv->x[k] : x->dv->y[k]; for (int i = 0; i < nn && i < 4; i++) d[i] = A[0][i]; if (k + 1 > x->dv->n) x->dv->n = k + 1; return; }
        for (int i = 0; i < nn && i < 4; i++) {
            float ddx = x->dv->x[k][i] - A[0][i], ddy = x->dv->y[k][i] - A[0][i];
            out[i] = id == BI_DFDX ? ddx : id == BI_DFDY ? ddy : (ddx < 0 ? -ddx : ddx) + (ddy < 0 ? -ddy : ddy);
        }
        return;
    }
    default: break;
    }
    #undef M1
    for (int i = 0; i < sz; i++) out[i] = 0;
}

static void ev_i(struct ex* x, struct node* n, float* out) {
    switch (n->op) {
    case E_CONST: memcpy(out, n->cv, (size_t)n->sz * 4); return;
    case E_VAR: memcpy(out, vaddr(x, n), (size_t)n->sz * 4); return;
    case E_NEG: {
        ev(x, n->a, out); int b = tbasis(n->t);
        if (b == TK_INT || b == TK_UINT) for (int i = 0; i < n->sz; i++) out[i] = U2F(0u - F2U(out[i]));
        else for (int i = 0; i < n->sz; i++) out[i] = -out[i];
        return;
    }
    case E_NOT: { float v; ev(x, n->a, &v); out[0] = v == 0; return; }
    case E_BNOT: { ev(x, n->a, out); for (int i = 0; i < n->sz; i++) out[i] = U2F(~F2U(out[i])); return; }
    case E_BIN: {
        if (n->i0 == B_AND || n->i0 == B_OR) {
            float a; ev(x, n->a, &a);
            if (n->i0 == B_AND && a == 0) { out[0] = 0; return; }
            if (n->i0 == B_OR && a != 0) { out[0] = 1; return; }
            float b; ev(x, n->b, &b); out[0] = b != 0; return;
        }
        int sa = n->a->sz, sb = n->b->sz, so = n->sz > 16 ? n->sz : 16;
        TMPN(A, sa, { out[0] = 0; return; }); TMPN(B, sb, { out[0] = 0; return; }); TMPN(O, so, { out[0] = 0; return; });
        ev(x, n->a, A); ev(x, n->b, B);
        binaer(x, n->i0, n->a->t, n->b->t, n->t, A, B, O);
        memcpy(out, O, (size_t)n->sz * 4); return;
    }
    case E_SEQ: { TMPN(tmp, n->a->sz, { out[0] = 0; return; }); ev(x, n->a, tmp); ev(x, n->b, out); return; }
    case E_COND: { float c; ev(x, n->a, &c); ev(x, c != 0 ? n->b : n->c, out); return; }
    case E_ASSIGN: {
        int sr = n->b->sz;
        TMPN(R, sr, { out[0] = 0; return; });
        ev(x, n->b, R);
        float* base; uint8_t map[4]; int nm;
        if (!lval(x, n->a, &base, map, &nm)) { memcpy(out, R, (size_t)n->sz * 4); return; }
        int size = nm < 0 ? n->a->sz : nm;
        if (n->i0 >= 0) {
            TMPN(cur, n->a->sz + 16, { out[0] = 0; return; }); TMPN(res, n->a->sz + 16, { out[0] = 0; return; });
            lv_lesen(base, map, nm, size, cur);
            struct ty ta = nm < 0 ? n->a->t : vek_von(tbasis(n->a->t), nm);
            binaer(x, n->i0, ta, n->b->t, ta, cur, R, res);
            lv_schreiben(base, map, nm, size, res); memcpy(out, res, (size_t)size * 4);
        } else { lv_schreiben(base, map, nm, size, R); memcpy(out, R, (size_t)size * 4); }
        return;
    }
    case E_INC: {
        float* base; uint8_t map[4]; int nm; float cur[16], neu[16];
        if (!lval(x, n->a, &base, map, &nm)) { for (int i = 0; i < n->sz; i++) out[i] = 0; return; }
        int size = nm < 0 ? n->a->sz : nm; lv_lesen(base, map, nm, size, cur);
        int b = tbasis(n->a->t);
        for (int i = 0; i < size; i++) neu[i] = (b == TK_INT || b == TK_UINT) ? U2F(F2U(cur[i]) + (uint32_t)n->i0) : cur[i] + (float)n->i0;
        lv_schreiben(base, map, nm, size, neu);
        memcpy(out, n->i1 ? cur : neu, (size_t)size * 4); return;
    }
    case E_FIELD: {
        if (ist_lv(n->a)) { float* base; uint8_t map[4]; int nm; if (lval(x, n, &base, map, &nm)) { memcpy(out, base, (size_t)n->sz * 4); return; } }
        TMPN(T, n->a->sz, { out[0] = 0; return; }); ev(x, n->a, T); memcpy(out, T + n->i0, (size_t)n->sz * 4); return;
    }
    case E_INDEX: {
        if (ist_lv(n->a)) { float* base; uint8_t map[4]; int nm; if (lval(x, n, &base, map, &nm)) { lv_lesen(base, map, nm, n->sz, out); return; } }
        TMPN(T, n->a->sz, { out[0] = 0; return; }); float iv; ev(x, n->a, T); ev(x, n->b, &iv); int i = F2I(iv); struct ty ta = n->a->t;
        if (ta.arr) { if (i < 0) i = 0; if (i >= ta.arr) i = ta.arr - 1; memcpy(out, T + i * elsize(x->sh, ta), (size_t)n->sz * 4); }
        else if (ta.k == TK_MAT) { if (i < 0) i = 0; if (i >= ta.n) i = ta.n - 1; memcpy(out, T + i * ta.sid, (size_t)ta.sid * 4); }
        else { if (i < 0) i = 0; if (i >= ta.n) i = ta.n - 1; out[0] = T[i]; }
        return;
    }
    case E_SWIZ: {
        float T[16]; ev(x, n->a, T);
        for (int j = 0; j < n->i0; j++) out[j] = T[(n->i1 >> (2 * j)) & 3];
        return;
    }
    case E_BUILTIN: ev_builtin(x, n, out); return;
    case E_CTOR: {
        struct ty t = n->t; int tot = n->sz;
        if (t.k == TK_STRUCT || t.arr) {
            int o = 0;
            for (int i = 0; i < n->nargs; i++) { int s = n->args[i]->sz; if (o + s > tot) break; ev(x, n->args[i], out + o); o += s; }
            return;
        }
        float flat[64]; int fb[64]; int nf = 0;
        for (int i = 0; i < n->nargs; i++) {
            int s = n->args[i]->sz; TMPN(T, s, { for (int k = 0; k < tot; k++) out[k] = 0; return; });
            ev(x, n->args[i], T); int ab = tbasis(n->args[i]->t);
            for (int k = 0; k < s && nf < 64; k++) { flat[nf] = T[k]; fb[nf] = ab; nf++; }
        }
        int bk = tbasis(t);
        if (t.k == TK_MAT) {
            int c = t.n, r = t.sid;
            if (nf == 1 && n->args[0]->t.k != TK_MAT) { float d = konvert(fb[0], TK_FLOAT, flat[0]); for (int i = 0; i < c * r; i++) out[i] = (i % r == i / r) ? d : 0; return; }
            if (n->nargs == 1 && n->args[0]->t.k == TK_MAT) {              /* mat aus mat: oben links, Rest Einheit */
                int sc = n->args[0]->t.n, sr = n->args[0]->t.sid;
                for (int cc = 0; cc < c; cc++) for (int rr = 0; rr < r; rr++) out[cc * r + rr] = (cc < sc && rr < sr) ? flat[cc * sr + rr] : (cc == rr ? 1.0f : 0.0f);
                return;
            }
            for (int i = 0; i < c * r; i++) out[i] = i < nf ? konvert(fb[i], TK_FLOAT, flat[i]) : 0;
            return;
        }
        if (nf == 1 && tot > 1) { for (int i = 0; i < tot; i++) out[i] = konvert(fb[0], bk, flat[0]); return; }
        for (int i = 0; i < tot; i++) out[i] = i < nf ? konvert(fb[i], bk, flat[i]) : 0;
        return;
    }
    case E_CALL: {
        struct fn* f = &x->sh->fn[n->i0];
        float* L2 = x->sp;
        if (x->sp + f->frame + n->sz + 64 > x->splimit || !f->body) { x->abbruch = 1; for (int i = 0; i < n->sz; i++) out[i] = 0; return; }
        x->sp += f->frame; memset(L2, 0, (size_t)f->frame * 4);
        for (int i = 0; i < f->np; i++) if (f->p[i].q != 1) ev(x, n->args[i], L2 + f->p[i].off);
        float* sl = x->L; x->L = L2;
        exec(x, f->body);
        x->L = sl;
        /* Rueckgabewert vor dem Zurueckkopieren sichern: out/inout-Parameter schreiben in den Aufrufer-Rahmen */
        float* rv = x->sp; x->sp += n->sz; memcpy(rv, x->rv, (size_t)(n->sz > 1024 ? 1024 : n->sz) * 4);
        for (int i = 0; i < f->np; i++) if (f->p[i].q != 0) {
            float* base; uint8_t map[4]; int nm; int sz = tsize(x->sh, f->p[i].t);
            if (lval(x, n->args[i], &base, map, &nm)) lv_schreiben(base, map, nm, nm < 0 ? sz : nm, L2 + f->p[i].off);
        }
        x->sp = L2;
        memcpy(out, rv, (size_t)n->sz * 4);
        return;
    }
    }
}
static void ev(struct ex* x, struct node* n, float* out) { float* sv = x->sp; ev_i(x, n, out); x->sp = sv; }

static int exec(struct ex* x, struct stmt* s) {
    for (; s; s = s->next) {
        if (++x->schritte > SCHRITTE_MAX || x->abbruch) { x->abbruch = 1; return 4; }
        float* sv = x->sp;
        switch (s->op) {
        case S_EXPR: { TMPN(T, s->e->sz + 16, return 4); ev(x, s->e, T); break; }
        case S_DECL: {
            float* a = s->space == 1 ? x->G + s->off : x->L + s->off; int sz = tsize(x->sh, s->t);
            if (s->e) { TMPN(T, sz + 16, return 4); ev(x, s->e, T); memcpy(a, T, (size_t)sz * 4); } else memset(a, 0, (size_t)sz * 4);
            break;
        }
        case S_BLOCK: { int r = exec(x, s->s1); if (r) return r; break; }
        case S_IF: { float c; ev(x, s->e, &c); int r = exec(x, c != 0 ? s->s1 : s->s2); if (r) return r; break; }
        case S_FOR: {
            int r = exec(x, s->s3);          /* Anfang */
            if (r) return r;
            for (;;) {
                if (s->e) { float c; ev(x, s->e, &c); if (c == 0) break; }
                r = exec(x, s->s1);
                if (r == 1) break; if (r == 3 || r == 4) return r;
                if (s->e2) { TMPN(T, s->e2->sz + 16, return 4); ev(x, s->e2, T); x->sp = sv; }
                if (++x->schritte > SCHRITTE_MAX) { x->abbruch = 1; return 4; }
            }
            break;
        }
        case S_WHILE: {
            for (;;) {
                float c; ev(x, s->e, &c); if (c == 0) break;
                int r = exec(x, s->s1);
                if (r == 1) break; if (r == 3 || r == 4) return r;
                if (++x->schritte > SCHRITTE_MAX) { x->abbruch = 1; return 4; }
            }
            break;
        }
        case S_DO: {
            for (;;) {
                int r = exec(x, s->s1);
                if (r == 1) break; if (r == 3 || r == 4) return r;
                float c; ev(x, s->e, &c); if (c == 0) break;
                if (++x->schritte > SCHRITTE_MAX) { x->abbruch = 1; return 4; }
            }
            break;
        }
        case S_SWITCH: {
            float c; ev(x, s->e, &c); int32_t v = F2I(c);
            struct stmt* start = 0; struct stmt* def = 0;
            for (struct stmt* q = s->s1; q; q = q->next) { if (q->op == S_CASE && q->off == v && !start) start = q; if (q->op == S_DEFAULT) def = q; }
            if (!start) start = def;
            if (start) { int r = exec(x, start->next); if (r == 2 || r == 3 || r == 4) return r; }
            break;
        }
        case S_CASE: case S_DEFAULT: break;
        case S_RET: if (s->e) { TMPN(T, s->e->sz + 16, return 4); ev(x, s->e, T); memcpy(x->rv, T, (size_t)(s->e->sz > 1024 ? 1024 : s->e->sz) * 4); } return 3;
        case S_BREAK: return 1;
        case S_CONT: return 2;
        case S_DISC: x->discard = 1; return 4;
        }
        x->sp = sv;
    }
    return 0;
}

/* ═══════════════ Parser mit Typpruefung ═══════════════ */
struct pc {
    struct glsl_shader* sh; struct tok* t; int pos, nt; struct fehler* fe; int fail;
    struct sym* sy; int nsy, sycap; int scope[64]; int nscope;
    struct fn* cur; int local_off, in_func; int gnext;
    int cur_flat, cur_loc;
};
static void perr(struct pc* p, const char* msg) { if (p->fail) return; p->fail = 1; p->fe->zeile = p->t[p->pos].line; fehl(p->fe, msg, p->t[p->pos].k == T_EOF ? "<Ende>" : p->t[p->pos].s); }
static struct tok* pk(struct pc* p) { return &p->t[p->pos]; }
static struct tok* pk1(struct pc* p) { return p->t[p->pos].k == T_EOF ? &p->t[p->pos] : &p->t[p->pos + 1]; }
static void adv(struct pc* p) { if (p->t[p->pos].k != T_EOF) p->pos++; }
static int ist_op(struct pc* p, const char* s) { struct tok* t = pk(p); return t->k == T_OP && !strcmp(t->s, s); }
static int ist_kw(struct pc* p, const char* s) { struct tok* t = pk(p); return t->k == T_ID && !strcmp(t->s, s); }
static int nimm_op(struct pc* p, const char* s) { if (ist_op(p, s)) { adv(p); return 1; } return 0; }
static void gcat(char* d, size_t cap, const char* s) { size_t l = 0; while (d[l]) l++; while (*s && l + 1 < cap) d[l++] = *s++; d[l] = 0; }
static void erwarte(struct pc* p, const char* s) { if (!nimm_op(p, s)) { char m[48]; strcpy(m, "'"); gcat(m, sizeof m, s); gcat(m, sizeof m, "' erwartet"); perr(p, m); } }

static struct node* nn(struct pc* p, int op, struct ty t) { struct node* n = (struct node*)ar_alloc(p->sh, sizeof *n); n->op = (uint8_t)op; n->t = t; n->sz = tsize(p->sh, t); return n; }
static struct node* konst(struct pc* p, struct ty t, const float* v) { struct node* n = nn(p, E_CONST, t); n->cv = (float*)ar_alloc(p->sh, (size_t)(n->sz ? n->sz : 1) * 4); for (int i = 0; i < n->sz; i++) n->cv[i] = v[i]; return n; }
static struct node* null_knoten(struct pc* p) { float z = 0; return konst(p, mkt(TK_FLOAT, 0), &z); }

static void scope_auf(struct pc* p) { if (p->nscope < 64) p->scope[p->nscope++] = p->nsy; }
static void scope_zu(struct pc* p) { if (p->nscope > 0) p->nsy = p->scope[--p->nscope]; }
static struct sym* sym_neu(struct pc* p, const char* name) {
    if (p->nsy >= p->sycap) { p->sycap = p->sycap ? p->sycap * 2 : 128; p->sy = (struct sym*)realloc(p->sy, sizeof(struct sym) * (size_t)p->sycap); }
    struct sym* s = &p->sy[p->nsy++]; memset(s, 0, sizeof *s); int i = 0; while (name[i] && i < 39) { s->name[i] = name[i]; i++; } return s;
}
static struct sym* sym_finde(struct pc* p, const char* name) { for (int i = p->nsy - 1; i >= 0; i--) if (!strcmp(p->sy[i].name, name)) return &p->sy[i]; return 0; }

static int ty_wort(struct pc* p, const char* w, struct ty* t) {
    static const struct { const char* n; int k, d, r; } T[] = {
        {"void", TK_VOID, 0, 0}, {"bool", TK_BOOL, 0, 0}, {"int", TK_INT, 0, 0}, {"uint", TK_UINT, 0, 0}, {"float", TK_FLOAT, 0, 0},
        {"vec2", TK_VEC, 2, 0}, {"vec3", TK_VEC, 3, 0}, {"vec4", TK_VEC, 4, 0}, {"bvec2", TK_BVEC, 2, 0}, {"bvec3", TK_BVEC, 3, 0}, {"bvec4", TK_BVEC, 4, 0},
        {"ivec2", TK_IVEC, 2, 0}, {"ivec3", TK_IVEC, 3, 0}, {"ivec4", TK_IVEC, 4, 0}, {"uvec2", TK_UVEC, 2, 0}, {"uvec3", TK_UVEC, 3, 0}, {"uvec4", TK_UVEC, 4, 0},
        {"mat2", TK_MAT, 2, 2}, {"mat3", TK_MAT, 3, 3}, {"mat4", TK_MAT, 4, 4},
        {"mat2x2", TK_MAT, 2, 2}, {"mat2x3", TK_MAT, 2, 3}, {"mat2x4", TK_MAT, 2, 4}, {"mat3x2", TK_MAT, 3, 2}, {"mat3x3", TK_MAT, 3, 3}, {"mat3x4", TK_MAT, 3, 4},
        {"mat4x2", TK_MAT, 4, 2}, {"mat4x3", TK_MAT, 4, 3}, {"mat4x4", TK_MAT, 4, 4},
        {"sampler2D", TK_SAMP, GLSL_SD_2D, 0}, {"samplerCube", TK_SAMP, GLSL_SD_CUBE, 0}, {"sampler3D", TK_SAMP, GLSL_SD_3D, 0}, {"sampler2DArray", TK_SAMP, GLSL_SD_2DARR, 0},
        {"sampler2DShadow", TK_SAMP, GLSL_SD_2DSH, 0}, {"samplerCubeShadow", TK_SAMP, GLSL_SD_CUBESH, 0}, {"sampler2DArrayShadow", TK_SAMP, GLSL_SD_2DARRSH, 0},
        {"isampler2D", TK_SAMP, GLSL_SD_2D, 1}, {"isamplerCube", TK_SAMP, GLSL_SD_CUBE, 1}, {"isampler3D", TK_SAMP, GLSL_SD_3D, 1}, {"isampler2DArray", TK_SAMP, GLSL_SD_2DARR, 1},
        {"usampler2D", TK_SAMP, GLSL_SD_2D, 2}, {"usamplerCube", TK_SAMP, GLSL_SD_CUBE, 2}, {"usampler3D", TK_SAMP, GLSL_SD_3D, 2}, {"usampler2DArray", TK_SAMP, GLSL_SD_2DARR, 2},
        {0, 0, 0, 0} };
    for (int i = 0; T[i].n; i++) if (!strcmp(T[i].n, w)) {
        if (T[i].k == TK_MAT) *t = mkmat(T[i].d, T[i].r);
        else if (T[i].k == TK_SAMP) *t = mksamp(T[i].d, T[i].r);
        else *t = mkt(T[i].k, T[i].d);
        return 1;
    }
    for (int i = 0; i < p->sh->nsd; i++) if (p->sh->sd[i].name[0] && !strcmp(p->sh->sd[i].name, w)) { *t = mkt(TK_STRUCT, 0); t->sid = (uint16_t)i; return 1; }
    return 0;
}
static int ist_prec(const char* s) { return !strcmp(s, "highp") || !strcmp(s, "mediump") || !strcmp(s, "lowp"); }

/* Konstantenfaltung */
static struct node* falten(struct pc* p, struct node* n) {
    if (p->fail) return n;
    int ok = 1;
    if (n->a && n->a->op != E_CONST) ok = 0;
    if (n->b && n->b->op != E_CONST) ok = 0;
    if (n->c && n->c->op != E_CONST) ok = 0;
    for (int i = 0; i < n->nargs; i++) if (n->args[i]->op != E_CONST) ok = 0;
    if (!ok || n->sz > 64) return n;
    if (n->op == E_BUILTIN && bi_nofold(n->i0)) return n;
    struct ex x; memset(&x, 0, sizeof x); x.sh = p->sh;
    float stk[2048]; x.sp = stk; x.splimit = stk + 2048;
    float buf[256]; ev(&x, n, buf);
    if (x.abbruch) return n;
    return konst(p, n->t, buf);
}

static int bin_typ(int op, struct ty a, struct ty b, struct ty* r) {
    if (op < B_LT) {
        if (a.arr || b.arr) return 0;
        int ra = ist_skalar(a) || ist_vek(a) || ist_mat(a), rb = ist_skalar(b) || ist_vek(b) || ist_mat(b);
        if (!ra || !rb) return 0;
        int ba = tbasis(a), bb = tbasis(b);
        if (ba == TK_BOOL || bb == TK_BOOL) return 0;
        if (op >= B_MOD) {                 /* % << >> & | ^ : nur Ganzzahlen */
            if (ba == TK_FLOAT || bb == TK_FLOAT || ist_mat(a) || ist_mat(b)) return 0;
            if (op == B_SHL || op == B_SHR) {
                if (ist_skalar(a)) { if (!ist_skalar(b)) return 0; *r = a; return 1; }
                if (ist_skalar(b) || (ist_vek(b) && b.n == a.n)) { *r = a; return 1; }
                return 0;
            }
            if (ba != bb) return 0;
            if (teq(a, b)) { *r = a; return 1; }
            if (ist_skalar(a)) { *r = b; return 1; }
            if (ist_skalar(b)) { *r = a; return 1; }
            return 0;
        }
        if (ba != bb) return 0;
        if (op == B_MUL && ist_mat(a) && ist_mat(b)) { if (a.n == b.sid) { *r = mkmat(b.n, a.sid); return 1; } return 0; }
        if (teq(a, b)) { *r = a; return 1; }
        if (ist_mat(a) && ist_mat(b)) return 0;
        if (ist_skalar(a)) { *r = b; return 1; }
        if (ist_skalar(b)) { *r = a; return 1; }
        if (op == B_MUL) {
            if (ist_mat(a) && ist_vek(b) && a.n == b.n) { *r = vek_von(TK_FLOAT, a.sid); return 1; }
            if (ist_vek(a) && ist_mat(b) && a.n == b.sid) { *r = vek_von(TK_FLOAT, b.n); return 1; }
        }
        return 0;
    }
    if (op <= B_GE) { if (ist_skalar(a) && ist_skalar(b) && a.k == b.k && a.k != TK_BOOL) { *r = mkt(TK_BOOL, 0); return 1; } return 0; }
    if (op <= B_NE) { if (teq(a, b) && a.k != TK_SAMP && a.k != TK_VOID) { *r = mkt(TK_BOOL, 0); return 1; } return 0; }
    if (ist_skalar(a) && ist_skalar(b) && a.k == TK_BOOL && b.k == TK_BOOL) { *r = mkt(TK_BOOL, 0); return 1; }
    return 0;
}

static struct node* parse_expr(struct pc* p);
static struct node* parse_assign(struct pc* p);

static struct node* swizzle(struct pc* p, struct node* base, const char* name) {
    struct ty tb = base->t;
    int cnt = (int)strlen(name);
    if (cnt < 1 || cnt > 4) { perr(p, "ungueltiger Swizzle"); return base; }
    static const char* const sets[3] = { "xyzw", "rgba", "stpq" };
    int idx[4], set = -1;
    for (int i = 0; i < cnt; i++) {
        int found = -1, fs = -1;
        for (int s = 0; s < 3 && found < 0; s++) for (int k = 0; k < 4; k++) if (sets[s][k] == name[i]) { found = k; fs = s; break; }
        if (found < 0 || (set >= 0 && fs != set) || found >= tb.n) { perr(p, "ungueltiger Swizzle"); return base; }
        set = fs; idx[i] = found;
    }
    struct node* n = nn(p, E_SWIZ, vek_von(tbasis(tb), cnt)); n->a = base; n->i0 = cnt; n->i1 = 0;
    for (int i = 0; i < cnt; i++) n->i1 |= idx[i] << (2 * i);
    return falten(p, n);
}

static struct node* parse_call_args(struct pc* p, struct node*** out, int* na) {
    struct node** a = (struct node**)ar_alloc(p->sh, sizeof(struct node*) * 16); int n = 0;
    if (!ist_op(p, ")")) {
        if (ist_kw(p, "void")) adv(p);
        else do { if (n < 16) a[n++] = parse_assign(p); else { perr(p, "zu viele Argumente"); break; } if (p->fail) break; } while (nimm_op(p, ","));
    }
    erwarte(p, ")");
    *out = a; *na = n; return 0;
}

static struct node* ctor_bauen(struct pc* p, struct ty t, struct node** a, int na) {
    if (na < 1) { perr(p, "Konstruktor ohne Argumente"); return nn(p, E_CTOR, t); }
    if (t.arr < 0) t.arr = (int16_t)na;
    struct node* n = nn(p, E_CTOR, t); n->args = a; n->nargs = na;
    int tot = 0; for (int i = 0; i < na; i++) { struct ty at = a[i]->t; if (at.k == TK_SAMP || at.k == TK_VOID || (at.arr && !t.arr && t.k != TK_STRUCT)) { perr(p, "ungueltiges Konstruktor-Argument"); return n; } tot += a[i]->sz; }
    if (t.arr) {
        struct ty et = t; et.arr = 0;
        if (na != t.arr) { perr(p, "falsche Zahl Elemente im Feld-Konstruktor"); return n; }
        for (int i = 0; i < na; i++) if (!teq(a[i]->t, et)) { perr(p, "falscher Elementtyp im Feld-Konstruktor"); return n; }
    } else if (t.k == TK_STRUCT) {
        struct sdef* sd = &p->sh->sd[t.sid];
        if (na != sd->nf) { perr(p, "falsche Zahl Felder im Konstruktor"); return n; }
        for (int i = 0; i < na; i++) if (!teq(a[i]->t, sd->f[i].t)) { perr(p, "falscher Feldtyp im Konstruktor"); return n; }
    } else if (ist_skalar(t) || ist_vek(t)) {
        int need = ncomp(t);
        if (na > 1 && tot < need) { perr(p, "zu wenige Komponenten im Konstruktor"); return n; }
        if (na == 1 && a[0]->sz < need && a[0]->sz != 1) { perr(p, "zu wenige Komponenten im Konstruktor"); return n; }
    } else if (ist_mat(t)) {
        if (!(na == 1 && (a[0]->sz == 1 || ist_mat(a[0]->t))) && tot < t.n * t.sid) { perr(p, "zu wenige Komponenten im Konstruktor"); return n; }
    }
    return falten(p, n);
}

static int const_int(struct pc* p, struct node* e) {
    if (e->op != E_CONST || !ist_skalar(e->t) || (e->t.k != TK_INT && e->t.k != TK_UINT)) { perr(p, "konstante ganze Zahl erwartet"); return 1; }
    int v = F2I(e->cv[0]); if (v < 1 || v > 1024) { perr(p, "ungueltige Feldgroesse"); return 1; } return v;
}

static struct node* parse_primary(struct pc* p) {
    struct tok* t = pk(p);
    if (t->k == T_INT) { struct node* n; if (t->isu) { float v = U2F(t->iv); n = konst(p, mkt(TK_UINT, 0), &v); } else { float v = I2F((int32_t)t->iv); n = konst(p, mkt(TK_INT, 0), &v); } adv(p); return n; }
    if (t->k == T_FLT) { float v = t->f; adv(p); return konst(p, mkt(TK_FLOAT, 0), &v); }
    if (nimm_op(p, "(")) { struct node* e = parse_expr(p); erwarte(p, ")"); return e; }
    if (t->k != T_ID) { perr(p, "Ausdruck erwartet"); return null_knoten(p); }
    if (!strcmp(t->s, "true") || !strcmp(t->s, "false")) { float v = t->s[0] == 't'; adv(p); return konst(p, mkt(TK_BOOL, 0), &v); }
    char name[24]; strcpy(name, t->s);
    struct ty ty;
    if (ty_wort(p, name, &ty) && ty.k != TK_VOID && !sym_finde(p, name)) {
        adv(p);
        if (ist_op(p, "[")) {
            adv(p); int len = -1;
            if (!ist_op(p, "]")) { struct node* e = parse_expr(p); len = const_int(p, e); }
            erwarte(p, "]"); ty.arr = (int16_t)len;
        }
        if (!ist_op(p, "(")) { perr(p, "Konstruktor erwartet"); return null_knoten(p); }
        adv(p); struct node** a; int na; parse_call_args(p, &a, &na);
        if (p->fail) return null_knoten(p);
        return ctor_bauen(p, ty, a, na);
    }
    adv(p);
    if (ist_op(p, "(")) {
        adv(p); struct node** a; int na; parse_call_args(p, &a, &na);
        if (p->fail) return null_knoten(p);
        /* benutzerdefinierte Funktion */
        for (int i = 0; i < p->sh->nfn; i++) {
            struct fn* f = &p->sh->fn[i];
            if (strcmp(f->name, name) || f->np != na) continue;
            int ok = 1; for (int k = 0; k < na; k++) if (!teq(f->p[k].t, a[k]->t) || (f->p[k].q != 0 && !ist_lv(a[k]))) ok = 0;
            if (!ok) continue;
            struct node* n = nn(p, E_CALL, f->ret); n->i0 = i; n->args = a; n->nargs = na; return n;
        }
        int id = bi_suche(name);
        if (id >= 0) {
            struct ty at[6], r; if (na <= 6) {
                for (int k = 0; k < na; k++) at[k] = a[k]->t;
                if (bi_typ(id, at, na, &r)) {
                    if (id == BI_DFDX || id == BI_DFDY || id == BI_FWIDTH) p->sh->uses_deriv = 1;
                    if (bi_ist_tex(id) && id != BI_TEXTURESIZE && !tex_hat_lod(id) && !tex_hat_grad(id)) p->sh->uses_itex = 1;
                    struct node* n = nn(p, E_BUILTIN, r); n->i0 = id; n->args = a; n->nargs = na; return falten(p, n);
                }
            }
        }
        { char m[64]; strcpy(m, "keine passende Funktion: "); gcat(m, sizeof m, name); perr(p, m); }
        return null_knoten(p);
    }
    struct sym* s = sym_finde(p, name);
    if (!s) { char m[64]; strcpy(m, "nicht deklariert: "); gcat(m, sizeof m, name); p->pos--; perr(p, m); p->pos++; return null_knoten(p); }
    if (s->cv && (s->q == 4)) return konst(p, s->t, s->cv);
    if (!strcmp(name, "gl_FragDepth")) p->sh->writes_depth = 1;
    if (s->alias) {                        /* Mitglied eines Uniform-Blocks ohne Instanznamen */
        struct node* b = nn(p, E_VAR, p->sh->uni[s->off].t); b->i0 = 0; b->i1 = s->off; b->q = 2;
        struct node* f = nn(p, E_FIELD, s->t); f->a = b; f->i0 = s->foff; return f;
    }
    struct node* n = nn(p, E_VAR, s->t); n->i0 = s->space; n->i1 = s->off; n->c = 0;
    n->q = ((s->q == 3 && p->sh->stage == 0) || s->q == 5) ? 0 : s->q;     /* const/uniform/attribute/varying(Fragment): nicht zuweisbar */
    return n;
}

static int schreibbar(const struct node* n) {
    while (n->op == E_INDEX || n->op == E_FIELD || n->op == E_SWIZ) { if (n->op == E_SWIZ) { /* doppelte Komponenten verboten */ int seen = 0; for (int j = 0; j < n->i0; j++) { int k = (n->i1 >> (2 * j)) & 3; if (seen & (1 << k)) return 0; seen |= 1 << k; } } n = n->a; }
    if (n->op != E_VAR) return 0;
    return n->q == 0 && n->i0 != 0;       /* nicht const/uniform/attribute/varying(Fragment) */
}

static struct node* parse_postfix(struct pc* p) {
    struct node* e = parse_primary(p);
    for (;;) {
        if (p->fail) return e;
        if (nimm_op(p, "[")) {
            struct node* i = parse_expr(p); erwarte(p, "]");
            struct ty tb = e->t, r;
            if (!(ist_skalar(i->t) && (i->t.k == TK_INT || i->t.k == TK_UINT))) { perr(p, "Index muss int sein"); return e; }
            if (tb.arr) { r = tb; r.arr = 0; }
            else if (ist_vek(tb)) r = vek_von(tbasis(tb), 1);
            else if (ist_mat(tb)) r = mkt(TK_VEC, tb.sid);
            else { perr(p, "Indexierung nicht moeglich"); return e; }
            struct node* n = nn(p, E_INDEX, r); n->a = e; n->b = i; e = falten(p, n);
            continue;
        }
        if (ist_op(p, ".")) {
            adv(p); struct tok* f = pk(p); if (f->k != T_ID) { perr(p, "Feldname erwartet"); return e; }
            char nm[24]; strcpy(nm, f->s); adv(p);
            if (!strcmp(nm, "length") && ist_op(p, "(")) {
                adv(p); erwarte(p, ")");
                int len;
                if (e->t.arr) len = e->t.arr; else if (ist_vek(e->t)) len = e->t.n; else if (ist_mat(e->t)) len = e->t.n; else { perr(p, "length() nicht anwendbar"); return e; }
                float v = I2F(len); e = konst(p, mkt(TK_INT, 0), &v); continue;
            }
            if (e->t.k == TK_STRUCT && !e->t.arr) {
                struct sdef* sd = &p->sh->sd[e->t.sid]; int fi = -1;
                for (int i = 0; i < sd->nf; i++) if (!strcmp(sd->f[i].name, nm)) fi = i;
                if (fi < 0) { perr(p, "unbekanntes Feld"); return e; }
                struct node* n = nn(p, E_FIELD, sd->f[fi].t); n->a = e; n->i0 = sd->f[fi].off; e = falten(p, n);
            } else if (ist_vek(e->t)) e = swizzle(p, e, nm);
            else { perr(p, "'.' hier nicht moeglich"); return e; }
            continue;
        }
        if (ist_op(p, "++") || ist_op(p, "--")) {
            int d = pk(p)->s[0] == '+' ? 1 : -1; adv(p);
            if (!schreibbar(e) || tbasis(e->t) == TK_BOOL || !(ist_skalar(e->t) || ist_vek(e->t) || ist_mat(e->t))) { perr(p, "++/-- nicht anwendbar"); return e; }
            struct node* n = nn(p, E_INC, e->t); n->a = e; n->i0 = d; n->i1 = 1; e = n; continue;
        }
        return e;
    }
}
static struct node* parse_unary(struct pc* p) {
    if (ist_op(p, "++") || ist_op(p, "--")) {
        int d = pk(p)->s[0] == '+' ? 1 : -1; adv(p); struct node* e = parse_unary(p);
        if (!schreibbar(e) || tbasis(e->t) == TK_BOOL) { perr(p, "++/-- nicht anwendbar"); return e; }
        struct node* n = nn(p, E_INC, e->t); n->a = e; n->i0 = d; n->i1 = 0; return n;
    }
    if (nimm_op(p, "-")) { struct node* e = parse_unary(p); if (!(ist_skalar(e->t) || ist_vek(e->t) || ist_mat(e->t)) || tbasis(e->t) == TK_BOOL) { perr(p, "unaeres - nicht anwendbar"); return e; } struct node* n = nn(p, E_NEG, e->t); n->a = e; return falten(p, n); }
    if (nimm_op(p, "+")) return parse_unary(p);
    if (nimm_op(p, "~")) { struct node* e = parse_unary(p); if (!ist_ganz(e->t)) { perr(p, "~ braucht int oder uint"); return e; } struct node* n = nn(p, E_BNOT, e->t); n->a = e; return falten(p, n); }
    if (nimm_op(p, "!")) { struct node* e = parse_unary(p); if (!(ist_skalar(e->t) && e->t.k == TK_BOOL)) { perr(p, "! braucht bool"); return e; } struct node* n = nn(p, E_NOT, e->t); n->a = e; return falten(p, n); }
    return parse_postfix(p);
}
static struct node* bin_bauen(struct pc* p, int op, struct node* a, struct node* b) {
    struct ty r;
    if (p->fail) return a;
    if (!bin_typ(op, a->t, b->t, &r)) { perr(p, "Operandentypen passen nicht"); return a; }
    struct node* n = nn(p, E_BIN, r); n->i0 = op; n->a = a; n->b = b; return falten(p, n);
}
static struct node* parse_mul(struct pc* p) {
    struct node* e = parse_unary(p);
    for (;;) { if (nimm_op(p, "*")) e = bin_bauen(p, B_MUL, e, parse_unary(p)); else if (nimm_op(p, "/")) e = bin_bauen(p, B_DIV, e, parse_unary(p)); else if (nimm_op(p, "%")) e = bin_bauen(p, B_MOD, e, parse_unary(p)); else return e; }
}
static struct node* parse_add(struct pc* p) {
    struct node* e = parse_mul(p);
    for (;;) { if (nimm_op(p, "+")) e = bin_bauen(p, B_ADD, e, parse_mul(p)); else if (nimm_op(p, "-")) e = bin_bauen(p, B_SUB, e, parse_mul(p)); else return e; }
}
static struct node* parse_shift(struct pc* p) {
    struct node* e = parse_add(p);
    for (;;) { if (nimm_op(p, "<<")) e = bin_bauen(p, B_SHL, e, parse_add(p)); else if (nimm_op(p, ">>")) e = bin_bauen(p, B_SHR, e, parse_add(p)); else return e; }
}
static struct node* parse_rel(struct pc* p) {
    struct node* e = parse_shift(p);
    for (;;) { if (nimm_op(p, "<=")) e = bin_bauen(p, B_LE, e, parse_shift(p)); else if (nimm_op(p, ">=")) e = bin_bauen(p, B_GE, e, parse_shift(p)); else if (nimm_op(p, "<")) e = bin_bauen(p, B_LT, e, parse_shift(p)); else if (nimm_op(p, ">")) e = bin_bauen(p, B_GT, e, parse_shift(p)); else return e; }
}
static struct node* parse_eq(struct pc* p) {
    struct node* e = parse_rel(p);
    for (;;) { if (nimm_op(p, "==")) e = bin_bauen(p, B_EQ, e, parse_rel(p)); else if (nimm_op(p, "!=")) e = bin_bauen(p, B_NE, e, parse_rel(p)); else return e; }
}
static struct node* parse_band(struct pc* p) { struct node* e = parse_eq(p); while (ist_op(p, "&")) { adv(p); e = bin_bauen(p, B_BAND, e, parse_eq(p)); } return e; }
static struct node* parse_bxor(struct pc* p) { struct node* e = parse_band(p); while (ist_op(p, "^")) { adv(p); e = bin_bauen(p, B_BXOR, e, parse_band(p)); } return e; }
static struct node* parse_bor(struct pc* p) { struct node* e = parse_bxor(p); while (ist_op(p, "|")) { adv(p); e = bin_bauen(p, B_BOR, e, parse_bxor(p)); } return e; }
static struct node* parse_and(struct pc* p) { struct node* e = parse_bor(p); while (nimm_op(p, "&&")) e = bin_bauen(p, B_AND, e, parse_bor(p)); return e; }
static struct node* parse_xor(struct pc* p) { struct node* e = parse_and(p); while (nimm_op(p, "^^")) e = bin_bauen(p, B_XOR, e, parse_and(p)); return e; }
static struct node* parse_or(struct pc* p) { struct node* e = parse_xor(p); while (nimm_op(p, "||")) e = bin_bauen(p, B_OR, e, parse_xor(p)); return e; }
static struct node* parse_cond(struct pc* p) {
    struct node* c = parse_or(p);
    if (!nimm_op(p, "?")) return c;
    struct node* a = parse_expr(p); erwarte(p, ":"); struct node* b = parse_assign(p);
    if (p->fail) return c;
    if (!(ist_skalar(c->t) && c->t.k == TK_BOOL) || !teq(a->t, b->t)) { perr(p, "?: Typen passen nicht"); return c; }
    struct node* n = nn(p, E_COND, a->t); n->a = c; n->b = a; n->c = b; return falten(p, n);
}
static struct node* parse_assign(struct pc* p) {
    struct node* l = parse_cond(p);
    struct tok* t = pk(p);
    if (t->k != T_OP) return l;
    static const struct { const char* s; int op; } AO[] = { {"=", -1}, {"+=", B_ADD}, {"-=", B_SUB}, {"*=", B_MUL}, {"/=", B_DIV}, {"%=", B_MOD}, {"<<=", B_SHL}, {">>=", B_SHR}, {"&=", B_BAND}, {"^=", B_BXOR}, {"|=", B_BOR}, {0, 0} };
    int op = -2;
    for (int i = 0; AO[i].s; i++) if (!strcmp(t->s, AO[i].s)) op = AO[i].op;
    if (op == -2) return l;
    adv(p); struct node* r = parse_assign(p);
    if (p->fail) return l;
    if (!schreibbar(l)) { perr(p, "linke Seite nicht zuweisbar"); return l; }
    if (op == -1) { if (!teq(l->t, r->t)) { perr(p, "Zuweisung: Typen passen nicht"); return l; } }
    else { struct ty rt; if (!bin_typ(op, l->t, r->t, &rt) || !teq(rt, l->t)) { perr(p, "Zuweisung: Operandentypen passen nicht"); return l; } }
    struct node* n = nn(p, E_ASSIGN, l->t); n->a = l; n->b = r; n->i0 = op; return n;
}
static struct node* parse_expr(struct pc* p) {
    struct node* e = parse_assign(p);
    while (!p->fail && nimm_op(p, ",")) { struct node* r = parse_assign(p); struct node* n = nn(p, E_SEQ, r->t); n->a = e; n->b = r; e = n; }
    return e;
}

/* ═══════════════ Anweisungen und Deklarationen ═══════════════ */
static struct stmt* sn(struct pc* p, int op) { struct stmt* s = (struct stmt*)ar_alloc(p->sh, sizeof *s); s->op = (uint8_t)op; return s; }
static struct stmt* parse_stmt(struct pc* p, struct stmt** tail);
static int ist_typanfang(struct pc* p) {
    struct tok* t = pk(p); if (t->k != T_ID) return 0;
    if (!strcmp(t->s, "const") || ist_prec(t->s) || !strcmp(t->s, "struct")) return 1;
    struct ty ty; if (!ty_wort(p, t->s, &ty)) return 0;
    if (sym_finde(p, t->s)) return 0;
    struct tok* n = &p->t[p->pos + 1];
    return n->k == T_ID || (n->k == T_OP && !strcmp(n->s, "["));           /* Typ gefolgt von Name = Deklaration; Typ( = Konstruktor; Typ[ = Feldtyp */
}
static int parse_typ(struct pc* p, struct ty* t) {
    while (pk(p)->k == T_ID && ist_prec(pk(p)->s)) adv(p);
    if (pk(p)->k != T_ID || !ty_wort(p, pk(p)->s, t)) return 0;
    adv(p);
    if (ist_op(p, "[")) { adv(p); struct node* e = parse_expr(p); erwarte(p, "]"); t->arr = (int16_t)const_int(p, e); }
    return 1;
}

/* Deklarationsliste "name[arr] [= init], ...;" ab dem ersten Namen. q: 0 normal, 1 attribute, 2 uniform, 3 varying, 4 const, 5 Fragmentausgabe */
static void deklarationen(struct pc* p, struct ty base, int q, int global, struct stmt** head, struct stmt** tail) {
    *head = *tail = 0;
    do {
        struct tok* nt = pk(p);
        if (nt->k != T_ID) { perr(p, "Name erwartet"); return; }
        char name[40]; int i = 0; while (nt->s[i] && i < 23) { name[i] = nt->s[i]; i++; } name[i] = 0; adv(p);
        struct ty t = base; int unsized = 0;
        if (nimm_op(p, "[")) {
            if (t.arr) { perr(p, "Felder von Feldern nicht unterstuetzt"); return; }
            if (ist_op(p, "]")) unsized = 1; else { struct node* e = parse_expr(p); t.arr = (int16_t)const_int(p, e); }
            erwarte(p, "]");
        }
        if (p->fail) return;
        if (t.k == TK_VOID) { perr(p, "Variable vom Typ void"); return; }
        struct node* init = 0;
        if (nimm_op(p, "=")) {
            init = parse_assign(p);
            if (!p->fail && unsized) { if (init->t.arr && init->t.k == t.k && init->t.n == t.n) t.arr = init->t.arr; else { perr(p, "Feldgroesse unbekannt"); return; } }
            if (!p->fail && !teq(init->t, t)) { perr(p, "Initialisierung: Typen passen nicht"); return; }
        } else if (unsized) { perr(p, "Feldgroesse unbekannt"); return; }
        struct sym* s = sym_neu(p, name); s->t = t; s->q = (uint8_t)q;
        int sz = tsize(p->sh, t);
        if (global) {
            if (q == 2) {
                if (p->sh->nuni >= GLSL_MAX_UNI) { perr(p, "zu viele Uniforms"); return; }
                struct gvar* g = &p->sh->uni[p->sh->nuni]; strcpy(g->name, name); g->t = t; g->off = 0; g->q = 2;
                s->space = 0; s->off = p->sh->nuni++;
                continue;
            }
            s->space = 1; s->off = p->gnext; p->gnext += sz; if (p->gnext > p->sh->gsize) p->sh->gsize = p->gnext;
            if (q == 1) { if (p->sh->stage != 0) { perr(p, "attribute nur im Vertex-Shader"); return; } if (p->sh->natt >= GLSL_MAX_ATTR) { perr(p, "zu viele Attribute"); return; } struct gvar* g = &p->sh->att[p->sh->natt++]; strcpy(g->name, name); g->t = t; g->off = s->off; g->q = 1; g->loc = p->cur_loc; }
            if (q == 3) { if (p->sh->nvar >= GLSL_MAX_VARY) { perr(p, "zu viele Varyings"); return; } struct gvar* g = &p->sh->var[p->sh->nvar++]; strcpy(g->name, name); g->t = t; g->off = s->off; g->q = 3; g->flat = p->cur_flat; }
            if (q == 5) { if (p->sh->nfo >= GLSL_MAX_OUT) { perr(p, "zu viele Ausgaben"); return; } struct gvar* g = &p->sh->fo[p->sh->nfo++]; strcpy(g->name, name); g->t = t; g->off = s->off; g->q = 5; g->loc = p->cur_loc; }
            if (q == 1 || q == 3 || q == 5) continue;
        } else { s->space = 2; s->off = p->local_off; p->local_off += sz; }
        struct stmt* d = sn(p, S_DECL); d->t = t; d->space = s->space; d->off = s->off; d->e = init;
        if (q == 4 && init && init->op == E_CONST && !t.arr) { s->cv = (float*)ar_alloc(p->sh, (size_t)(sz ? sz : 1) * 4); for (int k = 0; k < sz; k++) s->cv[k] = init->cv[k]; }
        if (global) { if (p->sh->ginit_end) p->sh->ginit_end->next = d; else p->sh->ginit = d; p->sh->ginit_end = d; }
        else { if (*tail) (*tail)->next = d; else *head = d; *tail = d; }
    } while (!p->fail && nimm_op(p, ","));
    erwarte(p, ";");
}

static struct stmt* parse_block_body(struct pc* p) {        /* bis zur schliessenden Klammer (Klammer wird verbraucht) */
    struct stmt* head = 0, *tl = 0;
    while (!p->fail && !ist_op(p, "}") && pk(p)->k != T_EOF) {
        struct stmt* t2; struct stmt* s = parse_stmt(p, &t2);
        if (!s) continue;
        if (tl) tl->next = s; else head = s;
        tl = t2;
    }
    erwarte(p, "}");
    return head;
}

static struct stmt* parse_stmt(struct pc* p, struct stmt** tail) {
    struct tok* t = pk(p);
    *tail = 0;
    if (nimm_op(p, ";")) return 0;
    if (nimm_op(p, "{")) {
        struct stmt* s = sn(p, S_BLOCK); scope_auf(p); s->s1 = parse_block_body(p); scope_zu(p); *tail = s; return s;
    }
    if (t->k == T_ID) {
        if (!strcmp(t->s, "if")) {
            adv(p); struct stmt* s = sn(p, S_IF); erwarte(p, "("); s->e = parse_expr(p); erwarte(p, ")");
            if (!p->fail && !(ist_skalar(s->e->t) && s->e->t.k == TK_BOOL)) perr(p, "if braucht bool");
            struct stmt* tt; scope_auf(p); s->s1 = parse_stmt(p, &tt); scope_zu(p);
            if (ist_kw(p, "else")) { adv(p); scope_auf(p); s->s2 = parse_stmt(p, &tt); scope_zu(p); }
            *tail = s; return s;
        }
        if (!strcmp(t->s, "for")) {
            adv(p); struct stmt* s = sn(p, S_FOR); erwarte(p, "("); scope_auf(p);
            struct stmt* tt;
            if (!nimm_op(p, ";")) { s->s3 = parse_stmt(p, &tt); }       /* Deklaration oder Ausdruck inkl. ';' */
            if (!ist_op(p, ";")) { s->e = parse_expr(p); if (!p->fail && !(ist_skalar(s->e->t) && s->e->t.k == TK_BOOL)) perr(p, "for-Bedingung braucht bool"); }
            erwarte(p, ";");
            if (!ist_op(p, ")")) s->e2 = parse_expr(p);
            erwarte(p, ")");
            s->s1 = parse_stmt(p, &tt); scope_zu(p);
            *tail = s; return s;
        }
        if (!strcmp(t->s, "while")) {
            adv(p); struct stmt* s = sn(p, S_WHILE); erwarte(p, "("); scope_auf(p); s->e = parse_expr(p); erwarte(p, ")");
            if (!p->fail && !(ist_skalar(s->e->t) && s->e->t.k == TK_BOOL)) perr(p, "while braucht bool");
            struct stmt* tt; s->s1 = parse_stmt(p, &tt); scope_zu(p); *tail = s; return s;
        }
        if (!strcmp(t->s, "do")) {
            adv(p); struct stmt* s = sn(p, S_DO); struct stmt* tt; scope_auf(p); s->s1 = parse_stmt(p, &tt); scope_zu(p);
            if (!ist_kw(p, "while")) { perr(p, "while erwartet"); return 0; }
            adv(p); erwarte(p, "("); s->e = parse_expr(p); erwarte(p, ")"); erwarte(p, ";"); *tail = s; return s;
        }
        if (!strcmp(t->s, "switch")) {
            adv(p); struct stmt* s = sn(p, S_SWITCH); erwarte(p, "("); s->e = parse_expr(p); erwarte(p, ")");
            if (!p->fail && !(ist_skalar(s->e->t) && (s->e->t.k == TK_INT || s->e->t.k == TK_UINT))) perr(p, "switch braucht int oder uint");
            erwarte(p, "{"); scope_auf(p);
            struct stmt* head = 0, *tl = 0;
            while (!p->fail && !ist_op(p, "}") && pk(p)->k != T_EOF) {
                struct stmt* st = 0; struct stmt* t2 = 0;
                if (ist_kw(p, "case")) {
                    adv(p); struct node* e = parse_expr(p); erwarte(p, ":");
                    if (!p->fail && (e->op != E_CONST || !ist_skalar(e->t) || (e->t.k != TK_INT && e->t.k != TK_UINT))) { perr(p, "case braucht eine ganzzahlige Konstante"); break; }
                    st = sn(p, S_CASE); if (!p->fail) st->off = F2I(e->cv[0]); t2 = st;
                } else if (ist_kw(p, "default")) { adv(p); erwarte(p, ":"); st = sn(p, S_DEFAULT); t2 = st; }
                else st = parse_stmt(p, &t2);
                if (!st) continue;
                if (tl) tl->next = st; else head = st;
                tl = t2;
            }
            scope_zu(p); erwarte(p, "}");
            s->s1 = head; *tail = s; return s;
        }
        if (!strcmp(t->s, "return")) {
            adv(p); struct stmt* s = sn(p, S_RET);
            if (!ist_op(p, ";")) { s->e = parse_expr(p); if (!p->fail && p->cur && !teq(s->e->t, p->cur->ret)) perr(p, "Rueckgabetyp passt nicht"); }
            else if (p->cur && p->cur->ret.k != TK_VOID) perr(p, "Rueckgabewert erwartet");
            erwarte(p, ";"); *tail = s; return s;
        }
        if (!strcmp(t->s, "break")) { adv(p); erwarte(p, ";"); struct stmt* s = sn(p, S_BREAK); *tail = s; return s; }
        if (!strcmp(t->s, "continue")) { adv(p); erwarte(p, ";"); struct stmt* s = sn(p, S_CONT); *tail = s; return s; }
        if (!strcmp(t->s, "discard")) { p->sh->uses_discard = 1; adv(p); erwarte(p, ";"); struct stmt* s = sn(p, S_DISC); *tail = s; return s; }
        if (ist_typanfang(p)) {
            int q = 0;
            if (ist_kw(p, "const")) { q = 4; adv(p); }
            struct ty ty;
            if (!parse_typ(p, &ty)) { perr(p, "Typ erwartet"); return 0; }
            struct stmt *h, *tl; deklarationen(p, ty, q, 0, &h, &tl);
            *tail = tl; return h;
        }
    }
    struct stmt* s = sn(p, S_EXPR); s->e = parse_expr(p); erwarte(p, ";"); *tail = s; return s;
}

/* ═══════════════ Oberste Ebene ═══════════════ */
static void struct_def(struct pc* p, struct ty* out) {
    struct glsl_shader* sh = p->sh;
    if (sh->nsd >= MAXSTRUCT) { perr(p, "zu viele Strukturen"); return; }
    struct sdef* sd = &sh->sd[sh->nsd]; memset(sd, 0, sizeof *sd);
    if (pk(p)->k == T_ID) { { int i = 0; while (pk(p)->s[i] && i < 31) { sd->name[i] = pk(p)->s[i]; i++; } } adv(p); }
    int id = sh->nsd; sh->nsd++;
    erwarte(p, "{");
    while (!p->fail && !ist_op(p, "}") && pk(p)->k != T_EOF) {
        struct ty ft; if (!parse_typ(p, &ft)) { perr(p, "Typ erwartet"); return; }
        do {
            if (pk(p)->k != T_ID) { perr(p, "Feldname erwartet"); return; }
            if (sd->nf >= MAXFELD) { perr(p, "zu viele Felder"); return; }
            struct sfeld* f = &sd->f[sd->nf++]; int i = 0; while (pk(p)->s[i] && i < 31) { f->name[i] = pk(p)->s[i]; i++; } adv(p);
            f->t = ft; if (nimm_op(p, "[")) { struct node* e = parse_expr(p); erwarte(p, "]"); f->t.arr = (int16_t)const_int(p, e); }
            f->off = sd->size; sd->size += tsize(sh, f->t);
        } while (!p->fail && nimm_op(p, ","));
        erwarte(p, ";");
    }
    erwarte(p, "}");
    *out = mkt(TK_STRUCT, 0); out->sid = (uint16_t)id;
}

/* uniform Name { Mitglieder } [instanz]; -- der Block wird als ein zusammenhaengendes Struktur-Uniform gefuehrt */
static void uniform_block(struct pc* p) {
    struct glsl_shader* sh = p->sh;
    char bname[40]; { int i = 0; while (pk(p)->s[i] && i < 39) { bname[i] = pk(p)->s[i]; i++; } bname[i] = 0; } adv(p);
    if (sh->nsd >= MAXSTRUCT || sh->nuni >= GLSL_MAX_UNI || sh->nblk >= GLSL_MAX_BLOCKS) { perr(p, "zu viele Uniform-Bloecke"); return; }
    erwarte(p, "{");
    int id = sh->nsd++; struct sdef* sd = &sh->sd[id]; memset(sd, 0, sizeof *sd);
    while (!p->fail && !ist_op(p, "}") && pk(p)->k != T_EOF) {
        for (;;) {
            if (pk(p)->k == T_ID && (ist_prec(pk(p)->s) || !strcmp(pk(p)->s, "row_major") || !strcmp(pk(p)->s, "column_major"))) adv(p);
            else if (ist_kw(p, "layout")) { adv(p); erwarte(p, "("); while (!p->fail && !ist_op(p, ")") && pk(p)->k != T_EOF) adv(p); erwarte(p, ")"); }
            else break;
        }
        struct ty ft; if (!parse_typ(p, &ft)) { perr(p, "Typ erwartet"); return; }
        do {
            if (pk(p)->k != T_ID) { perr(p, "Feldname erwartet"); return; }
            if (sd->nf >= MAXFELD) { perr(p, "zu viele Felder"); return; }
            struct sfeld* f = &sd->f[sd->nf++]; int i = 0; while (pk(p)->s[i] && i < 31) { f->name[i] = pk(p)->s[i]; i++; } adv(p);
            f->t = ft; if (nimm_op(p, "[")) { struct node* e = parse_expr(p); erwarte(p, "]"); f->t.arr = (int16_t)const_int(p, e); }
            if (f->t.k == TK_SAMP) { perr(p, "Sampler in Uniform-Block nicht erlaubt"); return; }
            f->off = sd->size; sd->size += tsize(sh, f->t);
        } while (!p->fail && nimm_op(p, ","));
        erwarte(p, ";");
    }
    erwarte(p, "}");
    if (p->fail) return;
    struct ty bt = mkt(TK_STRUCT, 0); bt.sid = (uint16_t)id;
    int ui = sh->nuni++;
    struct gvar* g = &sh->uni[ui]; memset(g, 0, sizeof *g); strcpy(g->name, bname); g->t = bt; g->q = 2; g->blk = sh->nblk + 1;
    struct blkdef* bd = &sh->blk[sh->nblk++]; strcpy(bd->name, bname); bd->uni = ui; bd->size = sd->size;
    if (pk(p)->k == T_ID) {
        struct sym* s = sym_neu(p, pk(p)->s); adv(p); s->t = bt; s->q = 2; s->space = 0; s->off = ui;
        if (ist_op(p, "[")) { perr(p, "Block-Felder nicht unterstuetzt"); return; }
    } else {
        for (int i = 0; i < sd->nf; i++) { struct sym* s = sym_neu(p, sd->f[i].name); s->t = sd->f[i].t; s->q = 2; s->space = 0; s->off = ui; s->foff = sd->f[i].off; s->alias = 1; }
    }
    erwarte(p, ";");
}

static void funktion(struct pc* p, struct ty ret, const char* name) {
    struct glsl_shader* sh = p->sh;
    struct fn f; memset(&f, 0, sizeof f); { int i = 0; while (name[i] && i < 39) { f.name[i] = name[i]; i++; } } f.ret = ret;
    if (tsize(sh, ret) > 1024) { perr(p, "Rueckgabewert zu gross"); return; }
    scope_auf(p); p->local_off = 0;
    /* Parameter */
    if (!ist_op(p, ")")) {
        if (ist_kw(p, "void") && p->t[p->pos + 1].k == T_OP && !strcmp(p->t[p->pos + 1].s, ")")) adv(p);
        else do {
            if (f.np >= 16) { perr(p, "zu viele Parameter"); break; }
            int q = 0;
            for (;;) { if (ist_kw(p, "const") || (pk(p)->k == T_ID && ist_prec(pk(p)->s))) adv(p); else if (ist_kw(p, "in")) { adv(p); q = 0; } else if (ist_kw(p, "out")) { adv(p); q = 1; } else if (ist_kw(p, "inout")) { adv(p); q = 2; } else break; }
            struct ty pt; if (!parse_typ(p, &pt)) { perr(p, "Parametertyp erwartet"); break; }
            char pn[40]; pn[0] = 0;
            if (pk(p)->k == T_ID) { int i = 0; while (pk(p)->s[i] && i < 23) { pn[i] = pk(p)->s[i]; i++; } pn[i] = 0; adv(p); }
            if (nimm_op(p, "[")) { struct node* e = parse_expr(p); erwarte(p, "]"); pt.arr = (int16_t)const_int(p, e); }
            f.p[f.np].t = pt; f.p[f.np].q = (uint8_t)q; f.p[f.np].off = p->local_off; p->local_off += tsize(sh, pt);
            if (pn[0]) { struct sym* s = sym_neu(p, pn); s->t = pt; s->space = 2; s->off = f.p[f.np].off; }
            f.np++;
        } while (!p->fail && nimm_op(p, ","));
    }
    erwarte(p, ")");
    if (p->fail) { scope_zu(p); return; }
    /* vorhandene Deklaration suchen */
    int idx = -1;
    for (int i = 0; i < sh->nfn; i++) if (!strcmp(sh->fn[i].name, name) && sh->fn[i].np == f.np) { int ok = 1; for (int k = 0; k < f.np; k++) if (!teq(sh->fn[i].p[k].t, f.p[k].t)) ok = 0; if (ok) idx = i; }
    if (idx < 0) {
        if (sh->nfn >= sh->fcap) { sh->fcap = sh->fcap ? sh->fcap * 2 : 16; sh->fn = (struct fn*)realloc(sh->fn, sizeof(struct fn) * (size_t)sh->fcap); }
        idx = sh->nfn++; sh->fn[idx] = f;
    } else if (sh->fn[idx].definiert && ist_op(p, "{")) { perr(p, "Funktion doppelt definiert"); scope_zu(p); return; }
    if (nimm_op(p, ";")) { scope_zu(p); return; }
    if (!nimm_op(p, "{")) { perr(p, "'{' oder ';' erwartet"); scope_zu(p); return; }
    struct fn* cf = &sh->fn[idx];
    for (int i = 0; i < f.np; i++) cf->p[i] = f.p[i];
    sh->fn[idx].definiert = 1;
    int saved_idx = idx;
    /* Die Funktionsliste kann beim Parsen des Rumpfs wachsen (realloc): per Index arbeiten */
    p->cur = 0; static struct fn tmp_cur; tmp_cur = f; p->cur = &tmp_cur;
    struct stmt* body = parse_block_body(p);
    sh->fn[saved_idx].body = body; sh->fn[saved_idx].frame = p->local_off + 4;
    p->cur = 0;
    scope_zu(p);
}

static void layout_lesen(struct pc* p) {         /* layout( ... ): nur location wird ausgewertet */
    adv(p); erwarte(p, "(");
    while (!p->fail && !ist_op(p, ")") && pk(p)->k != T_EOF) {
        if (ist_kw(p, "location") && pk1(p)->k == T_OP && !strcmp(pk1(p)->s, "=") && p->t[p->pos + 2].k == T_INT) { p->cur_loc = (int)p->t[p->pos + 2].iv; adv(p); adv(p); adv(p); }
        else adv(p);
    }
    erwarte(p, ")");
}

static void oberste_ebene(struct pc* p) {
    while (!p->fail && pk(p)->k != T_EOF) {
        if (nimm_op(p, ";")) continue;
        if (ist_kw(p, "precision")) { while (pk(p)->k != T_EOF && !ist_op(p, ";")) adv(p); adv(p); continue; }
        int q = 0; p->cur_flat = 0; p->cur_loc = -1;
        int st = p->sh->stage;
        for (;;) {
            if (ist_kw(p, "invariant") || ist_kw(p, "smooth") || ist_kw(p, "centroid")) adv(p);
            else if (ist_kw(p, "flat")) { p->cur_flat = 1; adv(p); }
            else if (ist_kw(p, "layout")) layout_lesen(p);
            else if (ist_kw(p, "attribute")) { q = 1; adv(p); } else if (ist_kw(p, "uniform")) { q = 2; adv(p); } else if (ist_kw(p, "varying")) { q = 3; adv(p); }
            else if (ist_kw(p, "in")) { q = st == 0 ? 1 : 3; adv(p); }
            else if (ist_kw(p, "out")) { q = st == 0 ? 3 : 5; adv(p); }
            else if (ist_kw(p, "const")) { q = 4; adv(p); } else if (pk(p)->k == T_ID && ist_prec(pk(p)->s)) adv(p);
            else break;
            if (p->fail) return;
        }
        if (q == 2 && pk(p)->k == T_ID && pk1(p)->k == T_OP && !strcmp(pk1(p)->s, "{") && !ist_kw(p, "struct")) { uniform_block(p); continue; }
        struct ty ty;
        if (ist_kw(p, "struct")) {
            adv(p); struct_def(p, &ty);
            if (p->fail) return;
            if (nimm_op(p, ";")) continue;
        } else if (!parse_typ(p, &ty)) { perr(p, "Deklaration erwartet"); return; }
        if (pk(p)->k == T_ID && p->t[p->pos + 1].k == T_OP && !strcmp(p->t[p->pos + 1].s, "(")) {
            char nm[40]; strcpy(nm, pk(p)->s); adv(p); adv(p);
            funktion(p, ty, nm); continue;
        }
        struct stmt *h, *tl; deklarationen(p, ty, q, 1, &h, &tl);
    }
}

static void eingebaute(struct pc* p, int stage) {
    #define EV(nm, k_, n_, off_, q_) { struct sym* s = sym_neu(p, nm); s->t = mkt(k_, n_); s->space = 1; s->off = off_; s->q = q_; }
    if (stage == 0) {
        EV("gl_Position", TK_VEC, 4, GLSL_G_POSITION, 0); EV("gl_PointSize", TK_FLOAT, 0, GLSL_G_POINTSIZE, 0);
        EV("gl_VertexID", TK_INT, 0, GLSL_G_VERTEXID, 1); EV("gl_InstanceID", TK_INT, 0, GLSL_G_INSTANCEID, 1);
    } else {
        EV("gl_FragCoord", TK_VEC, 4, GLSL_G_FRAGCOORD, 3);
        EV("gl_FrontFacing", TK_BOOL, 0, GLSL_G_FRONT, 3);
        EV("gl_PointCoord", TK_VEC, 2, GLSL_G_POINTCOORD, 3);
        if (p->sh->version < 300) {
            EV("gl_FragColor", TK_VEC, 4, GLSL_G_FRAGCOLOR, 0);
            EV("gl_FragData", TK_VEC, 4, GLSL_G_FRAGCOLOR, 0); p->sy[p->nsy - 1].t.arr = 1;
        } else {
            EV("gl_FragDepth", TK_FLOAT, 0, GLSL_G_FRAGDEPTH, 0);
        }
    }
    #undef EV
    static const struct { const char* n; int v; } K[] = { {"gl_MaxVertexAttribs", 16}, {"gl_MaxVertexUniformVectors", 256}, {"gl_MaxVaryingVectors", 16}, {"gl_MaxVertexOutputVectors", 16},
        {"gl_MaxFragmentInputVectors", 15}, {"gl_MaxVertexTextureImageUnits", 16}, {"gl_MaxCombinedTextureImageUnits", 32}, {"gl_MaxTextureImageUnits", 16}, {"gl_MaxFragmentUniformVectors", 256},
        {"gl_MaxDrawBuffers", 4}, {"gl_MinProgramTexelOffset", -8}, {"gl_MaxProgramTexelOffset", 7}, {0, 0} };
    for (int i = 0; K[i].n; i++) { struct sym* s = sym_neu(p, K[i].n); s->t = mkt(TK_INT, 0); s->q = 4; s->cv = (float*)ar_alloc(p->sh, 4); s->cv[0] = I2F(K[i].v); }
}

struct glsl_shader* glsl_compile(int stage, const char* src, char* log, int loglen) {
    struct fehler fe = { log, loglen, 0, 1 }; if (log && loglen > 0) log[0] = 0;
    int ver = 100;
    char* text = vorverarbeiten(src, &fe, &ver);
    if (!text) return 0;
    int nt; struct tok* toks = lexen(text, &nt, &fe); free(text);
    struct glsl_shader* sh = (struct glsl_shader*)calloc(1, sizeof *sh); sh->stage = stage; sh->main = -1; sh->version = ver;
    sh->gsize = GLSL_G_USER;
    struct pc p; memset(&p, 0, sizeof p); p.sh = sh; p.t = toks; p.nt = nt; p.fe = &fe; p.gnext = GLSL_G_USER; p.cur_loc = -1;
    scope_auf(&p); eingebaute(&p, stage);
    oberste_ebene(&p);
    int ok = !p.fail;
    if (ok) { for (int i = 0; i < sh->nfn; i++) if (!strcmp(sh->fn[i].name, "main") && sh->fn[i].np == 0 && sh->fn[i].definiert) sh->main = i; if (sh->main < 0) { fe.zeile = 1; fehl(&fe, "main fehlt", 0); ok = 0; } }
    free(toks); free(p.sy);
    if (!ok) { glsl_shader_free(sh); return 0; }
    return sh;
}
int glsl_nutzt_discard(const struct glsl_shader* s) { return s->uses_discard; }
int glsl_version(const struct glsl_shader* s) { return s->version; }
void glsl_shader_free(struct glsl_shader* s) {
    if (!s) return;
    for (int i = 0; i < s->narena; i++) free(s->arena[i]);
    free(s->fn); free(s);
}

/* ═══════════════ Binden ═══════════════ */
static int gl_typ_von(struct ty t) {
    switch (t.k) {
    case TK_FLOAT: return GLT_FLOAT; case TK_INT: return GLT_INT; case TK_UINT: return GLT_UINT; case TK_BOOL: return GLT_BOOL;
    case TK_VEC: return t.n == 2 ? GLT_FLOAT_VEC2 : t.n == 3 ? GLT_FLOAT_VEC3 : GLT_FLOAT_VEC4;
    case TK_IVEC: return t.n == 2 ? GLT_INT_VEC2 : t.n == 3 ? GLT_INT_VEC3 : GLT_INT_VEC4;
    case TK_UVEC: return t.n == 2 ? GLT_UINT_VEC2 : t.n == 3 ? GLT_UINT_VEC3 : GLT_UINT_VEC4;
    case TK_BVEC: return t.n == 2 ? GLT_BOOL_VEC2 : t.n == 3 ? GLT_BOOL_VEC3 : GLT_BOOL_VEC4;
    case TK_MAT: {
        static const int M[3][3] = { { GLT_MAT2, GLT_MAT2x3, GLT_MAT2x4 }, { GLT_MAT3x2, GLT_MAT3, GLT_MAT3x4 }, { GLT_MAT4x2, GLT_MAT4x3, GLT_MAT4 } };
        return M[t.n - 2][t.sid - 2];
    }
    case TK_SAMP: {
        static const int S[3][7] = {
            { GLT_SAMPLER2D, GLT_SAMPLERCUBE, GLT_SAMPLER3D, GLT_SAMPLER2D_ARRAY, GLT_SAMPLER2D_SHADOW, GLT_SAMPLERCUBE_SHADOW, GLT_SAMPLER2D_ARRAY_SHADOW },
            { GLT_ISAMPLER2D, GLT_ISAMPLERCUBE, GLT_ISAMPLER3D, GLT_ISAMPLER2D_ARRAY, 0, 0, 0 },
            { GLT_USAMPLER2D, GLT_USAMPLERCUBE, GLT_USAMPLER3D, GLT_USAMPLER2D_ARRAY, 0, 0, 0 } };
        return S[t.sid][t.n];
    }
    }
    return 0;
}
static int cls_von(struct ty t) { int b = tbasis(t); return b == TK_INT ? GLSL_CLS_INT : b == TK_UINT ? GLSL_CLS_UINT : GLSL_CLS_FLOAT; }
static void anhaengen(char* d, int cap, const char* s) { int n = (int)strlen(d); for (int i = 0; s[i] && n < cap - 1; i++) d[n++] = s[i]; d[n] = 0; }
static void zahl_an(char* d, int cap, int v) { char t[12]; int n = 0; if (v == 0) t[n++] = '0'; while (v > 0) { t[n++] = (char)('0' + v % 10); v /= 10; } char o[12]; int k = 0; while (n) o[k++] = t[--n]; o[k] = 0; anhaengen(d, cap, o); }

/* Blattwerte eines Uniforms eintragen (Namen wie in WebGL: a.b, a[0].b, arr) */
static void uni_blaetter(struct glsl_prog* p, struct glsl_shader* sh, const char* name, struct ty t, int off) {
    if (t.arr && t.k == TK_STRUCT) {
        struct ty et = t; et.arr = 0; int es = elsize(sh, et);
        for (int i = 0; i < t.arr; i++) { char nm[56]; strcpy(nm, name); anhaengen(nm, 56, "["); zahl_an(nm, 56, i); anhaengen(nm, 56, "]"); uni_blaetter(p, sh, nm, et, off + i * es); }
        return;
    }
    if (t.k == TK_STRUCT) {
        struct sdef* sd = &sh->sd[t.sid];
        for (int i = 0; i < sd->nf; i++) { char nm[56]; strcpy(nm, name); anhaengen(nm, 56, "."); anhaengen(nm, 56, sd->f[i].name); uni_blaetter(p, sh, nm, sd->f[i].t, off + sd->f[i].off); }
        return;
    }
    if (p->nuni >= GLSL_MAX_UNI) return;
    struct glsl_uni* u = &p->uni[p->nuni++]; memset(u, 0, sizeof *u);
    strcpy(u->name, name); struct ty et = t; et.arr = 0;
    u->gltype = gl_typ_von(et); u->count = t.arr ? t.arr : 1; u->uoff = off; u->ncomp = elsize(sh, et); u->sampler = t.k == TK_SAMP;
}

/* std140-Anordnung eines Uniform-Blocks */
static int rup(int v, int a) { return (v + a - 1) / a * a; }
static int lay_struct(struct glsl_shader* sh, int sid, struct glsl_block* B, int boff, int ubase, const char* prefix);
static void lay_elem(struct glsl_shader* sh, struct ty t, int* al, int* sz) {
    t.arr = 0;
    switch (t.k) {
    case TK_BOOL: case TK_INT: case TK_UINT: case TK_FLOAT: *al = 4; *sz = 4; return;
    case TK_VEC: case TK_IVEC: case TK_UVEC: case TK_BVEC: *al = t.n == 2 ? 8 : 16; *sz = t.n * 4; return;
    case TK_MAT: *al = 16; *sz = t.n * 16; return;
    case TK_STRUCT: *al = 16; *sz = lay_struct(sh, t.sid, 0, 0, 0, ""); return;
    }
    *al = 4; *sz = 0;
}
static int lay_struct(struct glsl_shader* sh, int sid, struct glsl_block* B, int boff, int ubase, const char* prefix) {
    struct sdef* sd = &sh->sd[sid]; int off = 0;
    for (int i = 0; i < sd->nf; i++) {
        struct sfeld* f = &sd->f[i]; struct ty ft = f->t; int al, sz; lay_elem(sh, ft, &al, &sz);
        int stride = sz, total = sz;
        if (ft.arr) { al = rup(al, 16); stride = rup(sz, 16); total = stride * ft.arr; }
        off = rup(off, al);
        if (B) {
            if (ft.k == TK_STRUCT) {
                struct ty et = ft; et.arr = 0; int es = elsize(sh, et);
                for (int e = 0; e < (ft.arr ? ft.arr : 1); e++) {
                    char nm[56]; strcpy(nm, prefix); anhaengen(nm, 56, "."); anhaengen(nm, 56, f->name);
                    if (ft.arr) { anhaengen(nm, 56, "["); zahl_an(nm, 56, e); anhaengen(nm, 56, "]"); }
                    lay_struct(sh, ft.sid, B, boff + off + e * stride, ubase + f->off + e * es, nm);
                }
            } else if (B->nleaf < GLSL_MAX_LEAF) {
                struct glsl_leaf* L = &B->leaf[B->nleaf++]; memset(L, 0, sizeof *L);
                strcpy(L->name, prefix); anhaengen(L->name, 56, "."); anhaengen(L->name, 56, f->name); if (ft.arr) anhaengen(L->name, 56, "[0]");
                struct ty et = ft; et.arr = 0;
                L->gltype = gl_typ_von(et); L->count = ft.arr ? ft.arr : 1; L->boff = boff + off; L->bstride = stride;
                if (et.k == TK_MAT) { L->cols = et.n; L->rows = et.sid; } else { L->cols = 1; L->rows = elsize(sh, et); }
                int b = tbasis(et); L->cls = b == TK_INT ? 1 : b == TK_UINT ? 2 : b == TK_BOOL ? 3 : 0;
                L->uoff = ubase + f->off; L->ncomp = elsize(sh, et);
            }
        }
        off += total;
    }
    return rup(off, 16);
}

struct glsl_prog* glsl_link(struct glsl_shader* vs, struct glsl_shader* fs, int (*attrib_loc)(void*, const char*), void* ud, char* log, int loglen) {
    if (log && loglen > 0) log[0] = 0;
    struct fehler fe = { log, loglen, 0, 1 };
    if (!vs || !fs || vs->stage != 0 || fs->stage != 1) { fehl(&fe, "Vertex- und Fragment-Shader erwartet", 0); return 0; }
    if (vs->version != fs->version) { fehl(&fe, "Vertex- und Fragment-Shader haben verschiedene #version", 0); return 0; }
    struct glsl_prog* p = (struct glsl_prog*)calloc(1, sizeof *p); p->vs = vs; p->fs = fs; p->version = vs->version;
    /* Uniforms zusammenfuehren */
    struct { char name[40]; struct ty t; int off; struct glsl_shader* sh; } blk[GLSL_MAX_UNI * 2]; int nb = 0; int usize = 0;
    for (int st = 0; st < 2; st++) {
        struct glsl_shader* sh = st ? fs : vs; int* uo = st ? p->fs_uoff : p->vs_uoff;
        for (int i = 0; i < sh->nuni; i++) {
            struct gvar* g = &sh->uni[i]; int found = -1;
            for (int b = 0; b < nb; b++) if (!strcmp(blk[b].name, g->name)) found = b;
            if (found >= 0) {
                struct ty a = blk[found].t, b2 = g->t;
                int gleich = teq(a, b2) || (a.k == b2.k && a.n == b2.n && a.arr == b2.arr && a.k != TK_STRUCT) ||
                    (a.k == TK_STRUCT && b2.k == TK_STRUCT && a.arr == b2.arr && blk[found].sh->sd[a.sid].size == sh->sd[b2.sid].size);
                if (!gleich) { fehl(&fe, "Uniform in beiden Shadern mit verschiedenem Typ:", g->name); free(p->U); free(p); return 0; }
                uo[i] = blk[found].off; continue;
            }
            int sz = tsize(sh, g->t);
            blk[nb].t = g->t; strcpy(blk[nb].name, g->name); blk[nb].off = usize; blk[nb].sh = sh; nb++;
            uo[i] = usize;
            if (g->blk) {
                if (p->nblk < GLSL_MAX_BLOCKS) { struct glsl_block* B = &p->blk[p->nblk++]; memset(B, 0, sizeof *B); strcpy(B->name, g->name); B->size = lay_struct(sh, g->t.sid, B, 0, usize, g->name); }
            } else uni_blaetter(p, sh, g->name, g->t, usize);
            usize += sz;
        }
    }
    p->usize = usize; p->U = (float*)calloc((size_t)(usize ? usize : 1), 4);
    /* Attribute */
    int used = 0;
    for (int i = 0; i < vs->natt; i++) {
        struct gvar* g = &vs->att[i]; struct glsl_attr* a = &p->attr[p->nattr++];
        strcpy(a->name, g->name); a->gltype = gl_typ_von(g->t); a->ncomp = elsize(vs, g->t); if (a->ncomp > 4) a->ncomp = 4; a->goff = g->off; a->cls = cls_von(g->t);
        a->loc = g->loc >= 0 ? g->loc : (attrib_loc ? attrib_loc(ud, g->name) : -1);
        if (a->loc >= 0 && a->loc < 32) used |= 1 << a->loc;
    }
    for (int i = 0; i < p->nattr; i++) if (p->attr[i].loc < 0) { int l = 0; while (used & (1 << l)) l++; p->attr[i].loc = l; used |= 1 << l; }
    /* Varyings */
    for (int i = 0; i < fs->nvar; i++) {
        struct gvar* f = &fs->var[i]; int found = -1;
        for (int k = 0; k < vs->nvar; k++) if (!strcmp(vs->var[k].name, f->name)) found = k;
        if (found < 0) continue;
        if (!teq(vs->var[found].t, f->t)) { fehl(&fe, "Varying mit verschiedenem Typ:", f->name); glsl_prog_free(p); return 0; }
        if (p->nvary >= GLSL_MAX_VARY) break;
        struct glsl_vary* v = &p->vary[p->nvary++]; v->vs_off = vs->var[found].off; v->fs_off = f->off; v->size = tsize(fs, f->t); v->flat = f->flat || vs->var[found].flat; p->vary_floats += v->size;
    }
    /* Fragmentausgaben */
    if (fs->version >= 300) {
        int next = 0;
        for (int i = 0; i < fs->nfo && p->nout < GLSL_MAX_OUT; i++) {
            struct gvar* g = &fs->fo[i]; struct ty et = g->t; et.arr = 0;
            struct glsl_fout* o = &p->out[p->nout++]; strcpy(o->name, g->name);
            o->count = g->t.arr ? g->t.arr : 1; o->loc = g->loc >= 0 ? g->loc : next; next = o->loc + o->count;
            o->goff = g->off; o->gltype = gl_typ_von(et); o->ncomp = elsize(fs, et); if (o->ncomp > 4) o->ncomp = 4; o->cls = cls_von(et);
        }
    } else {
        struct glsl_fout* o = &p->out[p->nout++]; strcpy(o->name, "gl_FragColor"); o->loc = 0; o->goff = GLSL_G_FRAGCOLOR; o->gltype = GLT_FLOAT_VEC4; o->ncomp = 4; o->cls = 0; o->count = 1;
    }
    p->fs_itex = fs->uses_itex; p->fs_deriv = fs->uses_deriv; p->fs_depth = fs->writes_depth;
    p->vs_g = vs->gsize; p->fs_g = fs->gsize;
    return p;
}
void glsl_prog_free(struct glsl_prog* p) { if (!p) return; free(p->U); free(p); }

int glsl_vs_ausgabe(const struct glsl_prog* p, const char* name, int* off, int* size, int* gltype) {
    if (!strcmp(name, "gl_Position")) { *off = GLSL_G_POSITION; *size = 4; *gltype = GLT_FLOAT_VEC4; return 1; }
    if (!strcmp(name, "gl_PointSize")) { *off = GLSL_G_POINTSIZE; *size = 1; *gltype = GLT_FLOAT; return 1; }
    const struct glsl_shader* vs = p->vs;
    for (int i = 0; i < vs->nvar; i++) if (!strcmp(vs->var[i].name, name)) {
        struct ty t = vs->var[i].t; struct ty et = t; et.arr = 0;
        *off = vs->var[i].off; *size = tsize((struct glsl_shader*)vs, t); *gltype = gl_typ_von(et); return 1;
    }
    return 0;
}
int glsl_vs_ausgabe_nr(const struct glsl_prog* p, int i, char* name, int* gltype, int* count) {
    const struct glsl_shader* vs = p->vs;
    if (i < 0) return vs->nvar;
    if (i >= vs->nvar) return 0;
    struct ty t = vs->var[i].t; struct ty et = t; et.arr = 0;
    strcpy(name, vs->var[i].name); *gltype = gl_typ_von(et); *count = t.arr ? t.arr : 1; return 1;
}

void glsl_block_laden(struct glsl_prog* p, int bi, const uint8_t* data, unsigned n) {
    if (bi < 0 || bi >= p->nblk) return;
    struct glsl_block* B = &p->blk[bi];
    for (int li = 0; li < B->nleaf; li++) {
        struct glsl_leaf* L = &B->leaf[li];
        for (int e = 0; e < L->count; e++) for (int c = 0; c < L->cols; c++) for (int r = 0; r < L->rows; r++) {
            unsigned bo = (unsigned)(L->boff + e * L->bstride + (L->cols > 1 ? c * 16 : 0) + r * 4);
            uint32_t w = 0; if (data && bo + 4 <= n) memcpy(&w, data + bo, 4);
            int di = L->uoff + e * L->ncomp + c * L->rows + r; if (di < 0 || di >= p->usize) continue;
            p->U[di] = L->cls == 3 ? (w != 0 ? 1.0f : 0.0f) : U2F(w);
        }
    }
}

int glsl_uniform_ort(const struct glsl_prog* p, const char* name) {
    /* "name", "name[0]" oder "name[i]" (Feld) */
    char base[56]; int bl = 0, idx = 0, hat_idx = 0;
    for (; name[bl] && bl < 55; bl++) base[bl] = name[bl];
    base[bl] = 0;
    for (int i = 0; i < p->nuni; i++) {
        const struct glsl_uni* u = &p->uni[i];
        if (!strcmp(u->name, base)) return i * 1024;
    }
    /* Feldzugriff auf ein Uniform-Feld: name[i] */
    int k = bl; if (k > 0 && base[k - 1] == ']') {
        int j = k - 1; while (j > 0 && base[j] != '[') j--;
        if (base[j] == '[') { for (int q = j + 1; q < k - 1; q++) { if (base[q] < '0' || base[q] > '9') return -1; idx = idx * 10 + (base[q] - '0'); } hat_idx = 1; base[j] = 0; }
    }
    if (hat_idx) for (int i = 0; i < p->nuni; i++) { const struct glsl_uni* u = &p->uni[i]; if (!strcmp(u->name, base) && idx < u->count) return i * 1024 + idx; }
    return -1;
}

/* ═══════════════ Ausfuehren ═══════════════ */
static void lauf_vorbereiten(struct ex* x, struct glsl_shader* sh, const struct glsl_prog* p, const int* uoff, float* g, const struct glsl_tex* tx, float* stapel, long nstapel) {
    memset(x, 0, sizeof *x); x->sh = sh; x->U = p->U; x->G = g; x->uoff = uoff; x->tx = tx;
    if (!stapel) { stapel = g_stapel; nstapel = (long)(sizeof g_stapel / sizeof g_stapel[0]); }
    x->sp = stapel; x->splimit = stapel + nstapel;
}
static int lauf_main(struct ex* x) {
    struct glsl_shader* sh = x->sh;
    x->L = x->sp; x->sp += 8;
    exec(x, sh->ginit);
    struct fn* f = &sh->fn[sh->main];
    float* L = x->sp; x->L = L; x->sp += f->frame; memset(L, 0, (size_t)f->frame * 4);
    exec(x, f->body);
    return x->discard || x->abbruch;
}
void glsl_vs_run(const struct glsl_prog* p, const float (*attrs)[4], float* g, const struct glsl_tex* tx, int vertex_id, int instance_id) {
    struct ex x; lauf_vorbereiten(&x, p->vs, p, p->vs_uoff, g, tx, 0, 0);
    for (int i = 0; i < p->nattr; i++) for (int k = 0; k < p->attr[i].ncomp; k++) g[p->attr[i].goff + k] = attrs[i][k];
    g[GLSL_G_VERTEXID] = I2F(vertex_id); g[GLSL_G_INSTANCEID] = I2F(instance_id);
    lauf_main(&x);
}
int glsl_fs_run_st(const struct glsl_prog* p, float* g, const struct glsl_tex* tx, struct glsl_deriv* dv, int dmode, float* stapel, long nstapel) {
    struct ex x; lauf_vorbereiten(&x, p->fs, p, p->fs_uoff, g, tx, stapel, nstapel);
    x.dv = dv; x.dmode = dv ? dmode : 0;
    return lauf_main(&x);
}
int glsl_fs_run(const struct glsl_prog* p, float* g, const struct glsl_tex* tx, struct glsl_deriv* dv, int dmode) {
    struct ex x; lauf_vorbereiten(&x, p->fs, p, p->fs_uoff, g, tx, 0, 0);
    x.dv = dv; x.dmode = dv ? dmode : 0;
    return lauf_main(&x);
}
