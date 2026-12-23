/* SPDX-License-Identifier: MPL-2.0
 * Copyright (c) 2026 Quadrat
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at https://mozilla.org/MPL/2.0/. */
/* w95crt.dll, Direct3D 9 Shader-Maschine: Vertex- und Pixel-Shader 1.1 bis 3.0.
 * Beim Erzeugen wird der Token-Strom in Befehle zerlegt; die Ausfuehrung ist ein Interpreter mit Kontrollfluss
 * (if/else, loop, rep, call, break) und relativer Adressierung. Nicht unterstuetzt: Praedikate, Ableitungen (dsx/dsy), Cube-/Volumen-Texturen. */
#include <windows.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
struct dev;
extern void* d3d9s_make(struct dev* d, const DWORD* code, int pix, int ndw);
extern const float* d3d9_constf(struct dev* d, int pix, int i);
extern const int* d3d9_consti(struct dev* d, int pix, int i);
extern int d3d9_constb(struct dev* d, int pix, int i);
extern void d3d9_sample(struct dev* d, int s, float u, float v, float* o);
extern int (*g_vs_ausfuehren)(struct dev* d, const float* attr_in, float* out);
extern int (*g_ps_ausfuehren)(struct dev* d, const float* in, float* col, int* kill);
extern void* d3d9_prog(struct dev* d, int pix);
extern void d3d9_setprog(void* sh, void* p);
#define A_POS 0
#define A_NRM 4
#define A_COL 7
#define A_TEX 15
#define A_BW 47
#define A_BI 51
#define A_TAN 55
#define A_BIN 59
#define A_PSZ 63

/* ───── Mathe ohne Laufzeitbibliothek ───── */
static float f_abs(float x) { return x < 0 ? -x : x; }
static float f_floor(float x) { if (x > 2e9f) return x; if (x < -2e9f) return x; int i = (int)x; return (float)(i - (x < (float)i)); }
static float f_exp2(float x) { if (x > 127) x = 127; if (x < -126) x = -126; float fl = f_floor(x), f = x - fl; float p = 1.f + f * (0.6931472f + f * (0.2402265f + f * (0.0555041f + f * (0.0096181f + f * 0.0013333f)))); union { float f; uint32_t u; } c; c.u = (uint32_t)((int)fl + 127) << 23; return p * c.f; }
static float f_log2(float x) { if (x <= 0) return -126.f; union { float f; uint32_t u; } c; c.f = x; int e = (int)((c.u >> 23) & 255) - 127; c.u = (c.u & 0x7FFFFF) | 0x3F800000; float m = c.f, t = (m - 1) / (m + 1), t2 = t * t; return e + 2.8853901f * t * (1.f + t2 * (0.33333333f + t2 * (0.2f + t2 * 0.142857f))); }
static float f_sqrt(float x) { if (x <= 0) return 0; union { float f; uint32_t u; } c; c.f = x; c.u = 0x1FBD1DF5 + (c.u >> 1); float r = c.f; r = .5f * (r + x / r); r = .5f * (r + x / r); r = .5f * (r + x / r); return r; }
static float f_rsq(float x) { x = f_abs(x); if (x == 0) return 3.4e38f; return 1.f / f_sqrt(x); }
static float f_sin(float x) { const float P = 3.14159265f; x = x - 2 * P * f_floor((x + P) / (2 * P)); float x2 = x * x; return x * (1 - x2 / 6 * (1 - x2 / 20 * (1 - x2 / 42 * (1 - x2 / 72 * (1 - x2 / 110))))); }
static float f_cos(float x) { return f_sin(x + 1.57079633f); }
static float f_pow(float a, float b) { if (b == 0) return 1; if (a == 0) return 0; return f_exp2(b * f_log2(f_abs(a))); }

