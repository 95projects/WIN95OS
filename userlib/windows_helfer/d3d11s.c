/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* w95crt.dll, Direct3D 11: DXBC-Shader-Maschine (Shader Model 4.0 / 4.1 / 5.0 fuer Eckpunkt- und Pixel-Shader).
 * Der Behaelter wird zerlegt (Signaturen, SHDR/SHEX); die Befehle werden einmal vorab entschluesselt und dann interpretiert.
 * Register sind untypisierte 32-Bit-Werte. Nicht unterstuetzt: Geometrie-/Hull-/Domain-/Compute-Shader, UAVs, doppelte Genauigkeit. */
#include "d3d11i.h"

static float f_abs(float x) { return x < 0 ? -x : x; }
static float f_floor(float x) { if (x > 2e9f || x < -2e9f) return x; int i = (int)x; return (float)(i - (x < (float)i)); }
static float f_ceil(float x) { return -f_floor(-x); }
static float f_trunc(float x) { if (x > 2e9f || x < -2e9f) return x; return (float)(int)x; }
static float f_rne(float x) { if (x > 8e6f || x < -8e6f) return x; float f = f_floor(x), d = x - f; if (d < .5f) return f; if (d > .5f) return f + 1; return ((int)f & 1) ? f + 1 : f; }
static float f_exp2(float x) { if (x > 127) return 3.4e38f; if (x < -126) return 0; float fl = f_floor(x), f = x - fl; float p = 1.f + f * (0.6931472f + f * (0.2402265f + f * (0.0555041f + f * (0.0096181f + f * 0.0013333f)))); union { float f; uint32_t u; } c; c.u = (uint32_t)((int)fl + 127) << 23; return p * c.f; }
static float f_log2(float x) { if (x < 0) return 0.f / 0.f; if (x == 0) return -3.4e38f; union { float f; uint32_t u; } c; c.f = x; int e = (int)((c.u >> 23) & 255) - 127; c.u = (c.u & 0x7FFFFF) | 0x3F800000; float m = c.f, t = (m - 1) / (m + 1), t2 = t * t; return e + 2.8853901f * t * (1.f + t2 * (0.33333333f + t2 * (0.2f + t2 * 0.142857f))); }
static float f_sqrt(float x) { if (x <= 0) return 0; union { float f; uint32_t u; } c; c.f = x; c.u = 0x1FBD1DF5 + (c.u >> 1); float r = c.f; r = .5f * (r + x / r); r = .5f * (r + x / r); r = .5f * (r + x / r); return r; }
static float f_sin(float x) { const float P = 3.14159265f; x = x - 2 * P * f_floor((x + P) / (2 * P)); float x2 = x * x; return x * (1 - x2 / 6 * (1 - x2 / 20 * (1 - x2 / 42 * (1 - x2 / 72 * (1 - x2 / 110))))); }
static float f_cos(float x) { return f_sin(x + 1.57079633f); }
static union { float f; uint32_t u; } cv_;
static float U2F(uint32_t u) { cv_.u = u; return cv_.f; }
static uint32_t F2U(float f) { cv_.f = f; return cv_.u; }
static uint32_t f2h(float f) { union { float f; uint32_t u; } c; c.f = f; uint32_t u = c.u, s = (u >> 16) & 0x8000; int e = (int)((u >> 23) & 255) - 127 + 15; uint32_t m = u & 0x7FFFFF;
    if (((u >> 23) & 255) == 255) return s | 0x7C00 | (m ? 0x200 : 0); if (e >= 31) return s | 0x7C00; if (e <= 0) { if (e < -10) return s; m |= 0x800000; int sh = 14 - e; return s | ((m + (1u << (sh - 1))) >> sh); } return s | ((uint32_t)e << 10) | ((m + 0x1000) >> 13); }
static float h2f(uint32_t h) { uint32_t s = (h & 0x8000) << 16, e = (h >> 10) & 31, m = h & 0x3FF; union { float f; uint32_t u; } c;
    if (e == 0) { if (!m) { c.u = s; return c.f; } float v = (float)m / 1024.f * (1.f / 16384.f); return s ? -v : v; } if (e == 31) { c.u = s | 0x7F800000 | (m << 13); return c.f; } c.u = s | ((e + 112) << 23) | (m << 13); return c.f; }