/* ───── Zerlegung ───── */
/* Registertypen (normalisiert): 0 temp, 1 input, 2 const, 3 addr/texture, 4 rastout, 5 attrout, 6 texcrdout/output, 7 constint, 8 colorout, 9 depthout,
 * 10 sampler, 14 constbool, 15 loop, 17 misc, 18 label, 19 predicate */
struct reg { uint8_t type, mask, mod, sat, shift, swz[4], rel, relt, relc; uint16_t idx, relidx; };
struct inst { uint16_t op; uint8_t ctl, ns; struct reg d; struct reg s[4]; int tgt; };
struct map { int8_t kind, idx; };   /* kind: Verwendung (D3DDECLUSAGE) +1, 0 = nicht deklariert */
struct prog {
    int pix, major, minor, n, used; struct inst* in; struct map inmap[16], outmap[16]; int hasdcl;
    uint8_t defc[256], defi[16], defb[16]; float cv[256][4]; int iv[16][4]; int bv[16]; int lab[32];
};
static int nparams_legacy(int op, int pix, int minor) {
    switch (op) {
        case 0: case 28: case 29: case 42: case 43: case 44: return 0;
        case 1: case 6: case 7: case 14: case 15: case 19: case 35: case 36: case 46: case 37: return 2;
        case 64: case 66: return (pix && minor == 4) ? 2 : 1;
        case 65: return 1;
        case 4: case 18: case 80: case 88: return 4;
        case 25: case 27: case 30: case 38: case 40: return 1;
        default: return 3;
    }
}
static void dec_dst(DWORD t, struct reg* r) { r->type = (uint8_t)(((t >> 28) & 7) | (((t >> 11) & 3) << 3)); r->idx = (uint16_t)(t & 0x7FF); r->mask = (uint8_t)((t >> 16) & 15); r->sat = (uint8_t)((t >> 20) & 1); r->shift = (uint8_t)((t >> 24) & 15); if (r->shift & 8) r->shift |= 0xF0; for (int i = 0; i < 4; i++) r->swz[i] = (uint8_t)i; }
static void dec_src(DWORD t, struct reg* r) { r->type = (uint8_t)(((t >> 28) & 7) | (((t >> 11) & 3) << 3)); r->idx = (uint16_t)(t & 0x7FF); for (int i = 0; i < 4; i++) r->swz[i] = (uint8_t)((t >> (16 + 2 * i)) & 3); r->mod = (uint8_t)((t >> 24) & 15); r->rel = (uint8_t)((t >> 13) & 1); }
static int hat_ziel(int op) { switch (op) { case 0: case 25: case 26: case 27: case 28: case 29: case 30: case 38: case 39: case 40: case 41: case 42: case 43: case 44: case 45: case 96: return 0; } return 1; }
static const int8_t vs1_usage[16] = { 0, 1, 2, 3, 4, 10, 10, 5, 5, 5, 5, 5, 5, 5, 5, 0 };
static const int8_t vs1_uidx[16] = { 0, 0, 0, 0, 0, 0, 1, 0, 1, 2, 3, 4, 5, 6, 7, 1 };
static struct prog* zerlegen(const DWORD* c, int pix) {
    struct prog* p = calloc(1, sizeof *p); if (!p) return 0; p->pix = pix; DWORD ver = c[0]; p->major = (ver >> 8) & 255; p->minor = ver & 255;
    int cap = 64; p->in = malloc(sizeof(struct inst) * (size_t)cap); if (!p->in) { free(p); return 0; }
    for (int i = 0; i < 32; i++) p->lab[i] = -1; int pos = 1;
    for (;;) {
        DWORD t = c[pos]; int op = (int)(t & 0xFFFF);
        if (op == 0xFFFF) { pos++; break; }
        if (op == 0xFFFE) { pos += 1 + (int)((t >> 16) & 0x7FFF); continue; }
        if (op == 0xFFFD) { pos++; continue; }
        int len = p->major >= 2 ? (int)((t >> 24) & 15) : nparams_legacy(op, pix, p->minor);
        if (p->major >= 2 && (t & 0x10000000) && hat_ziel(op) == 1) len--;   /* Praedikat-Operand ignorieren */
        const DWORD* a = c + pos + 1;
        if (op == 31) { /* DCL */ DWORD info = a[0]; struct reg dr; dec_dst(a[1], &dr); int usage = (int)(info & 31), ui = (int)((info >> 16) & 15); p->hasdcl = 1;
            struct map m; m.kind = (int8_t)(usage + 1); m.idx = (int8_t)ui;
            if (dr.type == 1 || dr.type == 3) { if (dr.idx < 16) p->inmap[dr.idx] = m; if (pix && dr.type == 3) { m.kind = 6; } }
            else if (dr.type == 6 && dr.idx < 16) p->outmap[dr.idx] = m;
            pos += 3; continue; }
        if (op == 81) { struct reg dr; dec_dst(a[0], &dr); if (dr.type == 2 && dr.idx < 256) { p->defc[dr.idx] = 1; for (int i = 0; i < 4; i++) { union { DWORD u; float f; } v; v.u = a[1 + i]; p->cv[dr.idx][i] = v.f; } } pos += 6; continue; }
        if (op == 48) { struct reg dr; dec_dst(a[0], &dr); if (dr.idx < 16) { p->defi[dr.idx] = 1; for (int i = 0; i < 4; i++) p->iv[dr.idx][i] = (int)a[1 + i]; } pos += 6; continue; }
        if (op == 47) { struct reg dr; dec_dst(a[0], &dr); if (dr.idx < 16) { p->defb[dr.idx] = 1; p->bv[dr.idx] = (int)a[1]; } pos += 3; continue; }
        if (p->n >= cap) { cap *= 2; struct inst* ni = realloc(p->in, sizeof(struct inst) * (size_t)cap); if (!ni) break; p->in = ni; }
        struct inst* in = &p->in[p->n]; memset(in, 0, sizeof *in); in->op = (uint16_t)op; in->ctl = (uint8_t)((t >> 16) & 255); in->tgt = -1;
        int k = 0, ns = 0; if (hat_ziel(op) && len > 0) dec_dst(a[k++], &in->d);
        while (k < len && ns < 4) { struct reg* r = &in->s[ns]; dec_src(a[k++], r);
            if (r->rel) { if (p->major >= 2 && k < len) { DWORD rt = a[k++]; r->relt = (uint8_t)(((rt >> 28) & 7) | (((rt >> 11) & 3) << 3)); r->relidx = (uint16_t)(rt & 0x7FF); r->relc = (uint8_t)((rt >> 16) & 3); } else { r->relt = 3; r->relc = 0; } }
            ns++; }
        in->ns = (uint8_t)ns;
        if (op == 30 && ns > 0 && in->s[0].idx < 32) p->lab[in->s[0].idx] = p->n;
        p->n++; pos += 1 + len;
    }
    p->used = pos;
    int st[64], sp = 0;
    for (int i = 0; i < p->n; i++) { int op = p->in[i].op;
        if (op == 40 || op == 41 || op == 27 || op == 38) { if (sp < 64) st[sp++] = i; }
        else if (op == 42 && sp > 0) { p->in[st[sp - 1]].tgt = i; st[sp - 1] = i; }
        else if ((op == 43 || op == 29 || op == 39) && sp > 0) { int o = st[--sp]; p->in[o].tgt = i; if (op != 43) p->in[i].tgt = o; }
    }
    return p;
}