/* ───── Zerlegung ───── */
struct dop { uint8_t type, ncomp, mode, mask, sw[4], nidx, neg, abs, rep[3]; uint32_t idx[3]; struct dop* rel[3]; uint32_t imm[4]; };
struct dinst { uint16_t op; uint8_t sat, test, nop; int8_t off[3]; uint32_t ctl; struct dop o[7]; int tgt, ncase; int* cases; };
static int dec_op(const uint32_t* t, int avail, struct dop* o) {
    memset(o, 0, sizeof *o); if (avail < 1) return 1; uint32_t t0 = t[0]; int n = 1; o->ncomp = (uint8_t)(t0 & 3); o->mode = (uint8_t)((t0 >> 2) & 3);
    if (o->mode == 0) o->mask = (uint8_t)((t0 >> 4) & 15); else if (o->mode == 1) { for (int i = 0; i < 4; i++) o->sw[i] = (uint8_t)((t0 >> (4 + 2 * i)) & 3); } else for (int i = 0; i < 4; i++) o->sw[i] = (uint8_t)((t0 >> 4) & 3);
    if (o->mode == 0) for (int i = 0; i < 4; i++) o->sw[i] = (uint8_t)i;
    o->type = (uint8_t)((t0 >> 12) & 255); o->nidx = (uint8_t)((t0 >> 20) & 3); for (int i = 0; i < 3; i++) o->rep[i] = (uint8_t)((t0 >> (22 + 3 * i)) & 7);
    uint32_t ext = t0 >> 31; while (ext && n < avail) { uint32_t e = t[n++]; if ((e & 63) == 1) { uint32_t m = (e >> 6) & 255; o->neg = (m == 1 || m == 3); o->abs = (m == 2 || m == 3); } ext = e >> 31; }
    if (o->type == 4) { if (o->ncomp == 1) { o->imm[0] = t[n++]; } else if (o->ncomp == 2) { for (int i = 0; i < 4; i++) o->imm[i] = t[n++]; } }
    else if (o->type == 5) { n += (o->ncomp == 1 ? 2 : 8); }
    for (int i = 0; i < o->nidx && i < 3 && n < avail + 1; i++) { int r = o->rep[i];
        if (r == 0) o->idx[i] = t[n++]; else if (r == 1) n += 2;
        else if (r == 2 || r == 3) { if (r == 3) o->idx[i] = t[n++]; o->rel[i] = calloc(1, sizeof(struct dop)); n += dec_op(t + n, avail - n, o->rel[i]); }
        else if (r == 4) { n += 2; o->rel[i] = calloc(1, sizeof(struct dop)); n += dec_op(t + n, avail - n, o->rel[i]); } }
    return n;
}
static void free_op(struct dop* o) { for (int i = 0; i < 3; i++) if (o->rel[i]) { free_op(o->rel[i]); free(o->rel[i]); } }
static int is_decl(int op) { return (op >= 88 && op <= 106) || (op >= 143 && op <= 162) || op == 113 || op == 114 || op == 115 || op == 116; }
static int sig_lesen(struct dxprog* p, const uint8_t* ch, uint32_t size, struct sigel* out, uint32_t es) {
    (void)p; if (size < 8) return 0; uint32_t cnt = *(const uint32_t*)ch; if (cnt > 32) cnt = 32; if (!cnt) return 0; if (8 + es * cnt > size) return 0; const uint8_t* e = ch + 8;
    for (uint32_t i = 0; i < cnt; i++, e += es) { const uint32_t* w = (const uint32_t*)e; int o = (es >= 28) ? 1 : 0; struct sigel* s = &out[i]; memset(s, 0, sizeof *s);
        uint32_t no = w[o]; const char* nm = (const char*)ch + no; int k = 0; while (nm[k] && k < 31) { s->name[k] = nm[k]; k++; } s->name[k] = 0;
        s->idx = w[o + 1]; s->sv = w[o + 2]; s->ctype = w[o + 3]; s->reg = w[o + 4]; s->mask = e[(o + 5) * 4] & 15; s->rw = e[(o + 5) * 4 + 1] & 15; }
    return (int)cnt;
}
struct dxprog* dx_parse(const void* code, size_t n) {
    const uint8_t* b = code; if (n < 32 || memcmp(b, "DXBC", 4)) return 0; uint32_t nch = *(const uint32_t*)(b + 28); if (nch > 64) return 0;
    struct dxprog* p = calloc(1, sizeof *p); if (!p) return 0; const uint32_t* sh = 0; uint32_t shn = 0;
    for (uint32_t i = 0; i < nch; i++) { uint32_t off = *(const uint32_t*)(b + 32 + i * 4); if (off + 8 > n) continue; const uint8_t* c = b + off; uint32_t sz = *(const uint32_t*)(c + 4); if (off + 8 + sz > n) continue;
        if (!memcmp(c, "ISGN", 4) || !memcmp(c, "ISG1", 4)) p->nin = sig_lesen(p, c + 8, sz, p->in, c[3] == '1' ? 32 : 24);
        else if (!memcmp(c, "OSGN", 4) || !memcmp(c, "OSG1", 4) || !memcmp(c, "OSG5", 4)) p->nout = sig_lesen(p, c + 8, sz, p->out, c[3] == '1' ? 32 : c[3] == '5' ? 28 : 24);
        else if (!memcmp(c, "SHDR", 4) || !memcmp(c, "SHEX", 4)) { sh = (const uint32_t*)(c + 8); shn = sz / 4; } }
    if (!sh || shn < 2) { free(p); return 0; }
    p->type = (int)(sh[0] >> 16); p->major = (int)((sh[0] >> 4) & 15); p->minor = (int)(sh[0] & 15); if (p->type != 0 && p->type != 1) { free(p); return 0; }
    uint32_t total = sh[1] < shn ? sh[1] : shn; int cap = 64; p->ins = malloc(sizeof(struct dinst) * (size_t)cap); if (!p->ins) { free(p); return 0; }
    uint32_t pos = 2;
    while (pos < total) {
        uint32_t t0 = sh[pos]; int op = (int)(t0 & 0x7FF); uint32_t len = (t0 >> 24) & 0x7F;
        if (op == 53) { uint32_t cls = (t0 >> 11) & 0x1FFFFF; len = sh[pos + 1]; if (cls == 3 && len >= 4) { uint32_t cnt = sh[pos + 3]; p->icb = malloc(cnt * 4 + 16); if (p->icb) { memcpy(p->icb, sh + pos + 4, cnt * 4); p->nicb = (int)(cnt / 4); } } if (!len) break; pos += len; continue; }
        if (!len) break; const uint32_t* t = sh + pos; uint32_t end = pos + len; int k = 1; uint32_t ext = t0 >> 31; int8_t off[3] = { 0, 0, 0 };
        while (ext && k < (int)len) { uint32_t e = t[k++]; if ((e & 63) == 1) { for (int j = 0; j < 3; j++) { int v = (int)((e >> (9 + 4 * j)) & 15); if (v & 8) v -= 16; off[j] = (int8_t)v; } } ext = e >> 31; }
        if (is_decl(op)) {
            if (op == 104) p->ntemps = (int)t[k];
            else if (op == 105 && p->nxt < 8) { uint32_t r = t[k], cnt = t[k + 1]; if (r < 8) { p->xn[r] = (int)cnt; p->xtmp[r] = calloc(cnt ? cnt : 1, 16); } }
            else if (op == 89) { struct dop o; k += dec_op(t + k, (int)len - k, &o); if (o.idx[0] < 14) p->cbsize[o.idx[0]] = (int)o.idx[1]; free_op(&o); }
            else if (op == 98 || op == 99 || op == 100) { struct dop o; dec_op(t + k, (int)len - k, &o); if (o.idx[0] < 32) p->interp[o.idx[0]] = (uint8_t)((t0 >> 11) & 15); free_op(&o); }
            else if (op == 101 || op == 102 || op == 103) { struct dop o; dec_op(t + k, (int)len - k, &o); if (o.type == 12) p->depth_out = 1; free_op(&o); }
            pos = end; continue; }
        if (p->ninst >= cap) { cap *= 2; struct dinst* ni = realloc(p->ins, sizeof(struct dinst) * (size_t)cap); if (!ni) break; p->ins = ni; }
        struct dinst* in = &p->ins[p->ninst]; memset(in, 0, sizeof *in); in->op = (uint16_t)op; in->ctl = (t0 >> 11) & 0x1FFF; in->sat = (uint8_t)((t0 >> 13) & 1); in->test = (uint8_t)((t0 >> 18) & 1); in->tgt = -1; memcpy(in->off, off, 3);
        while (k < (int)len && in->nop < 7) { k += dec_op(t + k, (int)len - k, &in->o[in->nop]); in->nop++; }
        if (op == 13) p->uses_discard = 1; p->ninst++; pos = end;
    }
    /* Kontrollfluss-Ziele */
    int st[64], sp = 0; for (int i = 0; i < p->ninst; i++) { struct dinst* in = &p->ins[i]; int op = in->op;
        if (op == 31 || op == 48 || op == 76) { if (sp < 64) st[sp++] = i; if (op == 76) { in->cases = malloc(64 * sizeof(int)); in->ncase = 0; } }
        else if (op == 18 && sp > 0) { p->ins[st[sp - 1]].tgt = i; st[sp - 1] = i; }
        else if (op == 21 && sp > 0) { int o = st[--sp]; p->ins[o].tgt = i; }
        else if (op == 22 && sp > 0) { int o = st[--sp]; p->ins[o].tgt = i; in->tgt = o; }
        else if (op == 23 && sp > 0) { int o = st[--sp]; p->ins[o].tgt = i; }
        else if ((op == 6 || op == 10)) { for (int j = sp - 1; j >= 0; j--) if (p->ins[st[j]].op == 76) { struct dinst* sw = &p->ins[st[j]]; if (sw->ncase < 64) sw->cases[sw->ncase++] = i; break; } } }
    /* break/continue: innerste Schleife bzw. Schalter */
    sp = 0; for (int i = 0; i < p->ninst; i++) { int op = p->ins[i].op;
        if (op == 48 || op == 76 || op == 31) { if (sp < 64) st[sp++] = i; }
        else if (op == 22 || op == 23 || op == 21) { if (sp > 0) sp--; }
        else if (op == 2 || op == 3 || op == 7 || op == 8) { for (int j = sp - 1; j >= 0; j--) { int so = p->ins[st[j]].op; if (so == 48 || (so == 76 && (op == 2 || op == 3))) { p->ins[i].tgt = st[j]; break; } } } }
    if (p->ntemps > 0) p->tmp = calloc((size_t)p->ntemps, 16); else p->tmp = calloc(1, 16);
    return p;
}
void dx_free(struct dxprog* p) { if (!p) return; for (int i = 0; i < p->ninst; i++) { for (int j = 0; j < p->ins[i].nop; j++) free_op(&p->ins[i].o[j]); free(p->ins[i].cases); } free(p->ins); free(p->icb); free(p->tmp); for (int i = 0; i < 8; i++) free(p->xtmp[i]); free(p); }

/* ───── Ausfuehrung ───── */
struct ex { struct dxprog* p; struct ctx* c; int stage; struct dxio* io; uint32_t scratch[4]; };
static uint32_t ix(struct ex* x, const struct dop* o, int i);
static uint32_t* regptr(struct ex* x, const struct dop* o, int* ok) {
    *ok = 1; struct dxprog* p = x->p;
    switch (o->type) {
        case 0: { uint32_t i = ix(x, o, 0); if ((int)i < p->ntemps) return p->tmp[i]; break; }
        case 1: { uint32_t i = ix(x, o, 0); if (i < 32) return x->io->in[i]; break; }
        case 2: { uint32_t i = ix(x, o, 0); if (i < 32) return x->io->out[i]; break; }
        case 3: { uint32_t r = ix(x, o, 0), e = ix(x, o, 1); if (r < 8 && p->xtmp[r] && (int)e < p->xn[r]) return p->xtmp[r][e]; break; }
        case 4: return (uint32_t*)o->imm;
        case 8: { uint32_t slot = ix(x, o, 0), e = ix(x, o, 1); if (slot < 14) { struct cbind* cb = &x->c->cb[x->stage][slot]; if (cb->b && cb->b->mem && (size_t)(e + 1) * 16 + (size_t)cb->first * 16 <= cb->b->bytes) return (uint32_t*)(cb->b->mem + (size_t)cb->first * 16 + (size_t)e * 16); } break; }
        case 9: { uint32_t e = ix(x, o, 0); if ((int)e < p->nicb) return p->icb + e * 4; break; }
        case 12: return &x->io->depth;
        default: break;
    }
    *ok = 0; return x->scratch;
}
static uint32_t ix(struct ex* x, const struct dop* o, int i) {
    uint32_t v = o->idx[i]; if (o->rel[i]) { int ok; uint32_t* r = regptr(x, o->rel[i], &ok); v += r[o->rel[i]->sw[0] & 3]; } return v;
}
static void src(struct ex* x, const struct dop* o, int isint, uint32_t v[4]) {
    uint32_t zero[4] = { 0, 0, 0, 0 }; int ok; uint32_t* r = regptr(x, o, &ok); if (!ok) r = zero;
    if (o->type == 4 && o->ncomp == 1) { for (int i = 0; i < 4; i++) v[i] = r[0]; }
    else if (o->mode == 0) { for (int i = 0; i < 4; i++) v[i] = r[i]; } else { uint32_t t[4]; memcpy(t, r, 16); for (int i = 0; i < 4; i++) v[i] = t[o->sw[i]]; }
    if (o->abs) { if (isint) { for (int i = 0; i < 4; i++) if ((int32_t)v[i] < 0) v[i] = (uint32_t)(-(int32_t)v[i]); } else for (int i = 0; i < 4; i++) v[i] &= 0x7FFFFFFFu; }
    if (o->neg) { if (isint) { for (int i = 0; i < 4; i++) v[i] = (uint32_t)(-(int32_t)v[i]); } else for (int i = 0; i < 4; i++) v[i] ^= 0x80000000u; }
}
static void dst(struct ex* x, const struct dinst* in, const struct dop* o, const uint32_t v0[4]) {
    if (o->type == 13) return; uint32_t v[4]; memcpy(v, v0, 16);
    if (in->sat) for (int i = 0; i < 4; i++) { float f = U2F(v[i]); if (!(f > 0)) f = 0; if (f > 1) f = 1; v[i] = F2U(f); }
    int ok; uint32_t* r = regptr(x, o, &ok); if (!ok) return; if (o->type == 12) { r[0] = v[0]; return; }
    int m = o->mode == 0 ? o->mask : 15; for (int i = 0; i < 4; i++) if (m & (1 << i)) r[i] = v[i];
}
#define F(i) U2F(a[i])
#define FB(i) U2F(b[i])
#define FC(i) U2F(c[i])
static int cmpi(float a, float b, int k) { switch (k) { case 0: return a == b; case 1: return a != b; case 2: return a < b; default: return a >= b; } }
void dx_run(struct dxprog* p, struct ctx* cx, int stage, struct dxio* io) {
    struct ex x; memset(&x, 0, sizeof x); x.p = p; x.c = cx; x.stage = stage; x.io = io; if (p->ntemps) memset(p->tmp, 0, (size_t)p->ntemps * 16); for (int i = 0; i < 8; i++) if (p->xtmp[i]) memset(p->xtmp[i], 0, (size_t)p->xn[i] * 16);
    int pc = 0; long steps = 0; int calls[16], nc = 0; int labs[256]; for (int i = 0; i < 256; i++) labs[i] = -1; for (int i = 0; i < p->ninst; i++) if (p->ins[i].op == 44) labs[p->ins[i].o[0].idx[0] & 255] = i;
    while (pc >= 0 && pc < p->ninst && steps++ < 4000000) {
        const struct dinst* in = &p->ins[pc]; int op = in->op, nxt = pc + 1; uint32_t a[4] = { 0, 0, 0, 0 }, b[4] = { 0, 0, 0, 0 }, c[4] = { 0, 0, 0, 0 }, d4[4] = { 0, 0, 0, 0 }, r[4] = { 0, 0, 0, 0 }, r2[4] = { 0, 0, 0, 0 };
        switch (op) {
            /* ── Fliesskomma, ein Ziel ── */
            case 54: src(&x, &in->o[1], 0, a); dst(&x, in, &in->o[0], a); break;                                             /* mov */
            case 55: src(&x, &in->o[1], 0, a); src(&x, &in->o[2], 0, b); src(&x, &in->o[3], 0, c); for (int i = 0; i < 4; i++) r[i] = a[i] ? b[i] : c[i]; dst(&x, in, &in->o[0], r); break; /* movc */
            case 0: src(&x, &in->o[1], 0, a); src(&x, &in->o[2], 0, b); for (int i = 0; i < 4; i++) r[i] = F2U(F(i) + FB(i)); dst(&x, in, &in->o[0], r); break;
            case 56: src(&x, &in->o[1], 0, a); src(&x, &in->o[2], 0, b); for (int i = 0; i < 4; i++) r[i] = F2U(F(i) * FB(i)); dst(&x, in, &in->o[0], r); break;
            case 50: src(&x, &in->o[1], 0, a); src(&x, &in->o[2], 0, b); src(&x, &in->o[3], 0, c); for (int i = 0; i < 4; i++) r[i] = F2U(F(i) * FB(i) + FC(i)); dst(&x, in, &in->o[0], r); break;
            case 14: src(&x, &in->o[1], 0, a); src(&x, &in->o[2], 0, b); for (int i = 0; i < 4; i++) r[i] = F2U(F(i) / FB(i)); dst(&x, in, &in->o[0], r); break;
            case 51: src(&x, &in->o[1], 0, a); src(&x, &in->o[2], 0, b); for (int i = 0; i < 4; i++) { float p1 = F(i), p2 = FB(i); r[i] = F2U(p1 < p2 ? p1 : p2); } dst(&x, in, &in->o[0], r); break;
            case 52: src(&x, &in->o[1], 0, a); src(&x, &in->o[2], 0, b); for (int i = 0; i < 4; i++) { float p1 = F(i), p2 = FB(i); r[i] = F2U(p1 > p2 ? p1 : p2); } dst(&x, in, &in->o[0], r); break;
            case 15: src(&x, &in->o[1], 0, a); src(&x, &in->o[2], 0, b); { float s = F(0) * FB(0) + F(1) * FB(1); r[0] = r[1] = r[2] = r[3] = F2U(s); } dst(&x, in, &in->o[0], r); break;
            case 16: src(&x, &in->o[1], 0, a); src(&x, &in->o[2], 0, b); { float s = F(0) * FB(0) + F(1) * FB(1) + F(2) * FB(2); r[0] = r[1] = r[2] = r[3] = F2U(s); } dst(&x, in, &in->o[0], r); break;
            case 17: src(&x, &in->o[1], 0, a); src(&x, &in->o[2], 0, b); { float s = F(0) * FB(0) + F(1) * FB(1) + F(2) * FB(2) + F(3) * FB(3); r[0] = r[1] = r[2] = r[3] = F2U(s); } dst(&x, in, &in->o[0], r); break;
            case 75: src(&x, &in->o[1], 0, a); for (int i = 0; i < 4; i++) r[i] = F2U(f_sqrt(F(i))); dst(&x, in, &in->o[0], r); break;
            case 68: src(&x, &in->o[1], 0, a); for (int i = 0; i < 4; i++) { float s = f_sqrt(F(i)); r[i] = F2U(s == 0 ? U2F(0x7F800000u) : 1.f / s); } dst(&x, in, &in->o[0], r); break;
            case 129: src(&x, &in->o[1], 0, a); for (int i = 0; i < 4; i++) r[i] = F2U(1.f / F(i)); dst(&x, in, &in->o[0], r); break;
            case 25: src(&x, &in->o[1], 0, a); for (int i = 0; i < 4; i++) r[i] = F2U(f_exp2(F(i))); dst(&x, in, &in->o[0], r); break;
            case 47: src(&x, &in->o[1], 0, a); for (int i = 0; i < 4; i++) r[i] = F2U(f_log2(F(i))); dst(&x, in, &in->o[0], r); break;
            case 26: src(&x, &in->o[1], 0, a); for (int i = 0; i < 4; i++) r[i] = F2U(F(i) - f_floor(F(i))); dst(&x, in, &in->o[0], r); break;
            case 64: src(&x, &in->o[1], 0, a); for (int i = 0; i < 4; i++) r[i] = F2U(f_rne(F(i))); dst(&x, in, &in->o[0], r); break;
            case 65: src(&x, &in->o[1], 0, a); for (int i = 0; i < 4; i++) r[i] = F2U(f_floor(F(i))); dst(&x, in, &in->o[0], r); break;
            case 66: src(&x, &in->o[1], 0, a); for (int i = 0; i < 4; i++) r[i] = F2U(f_ceil(F(i))); dst(&x, in, &in->o[0], r); break;
            case 67: src(&x, &in->o[1], 0, a); for (int i = 0; i < 4; i++) r[i] = F2U(f_trunc(F(i))); dst(&x, in, &in->o[0], r); break;
            case 77: src(&x, &in->o[2], 0, a); for (int i = 0; i < 4; i++) { r[i] = F2U(f_sin(F(i))); r2[i] = F2U(f_cos(F(i))); } dst(&x, in, &in->o[0], r); dst(&x, in, &in->o[1], r2); break;
            case 11: case 12: case 122: case 123: case 124: case 125: dst(&x, in, &in->o[0], r); break;
            case 24: case 57: case 49: case 29: { int k = op == 24 ? 0 : op == 57 ? 1 : op == 49 ? 2 : 3; src(&x, &in->o[1], 0, a); src(&x, &in->o[2], 0, b); for (int i = 0; i < 4; i++) r[i] = cmpi(F(i), FB(i), k) ? 0xFFFFFFFFu : 0; dst(&x, in, &in->o[0], r); break; }
            case 27: src(&x, &in->o[1], 0, a); for (int i = 0; i < 4; i++) { float f = F(i); r[i] = (uint32_t)(f != f ? 0 : f >= 2147483648.f ? 2147483647 : f <= -2147483648.f ? (int32_t)0x80000000 : (int32_t)f); } dst(&x, in, &in->o[0], r); break;
            case 28: src(&x, &in->o[1], 0, a); for (int i = 0; i < 4; i++) { float f = F(i); r[i] = (f != f || f <= 0) ? 0 : f >= 4294967296.f ? 0xFFFFFFFFu : (uint32_t)f; } dst(&x, in, &in->o[0], r); break;
            case 43: src(&x, &in->o[1], 1, a); for (int i = 0; i < 4; i++) r[i] = F2U((float)(int32_t)a[i]); dst(&x, in, &in->o[0], r); break;
            case 86: src(&x, &in->o[1], 1, a); for (int i = 0; i < 4; i++) r[i] = F2U((float)a[i]); dst(&x, in, &in->o[0], r); break;
            case 130: src(&x, &in->o[1], 0, a); for (int i = 0; i < 4; i++) r[i] = f2h(F(i)); dst(&x, in, &in->o[0], r); break;
            case 131: src(&x, &in->o[1], 1, a); for (int i = 0; i < 4; i++) r[i] = F2U(h2f(a[i] & 0xFFFF)); dst(&x, in, &in->o[0], r); break;
            /* ── Ganzzahl ── */
            case 30: src(&x, &in->o[1], 1, a); src(&x, &in->o[2], 1, b); for (int i = 0; i < 4; i++) r[i] = a[i] + b[i]; dst(&x, in, &in->o[0], r); break;
            case 40: src(&x, &in->o[1], 1, a); for (int i = 0; i < 4; i++) r[i] = (uint32_t)(-(int32_t)a[i]); dst(&x, in, &in->o[0], r); break;
            case 35: src(&x, &in->o[1], 1, a); src(&x, &in->o[2], 1, b); src(&x, &in->o[3], 1, c); for (int i = 0; i < 4; i++) r[i] = (uint32_t)((int32_t)a[i] * (int32_t)b[i] + (int32_t)c[i]); dst(&x, in, &in->o[0], r); break;
            case 82: src(&x, &in->o[1], 1, a); src(&x, &in->o[2], 1, b); src(&x, &in->o[3], 1, c); for (int i = 0; i < 4; i++) r[i] = a[i] * b[i] + c[i]; dst(&x, in, &in->o[0], r); break;
            case 36: case 37: case 83: case 84: src(&x, &in->o[1], 1, a); src(&x, &in->o[2], 1, b); for (int i = 0; i < 4; i++) { int mx = (op == 36 || op == 83); if (op == 36 || op == 37) { int32_t p1 = (int32_t)a[i], p2 = (int32_t)b[i]; r[i] = (uint32_t)(mx ? (p1 > p2 ? p1 : p2) : (p1 < p2 ? p1 : p2)); } else r[i] = mx ? (a[i] > b[i] ? a[i] : b[i]) : (a[i] < b[i] ? a[i] : b[i]); } dst(&x, in, &in->o[0], r); break;
            case 38: case 81: src(&x, &in->o[2], 1, a); src(&x, &in->o[3], 1, b); for (int i = 0; i < 4; i++) { if (op == 38) { int64_t m = (int64_t)(int32_t)a[i] * (int32_t)b[i]; r[i] = (uint32_t)(m >> 32); r2[i] = (uint32_t)m; } else { uint64_t m = (uint64_t)a[i] * b[i]; r[i] = (uint32_t)(m >> 32); r2[i] = (uint32_t)m; } } dst(&x, in, &in->o[0], r); dst(&x, in, &in->o[1], r2); break;
            case 78: src(&x, &in->o[2], 1, a); src(&x, &in->o[3], 1, b); for (int i = 0; i < 4; i++) { r[i] = b[i] ? a[i] / b[i] : 0xFFFFFFFFu; r2[i] = b[i] ? a[i] % b[i] : 0xFFFFFFFFu; } dst(&x, in, &in->o[0], r); dst(&x, in, &in->o[1], r2); break;
            case 41: case 42: case 85: src(&x, &in->o[1], 1, a); src(&x, &in->o[2], 1, b); for (int i = 0; i < 4; i++) { uint32_t s = b[i] & 31; r[i] = op == 41 ? a[i] << s : op == 42 ? (uint32_t)((int32_t)a[i] >> s) : a[i] >> s; } dst(&x, in, &in->o[0], r); break;
            case 1: case 60: case 87: src(&x, &in->o[1], 1, a); src(&x, &in->o[2], 1, b); for (int i = 0; i < 4; i++) r[i] = op == 1 ? (a[i] & b[i]) : op == 60 ? (a[i] | b[i]) : (a[i] ^ b[i]); dst(&x, in, &in->o[0], r); break;
            case 59: src(&x, &in->o[1], 1, a); for (int i = 0; i < 4; i++) r[i] = ~a[i]; dst(&x, in, &in->o[0], r); break;
            case 32: case 39: case 34: case 33: case 79: case 80: src(&x, &in->o[1], 1, a); src(&x, &in->o[2], 1, b); for (int i = 0; i < 4; i++) { int v = 0; int32_t sa = (int32_t)a[i], sb = (int32_t)b[i]; switch (op) { case 32: v = a[i] == b[i]; break; case 39: v = a[i] != b[i]; break; case 34: v = sa < sb; break; case 33: v = sa >= sb; break; case 79: v = a[i] < b[i]; break; default: v = a[i] >= b[i]; } r[i] = v ? 0xFFFFFFFFu : 0; } dst(&x, in, &in->o[0], r); break;
            case 134: src(&x, &in->o[1], 1, a); for (int i = 0; i < 4; i++) { uint32_t v = a[i]; int n = 0; while (v) { n += v & 1; v >>= 1; } r[i] = (uint32_t)n; } dst(&x, in, &in->o[0], r); break;
            case 135: case 136: case 137: src(&x, &in->o[1], 1, a); for (int i = 0; i < 4; i++) { uint32_t v = a[i]; if (op == 137 && (int32_t)v < 0) v = ~v; int res = -1; if (op == 136) { for (int k = 0; k < 32; k++) if (v & (1u << k)) { res = k; break; } } else { for (int k = 31; k >= 0; k--) if (v & (1u << k)) { res = 31 - k; break; } } r[i] = res < 0 ? 0xFFFFFFFFu : (uint32_t)res; } dst(&x, in, &in->o[0], r); break;
            case 138: case 139: src(&x, &in->o[1], 1, a); src(&x, &in->o[2], 1, b); src(&x, &in->o[3], 1, c); for (int i = 0; i < 4; i++) { uint32_t w = a[i] & 31, o = b[i] & 31; if (!w) r[i] = 0; else if (w + o >= 32) r[i] = op == 138 ? c[i] >> o : (uint32_t)((int32_t)c[i] >> o); else r[i] = op == 138 ? (c[i] >> o) & ((1u << w) - 1) : (uint32_t)(((int32_t)(c[i] << (32 - w - o))) >> (32 - w)); } dst(&x, in, &in->o[0], r); break;
            case 140: src(&x, &in->o[1], 1, a); src(&x, &in->o[2], 1, b); src(&x, &in->o[3], 1, c); src(&x, &in->o[4], 1, d4); for (int i = 0; i < 4; i++) { uint32_t w = a[i] & 31, o = b[i] & 31; uint32_t m = (w ? ((1u << w) - 1) : 0) << o; r[i] = ((c[i] << o) & m) | (d4[i] & ~m); } dst(&x, in, &in->o[0], r); break;
            case 141: src(&x, &in->o[1], 1, a); for (int i = 0; i < 4; i++) { uint32_t v = a[i], q = 0; for (int k = 0; k < 32; k++) q |= ((v >> k) & 1) << (31 - k); r[i] = q; } dst(&x, in, &in->o[0], r); break;
            /* ── Kontrollfluss ── */
            case 31: { src(&x, &in->o[0], 1, a); int t = a[0] != 0; if (t != (in->test != 0)) nxt = in->tgt + 1; break; }
            case 18: nxt = in->tgt + 1; break;           /* else: wir kamen aus dem Wahr-Zweig */
            case 21: case 58: case 44: case 6: case 10: case 23: break;
            case 48: break;
            case 22: nxt = in->tgt + 1; break;
            case 2: { int t = in->tgt; if (t >= 0) nxt = p->ins[t].tgt + 1; break; }
            case 3: { src(&x, &in->o[0], 1, a); if ((a[0] != 0) == (in->test != 0)) { int t = in->tgt; if (t >= 0) nxt = p->ins[t].tgt + 1; } break; }
            case 7: if (in->tgt >= 0) nxt = in->tgt + 1; break;
            case 8: { src(&x, &in->o[0], 1, a); if ((a[0] != 0) == (in->test != 0) && in->tgt >= 0) nxt = in->tgt + 1; break; }
            case 76: { src(&x, &in->o[0], 1, a); int target = in->tgt; for (int k = 0; k < in->ncase; k++) { const struct dinst* cs = &p->ins[in->cases[k]]; if (cs->op == 6) { if (cs->o[0].imm[0] == a[0]) { target = in->cases[k]; break; } } else target = in->cases[k]; } /* default merkt sich, bleibt aber hinter passenden Faellen */
                { int def = -1, hit = -1; for (int k = 0; k < in->ncase; k++) { const struct dinst* cs = &p->ins[in->cases[k]]; if (cs->op == 10) def = in->cases[k]; else if (cs->o[0].imm[0] == a[0]) { hit = in->cases[k]; break; } } target = hit >= 0 ? hit : def >= 0 ? def : in->tgt; }
                nxt = target + 1; break; }
            case 4: { int l = (int)(in->o[0].idx[0] & 255); if (labs[l] >= 0 && nc < 16) { calls[nc++] = pc + 1; nxt = labs[l] + 1; } break; }
            case 5: { src(&x, &in->o[0], 1, a); int l = (int)(in->o[1].idx[0] & 255); if ((a[0] != 0) == (in->test != 0) && labs[l] >= 0 && nc < 16) { calls[nc++] = pc + 1; nxt = labs[l] + 1; } break; }
            case 62: if (nc > 0) nxt = calls[--nc]; else nxt = p->ninst; break;
            case 63: { src(&x, &in->o[0], 1, a); if ((a[0] != 0) == (in->test != 0)) { if (nc > 0) nxt = calls[--nc]; else nxt = p->ninst; } break; }
            case 13: { src(&x, &in->o[0], 1, a); if ((a[0] != 0) == (in->test != 0)) { io->kill = 1; return; } break; }
            /* ── Texturen ── */
            case 69: case 70: case 71: case 72: case 73: case 74: case 109: case 126: {
                int cmp = (op == 70 || op == 71 || op == 126); int slot = (int)ix(&x, &in->o[2], 0), sm = (int)ix(&x, &in->o[3], 0);
                float co[4]; uint32_t cv[4]; src(&x, &in->o[1], 0, cv); for (int i = 0; i < 4; i++) co[i] = U2F(cv[i]);
                float lodv = 0, ddx[4] = { 0, 0, 0, 0 }, ddy[4] = { 0, 0, 0, 0 }, ref = 0; int mode = 0;
                if (op == 72) { src(&x, &in->o[4], 0, a); lodv = F(0); mode = 1; } else if (op == 74) { src(&x, &in->o[4], 0, a); lodv = F(0); mode = 2; }
                else if (op == 73) { src(&x, &in->o[4], 0, a); src(&x, &in->o[5], 0, b); for (int i = 0; i < 4; i++) { ddx[i] = F(i); ddy[i] = FB(i); } mode = 3; }
                else if (op == 70 || op == 71) { src(&x, &in->o[4], 0, a); ref = F(0); if (op == 71) mode = 1; }
                else if (op == 126) { src(&x, &in->o[4], 0, a); ref = F(0); }
                int gather = 0; if (op == 109 || op == 126) { gather = (int)in->o[3].sw[0] + 1; if (in->o[3].mode == 0) gather = 1; }
                uint32_t tx[4] = { 0, 0, 0, 0 }; dx_sample(cx, stage, slot, sm, co, mode, lodv, ddx, ddy, cmp, ref, in->off, tx, gather);
                { const struct dop* ro = &in->o[2]; for (int i = 0; i < 4; i++) r[i] = gather ? tx[i] : tx[ro->mode == 0 ? i : ro->sw[i]]; }
                dst(&x, in, &in->o[0], r); break; }
            case 45: { int slot = (int)ix(&x, &in->o[2], 0); src(&x, &in->o[1], 1, a); int co[4]; for (int i = 0; i < 4; i++) co[i] = (int)a[i]; uint32_t tx[4] = { 0, 0, 0, 0 }; dx_load(cx, stage, slot, co, in->off, tx);
                { const struct dop* ro = &in->o[2]; for (int i = 0; i < 4; i++) r[i] = tx[ro->mode == 0 ? i : ro->sw[i]]; } dst(&x, in, &in->o[0], r); break; }
            case 61: { int slot = (int)ix(&x, &in->o[2], 0); src(&x, &in->o[1], 1, a); uint32_t inf[4] = { 0, 0, 0, 0 }; dx_texinfo(cx, stage, slot, (int)a[0], inf); int rt = (int)((in->ctl) & 3);
                for (int i = 0; i < 4; i++) { uint32_t v = inf[in->o[2].mode == 0 ? i : in->o[2].sw[i]]; r[i] = rt == 2 ? v : rt == 1 ? F2U(v ? 1.f / (float)v : 0) : F2U((float)v); } dst(&x, in, &in->o[0], r); break; }
            case 121: { int slot = (int)ix(&x, &in->o[1], 0); uint32_t inf[4] = { 0, 0, 0, 0 }; dx_texinfo(cx, stage, slot, 0, inf); r[0] = r[1] = r[2] = r[3] = inf[0]; dst(&x, in, &in->o[0], r); break; }
            case 165: case 167: { int ri = op == 165 ? 2 : 3; int slot = (int)ix(&x, &in->o[ri], 0); size_t nb = 0; UINT stv = 0; uint32_t* bp = dx_bufptr(cx, stage, slot, &nb, &stv); uint32_t off;
                if (op == 165) { src(&x, &in->o[1], 1, a); off = a[0]; } else { src(&x, &in->o[1], 1, a); src(&x, &in->o[2], 1, b); off = a[0] * stv + b[0]; ri = 3; slot = (int)ix(&x, &in->o[ri], 0); bp = dx_bufptr(cx, stage, slot, &nb, &stv); }
                uint32_t v[4] = { 0, 0, 0, 0 }; for (int k = 0; k < 4; k++) if (bp && off + 4 * (uint32_t)k + 4 <= nb) v[k] = bp[(off >> 2) + (uint32_t)k]; const struct dop* ro = &in->o[ri]; for (int i = 0; i < 4; i++) r[i] = v[ro->mode == 0 ? i : ro->sw[i]]; dst(&x, in, &in->o[0], r); break; }
            default: break;
        }
        pc = nxt;
    }
}