/* ───── Ausfuehrung ───── */
struct ex {
    struct prog* p; struct dev* d;
    float r[32][4], vin[16][4], tin[16][4], pos[4], oD[2][4], oT[8][4], oC[4][4]; float fog, psz;
    int a0[4], aL; int loopc[8], loopi[8], loops, repc[8], reps, calls[16], ncalls; int kill;
};
static void lesen(struct ex* x, const struct reg* r, float* out) {
    struct prog* p = x->p; int idx = r->idx; static const float z[4] = { 0, 0, 0, 0 };
    if (r->rel) idx += (r->relt == 15) ? x->aL : x->a0[r->relc & 3];
    const float* s = z; float tmp[4];
    switch (r->type) {
        case 0: case 16: s = x->r[idx & 31]; break;
        case 1: s = x->vin[idx & 15]; break;
        case 2: if (idx >= 0 && idx < 256) s = p->defc[idx] ? p->cv[idx] : d3d9_constf(x->d, p->pix, idx); break;
        case 3: if (p->pix) s = x->tin[idx & 15]; else { for (int i = 0; i < 4; i++) tmp[i] = (float)x->a0[i]; s = tmp; } break;
        case 7: { const int* iv = p->defi[idx & 15] ? p->iv[idx & 15] : d3d9_consti(x->d, p->pix, idx); for (int i = 0; i < 4; i++) tmp[i] = (float)iv[i]; s = tmp; break; }
        case 14: { int b = p->defb[idx & 15] ? p->bv[idx & 15] : d3d9_constb(x->d, p->pix, idx); tmp[0] = tmp[1] = tmp[2] = tmp[3] = (float)b; s = tmp; break; }
        case 15: tmp[0] = tmp[1] = tmp[2] = tmp[3] = (float)x->aL; s = tmp; break;
        case 6: if (!p->pix) s = x->oT[idx & 7]; break;
        case 5: s = x->oD[idx & 1]; break;
        case 8: s = x->oC[idx & 3]; break;
        default: break;
    }
    memcpy(out, s, 16);
}
static void src_val(struct ex* x, const struct reg* r, float* v) {
    float s[4]; lesen(x, r, s); float w[4]; for (int i = 0; i < 4; i++) w[i] = s[r->swz[i]];
    switch (r->mod) {
        case 1: for (int i = 0; i < 4; i++) w[i] = -w[i]; break;
        case 2: for (int i = 0; i < 4; i++) w[i] -= .5f; break;
        case 3: for (int i = 0; i < 4; i++) w[i] = -(w[i] - .5f); break;
        case 4: for (int i = 0; i < 4; i++) w[i] = (w[i] - .5f) * 2; break;
        case 5: for (int i = 0; i < 4; i++) w[i] = -(w[i] - .5f) * 2; break;
        case 6: for (int i = 0; i < 4; i++) w[i] = 1 - w[i]; break;
        case 7: for (int i = 0; i < 4; i++) w[i] *= 2; break;
        case 8: for (int i = 0; i < 4; i++) w[i] = -2 * w[i]; break;
        case 9: if (w[2] != 0) for (int i = 0; i < 4; i++) w[i] /= w[2]; break;
        case 10: if (w[3] != 0) for (int i = 0; i < 4; i++) w[i] /= w[3]; break;
        case 11: for (int i = 0; i < 4; i++) w[i] = f_abs(w[i]); break;
        case 12: for (int i = 0; i < 4; i++) w[i] = -f_abs(w[i]); break;
    }
    memcpy(v, w, 16);
}
static void schreiben(struct ex* x, const struct reg* d, const float* res0) {
    float res[4]; memcpy(res, res0, 16); int mask = d->mask ? d->mask : 15;
    if (d->shift) { float m = (int8_t)d->shift > 0 ? (float)(1 << d->shift) : 1.f / (float)(1 << (-(int8_t)d->shift)); for (int i = 0; i < 4; i++) res[i] *= m; }
    if (d->sat) for (int i = 0; i < 4; i++) res[i] = res[i] < 0 ? 0 : res[i] > 1 ? 1 : res[i];
    struct prog* p = x->p; float* t = 0; int idx = d->idx;
    switch (d->type) {
        case 0: case 16: t = x->r[idx & 31]; break;
        case 3: if (!p->pix) { for (int i = 0; i < 4; i++) if (mask & (1 << i)) x->a0[i] = (int)f_floor(res[i]); return; } t = x->tin[idx & 15]; break;
        case 4: if (idx == 0) t = x->pos; else if (idx == 1) { x->fog = res[0]; return; } else { x->psz = res[0]; return; } break;
        case 5: t = x->oD[idx & 1]; break;
        case 6:
            if (p->pix) return;
            if (p->major < 3) { t = x->oT[idx & 7]; break; }
            { struct map m = p->outmap[idx & 15]; int u = m.kind - 1;
              if (u == 0 && m.idx == 0) t = x->pos; else if (u == 10) t = x->oD[m.idx & 1]; else if (u == 5) t = x->oT[m.idx & 7]; else if (u == 11) { x->fog = res[0]; return; } else if (u == 4) { x->psz = res[0]; return; } else t = x->oT[(m.idx + (u == 3 ? 6 : u == 6 ? 5 : u == 7 ? 4 : 0)) & 7]; }
            break;
        case 8: t = x->oC[idx & 3]; break;
        default: return;
    }
    if (!t) return; for (int i = 0; i < 4; i++) if (mask & (1 << i)) t[i] = res[i];
}
static float dot3(const float* a, const float* b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
static int vergl(int ctl, float a, float b) { switch (ctl & 7) { case 1: return a > b; case 2: return a == b; case 3: return a >= b; case 4: return a < b; case 5: return a != b; case 6: return a <= b; } return 0; }
static int ende_suchen(struct prog* p, int pc) { int depth = 0; for (int j = pc + 1; j < p->n; j++) { int o = p->in[j].op; if (o == 27 || o == 38) depth++; else if (o == 29 || o == 39) { if (depth == 0) return j; depth--; } } return p->n - 1; }
static void schleife_beenden(struct ex* x, int endop) { if (endop == 29) { if (x->loops > 0) x->loops--; } else if (x->reps > 0) x->reps--; }

static void run(struct ex* x) {
    struct prog* p = x->p; int pc = 0, steps = 0;
    while (pc >= 0 && pc < p->n && steps++ < 300000) {
        struct inst* in = &p->in[pc]; int op = in->op, nxt = pc + 1; float a[4] = { 0, 0, 0, 0 }, b[4] = { 0, 0, 0, 0 }, c[4] = { 0, 0, 0, 0 }, r[4] = { 0, 0, 0, 0 };
        int nosrc = (op == 25 || op == 26 || op == 27 || op == 30 || op == 38 || op == 40 || op == 41 || op == 45);
        if (!nosrc) { if (in->ns > 0) src_val(x, &in->s[0], a); if (in->ns > 1) src_val(x, &in->s[1], b); if (in->ns > 2) src_val(x, &in->s[2], c); }
        switch (op) {
            case 1: memcpy(r, a, 16); schreiben(x, &in->d, r); break;
            case 46: for (int i = 0; i < 4; i++) if (!in->d.mask || (in->d.mask & (1 << i))) x->a0[i] = (int)f_floor(a[i] + .5f); break;
            case 2: for (int i = 0; i < 4; i++) r[i] = a[i] + b[i]; schreiben(x, &in->d, r); break;
            case 3: for (int i = 0; i < 4; i++) r[i] = a[i] - b[i]; schreiben(x, &in->d, r); break;
            case 4: for (int i = 0; i < 4; i++) r[i] = a[i] * b[i] + c[i]; schreiben(x, &in->d, r); break;
            case 5: for (int i = 0; i < 4; i++) r[i] = a[i] * b[i]; schreiben(x, &in->d, r); break;
            case 6: r[0] = r[1] = r[2] = r[3] = a[0] == 0 ? 3.4e38f : 1.f / a[0]; schreiben(x, &in->d, r); break;
            case 7: r[0] = r[1] = r[2] = r[3] = f_rsq(a[0]); schreiben(x, &in->d, r); break;
            case 8: r[0] = r[1] = r[2] = r[3] = dot3(a, b); schreiben(x, &in->d, r); break;
            case 9: r[0] = r[1] = r[2] = r[3] = dot3(a, b) + a[3] * b[3]; schreiben(x, &in->d, r); break;
            case 10: for (int i = 0; i < 4; i++) r[i] = a[i] < b[i] ? a[i] : b[i]; schreiben(x, &in->d, r); break;
            case 11: for (int i = 0; i < 4; i++) r[i] = a[i] > b[i] ? a[i] : b[i]; schreiben(x, &in->d, r); break;
            case 12: for (int i = 0; i < 4; i++) r[i] = a[i] < b[i] ? 1.f : 0.f; schreiben(x, &in->d, r); break;
            case 13: for (int i = 0; i < 4; i++) r[i] = a[i] >= b[i] ? 1.f : 0.f; schreiben(x, &in->d, r); break;
            case 14: case 78: r[0] = r[1] = r[2] = r[3] = f_exp2(a[0]); schreiben(x, &in->d, r); break;
            case 15: case 79: r[0] = r[1] = r[2] = r[3] = a[0] == 0 ? -3.4e38f : f_log2(f_abs(a[0])); schreiben(x, &in->d, r); break;
            case 16: { float e = a[3]; if (e < -127.9961f) e = -127.9961f; if (e > 127.9961f) e = 127.9961f; r[0] = 1; r[1] = a[0] > 0 ? a[0] : 0; r[2] = (a[0] > 0 && a[1] > 0) ? f_pow(a[1], e) : 0; r[3] = 1; schreiben(x, &in->d, r); break; }
            case 17: r[0] = 1; r[1] = a[1] * b[1]; r[2] = a[2]; r[3] = b[3]; schreiben(x, &in->d, r); break;
            case 18: for (int i = 0; i < 4; i++) r[i] = a[i] * (b[i] - c[i]) + c[i]; schreiben(x, &in->d, r); break;
            case 19: for (int i = 0; i < 4; i++) r[i] = a[i] - f_floor(a[i]); schreiben(x, &in->d, r); break;
            case 20: case 21: case 22: case 23: case 24: {
                int rows = op == 20 ? 4 : op == 21 ? 3 : op == 22 ? 4 : op == 23 ? 3 : 2, four = (op == 20 || op == 21); struct reg m = in->s[1]; float row[4];
                for (int i = 0; i < rows; i++) { m.idx = (uint16_t)(in->s[1].idx + i); src_val(x, &m, row); r[i] = four ? dot3(a, row) + a[3] * row[3] : dot3(a, row); }
                schreiben(x, &in->d, r); break; }
            case 25: { int l = in->s[0].idx; if (l < 32 && p->lab[l] >= 0 && x->ncalls < 16) { x->calls[x->ncalls++] = pc + 1; nxt = p->lab[l] + 1; } break; }
            case 26: { float v[4]; src_val(x, &in->s[1], v); int l = in->s[0].idx; if (v[0] != 0 && l < 32 && p->lab[l] >= 0 && x->ncalls < 16) { x->calls[x->ncalls++] = pc + 1; nxt = p->lab[l] + 1; } break; }
            case 28: if (x->ncalls > 0) nxt = x->calls[--x->ncalls]; else nxt = p->n; break;
            case 27: { float v[4]; src_val(x, &in->s[1], v); int cnt = (int)v[0], ini = (int)v[1], stp = (int)v[2]; if (!stp) stp = 1;
                if (cnt <= 0 || x->loops >= 8) { nxt = in->tgt + 1; break; } x->loopc[x->loops] = cnt; x->loopi[x->loops] = stp; x->aL = ini; x->loops++; break; }
            case 29: if (x->loops > 0) { int k = x->loops - 1; if (--x->loopc[k] > 0) { x->aL += x->loopi[k]; nxt = in->tgt + 1; } else x->loops--; } break;
            case 38: { float v[4]; src_val(x, &in->s[0], v); if ((int)v[0] <= 0 || x->reps >= 8) { nxt = in->tgt + 1; break; } x->repc[x->reps++] = (int)v[0]; break; }
            case 39: if (x->reps > 0) { if (--x->repc[x->reps - 1] > 0) nxt = in->tgt + 1; else x->reps--; } break;
            case 40: { float v[4]; src_val(x, &in->s[0], v); if (v[0] == 0) nxt = in->tgt + 1; break; }
            case 41: { float v0[4], v1[4]; src_val(x, &in->s[0], v0); src_val(x, &in->s[1], v1); if (!vergl(in->ctl, v0[0], v1[0])) nxt = in->tgt + 1; break; }
            case 42: if (in->tgt >= 0) nxt = in->tgt + 1; break;
            case 44: { int j = ende_suchen(p, pc); schleife_beenden(x, p->in[j].op); nxt = j + 1; break; }
            case 45: { float v0[4], v1[4]; src_val(x, &in->s[0], v0); src_val(x, &in->s[1], v1); if (vergl(in->ctl, v0[0], v1[0])) { int j = ende_suchen(p, pc); schleife_beenden(x, p->in[j].op); nxt = j + 1; } break; }
            case 32: r[0] = r[1] = r[2] = r[3] = f_pow(a[0], b[0]); schreiben(x, &in->d, r); break;
            case 33: r[0] = a[1] * b[2] - a[2] * b[1]; r[1] = a[2] * b[0] - a[0] * b[2]; r[2] = a[0] * b[1] - a[1] * b[0]; schreiben(x, &in->d, r); break;
            case 34: for (int i = 0; i < 4; i++) r[i] = a[i] > 0 ? 1.f : a[i] < 0 ? -1.f : 0.f; schreiben(x, &in->d, r); break;
            case 35: for (int i = 0; i < 4; i++) r[i] = f_abs(a[i]); schreiben(x, &in->d, r); break;
            case 36: { float l = dot3(a, a), k = l > 0 ? f_rsq(l) : 0; for (int i = 0; i < 4; i++) r[i] = a[i] * k; schreiben(x, &in->d, r); break; }
            case 37: r[0] = f_cos(a[0]); r[1] = f_sin(a[0]); schreiben(x, &in->d, r); break;
            case 80: for (int i = 0; i < 4; i++) r[i] = a[i] > .5f ? b[i] : c[i]; schreiben(x, &in->d, r); break;
            case 88: for (int i = 0; i < 4; i++) r[i] = a[i] >= 0 ? b[i] : c[i]; schreiben(x, &in->d, r); break;
            case 90: r[0] = r[1] = r[2] = r[3] = a[0] * b[0] + a[1] * b[1] + c[0]; schreiben(x, &in->d, r); break;
            case 64: { /* texcoord */ if (in->ns > 0) { memcpy(r, a, 16); } else { memcpy(r, x->tin[in->d.idx & 15], 16); } r[3] = 1; if (in->d.type == 3) memcpy(x->tin[in->d.idx & 15], r, 16); else schreiben(x, &in->d, r); break; }
            case 65: { float v[4]; struct reg q = in->d; q.swz[0] = 0; q.swz[1] = 1; q.swz[2] = 2; q.swz[3] = 3; q.mod = 0; src_val(x, &q, v); if (v[0] < 0 || v[1] < 0 || v[2] < 0) x->kill = 1; break; }
            case 66: case 95: {
                int samp; float co[4];
                if (in->ns >= 2) { samp = in->s[1].idx & 15; memcpy(co, a, 16); }
                else if (in->ns == 1) { samp = in->d.idx & 15; memcpy(co, a, 16); }
                else { samp = in->d.idx & 15; memcpy(co, x->tin[samp], 16); }
                if ((in->ctl & 1) && in->ns >= 2 && co[3] != 0) { co[0] /= co[3]; co[1] /= co[3]; }
                d3d9_sample(x->d, samp, co[0], co[1], r);
                if (in->d.type == 3 && p->pix) memcpy(x->tin[in->d.idx & 15], r, 16); else schreiben(x, &in->d, r);
                break; }
            default: break;
        }
        pc = nxt;
    }
}
/* Eingabe-Attribut zu einer Verwendung (D3DDECLUSAGE) */
static void vs_eingabe(struct ex* x, const float* at, int reg, int usage, int idx) {
    float* v = x->vin[reg & 15]; const float* s;
    switch (usage) { case 0: case 9: s = at + A_POS; break; case 1: s = at + A_BW; break; case 2: s = at + A_BI; break;
        case 3: v[0] = at[A_NRM]; v[1] = at[A_NRM + 1]; v[2] = at[A_NRM + 2]; v[3] = 1; return;
        case 4: s = at + A_PSZ; break; case 5: s = at + A_TEX + (idx & 7) * 4; break; case 6: s = at + A_TAN; break; case 7: s = at + A_BIN; break;
        case 10: s = at + A_COL + (idx & 1) * 4; break; default: return; }
    memcpy(v, s, 16);
}
static int vs_laufen(struct dev* d, const float* at, float* out) {
    struct prog* p = d3d9_prog(d, 0); if (!p) return 0; struct ex x; memset(&x, 0, sizeof x); x.p = p; x.d = d; x.pos[3] = 1;
    if (p->major < 2) { for (int i = 0; i < 16; i++) vs_eingabe(&x, at, i, vs1_usage[i], vs1_uidx[i]); }
    else for (int i = 0; i < 16; i++) if (p->inmap[i].kind) vs_eingabe(&x, at, i, p->inmap[i].kind - 1, p->inmap[i].idx);
    run(&x);
    memcpy(out, x.pos, 16); memcpy(out + 4 + A_COL, x.oD[0], 16); memcpy(out + 4 + A_COL + 4, x.oD[1], 16);
    for (int i = 0; i < 8; i++) memcpy(out + 4 + A_TEX + i * 4, x.oT[i], 16);
    return 1;
}
static int ps_laufen(struct dev* d, const float* at, float* col, int* kill) {
    struct prog* p = d3d9_prog(d, 1); if (!p) return 0; struct ex x; memset(&x, 0, sizeof x); x.p = p; x.d = d;
    memcpy(x.vin[0], at + A_COL, 16); memcpy(x.vin[1], at + A_COL + 4, 16);
    for (int i = 0; i < 8; i++) memcpy(x.tin[i], at + A_TEX + i * 4, 16);
    if (p->major >= 3) for (int i = 0; i < 16; i++) if (p->inmap[i].kind) { int u = p->inmap[i].kind - 1, ix = p->inmap[i].idx;
        if (u == 10) memcpy(x.vin[i], at + A_COL + (ix & 1) * 4, 16); else if (u == 5) memcpy(x.vin[i], at + A_TEX + (ix & 7) * 4, 16);
        else memcpy(x.vin[i], at + A_TEX + ((ix + (u == 3 ? 6 : u == 6 ? 5 : u == 7 ? 4 : 0)) & 7) * 4, 16); }
    run(&x);
    if (p->major >= 2) memcpy(col, x.oC[0], 16); else memcpy(col, x.r[0], 16);
    *kill = x.kill; return 1;
}
void d3d9s_free(void* p) { struct prog* q = p; if (q) { free(q->in); free(q); } }
void* d3d9s_create(struct dev* d, const DWORD* code, int pix) {
    if (!code) return 0; struct prog* p = zerlegen(code, pix); if (!p) return 0;
    void* sh = d3d9s_make(d, code, pix, p->used); if (!sh) { d3d9s_free(p); return 0; }
    d3d9_setprog(sh, p); g_vs_ausfuehren = vs_laufen; g_ps_ausfuehren = ps_laufen; return sh;
}
